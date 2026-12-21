/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
CustomFX: Draws a filter primitive with an embedded client function.

The CustomFX class produces its result by calling a client function, allowing a way to implement effects that
the standard filter primitives do not provide.  Assign the function to #DrawCallback before initialisation.  It is
called each time the filter is rendered, with read access to the effect's input image and a target @Bitmap that
receives the result.  Like other effects, a CustomFX must be owned by a @VectorFilter.

The input is selected with @FilterEffect.Input and follows the normal rules for an implicit input: the result of
the previous effect, or `SourceGraphic` for the first effect.  The input must be an RGBA image.  A numerical map,
such as the `HEIGHT` output of @TurbulenceFX, causes the filter to fail.  Unlike most effects, the input does not
contribute to the default primitive subregion, which therefore covers the entire filter region.

Values that control the drawing can be declared as instance parameters through #ParameterDef.  Parameters are read
and written with #GetKey() and #SetKey(), both from the client and from within the callback.  Changing a value
causes the filter to be redrawn.

The following example declares a parameter and fills the target rectangle with a colour derived from it:

<pre>module display as mGfx

local effect = filter.new('CustomFX', {
   parameterDef = [[
      &lt;parameters&gt;
         &lt;param name="Gain" type="number" default="1" min="0" max="4"/&gt;
      &lt;/parameters&gt;
   ]],
   drawCallback = function(Effect, Source, Target, Left, Top, Right, Bottom)
      local red = tonumber(Effect.getKey('Gain')) * 40
      local colour = struct&lt;RGB8&gt; { red=red, green=32, blue=64, alpha=255 }
      for y in {Top to Bottom} do
         for x in {Left to Right} do
            mGfx.DrawRGBPixel(Target, x, y, colour)
         end
      end
   end
})

effect.acSetKey('Gain', '2')</pre>

A filter that contains a CustomFX cannot be serialised: reading @VectorFilter.EffectXML or the
@FilterEffect.XMLDef of the CustomFX fails with `ERR::NoSupport`.

-END-

*********************************************************************************************************************/

#include <charconv>
#include <kotuku/modules/xml.h>

enum class custom_param_type { NUMBER, BOOLEAN, STRING };

struct custom_param {
   std::string Name, Value;
   custom_param_type Type = custom_param_type::STRING;
   double Min = -std::numeric_limits<double>::infinity();
   double Max = std::numeric_limits<double>::infinity();
};

class extCustomFX : public extFilterEffect {
   public:
   FUNCTION Callback;
   bool Drawing = false;
   std::string ParameterDef;
   std::vector<custom_param> Parameters;

   extCustomFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) { }
   ~extCustomFX() { release_callback(Callback); }
};

static constexpr std::string_view glCustomWhitespace = " \t\r\n";

//********************************************************************************************************************

inline std::string_view trim_custom_value(std::string_view Value)
{
   Value = Value.substr(0, Value.find_last_not_of(glCustomWhitespace) + 1);
   Value.remove_prefix(std::min(Value.size(), Value.find_first_not_of(glCustomWhitespace)));
   return Value;
}

inline ERR parse_custom_number(std::string_view Value, double &Number)
{
   const auto error = parse_filter_decimal(trim_custom_value(Value), Number);
   return error IS ERR::Syntax ? ERR::InvalidValue : error;
}

static ERR canonical_custom_value(const custom_param &Param, std::string_view Text, std::string &Value)
{
   switch (Param.Type) {
      case custom_param_type::STRING:
         Value = Text;
         return ERR::Okay;

      case custom_param_type::BOOLEAN:
         Text = trim_custom_value(Text);
         if (kt::iequals(Text, "true")) Value = "true";
         else if (kt::iequals(Text, "false")) Value = "false";
         else return ERR::InvalidValue;
         return ERR::Okay;

      case custom_param_type::NUMBER: {
         double number;
         if (auto error = parse_custom_number(Text, number); error != ERR::Okay) return error;
         if ((number < Param.Min) or (number > Param.Max)) return ERR::OutOfRange;
         if (number IS 0) number = 0; // Canonicalise negative zero.
         char buffer[64];
         const auto result = std::to_chars(buffer, buffer + sizeof(buffer), number, std::chars_format::general);
         if (result.ec != std::errc()) return ERR::BufferOverflow;
         Value.assign(buffer, result.ptr);
         return ERR::Okay;
      }
   }

   return ERR::InvalidValue;
}

inline bool custom_identifier(std::string_view Name)
{
   const auto letter = [](char Ch) {
      return ((Ch >= 'A') and (Ch <= 'Z')) or ((Ch >= 'a') and (Ch <= 'z')) or (Ch IS '_');
   };
   return (not Name.empty()) and letter(Name.front()) and std::ranges::all_of(Name.substr(1), [&](char Ch) {
      return letter(Ch) or ((Ch >= '0') and (Ch <= '9'));
   });
}

inline auto find_custom_param(std::vector<custom_param> &Parameters, std::string_view Name)
{
   return std::ranges::find_if(Parameters, [&](const custom_param &Param) {
      return kt::iequals(Param.Name, Name);
   });
}

inline bool blank_custom_node(const XTag &Tag)
{
   return Tag.isContent() and trim_custom_value(Tag.Attribs[0].Value).empty();
}

//********************************************************************************************************************

static ERR parse_custom_param(const extCustomFX *Effect, const XTag &Tag, std::vector<custom_param> &Parameters)
{
   if ((Tag.Flags != XTF::NIL) or (Tag.Attribs[0].Name != "param") or
       (not std::ranges::all_of(Tag.Children, blank_custom_node))) return ERR::InvalidValue;

   const std::string *name = nullptr, *type = nullptr, *initial = nullptr, *min = nullptr, *max = nullptr;
   for (const auto &attr : std::span(Tag.Attribs.data(), Tag.Attribs.size()).subspan(1)) {
      const std::string **slot;
      if (attr.Name IS "name") slot = &name;
      else if (attr.Name IS "type") slot = &type;
      else if (attr.Name IS "default") slot = &initial;
      else if (attr.Name IS "min") slot = &min;
      else if (attr.Name IS "max") slot = &max;
      else return ERR::InvalidValue;
      if (*slot) return ERR::InvalidValue;
      *slot = &attr.Value;
   }

   if ((not name) or (not type) or (not initial) or (not custom_identifier(*name)) or
       (find_custom_param(Parameters, *name) != Parameters.end()) or find_filter_param(Effect, *name)) {
      return ERR::InvalidValue;
   }

   custom_param param { .Name = *name, .Value = {} };
   if (*type IS "number") param.Type = custom_param_type::NUMBER;
   else if (*type IS "boolean") param.Type = custom_param_type::BOOLEAN;
   else if (*type != "string") return ERR::InvalidValue;

   if ((min or max) and (param.Type != custom_param_type::NUMBER)) return ERR::InvalidValue;
   if (min) {
      if (auto error = parse_custom_number(*min, param.Min); error != ERR::Okay) return error;
   }
   if (max) {
      if (auto error = parse_custom_number(*max, param.Max); error != ERR::Okay) return error;
   }
   if (param.Min > param.Max) return ERR::OutOfRange;
   if (auto error = canonical_custom_value(param, *initial, param.Value); error != ERR::Okay) return error;
   Parameters.emplace_back(std::move(param));
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR parse_custom_parameters(const extCustomFX *Effect, std::string_view Text,
   std::vector<custom_param> &Parameters)
{
   if (trim_custom_value(Text).empty()) return ERR::Okay;

   OBJECTPTR module;
   if (auto error = objModule::load("xml", &module); error != ERR::Okay) return error;
   const auto release = kt::Defer([&]() { FreeResource(module); });

   objXML::create xml({ fl::Flags(XMF::NEW|XMF::WELL_FORMED) }, NF::LOCAL);
   if (not xml.ok()) return xml.error;
   if (auto error = xml->setStatement(Text); error != ERR::Okay) return error;

   const auto &tags = xml->Tags;
   size_t root = 0;
   if ((not tags.empty()) and (tags[0].Flags IS XTF::INSTRUCTION) and
       (tags[0].Attribs[0].Name IS "?xml")) root++;

   if (tags.size() != root + 1) return ERR::InvalidValue;
   const auto &tag = tags[root];

   if ((tag.Flags != XTF::NIL) or (tag.Attribs.size() != 1) or (tag.Attribs[0].Name != "parameters")) {
      return ERR::InvalidValue;
   }

   for (const auto &child : tag.Children) {
      if (blank_custom_node(child)) continue;
      if (auto error = parse_custom_param(Effect, child, Parameters); error != ERR::Okay) return error;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR CUSTOMFX_Init(extCustomFX *Self)
{
   if (not Self->Callback.defined()) return ERR::FieldNotSet;

   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
GetKey: Reads the canonical value of an instance parameter.

Returns the current value of a parameter declared in #ParameterDef.  Names are case-insensitive.  Values are
returned in canonical form: numbers in their shortest exact decimal form (e.g. `1.25` or `4`), booleans as `true` or
`false`, and strings exactly as they were set.

A Key that does not name a declared parameter is passed to @FilterEffect.GetKey(), so parameter maps can still be
read, and an empty Key lists the bound parameter maps.

-INPUT-
strview Key: The name of a declared parameter.
&str Value: The canonical value is returned here.

-ERRORS-
Okay
NullArgs
-END-

*********************************************************************************************************************/

static ERR CUSTOMFX_GetKey(extCustomFX *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::NullArgs;
   const auto param = find_custom_param(Self->Parameters, Args->Key);
   if (param IS Self->Parameters.end()) return ERR::NoAction;
   *Args->Value = param->Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
SetKey: Updates a declared instance parameter.

Sets the value of a parameter declared in #ParameterDef.  Names are case-insensitive.  The Value is validated
against the parameter's declared type and stored in canonical form, as reported by #GetKey():

<list type="bullet">
<li><b>number</b> values are decimal numbers with an optional sign and exponent, e.g. `+.125E1`.  Surrounding
whitespace is ignored.  Units, percentages, hexadecimal notation, `nan` and `inf` are rejected.  The value must lie
within the declared <code>min</code> and <code>max</code> limits, which are inclusive.</li>
<li><b>boolean</b> values are `true` or `false` in any case.  Surrounding whitespace is ignored.</li>
<li><b>string</b> values are stored verbatim, including whitespace.  An empty string is a valid value.</li>
</list>

The filter is redrawn if the canonical value differs from the current value; setting an equivalent value, such as
`3.0` in place of `3`, has no effect.  A rejected value leaves the current value unchanged.  The effect must be
owned by its @VectorFilter when SetKey is called.

A Key that does not name a declared parameter is passed to @FilterEffect.SetKey(), which binds parameter maps.

-INPUT-
strview Key: The name of a declared parameter.
strview Value: The new value, in a form permitted by the parameter's type.

-ERRORS-
Okay
NullArgs
InvalidValue: The Value is not valid for the parameter's type.
OutOfRange: A number is outside the parameter's declared limits.
InvalidState: The effect is not attached to its @VectorFilter, or is being destroyed.
TimeOut: The @VectorFilter is locked by another thread, e.g. while it is being drawn.
-END-

*********************************************************************************************************************/

static ERR CUSTOMFX_SetKey(extCustomFX *Self, struct acSetKey *Args)
{
   if (not Args) return ERR::NullArgs;

   const auto param = find_custom_param(Self->Parameters, Args->Key);
   if (param IS Self->Parameters.end()) return ERR::NoAction;

   std::string value;
   if (auto error = canonical_custom_value(*param, Args->Value, value); error != ERR::Okay) return error;
   auto filter = Self->Filter;

   if ((not filter) or (Self->Owner != filter) or Self->collecting()) return ERR::InvalidState;

   if (param->Value IS value) return ERR::Okay;
   param->Value = std::move(value);
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-ACTION-
Draw: Invokes the drawing function during a filter render.

Draw is called by the @VectorFilter while it renders the effect.  It calls #DrawCallback once with the effect's
input image and target bitmap.  It is not called if the primitive subregion is empty or lies entirely outside the
visible area.  Calling Draw outside of a filter render fails with `ERR::InvalidState`.

If a Tiri callback raises an error or a C++ callback returns an error, the filter fails for that draw and the
filtered vector is not drawn.  Buffered viewports do not cache the failed result, so the filter is drawn again on the
next redraw.

-ERRORS-
Okay
InvalidState: The effect is not being rendered, the callback context has terminated.
Recursion: Draw was called from within the active callback.
FieldNotSet: #DrawCallback has not been set.
-END-

*********************************************************************************************************************/

static ERR CUSTOMFX_Draw(extCustomFX *Self)
{
   const auto step = active_filter_step(Self);

   if ((not step) or (not Self->Target)) return ERR::InvalidState;
   if (Self->Drawing) return ERR::Recursion;
   if (not Self->Callback.defined()) return ERR::FieldNotSet;

   Self->Drawing = true;
   auto finish_draw = kt::Defer([&]() { Self->Drawing = false; });
   auto &render = *Self->Filter->Render;
   auto target = Self->Target;

   auto bounds = step->Subregion;
   bounds.shrinking(render.FilterRegion);

   if (not bounds.valid()) return ERR::Okay;
   if (not transform_filter_region(bounds, render.Transform)) return ERR::InvalidValue;

   const auto &clip = target->Clip;
   bounds.shrinking({ double(clip.Left), double(clip.Top), double(clip.Right), double(clip.Bottom) });
   if (not bounds.valid()) return ERR::Okay;

   const TClipRectangle<int> rect = { int(std::floor(bounds.left)), int(std::floor(bounds.top)),
      int(std::ceil(bounds.right)), int(std::ceil(bounds.bottom)) };

   filter_surface_view source, straight;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;

   if (auto error = working_input(Self, source, CS::SRGB, filter_alpha::STRAIGHT, straight); error != ERR::Okay) {
      return error;
   }

   const auto callback = Self->Callback;
   render.InvokedCallback = true;
   if (callback.stale()) return ERR::InvalidState;

   ScopedObjectAccess access(callback.Context);
   if (not access.granted()) return access.error;

   if (callback.isC()) {
      SetObjectContext(callback.Context, nullptr, AC::NIL);
      auto routine = (ERR (*)(objCustomFX *, const objBitmap *, objBitmap *, int, int, int, int, APTR))callback.Routine;
      auto error = routine((objCustomFX *)Self, straight.Bitmap, target, rect.left, rect.top, rect.right, rect.bottom,
         callback.Meta);
      RestoreObjectContext();
      return error;
   }
   else if (callback.isScript()) {
      ERR result;
      const auto error = sc::Call(callback, std::to_array<ScriptArg>({
         { "Effect", Self },
         { "Source", (objBitmap *)straight.Bitmap },
         { "Target", target },
         { "Left",   rect.left },
         { "Top",    rect.top },
         { "Right",  rect.right },
         { "Bottom", rect.bottom }
      }), result);

      return (error IS ERR::Okay) ? result : error;
   }
   return ERR::NoSupport;
}

/*********************************************************************************************************************

-ACTION-
Refresh: Invalidates the scene's buffered output for this effect.

Buffered viewports reuse the output of an unchanged filter, so the #DrawCallback is not called again until the
effect is modified.  Parameter changes through #SetKey() invalidate the output automatically.  Call Refresh
when the callback's output depends on other state, such as a captured script variable, C++ client data or an
external resource.  Refresh invalidates the output for the next scheduled draw.

-ERRORS-
Okay
InvalidState: The effect is not attached to a @VectorFilter.
TimeOut: The @VectorFilter is locked by another thread, e.g. while it is being drawn.
-END-

*********************************************************************************************************************/

static ERR CUSTOMFX_Refresh(extCustomFX *Self)
{
   auto filter = Self->Filter;
   if (not filter) return ERR::InvalidState;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DrawCallback: The function that renders the primitive.

Set DrawCallback before initialisation.  The Tiri prototype is:

<pre>function(Effect, Source, Target, Left, Top, Right, Bottom)</pre>

Register a C++ function using `C_FUNCTION(Routine, Meta)`.  The C++ prototype is:

<pre>ERR Routine(objCustomFX *Effect, const objBitmap *Source, objBitmap *Target,
   int Left, int Top, int Right, int Bottom, APTR Meta);</pre>

<types type="Parameter">
<type name="Effect">The CustomFX being drawn.  Use it to read instance parameters with #GetKey().</type>
<type name="Source">A @Bitmap holding the complete input image.  It is 32-bit sRGB with straight (not premultiplied) alpha, regardless of the filter's colour space.  Treat it as read-only.</type>
<type name="Target">The @Bitmap that receives the result.  It uses the same pixel format and coordinate system as the Source, and is fully transparent when the callback is called.</type>
<type name="Left">The left edge of the rectangle to draw, in Target coordinates.</type>
<type name="Top">The top edge of the rectangle to draw.</type>
<type name="Right">The right edge of the rectangle to draw.  This edge is exclusive.</type>
<type name="Bottom">The bottom edge of the rectangle to draw.  This edge is exclusive.</type>
<type name="Meta">C++ only.  The optional client data supplied when registering the function.</type>
</types>

The rectangle is the primitive subregion, clipped to the filter region and the visible area of the target.  Pixels
drawn outside of it are discarded.  The Source covers the whole filter region rather than only the rectangle, so
neighbouring pixels can be sampled.  Both bitmaps are borrowed for the duration of the callback.

Return `ERR::Okay` from a C++ callback to commit the result or return an error to fail the draw.  The C++ callback
runs synchronously on the rendering thread with the object context captured at registration.  A Tiri callback
signals failure by returning or raising an error.

The callback must treat the scene graph and its input resources as immutable.  Defer changes to vectors, filters and
scene lighting until rendering completes.  The callback can still update its own instance parameters through #SetKey().

If the callback changes the filter's structure, such as by freeing an effect, the current draw is cancelled.
The new structure is used on the next draw.  Calling Draw() on the effect or its scene from within the callback
fails with `ERR::Recursion`.

-END-

*********************************************************************************************************************/

static ERR CUSTOMFX_GET_DrawCallback(extCustomFX *Self, FUNCTION *&Value)
{
   Value = &Self->Callback;
   return ERR::Okay;
}

static ERR CUSTOMFX_SET_DrawCallback(extCustomFX *Self, const FUNCTION *Value)
{
   auto callback = Value ? *Value : FUNCTION();
   if (callback.defined()) {
      if ((not callback.Context) or (callback.isC() and (not callback.Routine))) return ERR::InvalidValue;
      callback.pin();
   }
   release_callback(Self->Callback);
   Self->Callback = callback;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ParameterDef: Declares the instance's parameters in XML.

ParameterDef declares named values that control the effect, which are then read and written with #GetKey() and
#SetKey().  Each instance keeps its own values.  The declaration can only be set before initialisation, and an
empty string declares no parameters.

The XML consists of a single <code>parameters</code> element without attributes, optionally preceded by an XML
declaration.  It contains only <code>param</code> elements, each of which declares one parameter:

<pre>&lt;parameters&gt;
   &lt;param name="Gain" type="number" default="1" min="0" max="4"/&gt;
   &lt;param name="Invert" type="boolean" default="false"/&gt;
   &lt;param name="Label" type="string" default="Title"/&gt;
&lt;/parameters&gt;</pre>

<types type="Attribute">
<type name="name">Required.  Starts with a letter or underscore, followed by letters, digits or underscores.  Names must be unique, ignoring case.</type>
<type name="type">Required.  One of <code>number</code>, <code>boolean</code> or <code>string</code>.</type>
<type name="default">Required.  The initial value, which must be valid for the type.</type>
<type name="min">Optional, <code>number</code> only.  The inclusive lower limit.</type>
<type name="max">Optional, <code>number</code> only.  The inclusive upper limit, which must not be less than <code>min</code>.</type>
</types>

Values follow the rules described for #SetKey().  Standard XML entities in attribute values are decoded.  Any other
content, such as text, other elements, or unknown or repeated attributes, is rejected with `ERR::InvalidValue`.  A
default outside of the declared limits, or a <code>min</code> greater than <code>max</code>, is rejected with
`ERR::OutOfRange`.  Malformed XML is rejected with the parser's error.  A rejected declaration leaves the previous
declaration in effect.

-END-

*********************************************************************************************************************/

static ERR CUSTOMFX_GET_ParameterDef(extCustomFX *Self, std::string_view &Value)
{
   Value = Self->ParameterDef;
   return ERR::Okay;
}

static ERR CUSTOMFX_SET_ParameterDef(extCustomFX *Self, const std::string_view &Value)
{
   std::vector<custom_param> parameters;
   if (auto error = parse_custom_parameters(Self, Value, parameters); error != ERR::Okay) return error;
   Self->ParameterDef = Value;
   Self->Parameters.swap(parameters);
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_custom_def.c"

static const FieldArray clCustomFXFields[] = {
   { "DrawCallback",  FDF_VIRTUAL|FDF_FUNCTION|FDF_RI, CUSTOMFX_GET_DrawCallback, CUSTOMFX_SET_DrawCallback },
   { "ParameterDef",  FDF_VIRTUAL|FDF_CPPSTRING|FDF_RI, CUSTOMFX_GET_ParameterDef, CUSTOMFX_SET_ParameterDef },
   END_FIELD
};

ERR init_customfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::CUSTOMFX),
      fl::Name("CustomFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clCustomFXActions),
      fl::Fields(clCustomFXFields),
      fl::Size(sizeof(extCustomFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

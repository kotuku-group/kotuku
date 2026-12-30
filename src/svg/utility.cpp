#include "../link/filter_list.h"
#include "../link/painter_list.h"

[[maybe_unused]] static HSV rgb_to_hsl(FRGB Colour);
[[maybe_unused]] static FRGB hsl_to_rgb(HSV Colour);

#if defined(DEBUG)
[[maybe_unused]] static void debug_branch(CSTRING Header, OBJECTPTR Vector, int &Level)
{
   svg_log log(Header);

   auto spacing = std::string(Level + 1, ' ');
   Level++;

   while (Vector) {
      if (Vector->classID() IS CLASSID::VECTORSCENE) {
         log.msg("Scene: %p", Vector);
         if (((objVectorScene *)Vector)->Viewport) debug_branch(Header, ((objVectorScene *)Vector)->Viewport, Level);
      }
      else if (Vector->Class->BaseClassID IS CLASSID::VECTOR) {
         objVector *shape = (objVector *)Vector;
         log.msg("%p<-%p->%p Child %p %s%s", shape->Prev, shape, shape->Next, shape->Child, spacing.c_str(), shape->className());
         if (shape->Child) debug_branch(Header, shape->Child, Level);
         Vector = shape->Next;
      }
      else break;
   }

   Level--;
}

static void debug_tree(CSTRING Header, OBJECTPTR Vector)
{
   int level = 0;
   while (Vector) {
      debug_branch(Header, Vector, level);
      if (Vector->Class->BaseClassID IS CLASSID::VECTOR) {
         Vector = (((objVector *)Vector)->Next);
      }
      else break;
   }
}

#endif

//********************************************************************************************************************
// HSV values are from 0 - 1.0

static HSV rgb_to_hsl(FRGB Colour)
{
   double vmax = std::ranges::max({ Colour.Red, Colour.Green, Colour.Blue });
   double vmin = std::ranges::min({ Colour.Red, Colour.Green, Colour.Blue });
   double light = (vmax + vmin) * 0.5;

   if (vmax IS vmin) return HSV { 0, 0, light };

   double sat = light, hue = light;
   double d = vmax - vmin;
   sat = light > 0.5 ? d / (2 - vmax - vmin) : d / (vmax + vmin);
   if (vmax IS Colour.Red)   hue = (Colour.Green - Colour.Blue) / d + (Colour.Green < Colour.Blue ? 6.0 : 0.0);
   if (vmax IS Colour.Green) hue = (Colour.Blue  - Colour.Red) / d + 2.0;
   if (vmax IS Colour.Blue)  hue = (Colour.Red   - Colour.Green) / d + 4.0;
   hue /= 6.0;

   return HSV { hue, sat, light, Colour.Alpha };
}

//********************************************************************************************************************
// HSV values are from 0 - 1.0

static FRGB hsl_to_rgb(HSV Colour)
{
   auto hueToRgb = [](float p, float q, float t) -> float {
      if (t < 0) t++;
      if (t > 1) t--;
      if (t < 1.0/6.0) return p + (q - p) * 6.0 * t;
      if (t < 1.0/2.0) return q;
      if (t < 2.0/3.0) return p + (q - p) * (2.0/3.0 - t) * 6.0;
      return p;
   };

   if (Colour.Saturation IS 0) {
      return { float(Colour.Value), float(Colour.Value), float(Colour.Value), float(Colour.Alpha) };
   }
   else {
      const double q = (Colour.Value < 0.5) ? Colour.Value * (1.0 + Colour.Saturation) : Colour.Value + Colour.Saturation - Colour.Value * Colour.Saturation;
      const double p = 2.0 * Colour.Value - q;
      return {
         hueToRgb(p, q, Colour.Hue + 1.0/3.0),
         hueToRgb(p, q, Colour.Hue),
         hueToRgb(p, q, Colour.Hue - 1.0/3.0),
         float(Colour.Alpha)
      };
   }
}

//********************************************************************************************************************
// Support for the 'currentColor' colour value.  Finds the first parent with a defined fill colour and returns it.

bool svgState::current_colour(objVector *Vector, FRGB &RGB) noexcept
{
   if (not m_colour.empty()) {
      VectorPainter painter;
      if (!vec::ReadPainter(nullptr, m_colour, &painter, nullptr)) {
         RGB = painter.Colour;
         return true;
      }
   }

   if (Vector->Class->BaseClassID != CLASSID::VECTOR) return false;

   Vector = (objVector *)Vector->Parent;
   while (Vector) {
      if (Vector->Class->BaseClassID != CLASSID::VECTOR) return false;

      FRGB *rgb;
      if (!Vector->getFillColour(rgb)) {
         if (rgb->Alpha) {
            RGB = *rgb;
            return true;
         }
         else return false;
      }
      Vector = (objVector *)Vector->Parent;
   }

   return false;
}

//********************************************************************************************************************
// A result name that is reused refers to the most recent primitive that declared it, so a reference resolves to the
// nearest preceding result as SVG requires.  Primitives resolve their inputs before they declare their result.

static void parse_result(extSVG *Self, objFilterEffect *Effect, std::string Value)
{
   Self->Effects.insert_or_assign(std::move(Value), Effect);
}

//********************************************************************************************************************

static VSF standard_filter_input(const std::string_view Input)
{
   switch (strhash(Input)) {
      case SVF_SourceGraphic:   return VSF::GRAPHIC;
      case SVF_SourceAlpha:     return VSF::ALPHA;
      case SVF_BackgroundImage: return VSF::BKGD;
      case SVF_BackgroundAlpha: return VSF::BKGD_ALPHA;
      case SVF_FillPaint:       return VSF::FILL;
      case SVF_StrokePaint:     return VSF::STROKE;
      default:                  return VSF::REFERENCE;
   }
}

static void parse_input_source(extSVG *Self, objFilterEffect *Effect, const std::string Input)
{
   const auto type = standard_filter_input(Input);
   if (type IS VSF::REFERENCE) {
      if (auto it = Self->Effects.find(Input); it != Self->Effects.end()) {
         Effect->setInput(it->second);
         return;
      }
      svg_log().warning("Unrecognised input '%s'", Input.c_str());
   }
   Effect->setSourceType(type);
}

static void parse_input_mix(extSVG *Self, objFilterEffect *Effect, const std::string Input)
{
   switch (strhash(Input)) {
      case SVF_SourceGraphic:   Effect->setMixType(VSF::GRAPHIC); break;
      case SVF_SourceAlpha:     Effect->setMixType(VSF::ALPHA); break;
      case SVF_BackgroundImage: Effect->setMixType(VSF::BKGD); break;
      case SVF_BackgroundAlpha: Effect->setMixType(VSF::BKGD_ALPHA); break;
      case SVF_FillPaint:       Effect->setMixType(VSF::FILL); break;
      case SVF_StrokePaint:     Effect->setMixType(VSF::STROKE); break;
      default:  {
         if (Self->Effects.contains(Input)) Effect->setMix(Self->Effects[Input]);
         else {
            svg_log().warning("Unrecognised mix input '%s'", Input.c_str());
            Effect->setMixType(VSF::REFERENCE);
         }
         break;
      }
   }
}

//********************************************************************************************************************
// Note that all offsets are percentages.

static std::vector<Transition> process_transition_stops(extSVG *Self, const objXML::TAGS &Tags)
{
   svg_log log("process_stops");

   log.traceBranch();

   std::vector<Transition> stops;
   for (auto &scan : Tags) {
      if (svg_tag_hash(scan) IS kt::strhash("stop")) {
         Transition stop;
         stop.Offset = 0;
         for (unsigned a=1; a < scan.Attribs.size(); a++) {
            auto &name = scan.Attribs[a].Name;
            auto &value = scan.Attribs[a].Value;
            if (value.empty()) continue;

            if (iequals("offset", name)) {
               char *end;
               stop.Offset = strtod(value.c_str(), &end);
               if (*end IS '%') {
                  stop.Offset = stop.Offset * 0.01; // Must be in the range of 0 - 1.0
               }

               if (stop.Offset < 0.0) stop.Offset = 0;
               else if (stop.Offset > 1.0) stop.Offset = 1.0;
            }
            else if (iequals("transform", name)) {
               stop.Transform = value;
            }
            else if (name != "id") log.warning("Unable to process stop attribute '%s'", name.c_str());
         }
         stops.emplace_back(stop);
      }
      else if (scan.isTag() and not is_value_animation(svg_tag_hash(scan))) {
         log.warning("Unknown element in transition, '%s'", scan.name());
      }
   }

   return stops;
}

//********************************************************************************************************************

static std::string_view folder(extSVG *Self)
{
   if (not Self->Folder.empty()) return Self->Folder;
   if (Self->Path.empty()) return std::string_view{};

   // Setting a path of "my/house/is/red.svg" results in "my/house/is/".  A query string is excluded because its
   // values may contain separators.

   std::string_view path(Self->Path), query;
   split_svg_query(Self->Path, path, query);

   if (!ResolvePath(path, RSF::NO_FILE_CHECK, &Self->Folder)) {
      if (auto last = Self->Folder.find_last_of("/\\"); last != std::string::npos) {
         Self->Folder.resize(last + 1);
         return Self->Folder;
      }
      else Self->Folder.clear();
   }
   return std::string_view{};
}

//********************************************************************************************************************

static void parse_transform(objVector *Vector, std::string_view Value, int Tag)
{
   if ((Vector->Class->BaseClassID IS CLASSID::VECTOR) and (not Value.empty())) {
      VectorMatrix *matrix;
      if (!Vector->newMatrix(&matrix, false)) {
         vec::ParseTransform(matrix, Value);
         matrix->Tag = Tag;
      }
      else svg_log(__FUNCTION__).warning("Failed to create vector transform matrix.");
   }
}

//********************************************************************************************************************

// Placement shared by the exporter and the parser's expansion of simple <use> instances.

static char glUseGroupMarker; // Identifies instance wrappers even when a different SVG exports the scene.

static bool svg_instance_attribute(std::string_view Name)
{
   return (Name IS "transform") or (Name IS "x") or (Name IS "y") or (Name IS "id");
}

static bool svg_instance_shape(const XTag &Tag)
{
   // A guide path, for example, consumes the geometry's own coordinates before any group translation.
   if (not Tag.Children.empty()) return false;

   const auto &name = Tag.Attribs[0].Name;
   if (name IS "rect") {
      // Translating the coordinate system instead of moving the rectangle can shift a user-space paint, clip or
      // filter.  Such rectangles can still be shared as part of a group that preserves their local coordinates.
      return std::ranges::none_of(Tag.Attribs, [](const auto &Attribute) {
         return Attribute.Value.find("url(") != std::string::npos;
      });
   }
   return (name IS "path") or (name IS "ellipse") or (name IS "circle") or (name IS "polygon") or
      (name IS "polyline") or (name IS "line");
}

//********************************************************************************************************************

static std::string_view uri_name(const std::string_view Ref)
{
   std::size_t skip = 0;
   while ((skip < Ref.size()) and (Ref[skip] <= 0x20)) skip++;
   if (skip >= Ref.size()) return {};

   if (Ref[skip] IS '#') {
      return Ref.substr(skip + 1);
   }
   else if (Ref.substr(skip).starts_with("url(#")) {
      std::size_t i;
      skip += 5;
      for (i=0; ((skip + i) < Ref.size()) and (Ref[skip+i] != ')'); i++);
      return Ref.substr(skip, i);
   }
   else return Ref.substr(skip);
}

//********************************************************************************************************************

static XTag * find_href_tag(extSVG *Self, std::string_view Ref)
{
   auto ref = uri_name(Ref);
   if (not ref.empty()) {
      if (auto tag = Self->IDs.find(ref); tag != Self->IDs.end()) {
         return tag->second;
      }
   }
   return nullptr;
}

//********************************************************************************************************************
// Returns the definition name under which a filter can draw the element with the ID of Name.  An <image> may already
// hold its own ID as a paint, in which case the vector that draws it is registered under an alias.

static std::string filter_source_name(extSVG *Self, std::string_view Name)
{
   auto alias = filter_source_alias(Name);
   if (Self->Scene->findDef(alias, nullptr) IS ERR::Okay) return alias;
   return std::string(Name);
}

/*********************************************************************************************************************
** Converts a SVG time string into seconds.
**
** Full clock example:  50:00:10.25 = 50 hours, 10 seconds and 250 milliseconds
** Partial clock value: 00:10.5 = 10.5 seconds = 10 seconds and 500 milliseconds
** Time count values:
**  3.2h    = 3.2 hours = 3 hours and 12 minutes
**  45min   = 45 minutes
**  30s     = 30 seconds
**  5ms     = 5 milliseconds
**  12.467  = 12 seconds and 467 milliseconds
*/

static std::optional<double> read_clock_tail(std::string_view Tail, double First)
{
   const auto end = Tail.data() + Tail.size();
   double second;
   const auto [next, error] = std::from_chars(Tail.data(), end, second);
   if ((error != std::errc()) or (second < 0) or (second >= 60) or not std::isfinite(second)) return std::nullopt;

   const auto partial = std::abs(First) * 60 + second;
   if (next IS end) return std::copysign(partial, First); // mm:ss
   if (*next != ':') return std::nullopt;

   double seconds;
   const auto [last, result] = std::from_chars(next + 1, end, seconds);
   if ((result != std::errc()) or (last != end) or (seconds < 0) or (seconds >= 60) or not std::isfinite(seconds)) {
      return std::nullopt;
   }
   return std::copysign(partial * 60 + seconds, First); // hh:mm:ss
}

static double read_time(std::string_view Value)
{
   while (not Value.empty() and (unsigned(Value.front()) <= 0x20)) Value.remove_prefix(1);
   while (not Value.empty() and (unsigned(Value.back()) <= 0x20)) Value.remove_suffix(1);
   if (Value.empty()) return 0;

   const auto end = Value.data() + Value.size();
   double number;
   const auto [next, error] = std::from_chars(Value.data(), end, number);
   if (error != std::errc()) return 0;
   if ((next != end) and (*next IS ':')) {
      return read_clock_tail(Value.substr(next - Value.data() + 1), number).value_or(0.0);
   }
   if (Value.ends_with("h")) return number * 3600;
   if (Value.ends_with("min")) return number * 60;
   if (Value.ends_with("ms")) return number / 1000;
   return number;
}

//********************************************************************************************************************
// Designed for reading unit values such as '50%' and '6px'.  The returned value is scaled to pixels.

static std::optional<double> try_read_unit(std::string_view &Value)
{
   const double dpi = 96.0; // TODO: Needs to be derived from the display

   std::size_t i = 0;
   while ((i < Value.size()) and (unsigned(Value[i]) <= 0x20)) i++;
   if (i > 0) Value.remove_prefix(i);

   double fv;
   auto [ ptr, error ] = std::from_chars(Value.data(), Value.data() + Value.size(), fv);

   if (error IS std::errc()) {
      Value.remove_prefix(ptr - Value.data());

      if (Value.starts_with('%')) {
         Value.remove_prefix(1);
         return fv * 0.01;
      }
      else if (Value.starts_with("em")) { Value.remove_prefix(2); return fv * 12.0 * (4.0 / 3.0); } // Multiply the current font's pixel height by the provided em value
      else if (Value.starts_with("ex")) { Value.remove_prefix(2); return fv * 6.0 * (4.0 / 3.0); } // As for em, but multiple by the pixel height of the 'x' character.  If no x character, revert to 0.5em
      else if (Value.starts_with("in")) { Value.remove_prefix(2); return fv * dpi; } // Inches
      else if (Value.starts_with("cm")) { Value.remove_prefix(2); return fv * (1.0 / 2.54) * dpi; } // Centimetres
      else if (Value.starts_with("mm")) { Value.remove_prefix(2); return fv * (1.0 / 25.4) * dpi; } // Millimetres
      else if (Value.starts_with("pt")) { Value.remove_prefix(2); return fv * (4.0 / 3.0); } // Points.  A point is 4/3 of a pixel
      else if (Value.starts_with("pc")) { Value.remove_prefix(2); return fv * (4.0 / 3.0) * 12.0; } // Pica.  1 Pica is equal to 12 Points
      else if (Value.starts_with("px")) { Value.remove_prefix(2); return fv; } // Pixel

      return fv; // Default to 'px' / pixel
   }
   Value = std::string_view();
   return std::nullopt;
}

static double read_unit(std::string_view &Value)
{
   return try_read_unit(Value).value_or(DBL_MIN);
}

//********************************************************************************************************************
// This function forces all coordinates to be interpreted as relative when in BOUNDINGBOX mode.
//
// NOTE: It would be possible to deprecate this in future if the viewport host is given a viewbox area of (0 0 1 1)
// as it should be.

inline Unit parse_units(const std::string_view Value, VUNIT Units)
{
   auto v = std::string_view(Value);
   double num = read_unit(v);
   if (Units IS VUNIT::BOUNDING_BOX) return Unit(num, FD_SCALED);
   else return Unit(num);
}

//********************************************************************************************************************

inline std::string_view next_value(const std::string_view Value)
{
   std::size_t i = 0;
   while ((i < Value.size()) and ((Value[i] <= 0x20) or (Value[i] IS ',') or (Value[i] IS '(') or (Value[i] IS ')'))) i++;
   return std::string_view(Value.data() + i, Value.size() - i);
}

//********************************************************************************************************************
// The parser will break once the string value terminates, or an invalid character is encountered.  Parsed characters
// include: 0 - 9 , ( ) - + SPACE

template <class T = double> std::string_view read_numseq(std::string_view String, std::initializer_list<T *> Value)
{
   for (T *v : Value) {
      String = next_value(String);
      if (String.empty()) return String;

      auto start = String.data();
      if (String.starts_with('+')) {
         if ((String.size() IS 1) or (String[1] IS '-')) return String;
         start++;
      }
      T num;
      auto [ next, error ] = std::from_chars(start, String.data() + String.size(), num);
      if (error != std::errc()) return String;
      String = std::string_view(next, String.data() + String.size() - next);
      *v = num;
   }

   return String;
}

//********************************************************************************************************************
// Reads a bounded list of finite numbers separated by whitespace or commas.  Rejects units, empty entries and
// excess arguments so that an authored transform can be accepted or rejected as a whole.

static int read_transform_numbers(std::string_view Value, std::span<double> Numbers)
{
   int count = 0;
   Value = kt::font_traits::trim(Value);
   while (not Value.empty()) {
      if (count IS std::ssize(Numbers)) return -1;
      if (Value.starts_with('+')) {
         Value.remove_prefix(1);
         if (Value.empty() or Value.starts_with('-')) return -1;
      }

      auto &number = Numbers[count++];
      const auto [end, error] = std::from_chars(Value.data(), Value.data() + Value.size(), number);
      if ((error != std::errc()) or (not std::isfinite(number))) return -1;
      const auto tail = Value.substr(end - Value.data());
      Value = kt::font_traits::trim(tail);
      if (Value.empty()) break;
      if (Value.starts_with(',')) {
         Value = kt::font_traits::trim(Value.substr(1));
         if (Value.empty()) return -1;
      }
      else if (Value.data() IS tail.data()) return -1;
   }
   return count;
}

//********************************************************************************************************************
// Read a sequence of doubles from a string.  Commas, parenthesis and whitespace is ignored.

template<class T = double> kt::vector<T> read_array(const std::string &Value, int Limit = 0x7fffffff)
{
   kt::vector<T> result;

   if (iequals("none", Value)) return result;

   auto v = std::string_view(Value);
   while ((not v.empty()) and (std::ssize(result) < Limit)) {
      while ((not v.empty()) and ((v[0] <= 0x20) or (v[0] IS ',') or (v[0] IS '(') or (v[0] IS ')'))) v.remove_prefix(1);
      if (v.empty()) return result;

      auto num = read_unit(v);
      if (num IS DBL_MIN) return result;

      result.push_back(num);
   }

   return result;
}

//********************************************************************************************************************
// This function is called before fully parsing the document so that we can extract all tags making use of the
// 'id' attribute.

static void parse_ids(extSVG *Self, XTag &Tag)
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &name = Tag.Attribs[a].Name;
      if ((name.size() IS 2) and (name[0] IS 'i') and (name[1] IS 'd')) {
         if (Tag.Attribs[a].Value.empty()) continue;

         if (Self->IDs.contains(Tag.Attribs[a].Value)) break;
         Self->IDs.emplace(Tag.Attribs[a].Value, &Tag);
         break;
      }
   }

   for (auto &child : Tag.Children) {
      if (child.isTag()) {
         parse_ids(Self, child);
      }
   }
}

//********************************************************************************************************************
// SVG Parameters: an attribute value of the form "param(name) fallback" is substituted with the value of the named
// parameter, or the fallback if the parameter is undefined.  Only values that start with "param(" are recognised.
// Values may also contain deferred references from CSS env() (see PARAM_REF_OPEN), which are substituted wherever
// they appear in the value.

// Only XML white-space is trimmed; other C0 characters belong to deferred references.

static bool is_ws(char C) noexcept { return (C IS ' ') or (C IS '\t') or (C IS '\n') or (C IS '\r'); }

static std::string_view trim_ws(std::string_view Value) noexcept
{
   while ((not Value.empty()) and is_ws(Value.front())) Value.remove_prefix(1);
   while ((not Value.empty()) and is_ws(Value.back())) Value.remove_suffix(1);
   return Value;
}

static std::string_view next_xml_word(std::string_view &Value) noexcept
{
   Value = trim_ws(Value);
   const auto word = Value.substr(0, Value.find_first_of(" \t\r\n"));
   Value.remove_prefix(word.size());
   return word;
}

//********************************************************************************************************************

// Returns the local name of an attribute in a Kōtuku namespace, or an empty view if the attribute is not in one.

static std::string_view kotuku_attrib(extSVG *Self, const XTag &Tag, std::string_view Name) noexcept
{
   const auto colon = Name.find(':');
   if ((colon IS std::string_view::npos) or (colon IS 0)) return { };

   uint32_t uri;
   if (Self->XML->resolvePrefix(Name.substr(0, colon), Tag.ID, &uri) != ERR::Okay) return { };
   if ((uri != glKotukuSVGNamespace) and (uri != glKotukuNamespace)) return { };
   return Name.substr(colon + 1);
}

static const std::string * find_kotuku_attrib(extSVG *Self, const XTag &Tag, std::string_view Name)
{
   for (size_t i = 1; i < Tag.Attribs.size(); i++) {
      const auto &attribute = Tag.Attribs[i];
      if (kotuku_attrib(Self, Tag, attribute.Name) IS Name) return &attribute.Value;
   }
   return nullptr;
}

//********************************************************************************************************************
// True for attributes that any element can carry and that have no effect on how it is drawn, so are not reported if
// they aren't processed.  This includes attributes from the namespaces of other applications, e.g. 'inkscape:label'.
// The xvg prefix is never ignored because it could be missing its namespace declaration.

static bool is_general_attrib(extSVG *Self, const XTag &Tag, std::string_view Name) noexcept
{
   if (Name.find(':') != std::string_view::npos) {
      return (not Name.starts_with("xvg:")) and kotuku_attrib(Self, Tag, Name).empty();
   }

   return (Name IS "class") or (Name IS "xmlns") or (Name IS "lang") or (Name IS "role") or (Name IS "tabindex") or
      (Name IS "focusable") or Name.starts_with("data-") or Name.starts_with("aria-");
}

//********************************************************************************************************************

static bool is_required_params_attrib(std::string_view Name) noexcept
{
   return Name.ends_with(":requiredParams") and (Name.size() > std::string_view(":requiredParams").size());
}

static bool is_xvg_if_attrib(std::string_view Name) noexcept
{
   return Name.ends_with(":if") and (Name.size() > 3);
}

//********************************************************************************************************************

static bool is_svg_condition_attrib(uint32_t Hash) noexcept
{
   return (Hash IS SVF_requiredFeatures) or (Hash IS SVF_requiredExtensions) or (Hash IS SVF_systemLanguage);
}

static bool is_conditional_attrib(std::string_view Name) noexcept
{
   return is_required_params_attrib(Name) or is_xvg_if_attrib(Name) or is_svg_condition_attrib(strhash(Name));
}

static bool passes_xvg_condition(extSVG *Self, const XTag &Tag, const ParamScope *Scope)
{
   if (Self->HasXvgConditions and not Self->GeneratedTags.contains(Tag.ID)) {
      for (size_t a=1; a < Tag.Attribs.size(); ++a) {
         const auto &attrib = Tag.Attribs[a];
         if (is_xvg_if_attrib(attrib.Name) and (kotuku_attrib(Self, Tag, attrib.Name) IS "if")) {
            if (not eval_xvg_if(Self, Scope, attrib.Value, Tag.LineNo)) return false;
         }
      }
   }
   return true;
}

//********************************************************************************************************************

static bool can_substitute_param(std::string_view Name) noexcept
{
   return (Name != "id") and (not is_required_params_attrib(Name));
}

//********************************************************************************************************************

static bool is_param_value(std::string_view Value) noexcept
{
   if (Value.find_first_of(std::string_view("\x01\x04", 2)) != std::string_view::npos) return true;
   return trim_ws(Value).starts_with("param(");
}

//********************************************************************************************************************
// Parameter names are shared with CSS env(--name), so a leading '--' is not part of the name.

static std::string_view param_key(std::string_view Name) noexcept
{
   if (Name.starts_with("--")) Name.remove_prefix(2);
   return Name;
}

// The editor must be able to pass every declared key back through SetKey().

static bool valid_param_key(std::string_view Key) noexcept
{
   if (Key.empty()) return false;
   for (unsigned char ch : Key) {
      if ((ch <= 0x20) or (ch IS '(') or (ch IS ')')) return false;
   }
   return true;
}

//********************************************************************************************************************
// Locates the deferred reference that opens at Pos.  Returns the index of its PARAM_REF_CLOSE, or npos if the
// encoding is malformed.  Name and Fallback receive the parts; HasFallback is false if no fallback was given.

static size_t parse_param_ref(std::string_view Value, size_t Pos, std::string_view &Name, std::string_view &Fallback,
   bool &HasFallback) noexcept
{
   int depth = 0;
   size_t separator = std::string_view::npos;
   for (size_t i = Pos; i < Value.size(); i++) {
      if (Value[i] IS PARAM_REF_OPEN) depth++;
      else if ((Value[i] IS PARAM_REF_FALLBACK) and (depth IS 1) and (separator IS std::string_view::npos)) {
         separator = i;
      }
      else if ((Value[i] IS PARAM_REF_CLOSE) and (--depth IS 0)) {
         HasFallback = separator != std::string_view::npos;
         Name = Value.substr(Pos + 1, (HasFallback ? separator : i) - Pos - 1);
         Fallback = HasFallback ? Value.substr(separator + 1, i - separator - 1) : std::string_view{};
         return i;
      }
   }
   return std::string_view::npos;
}


//********************************************************************************************************************
// Locates the deferred custom property reference that opens at Pos (see CP_REF_OPEN).  Returns the index of its
// CP_REF_CLOSE, or npos if the encoding is malformed.

struct CustomPropRef {
   std::string_view name, value, fallback;
   int decl_id = 0;
   bool has_value = false, has_fallback = false;
};

static size_t parse_custom_prop_ref(std::string_view Value, size_t Pos, CustomPropRef &Ref) noexcept
{
   constexpr auto npos = std::string_view::npos;
   int depth = 0;
   size_t id = npos, value = npos, fallback = npos;
   for (size_t i = Pos; i < Value.size(); i++) {
      switch (Value[i]) {
         case CP_REF_OPEN: depth++; break;
         case CP_REF_ID:       if ((depth IS 1) and (id IS npos)) id = i; break;
         case CP_REF_VALUE:    if ((depth IS 1) and (value IS npos)) value = i; break;
         case CP_REF_FALLBACK: if ((depth IS 1) and (fallback IS npos)) fallback = i; break;
         case CP_REF_CLOSE:
            if (--depth IS 0) {
               if (id IS npos) return npos;
               Ref.name = Value.substr(Pos + 1, id - Pos - 1);
               auto id_text = Value.substr(id + 1, std::min({ value, fallback, i }) - id - 1);
               std::from_chars(id_text.data(), id_text.data() + id_text.size(), Ref.decl_id);
               Ref.has_value = value != npos;
               if (Ref.has_value) Ref.value = Value.substr(value + 1, std::min(fallback, i) - value - 1);
               Ref.has_fallback = fallback != npos;
               if (Ref.has_fallback) Ref.fallback = Value.substr(fallback + 1, i - fallback - 1);
               return i;
            }
            break;
      }
   }
   return npos;
}

//********************************************************************************************************************
// Declaration blocks are consumed by the metadata pass, before styles, queries or lets can interpret their text.

static XvgParamDecl & param_entry(extSVG *Self, std::string_view Name)
{
   if (auto it = Self->ParamIndex.find(Name); it != Self->ParamIndex.end()) return Self->ParamDecls[it->second];
   Self->ParamIndex.emplace(std::string(Name), Self->ParamDecls.size());
   auto &entry = Self->ParamDecls.emplace_back();
   entry.Name = Name;
   return entry;
}

static bool parse_param_number(std::string_view Value, double &Number) noexcept
{
   auto text = trim_ws(Value);
   if (text.empty()) return false;
   if (text.starts_with('+') and not text.starts_with("+-")) text.remove_prefix(1);
   auto end = text.data() + text.size();
   auto result = std::from_chars(text.data(), end, Number);
   return (result.ec IS std::errc()) and (result.ptr IS end) and std::isfinite(Number);
}

static bool parse_param_bool(std::string_view Value, bool &Result) noexcept
{
   auto text = trim_ws(Value);
   if (iequals(text, "true") or (text IS "1") or iequals(text, "yes") or iequals(text, "on")) {
      Result = true;
      return true;
   }
   if (iequals(text, "false") or (text IS "0") or iequals(text, "no") or iequals(text, "off")) {
      Result = false;
      return true;
   }
   return false;
}

static void collect_document_params(extSVG *Self, const XTag &Block, std::string_view Group)
{
   svg_log log("XVG");
   for (auto &tag : Block.Children) {
      if (svg_tag_is(tag, SVF_kotuku_group)) {
         auto label = tag.attrib("label");
         collect_document_params(Self, tag, label ? std::string_view(*label) : Group);
         continue;
      }
      if (not svg_tag_is(tag, SVF_kotuku_param)) continue;

      auto name = tag.attrib("name");
      auto key = name ? param_key(trim_ws(*name)) : std::string_view();
      if (not valid_param_key(key)) {
         log.warning("<xvg:param> requires a valid name @ line %d.", tag.LineNo);
         continue;
      }
      auto &param = param_entry(Self, key);
      if (param.Declared) {
         log.warning("Duplicate parameter '%s' @ line %d.", param.Name.c_str(), tag.LineNo);
         continue;
      }
      param.Declared = true;
      param.LineNo = tag.LineNo;
      param.Group = Group;
      if (auto type = tag.attrib("type")) {
         if (*type IS "color") param.Type = "colour";
         else if ((*type IS "string") or (*type IS "number") or (*type IS "int") or (*type IS "bool") or
                  (*type IS "colour") or (*type IS "image") or (*type IS "paint")) param.Type = *type;
         else log.warning("Unknown parameter type '%s' @ line %d.", type->c_str(), tag.LineNo);
      }
      if (auto value = tag.attrib("default")) {
         param.Default = *value;
         if ((param.Type IS "number") or (param.Type IS "int")) {
            double number;
            if (not parse_param_number(*value, number)) {
               log.warning("Invalid default '%s' for numeric parameter '%s' @ line %d.",
                  value->c_str(), param.Name.c_str(), tag.LineNo);
            }
         }
         else if (param.Type IS "bool") {
            bool flag;
            if (not parse_param_bool(*value, flag)) {
               log.warning("Invalid default '%s' for boolean parameter '%s' @ line %d.",
                  value->c_str(), param.Name.c_str(), tag.LineNo);
            }
         }
         else if (param.Type IS "paint") {
            // References cannot be checked here because the document's definitions have not been parsed.
            const auto paint = trim_ws(*value);
            if ((paint.find("url(") IS paint.npos) and (vec::CheckPainterList(nullptr, paint) != ERR::Okay)) {
               log.warning("Invalid default '%s' for paint parameter '%s' @ line %d.",
                  value->c_str(), param.Name.c_str(), tag.LineNo);
            }
         }
      }
      if (auto label = tag.attrib("label")) param.Label = *label;
      if (auto desc = tag.attrib("desc")) param.Desc = *desc;
      if (auto group = tag.attrib("group")) param.Group = *group;
      if (auto pattern = tag.attrib("pattern")) param.Pattern = *pattern;
      if (auto strict = tag.attrib("strict")) param.Strict = not iequals(*strict, "false");
      if (auto alpha = tag.attrib("alpha")) param.Alpha = not iequals(*alpha, "false");
      if (auto hidden = tag.attrib("hidden")) param.Hidden = iequals(*hidden, "true");
      if (auto clamp = tag.attrib("clamp")) param.Clamp = iequals(*clamp, "true");
      if (auto expr = tag.attrib("expr")) {
         if (trim_ws(*expr).empty()) log.warning("<xvg:param> expr cannot be empty @ line %d.", tag.LineNo);
         else param.Expr = *expr;
      }

      auto hint = [&](const char *Field, bool Positive = false) -> std::optional<double> {
         if (auto value = tag.attrib(Field)) {
            double number;
            if (parse_param_number(*value, number) and (not Positive or (number > 0))) return number;
            log.warning("Invalid parameter %s '%s' @ line %d.", Field, value->c_str(), tag.LineNo);
         }
         return {};
      };
      param.Min = hint("min");
      param.Max = hint("max");
      param.Step = hint("step", true);
      if (param.Min and param.Max and (*param.Min > *param.Max)) {
         log.warning("Parameter minimum exceeds maximum @ line %d.", tag.LineNo);
         param.Min.reset();
         param.Max.reset();
      }

      bool has_options = false;
      for (auto &option : tag.Children) {
         if (not svg_tag_is(option, SVF_kotuku_option)) continue;
         has_options = true;
         if (auto value = option.attrib("value")) {
            auto label = option.attrib("label");
            param.Options.push_back({ *value, label ? *label : *value });
         }
         else log.warning("<xvg:option> requires a value @ line %d.", option.LineNo);
      }
      auto values = tag.attrib("values");
      if (values and not has_options) {
         std::string_view list(*values);
         while (not list.empty()) {
            auto comma = list.find(',');
            auto value = trim_ws(list.substr(0, comma));
            if (not value.empty()) param.Options.push_back({ std::string(value), std::string(value) });
            if (comma IS std::string_view::npos) break;
            list.remove_prefix(comma+1);
         }
      }
   }
}

//********************************************************************************************************************
// These hints describe references only. Inferred fallbacks must never define a key or override another reference.

static void infer_param(extSVG *Self, std::string_view Name, std::string_view Attribute,
   std::optional<std::string_view> Fallback, bool Numeric)
{
   auto &param = param_entry(Self, Name);
   if (param.Declared) return;
   if (Fallback and not param.Default) param.Default = *Fallback;
   if (Numeric) param.Type = "number";
   if (param.Type != "string") return;

   auto text = trim_ws(Fallback.value_or(""));
   if (iequals(text, "none") or iequals(text.substr(0, 4), "url(")) return;
   switch (strhash(Attribute)) {
      case SVF_fill: case SVF_stroke: case SVF_stop_color: case SVF_flood_color: case SVF_lighting_color:
         param.Type = "colour";
         return;
   }
   if (text.empty() or ((text.front() != '#') and not xvg_name_start_char(text.front()))) return;
   if (xvg_colour_literal(text)) {
      VectorPainter painter;
      std::string_view tail;
      if ((!vec::ReadPainter(nullptr, text, &painter, &tail)) and tail.empty()) param.Type = "colour";
   }
}

//********************************************************************************************************************

static void append_json_string(std::string &Output, std::string_view Value)
{
   constexpr char hex[] = "0123456789abcdef";
   Output += '"';
   for (unsigned char ch : Value) {
      if (ch < 0x20) {
         Output += "\\u00";
         Output += hex[ch >> 4];
         Output += hex[ch & 15];
      }
      else {
         if ((ch IS '"') or (ch IS '\\')) Output += '\\';
         Output += char(ch);
      }
   }
   Output += '"';
}

static void build_param_schema(extSVG *Self)
{
   if (Self->ParamNames.empty()) return;
   auto &json = Self->ParamSchemaJSON;
   json = R"({"version":1,"params":[)";
   auto append = [&](const XvgParamDecl &Param) {
      if (json.back() != '[') json += ',';
      json += R"({"name":)";
      append_json_string(json, Param.Name);
      json += R"(,"type":)";
      append_json_string(json, Param.Type);
      json += Param.Declared ? R"(,"declared":true)" : R"(,"declared":false)";
      auto field = [&](std::string_view Key, std::string_view Value) {
         json += Key;
         append_json_string(json, Value);
      };
      auto number = [&](std::string_view Key, const std::optional<double> &Value) {
         if (not Value) return;
         char buffer[64];
         auto result = std::to_chars(buffer, buffer + sizeof(buffer), *Value);
         json += Key;
         json.append(buffer, result.ptr);
      };
      if (Param.Default) field(R"(,"default":)", *Param.Default);
      if (not Param.Label.empty()) field(R"(,"label":)", Param.Label);
      if (not Param.Desc.empty()) field(R"(,"desc":)", Param.Desc);
      if (not Param.Group.empty()) field(R"(,"group":)", Param.Group);
      if (not Param.Pattern.empty()) field(R"(,"pattern":)", Param.Pattern);
      if (Param.Hidden) json += R"(,"hidden":true)";
      if (Param.Type IS "colour") json += Param.Alpha ? R"(,"alpha":true)" : R"(,"alpha":false)";
      number(R"(,"min":)", Param.Min);
      number(R"(,"max":)", Param.Max);
      number(R"(,"step":)", Param.Step);
      if (Param.Clamp and ((Param.Type IS "number") or (Param.Type IS "int")) and (Param.Min or Param.Max)) {
         json += R"(,"clamp":true)";
      }
      if (not Param.Options.empty()) {
         json += Param.Strict ? R"(,"strict":true)" : R"(,"strict":false)";
         json += R"(,"options":[)";
         for (auto &option : Param.Options) {
            if (json.back() != '[') json += ',';
            field(R"({"value":)", option.Value);
            field(R"(,"label":)", option.Label);
            json += '}';
         }
         json += ']';
      }
      json += '}';
   };

   for (auto &param : Self->ParamDecls) {
      if (param.Declared) append(param);
   }
   for (auto &name : Self->ParamNames) {
      auto &param = param_entry(Self, name);
      if (not param.Declared) append(param);
   }
   json += "]}";
}

//********************************************************************************************************************
// Splits a param() expression into its name and fallback.  Returns false if the name is malformed, in which case the
// fallback still applies.

static bool parse_param_value(std::string_view Value, std::string_view &Name, std::string_view &Fallback) noexcept
{
   Name = {};
   Fallback = {};

   Value = trim_ws(Value);
   if (not Value.starts_with("param(")) return false;
   Value.remove_prefix(6);

   auto end = Value.find(')');
   if (end IS std::string_view::npos) return false;

   Fallback = trim_ws(Value.substr(end + 1));
   Name = param_key(trim_ws(Value.substr(0, end)));

   for (auto ch : Name) {
      if ((unsigned(ch) <= 0x20) or (ch IS '(')) { Name = {}; break; }
   }

   return not Name.empty();
}

//********************************************************************************************************************
// Restore CSS syntax for nested fallbacks so the schema never exposes the cascade's internal control bytes.

static std::string param_fallback_text(std::string_view Text)
{
   std::string result;
   for (size_t i = 0; i < Text.size(); ++i) {
      if (Text[i] IS PARAM_REF_OPEN) result += "env(--";
      else if (Text[i] IS PARAM_REF_FALLBACK) result += ", ";
      else if (Text[i] IS PARAM_REF_CLOSE) result += ')';
      else if (Text[i] IS CP_REF_OPEN) {
         CustomPropRef ref;
         auto end = parse_custom_prop_ref(Text, i, ref);
         if (end IS std::string_view::npos) break;
         result += "var(";
         result += ref.name;
         if (ref.has_fallback) result += ", " + param_fallback_text(ref.fallback);
         result += ')';
         i = end;
      }
      else if ((Text[i] IS CP_REF_CLOSE) or (Text[i] IS CP_REF_FALLBACK)) break;
      else result += Text[i];
   }
   return result;
}

// Calls Function with the name of every parameter that Value references: a whole-value param() and each deferred
// reference, including those nested in fallbacks.

template <class T> static void for_each_param_name(std::string_view Value, T Function, extSVG *Self = nullptr,
   std::string_view Attribute = {})
{
   std::string_view name, fallback;

   auto report = [&](bool HasFallback, bool Whole) {
      Function(name);
      if (not Self) return;
      // A component such as env(--red) inside rgb() does not have the type of the enclosing paint.
      auto attribute = Whole ? Attribute : std::string_view();
      if (HasFallback) infer_param(Self, name, attribute, param_fallback_text(trim_ws(fallback)), false);
      else infer_param(Self, name, attribute, {}, false);
   };

   Value = trim_ws(Value);
   if (parse_param_value(Value, name, fallback)) report(not fallback.empty(), true);

   // A param() carried by a custom property or fallback becomes a whole value once its reference is substituted.

   for (auto pos = Value.find_first_of(std::string_view("\x02\x06\x07", 3)); pos != std::string_view::npos;
        pos = Value.find_first_of(std::string_view("\x02\x06\x07", 3), pos + 1)) {
      auto nested = Value.substr(pos + 1);

      if (parse_param_value(nested.substr(0, nested.find_first_of("\x03\x07\x08")), name, fallback)) {
         report(not fallback.empty(), false);
      }
   }

   for (auto pos = Value.find(PARAM_REF_OPEN); pos != std::string_view::npos;
        pos = Value.find(PARAM_REF_OPEN, pos + 1)) {
      bool has_fallback;
      auto end = parse_param_ref(Value, pos, name, fallback, has_fallback);
      if ((end != std::string_view::npos) and (not name.empty())) {
         report(has_fallback, (pos IS 0) and (end+1 IS Value.size()));
      }
   }
}

//********************************************************************************************************************
// Lookup order: instance overrides, document expressions, SetKey(), Path query string and declared defaults.

static const std::string * find_param(extSVG *Self, const ParamScope *Scope, std::string_view Name,
   const SVGDerivedParams *Derived, XvgValueKind *Kind) noexcept
{
   if (Kind) *Kind = XvgValueKind::AUTO;

   if (Scope) {
      if (auto it = Scope->Values.find(Name); it != Scope->Values.end()) {
         if (not it->second) return nullptr;
         if (Kind) *Kind = declared_value_kind(Self, Name, *it->second);
         return &*it->second;
      }
   }

   const auto &derived = Derived ? *Derived : Self->DerivedParams;
   if (auto it = derived.find(Name); it != derived.end()) {
      if (not it->second) return nullptr;
      if (Kind) *Kind = it->second->Kind;
      return &it->second->Text;
   }

   if (auto it = Self->Params.find(Name); it != Self->Params.end()) return &it->second;
   if (auto it = Self->QueryParams.find(Name); it != Self->QueryParams.end()) return &it->second;

   if (auto it = Self->ParamIndex.find(Name); it != Self->ParamIndex.end()) {
      auto &param = Self->ParamDecls[it->second];
      if (param.Declared and param.Default) return &*param.Default;
   }

   return nullptr;
}

// Values are split before decoding, so percent escapes can represent separators or white-space.

enum class ParamTestOp { DEFINED, UNDEFINED, EQUAL, UNEQUAL };

struct ParamTest {
   ParamTestOp op;
   std::string_view name;
   std::vector<std::string> values;
};

static std::string percent_decode(std::string_view Value);

static bool parse_required_params(std::string_view Value, std::vector<ParamTest> &Tests)
{
   for (auto word = next_xml_word(Value); not word.empty(); word = next_xml_word(Value)) {
      const auto equals = word.find('=');
      auto name = word.substr(0, equals);
      auto op = ParamTestOp::DEFINED;

      if (equals IS std::string_view::npos) {
         if (name.starts_with('!')) {
            name.remove_prefix(1);
            op = ParamTestOp::UNDEFINED;
         }
      }
      else if (name.ends_with('!')) {
         name.remove_suffix(1);
         op = ParamTestOp::UNEQUAL;
      }
      else op = ParamTestOp::EQUAL;

      name = param_key(name);
      if (name.empty() or std::ranges::any_of(name, [](char Ch) {
         return (unsigned(Ch) <= 0x20) or (Ch IS '(') or (Ch IS ')') or (Ch IS '!') or (Ch IS ',');
      })) return false;

      auto &test = Tests.emplace_back(ParamTest{ op, name, {} });
      if (equals != std::string_view::npos) {
         auto values = word.substr(equals + 1);
         if (values.find('=') != std::string_view::npos) return false;

         while (true) {
            auto comma = values.find(',');
            test.values.push_back(percent_decode(values.substr(0, comma)));
            if (comma IS std::string_view::npos) break;
            values.remove_prefix(comma + 1);
         }
      }
   }

   return not Tests.empty();
}

static bool required_params_pass(extSVG *Self, const ParamScope *Scope, std::string_view Value)
{
   std::vector<ParamTest> tests;
   if (not parse_required_params(Value, tests)) return false;

   for (auto &test : tests) {
      auto actual = find_param(Self, Scope, test.name);
      switch (test.op) {
         case ParamTestOp::DEFINED:
            if (not actual) return false;
            break;
         case ParamTestOp::UNDEFINED:
            if (actual) return false;
            break;
         case ParamTestOp::EQUAL:
            if ((not actual) or (std::ranges::find(test.values, *actual) IS test.values.end())) return false;
            break;
         case ParamTestOp::UNEQUAL:
            if ((actual) and (std::ranges::find(test.values, *actual) != test.values.end())) return false;
            break;
      }
   }

   return true;
}

//********************************************************************************************************************
// Substitutes every deferred reference in Value, appending the result to Output.  Returns false if a reference has
// no value and no fallback, in which case the attribute must be erased.

static bool resolve_param_refs(extSVG *Self, std::string_view Value, const ParamScope *Scope, std::string &Output);

// Inside a <use> instance, a custom property declared outside the referenced content takes the instance's value, and
// is undefined if the instance has none.  Otherwise the document value applies.  The fallback is used if the chosen
// value is undefined or cannot be resolved.

static bool resolve_custom_prop_ref(extSVG *Self, const CustomPropRef &Ref, const ParamScope *Scope,
   std::string &Output)
{
   if ((Scope) and (Scope->Instance) and (not Scope->InstanceIDs.contains(Ref.decl_id))) {
      if (auto it = Scope->CustomProps.find(Ref.name); it != Scope->CustomProps.end()) {
         Output.append(it->second);
         return true;
      }
   }
   else if (Ref.has_value) {
      std::string value;
      if (resolve_param_refs(Self, Ref.value, Scope, value)) {
         Output.append(value);
         return true;
      }
   }

   if (Ref.has_fallback) return resolve_param_refs(Self, Ref.fallback, Scope, Output);
   return false;
}

static bool resolve_param_refs(extSVG *Self, std::string_view Value, const ParamScope *Scope, std::string &Output)
{
   size_t i = 0;
   while (i < Value.size()) {
      auto pos = Value.find_first_of(std::string_view("\x01\x04", 2), i);
      Output.append(Value.substr(i, pos - i));
      if (pos IS std::string_view::npos) break;

      size_t end;
      if (Value[pos] IS CP_REF_OPEN) {
         CustomPropRef ref;
         end = parse_custom_prop_ref(Value, pos, ref);
         if (end IS std::string_view::npos) return false;
         if (not resolve_custom_prop_ref(Self, ref, Scope, Output)) return false;
      }
      else {
         std::string_view name, fallback;
         bool has_fallback;
         end = parse_param_ref(Value, pos, name, fallback, has_fallback);
         if (end IS std::string_view::npos) return false;

         if (auto value = find_param(Self, Scope, name)) Output.append(*value);
         else if ((not has_fallback) or (not resolve_param_refs(Self, fallback, Scope, Output))) return false;
      }
      i = end + 1;
   }
   return true;
}

//********************************************************************************************************************
// Identifies the source of the first non-empty contribution to the expansion of Value.  A supplied value is inserted
// once, so a leading "param(" within it must not be interpreted as a whole-value expression.  References that expand
// to nothing (e.g. an empty fallback) are passed over.  Custom property references count as authored text, because
// they are the means by which a whole param() expression is carried.

enum class LEAD : uint8_t { NONE, VALUE, TEXT };

static LEAD leading_source(extSVG *Self, std::string_view Value, const ParamScope *Scope) noexcept
{
   size_t i = 0;
   while (i < Value.size()) {
      if (is_ws(Value[i])) { i++; continue; }
      if (Value[i] != PARAM_REF_OPEN) return LEAD::TEXT;

      std::string_view name, fallback;
      bool has_fallback;
      const auto end = parse_param_ref(Value, i, name, fallback, has_fallback);
      if (end IS std::string_view::npos) return LEAD::TEXT;

      if (auto value = find_param(Self, Scope, name)) {
         if (not trim_ws(*value).empty()) return LEAD::VALUE;
      }
      else if (has_fallback) {
         if (auto lead = leading_source(Self, fallback, Scope); lead != LEAD::NONE) return lead;
      }
      i = end + 1;
   }
   return LEAD::NONE;
}

// Returns the substituted value, or nullopt if the attribute must be erased (no value and no fallback).  An authored
// param() only applies to a whole value, whereas deferred references are substituted anywhere.

static std::optional<std::string> resolve_param_value(extSVG *Self, std::string_view Value, const ParamScope *Scope)
{
   // Returns true if Value was a param() expression that resolved; otherwise Value becomes its fallback.
   auto whole_param = [&](std::string_view &Value, std::string &Result) -> bool {
      std::string_view name, fallback;
      if (parse_param_value(Value, name, fallback)) {
         if (auto value = find_param(Self, Scope, name)) { Result = *value; return true; }
      }
      Value = fallback; // Also applies to a malformed name
      return false;
   };

   std::string result;
   const bool authored_param = trim_ws(Value).starts_with("param(");
   if (authored_param and whole_param(Value, result)) return result;

   // A param() can also arrive whole through a custom property, e.g. '--a: param(x) red; fill: var(--a)'.

   std::string expanded;
   if (Value.find_first_of(std::string_view("\x01\x04", 2)) != std::string_view::npos) {
      const bool carried = (not authored_param) and (leading_source(Self, Value, Scope) != LEAD::VALUE);
      if (not resolve_param_refs(Self, Value, Scope, expanded)) return std::nullopt;
      Value = expanded;
      if (carried and trim_ws(Value).starts_with("param(") and whole_param(Value, result)) return result;
   }

   if (Value.empty()) return std::nullopt;
   return std::string(Value);
}

//********************************************************************************************************************

static bool is_xvg_expr_attrib(extSVG *Self, const XTag &Tag, std::string_view Name)
{
   if (not Self->HasXvgNamespace) return false;
   if (is_xvg_if_attrib(Name)) return kotuku_attrib(Self, Tag, Name) IS "if";
   return (Name IS "expr") and (svg_tag_is(Tag, SVF_kotuku_let) or svg_tag_is(Tag, SVF_kotuku_param));
}

static bool is_xvg_avt(extSVG *Self, const XTag &Tag, const XMLAttrib &Attrib, size_t Index)
{
   if (not Self->HasXvgNamespace or Self->GeneratedTags.contains(Tag.ID) or
       (Attrib.Value.find_first_of("{}") IS std::string::npos)) return false;
   if (auto css = Self->XvgCssStart.find(Tag.ID); (css != Self->XvgCssStart.end()) and (Index >= css->second)) {
      return false;
   }
   const auto &name = Attrib.Name;
   return (name != "style") and (name != "xmlns") and (not name.starts_with("xmlns:")) and
      can_substitute_param(name) and (not is_xvg_expr_attrib(Self, Tag, name));
}

static std::optional<std::string> resolve_svg_attribute(extSVG *Self, const XTag &Tag, const XMLAttrib &Attrib,
   size_t Index, const ParamScope *Scope)
{
   if (Self->GeneratedTags.contains(Tag.ID)) {
      auto css = Self->XvgCssStart.find(Tag.ID);
      if ((css IS Self->XvgCssStart.end()) or (Index < css->second)) return Attrib.Value;
   }
   if (is_xvg_avt(Self, Tag, Attrib, Index)) return eval_xvg_avt(Self, Scope, Attrib, Tag.LineNo);
   if (not is_xvg_expr_attrib(Self, Tag, Attrib.Name) and is_param_value(Attrib.Value)) {
      return resolve_param_value(Self, Attrib.Value, Scope);
   }
   return Attrib.Value;
}

//********************************************************************************************************************
// Rebuilds the attributes of a tag from its raw (unresolved) copy.  The 'id' attribute is never substituted because
// it must remain stable for href lookups.

static void resolve_tag_params(extSVG *Self, XTag &Tag, const kt::vector<XMLAttrib> &Raw, const ParamScope *Scope)
{
   kt::vector<XMLAttrib> attribs;
   attribs.reserve(Raw.size());
   attribs.push_back(Raw[0]);

   for (size_t a=1; a < Raw.size(); a++) {
      auto &attrib = Raw[a];
      if (can_substitute_param(attrib.Name)) {
         if (auto value = resolve_svg_attribute(Self, Tag, attrib, a, Scope)) {
            attribs.emplace_back(attrib.Name, *value);
         }
      }
      else attribs.push_back(attrib);
   }
   Tag.Attribs = std::move(attribs);
}

//********************************************************************************************************************
// Inline parameter expressions (a Kotuku extension): list-valued attributes may contain param(name) or
// param(name, fallback) as individual items, e.g. points="0,0 param(x, 10),20".  The fallback is bounded by the
// matching parenthesis.  Each expression is converted to a deferred reference (PARAM_REF_OPEN) so that it resolves
// with env() references in the parameter pass.  A value that starts with the legacy "param(name) fallback" form keeps
// whole-attribute semantics, but inline expressions within its fallback are still converted.

static bool supports_inline_params(std::string_view Name) noexcept
{
   switch (strhash(Name)) {
      case SVF_points: case SVF_values: case SVF_transform: case SVF_gradientTransform: case SVF_patternTransform:
         return true;
      default:
         return false;
   }
}

static bool is_ident_char(char C) noexcept
{
   return ((C >= 'a') and (C <= 'z')) or ((C >= 'A') and (C <= 'Z')) or ((C >= '0') and (C <= '9')) or
      (C IS '_') or (C IS '-');
}

// Returns the index just past the quoted literal that starts at Pos.  XML attribute values have no escape sequences.

static size_t skip_quoted(std::string_view Text, size_t Pos) noexcept
{
   const auto end = Text.find(Text[Pos], Pos + 1);
   return (end IS std::string_view::npos) ? Text.size() : end + 1;
}

static bool is_inline_param_call(std::string_view Text, size_t Pos) noexcept
{
   return Text.substr(Pos).starts_with("param(") and ((Pos IS 0) or (not is_ident_char(Text[Pos-1])));
}

//********************************************************************************************************************
// Locates the arguments of the param( call at Pos.  Returns the index of the matching parenthesis, or npos if it is
// unbalanced.  Comma receives the first top-level comma, or npos.

static size_t inline_param_args(std::string_view Text, size_t Pos, size_t &Comma) noexcept
{
   Comma = std::string_view::npos;
   int depth = 1;
   size_t i = Pos + 6;
   while (i < Text.size()) {
      const char c = Text[i];
      if ((c IS '"') or (c IS '\'')) { i = skip_quoted(Text, i); continue; }
      if (c IS '(') depth++;
      else if (c IS ')') { if (--depth IS 0) return i; }
      else if ((c IS ',') and (depth IS 1) and (Comma IS std::string_view::npos)) Comma = i;
      i++;
   }
   return std::string_view::npos;
}

//********************************************************************************************************************
// A legacy "param(name) fallback" at the start of a value keeps whole-value semantics.  This applies to an attribute
// value and to each value carried by a deferred CSS reference, e.g. '--t: param(t) translate(3,4)' read through
// var(--t), because those values are substituted whole before the legacy form is interpreted.  If such a prefix
// starts at Pos, it is copied to Output and the index following it is returned; otherwise Pos is returned.  The
// value is bounded by the next deferred-reference control character.  A legacy prefix without a closing parenthesis
// is copied to the end of the value unchanged, for the existing whole-value handling.

static size_t copy_legacy_param(std::string_view Text, size_t Pos, std::string &Output)
{
   auto start = Pos;
   while ((start < Text.size()) and is_ws(Text[start])) start++;
   if (not Text.substr(start).starts_with("param(")) return Pos;

   size_t comma;
   const auto close = inline_param_args(Text, start, comma);
   if ((close != std::string_view::npos) and (comma != std::string_view::npos)) return Pos; // Inline form

   auto limit = Text.find_first_of(std::string_view("\x01\x02\x03\x04\x05\x06\x07\x08", 8), start);
   if (limit IS std::string_view::npos) limit = Text.size();
   auto end = Text.substr(0, limit).find(')', start);
   end = (end IS std::string_view::npos) ? limit : end + 1;
   Output.append(Text.substr(Pos, end - Pos));
   return end;
}

// Appends Text to Output with each inline param() converted to a deferred reference.  Quoted literals are copied
// verbatim.  If Whole is true, Text is an attribute value whose leading legacy param() is retained, as is that of
// each value carried by a deferred CSS reference.  Returns false if an expression is malformed.

static bool encode_inline_params(std::string_view Text, std::string &Output, bool Whole)
{
   size_t i = Whole ? copy_legacy_param(Text, 0, Output) : 0;
   while (i < Text.size()) {
      const char c = Text[i];
      if ((c IS '"') or (c IS '\'')) {
         const auto end = skip_quoted(Text, i);
         Output.append(Text.substr(i, end - i));
         i = end;
      }
      else if (is_inline_param_call(Text, i)) {
         size_t comma;
         const auto close = inline_param_args(Text, i, comma);
         if (close IS std::string_view::npos) return false;

         const auto name = param_key(trim_ws(Text.substr(i + 6, std::min(comma, close) - i - 6)));
         if (name.empty()) return false;
         for (auto ch : name) {
            if ((uint8_t(ch) <= 0x20) or (std::string_view("(),'\"").find(ch) != std::string_view::npos)) {
               return false;
            }
         }

         Output.push_back(PARAM_REF_OPEN);
         Output.append(name);
         if (comma != std::string_view::npos) {
            Output.push_back(PARAM_REF_FALLBACK);
            const auto fallback = trim_ws(Text.substr(comma + 1, close - comma - 1));
            if (not encode_inline_params(fallback, Output, false)) return false;
         }
         Output.push_back(PARAM_REF_CLOSE);
         i = close + 1;
      }
      else {
         Output.push_back(Text[i++]);
         if (Whole and ((c IS PARAM_REF_FALLBACK) or (c IS CP_REF_VALUE) or (c IS CP_REF_FALLBACK))) {
            i = copy_legacy_param(Text, i, Output);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Converts the inline expressions of a supported attribute value.  Returns false if the value is malformed, in which
// case the attribute must be erased.

static bool apply_inline_params(std::string &Value)
{
   if (Value.find("param(") IS std::string::npos) return true;

   std::string output;
   if (not encode_inline_params(Value, output, true)) return false;
   Value = std::move(output);
   return true;
}

//********************************************************************************************************************
// Finds parameter references for a scoped definition and for document introspection.

template<class Callback>
static void for_each_svg_param_name(extSVG *Self, const XTag &Tag, const XMLAttrib &Attrib, size_t Index,
   Callback Report, bool &ReadsDynamicParams)
{
   auto expression = [&](std::string_view Expr) {
      for_each_xquery_param_name(Expr, Report, &ReadsDynamicParams);
      // A shared function or variable can depend on instance inputs through other declarations.
      if (Self->XQuery) {
         ReadsDynamicParams |= Self->XQuery->PrologReadsDynamicParams;
         for (const auto &name : Self->XQuery->PrologParams) Report(name);
      }
   };

   if (is_xvg_avt(Self, Tag, Attrib, Index)) {
      std::vector<XvgAvtSegment> segments;
      if (parse_xvg_avt(Attrib.Value, segments)) {
         for (auto &part : segments) {
            if (part.Expression) expression(part.Text);
         }
      }
   }
   else if (is_xvg_expr_attrib(Self, Tag, Attrib.Name)) expression(Attrib.Value);
   else if (can_substitute_param(Attrib.Name)) for_each_param_name(Attrib.Value, Report);
}

//********************************************************************************************************************
// After the cascade, keep unresolved parameter attributes and templates for <use> and ParseSymbol().

static void apply_document_params(extSVG *Self, objXML::TAGS &Tags)
{
   for (auto &tag : Tags) {
      if (not tag.isTag()) continue;

      bool warned = false, keep_raw = false;
      auto css = Self->XvgCssStart.find(tag.ID);
      const bool generated = Self->GeneratedTags.contains(tag.ID);
      auto erase = [&](size_t Index) {
         if ((css != Self->XvgCssStart.end()) and (Index < css->second)) --css->second;
         tag.Attribs.erase(tag.Attribs.begin() + Index);
      };
      for (int a=1; a < std::ssize(tag.Attribs); a++) {
         auto &attrib = tag.Attribs[a];
         if (generated and ((css IS Self->XvgCssStart.end()) or (size_t(a) < css->second))) continue;
         if (is_required_params_attrib(attrib.Name)) {
            if (kotuku_attrib(Self, tag, attrib.Name) IS "requiredParams") {
               std::vector<ParamTest> tests;
               if (parse_required_params(attrib.Value, tests)) {
                  for (auto &test : tests) Self->ConditionParamNames.emplace_back(test.name);
               }
               else if (not warned) {
                  svg_log(__FUNCTION__).warning("Malformed requiredParams @ line %d: %.60s", tag.LineNo,
                     attrib.Value.c_str());
                  warned = true;
               }
            }
            else svg_log(__FUNCTION__).trace("Ignoring '%s' outside a Kotuku namespace @ line %d.",
               attrib.Name.c_str(), tag.LineNo);
            continue;
         }

         if (is_xvg_expr_attrib(Self, tag, attrib.Name)) {
            if (is_xvg_if_attrib(attrib.Name)) {
               Self->HasXvgConditions = true;
               compile_xvg_query(Self, attrib.Value, tag.LineNo);
            }
            if (not svg_tag_is(tag, SVF_kotuku_let)) {
               for_each_xquery_param_name(attrib.Value, [&](std::string_view Name) {
                  Self->ParamNames.emplace_back(Name);
               }, nullptr, Self, attrib.Name);
            }
            continue;
         }

         if (is_xvg_avt(Self, tag, attrib, a)) {
            std::vector<XvgAvtSegment> segments;
            if (parse_xvg_avt(attrib.Value, segments)) {
               keep_raw = true;
               for (auto &part : segments) {
                  if (part.Expression) {
                     for_each_xquery_param_name(part.Text, [&](std::string_view Name) {
                        Self->ParamNames.emplace_back(Name);
                     }, nullptr, Self, (segments.size() IS 1) ? std::string_view(attrib.Name) : std::string_view());
                  }
               }
            }
            else {
               svg_log("XVG").warning("Malformed AVT in '%s' @ line %d: %.60s", attrib.Name.c_str(),
                  tag.LineNo, attrib.Value.c_str());
               erase(a);
               a--;
            }
            continue;
         }

         if (supports_inline_params(attrib.Name) and (not apply_inline_params(attrib.Value))) {
            svg_log(__FUNCTION__).warning("Malformed param() in '%s' @ line %d: %.60s", attrib.Name.c_str(),
               tag.LineNo, attrib.Value.c_str());
            erase(a);
            a--;
            continue;
         }

         if (can_substitute_param(attrib.Name) and is_param_value(attrib.Value)) {
            keep_raw = true;
            for_each_param_name(attrib.Value, [&](std::string_view Name) {
               Self->ParamNames.emplace_back(Name);
            }, Self, attrib.Name);
         }
      }

      if (keep_raw) {
         auto &raw = Self->ParamAttribs[tag.ID];
         raw = tag.Attribs;
         resolve_tag_params(Self, tag, raw, nullptr);
      }

      apply_document_params(Self, tag.Children);
   }
}

//********************************************************************************************************************
// Re-resolves the param() attributes of a tag and its descendants against a scope.  A tag renamed since the document
// pass (a <use> expanded to a <g>) keeps its current attributes.

// Rebind a copied tree and discard vector IDs from the source instance before processing it.

static void rescope_params(extSVG *Self, XTag &Tag, const ParamScope *Scope)
{
   if (auto it = Self->ParamAttribs.find(Tag.ID); it != Self->ParamAttribs.end()) {
      if (Tag.Attribs[0].Name IS it->second[0].Name) resolve_tag_params(Self, Tag, it->second, Scope);
   }

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (Tag.Attribs[a].Name IS "_id") {
         Tag.Attribs.erase(Tag.Attribs.begin() + a);
         break;
      }
   }

   for (auto &child : Tag.Children) {
      if (child.isTag()) rescope_params(Self, child, Scope);
   }
}

//********************************************************************************************************************
// Temporarily re-resolves a shared subtree (e.g. a <symbol>) against a scope, restoring the original attributes on
// destruction.  The children of <use> elements are not visited because proc_use() rewrites them, which would
// invalidate the saved tag pointers.  A tag that has been renamed during processing (<use> to <g>) is not restored.

class ParamGuard {
   struct Saved {
      XTag *Tag;
      kt::vector<XMLAttrib> Attribs;
   };

   std::vector<Saved> m_saved;

   void apply(extSVG *Self, XTag &Tag, const ParamScope *Scope) {
      if (auto it = Self->ParamAttribs.find(Tag.ID); it != Self->ParamAttribs.end()) {
         if (Tag.Attribs[0].Name IS it->second[0].Name) {
            m_saved.push_back({ &Tag, Tag.Attribs });
            resolve_tag_params(Self, Tag, it->second, Scope);
         }
      }

      if (svg_tag_is(Tag, SVF_use)) return;

      for (auto &child : Tag.Children) {
         if (child.isTag()) apply(Self, child, Scope);
      }
   }

public:
   ParamGuard(extSVG *Self, XTag &Tag, const ParamScope *Scope) {
      if (not Self->ParamAttribs.empty()) apply(Self, Tag, Scope);
   }

   ~ParamGuard() {
      for (auto &saved : m_saved) {
         if (saved.Tag->Attribs[0].Name IS saved.Attribs[0].Name) saved.Tag->Attribs = std::move(saved.Attribs);
      }
   }

   ParamGuard(const ParamGuard &) = delete;
   ParamGuard & operator=(const ParamGuard &) = delete;
};

//********************************************************************************************************************
// Expanding <use> elements mutates the tree. Keep the source available when later instances can use a different
// scope. Retain the private tree only when an animation can hold a pointer into it.

class TagInstance {
   extSVG *m_svg;
   std::list<XTag>::iterator m_copy;
   size_t m_animations = 0, m_targets = 0;
   bool m_copied = false;

public:
   XTag *tag;

   TagInstance(extSVG *Self, XTag &Tag, bool Copy) : m_svg(Self), tag(&Tag) {
      if (not Copy) return;
      m_copy = Self->TagInstances.emplace(Self->TagInstances.end(), Tag);
      tag = &*m_copy;
      m_animations = Self->Animations.size();
      m_targets = Self->AnimationTargets.size();
      m_copied = true;
   }

   TagInstance(extSVG *Self, XTag &Tag, const ParamScope *Scope, bool Copy = false) :
      TagInstance(Self, Tag, Copy or Self->HasXvgConditions or (not Self->ParamAttribs.empty()) or
         (not Self->ConditionParamNames.empty())) {
      if (m_copied) rescope_params(Self, *tag, Scope);
   }

   ~TagInstance() {
      if (m_copied and (m_svg->Animations.size() IS m_animations) and
          (m_svg->AnimationTargets.size() IS m_targets)) m_svg->TagInstances.erase(m_copy);
   }

   TagInstance(const TagInstance &) = delete;
   TagInstance & operator=(const TagInstance &) = delete;
};

//********************************************************************************************************************
// Paint servers and other referenced resources resolve custom properties from their own position in the document, so
// they are resolved against the parameter values of a scope without its instance custom properties.

static ParamScope param_values_only(const ParamScope &Scope)
{
   ParamScope result;
   result.Values = Scope.Values;
   return result;
}

//********************************************************************************************************************
// Completes the scope of a <use> instance with CSS custom properties.  Scope starts as a copy of Enclosing.  The <use>
// element's computed custom properties are resolved with the instance's parameter values and added.  A property the <use>
// element inherits from outside an enclosing instance is skipped, because the enclosing instance's value (already in
// Scope) replaces it.  Content is the referenced element, whose subtree forms the instance.

static void collect_tag_ids(const XTag &Tag, ankerl::unordered_dense::set<int> &IDs)
{
   IDs.insert(Tag.ID);
   for (auto &child : Tag.Children) {
      if (child.isTag()) collect_tag_ids(child, IDs);
   }
}

static void apply_use_custom_props(extSVG *Self, const XTag &Use, const XTag &Content, const ParamScope *Enclosing,
   ParamScope &Scope)
{
   const bool nested = (Enclosing) and (Enclosing->Instance);
   const auto binding_scope = Scope; // Keep the enclosing custom properties stable while adding the instance's own.
   if (auto it = Self->UseCustomProps.find(Use.ID); it != Self->UseCustomProps.end()) {
      for (auto &prop : it->second) {
         if ((nested) and (not Enclosing->InstanceIDs.contains(prop.DeclID))) continue;
         std::string value;
         if ((prop.Valid) and (resolve_param_refs(Self, prop.Value, &binding_scope, value))) {
            Scope.CustomProps[prop.Name] = std::move(value);
         }
         else Scope.CustomProps.erase(prop.Name);
      }
   }

   Scope.InstanceIDs.clear();
   collect_tag_ids(Content, Scope.InstanceIDs);
   Scope.Instance = true;
}

//********************************************************************************************************************
// Collects the sorted names of all parameters referenced by a tag and its descendants.

static void collect_param_names(extSVG *Self, const XTag &Tag, SVGParamDependencies &Dependencies)
{
   auto raw = Self->ParamAttribs.find(Tag.ID);
   auto &attribs = (raw != Self->ParamAttribs.end()) ? raw->second : Tag.Attribs;
   for (size_t a=1; a < attribs.size(); ++a) {
      for_each_svg_param_name(Self, Tag, attribs[a], a, [&](std::string_view Name) {
         Dependencies.Names.emplace_back(Name);
      }, Dependencies.ReadsDynamicParams);
   }

   for (auto &child : Tag.Children) {
      if (child.isTag()) collect_param_names(Self, child, Dependencies);
   }
}

//********************************************************************************************************************
// Reads a <param> element from its raw attributes, resolving the value against Scope.  Returns false if the name or
// value is missing, in which case the element is ignored.  Value is nullopt if a param() value resolved to nothing.

static bool read_param_element(extSVG *Self, const XTag &Tag, const ParamScope *Scope, std::string &Name,
   std::optional<std::string> &Value)
{
   auto raw_it = Self->ParamAttribs.find(Tag.ID);
   auto &raw = (raw_it != Self->ParamAttribs.end()) ? raw_it->second : Tag.Attribs;

   const XMLAttrib *name = nullptr, *value = nullptr, *expr = nullptr;
   const bool xvg = svg_tag_is(Tag, SVF_kotuku_param);
   if (xvg and Self->GeneratedTags.contains(Tag.ID)) return false;
   for (int a=1; a < std::ssize(raw); a++) {
      switch (strhash(raw[a].Name)) {
         case SVF_name:      name = &raw[a]; break;
         case SVF_value:     value = &raw[a]; break;
         case strhash("expr"): expr = &raw[a]; break;
      }
   }

   if (name) {
      auto index = size_t(name - raw.data());
      auto resolved = is_xvg_avt(Self, Tag, *name, index) ?
         resolve_svg_attribute(Self, Tag, *name, index, Scope) : name->Value;
      if (resolved) Name = param_key(xvg ? trim_ws(*resolved) : std::string_view(*resolved));
   }
   if (Name.empty() or (not value and (not xvg or not expr))) {
      if (xvg) svg_log("XVG").warning("<xvg:param> requires name and expr or value @ line %d.", Tag.LineNo);
      return false;
   }
   if (xvg and expr) {
      bool empty;
      Value = eval_xquery_to_string(Self, expr->Value, Scope, Tag.LineNo, empty);
      if (not Value) return false;
      if (empty) Value.reset();
   }
   else Value = resolve_svg_attribute(Self, Tag, *value, size_t(value - raw.data()), Scope);
   return true;
}

//********************************************************************************************************************
// Splits a query string from an SVG path, e.g. "button.svg?color=red".  Because '?' is a legal file name character
// on some platforms, it is only treated as a separator when the text preceding it names an SVG file.

static bool split_svg_query(std::string_view Path, std::string_view &File, std::string_view &Query) noexcept
{
   for (auto q = Path.find('?'); q != std::string_view::npos; q = Path.find('?', q + 1)) {
      if (wildcmp("*.svg|*.svgz", Path.substr(0, q))) {
         File  = Path.substr(0, q);
         Query = Path.substr(q + 1);
         return true;
      }
   }
   return false;
}

static std::string percent_decode(std::string_view Value)
{
   auto hex = [](char Ch) -> int {
      if ((Ch >= '0') and (Ch <= '9')) return Ch - '0';
      if ((Ch >= 'a') and (Ch <= 'f')) return Ch - 'a' + 10;
      if ((Ch >= 'A') and (Ch <= 'F')) return Ch - 'A' + 10;
      return -1;
   };

   std::string result;
   result.reserve(Value.size());
   for (size_t i=0; i < Value.size(); i++) {
      if ((Value[i] IS '%') and (i + 2 < Value.size()) and (hex(Value[i+1]) >= 0) and (hex(Value[i+2]) >= 0)) {
         result.push_back(char((hex(Value[i+1])<<4) | hex(Value[i+2])));
         i += 2;
      }
      else result.push_back(Value[i]);
   }
   return result;
}

//********************************************************************************************************************

static std::string percent_encode(std::string_view Value)
{
   static constexpr char hex[] = "0123456789ABCDEF";
   std::string result;
   result.reserve(Value.size());
   for (auto ch : Value) {
      if (((ch >= 'a') and (ch <= 'z')) or ((ch >= 'A') and (ch <= 'Z')) or ((ch >= '0') and (ch <= '9')) or
          (ch IS '-') or (ch IS '.') or (ch IS '_') or (ch IS '~')) {
         result.push_back(ch);
      }
      else {
         result.push_back('%');
         result.push_back(hex[uint8_t(ch)>>4]);
         result.push_back(hex[uint8_t(ch) & 0xf]);
      }
   }
   return result;
}

//********************************************************************************************************************
// SVG Parameters: the <param> children of an <image> are appended to an SVG href as a query string, overriding values
// of the same name already present in the href.  The nested document then resolves them as query parameters.  Values
// are resolved against Scope, so a <use> or SetKey() value can be forwarded with <param name="a" value="param(a)"/>.

static std::string apply_image_params(extSVG *Self, const XTag &Tag, const std::string &Href, const ParamScope *Scope)
{
   SVGStringLookupMap<std::optional<std::string>> params;
   for (auto &child : Tag.Children) {
      if (not child.isTag()) continue;
      const bool xvg = svg_tag_is(child, SVF_kotuku_param);
      if (not xvg and not svg_tag_is(child, SVF_param)) continue;

      std::string name;
      std::optional<std::string> value;
      if (not read_param_element(Self, child, Scope, name, value)) continue;
      if (value or xvg) params.insert_or_assign(std::move(name), std::move(value));
   }

   if (params.empty()) return Href;

   std::string_view file, query;
   if (not split_svg_query(Href, file, query)) {
      if (not wildcmp("*.svg|*.svgz", Href)) {
         svg_log(__FUNCTION__).warning("<param> ignored for non-SVG image '%s' @ line %d", Href.c_str(), Tag.LineNo);
         return Href;
      }
      file = Href;
   }

   std::string result(file);
   char sep = '?';

   while (not query.empty()) { // Retain existing pairs that are not overridden
      auto end = query.find('&');
      auto pair = query.substr(0, end);
      query = (end IS std::string_view::npos) ? std::string_view{} : query.substr(end + 1);
      if (pair.empty()) continue;

      auto name = percent_decode(pair.substr(0, pair.find('=')));
      if (params.contains(name)) continue;

      result.push_back(sep);
      result.append(pair);
      sep = '&';
   }

   for (auto &[name, value] : params) {
      if (not value) continue;
      result.push_back(sep);
      result.append(percent_encode(name)).push_back('=');
      result.append(percent_encode(*value));
      sep = '&';
   }

   return result;
}

//********************************************************************************************************************
// Parses "name=value&name=value" into the QueryParams store.  Later duplicates overwrite earlier ones.

static void parse_query_params(extSVG *Self, std::string_view Query)
{
   while (not Query.empty()) {
      auto end = Query.find('&');
      auto pair = Query.substr(0, end);
      Query = (end IS std::string_view::npos) ? std::string_view{} : Query.substr(end + 1);

      auto eq = pair.find('=');
      auto name = percent_decode(pair.substr(0, eq));
      if (name.starts_with("--")) name.erase(0, 2);
      if (name.empty()) continue;
      Self->QueryParams[name] = (eq IS std::string_view::npos) ? std::string() : percent_decode(pair.substr(eq + 1));
   }
}

//********************************************************************************************************************
// Returns true if a tag in the document declares a Kotuku namespace, whether or not the prefix is used.

static bool declares_kotuku_namespace(const kt::vector<XTag> &Tags)
{
   for (auto &tag : Tags) {
      for (int a=1; a < std::ssize(tag.Attribs); a++) {
         const auto &name = tag.Attribs[a].Name;
         if ((name != "xmlns") and (not (name.starts_with("xmlns:") and (name.size() > 6)))) continue;
         const auto uri = strhash(tag.Attribs[a].Value);
         if ((uri IS glKotukuNamespace) or (uri IS glKotukuSVGNamespace)) return true;
      }
      if (declares_kotuku_namespace(tag.Children)) return true;
   }
   return false;
}

//********************************************************************************************************************
static VSC document_compliance(extSVG *Self, const kt::vector<XTag> &Tags)
{
   for (const auto &tag : Tags) {
      if (not svg_tag_is(tag, SVF_svg)) continue;
      if (const auto compliance = find_kotuku_attrib(Self, tag, "compliance")) {
         if (*compliance IS "svg1") return VSC::SVG1;
         if (*compliance IS "svg2") return VSC::SVG2;
      }
      break;
   }
   return Self->HasXvgNamespace ? VSC::NONE : VSC::SVG2;
}

//********************************************************************************************************************

static void collect_document_lets(extSVG *Self, const objXML::TAGS &Tags, bool DocumentScope, bool Root = false)
{
   for (auto &tag : Tags) {
      if (not tag.isTag()) continue;
      const auto hash = svg_tag_hash(tag);
      if (hash IS SVF_kotuku_let) {
         const auto name = tag.attrib("name");
         const auto expr = tag.attrib("expr");
         const auto key = name ? param_key(trim_ws(*name)) : std::string_view();
         if (not DocumentScope) {
            svg_log("XVG").warning("<xvg:let> requires document scope @ line %d.", tag.LineNo);
         }
         else if (key.empty() or not expr or trim_ws(*expr).empty()) {
            svg_log("XVG").warning("<xvg:let> requires name and expr @ line %d.", tag.LineNo);
         }
         else Self->LetDecls.push_back({ std::string(key), *expr, tag.LineNo });
      }
      if ((hash != SVF_kotuku_query) and (hash != SVF_style)) {
         collect_document_lets(Self, tag.Children, ((hash IS SVF_svg) and Root) or (hash IS SVF_defs));
      }
   }
}

static void read_xvg_view_size(extSVG *Self, const objXML::TAGS &Tags)
{
   for (auto &tag : Tags) {
      if (not svg_tag_is(tag, SVF_svg)) continue;
      if (auto view_box = tag.attrib("viewBox")) {
         const auto dimensions = read_array(*view_box, 4);
         if ((dimensions.size() IS 4) and std::isfinite(dimensions[2]) and
             std::isfinite(dimensions[3]) and (dimensions[2] > 0) and (dimensions[3] > 0)) {
            Self->RootViewWidth = dimensions[2];
            Self->RootViewHeight = dimensions[3];
            return;
         }
      }

      if ((Self->Flags & SVF::AUTOSCALE) IS SVF::NIL) {
         auto fixed = [&](const char *Name) -> std::optional<double> {
            if (auto text = tag.attrib(Name)) {
               Unit value(*text);
               if ((not value.scaled()) and std::isfinite(value.Value) and (value.Value > 0)) return value.Value;
            }
            return std::nullopt;
         };
         Self->RootViewWidth = fixed("width");
         Self->RootViewHeight = fixed("height");
      }
      return;
   }
}

static void eval_document_lets(extSVG *Self)
{
   SVGDerivedParams param_values;
   for (auto &param : Self->ParamDecls) {
      if (not param.Declared) continue;

      const std::string *incoming = nullptr;
      if (auto it = Self->Params.find(param.Name); it != Self->Params.end()) incoming = &it->second;
      else if (auto it = Self->QueryParams.find(param.Name); it != Self->QueryParams.end()) incoming = &it->second;

      const bool is_string = (param.Type IS "string") or (param.Type IS "colour") or (param.Type IS "image") or
         (param.Type IS "paint");
      if (is_string) {
         if (incoming) param_values[param.Name].emplace(*incoming, XvgValueKind::STRING);
         else if (param.Default) param_values[param.Name].emplace(*param.Default, XvgValueKind::STRING);
      }
      else if ((param.Type IS "number") or (param.Type IS "int")) {
         double number = 0;
         bool valid = incoming and parse_param_number(*incoming, number);
         if (not valid) valid = param.Default and parse_param_number(*param.Default, number);

         if (valid) {
            if (param.Clamp) {
               if (param.Min and (number < *param.Min)) number = *param.Min;
               if (param.Max and (number > *param.Max)) number = *param.Max;
            }

            if (param.Type IS "int") number = std::floor(number + 0.5);

            if (auto text = format_xquery_number(number)) {
               const auto kind = (param.Type IS "int") ? XvgValueKind::INTEGER : XvgValueKind::AUTO;
               param_values[param.Name].emplace(std::move(*text), kind);
            }
            else param_values[param.Name].reset();
         }
         else param_values[param.Name].reset();
      }
      else if (param.Type IS "bool") {
         bool flag = false;
         bool valid = incoming and parse_param_bool(*incoming, flag);
         if (not valid) valid = param.Default and parse_param_bool(*param.Default, flag);

         if (valid) param_values[param.Name].emplace(flag ? "true" : "false", XvgValueKind::BOOLEAN);
         else param_values[param.Name].reset();
      }

      if (param.Expr) {
         bool empty;
         auto kind = XvgValueKind::AUTO;
         if (auto text = eval_xquery_to_string(Self, *param.Expr, nullptr, param.LineNo, empty, &param_values, &kind)) {
            auto &value = param_values[param.Name];
            if (not empty) {
               if (not is_string and (kind IS XvgValueKind::STRING)) kind = XvgValueKind::AUTO;
               if (kind IS XvgValueKind::AUTO) kind = declared_value_kind(Self, param.Name, *text);
               value.emplace(std::move(*text), kind);
            }
            else value.reset();
         }
      }
   }

   SVGDerivedParams derived = param_values;
   for (auto &decl : Self->LetDecls) {
      if (auto base = param_values.find(decl.Name); base != param_values.end()) derived[decl.Name] = base->second;
      else derived.erase(decl.Name); // A declaration reads its own incoming value, even if declared earlier.

      bool empty;
      auto kind = XvgValueKind::AUTO;

      if (auto text = eval_xquery_to_string(Self, decl.Expr, nullptr, decl.LineNo, empty, &derived, &kind)) {
         auto &value = derived[decl.Name];
         if (not empty) {
            if (kind IS XvgValueKind::STRING) kind = XvgValueKind::AUTO;
            value.emplace(std::move(*text), kind);
         }
         else value.reset();
      }
   }

   Self->DerivedParams = std::move(derived);
   Self->DerivedParamsDirty = false;
   Self->ParamsModified = true;
   Self->ParamEpoch++;
}

//********************************************************************************************************************
// Returns the vector that the document is drawn with, or null if there isn't one.  An effect is drawn with its target.

static objVector * root_vector(extSVG *Self)
{
   return Self->IsEffect ? (objVector *)Self->Target : (objVector *)Self->Viewport;
}

//********************************************************************************************************************
// Only filters used by the artwork participate.  The scene may also contain unused definitions or host filters.

static bool find_surface_filters(extSVG *Self, objVector *Vector, VIS Visibility = VIS::VISIBLE, bool Direct = true)
{
   if ((Vector->Flags & VF::DISPLAY_NONE) != VF::NIL) return false;

   if (Vector->Visibility != VIS::INHERIT) Visibility = Vector->Visibility;
   const bool transparent = Vector->Opacity <= 0;

   std::string_view name;
   OBJECTPTR filter = nullptr;
   extSVG::SurfaceFilter *surface = nullptr;
   if ((!Vector->getFilter(name)) and (not name.empty())) {
      visit_filter_list(name, [&](std::string_view, std::string_view ID) {
         if (Vector->Scene->findDef(ID, &filter) != ERR::Okay) return false;
         auto found = Self->SurfaceFilters.find(filter->UID);
         surface = found != Self->SurfaceFilters.end() ? &found->second : nullptr;
         if (surface) surface->Active = true;
         return true;
      });
   }

   // Nested filters still participate in map selection, but only the outer filter determines the output
   // format.  A child can explicitly restore visibility inside a hidden group.

   bool visible = Visibility IS VIS::VISIBLE;
   for (auto child = Vector->Child; child; child = child->Next) {
      if (find_surface_filters(Self, child, Visibility, Direct and (not transparent) and (not filter))) visible = true;
   }

   if (transparent) return false;
   if (surface and Direct and visible) surface->Direct = true;
   return visible;
}

//********************************************************************************************************************

static void scan_surface_filters(extSVG *Self)
{
   auto &filters = Self->SurfaceFilters;
   std::set<OBJECTID> dynamic;
   for (auto &[id, surface] : filters) {
      surface.Active = surface.Direct = false;
      if (surface.Dynamic) dynamic.insert(id);
   }

   // Map discovery follows artwork bindings.  Playback follows the selected outputs, including fragment sources
   // and paint servers whose own maps and HDR formats are private to their consumers.
   Self->HasDynamicFilters = false;
   auto scan = [&](objVector *Root) {
      find_surface_filters(Self, Root);
      if (not Self->HasDynamicFilters and not dynamic.empty()) {
         Self->HasDynamicFilters = svg_uses_dynamic_filter(Root, dynamic);
      }
   };

   if (auto root = root_vector(Self); root and not filters.empty()) {
      scan(root);
      if (not Self->IsEffect and not Self->FeedViewports.empty()) {
         for (auto sibling = root->Next; sibling; sibling = sibling->Next) {
            if (Self->FeedViewports.contains(sibling->UID)) scan(sibling);
         }
      }
   }

   if (Self->has_playback() or Self->HasFeedback) Self->Flags &= ~SVF::STATIC;
   else Self->Flags |= SVF::STATIC;
}

//********************************************************************************************************************
// Query the current filter outputs without changing map bindings.  Preserve the last format after target loss.

static void update_hdr_flag(extSVG *Self)
{
   if (not Self->Scene) return;

   Self->Flags &= ~SVF::HDR;
   for (const auto &[id, surface] : Self->SurfaceFilters) {
      if (not surface.Direct) continue;
      kt::ScopedObjectLock<objVectorFilter> filter(id);
      if (filter.granted() and svg_filter_hdr(*filter)) {
         Self->Flags |= SVF::HDR;
         break;
      }
   }
}

//********************************************************************************************************************
// Share static materials across expressions and feImage within one evaluation.  Only the outer scope releases
// documents that were not transferred to a filter.

static auto cache_material_docs(extSVG *Self)
{
   const bool nested = std::exchange(Self->CacheMaterialDocs, true);
   return kt::Defer([Self, nested] {
      if (nested) return;
      Self->CacheMaterialDocs = false;
      for (auto &[path, doc] : Self->MaterialDocs) FreeResource(doc);
      Self->MaterialDocs.clear();
   });
}

//********************************************************************************************************************
// Reference width used to normalise a surface filter's BumpScale into a dimensionless tile-width fraction.

static double surface_filter_width(extSVG *Self, objVectorFilter *Filter)
{
   VUNIT units = VUNIT::BOUNDING_BOX;
   Unit filter_width(0);
   if ((Filter->getUnits(units) IS ERR::Okay) and (units IS VUNIT::USERSPACE) and
       (Filter->getWidth(filter_width) IS ERR::Okay) and (not filter_width.scaled()) and (filter_width.Value > 0.0)) {
      return filter_width.Value;
   }

   // Heights are in user units.  Without a viewBox, retain the original width when AUTOSCALE resizes the viewport.

   if (auto view = Self->Viewport) {
      double view_width = 0.0;
      if ((view->getViewWidth(view_width) IS ERR::Okay) and (view_width > 0.0)) return view_width;
      if (Self->AutoscaleWidth.Value > 0.0) return Self->AutoscaleWidth.Value;

      Unit width;
      if ((view->getWidth(width) IS ERR::Okay) and (width.Value > 0.0)) return width.Value;
   }

   return 0.0;
}

//********************************************************************************************************************
// Keep all declarations for later DataFeed() and ParseSymbol() calls.  A NIL request reconciles the current
// selection with the live bindings.  The two APIs share the map bits, but only SVG has a bit for the final image.

static ERR update_surface_maps(extSVG *Self, SVGM Requested = SVGM::NIL)
{
   static_assert(SVGM(VFM::DIFFUSE) IS SVGM::DIFFUSE and SVGM(VFM::BUMP) IS SVGM::BUMP and
      SVGM(VFM::NORMAL) IS SVGM::NORMAL and SVGM(VFM::AO) IS SVGM::AO and
      SVGM(VFM::ROUGHNESS) IS SVGM::ROUGHNESS and SVGM(VFM::METALLIC) IS SVGM::METALLIC and
      SVGM(VFM::REFLECTIVITY) IS SVGM::REFLECTIVITY);

   // A freed target can still be rendered from a private copy using the last known maps.
   auto available = Self->Scene ? (root_vector(Self) ? SVGM::FINAL : SVGM::NIL) : Self->AvailableMaps;
   std::optional<double> bump_depth = Self->Scene ? std::nullopt : Self->BumpDepth;
   bool bump_depth_explicit = false;
   auto &filters = Self->SurfaceFilters;
   scan_surface_filters(Self);

   // Explicit maps take precedence.  Inference requires a single active lighting filter.

   const auto active = std::ranges::count_if(filters, [](const auto &Entry) {
      const auto &surface = Entry.second;
      return surface.Active and (surface.Explicit or surface.Combined);
   });

   auto mode = Requested IS SVGM::NIL ? Self->OutputMode : Requested;

   struct Change {
      OBJECTID ID;
      VFM Previous;
      VFM Next;
   };

   std::vector<Change> changes;

   for (auto &[id, surface] : filters) {
      const bool eligible = surface.Active and (surface.Explicit or (surface.Combined and (active IS 1)));
      if (not eligible and not surface.Selected) continue;

      kt::ScopedObjectLock<objVectorFilter> filter(id);
      if (not filter.granted()) {
         if ((filter.error != ERR::NoMatchingObject) and (filter.error != ERR::MarkedForDeletion)) return filter.error;
         surface.Selected = false;
         continue;
      }

      VFM maps = VFM::NIL;
      if (eligible) {
         if (auto error = filter->getAvailableMaps(maps); error != ERR::Okay) return error;
         available |= SVGM(maps);

         if (((maps & VFM::BUMP) != VFM::NIL) and ((not bump_depth) or (surface.Explicit and not bump_depth_explicit))) {
            double bump_scale = 0.0;
            if (filter->getBumpScale(bump_scale) IS ERR::Okay) {
               if (const double ref_width = surface_filter_width(Self, *filter); ref_width > 0.0) {
                  bump_depth = bump_scale / ref_width;
                  bump_depth_explicit = surface.Explicit;
               }
            }
         }
      }

      if ((Requested IS SVGM::NIL) and (mode IS SVGM::FINAL)) continue;

      VFM previous;
      if (auto error = filter->getOutputMode(previous); error != ERR::Okay) return error;

      const auto next = (SVGM(maps) & mode) != SVGM::NIL ? VFM(mode) : VFM::FINAL;
      surface.Selected = previous != VFM::FINAL;
      if (next != previous) changes.push_back({ id, previous, next });
   }

   if ((available & mode) IS SVGM::NIL) {
      if (Requested != SVGM::NIL) return ERR::NoSupport;
      mode = SVGM::FINAL;
   }

   // Restore the final image on filters that no longer participate.  Avoid invalidating unchanged filters.
   auto select = [](OBJECTID ID, VFM Mode) {
      kt::ScopedObjectLock<objVectorFilter> filter(ID);
      return filter.granted() ? filter->setOutputMode(Mode) : filter.error;
   };

   for (auto it = changes.begin(); it != changes.end(); ++it) {
      if (auto error = select(it->ID, it->Next); error != ERR::Okay) {
         while (it != changes.begin()) {
            --it;
            select(it->ID, it->Previous);
         }
         return error;
      }
   }

   for (const auto &change : changes) filters.at(change.ID).Selected = change.Next != VFM::FINAL;

   Self->AvailableMaps = available;
   Self->BumpDepth = bump_depth;
   Self->OutputMode = mode;
   if (not changes.empty()) scan_surface_filters(Self);
   update_hdr_flag(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// Both document parsing and symbol instantiation can change the set of valid animation targets.

static void prepare_animations(extSVG *Self)
{
   prepare_value_animations(Self);
   prepare_animation_input(Self);
   resolve_animations(Self);
}

//********************************************************************************************************************
// An effect draws nothing.  Prefer the conventional ID, then the root filter list, then a sole filter definition.
// Keep the list in document order, including repeated references.  An empty result means an ordinary document.

static std::vector<std::string> find_effect_filters(extSVG *Self, const objXML::TAGS &Tags, std::string_view Path)
{
   const XTag *root = nullptr;
   for (const auto &tag : Tags) {
      if (not svg_tag_is(tag, SVF_svg)) continue;
      if (root) return {};
      root = &tag;
   }
   if (not root) return {};

   std::vector<std::string> filters;
   auto add_filter = [&](const XTag &Tag) {
      if (not passes_xvg_condition(Self, Tag, nullptr)) return;
      if (auto id = Tag.attrib("id"); id and (not id->empty())) filters.push_back(*id);
   };

   for (const auto &tag : root->Children) {
      if (not tag.isTag()) continue;

      switch (svg_tag_hash(tag)) {
         case SVF_filter: add_filter(tag); break;

         case SVF_defs:
            for (const auto &child : tag.Children) {
               if (child.isTag() and svg_tag_is(child, SVF_filter)) add_filter(child);
            }
            break;

         case 0: // Elements from other namespaces are ignored by the parser
         case SVF_title: case SVF_desc: case strhash("metadata"): case SVF_style:
         case SVF_kotuku_params: case SVF_kotuku_let: case SVF_kotuku_prolog: case SVF_kotuku_data:
         case SVF_animate: case SVF_animateColor: case SVF_animateColour: case SVF_animateMotion:
         case SVF_animateTransform: case SVF_set: case SVF_kotuku_lighting:
            break;

         default: return {};
      }
   }

   if (not Path.empty()) {
      if (auto id = asset_id("eid", Path); std::ranges::find(filters, id) != filters.end()) return { id };
   }

   if (auto filter = root->attrib("filter"); filter and (not filter->empty()) and (*filter != "none")) {
      std::vector<std::string> ids;
      if (not visit_filter_list(*filter, [&](std::string_view, std::string_view ID) {
         if ((not kt::startswith("effect:", ID)) and (std::ranges::find(filters, ID) IS filters.end())) return false;
         ids.emplace_back(ID);
         return true;
      })) return {};
      return ids;
   }

   if (filters.size() IS 1) return filters;

   if (not filters.empty()) svg_log(__FUNCTION__).msg("The document does not identify a public filter.");
   return {};
}

//********************************************************************************************************************
// Discards the effect that was created by an earlier parse, which also removes it from the target, and reverts to the
// scene of the target.

static void release_effect(extSVG *Self)
{
   if (not Self->IsEffect) return;

   auto scene = Self->Scene;
   if (scene) UnsubscribeAction(scene, AC::Free);

   Self->IsEffect = false;
   Self->Viewport = nullptr;
   Self->Scene    = nullptr;

   if (Self->Target) {
      UnsubscribeAction(Self->Target, AC::Free);
      Self->Scene = ((objVector *)Self->Target)->Scene;
      SubscribeAction(Self->Scene, AC::Free, C_FUNCTION(notify_free_scene));
   }

   if (scene) {
      std::erase(Self->Resources, scene->UID);
      FreeResource(scene);
   }
}

//********************************************************************************************************************
// Creates a private scene for the definitions of an effect, so that their names and compliance are independent of the
// target's scene.  The private scene belongs to the target's scene and takes its place as the scene of the document.

static ERR create_effect_scene(extSVG *Self, VSC Compliance)
{
   auto scene = objVectorScene::create::global(fl::Owner(Self->Scene->UID), fl::Name("SVGEffect"));
   if (not scene) return ERR::CreateObject;
   scene->setCompliance(Compliance);

   UnsubscribeAction(Self->Scene, AC::Free);
   SubscribeAction(scene, AC::Free, C_FUNCTION(notify_free_scene));
   SubscribeAction(Self->Target, AC::Free, C_FUNCTION(notify_free_target));

   Self->Scene    = scene;
   Self->Viewport = nullptr;
   Self->IsEffect = true;
   track_object(Self, scene);
   return ERR::Okay;
}

//********************************************************************************************************************
// Register each private definition once in the target's scene.  Replace the target's filter list only after
// every reference has resolved.  On failure the caller releases the private scene and its definitions.

static ERR apply_effect(extSVG *Self, const std::vector<std::string> &FilterIDs)
{
   svg_log log(__FUNCTION__);

   auto target = (objVector *)Self->Target;
   const auto prefix = "svg_effect_" + std::to_string(Self->Scene->UID);
   std::unordered_map<OBJECTID, std::string> aliases;
   std::string list;
   for (const auto &id : FilterIDs) {
      OBJECTPTR filter;
      if (auto error = Self->Scene->findDef(id, &filter); error != ERR::Okay) {
         log.warning("Failed to create filter '%s'.", id.c_str());
         return error;
      }

      if (filter->baseClassID() != CLASSID::VECTORFILTER) return log.warning(ERR::NoSupport);

      auto [it, added] = aliases.try_emplace(filter->UID);
      if (added) {
         auto &name = it->second;
         name = prefix;
         if (aliases.size() > 1) name += "_" + std::to_string(aliases.size());
         if (auto error = target->Scene->addDef(name, filter); error != ERR::Okay) return log.warning(error);
      }

      if (not list.empty()) list += ' ';
      list += "url(#" + it->second + ")";
   }

   if (auto error = target->setFilter(list); error != ERR::Okay) return log.warning(error);

   Self->Viewport = (target->classID() IS CLASSID::VECTORVIEWPORT) ? (objVectorViewport *)target : nullptr;
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns the prefix that identifies the source of a nested document's errors.

static std::string error_source(extSVG *Self)
{
   return Self->Path.empty() ? std::string() : Self->Path + ": ";
}

//********************************************************************************************************************
// Parse SVG from a file or string buffer.

static ERR parse_svg(extSVG *Self, std::string_view Path, std::string_view Buffer)
{
   svg_log log(__FUNCTION__);

   if ((Path.empty()) and (Buffer.empty())) return ERR::NullArgs;
   if (not Self->Scene) return log.warning(ERR::DoesNotExist); // The target scene has been freed
   if (Self->IsEffect and (not Self->Target)) return log.warning(ERR::DoesNotExist); // The target has been freed

   if (not Path.empty()) log.branch("Path: %.*s [Log-level reduced]", int(Path.size()), Path.data());
   else log.branch("Path: <xml-statement> [Log-level reduced]");

   // Image loads re-enter this parser synchronously.  Track the active files on this thread using their resolved
   // paths, with any SVG parameter query removed.

   std::string_view file, query;
   const bool has_query = split_svg_query(Path, file, query);
   if (has_query) Path = file;

   static thread_local std::vector<std::string> glActivePaths;
   std::string resolved_path;
   if (not Path.empty()) {
      if (ResolvePath(Path, RSF::NIL, &resolved_path) != ERR::Okay) resolved_path = Path;
      if (std::ranges::find(glActivePaths, resolved_path) != glActivePaths.end()) {
         log.warning("Recursive SVG image reference to '%s'.", resolved_path.c_str());
         return ERR::Recursion;
      }
   }

   glActivePaths.push_back(std::move(resolved_path));
   struct PopActivePath {
      std::vector<std::string> &Paths;
      ~PopActivePath() { Paths.pop_back(); }
   } pop_active_path{ glActivePaths };

   auto materials = cache_material_docs(Self);

   Self->ParseErrors.clear();
   Self->CopyErrors.clear();
   Self->FilterSources.clear();
   Self->ErrorTag = nullptr;

   svg_error_scope errors(Self);
   auto report = kt::Defer([&]() {
      // A document that is loaded by another, e.g. for an <image>, also reports its errors to the referrer.
      if (errors.Previous and (errors.Previous != Self)) {
         const auto source = error_source(Self);
         for (const auto &message : Self->ParseErrors) add_parse_error(errors.Previous, source + message);
      }
   });

#ifndef DEBUG
   AdjustLogLevel(1);
#endif

   // Animation records can retain pointers into the XML tree.  Discard them before replacing that tree.
   clear_animation_input(Self);
   Self->InputNodes.clear();
   Self->PressedInputPath.clear();
   Self->HoveredInputPath.clear();
   Self->Links.clear();
   reset_animation_matrices(Self);
   Self->GradientParents.clear();
   Self->LiveStyles.clear();
   Self->HrefChoices.clear();
   Self->AnimatedUses.clear();
   Self->LiveHrefs.clear();
   Self->StyleSources.clear();
   Self->StyleSource.clear();
   Self->TrackStyles = Self->PaintsDirty = false;
   Self->ValueAnimations.clear();
   Self->Animations.clear();
   Self->HasDynamicFilters = false;
   Self->Flags &= ~(SVF::STATIC|SVF::HDR);
   Self->Animatrix.clear();
   Self->AnimationTargets.clear();
   Self->FilterResults.clear();
   Self->EffectInputs.clear();
   Self->LightSettings.clear();
   Self->TransitionStops.clear();
   Self->TransitionStopsDirty = false;
   Self->AnimatedStops.clear();
   Self->DropShadows.clear();
   Self->ImageOutputs.clear();
   Self->TagInstances.clear();
   Self->AnimEpoch = 0;
   Self->AnimPosition = Self->LastAnimTime = 0;
   Self->AnimTimingDirty = true;
   Self->IDs.clear();
   Self->QueryParams.clear();
   Self->XQuery.reset();
   Self->DerivedParams.clear();
   Self->DerivedParamsDirty = false;
   Self->LetDecls.clear();
   Self->RootViewWidth.reset();
   Self->RootViewHeight.reset();
   Self->HasXvgNamespace = Self->HasXvgConditions = false;
   Self->ParamAttribs.clear();
   Self->XvgCssStart.clear();
   Self->GeneratedTags.clear();
   Self->ConditionParamNames.clear();
   Self->ParamNames.clear();
   Self->ParamDecls.clear();
   Self->ParamIndex.clear();
   Self->ParamSchemaJSON.clear();
   Self->ParamDeps.clear();
   Self->ScopedPaintCache.clear();
   Self->ScopedPaintCacheScopeID = 0;
   Self->ParamsModified = false;
   Self->UseCustomProps.clear();
   Self->HasCustomProps = false;
   Self->TextContent.clear();
   Self->TextCascade.clear();
   Self->AutoscaleWidth  = Unit();
   Self->AutoscaleHeight = Unit();
   if (Self->XML) { FreeResource(Self->XML); Self->XML = nullptr; }

   if (has_query) parse_query_params(Self, query);

   objXML *xml;
   ERR error = ERR::Okay;
   if (!NewLocalObject(CLASSID::XML, &xml)) {
      xml->setFlags(XMF::NAMESPACE_AWARE|XMF::WELL_FORMED);

      if (not Path.empty()) {
         if (wildcmp("*.svgz", Path)) {
            if (auto file = objFile::create::global(fl::Owner(xml->UID), fl::Path(Path), fl::Flags(FL::READ))) {
               if (auto stream = objCompressedStream::create::global(fl::Owner(file->UID), fl::Input(file))) {
                  xml->setSource(stream);
               }
               else {
                  FreeResource(xml);
                  FreeResource(file);
                  error = ERR::CreateObject;
                  goto end;
               }
            }
            else {
               FreeResource(xml);
               error = ERR::CreateObject;
               goto end;
            }
         }
         else xml->setPath(Path);
      }
      else if (not Buffer.empty()) xml->setStatement(Buffer);

      if (!InitObject(xml)) {
         Self->SVGVersion = 1.0;

         Self->XML = xml;
         Self->HasXvgNamespace = declares_kotuku_namespace(xml->Tags);
         if (Self->HasXvgNamespace) {
            read_xvg_view_size(Self, xml->Tags);
            prepare_xvg_datasets_and_prolog(Self, xml->Tags, Path);
            collect_document_lets(Self, xml->Tags, false, true);
            eval_document_lets(Self);
            expand_xvg_queries(Self, xml->Tags);
         }

         Self->ParsedParams.clear();
         for (auto &param : Self->ParamDecls) {
            if (param.Declared and param.Default) Self->ParsedParams[param.Name] = { *param.Default };
         }

         for (auto &[name, value] : Self->QueryParams) Self->ParsedParams[name] = { value };
         for (auto &[name, value] : Self->Params) Self->ParsedParams[name] = { value };
         for (auto &[name, value] : Self->DerivedParams) {
            if (value) Self->ParsedParams[name] = *value;
            else Self->ParsedParams.erase(name);
         }

         Self->ParamsModified = false;
         Self->ParamEpoch++;

         // Only change the compliance of a scene owned by this document.

         if ((Self->Scene) and (Self->Scene->ownerID() IS Self->UID)) {
            Self->Scene->Time = std::numeric_limits<double>::quiet_NaN();
            Self->Scene->setCompliance(document_compliance(Self, xml->Tags));
         }

         // A let name is an input only if one of its declarations reads the incoming value of its own name.  The
         // value of any other let name is computed by the document.  Explicit declarations are included separately.

         auto &names = Self->ParamNames;
         std::vector<std::string_view> computed, inputs;
         const auto declaration_count = Self->ParamDecls.size();

         for (size_t i = 0; i < declaration_count; ++i) {
            const auto &param = Self->ParamDecls[i];
            if (param.Declared and param.Expr) {
               // Discovery can append entries to ParamDecls, so keep the source text independent of the vector.
               const auto expr = *param.Expr;
               for_each_xquery_param_name(expr, [&](std::string_view Name) {
                  names.emplace_back(Name);
               }, nullptr, Self);
            }
         }

         for (auto &decl : Self->LetDecls) {
            for_each_xquery_param_name(decl.Expr, [&](std::string_view Name) {
               names.emplace_back(Name);
               if (Name IS decl.Name) inputs.push_back(decl.Name);
            }, nullptr, Self);
            computed.push_back(decl.Name);
         }

         prepare_styles(Self, xml->Tags);
         apply_document_params(Self, xml->Tags);
         names.insert(names.end(), Self->ConditionParamNames.begin(), Self->ConditionParamNames.end());

         std::erase_if(names, [&](const std::string &Name) {
            return (std::ranges::find(computed, Name) != computed.end()) and
               (std::ranges::find(inputs, Name) IS inputs.end());
         });

         if (Self->XQuery) {
            const auto &context = *Self->XQuery;
            std::erase_if(names, [&](const std::string &Name) {
               return context.Datasets.contains(Name) or
                  (std::ranges::find(context.PrologVariables, Name) != context.PrologVariables.end());
            });
         }

         for (auto &param : Self->ParamDecls) {
            if (param.Declared) names.push_back(param.Name);
         }

         std::ranges::sort(names);
         names.erase(std::unique(names.begin(), names.end()), names.end());
         build_param_schema(Self);

         // An effect is applied to a target vector directly instead of being drawn inside it.

         release_effect(Self);

         std::vector<std::string> effect_filters;
         if (Self->Target and (Self->Target->baseClassID() IS CLASSID::VECTOR)) {
            effect_filters = find_effect_filters(Self, xml->Tags, Path);
            if (not effect_filters.empty()) {
               error = create_effect_scene(Self, document_compliance(Self, xml->Tags));
               if (error != ERR::Okay) goto end;
            }
         }

         OBJECTPTR parent = (Self->Target and (not Self->IsEffect)) ? Self->Target : Self->Scene;

         objVector *sibling = nullptr;
         for (auto &scan : xml->Tags) {
            if (svg_tag_is(scan, SVF_svg)) {
               svgState state(Self);

               // Parse all tags with an 'id' reference so that href's can target them even when
               // are out-of-order.

               parse_ids(Self, scan);
               collect_external_animations(Self, scan);

               state.process_tag(scan, scan, parent, sibling);
               // A scene reuses its viewport, whereas a vector target gets one viewport per root SVG.
               if ((parent != Self->Scene) and sibling and (sibling != Self->Viewport)) {
                  Self->FeedViewports.insert(sibling->UID);
               }
            }
         }

         for (auto &[id, style] : Self->LiveStyles) {
            if (style.gradient) {
               auto parent = Self->GradientParents.find(style.tag.ID);
               if (parent != Self->GradientParents.end()) style.parent = parent->second;
            }
         }
         refresh_animated_paints(Self);
         prepare_animations(Self);

         // Support for inheritance

         for (auto &inherit : Self->Inherit) {
            OBJECTPTR ref;
            if (!Self->Scene->findDef(inherit.ID, &ref)) {
               OBJECTPTR target;
               if (auto field = FindField(inherit.Object, strhash("inherit"), &target)) target->set(field, ref);
            }
            else log.warning("Failed to resolve ID %s for inheritance.", inherit.ID.c_str());
         }

         if (Self->IsEffect) {
            if (error = apply_effect(Self, effect_filters); error != ERR::Okay) {
               release_effect(Self);
               goto end;
            }
         }

         error = update_surface_maps(Self, root_vector(Self) ? SVGM::FINAL : SVGM::NIL);

         if ((Self->Flags & SVF::AUTOSCALE) != SVF::NIL) {
            // If auto-scale is enabled, access the top-level viewport and set the Width and Height to 100%

            auto view = Self->Scene->Viewport;
            while ((view) and (view->classID() != CLASSID::VECTORVIEWPORT)) view = (objVectorViewport *)view->Next;
            if (view) {
               view->getWidth(Self->AutoscaleWidth);
               view->getHeight(Self->AutoscaleHeight);
               view->setWidth(Unit(1.0, FD_SCALED));
               view->setHeight(Unit(1.0, FD_SCALED));
            }
         }
      }
      else {
         FreeResource(xml);
         error = ERR::Init;
      }
   }
   else error = ERR::NewObject;

end:
#ifndef DEBUG
   AdjustLogLevel(-1);
#endif
   return error;
}

//********************************************************************************************************************

static bool read_integer_value(std::string_view Value, int &Result) noexcept
{
   Value = next_value(Value);
   if (Value.empty()) return false;

   auto [ next, error ] = std::from_chars(Value.data(), Value.data() + Value.size(), Result);
   if (error != std::errc()) return false;

   Value = next_value(std::string_view(next, Value.data() + Value.size() - next));
   return Value.empty();
}

//********************************************************************************************************************

static bool read_positive_integer_pair(std::string_view Value, int &X, int &Y) noexcept
{
   int values[2] = { 0, 0 };
   int count = 0;

   while (true) {
      Value = next_value(Value);
      if (Value.empty()) break;
      if (count >= 2) return false;

      auto [ next, error ] = std::from_chars(Value.data(), Value.data() + Value.size(), values[count]);
      if (error != std::errc()) return false;

      Value = std::string_view(next, Value.data() + Value.size() - next);
      count++;
   }

   if (not count) return false;
   if (values[0] <= 0) return false;
   if ((count > 1) and (values[1] <= 0)) return false;

   X = values[0];
   Y = (count > 1) ? values[1] : X;
   return true;
}

//********************************************************************************************************************

static bool read_positive_number_pair(std::string_view Value, double &X, double &Y) noexcept
{
   double values[2] = { 0.0, 0.0 };
   int count = 0;

   while (true) {
      Value = next_value(Value);
      if (Value.empty()) break;
      if (count >= 2) return false;

      auto [ next, error ] = std::from_chars(Value.data(), Value.data() + Value.size(), values[count]);
      if (error != std::errc()) return false;

      Value = std::string_view(next, Value.data() + Value.size() - next);
      count++;
   }

   if (not count) return false;
   if (values[0] <= 0.0) return false;
   if ((count > 1) and (values[1] <= 0.0)) return false;

   X = values[0];
   Y = (count > 1) ? values[1] : X;
   return true;
}

//********************************************************************************************************************
// Splits a list of one or two values separated by white-space or commas.  The second value defaults to the first.
// Returns false if the list is malformed.

static bool read_value_pair(std::string_view Value, std::string_view &First, std::string_view &Second) noexcept
{
   constexpr std::string_view separators = " \t\r\n,";
   Value = kt::font_traits::trim(Value);
   const auto end = Value.find_first_of(separators);
   First = Value.substr(0, end);
   if (First.empty()) return false;

   if (end IS std::string_view::npos) {
      Second = First;
      return true;
   }

   Second = kt::font_traits::trim(Value.substr(end));
   if (Second.starts_with(',')) Second = kt::font_traits::trim(Second.substr(1));
   return (not Second.empty()) and (Second.find_first_of(separators) IS std::string_view::npos);
}

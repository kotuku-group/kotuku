#include "../link/filter_list.h"
#include "../link/painter_list.h"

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

static void parse_input_source(extSVG *Self, objFilterEffect *Effect, std::string_view Input)
{
   const auto type = standard_filter_input(Input);
   if (type IS VSF::REFERENCE) {
      if (auto it = Self->Effects.find(Input); it != Self->Effects.end()) {
         Effect->setInput(it->second);
         return;
      }
      svg_log().warning("Unrecognised input '%.*s'", int(Input.size()), Input.data());
   }
   Effect->setSourceType(type);
}

static void parse_input_mix(extSVG *Self, objFilterEffect *Effect, std::string_view Input)
{
   const auto type = standard_filter_input(Input);
   if (type IS VSF::REFERENCE) {
      if (auto it = Self->Effects.find(Input); it != Self->Effects.end()) {
         Effect->setMix(it->second);
         return;
      }
      svg_log().warning("Unrecognised mix input '%.*s'", int(Input.size()), Input.data());
   }
   Effect->setMixType(type);
}

//********************************************************************************************************************
// Note that all offsets are percentages.

static std::vector<Transition> process_transition_stops(const objXML::TAGS &Tags)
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

template<class T = double> kt::vector<T> read_array(std::string_view Value, int Limit = 0x7fffffff)
{
   kt::vector<T> result;

   if (iequals("none", Value)) return result;

   while ((not Value.empty()) and (std::ssize(result) < Limit)) {
      Value = next_value(Value);
      if (Value.empty()) return result;

      auto num = read_unit(Value);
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

// Reads up to Limit finite numbers separated by whitespace or commas.  An empty list is valid.

template<class T> static bool read_number_list(std::string_view Value, T &Values, size_t Limit,
   bool Strict = false) noexcept
{
   Values.clear();
   size_t i = 0;
   while (i < Value.size()) {
      bool comma = false;
      while (i < Value.size()) {
         if (Value[i] IS ',') {
            if (Strict and (comma or Values.empty())) return false;
            comma = true;
         }
         else if (not std::isspace((unsigned char)Value[i])) break;
         ++i;
      }
      if (i >= Value.size()) return not (Strict and comma);
      const auto start = i;
      while ((i < Value.size()) and (Value[i] != ',') and (not std::isspace((unsigned char)Value[i]))) i++;
      const auto number = kt::font_traits::parse_number(Value.substr(start, i - start));
      if ((not number) or (Values.size() >= Limit)) return false;
      Values.push_back(*number);
   }
   return true;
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

#include "xvg_params.cpp"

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

   // DataFeed retains earlier artwork, but a detached feedback filter no longer prevents reuse.
   const bool feedback = std::ranges::any_of(filters, [](const auto &Entry) {
      return Entry.second.Active and Entry.second.HasFeedback;
   });
   if (Self->has_playback() or feedback) Self->Flags &= ~SVF::STATIC;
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

      const auto kind = svg_tag_hash(tag);
      if (is_animation_tag(kind)) continue;
      switch (kind) {
         case SVF_filter: add_filter(tag); break;

         case SVF_defs:
            for (const auto &child : tag.Children) {
               if (child.isTag() and svg_tag_is(child, SVF_filter)) add_filter(child);
            }
            break;

         case 0: // Elements from other namespaces are ignored by the parser
         case SVF_title: case SVF_desc: case strhash("metadata"): case SVF_style:
         case SVF_kotuku_params: case SVF_kotuku_let: case SVF_kotuku_prolog: case SVF_kotuku_data:
         case SVF_kotuku_lighting:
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

static void reset_parse_state(extSVG *Self)
{
   // Animation records can retain pointers into the XML tree.  Discard them before replacing that tree.
   clear_animation_input(Self);
   Self->InputNodes.clear();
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
}

//********************************************************************************************************************

static ERR load_svg_xml(extSVG *Self, std::string_view Path, std::string_view Buffer)
{
   objXML *xml;
   if (NewLocalObject(CLASSID::XML, &xml) != ERR::Okay) return ERR::NewObject;
   auto cleanup = kt::Defer([&] { if (xml) FreeResource(xml); });

   xml->setFlags(XMF::NAMESPACE_AWARE|XMF::WELL_FORMED);
   if (Path.empty()) xml->setStatement(Buffer);
   else if (wildcmp("*.svgz", Path)) {
      // The XML object owns the file, which in turn owns the decompression stream.
      auto file = objFile::create::global(fl::Owner(xml->UID), fl::Path(Path), fl::Flags(FL::READ));
      if (not file) return ERR::CreateObject;
      auto stream = objCompressedStream::create::global(fl::Owner(file->UID), fl::Input(file));
      if (not stream) return ERR::CreateObject;
      xml->setSource(stream);
   }
   else xml->setPath(Path);

   if (InitObject(xml) != ERR::Okay) return ERR::Init;
   Self->XML = std::exchange(xml, nullptr);
   return ERR::Okay;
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
   auto pop_path = kt::Defer([] { glActivePaths.pop_back(); });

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
   auto restore_level = kt::Defer([] { AdjustLogLevel(-1); });
#endif

   reset_parse_state(Self);
   if (has_query) parse_query_params(Self, query);

   auto error = load_svg_xml(Self, Path, Buffer);
   if (error != ERR::Okay) return error;

   auto xml = Self->XML;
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

   discover_document_params(Self, xml->Tags);

   // An effect is applied to a target vector directly instead of being drawn inside it.

   release_effect(Self);

   std::vector<std::string> effect_filters;
   if (Self->Target and (Self->Target->baseClassID() IS CLASSID::VECTOR)) {
      effect_filters = find_effect_filters(Self, xml->Tags, Path);
      if (not effect_filters.empty()) {
         error = create_effect_scene(Self, document_compliance(Self, xml->Tags));
         if (error != ERR::Okay) return error;
      }
   }

   OBJECTPTR parent = (Self->Target and (not Self->IsEffect)) ? Self->Target : Self->Scene;

   objVector *sibling = nullptr;
   for (auto &scan : xml->Tags) {
      if (svg_tag_is(scan, SVF_svg)) {
         svgState state(Self);

         // Index IDs before processing references to elements later in the document.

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
         auto gradient_parent = Self->GradientParents.find(style.tag.ID);
         if (gradient_parent != Self->GradientParents.end()) style.parent = gradient_parent->second;
      }
   }
   refresh_animated_paints(Self);
   prepare_animations(Self);

   if (Self->IsEffect) {
      if (error = apply_effect(Self, effect_filters); error != ERR::Okay) {
         release_effect(Self);
         return error;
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

template<typename T>
static bool read_positive_pair(std::string_view Value, T &X, T &Y) noexcept
{
   T values[2];
   int count = 0;

   Value = next_value(Value);
   while (not Value.empty()) {
      if (count >= 2) return false;
      const auto end = Value.data() + Value.size();
      auto [next, error] = std::from_chars(Value.data(), end, values[count]);
      if ((error != std::errc()) or (values[count] <= 0)) return false;
      Value = next_value(std::string_view(next, end - next));
      count++;
   }

   if (not count) return false;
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

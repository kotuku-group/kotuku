#include "../vector/colour_adjustment.h"
#include "../vector/painters/gradient_diffusion_subdivision.h"

// Kōtuku SVG extensions:
//   It is possible to reference in-built colourmaps via 'href'
//   The fx,fy values can be placed outside of the radial gradient if 'focalPoint="unbound"' is used
//   The resolution value can be defined to lower the rate of colour sampling.
//   The gamma value biases the colour ramp towards its first colour (above 1) or last colour (below 1).
//   Stop-based gradients accept oklab, oklch and pigment for color-interpolation, with an optional hue arc after oklch.

static ERR parse_gradient_interpolation(objGradient *Gradient, std::string_view Value)
{
   const auto space = next_xml_word(Value);
   const auto method = next_xml_word(Value);
   if (iequals(space, "oklch")) {
      auto hue_method = GHM::SHORTER;
      if (not method.empty()) {
         if ((not iequals(next_xml_word(Value), "hue")) or (not next_xml_word(Value).empty())) return ERR::InvalidValue;
         if (iequals(method, "longer"))          hue_method = GHM::LONGER;
         else if (iequals(method, "increasing")) hue_method = GHM::INCREASING;
         else if (iequals(method, "decreasing")) hue_method = GHM::DECREASING;
         else if (not iequals(method, "shorter")) return ERR::InvalidValue;
      }
      if (auto error = Gradient->setHueMethod(hue_method); error != ERR::Okay) return error;
      return Gradient->setInterpolation(GCI::OKLCH);
   }

   if (not method.empty()) return ERR::InvalidValue;

   if (iequals(space, "oklab")) {
      if (auto error = Gradient->setInterpolation(GCI::OKLAB); error != ERR::Okay) return error;
      return Gradient->setHueMethod(GHM::SHORTER);
   }

   if (iequals(space, "pigment")) {
      if (auto error = Gradient->setInterpolation(GCI::PIGMENT); error != ERR::Okay) return error;
      return Gradient->setHueMethod(GHM::SHORTER);
   }

   const auto old_space = Gradient->ColourSpace;
   if (iequals(space, "auto") or iequals(space, "linearRGB")) Gradient->ColourSpace = VCS::LINEAR_RGB;
   else if (iequals(space, "sRGB"))                           Gradient->ColourSpace = VCS::SRGB;
   else if (iequals(space, "inherit"))                        Gradient->ColourSpace = VCS::INHERIT;
   else return ERR::InvalidValue;

   const auto error = Gradient->setInterpolation(GCI::DEFAULT);
   if (error != ERR::Okay) Gradient->ColourSpace = old_space;
   return error;
}

// SVG easing names are case-sensitive.  The gradient map filter also accepts other capitalisations.

static std::optional<GEZ> read_easing(std::string_view Value, bool IgnoreCase = false) noexcept
{
   static constexpr std::pair<std::string_view, GEZ> names[] = {
      { "linear", GEZ::LINEAR }, { "in", GEZ::IN }, { "out", GEZ::OUT }, { "inOut", GEZ::IN_OUT },
      { "cubicIn", GEZ::CUBIC_IN }, { "cubicOut", GEZ::CUBIC_OUT }, { "cubicInOut", GEZ::CUBIC_IN_OUT },
      { "circleIn", GEZ::CIRCLE_IN }, { "circleOut", GEZ::CIRCLE_OUT }, { "circleInOut", GEZ::CIRCLE_IN_OUT }
   };

   for (const auto &[name, easing] : names) {
      if (IgnoreCase ? iequals(Value, name) : (Value IS name)) return easing;
   }
   return std::nullopt;
}

static ERR gradient_defaults(objGradient *Gradient, uint32_t Attrib, const std::string &Value)
{
   switch (Attrib) {
      case SVF_resolution:
         Gradient->setResolution(svtonum<double>(Value));
         return ERR::Okay;

      case SVF_colour_interpolation:
      case SVF_color_interpolation:
         return parse_gradient_interpolation(Gradient, Value);

      case SVF_easing:
         if (auto easing = read_easing(Value)) Gradient->setEasing(*easing);
         else svg_log().warning("Unrecognised gradient easing '%s'", Value.c_str());
         return ERR::Okay;

      case SVF_gamma: {
         const auto gamma = kt::font_traits::parse_number(Value);
         if ((not gamma) or (Gradient->setGamma(*gamma) != ERR::Okay)) {
            svg_log().warning("Invalid gradient gamma '%s'", Value.c_str());
         }
         return ERR::Okay;
      }

      // Ignored attributes (sometimes defined to propagate to child tags)
      case SVF_colour:
      case SVF_stop_colour:
      case SVF_color:
      case SVF_stop_color:
      case SVF_stop_opacity:
         return ERR::Okay;
   }

   return ERR::NoSupport;
}

//********************************************************************************************************************

static void set_gradient_units(const XTag &Tag, objGradient *Gradient) noexcept
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (iequals("gradientUnits", Tag.Attribs[a].Name)) {
         if (iequals("userSpaceOnUse", Tag.Attribs[a].Value)) Gradient->Units = VUNIT::USERSPACE;
         else if (iequals("objectBoundingBox", Tag.Attribs[a].Value)) Gradient->Units = VUNIT::BOUNDING_BOX;
         break;
      }
   }
}

//********************************************************************************************************************

// Percentages remain relative to the referencing viewport in user space.  In bounding-box units even bare
// numbers are fractions of the box.

static void set_gradient_unit(auto *Gradient, std::string_view Value, auto Setter)
{
   Value = trim_ws(Value);
   if (Value.starts_with('+')) {
      Value.remove_prefix(1);
      if (Value.empty() or Value.starts_with('-') or is_ws(Value.front())) return;
   }

   // Leave the default or inherited coordinate intact on a malformed length.
   const bool scaled = (Gradient->Units IS VUNIT::BOUNDING_BOX) or Value.ends_with('%');
   const auto number = try_read_unit(Value);
   if (number and Value.empty() and std::isfinite(*number)) {
      (Gradient->*Setter)(Unit(*number, scaled ? FD_SCALED : 0));
   }
}

//********************************************************************************************************************

static std::optional<VSPREAD> gradient_spread(const std::string &Value) noexcept
{
   if (iequals("pad", Value)) return VSPREAD::PAD;
   if (iequals("reflect", Value)) return VSPREAD::REFLECT;
   if (iequals("repeat", Value)) return VSPREAD::REPEAT;
   return std::nullopt;
}

static void set_gradient_spread_method(objGradient *Gradient, const std::string &Value) noexcept
{
   if (auto spread = gradient_spread(Value)) Gradient->setSpreadMethod(*spread);
}

//********************************************************************************************************************

static void warn_unknown_gradient_attribute(extSVG *Self, svg_log &Log, const XTag &Tag,
   const std::string &Name) noexcept
{
   if ((Name.find(':') != std::string::npos) or is_general_attrib(Self, Tag, Name)) return;
   Log.warning("%s attribute '%s' unrecognised @ line %d", Tag.name(), Name.c_str(), Tag.LineNo);
}

//********************************************************************************************************************
// Shared resolver for <stop> colour attributes, used by both the generic gradient stop parser and mesh gradient
// stops.  Inline style declarations are converted to real attributes at load time (see convert_styles()), so only
// presentation attributes require handling here.  Style-derived attributes are appended after the presentation
// attributes, so processing in order gives them CSS precedence.  'inherit' resolves against the current state's
// stop-color/stop-opacity and 'currentColor' against the current 'color' value.

FRGB svgState::resolve_stop_colour(const XTag &Tag, double *Opacity) noexcept
{
   FRGB colour(0,0,0,1);
   double stop_opacity = 1.0;
   std::string local_colour = m_colour;
   for (size_t a=1; a < Tag.Attribs.size(); a++) {
      const auto &attr = Tag.Attribs[a];
      if (((attr.Name IS "color") or (attr.Name IS "colour")) and (attr.Value != "inherit")) local_colour = attr.Value;
   }

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &name  = Tag.Attribs[a].Name;
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      if ((iequals("stop-color", name)) or (iequals("stop-colour", name))) {
         VectorPainter painter;
         if (iequals("inherit", value)) {
            if (not m_stop_colour.empty()) {
               vec::ReadPainter(Self->Scene, m_stop_colour, &painter, nullptr);
               colour = painter.Colour;
            }
            // With no inherited value, 'inherit' resolves to the initial stop-color.  It must still
            // overwrite any colour set by an earlier attribute (style declarations arrive last and win).
            else colour = FRGB(0,0,0,1);
         }
         else if ((iequals("currentColor", value)) or (iequals("currentColour", value))) {
            vec::ReadPainter(Self->Scene, local_colour, &painter, nullptr);
            colour = painter.Colour;
         }
         else {
            vec::ReadPainter(Self->Scene, value, &painter, nullptr);
            colour = painter.Colour;
         }
      }
      else if (iequals("stop-opacity", name)) {
         if (iequals("inherit", value)) stop_opacity = (m_stop_opacity >= 0) ? m_stop_opacity : 1.0;
         else stop_opacity = svtonum<double>(value);
      }
   }

   if (Opacity) *Opacity = stop_opacity;
   else colour.Alpha = float(double(colour.Alpha) * stop_opacity);
   return colour;
}

//********************************************************************************************************************
// Retain the individual offsets and alpha components for animation sampling.

std::vector<svgGradientStop> svgState::parse_gradient_stops(const XTag &Tag) noexcept
{
   svg_log log(__FUNCTION__);

   log.traceBranch();

   std::vector<svgGradientStop> stops;
   for (auto &scan : Tag.Children) {
      if (svg_tag_hash(scan) IS kt::strhash("stop")) {
         if (not passes_xvg_condition(Self, scan, m_param_scope)) continue;
         svg_error_tag error_tag(Self, scan);
         auto &entry = stops.emplace_back();
         entry.stop.Offset = 0;
         entry.stop.RGB = resolve_stop_colour(scan, &entry.opacity);

         for (int a=1; a < std::ssize(scan.Attribs); a++) {
            auto &name  = scan.Attribs[a].Name;
            auto &value = scan.Attribs[a].Value;
            if (value.empty()) continue;

            if (iequals("offset", name)) {
               const auto offset = svtonum<double>(value) * (value.find('%') != value.npos ? 0.01 : 1.0);
               entry.stop.Offset = std::clamp(offset, 0.0, 1.0);
            }
            else if (iequals("stop-color", name));   // Resolved by resolve_stop_colour()
            else if (iequals("stop-colour", name));  // Resolved by resolve_stop_colour()
            else if (iequals("stop-opacity", name)); // Resolved by resolve_stop_colour()
            else if (is_conditional_attrib(name)) continue;
            else if (iequals("id", name)) {
               log.trace("Use of id attribute in <stop/> ignored.");
            }
            else if (not is_general_attrib(Self, scan, name)) {
               log.warning("Unable to process stop attribute '%s'", name.c_str());
            }
         }
      }
      else if (scan.isTag()) {
         const auto kind = svg_tag_hash(scan);
         // Filter primitives can have both stops and parameter maps.
         if (not is_definition_animation(kind) and (kind != SVF_kotuku_param)) {
            log.warning("Unknown element in gradient, '%s'", scan.name());
         }
      }
   }

   return stops;
}

//********************************************************************************************************************

static kt::vector<GradientStop> gradient_stop_ramp(std::span<const svgGradientStop> Stops)
{
   kt::vector<GradientStop> ramp;
   double last_offset = 0;
   for (const auto &entry : Stops) {
      auto &stop = ramp.emplace_back(entry.stop);
      stop.Offset = last_offset = std::max(stop.Offset, last_offset);
      stop.RGB.Alpha = float(double(stop.RGB.Alpha) * entry.opacity);
   }

   // SVG single-stop gradients paint a solid colour.  Coincident stops avoid a full OKLCH longer-hue sweep.

   if (ramp.size() IS 1) {
      ramp[0].Offset = 0;
      ramp.emplace_back(ramp[0]);
   }

   return ramp;
}

const kt::vector<GradientStop> svgState::process_gradient_stops(const XTag &Tag) noexcept
{
   return gradient_stop_ramp(parse_gradient_stops(Tag));
}

//********************************************************************************************************************

ERR svgState::parse_gradient_href(const std::string &Value, objGradient *Gradient, bool *ProcessStops) noexcept
{
   if (Value.starts_with("url(#cmap:")) {
      auto end = Value.find(')');
      if (end != std::string::npos) {
         auto cmap = Value.substr(5, end - 5);
         if ((Gradient->setColourMap(cmap) IS ERR::Okay) and ProcessStops) *ProcessStops = false;
      }
   }
   else if (auto other = find_href_tag(Self, Value)) {
      if (std::ranges::find(m_gradient_refs, other) != m_gradient_refs.end()) return ERR::Okay;
      m_gradient_refs.push_back(other);
      auto restore_refs = deferred_call([this] { m_gradient_refs.pop_back(); });
      std::optional<ParamScope> paint_scope;
      if (m_param_scope) paint_scope = param_values_only(*m_param_scope);
      ParamGuard param_guard(Self, *other, paint_scope ? &*paint_scope : nullptr);
      std::string dummy;

      const auto tag = svg_tag_hash(*other);
      const auto type = Gradient->classID();

      // Parse matching gradients into the destination before applying its local overrides.
      if ((tag IS SVF_radialGradient) and (type IS CLASSID::GRADIENTRADIAL)) {
         parse_stop_gradient(*other, (objGradientRadial *)Gradient, dummy);
      }
      else if ((tag IS SVF_linearGradient) and (type IS CLASSID::GRADIENTLINEAR)) {
         parse_stop_gradient(*other, (objGradientLinear *)Gradient, dummy);
      }
      else if ((tag IS SVF_diamondGradient) and (type IS CLASSID::GRADIENTDIAMOND)) {
         parse_stop_gradient(*other, (objGradientDiamond *)Gradient, dummy);
      }
      else if ((tag IS SVF_contourGradient) and (type IS CLASSID::GRADIENTCONTOUR)) {
         parse_stop_gradient(*other, (objGradientContour *)Gradient, dummy);
      }
      else if ((tag IS SVF_distalGradient) and (type IS CLASSID::GRADIENTDISTAL)) {
         parse_stop_gradient(*other, (objGradientDistal *)Gradient, dummy);
      }
      else if ((tag IS SVF_conicGradient) and (type IS CLASSID::GRADIENTCONIC)) {
         parse_stop_gradient(*other, (objGradientConic *)Gradient, dummy);
      }
      else if ((tag IS SVF_meshgradient) and (type IS CLASSID::GRADIENTMESH)) {
         parse_meshgradient(*other, (objGradientMesh *)Gradient, dummy);
      }
      else if ((tag IS SVF_diffusionGradient) and (type IS CLASSID::GRADIENTDIFFUSION)) {
         auto state = *this;
         return state.parse_diffusiongradient(*other, (objGradientDiffusion *)Gradient, dummy);
      }
      else if ((tag IS SVF_radialGradient) or (tag IS SVF_linearGradient) or (tag IS SVF_diamondGradient) or
               (tag IS SVF_contourGradient) or (tag IS SVF_distalGradient) or (tag IS SVF_conicGradient)) {
         // Different shapes share ramp settings and stops.  Geometry setters use shape-specific field dictionaries.
         bool process_stops = true;
         if (auto error = parse_gradient_hrefs(*other, Gradient, &process_stops); error != ERR::Okay) return error;
         set_gradient_units(*other, Gradient);
         std::optional<std::string_view> interpolation;
         for (size_t a=1; a < other->Attribs.size(); a++) {
            const auto &attr = other->Attribs[a];
            const auto hash = strhash(attr.Name);
            if ((type IS CLASSID::GRADIENTDIFFUSION) and
                ((hash IS SVF_color_interpolation) or (hash IS SVF_colour_interpolation))) {
               interpolation = attr.Value;
            }
            else if (attr.Value.empty()) continue;
            else if (hash IS SVF_gradientTransform) Gradient->setTransform(attr.Value);
            else if (hash IS SVF_spreadMethod) set_gradient_spread_method(Gradient, attr.Value);
            else gradient_defaults(Gradient, hash, attr.Value);
         }
         if (interpolation) {
            if (auto error = parse_gradient_interpolation(Gradient, *interpolation); error != ERR::Okay) return error;
         }
         set_gradient_stops(*other, Gradient, process_stops);
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************

ERR svgState::parse_gradient_hrefs(const XTag &Tag, objGradient *Gradient, bool *ProcessStops) noexcept
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      auto attrib = strhash(Tag.Attribs[a].Name);
      if ((attrib IS SVF_href) or (attrib IS SVF_xlink_href)) {
         if (auto error = parse_gradient_href(val, Gradient, ProcessStops); error != ERR::Okay) return error;
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************

void svgState::parse_gradient_defaults(svg_log &Log, const XTag &Tag, objGradient *Gradient, uint32_t Attrib,
   const std::string &Name, const std::string &Value, std::string &ID) noexcept
{
   switch (Attrib) {
      case SVF_gradientUnits:
         break; // Already processed before interpreting coordinate values.

      case SVF_gradientTransform:
         Gradient->setTransform(Value);
         break;

      case SVF_spreadMethod:
         set_gradient_spread_method(Gradient, Value);
         break;

      case SVF_id:
         ID = Value;
         break;

      case SVF_href:
      case SVF_xlink_href:
         break;

      default:
         if (gradient_defaults(Gradient, Attrib, Value) != ERR::Okay) {
            warn_unknown_gradient_attribute(Self, Log, Tag, Name);
         }
         break;
   }
}

//********************************************************************************************************************

// Keep the mode and parameters together so that a malformed override preserves an inherited adjustment.

template<class T> static void parse_gradient_adjustment(T *Target, const XTag &Tag, const std::string *Mode,
   const std::string *Values) noexcept
{
   if ((not Mode) and (not Values)) return;

   const auto &names = colour_adjustment::glModeNames;
   const auto it = std::ranges::find(names, Mode ? trim_ws(*Mode) : std::string_view());
   kt::vector<double> input;
   if ((it IS names.end()) or (Values and (not read_number_list(*Values, input, colour_adjustment::CM_SIZE, true))) or
       (Target->setAdjustment(CM(it - names.begin()), input) != ERR::Okay)) {
      svg_log(__FUNCTION__).warning("Invalid or unsupported colour adjustment on %s.", Tag.name());
   }
}

//********************************************************************************************************************

void svgState::set_gradient_stops(const XTag &Tag, objGradient *Gradient, bool ProcessStops) noexcept
{
   parse_gradient_adjustment(Gradient, Tag, find_kotuku_attrib(Self, Tag, "colourMode"),
      find_kotuku_attrib(Self, Tag, "colourValues"));

   if (ProcessStops) {
      auto stops = process_gradient_stops(Tag);
      if (stops.size() >= 2) {
         std::span<GradientStop> span(stops.data(), stops.size());
         Gradient->setStops(span);
         const auto parent = Self->GradientParents.find(Tag.ID);
         register_style(Self, Gradient->UID, parent IS Self->GradientParents.end() ? m_style_parent : parent->second,
            Tag, m_param_scope, true);
      }
   }
}

//********************************************************************************************************************

struct SVGMeshPoint {
   double x = 0;
   double y = 0;
};

struct SVGMeshPatchEdge {
   SVGMeshPoint p0, c0, c1, p1;
};

struct SVGMeshPatch {
   SVGMeshPatchEdge edge[4];
   FRGB corner[4];
};

static SVGMeshPatchEdge reverse_mesh_edge(const SVGMeshPatchEdge &Edge) noexcept
{
   return SVGMeshPatchEdge { Edge.p1, Edge.c1, Edge.c0, Edge.p0 };
}

static bool read_mesh_stop_path(const XTag &Tag, std::string &Path) noexcept
{
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      if (iequals("path", Tag.Attribs[a].Name)) {
         Path = Tag.Attribs[a].Value;
         return not Path.empty();
      }
   }
   return false;
}

// Mesh stop path grammar (SVG 2 mesh gradient proposal, svgwg.org): each <stop> 'path' consists of exactly one
// segment drawn with a single 'C', 'c', 'L' or 'l' command, starting from the previous stop's end point.  The
// closing stop of a fully specified patch may instead use 'Z'/'z', which draws a straight line back to the patch
// origin.  Multi-segment paths are not part of the grammar and are rejected.  Returns nullptr on success,
// otherwise a description of the fault.

static const char * parse_mesh_edge_path(const std::string &Path, const SVGMeshPoint &Start, SVGMeshPatchEdge &Edge,
   const SVGMeshPoint *Close = nullptr) noexcept
{
   Edge.p0 = Start;
   std::string_view scan(Path);
   auto skip_separators = [](std::string_view &Scan) noexcept {
      while ((not Scan.empty()) and ((Scan.front() <= 0x20) or (Scan.front() IS ','))) Scan.remove_prefix(1);
   };

   skip_separators(scan);
   if (scan.empty()) return "empty stop path";

   const char cmd = scan.front();
   scan.remove_prefix(1);

   std::vector<double> numbers;
   while (not scan.empty()) {
      skip_separators(scan);
      if (scan.empty()) break;

      char *end = nullptr;
      const double value = std::strtod(scan.data(), &end);
      if (end IS scan.data()) return "unrecognised character in stop path";
      if (not std::isfinite(value)) return "non-finite number in stop path";
      numbers.push_back(value);
      scan.remove_prefix(size_t(end - scan.data()));
   }

   auto straight_line = [&Edge](const SVGMeshPoint &From, const SVGMeshPoint &To) noexcept {
      const double dx = To.x - From.x;
      const double dy = To.y - From.y;
      Edge.c0 = SVGMeshPoint { From.x + (dx / 3.0), From.y + (dy / 3.0) };
      Edge.c1 = SVGMeshPoint { From.x + (dx * 2.0 / 3.0), From.y + (dy * 2.0 / 3.0) };
      Edge.p1 = To;
   };

   switch (cmd) {
      case 'C':
      case 'c':
         if (numbers.size() > 6) return "multi-segment stop paths are not supported";
         if (numbers.size() != 6) return "curve commands require six numbers";
         if (cmd IS 'C') {
            Edge.c0 = SVGMeshPoint { numbers[0], numbers[1] };
            Edge.c1 = SVGMeshPoint { numbers[2], numbers[3] };
            Edge.p1 = SVGMeshPoint { numbers[4], numbers[5] };
         }
         else {
            Edge.c0 = SVGMeshPoint { Start.x + numbers[0], Start.y + numbers[1] };
            Edge.c1 = SVGMeshPoint { Start.x + numbers[2], Start.y + numbers[3] };
            Edge.p1 = SVGMeshPoint { Start.x + numbers[4], Start.y + numbers[5] };
         }
         return nullptr;

      case 'L':
      case 'l':
         if (numbers.size() > 2) return "multi-segment stop paths are not supported";
         if (numbers.size() != 2) return "line commands require two numbers";
         if (cmd IS 'L') straight_line(Start, SVGMeshPoint { numbers[0], numbers[1] });
         else straight_line(Start, SVGMeshPoint { Start.x + numbers[0], Start.y + numbers[1] });
         return nullptr;

      case 'Z':
      case 'z':
         if (not Close) return "'Z' is only permitted on the closing stop of a fully specified patch";
         if (not numbers.empty()) return "'Z' does not accept numbers";
         straight_line(Start, *Close);
         return nullptr;

      default:
         return "unsupported stop path command";
   }
}

static MeshPatchRecord mesh_patch_record_from_patch(const SVGMeshPatch &Patch) noexcept
{
   MeshPatchRecord record = {};

   record.Top.StartX    = Patch.edge[0].p0.x; record.Top.StartY = Patch.edge[0].p0.y;
   record.Top.X1        = Patch.edge[0].c0.x; record.Top.Y1 = Patch.edge[0].c0.y;
   record.Top.X2        = Patch.edge[0].c1.x; record.Top.Y2 = Patch.edge[0].c1.y;
   record.Top.EndX      = Patch.edge[0].p1.x; record.Top.EndY = Patch.edge[0].p1.y;
   record.Right.StartX  = Patch.edge[1].p0.x; record.Right.StartY = Patch.edge[1].p0.y;
   record.Right.X1      = Patch.edge[1].c0.x; record.Right.Y1 = Patch.edge[1].c0.y;
   record.Right.X2      = Patch.edge[1].c1.x; record.Right.Y2 = Patch.edge[1].c1.y;
   record.Right.EndX    = Patch.edge[1].p1.x; record.Right.EndY = Patch.edge[1].p1.y;
   record.Bottom.StartX = Patch.edge[2].p0.x; record.Bottom.StartY = Patch.edge[2].p0.y;
   record.Bottom.X1     = Patch.edge[2].c0.x; record.Bottom.Y1 = Patch.edge[2].c0.y;
   record.Bottom.X2     = Patch.edge[2].c1.x; record.Bottom.Y2 = Patch.edge[2].c1.y;
   record.Bottom.EndX   = Patch.edge[2].p1.x; record.Bottom.EndY = Patch.edge[2].p1.y;
   record.Left.StartX   = Patch.edge[3].p0.x; record.Left.StartY = Patch.edge[3].p0.y;
   record.Left.X1       = Patch.edge[3].c0.x; record.Left.Y1 = Patch.edge[3].c0.y;
   record.Left.X2       = Patch.edge[3].c1.x; record.Left.Y2 = Patch.edge[3].c1.y;
   record.Left.EndX     = Patch.edge[3].p1.x; record.Left.EndY = Patch.edge[3].p1.y;
   record.TopLeft       = Patch.corner[0];
   record.TopRight      = Patch.corner[1];
   record.BottomRight   = Patch.corner[2];
   record.BottomLeft    = Patch.corner[3];

   return record;
}

// Snap the closing edge of a fully specified patch back to the patch origin so that numeric drift in authored
// files cannot leave the patch unclosed.  Warn when the gap is large relative to the patch extent, as that
// suggests an authoring error rather than rounding drift.

static void close_mesh_patch(svg_log &Log, SVGMeshPatch &Patch) noexcept
{
   auto &closing = Patch.edge[3];
   const auto &origin = Patch.edge[0].p0;
   const double dx = closing.p1.x - origin.x;
   const double dy = closing.p1.y - origin.y;
   const double gap = std::sqrt((dx * dx) + (dy * dy));

   double extent = 0;
   for (auto &edge : Patch.edge) {
      extent = std::max({ extent, std::abs(edge.p1.x - edge.p0.x), std::abs(edge.p1.y - edge.p0.y) });
   }

   if (gap > std::max(extent, 1.0) * 0.001) {
      Log.warning("Mesh patch closing edge misses the patch origin by %g units; snapping to close the patch.", gap);
   }

   closing.p1 = origin;
}

static bool read_mesh_patch_origin(const XTag &Tag, SVGMeshPoint &Origin) noexcept
{
   bool found_x = false;
   bool found_y = false;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &name = Tag.Attribs[a].Name;
      auto &value = Tag.Attribs[a].Value;
      if (value.empty()) continue;

      if (iequals("xvg:x", name) or iequals("kotuku:x", name)) { // kotuku: is the legacy prefix
         Origin.x = svtonum<double>(value);
         found_x = true;
      }
      else if (iequals("xvg:y", name) or iequals("kotuku:y", name)) {
         Origin.y = svtonum<double>(value);
         found_y = true;
      }
   }

   return found_x and found_y;
}

void svgState::parse_meshgradient(const XTag &Tag, objGradientMesh *Gradient, std::string &ID) noexcept
{
   svg_log log(__FUNCTION__);

   parse_gradient_hrefs(Tag, Gradient);
   set_gradient_units(Tag, Gradient);

   double start_x = 0;
   double start_y = 0;
   bool origin_set = false;
   GMT mode = GMT::UNDEFINED;

   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      if (val.empty()) continue;

      auto attrib = strhash(Tag.Attribs[a].Name);
      switch(attrib) {
         // Percentages scale to 0 - 1.0, matching bounding-box semantics (cf. parse_units()).  Under userspace
         // units the viewport size is not known at parse time, so a percentage resolves to the same fraction.
         case SVF_x: { auto v = std::string_view(val); start_x = read_unit(v); origin_set = true; break; }
         case SVF_y: { auto v = std::string_view(val); start_y = read_unit(v); origin_set = true; break; }
         case SVF_type:
            // A tag without a type attribute leaves any bicubic mode inherited via href intact.
            if (iequals("bicubic", val)) { mode = GMT::BICUBIC; }
            else if ((iequals("bilinear", val)) or (iequals("Coons", val))) { mode = GMT::LINEAR; }
            else log.warning("Mesh gradient type '%s' is not supported; using bilinear Coons patches.", val.c_str());
            break;

         default:
            parse_gradient_defaults(log, Tag, Gradient, attrib, Tag.Attribs[a].Name, val, ID);
            break;
      }
   }

   // The x/y origin only anchors locally defined rows.  A referencing tag without rows of its own cannot
   // re-anchor patches inherited via href because their geometry was baked when the href target was parsed,
   // so x/y is documented as ignored in that case.

   if (origin_set) {
      bool has_rows = false;
      for (auto &row_tag : Tag.Children) {
         if (svg_tag_hash(row_tag) IS SVF_meshrow) { has_rows = true; break; }
      }
      if (not has_rows) log.warning("x/y on a <meshgradient> without its own rows is ignored @ line %d.", Tag.LineNo);
   }

   std::vector<MeshPatchRecord> records;
   std::vector<SVGMeshPatch> previous_row;
   std::vector<SVGMeshPatch> current_row;
   int rows = 0;
   int columns = 0;
   bool rectangular = true;

   // Read one stop: parse its edge path and resolve its colour.  Returns nullptr on success or a fault description.

   auto read_stop = [&](const XTag &Stop, const SVGMeshPoint &Start, SVGMeshPatchEdge &Edge, FRGB &Colour,
         const SVGMeshPoint *Close) noexcept -> const char * {
      std::string path;
      if (not read_mesh_stop_path(Stop, path)) return "missing or empty stop path";
      if (auto fault = parse_mesh_edge_path(path, Start, Edge, Close)) return fault;
      Colour = resolve_stop_colour(Stop);
      return nullptr;
   };

   // Parse one <meshpatch>, appending it to current_row and records.  Returns nullptr on success or a fault
   // description.  Any fault aborts the entire gradient - a silently dropped patch would shift the remaining
   // patches left by one column and sew the wrong shared edges together.

   auto parse_patch = [&](const XTag &PatchTag) noexcept -> const char * {
      SVGMeshPatch patch = {};
      std::vector<const XTag *> stops;
      for (auto &stop_tag : PatchTag.Children) {
         if (svg_tag_hash(stop_tag) IS kt::strhash("stop")) stops.push_back(&stop_tag);
      }

      const int col = int(current_row.size());

      SVGMeshPoint independent_origin;
      if (read_mesh_patch_origin(PatchTag, independent_origin)) {
         if (stops.size() != 4) return "independent patches require exactly four stops";

         patch.edge[0].p0 = independent_origin;
         if (auto fault = read_stop(*stops[0], patch.edge[0].p0, patch.edge[0], patch.corner[1], nullptr)) return fault;
         patch.edge[1].p0 = patch.edge[0].p1;
         if (auto fault = read_stop(*stops[1], patch.edge[1].p0, patch.edge[1], patch.corner[2], nullptr)) return fault;
         patch.edge[2].p0 = patch.edge[1].p1;
         if (auto fault = read_stop(*stops[2], patch.edge[2].p0, patch.edge[2], patch.corner[3], nullptr)) return fault;
         patch.edge[3].p0 = patch.edge[2].p1;
         if (auto fault = read_stop(*stops[3], patch.edge[3].p0, patch.edge[3], patch.corner[0], &patch.edge[0].p0)) return fault;
         close_mesh_patch(log, patch);

         current_row.push_back(patch);
         records.push_back(mesh_patch_record_from_patch(patch));
         return nullptr;
      }

      // Expected stop counts under the shared-edge grammar: 4 for the first patch of the first row, 3 for
      // subsequent first-row patches and for the first patch of later rows, 2 otherwise.

      const size_t expected = (rows IS 0) ? ((col IS 0) ? 4 : 3) : ((col IS 0) ? 3 : 2);
      if (stops.size() != expected) return "unexpected number of stops for the patch's grid position";

      int stop_index = 0;
      if (rows IS 0) {
         if (col IS 0) patch.edge[0].p0 = SVGMeshPoint { start_x, start_y };
         else {
            auto &prev = current_row[size_t(col - 1)];
            patch.edge[3] = reverse_mesh_edge(prev.edge[1]);
            patch.edge[0].p0 = patch.edge[3].p1;
            patch.corner[0] = prev.corner[1];
            patch.corner[3] = prev.corner[2];
         }

         if (auto fault = read_stop(*stops[size_t(stop_index++)], patch.edge[0].p0,
            patch.edge[0], patch.corner[1], nullptr)) return fault;
      }
      else {
         if (col >= int(previous_row.size())) return "row contains more patches than the row above";
         auto &above = previous_row[size_t(col)];
         patch.edge[0] = reverse_mesh_edge(above.edge[2]);
         patch.corner[0] = above.corner[3];
         patch.corner[1] = above.corner[2];
      }

      patch.edge[1].p0 = patch.edge[0].p1;
      if (auto fault = read_stop(*stops[size_t(stop_index++)], patch.edge[1].p0,
         patch.edge[1], patch.corner[2], nullptr)) return fault;

      patch.edge[2].p0 = patch.edge[1].p1;
      if (auto fault = read_stop(*stops[size_t(stop_index++)], patch.edge[2].p0,
         patch.edge[2], patch.corner[3], nullptr)) return fault;

      if (col IS 0) {
         patch.edge[3].p0 = patch.edge[2].p1;
         if (auto fault = read_stop(*stops[size_t(stop_index++)], patch.edge[3].p0,
            patch.edge[3], patch.corner[0], &patch.edge[0].p0)) return fault;
         if (rows IS 0) close_mesh_patch(log, patch);
         else {
            patch.edge[3].p1 = patch.edge[0].p0;
            patch.corner[0] = previous_row[0].corner[3];
         }
      }
      else {
         auto &prev = current_row[size_t(col - 1)];
         if (rows != 0) patch.edge[3] = reverse_mesh_edge(prev.edge[1]);
         patch.edge[2].p1 = patch.edge[3].p0;
         patch.corner[3] = prev.corner[2];
         patch.corner[0] = prev.corner[1];
      }

      current_row.push_back(patch);
      records.push_back(mesh_patch_record_from_patch(patch));
      return nullptr;
   };

   const char *fault = nullptr;
   for (auto &row_tag : Tag.Children) {
      if (svg_tag_hash(row_tag) != SVF_meshrow) continue;

      current_row.clear();
      for (auto &patch_tag : row_tag.Children) {
         if (svg_tag_hash(patch_tag) != SVF_meshpatch) continue;

         if ((fault = parse_patch(patch_tag))) {
            log.warning("Discarding <meshgradient> @ line %d; row %d, patch %d: %s",
               patch_tag.LineNo, rows + 1, int(current_row.size()) + 1, fault);
            break;
         }
      }
      if (fault) break;

      if (not current_row.empty()) {
         if (columns IS 0) columns = int(current_row.size());
         else if (columns != int(current_row.size())) rectangular = false;

         previous_row = current_row;
         rows++;
      }
   }

   if (fault) {
      // A malformed patch invalidates the entire mesh, matching SVG's in-error paint server behaviour.  Clearing
      // the patches also discards any records inherited via href.
      Gradient->setPatches(std::span<const MeshPatchRecord>());
      return;
   }

   if (not records.empty()) {
      std::span<MeshPatchRecord> span(records.data(), records.size());
      Gradient->setPatches(span);

      if ((rectangular) and (rows > 0) and (columns > 0)) {
         Gradient->setRows(rows);
         Gradient->setColumns(columns);
      }
   }

   if (mode != GMT::UNDEFINED) Gradient->setMode(mode);
}

//********************************************************************************************************************

bool svgState::scan_stop_animations(XTag &Tag, Object *Target, int Index) noexcept
{
   const auto count = Self->Animations.size();
   scan_definition_animations(Tag, Target, Index);
   return (count != Self->Animations.size()) or Tag.attrib("id");
}

//********************************************************************************************************************

void svgState::scan_gradient_animations(XTag &Tag, objGradient *Gradient) noexcept
{
   scan_definition_animations(Tag, Gradient);
   bool animated_stops = false;
   int index = 0;
   for (auto &child : Tag.Children) {
      if (svg_tag_is(child, kt::strhash("stop"))) {
         if (scan_stop_animations(child, Gradient, index++)) animated_stops = true;
      }
   }
   if (animated_stops) Self->AnimatedStops.try_emplace(Gradient->UID, parse_gradient_stops(Tag));
}

//********************************************************************************************************************

// Diffusion curves accept a single open subpath using M/m, L/l, C/c and S/s with complete operand tuples.
// Parse directly into cubic MeshControl segments in one pass without invoking vec::ParsePath().

static const char * parse_diffusion_curve_path(std::string_view Path, std::vector<MeshControl> &Segments) noexcept
{
   Segments.clear();
   auto scan = Path;
   auto skip_space = [&scan]() {
      scan.remove_prefix(std::min(scan.find_first_not_of(" \t\r\n"), scan.size()));
   };

   skip_space();
   if ((not scan.starts_with('M')) and (not scan.starts_with('m'))) return "curve path must start with M or m";
   char cmd = scan.front();
   scan.remove_prefix(1);

   size_t arity = 2;
   size_t count = 0;
   double vals[6];
   double cur_x = 0.0, cur_y = 0.0;
   double ctrl_x = 0.0, ctrl_y = 0.0;
   bool prev_curve = false;

   constexpr size_t MAX_DIFFUSION_PATH_COMMANDS = 1000000;

   auto emit_tuple = [&]() -> const char * {
      if ((cmd != 'M') and (cmd != 'm') and (Segments.size() + 1 >= MAX_DIFFUSION_PATH_COMMANDS)) {
         Segments.clear();
         return "curve path exceeds maximum command limit";
      }

      switch (cmd) {
         case 'M': case 'm': {
            cur_x = vals[0];
            cur_y = vals[1];
            prev_curve = false;
            cmd = (cmd IS 'M') ? 'L' : 'l';
            return nullptr;
         }
         case 'L': case 'l': {
            const double nx = (cmd IS 'l') ? cur_x + vals[0] : vals[0];
            const double ny = (cmd IS 'l') ? cur_y + vals[1] : vals[1];
            if ((not std::isfinite(nx)) or (not std::isfinite(ny))) return "expected a finite curve coordinate";
            const double dx = nx - cur_x;
            const double dy = ny - cur_y;
            Segments.push_back({ cur_x, cur_y, nx, ny, cur_x + dx / 3.0, cur_y + dy / 3.0,
               cur_x + dx * 2.0 / 3.0, cur_y + dy * 2.0 / 3.0 });
            cur_x = nx;
            cur_y = ny;
            prev_curve = false;
            return nullptr;
         }
         case 'C': case 'c': {
            const bool rel = (cmd IS 'c');
            const double x1 = rel ? cur_x + vals[0] : vals[0];
            const double y1 = rel ? cur_y + vals[1] : vals[1];
            const double x2 = rel ? cur_x + vals[2] : vals[2];
            const double y2 = rel ? cur_y + vals[3] : vals[3];
            const double nx = rel ? cur_x + vals[4] : vals[4];
            const double ny = rel ? cur_y + vals[5] : vals[5];
            if ((not std::isfinite(x1)) or (not std::isfinite(y1)) or
                (not std::isfinite(x2)) or (not std::isfinite(y2)) or
                (not std::isfinite(nx)) or (not std::isfinite(ny))) return "expected a finite curve coordinate";
            Segments.push_back({ cur_x, cur_y, nx, ny, x1, y1, x2, y2 });
            ctrl_x = x2;
            ctrl_y = y2;
            cur_x = nx;
            cur_y = ny;
            prev_curve = true;
            return nullptr;
         }
         case 'S': case 's': {
            const bool rel = (cmd IS 's');
            const double x1 = prev_curve ? (2.0 * cur_x - ctrl_x) : cur_x;
            const double y1 = prev_curve ? (2.0 * cur_y - ctrl_y) : cur_y;
            const double x2 = rel ? cur_x + vals[0] : vals[0];
            const double y2 = rel ? cur_y + vals[1] : vals[1];
            const double nx = rel ? cur_x + vals[2] : vals[2];
            const double ny = rel ? cur_y + vals[3] : vals[3];
            if ((not std::isfinite(x1)) or (not std::isfinite(y1)) or
                (not std::isfinite(x2)) or (not std::isfinite(y2)) or
                (not std::isfinite(nx)) or (not std::isfinite(ny))) return "expected a finite curve coordinate";
            Segments.push_back({ cur_x, cur_y, nx, ny, x1, y1, x2, y2 });
            ctrl_x = x2;
            ctrl_y = y2;
            cur_x = nx;
            cur_y = ny;
            prev_curve = true;
            return nullptr;
         }
         default:
            return "unsupported curve path command";
      }
   };

   for (;;) {
      skip_space();
      if (scan.starts_with('+')) {
         scan.remove_prefix(1);
         if (scan.starts_with('-')) return "invalid sign in curve path";
      }

      double value;
      const auto [next, error] = std::from_chars(scan.data(), scan.data() + scan.size(), value);
      if ((error != std::errc()) or (not std::isfinite(value))) return "expected a finite curve coordinate";
      scan.remove_prefix(next - scan.data());
      vals[count++] = value;
      if (count IS arity) {
         if (auto fault = emit_tuple()) return fault;
         count = 0;
      }

      skip_space();
      if (scan.starts_with(',')) {
         scan.remove_prefix(1);
         continue; // A comma always requires another number, even at a tuple boundary.
      }
      if ((not scan.empty()) and (not std::isalpha(uint8_t(scan.front())))) continue;
      if (count != 0) return "incomplete curve path command";
      if (scan.empty()) break;

      cmd = scan.front();
      switch (cmd) {
         case 'L': case 'l': arity = 2; break;
         case 'C': case 'c': arity = 6; break;
         case 'S': case 's': arity = 4; break;
         case 'M': case 'm': return "curve path must have a single subpath";
         default: return "unsupported curve path command";
      }
      scan.remove_prefix(1);
   }

   if (Segments.empty()) return "curve path requires a move and at least one segment";
   return nullptr;
}

//********************************************************************************************************************

static std::string_view resolve_diffusion_colour(std::string_view Value, std::string_view CurrentColour) noexcept
{
   Value = trim_ws(Value);
   if (iequals(Value, "currentColor") or iequals(Value, "currentColour")) return trim_ws(CurrentColour);
   return Value;
}

// Rich curves require one complete colour per stop.  ReadPainter alone accepts trailing painters and incomplete
// function arguments.  Use the strict function grammar and omit the scene so URLs cannot register paint servers.

static bool read_diffusion_colour(std::string_view Value, std::string_view CurrentColour, FRGB &Colour) noexcept
{
   Value = resolve_diffusion_colour(Value, CurrentColour);
   if (Value.empty() or iequals(Value, "none") or Value.starts_with(',') or Value.starts_with(';')) return false;
   if ((Value.find('(') != Value.npos) and (vec::CheckPainterList(nullptr, Value) != ERR::Okay)) return false;

   VectorPainter painter;
   std::string_view tail;
   if ((vec::ReadPainter(nullptr, Value, &painter, &tail) != ERR::Okay) or (not tail.empty()) or
       painter.Gradient or painter.Image or painter.Pattern) return false;
   Colour = painter.Colour;
   return true;
}

//********************************************************************************************************************

struct SVGDiffusionStops {
   std::vector<diffusion::ColourStop> left, right;
   std::vector<diffusion::BlurStop> blur;

   void clear() noexcept {
      left.clear();
      right.clear();
      blur.clear();
   }
};

struct SVGDiffusionScratch {
   std::vector<MeshControl> segments;
   SVGDiffusionStops stops;
};

static std::optional<double> read_stop_offset(std::string_view Value) noexcept
{
   bool percent;
   auto offset = kt::font_traits::parse_number(Value, &percent);
   if ((not offset) or (*offset < 0.0) or (*offset > (percent ? 100.0 : 1.0))) return std::nullopt;
   if (percent) *offset /= 100.0;
   return offset;
}

static const char * add_diffusion_stop(uint32_t Kind, double Offset, std::string_view Value, double Opacity,
   std::string_view CurrentColour, SVGDiffusionStops &Stops) noexcept
{
   if (Kind IS SVF_blur_stop) {
      const auto number = kt::font_traits::parse_number(Value);
      if ((not number) or (*number < 0.0)) return "missing or invalid blur stop value";
      Stops.blur.push_back({ Offset, *number, Stops.blur.size() });
   }
   else {
      FRGB colour;
      if (not read_diffusion_colour(Value, CurrentColour, colour)) return "missing or invalid stop colour";
      colour.Alpha = float(colour.Alpha * Opacity);
      auto &side = (Kind IS SVF_left_stop) ? Stops.left : Stops.right;
      side.push_back({ Offset, colour, side.size() });
   }
   return nullptr;
}

static const char * parse_diffusion_stop(svg_log &Log, const XTag &Tag, uint32_t Kind,
   std::string_view CurrentColour, SVGDiffusionStops &Stops) noexcept
{
   const bool blur = Kind IS SVF_blur_stop;
   std::optional<double> offset;
   std::string_view value;
   double opacity = 1.0;
   for (size_t i=1; i < Tag.Attribs.size(); i++) {
      const auto &attr = Tag.Attribs[i];
      const auto hash = strhash(attr.Name);
      if (hash IS SVF_offset) {
         offset = read_stop_offset(attr.Value);
         if (not offset) return "invalid stop offset";
      }
      else if (blur and (hash IS SVF_value)) value = attr.Value;
      else if ((not blur) and ((hash IS SVF_colour) or (hash IS SVF_color))) value = attr.Value;
      else if ((not blur) and ((hash IS SVF_opacity) or (hash IS SVF_stop_opacity))) {
         const auto number = kt::font_traits::parse_number(attr.Value);
         if ((not number) or (*number < 0.0) or (*number > 1.0)) return "invalid stop opacity";
         opacity = *number;
      }
      else if (not is_conditional_attrib(attr.Name)) {
         Log.warning("Unknown <%s> attribute '%s' @ line %d", Tag.name(), attr.Name.c_str(), Tag.LineNo);
      }
   }

   if (not offset) return "missing stop offset";
   return add_diffusion_stop(Kind, *offset, value, opacity, CurrentColour, Stops);
}

//********************************************************************************************************************
// Parse a comma-separated list of stops, each written as a colour or blur value followed by an optional offset.  As
// in a CSS gradient, a missing offset is 0 for the first stop, 1 for the last stop, and otherwise divides the distance
// between the nearest declared offsets evenly.

static const char * parse_diffusion_stop_list(std::string_view List, uint32_t Kind, std::string_view CurrentColour,
   SVGDiffusionStops &Stops) noexcept
{
   struct list_entry {
      std::string_view value;
      std::optional<double> offset;
   };

   std::vector<list_entry> entries;
   size_t start = 0;
   int depth = 0;
   for (size_t i=0; i <= List.size(); i++) {
      if (i < List.size()) {
         if (List[i] IS '(') depth++;
         else if (List[i] IS ')') depth--;
         if ((List[i] != ',') or (depth > 0)) continue; // Colour functions can contain commas
      }

      list_entry entry = { .value = trim_ws(List.substr(start, i - start)), .offset = std::nullopt };
      start = i + 1;
      if (const auto split = entry.value.find_last_of(" \t\r\n"); split != entry.value.npos) {
         const auto tail = entry.value.substr(split + 1);
         bool percent;
         if (kt::font_traits::parse_number(tail, &percent)) {
            entry.offset = read_stop_offset(tail);
            if (not entry.offset) return "invalid stop offset";
            entry.value = trim_ws(entry.value.substr(0, split));
         }
      }
      entries.push_back(entry);
   }

   if (not entries.front().offset) entries.front().offset = 0.0;
   if (not entries.back().offset) entries.back().offset = 1.0;

   // Fill each gap from its two anchors so rounding at one stop cannot shift subsequent stops.
   size_t first = 0;
   for (size_t last=1; last < entries.size(); last++) {
      if (not entries[last].offset) continue;
      for (size_t i=first+1; i < last; i++) {
         const double fraction = double(i - first) / double(last - first);
         entries[i].offset = std::lerp(*entries[first].offset, *entries[last].offset, fraction);
      }
      first = last;
   }

   for (const auto &entry : entries) {
      if (auto fault = add_diffusion_stop(Kind, *entry.offset, entry.value, 1.0, CurrentColour, Stops)) return fault;
   }
   return nullptr;
}

//********************************************************************************************************************
// Evaluate conditions before deciding whether a curve uses compact defaults or requires explicit colours on both sides.

bool svgState::parse_diffusion_curve(const XTag &Curve, objGradientDiffusion *Gradient,
   std::vector<DiffusionCurveRecord> &Records, SVGDiffusionScratch &Scratch) noexcept
{
   svg_log log(__FUNCTION__);
   auto invalid = [&](const XTag &Tag, CSTRING Fault) {
      log.warning("Discarding <diffusionGradient> @ line %d: %s", Tag.LineNo, Fault);
      return false;
   };

   const auto path = Curve.attrib("d");
   if ((not path) or path->empty()) return invalid(Curve, "missing or empty 'd' attribute");
   auto &segments = Scratch.segments;
   if (auto fault = parse_diffusion_curve_path(*path, segments)) return invalid(Curve, fault);

   auto &stops = Scratch.stops;
   stops.clear();
   for (const auto &child : Curve.Children) {
      if (not child.isTag()) continue;
      const auto kind = svg_tag_hash(child);
      if (is_definition_animation(kind)) continue;
      if (not passes_xvg_condition(Self, child, m_param_scope)) continue;
      if ((kind != SVF_left_stop) and (kind != SVF_right_stop) and (kind != SVF_blur_stop)) {
         log.warning("Unknown element <%s> in <curve> @ line %d", child.name(), child.LineNo);
         continue;
      }

      svg_error_tag error_tag(Self, child);
      if (auto fault = parse_diffusion_stop(log, child, kind, m_colour, stops)) return invalid(child, fault);
   }

   auto read_list = [&](CSTRING Name, uint32_t Kind, bool Vacant) -> const char * {
      const auto list = Curve.attrib(Name);
      if (not list) return nullptr;
      if (not Vacant) return "conflicting stop list and stop elements";
      return parse_diffusion_stop_list(*list, Kind, m_colour, stops);
   };

   if (auto fault = read_list("left-stops", SVF_left_stop, stops.left.empty())) return invalid(Curve, fault);
   if (auto fault = read_list("right-stops", SVF_right_stop, stops.right.empty())) return invalid(Curve, fault);
   if (auto fault = read_list("blur-stops", SVF_blur_stop, stops.blur.empty())) return invalid(Curve, fault);

   const bool rich = (not stops.left.empty()) or (not stops.right.empty()) or (not stops.blur.empty());
   const bool expand = rich or (segments.size() > 1);
   DiffusionCurveRecord record = {};

   auto read_colour = [&](const std::string &Value, FRGB &Colour) {
      if (rich) return read_diffusion_colour(Value, m_colour, Colour);

      VectorPainter painter;
      const auto value = resolve_diffusion_colour(Value, m_colour);
      if (vec::ReadPainter(Self->Scene, value, &painter, nullptr) IS ERR::Okay) Colour = painter.Colour;
      else log.warning("Ignoring invalid diffusion curve colour '%s'.", Value.c_str());
      return true;
   };

   auto read_side = [&](std::vector<diffusion::ColourStop> &Side, CSTRING Start, CSTRING End, FRGB &From, FRGB &To) {
      const auto start = Curve.attrib(Start);
      const auto end = Curve.attrib(End);
      if (not Side.empty()) return (not start) and (not end);
      if (rich and (not start)) return false;

      From = FRGB(0, 0, 0, 1);
      if (start and (not read_colour(*start, From))) return false;
      To = From;
      if (end and (not read_colour(*end, To))) return false;
      if (expand) Side = { { 0, From, 0 }, { 1, To, 1 } };
      return true;
   };

   if (not read_side(stops.left, "left-start", "left-end", record.LeftStart, record.LeftEnd)) {
      return invalid(Curve, "missing, invalid or conflicting left colours");
   }
   if (not read_side(stops.right, "right-start", "right-end", record.RightStart, record.RightEnd)) {
      return invalid(Curve, "missing, invalid or conflicting right colours");
   }

   const auto blur_start = Curve.attrib("blur-start");
   const auto blur_end = Curve.attrib("blur-end");
   if (blur_start or blur_end) {
      if (not stops.blur.empty()) return invalid(Curve, "conflicting blur attributes and stops");
      const auto start = blur_start ? kt::font_traits::parse_number(*blur_start) : std::optional(0.0);
      const auto end = blur_end ? kt::font_traits::parse_number(*blur_end) : std::optional(0.0);
      if ((not start) or (*start < 0.0)) return invalid(Curve, "invalid 'blur-start' attribute");
      if ((not end) or (*end < 0.0)) return invalid(Curve, "invalid 'blur-end' attribute");
      record.BlurStart = *start;
      record.BlurEnd = *end;
      if (expand) stops.blur = { { 0, *start, 0 }, { 1, *end, 1 } };
   }

   if (not expand) {
      record.Curve = segments.front();
      Records.push_back(record);
      return true;
   }

   std::vector<DiffusionCurveRecord> expanded;
   const auto space = (Gradient->ColourSpace IS VCS::INHERIT) ? VCS::SRGB : Gradient->ColourSpace;
   if (diffusion::expand_path(segments, stops.left, stops.right, stops.blur, space, Gradient->Interpolation,
       expanded) != ERR::Okay) return invalid(Curve, "invalid curve data");

   Records.insert(Records.end(), expanded.begin(), expanded.end());
   return true;
}

//********************************************************************************************************************

ERR svgState::parse_diffusiongradient(const XTag &Tag, objGradientDiffusion *Gradient, std::string &ID) noexcept
{
   svg_log log(__FUNCTION__);

   auto error = parse_gradient_hrefs(Tag, Gradient);

   // Resolve currentColor independently for each gradient, after the referenced curves have been expanded.
   applyTag(Tag);
   set_gradient_units(Tag, Gradient);

   // Inline styles follow presentation attributes.  Validate only the winning declaration on this element,
   // preserving any failure from a referenced gradient.
   std::optional<std::string_view> interpolation;
   for (int a=1; a < std::ssize(Tag.Attribs); a++) {
      auto &val = Tag.Attribs[a].Value;
      const auto attrib = strhash(Tag.Attribs[a].Name);
      if ((attrib IS SVF_color_interpolation) or (attrib IS SVF_colour_interpolation)) {
         interpolation = val;
      }
      else if (not val.empty()) parse_gradient_defaults(log, Tag, Gradient, attrib, Tag.Attribs[a].Name, val, ID);
   }

   if ((error IS ERR::Okay) and interpolation) error = parse_gradient_interpolation(Gradient, *interpolation);
   if (error != ERR::Okay) {
      log.warning("Discarding <diffusionGradient> @ line %d: invalid or unsupported color-interpolation", Tag.LineNo);
      return error;
   }

   std::vector<DiffusionCurveRecord> records;
   records.reserve(Tag.Children.size());
   {
      SVGDiffusionScratch scratch;
      for (const auto &child : Tag.Children) {
         if (not child.isTag()) continue;
         const auto kind = svg_tag_hash(child);
         if (is_definition_animation(kind)) continue;
         if (not passes_xvg_condition(Self, child, m_param_scope)) continue;
         if (kind != SVF_curve) {
            log.warning("Unknown element <%s> in <diffusionGradient> @ line %d", child.name(), child.LineNo);
            continue;
         }

         svg_error_tag error_tag(Self, child);
         if (not parse_diffusion_curve(child, Gradient, records, scratch)) {
            // A malformed curve invalidates the entire paint server, including any curves inherited via href.
            Gradient->setCurves(std::span<const DiffusionCurveRecord>());
            return ERR::Okay;
         }
      }
   }

   if (not records.empty()) return Gradient->setCurves(records);
   return ERR::Okay;
}

//********************************************************************************************************************

template<class Grad> void svgState::parse_stop_gradient(const XTag &Tag, Grad *Gradient, std::string &ID) noexcept
{
   svg_log log(__FUNCTION__);

   bool process_stops = true;
   parse_gradient_hrefs(Tag, Gradient, &process_stops);
   set_gradient_units(Tag, Gradient);

   for (size_t a=1; a < Tag.Attribs.size(); a++) {
      const auto &attr = Tag.Attribs[a];
      const auto &val = attr.Value;
      if (val.empty()) continue;

      const auto hash = strhash(attr.Name);
      if constexpr (std::is_same_v<Grad, objGradientLinear>) {
         switch (hash) {
            case SVF_x1: set_gradient_unit(Gradient, val, &Grad::setX1); continue;
            case SVF_y1: set_gradient_unit(Gradient, val, &Grad::setY1); continue;
            case SVF_x2: set_gradient_unit(Gradient, val, &Grad::setX2); continue;
            case SVF_y2: set_gradient_unit(Gradient, val, &Grad::setY2); continue;
         }
      }
      else if constexpr (std::is_same_v<Grad, objGradientContour> or std::is_same_v<Grad, objGradientDistal>) {
         switch (hash) {
            case SVF_floor:
            case SVF_x1: Gradient->setFloor(svtonum<double>(val)); continue;
            case SVF_multiplier:
            case SVF_x2: Gradient->setMultiplier(svtonum<double>(val)); continue;
         }
         if constexpr (std::is_same_v<Grad, objGradientDistal>) {
            if (hash IS SVF_radius) {
               Gradient->setRadius(Unit(svtonum<double>(val)));
               continue;
            }
         }
      }
      else {
         switch (hash) {
            case SVF_cx: set_gradient_unit(Gradient, val, &Grad::setCX); continue;
            case SVF_cy: set_gradient_unit(Gradient, val, &Grad::setCY); continue;
            case SVF_r:  set_gradient_unit(Gradient, val, &Grad::setRadius); continue;
         }
         if constexpr (std::is_same_v<Grad, objGradientRadial>) {
            switch (hash) {
               case SVF_fx: set_gradient_unit(Gradient, val, &Grad::setFX); continue;
               case SVF_fy: set_gradient_unit(Gradient, val, &Grad::setFY); continue;
               case SVF_focalPoint:
                  if (iequals("unbound", val)) Gradient->setContainFocal(0);
                  continue;
            }
         }
         else if constexpr (std::is_same_v<Grad, objGradientConic>) {
            if (hash IS SVF_span) {
               Gradient->setSpan(svtonum<double>(val));
               continue;
            }
         }
      }

      parse_gradient_defaults(log, Tag, Gradient, hash, attr.Name, val, ID);
   }

   set_gradient_stops(Tag, Gradient, process_stops);
}

//********************************************************************************************************************

template<class Grad> ERR svgState::proc_gradient(XTag &Tag, CSTRING Name) noexcept
{
   auto state = *this;
   // Diffusion gradients apply their own presentation attributes after expanding inherited curves.
   if constexpr (not std::is_same_v<Grad, objGradientDiffusion>) state.applyTag(Tag);

   Grad *gradient;
   if (NewObject(Grad::CLASS_ID, &gradient) != ERR::Okay) return ERR::NewObject;
   auto cleanup = kt::Defer([&] {
      if (not gradient) return;
      Self->LiveStyles.erase(gradient->UID);
      FreeResource(gradient);
   });
   if (auto error = SetOwner(gradient, Self->Scene); error != ERR::Okay) return error;
   gradient->setName(Name);
   gradient->setUnits(VUNIT::BOUNDING_BOX);

   std::string id;
   if constexpr (std::is_same_v<Grad, objGradientMesh>) state.parse_meshgradient(Tag, gradient, id);
   else if constexpr (std::is_same_v<Grad, objGradientDiffusion>) {
      if (state.parse_diffusiongradient(Tag, gradient, id) != ERR::Okay) {
         // Keep an empty definition so inherited curves cannot paint in a fallback space.
         gradient->setCurves(std::span<const DiffusionCurveRecord>());
      }
   }
   else {
      if constexpr (std::is_same_v<Grad, objGradientLinear>) {
         gradient->setX1(Unit(0));
         gradient->setY1(Unit(0));
         gradient->setX2(Unit(1.0, FD_SCALED));
         gradient->setY2(Unit(0));
      }
      else if constexpr (std::is_same_v<Grad, objGradientRadial> or std::is_same_v<Grad, objGradientDiamond> or
         std::is_same_v<Grad, objGradientConic>) {
         gradient->setCX(Unit(0.5, FD_SCALED));
         gradient->setCY(Unit(0.5, FD_SCALED));
         gradient->setRadius(Unit(0.5, FD_SCALED));
         if constexpr (std::is_same_v<Grad, objGradientRadial>) gradient->setContainFocal(1);
      }
      state.parse_stop_gradient(Tag, gradient, id);
   }

   if (id.empty()) return ERR::Okay;
   if (InitObject(gradient) != ERR::Okay) return ERR::Init;
   if (auto error = Self->Scene->addDef(id, gradient); error != ERR::Okay) return error;

   SetName(gradient, id);
   state.scan_gradient_animations(Tag, gradient);
   track_object(Self, gradient);
   gradient = nullptr;
   return ERR::Okay;
}

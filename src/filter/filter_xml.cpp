// Helpers for serialising effects to SVG filter XML.

//********************************************************************************************************************

void write_filter_xml_colour(filter_xml_element &Element, std::string_view Name, const FRGB &Colour)
{
   auto channel = [&](float Value) {
      const double level = Value * 255.0;
      const double integer = std::round(level);
      return Element.number((float(integer * (1.0 / 255.0)) IS Value) ? integer : level);
   };

   auto value = "rgb(" + channel(Colour.Red) + " " + channel(Colour.Green) + " " + channel(Colour.Blue);
   if (Colour.Alpha != 1.0f) value += " / " + Element.number(double(Colour.Alpha));
   value += ')';
   Element.attribute(Name, value);
}

//********************************************************************************************************************
// View boxes for ImageFX and SourceFX are stored as { x, y, width, height }.  A view box is active when it
// has an area; a zero width and height selects the entire source.

bool has_view_box(const view_box &Rect)
{
   return (Rect[VB_WIDTH] > 0) and (Rect[VB_HEIGHT] > 0);
}

// The ViewBox field reads as an empty array when no rectangle is set.

std::span<double> view_box_field(view_box &Rect)
{
   if (has_view_box(Rect)) return std::span<double>(Rect);
   return std::span<double>{};
}

// Normalises a client-supplied ViewBox array.  An empty array or a zero width and height clears the rectangle;
// any other value must have four finite values with a positive width and height.

ERR read_view_box(std::span<const double> Array, view_box &Result)
{
   if (Array.empty()) {
      Result = view_box { 0, 0, 0, 0 };
      return ERR::Okay;
   }

   if (Array.size() != 4) return ERR::InvalidValue;

   if ((Array[VB_WIDTH] IS 0) and (Array[VB_HEIGHT] IS 0)) {
      Result = view_box { 0, 0, 0, 0 };
      return ERR::Okay;
   }

   for (double value : Array) {
      if (not std::isfinite(value)) return ERR::OutOfRange;
   }
   if ((Array[VB_WIDTH] <= 0) or (Array[VB_HEIGHT] <= 0)) return ERR::OutOfRange;

   std::copy(Array.begin(), Array.end(), Result.begin());
   return ERR::Okay;
}

void write_filter_xml_view_box(filter_xml_element &Element, const view_box &Rect)
{
   if (has_view_box(Rect)) {
      Element.attribute("xvg:viewBox", Element.number(Rect[VB_X]) + ' ' + Element.number(Rect[VB_Y]) + ' ' +
         Element.number(Rect[VB_WIDTH]) + ' ' + Element.number(Rect[VB_HEIGHT]));
   }
}

//********************************************************************************************************************

// Formats a length as an attribute value.  Percentages invert the conversion in Unit::read() to preserve pixel
// boundaries on reload.

std::string format_filter_xml_unit(filter_xml_element &Element, const Unit &Length)
{
   if (Length.scaled()) return Element.number(Length.Value / 0.01) + '%';
   else return Element.number(Length.Value);
}

// Formats a pair of lengths as a space-separated attribute value.

std::string format_filter_xml_units(filter_xml_element &Element, const Unit &First, const Unit &Second)
{
   return format_filter_xml_unit(Element, First) + ' ' + format_filter_xml_unit(Element, Second);
}

//********************************************************************************************************************
// Writes a length if it is defined.

void write_filter_xml_unit(filter_xml_element &Element, std::string_view Name, const Unit &Length)
{
   if (Length.defined()) Element.attribute(Name, format_filter_xml_unit(Element, Length));
}

//********************************************************************************************************************

void write_filter_xml_subregion(filter_xml_element &Element, const objFilterEffect &Effect)
{
   write_filter_xml_unit(Element, "x", Effect.X);
   write_filter_xml_unit(Element, "y", Effect.Y);
   write_filter_xml_unit(Element, "width", Effect.Width);
   write_filter_xml_unit(Element, "height", Effect.Height);
}

//********************************************************************************************************************

void write_filter_xml_aspect(filter_xml_element &Element, ARF Ratio)
{
   if (Ratio IS (ARF::X_MID|ARF::Y_MID|ARF::MEET)) return;
   if (((Ratio & ARF::NONE) != ARF::NIL) or ((Ratio & (ARF::MEET|ARF::SLICE)) IS ARF::NIL)) {
      Element.attribute("preserveAspectRatio", "none");
      return;
   }

   std::string value((Ratio & ARF::X_MIN) != ARF::NIL ? "xMin" :
      (Ratio & ARF::X_MAX) != ARF::NIL ? "xMax" : "xMid");
   value += (Ratio & ARF::Y_MIN) != ARF::NIL ? "YMin" : (Ratio & ARF::Y_MAX) != ARF::NIL ? "YMax" : "YMid";
   value += (Ratio & ARF::SLICE) != ARF::NIL ? " slice" : " meet";
   Element.attribute("preserveAspectRatio", value);
}

//********************************************************************************************************************

// Writes a channel selector unless it is the attribute's Default.

void write_filter_xml_channel(filter_xml_element &Element, std::string_view Name, MCH Channel, MCH Default)
{
   static constexpr CSTRING channels[] = { "R", "G", "B", "A", "luminance" };
   if ((Channel != Default) and (Channel >= MCH::RED) and (Channel <= MCH::LUMINANCE)) {
      Element.attribute(Name, channels[int(Channel)]);
   }
}

//********************************************************************************************************************
// Assign result names before writing the primitives, including producers used only for map export.

static constexpr CSTRING glMapNames[] = { "diffuse", "bump", "normal", "ao", "roughness", "metallic", "reflectivity" };
static_assert(std::size(glMapNames) IS filter_map_bindings::Modes.size());

ERR write_filter_xml_maps(std::string &XML, const filter_map_bindings &Maps, const filter_positions &Positions,
   std::span<filter_xml_element> Graph)
{
   const auto &names = glMapNames;
   filter_xml_element element;
   element.Name = "xvg:maps";
   if (not Maps.Explicit) element.attribute("infer", "true");
   for (size_t i = 0; i < Maps.Maps.size(); i++) {
      const auto &map = Maps.Maps[i];
      if (not map.Effect) continue;
      if (auto error = bind_filter_xml_input(element, names[i], VSF::REFERENCE, map.Effect, Positions,
          Graph.size(), Graph); error != ERR::Okay) return error;
      if (filter_map_bindings::Modes[i] >= VFM::AO) {
         write_filter_xml_channel(element, std::string(names[i]) + "Channel", map.Channel);
      }
   }
   if (Maps.BumpScale) element.attribute("bumpScale", *Maps.BumpScale);
   if (Maps.NormalScale != 1.0) element.attribute("normalScale", Maps.NormalScale);
   if (Maps.NormalEdge != FEM::CLAMP) element.attribute("normalEdge", filter_xml_edge_name(Maps.NormalEdge));
   return element.write(XML);
}

//********************************************************************************************************************
// Returns the attribute value of a single surface map, as used by xvg:maps and xvg:map.  FINAL returns "final".

CSTRING filter_xml_map_name(VFM Mode)
{
   for (size_t i = 0; i < filter_map_bindings::Modes.size(); i++) {
      if (filter_map_bindings::Modes[i] IS Mode) return glMapNames[i];
   }
   return "final";
}

//********************************************************************************************************************
// Returns the attribute value of an edge mode.

CSTRING filter_xml_edge_name(FEM Mode)
{
   static constexpr CSTRING edges[] = { "transparent", "clamp", "repeat", "mirror" };
   if ((Mode < FEM::TRANSPARENT) or (Mode > FEM::MIRROR)) return edges[0];
   return edges[int(Mode)];
}

//********************************************************************************************************************
// Writes the numeric xvg:resampleMethod attribute used by effects that extend a standard SVG element.  Default is the
// effect's initial ResampleMethod value, which is omitted.

void write_filter_xml_resampling(filter_xml_element &Element, VSM Method, VSM Default)
{
   // Keep the selected API method, including methods which share one implementation in DisplacementFX.
   if (Method != Default) Element.attribute("xvg:resampleMethod", int(Method));
}

//********************************************************************************************************************
// Writes the resampleMethod keyword used by Kotuku's xvg:fe* elements, omitting the effect's default.

void write_filter_xml_resample_keyword(filter_xml_element &Element, VSM Method, VSM Default)
{
   if (Method IS Default) return;
   if (Method IS VSM::AUTO) Element.attribute("resampleMethod", "auto");
   else if (Method IS VSM::NEIGHBOUR) Element.attribute("resampleMethod", "neighbour");
   else if (Method IS VSM::BILINEAR) Element.attribute("resampleMethod", "bilinear");
   else Element.Valid = false;
}

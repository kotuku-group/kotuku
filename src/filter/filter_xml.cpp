// Helpers for serialising effects to SVG filter XML.  Part of the filter.cpp unity build.

struct filter_xml_element {
   std::string_view Name;
   std::string Result;
   std::vector<std::pair<std::string, std::string>> Attributes;
   std::vector<filter_xml_element> Children;
   bool Complete = false; // XMLDef historically includes brackets for lighting and transfer functions.
   bool Valid = true;

   void attribute(std::string_view Attribute, std::string_view Value) {
      Attributes.emplace_back(Attribute, Value);
   }

   template<class T> requires std::is_arithmetic_v<T>
   void attribute(std::string_view Attribute, T Value) {
      attribute(Attribute, number(Value));
   }

   template<class T> std::string number(T Value) {
      if constexpr (std::is_floating_point_v<T>) {
         if (not std::isfinite(Value)) {
            Valid = false;
            return {};
         }
      }
      char buffer[64];
      auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), Value);
      if (error != std::errc()) Valid = false;
      return std::string(buffer, end);
   }

   template<class T> void list(std::string_view Attribute, std::span<const T> Values) {
      std::string value;
      for (auto item : Values) {
         if (not value.empty()) value += ' ';
         value += number(item);
      }
      attribute(Attribute, value);
   }

   filter_xml_element & child(std::string_view TagName) {
      auto &child = Children.emplace_back();
      child.Name = TagName;
      return child;
   }

   ERR write(std::string &Output, bool Fragment = false) const {
      if (not Valid) return ERR::InvalidValue;
      if (not Fragment) Output += '<';
      Output += Name;
      for (const auto &[name, value] : Attributes) {
         Output += ' ';
         Output += name;
         Output += "=\"";
         for (char c : value) {
            switch (c) {
               case '&': Output += "&amp;"; break;
               case '<': Output += "&lt;"; break;
               case '"': Output += "&quot;"; break;
               case '\t': Output += "&#9;"; break;
               case '\n': Output += "&#10;"; break;
               case '\r': Output += "&#13;"; break;
               default:
                  if (uint8_t(c) < 0x20) return ERR::InvalidValue;
                  Output += c;
            }
         }
         Output += '"';
      }
      if (Fragment) return ERR::Okay;
      if (Children.empty()) Output += "/>";
      else {
         Output += '>';
         for (const auto &child : Children) {
            if (auto error = child.write(Output); error != ERR::Okay) return error;
         }
         Output += "</";
         Output += Name;
         Output += '>';
      }
      return ERR::Okay;
   }
};

//********************************************************************************************************************

static void write_filter_xml_colour(filter_xml_element &Element, std::string_view Name, const FRGB &Colour)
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

using view_box = std::array<double, 4>;
enum { VB_X, VB_Y, VB_WIDTH, VB_HEIGHT };

static bool has_view_box(const view_box &Rect)
{
   return (Rect[VB_WIDTH] > 0) and (Rect[VB_HEIGHT] > 0);
}

// The ViewBox field reads as an empty array when no rectangle is set.

static std::span<double> view_box_field(view_box &Rect)
{
   if (has_view_box(Rect)) return std::span<double>(Rect);
   return std::span<double>{};
}

// Normalises a client-supplied ViewBox array.  An empty array or a zero width and height clears the rectangle;
// any other value must have four finite values with a positive width and height.

static ERR read_view_box(std::span<const double> Array, view_box &Result)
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

static void write_filter_xml_view_box(filter_xml_element &Element, const view_box &Rect)
{
   if (has_view_box(Rect)) {
      Element.attribute("xvg:viewBox", Element.number(Rect[VB_X]) + ' ' + Element.number(Rect[VB_Y]) + ' ' +
         Element.number(Rect[VB_WIDTH]) + ' ' + Element.number(Rect[VB_HEIGHT]));
   }
}

//********************************************************************************************************************

// Writes a length if it is defined.  Percentages invert the conversion in Unit::read() to preserve pixel boundaries
// on reload.

static void write_filter_xml_unit(filter_xml_element &Element, std::string_view Name, const Unit &Length)
{
   if (not Length.defined()) return;
   if (Length.scaled()) Element.attribute(Name, Element.number(Length.Value / 0.01) + '%');
   else Element.attribute(Name, Length.Value);
}

//********************************************************************************************************************

static void write_filter_xml_subregion(filter_xml_element &Element, const objFilterEffect &Effect)
{
   write_filter_xml_unit(Element, "x", Effect.X);
   write_filter_xml_unit(Element, "y", Effect.Y);
   write_filter_xml_unit(Element, "width", Effect.Width);
   write_filter_xml_unit(Element, "height", Effect.Height);
}

//********************************************************************************************************************

static void write_filter_xml_aspect(filter_xml_element &Element, ARF Ratio)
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

static void write_filter_xml_channel(filter_xml_element &Element, std::string_view Name, MCH Channel)
{
   static constexpr CSTRING channels[] = { "R", "G", "B", "A", "luminance" };
   if ((Channel > MCH::RED) and (Channel <= MCH::LUMINANCE)) Element.attribute(Name, channels[int(Channel)]);
}

//********************************************************************************************************************

static void write_filter_xml_resampling(filter_xml_element &Element, VSM Method)
{
   // Keep the selected API method, including methods which share one implementation in DisplacementFX.
   if (Method != VSM::BILINEAR) Element.attribute("xvg:resampleMethod", int(Method));
}

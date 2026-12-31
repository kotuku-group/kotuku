// Parser and serialiser for font definition strings.  The schema is documented in docs/wiki/Font-Definitions.md.

#define PRV_VECTOR_MODULE
#include <kotuku/main.h>
#include <kotuku/modules/vector.h>
#include "../link/composite_modes.h"
#include "font_def.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>

namespace ft = kt::font_traits;

//********************************************************************************************************************

static std::string number_text(double Value)
{
   if (Value IS 0) return "0"; // Also folds negative zero
   char buffer[32];
   auto end = std::to_chars(buffer, buffer + sizeof(buffer), Value).ptr;
   return std::string(buffer, end);
}

static std::string length_text(const font_length &Length)
{
   auto text = number_text(Length.value);
   switch (Length.unit) {
      case font_length::UNIT::PX: text.append("px"); break;
      case font_length::UNIT::PT: text.append("pt"); break;
      case font_length::UNIT::EM: text.append("em"); break;
      default: break;
   }
   return text;
}

// A length without a unit reports UNIT::NONE, which callers can read as pixels or as a multiplier.

static std::optional<font_length> parse_length(std::string_view Value)
{
   Value = ft::trim(Value);
   font_length result;
   if (Value.size() > 2) {
      auto suffix = ft::normalise(Value.substr(Value.size() - 2));
      if (suffix IS "px") result.unit = font_length::UNIT::PX;
      else if (suffix IS "pt") result.unit = font_length::UNIT::PT;
      else if (suffix IS "em") result.unit = font_length::UNIT::EM;
      if (result.unit != font_length::UNIT::NONE) Value.remove_suffix(2);
   }

   auto number = ft::parse_number(Value);
   if (not number) return std::nullopt;
   result.value = *number;
   return result;
}

static bool valid_colour(std::string_view Value)
{
   VectorPainter painter;
   return vec::ReadPainter(nullptr, Value, &painter, nullptr) IS ERR::Okay;
}

static bool valid_painter(std::string_view Value)
{
   if (ft::normalise(Value) IS "none") return true;
   if (Value.starts_with("url(")) return Value.find(')') != std::string_view::npos; // Resolved when applied to a scene
   return valid_colour(Value);
}

// Splits on a delimiter that is outside of brackets, passing each trimmed segment to Function.

template <class T> static void split_outer(std::string_view Value, char Delimiter, T &&Function)
{
   int depth = 0;
   size_t start = 0;
   for (size_t i=0; i <= Value.size(); i++) {
      const char ch = (i < Value.size()) ? Value[i] : Delimiter;
      if (ch IS '(') depth++;
      else if (ch IS ')') depth--;
      else if ((depth <= 0) and ((ch IS Delimiter) or ((Delimiter IS ' ') and (ch IS '\t')))) {
         auto segment = ft::trim(Value.substr(start, i - start));
         if (not segment.empty()) Function(segment);
         start = i + 1;
      }
   }
}

//********************************************************************************************************************
// Numbers are collected in order and the single colour may lead or trail, as in CSS.

static bool read_shadow_layer(std::string_view Value, font_shadow_layer &Layer)
{
   std::vector<font_length> lengths;
   std::string colour;
   bool valid = true;

   split_outer(Value, ' ', [&](std::string_view Token) {
      if (auto length = parse_length(Token)) {
         if (length->unit != font_length::UNIT::EM) {
            length->value = length->pixels(0);
            length->unit = font_length::UNIT::PX;
         }
         lengths.push_back(*length);
      }
      else if (colour.empty() and valid_colour(Token)) colour = Token;
      else valid = false;
   });

   if ((not valid) or (lengths.size() < 2) or (lengths.size() > 3)) return false;
   Layer.x = lengths[0];
   Layer.y = lengths[1];
   Layer.blur = (lengths.size() > 2) ? lengths[2] : font_length { 0, font_length::UNIT::PX };
   Layer.colour = colour.empty() ? "#000000" : colour;
   return Layer.blur.value >= 0;
}

std::vector<font_shadow_layer> decode_shadow(std::string_view Value)
{
   std::vector<font_shadow_layer> layers;
   if (ft::normalise(Value) IS "none") return layers;
   split_outer(Value, ',', [&](std::string_view Segment) {
      font_shadow_layer layer;
      if (read_shadow_layer(Segment, layer)) layers.push_back(std::move(layer));
   });
   return layers;
}

static std::optional<std::string> normalise_shadow(std::string_view Value)
{
   if (ft::normalise(Value) IS "none") return "none";

   std::string result;
   bool valid = true;
   int count = 0;
   split_outer(Value, ',', [&](std::string_view Segment) {
      font_shadow_layer layer;
      if (not read_shadow_layer(Segment, layer)) { valid = false; return; }
      if (count++) result.append(", ");
      result.append(length_text(layer.x)).append(" ").append(length_text(layer.y)).append(" ");
      result.append(length_text(layer.blur)).append(" ").append(layer.colour);
   });
   if ((not valid) or (not count)) return std::nullopt;
   return result;
}

bool decode_glow(std::string_view Value, font_length &Radius, std::string &Colour)
{
   Value = ft::trim(Value);
   auto space = Value.find_first_of(" \t");
   if (space IS std::string_view::npos) return false;

   auto radius = parse_length(Value.substr(0, space));
   auto colour = ft::trim(Value.substr(space + 1));
   if ((not radius) or (radius->value < 0)) return false;
   if (not valid_colour(colour)) return false;
   Radius = *radius;
   if (Radius.unit != font_length::UNIT::EM) {
      Radius.value = Radius.pixels(0);
      Radius.unit = font_length::UNIT::PX;
   }
   Colour = colour;
   return true;
}

static std::optional<std::string> normalise_glow(std::string_view Value)
{
   if (ft::normalise(Value) IS "none") return "none";
   font_length radius;
   std::string colour;
   if (not decode_glow(Value, radius, colour)) return std::nullopt;
   return length_text(radius) + " " + colour;
}

// Features are sorted by tag, so that equivalent lists are identical strings.  A later tag replaces an earlier one.

static std::optional<std::string> normalise_features(std::string_view Value)
{
   std::map<std::string, uint32_t> tags;
   bool valid = true;

   split_outer(Value, ',', [&](std::string_view Segment) {
      auto space = Segment.find_first_of(" \t");
      auto tag = Segment.substr(0, space);
      auto setting = (space IS std::string_view::npos) ? std::string_view() : ft::trim(Segment.substr(space + 1));
      if ((tag.size() != 4) or std::ranges::any_of(tag, [](char C) { return (C <= 0x20) or (C >= 0x7f); })) {
         valid = false;
         return;
      }

      uint32_t number = 1;
      if (auto parsed = ft::parse_number(setting)) {
         if ((*parsed < 0) or (*parsed > std::numeric_limits<uint32_t>::max()) or
             (*parsed != std::floor(*parsed))) { valid = false; return; }
         number = uint32_t(*parsed);
      }
      else if (auto flag = ft::parse_bool(setting)) number = *flag ? 1 : 0;
      else if (not setting.empty()) { valid = false; return; }
      tags[std::string(tag)] = number;
   });

   if ((not valid) or tags.empty()) return std::nullopt;

   std::string result;
   for (auto & [ tag, number ] : tags) {
      if (not result.empty()) result.append(", ");
      result.append(tag).append(" ").append(std::to_string(number));
   }
   return result;
}

// Font definitions accept the usual case and separator variations

static std::optional<std::string> normalise_blend(std::string_view Value)
{
   const auto name = ft::normalise(Value);
   const auto entry = std::ranges::find_if(composite_modes::glOperators,
      [&](const auto &Entry) { return ft::normalise(Entry.Name) IS name; });
   OP op;
   if (entry != std::end(composite_modes::glOperators)) op = entry->Operator;
   else {
      const auto alias = std::ranges::find_if(composite_modes::glAliases,
         [&](const auto &Alias) { return ft::normalise(Alias.Name) IS name; });
      if (alias IS std::end(composite_modes::glAliases)) return std::nullopt;
      op = alias->Operator;
   }

   switch (op) {
      case OP::OVER:       return "normal";
      case OP::DODGE:      return "dodge";
      case OP::BURN:       return "burn";
      case OP::HARD_LIGHT: return "hardlight";
      case OP::SOFT_LIGHT: return "softlight";
      default: break;
   }

   const auto &mode = composite_modes::glOperators[int(op)];
   using enum composite_modes::kind;
   if ((mode.Kind IS COMPOSITE) or (mode.Kind IS EXTENDED_COMPOSITE)) return std::nullopt;
   return std::string(mode.Name);
}

static std::optional<std::string> one_of(std::string_view Value, std::initializer_list<std::string_view> Choices)
{
   auto name = ft::normalise(Value);
   for (auto choice : Choices) {
      if (choice IS name) return name;
   }
   return std::nullopt;
}

// Decorations form a space-separated set.  Parse each token separately so that unknown lists cannot collapse into
// a recognised keyword when normalised.

static std::optional<std::string> normalise_decoration(std::string_view Value)
{
   bool underline = false, overline = false, line_through = false, none = false;
   while (not Value.empty()) {
      auto end = Value.find_first_of(" \t\r\n\f\v");
      auto token = ft::normalise(Value.substr(0, end));
      Value = (end IS std::string_view::npos) ? std::string_view() : ft::trim(Value.substr(end + 1));
      if (token IS "underline") underline = true;
      else if (token IS "overline") overline = true;
      else if (token IS "linethrough") line_through = true;
      else if (token IS "none") none = true;
      else return std::nullopt;
   }

   if (none) {
      if (underline or overline or line_through) return std::nullopt;
      return "none";
   }

   std::string result;
   if (underline) result = "underline";
   if (overline) {
      if (not result.empty()) result.push_back(' ');
      result.append("overline");
   }
   if (line_through) {
      if (not result.empty()) result.push_back(' ');
      result.append("line-through");
   }
   if (result.empty()) return std::nullopt;
   return result;
}

//********************************************************************************************************************

ERR parse_font_def(kt::Log &Log, std::string_view String, font_def &Def)
{
   font_def def;
   def.style = parse_font_style(String);
   for (auto &warning : def.style.warnings) Log.warning("%s", warning.c_str());

   bool valid = not def.style.invalid;
   if (def.style.weight and ((*def.style.weight < 1) or (*def.style.weight > 1000))) valid = false;
   if (def.style.width and (*def.style.width <= 0)) valid = false;

   auto &tags = def.style.tags; // Later declarations of an axis replace earlier ones
   for (auto it = tags.begin(); it != tags.end(); ) {
      auto later = std::find_if(it + 1, tags.end(), [&](auto &Entry) { return Entry.first IS it->first; });
      it = (later != tags.end()) ? tags.erase(it) : it + 1;
   }

   auto reject = [&](std::string_view Key, std::string_view Value) {
      Log.warning("Invalid value for '%.*s': '%.*s'", int(Key.size()), Key.data(), int(Value.size()), Value.data());
      valid = false;
   };

   auto store = [&]<class T>(std::optional<T> &Target, std::optional<T> &&Parsed, std::string_view Key,
         std::string_view Value) {
      if (Parsed) Target = std::move(Parsed);
      else reject(Key, Value);
   };

   ft::for_each_descriptor(String, [&](std::string_view Key, std::string_view Value, bool HasValue) {
      if (not HasValue) return;
      const auto key = ft::normalise(Key);
      const bool style_key = (key IS "style") or (key IS "weight") or (key IS "width") or (key IS "italic") or
         (key IS "slant") or (Key IS "opsz") or ft::is_axis_tag(Key);

      if ((not style_key) and (not ft::is_definition_key(Key))) return; // Already warned about by the style parser

      if (Value.empty() or (Value.front() IS '\'') or (Value.front() IS '"')) { // Empty, or an unbalanced quote
         reject(Key, Value);
         return;
      }

      if (style_key) return;

      if (key IS "face") def.face = std::string(Value);
      else if (key IS "size") {
         auto length = parse_length(Value);
         if ((not length) or (length->value <= 0) or (length->unit IS font_length::UNIT::EM)) reject(Key, Value);
         else {
            if (length->unit IS font_length::UNIT::NONE) length->unit = font_length::UNIT::PX;
            def.size = length;
         }
      }
      else if (key IS "features") {
         if (ft::normalise(Value) IS "none") def.features = "none";
         else store(def.features, normalise_features(Value), Key, Value);
      }
      else if (key IS "lineheight") {
         auto length = parse_length(Value);
         if ((not length) or (length->value <= 0)) reject(Key, Value);
         else def.line_height = length;
      }
      else if ((key IS "letterspacing") or (key IS "wordspacing") or (key IS "lineweight") or
               (key IS "strokewidth")) {
         auto length = parse_length(Value);
         if ((not length) or (((key IS "strokewidth") or (key IS "lineweight")) and (length->value < 0))) {
            reject(Key, Value);
            return;
         }
         if (length->unit IS font_length::UNIT::NONE) length->unit = font_length::UNIT::PX;
         if (key IS "letterspacing") def.letter_spacing = length;
         else if (key IS "wordspacing") def.word_spacing = length;
         else if (key IS "lineweight") def.line_weight = length;
         else def.stroke_width = length;
      }
      else if (key IS "kerning") store(def.kerning, one_of(Value, { "metrics", "none", "optical" }), Key, Value);
      else if (key IS "decoration") store(def.decoration, normalise_decoration(Value), Key, Value);
      else if ((key IS "fill") or (key IS "stroke")) {
         if (not valid_painter(Value)) reject(Key, Value);
         else if (key IS "fill") def.fill = std::string(Value);
         else def.stroke = std::string(Value);
      }
      else if (key IS "opacity") {
         bool percent;
         auto number = ft::parse_number(Value, &percent);
         if (number and percent) *number /= 100.0;
         if ((not number) or (*number < 0) or (*number > 1)) reject(Key, Value);
         else def.opacity = *number;
      }
      else if (key IS "strokealign") {
         auto align = one_of(Value, { "centre", "center", "inside", "outside" });
         if (align and (*align IS "center")) align = "centre";
         store(def.stroke_align, std::move(align), Key, Value);
      }
      else if (key IS "linejoin") {
         auto join = one_of(Value, { "miter", "mitre", "round", "bevel" });
         if (join and (*join IS "mitre")) join = "miter";
         store(def.line_join, std::move(join), Key, Value);
      }
      else if (key IS "shadow") store(def.shadow, normalise_shadow(Value), Key, Value);
      else if (key IS "glow") store(def.glow, normalise_glow(Value), Key, Value);
      else if (key IS "blend") store(def.blend, normalise_blend(Value), Key, Value);
   });

   if (not valid) return ERR::Syntax;
   Def = std::move(def);
   return ERR::Okay;
}

//********************************************************************************************************************

static void append_style(const font_style_spec &Style, auto Append)
{
   if (Style.weight) Append("weight", number_text(*Style.weight));
   if (Style.width) Append("width", number_text(*Style.width) + "%");
   if (Style.italic) Append("italic", *Style.italic ? "yes" : "no");
   if (Style.slant) Append("slant", number_text(*Style.slant));
   if (Style.opsz_set) {
      if (Style.opsz_mode IS font_style_spec::OPSZ::AUTO) Append("opsz", "auto");
      else if (Style.opsz_mode IS font_style_spec::OPSZ::NONE) Append("opsz", "none");
      else Append("opsz", number_text(Style.opsz));
   }

   std::map<std::string, double> tags;
   for (auto & [ tag, value ] : Style.tags) tags[axis_tag_name(tag)] = value;
   for (auto & [ tag, value ] : tags) Append(tag, number_text(value));
}

//********************************************************************************************************************

std::vector<std::pair<std::string, std::string>> font_def::entries() const
{
   std::vector<std::pair<std::string, std::string>> list;
   auto text   = [&](const char *Key, const std::optional<std::string> &V) { if (V) list.emplace_back(Key, *V); };
   auto length = [&](const char *Key, const std::optional<font_length> &V) {
      if (V) list.emplace_back(Key, length_text(*V));
   };

   text("face", face);
   length("size", size);

   if (not style.named.empty()) list.emplace_back("style", style.named);
   append_style(style, [&](auto Key, auto Value) { list.emplace_back(Key, std::move(Value)); });

   text("features", features);
   length("lineHeight", line_height);
   length("letterSpacing", letter_spacing);
   length("wordSpacing", word_spacing);
   text("kerning", kerning);
   text("decoration", decoration);
   length("lineWeight", line_weight);
   text("fill", fill);
   if (opacity) list.emplace_back("opacity", number_text(*opacity));
   text("stroke", stroke);
   length("strokeWidth", stroke_width);
   text("strokeAlign", stroke_align);
   text("lineJoin", line_join);
   text("shadow", shadow);
   text("glow", glow);
   text("blend", blend);
   return list;
}

std::string font_def::serialise() const
{
   std::string result;
   for (auto & [ key, value ] : entries()) {
      if (not result.empty()) result.append("; ");
      result.append(key).append("=").append(value);
   }
   return result;
}

std::string font_def::style_string() const
{
   std::string result(style.named);
   append_style(style, [&](std::string_view Key, std::string_view Value) {
      if (not result.empty()) result.push_back(';');
      result.append(Key).append("=").append(Value);
   });
   return result;
}

void font_def::merge(const font_def &Other)
{
   auto overlay = [](auto &Target, const auto &Source) { if (Source) Target = Source; };

   overlay(face, Other.face);
   overlay(size, Other.size);
   overlay(features, Other.features);
   overlay(line_height, Other.line_height);
   overlay(letter_spacing, Other.letter_spacing);
   overlay(word_spacing, Other.word_spacing);
   overlay(kerning, Other.kerning);
   overlay(decoration, Other.decoration);
   overlay(line_weight, Other.line_weight);
   overlay(fill, Other.fill);
   overlay(opacity, Other.opacity);
   overlay(stroke, Other.stroke);
   overlay(stroke_width, Other.stroke_width);
   overlay(stroke_align, Other.stroke_align);
   overlay(line_join, Other.line_join);
   overlay(shadow, Other.shadow);
   overlay(glow, Other.glow);
   overlay(blend, Other.blend);

   if (not Other.style.named.empty()) style.named = Other.style.named;
   overlay(style.weight, Other.style.weight);
   overlay(style.width, Other.style.width);
   overlay(style.slant, Other.style.slant);
   overlay(style.italic, Other.style.italic);
   if (Other.style.opsz_set) {
      style.opsz_set  = true;
      style.opsz_mode = Other.style.opsz_mode;
      style.opsz      = Other.style.opsz;
   }

   for (auto &entry : Other.style.tags) {
      auto it = std::ranges::find_if(style.tags, [&](auto &Tag) { return Tag.first IS entry.first; });
      if (it != style.tags.end()) it->second = entry.second;
      else style.tags.push_back(entry);
   }
}

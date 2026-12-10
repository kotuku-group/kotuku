// Composite names shared by SVG import and export, SMIL and the VectorText blend key.
#pragma once

#include <kotuku/modules/filter.h>
#include <iterator>
#include <optional>
#include <string_view>

namespace composite_modes {

enum class kind { COMPOSITE, BLEND_SVG1, BLEND_SVG2, EXTENDED_BLEND, EXTENDED_COMPOSITE };

struct entry {
   OP Operator;
   std::string_view Name;
   kind Kind;
   std::string_view FontName = {};

   constexpr std::string_view font_name() const noexcept {
      return FontName.empty() ? Name : FontName;
   }
};

inline constexpr entry glOperators[] = {
   { OP::OVER,            "over",          kind::COMPOSITE },
   { OP::IN,              "in",            kind::COMPOSITE },
   { OP::OUT,             "out",           kind::COMPOSITE },
   { OP::ATOP,            "atop",          kind::COMPOSITE },
   { OP::XOR,             "xor",           kind::COMPOSITE },
   { OP::ARITHMETIC,      "arithmetic",    kind::COMPOSITE },
   { OP::SCREEN,          "screen",        kind::BLEND_SVG1 },
   { OP::MULTIPLY,        "multiply",      kind::BLEND_SVG1 },
   { OP::LIGHTEN,         "lighten",       kind::BLEND_SVG1 },
   { OP::DARKEN,          "darken",        kind::BLEND_SVG1 },
   { OP::INVERT_RGB,      "invertRGB",     kind::EXTENDED_BLEND },
   { OP::INVERT,          "invert",        kind::EXTENDED_BLEND },
   { OP::CONTRAST,        "contrast",      kind::EXTENDED_BLEND },
   { OP::DODGE,           "color-dodge",   kind::BLEND_SVG2 },
   { OP::BURN,            "color-burn",    kind::BLEND_SVG2 },
   { OP::HARD_LIGHT,      "hard-light",    kind::BLEND_SVG2 },
   { OP::SOFT_LIGHT,      "soft-light",    kind::BLEND_SVG2 },
   { OP::DIFFERENCE,      "difference",    kind::BLEND_SVG2 },
   { OP::EXCLUSION,       "exclusion",     kind::BLEND_SVG2 },
   { OP::PLUS,            "plus",          kind::EXTENDED_BLEND },
   { OP::MINUS,           "minus",         kind::EXTENDED_BLEND },
   { OP::OVERLAY,         "overlay",       kind::BLEND_SVG2 },
   { OP::LINEAR_BURN,     "linear-burn",   kind::EXTENDED_BLEND },
   { OP::LINEAR_DODGE,    "linear-dodge",  kind::EXTENDED_BLEND },
   { OP::VIVID_LIGHT,     "vivid-light",   kind::EXTENDED_BLEND },
   { OP::LINEAR_LIGHT,    "linear-light",  kind::EXTENDED_BLEND },
   { OP::PIN_LIGHT,       "pin-light",     kind::EXTENDED_BLEND },
   { OP::HUE,             "hue",           kind::BLEND_SVG2 },
   { OP::SATURATION,      "saturation",    kind::BLEND_SVG2 },
   { OP::COLOUR,          "color",         kind::BLEND_SVG2, "colour" },
   { OP::LUMINOSITY,      "luminosity",    kind::BLEND_SVG2 },
   { OP::HARD_MIX,        "hard-mix",      kind::EXTENDED_BLEND },
   { OP::DIVIDE,          "divide",        kind::EXTENDED_BLEND },
   { OP::DARKER_COLOUR,   "darker-color",  kind::EXTENDED_BLEND, "darker-colour" },
   { OP::LIGHTER_COLOUR,  "lighter-color", kind::EXTENDED_BLEND, "lighter-colour" },
   { OP::CLEAR,           "clear",         kind::EXTENDED_COMPOSITE },
   { OP::COPY,            "copy",          kind::EXTENDED_COMPOSITE },
   { OP::DEST,            "dest",          kind::EXTENDED_COMPOSITE },
   { OP::DEST_OVER,       "dest-over",     kind::EXTENDED_COMPOSITE },
   { OP::DEST_IN,         "dest-in",       kind::EXTENDED_COMPOSITE },
   { OP::DEST_OUT,        "dest-out",      kind::EXTENDED_COMPOSITE },
   { OP::DEST_ATOP,       "dest-atop",     kind::EXTENDED_COMPOSITE },
};

static_assert(std::size(glOperators) IS size_t(OP::DEST_ATOP) + 1);
static_assert([] {
   for (size_t i=0; i < std::size(glOperators); ++i) {
      if (glOperators[i].Operator != OP(i)) return false;
   }
   return true;
}());

struct alias {
   std::string_view Name;
   OP Operator;
   bool Extension = false;
};

inline constexpr alias glAliases[] = {
   { "normal", OP::OVER },
   { "colour-dodge", OP::DODGE },
   { "colour-burn", OP::BURN },
   { "dodge", OP::DODGE, true },
   { "burn", OP::BURN, true },
   { "hardLight", OP::HARD_LIGHT, true },
   { "hardlight", OP::HARD_LIGHT, true },
   { "softLight", OP::SOFT_LIGHT, true },
   { "softlight", OP::SOFT_LIGHT, true },
   { "invert-rgb", OP::INVERT_RGB, true },
   { "invertRgb", OP::INVERT_RGB, true },
   { "subtract", OP::MINUS, true },
   { "linearBurn", OP::LINEAR_BURN, true },
   { "linearDodge", OP::LINEAR_DODGE, true },
   { "vividLight", OP::VIVID_LIGHT, true },
   { "linearLight", OP::LINEAR_LIGHT, true },
   { "pinLight", OP::PIN_LIGHT, true },
   { "hardMix", OP::HARD_MIX, true },
   { "darkerColour", OP::DARKER_COLOUR, true },
   { "lighterColour", OP::LIGHTER_COLOUR, true },
   { "destOver", OP::DEST_OVER, true },
   { "destIn", OP::DEST_IN, true },
   { "destOut", OP::DEST_OUT, true },
   { "destAtop", OP::DEST_ATOP, true }
};

inline constexpr alias glSVGExtensionAliases[] = {
   { "darkerColor", OP::DARKER_COLOUR },
   { "lighterColor", OP::LIGHTER_COLOUR }
};

inline std::optional<OP> read(std::string_view Name, bool Extensions = true) noexcept
{
   for (const auto &op : glOperators) {
      if ((op.Name IS Name) or (op.font_name() IS Name)) return op.Operator;
   }

   for (const auto &alias : glAliases) {
      if ((alias.Name IS Name) and ((not alias.Extension) or Extensions)) return alias.Operator;
   }
   if (Extensions) {
      for (const auto &alias : glSVGExtensionAliases) {
         if (alias.Name IS Name) return alias.Operator;
      }
   }
   return std::nullopt;
}

inline std::optional<OP> read_svg(std::string_view Name, VSC Compliance, bool Blend) noexcept
{
   const auto op = read(Name, Compliance IS VSC::NONE);
   if ((not op) or (Compliance IS VSC::NONE)) return op;

   const auto category = glOperators[int(*op)].Kind;
   if (Blend) {
      if ((Name IS "normal") or (category IS kind::BLEND_SVG1) or
          ((Compliance IS VSC::SVG2) and (category IS kind::BLEND_SVG2))) return op;
   }
   else if ((category IS kind::COMPOSITE) and (Name != "normal")) return op;
   return std::nullopt;
}

} // namespace composite_modes

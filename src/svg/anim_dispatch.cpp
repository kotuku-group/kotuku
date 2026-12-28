// Runtime support for the generated animation tables (anim_generated.h): attribute resolution, the generic codec
// appliers and readers, the unit-preserving length sampler and the hand-written hooks named in animation.xml.
//
// Hook conventions:
//
// * An apply hook samples Sample.anim, or applies Sample.value when Sample.restoring().  It returns false if nothing
//   was applied; when restoring, the caller then falls back to the static attribute parser.
// * A read hook receives the caller's fallback in Out and returns true if Out holds the base value.

//********************************************************************************************************************

static AnimTarget anim_target(Object &Target, XTag *Tag) noexcept
{
   AnimTarget result;
   result.owner = Target.UID;
   result.tag   = Tag;
   if (Tag) result.tag_hash = svg_tag_hash(*Tag);
   return result;
}

//********************************************************************************************************************
// Return the animation element for a target.  The target's own tag is preferred; a target without an animation tag
// (e.g. a group generated for a definition) uses the first element that renders as its class.

static const AnimElementDesc * anim_element(const XTag *Tag, Object &Target) noexcept
{
   if (Tag) {
      if (auto element = find_anim_element(svg_tag_hash(*Tag))) return element;
   }
   return find_anim_element(Target.classID());
}

//********************************************************************************************************************
// Resolve an attributeName.  Unprefixed names are SVG attributes; 'xlink:href' is declared as an alias, and any other
// prefix selects the Kotuku namespace.  Attributes of Kotuku elements are written without a prefix, so an unprefixed
// name on one of them also selects the Kotuku namespace.

static const AnimAttrDesc * anim_attribute(const AnimElementDesc &Element, std::string_view Name) noexcept
{
   if (auto attr = find_anim_attr(Element, strhash(Name), AnimNsRule::SVG)) return attr;
   if (auto colon = Name.find(':'); colon != std::string_view::npos) {
      return find_anim_attr(Element, strhash(Name.substr(colon + 1)), AnimNsRule::XVG);
   }
   if (Element.name.starts_with("xvg:")) return find_anim_attr(Element, strhash(Name), AnimNsRule::XVG);
   return nullptr;
}

static const AnimAttrDesc * resolve_anim_attr(const XTag *Tag, Object &Target, std::string_view Name) noexcept
{
   auto element = anim_element(Tag, Target);
   return element ? anim_attribute(*element, Name) : nullptr;
}

//********************************************************************************************************************
// Base value readers.  The fallback is used when the attribute has no readable value on the target.

std::string anim_value::read_base_value(Object &Target, const AnimAttrDesc &Attr, const AnimTarget &Loc,
   const std::string &Fallback)
{
   std::string out = Fallback;
   if (read_generated_attr(svg, &Target, Loc, Attr, out)) return out;
   return Fallback;
}

std::string anim_value::read_orig_value(Object &Target, const std::string &Fallback)
{
   auto attr = resolve_anim_attr(tag, Target, target_attrib);
   return attr ? read_base_value(Target, *attr, anim_target(Target, tag), Fallback) : Fallback;
}

//********************************************************************************************************************
// The inherited fill, stroke and fill-opacity from the parse state are the fallbacks for an unset base value.

void anim_value::set_orig_value(svgState &State)
{
   if (target_attrib.empty()) return;

   std::string fallback;
   switch (strhash(target_attrib)) {
      case SVF_fill: fallback = State.m_fill; break;
      case SVF_stroke: fallback = State.m_stroke; break;
      case SVF_fill_opacity:
         fallback = animation_number(State.m_fill_opacity < 0 ? 1.0 : State.m_fill_opacity);
         break;
   }

   if (not target_vector) {
      target_attrib_orig = std::move(fallback);
      return;
   }

   kt::ScopedObjectLock<Object> vector(target_vector);
   if (vector.granted()) target_attrib_orig = read_orig_value(**vector, fallback);
}

//********************************************************************************************************************
// Unit-preserving lengths.  A keyframe is either a percentage (a fraction of the unit context) or an absolute length
// in pixels.  Font-relative units resolve against the target's font size.

struct anim_length {
   double value;
   bool percent;
};

static std::optional<anim_length> parse_anim_length(std::string_view Value, double FontSize, double RootSize,
   bool Keywords) noexcept
{
   Value = kt::font_traits::trim(Value);
   if (Keywords and iequals(Value, "normal")) return anim_length { 0, false };
   if (Value.starts_with('+')) Value.remove_prefix(1);

   double number;
   const auto [ end, error ] = std::from_chars(Value.data(), Value.data() + Value.size(), number);
   if ((error != std::errc()) or (not std::isfinite(number))) return std::nullopt;

   const auto unit = kt::font_traits::trim(std::string_view(end, Value.data() + Value.size() - end));
   const double dpi = 96.0;
   if (unit.empty() or (unit IS "px")) return anim_length { number, false };
   if (unit IS "%")   return anim_length { number * 0.01, true };
   if (unit IS "in")  return anim_length { number * dpi, false };
   if (unit IS "cm")  return anim_length { number * dpi / 2.54, false };
   if (unit IS "mm")  return anim_length { number * dpi / 25.4, false };
   if (unit IS "pt")  return anim_length { number * (4.0 / 3.0), false };
   if (unit IS "pc")  return anim_length { number * 16.0, false };
   if (unit IS "em")  return anim_length { number * FontSize, false };
   if (unit IS "ex")  return anim_length { number * FontSize * 0.5, false };
   if (unit IS "rem") return anim_length { number * RootSize, false };
   return std::nullopt;
}

// Viewport percentages use the nearest ancestor viewport's view box or size.  Scene-owned user-space gradients use
// the root viewport.  The scene page is the fallback when there is no viewport to use.

static double anim_reference_length(Object &Target, AnimUnitCtx Context, uint32_t FieldHash = 0) noexcept
{
   bool gradient_viewport = false;
   switch (Context) {
      case AnimUnitCtx::STRAND_WIDTH: {
         if (Target.classID() != CLASSID::FLOWFX) return 0.0;
         Unit strand;
         ((objFlowFX &)Target).getStrandWidth(strand);
         if (not strand.scaled()) return strand.Value;

         // A percentage StrandWidth is relative to the filter region in primitive units.
         auto owner = Target.Owner;
         if ((not owner) or (owner->classID() != CLASSID::VECTORFILTER)) return 0.0;
         const auto &filter = *(objVectorFilter *)owner;
         auto extent = [&](const Unit &Size, AnimUnitCtx Axis) {
            const bool box = filter.Units IS VUNIT::BOUNDING_BOX;
            const bool relative = box or Size.scaled() or (not Size.defined());
            const bool normalised = filter.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
            const double value = Size.defined() ? Size.Value : 1.0;
            if (relative IS normalised) return value;
            const double span = anim_reference_length(Target, Axis);
            if (normalised) return (span > 0.0) ? value / span : 0.0;
            return std::round(value * span);
         };
         const double width = extent(filter.Width, AnimUnitCtx::VIEWPORT_X);
         const double height = extent(filter.Height, AnimUnitCtx::VIEWPORT_Y);
         return strand.Value * std::sqrt(0.5 * (width * width + height * height));
      }
      case AnimUnitCtx::FONT_SIZE: return anim_font_size(Target);
      case AnimUnitCtx::FRACTION:  return 1.0;
      case AnimUnitCtx::VIEWPORT_X: case AnimUnitCtx::VIEWPORT_Y: case AnimUnitCtx::VIEWPORT_DIAG: break;
      case AnimUnitCtx::OBJECT_BBOX_X: case AnimUnitCtx::OBJECT_BBOX_Y: case AnimUnitCtx::OBJECT_BBOX_DIAG:
         // Distal radii are path-relative in both modes.
         if ((Target.baseClassID() != CLASSID::GRADIENT) or (Target.classID() IS CLASSID::GRADIENTDISTAL) or
             (((objGradient &)Target).Units != VUNIT::USERSPACE)) return 1.0;
         gradient_viewport = true;
         break;
      case AnimUnitCtx::PRIMITIVE_X: case AnimUnitCtx::PRIMITIVE_Y: case AnimUnitCtx::PRIMITIVE_DIAG:
         if (auto owner = Target.Owner; owner and (owner->classID() IS CLASSID::VECTORFILTER)) {
            if (((objVectorFilter *)owner)->PrimitiveUnits IS VUNIT::BOUNDING_BOX) return 1.0;
         }
         break;
      default: return 0;
   }

   double width = 0, height = 0;
   auto read_viewport = [&](objVectorViewport &Viewport) {
      Viewport.getViewWidth(width);
      Viewport.getViewHeight(height);
      if (width <= 0) Viewport.get(kt::fieldhash("Width"), width);
      if (height <= 0) Viewport.get(kt::fieldhash("Height"), height);
   };

   for (auto id = GetOwnerID(Target.UID); id; id = GetOwnerID(id)) {
      kt::ScopedObjectLock<Object> owner(id, 1000);
      if (not owner.granted()) break;
      if (owner->classID() IS CLASSID::VECTORSCENE) {
         auto &scene = (objVectorScene &)**owner;
         width = scene.PageWidth;
         height = scene.PageHeight;
         if (gradient_viewport and scene.Viewport) {
            kt::ScopedObjectLock<objVectorViewport> viewport(scene.Viewport->UID, 1000);
            if (viewport.granted()) read_viewport(**viewport);
         }
         break;
      }
      if (owner->classID() != CLASSID::VECTORVIEWPORT) continue;
      read_viewport((objVectorViewport &)**owner);
      break;
   }

   // Match the renderer's reference for user-space radial, conic and diamond gradient radii.
   if (gradient_viewport and ((FieldHash IS kt::fieldhash("Radius")) or
       (FieldHash IS kt::fieldhash("FocalRadius")))) return (width + height) * 0.5;
   if ((Context IS AnimUnitCtx::VIEWPORT_X) or (Context IS AnimUnitCtx::PRIMITIVE_X) or
       (Context IS AnimUnitCtx::OBJECT_BBOX_X)) return width;
   if ((Context IS AnimUnitCtx::VIEWPORT_Y) or (Context IS AnimUnitCtx::PRIMITIVE_Y) or
       (Context IS AnimUnitCtx::OBJECT_BBOX_Y)) return height;
   return std::sqrt(((width * width) + (height * height)) * 0.5);
}

// Sample a length animation.  If every keyframe in use is a percentage the result is a scaled Unit, preserving the
// percentage on the target.  Otherwise percentages are resolved to fixed lengths in the target's unit context.

static bool sample_anim_length(anim_value &Anim, Object &Target, const AnimAttrDesc &Attr, Unit &Result)
{
   const double font_size = (Attr.unit_ctx IS AnimUnitCtx::FONT_SIZE) ? anim_font_size(Target) : 16.0;
   const bool keywords = Attr.unit_ctx IS AnimUnitCtx::FONT_SIZE;

   bool percent = false, absolute = false;
   auto inspect = [&](std::string_view Value) {
      if (Value.empty()) return;
      if (auto length = parse_anim_length(Value, font_size, Anim.root_font_size, keywords)) {
         if (length->percent) percent = true;
         else absolute = true;
      }
   };

   if (Anim.non_interpolating) inspect(Anim.to);
   else if (not Anim.values.empty()) {
      for (auto &value : Anim.values) inspect(value);
   }
   else {
      inspect(Anim.from);
      inspect(Anim.to);
      inspect(Anim.by);
      if (Anim.from.empty()) inspect(Anim.target_attrib_orig);
   }
   if ((not Anim.non_interpolating) and (Anim.additive IS ADD::SUM)) inspect(Anim.target_attrib_orig);

   const bool scaled = percent and not absolute;
   const bool diamond_radius = (Attr.field_hash IS kt::fieldhash("Radius")) and
      (Target.classID() IS CLASSID::GRADIENTDIAMOND) and (((objGradient &)Target).Units IS VUNIT::USERSPACE);
   double reference = -1;
   auto parse = [&](std::string_view Value) -> std::optional<double> {
      auto length = parse_anim_length(Value, font_size, Anim.root_font_size, keywords);
      if (not length) return std::nullopt;
      if (scaled or not length->percent) return length->value;
      if (reference < 0) reference = anim_reference_length(Target, Attr.unit_ctx, Attr.field_hash);
      const double span = length->value * reference;

      // The renderer scales a fixed diamond radius by radius / 100, so the rendered span is radius squared / 100.
      if (diamond_radius and (span > 0)) return std::sqrt(span) * 10.0;
      return span;
   };

   double value = Anim.sample_scalar(parse);
   if (not std::isfinite(value)) return false;
   if (Attr.clamp) value = std::clamp(value, Attr.min, Attr.max);
   Result = scaled ? Unit(value, FD_SCALED) : Unit(value);
   return true;
}

// Parse a fixed length, such as a base value being restored.

static std::optional<Unit> parse_fixed_length(Object &Target, const AnimAttrDesc &Attr, std::string_view Value,
   double RootSize)
{
   const bool keywords = Attr.unit_ctx IS AnimUnitCtx::FONT_SIZE;
   const double font_size = keywords ? anim_font_size(Target) : 16.0;
   auto length = parse_anim_length(Value, font_size, RootSize, keywords);
   if (not length) return std::nullopt;
   return length->percent ? Unit(length->value, FD_SCALED) : Unit(length->value);
}

static std::string format_anim_length(const Unit &Value)
{
   if (not Value.defined()) return {};
   return animation_number(Value.scaled() ? Value.Value * 100 : Value.Value) + (Value.scaled() ? "%" : "");
}

//********************************************************************************************************************
#include "anim_resources.cpp"

//********************************************************************************************************************
// Discrete keyframes can retain their original spelling unless the sample requires arithmetic.  A to-only animation
// ignores both additive and accumulate.

static bool discrete_scalar_math(const anim_value &Anim) noexcept
{
   if (Anim.non_interpolating) return false;
   if (Anim.values.empty()) {
      if (Anim.to.empty()) return true; // by or from/by
      if (Anim.from.empty()) return false;
   }
   return (Anim.additive IS ADD::SUM) or (Anim.accumulate and (Anim.repeat_index > 0));
}

// Keep discrete 64-bit seeds exact even when the keyframe or underlying value exceeds the precision of a double.

static std::optional<int64_t> sample_exact_integer(const AnimSample &Sample)
{
   auto parse = [](std::string_view Text) -> std::optional<int64_t> {
      auto token = kt::font_traits::trim(Text);
      if (token.starts_with('+')) token.remove_prefix(1);
      int64_t value;
      const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
      if ((error != std::errc()) or (end != token.data() + token.size())) return std::nullopt;
      return value;
   };

   if (Sample.restoring() or not discrete_scalar_math(*Sample.anim)) return parse(anim_sample_text(Sample));

   auto add = [](int64_t &Value, std::optional<int64_t> Offset, int Count = 1) {
      if (not Offset) return false;
      if ((*Offset > INT64_MAX / Count) or (*Offset < INT64_MIN / Count)) return false;
      const auto delta = *Offset * Count;
      if (((delta > 0) and (Value > INT64_MAX - delta)) or ((delta < 0) and (Value < INT64_MIN - delta))) return false;
      Value += delta;
      return true;
   };

   auto &anim = *Sample.anim;
   const bool by = anim.values.empty() and anim.to.empty();
   const bool by_only = by and anim.from.empty();
   int64_t value = 0;
   if (by) {
      if (not by_only and not add(value, parse(anim.from))) return std::nullopt;
      if (anim.discrete_index(2) and not add(value, parse(anim.by))) return std::nullopt;
   }
   else if (not add(value, parse(anim.get_string()))) return std::nullopt;

   if (anim.accumulate and (anim.repeat_index > 0)) {
      auto last = parse(anim.values.empty() ? (by ? anim.by : anim.to) : anim.values.back());
      if (by and not by_only and (not last or not add(*last, parse(anim.from)))) return std::nullopt;
      if (not add(value, last, anim.repeat_index)) return std::nullopt;
   }
   if ((by_only or (anim.additive IS ADD::SUM)) and not add(value, parse(anim.target_attrib_orig))) {
      return std::nullopt;
   }
   return value;
}

//********************************************************************************************************************
// Generic codecs that write one field of the target.

static bool apply_anim_field(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Attr.slot_count) return apply_anim_slots(Target, Attr, Sample);
   if ((Attr.codec IS AnimCodec::EFFECT_REF) or (Attr.codec IS AnimCodec::FILTER_INPUT)) {
      return apply_anim_filter_input(SVG, Target, Attr, Sample);
   }

   OBJECTPTR owner = nullptr;
   auto field = FindField(Target, Attr.field_hash, &owner);
   if (not field) return false;
   if (not owner) owner = Target;

   auto anim = Sample.anim;
   auto text = [&]() -> std::string { return anim ? anim->get_string() : std::string(Sample.value); };
   auto number = [&](double &Value) -> bool {
      if (anim) Value = anim->sample_scalar(anim_leading_number);
      else if (auto parsed = anim_leading_number(Sample.value)) Value = *parsed;
      else return false;
      if (not std::isfinite(Value)) return false;
      if (Attr.clamp) Value = std::clamp(Value, Attr.min, Attr.max);
      return true;
   };

   switch (Attr.codec) {
      case AnimCodec::LENGTH: {
         Unit value;
         if (anim) {
            if (not sample_anim_length(*anim, *Target, Attr, value)) return false;
         }
         else if (Sample.value.empty() and (Target->baseClassID() IS CLASSID::FILTEREFFECT)) value = Unit();
         else if (auto fixed = parse_fixed_length(*Target, Attr, Sample.value, 16.0)) value = *fixed;
         else return false;
         Unit previous;
         if ((Target->get(Attr.field_hash, previous) IS ERR::Okay) and
             (previous.Value IS value.Value) and (previous.scaled() IS value.scaled())) return true;
         return owner->set(field, value) IS ERR::Okay;
      }

      case AnimCodec::COLOUR: {
         auto colour = anim_sample_colour(*Target, Sample);
         if (not colour) return false;
         FRGB *previous;
         if ((Target->get(Attr.field_hash, previous) IS ERR::Okay) and previous and
             same_anim_colour(*previous, *colour)) return true;
         return owner->set(field, (const void *)&*colour) IS ERR::Okay;
      }

      case AnimCodec::NUMBER:
      case AnimCodec::ANGLE: {
         double value;
         if (not number(value)) return false;
         double previous;
         if ((Target->get(Attr.field_hash, previous) IS ERR::Okay) and (previous IS value)) return true;
         return owner->set(field, value) IS ERR::Okay;
      }

      case AnimCodec::INTEGER: {
         double value;
         if (not number(value)) return false;
         if ((value < INT_MIN) or (value > INT_MAX)) return false;
         return owner->set(field, int(std::lround(value))) IS ERR::Okay;
      }

      case AnimCodec::INT64: {
         if (not anim or anim->non_interpolating or (anim->calc_mode IS CMODE::DISCRETE) or
             (anim->values.size() IS 1)) {
            auto exact = sample_exact_integer(Sample);
            return exact and (owner->set(field, *exact) IS ERR::Okay);
         }
         double value;
         if (not number(value)) return false;
         constexpr double limit = 0x1p63;
         if ((value < -limit) or (value >= limit)) return false;
         return owner->set(field, int64_t(std::llround(value))) IS ERR::Okay;
      }

      case AnimCodec::BOOL: {
         const auto sample = text();
         const auto value = kt::font_traits::trim(sample);
         if ((value IS "true") or (value IS "1")) return owner->set(field, 1) IS ERR::Okay;
         if ((value IS "false") or (value IS "0")) return owner->set(field, 0) IS ERR::Okay;
         return false;
      }

      case AnimCodec::ENUM: {
         const auto ns = (Attr.ns IS AnimNsRule::XVG) ? AnimNsRule::XVG : AnimNsRule::SVG;
         auto value = lookup_anim_enum(Attr.enum_id, kt::font_traits::trim(text()), ns);
         if (not value) return false;
         int previous;
         if ((Target->get(Attr.field_hash, previous) IS ERR::Okay) and (previous IS *value)) return true;
         return owner->set(field, *value) IS ERR::Okay;
      }

      case AnimCodec::FLAGS: {
         const auto ns = (Attr.ns IS AnimNsRule::XVG) ? AnimNsRule::XVG : AnimNsRule::SVG;
         const auto value = text();
         int flags = 0;
         for (auto token : value | std::views::split(' ')) {
            const auto word = std::string_view(token.begin(), token.end());
            if (word.empty() or iequals(word, "none")) continue;
            auto flag = lookup_anim_enum(Attr.enum_id, word, ns);
            if (not flag) return false;
            flags |= *flag;
         }
         return owner->set(field, flags) IS ERR::Okay;
      }

      case AnimCodec::STRING:
      case AnimCodec::HREF:
         return owner->set(field, text()) IS ERR::Okay;

      case AnimCodec::URL_REF: {
         auto value = text();
         if (iequals(kt::font_traits::trim(value), "none")) value.clear();
         return owner->set(field, value) IS ERR::Okay;
      }

      case AnimCodec::NUMBER_LIST: {
         std::vector<double> values;
         const auto hash = strhash(Attr.name);
         auto text_target = (Target->classID() IS CLASSID::VECTORTEXT) ? (objVectorText *)Target : nullptr;
         if (anim) {
            if (not anim->sample_list(hash, values, text_target)) return false;
         }
         else if (text_target and ((hash IS SVF_dx) or (hash IS SVF_dy)) and not Sample.value.empty()) {
            return set_text_offsets(*text_target, hash, Sample.value, anim_font_size(*text_target), 16) IS ERR::Okay;
         }
         else if (hash IS SVF_matrix) {
            values.resize(6);
            if (read_transform_numbers(Sample.value, values) != std::ssize(values)) return false;
         }
         else {
            auto parsed = read_array(std::string(Sample.value));
            values.assign(parsed.begin(), parsed.end());
         }
         return owner->set(field, values) IS ERR::Okay;
      }

      default: return false;
   }
}

//********************************************************************************************************************

static bool read_anim_field(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   if (Attr.slot_count) return read_anim_slots(Target, Attr, Out);
   if ((Attr.codec IS AnimCodec::EFFECT_REF) or (Attr.codec IS AnimCodec::FILTER_INPUT)) {
      return read_anim_filter_input(Target, Attr, Out);
   }

   const auto field = FindField(Target, Attr.field_hash, nullptr);
   if (not field) return false;

   switch (Attr.codec) {
      case AnimCodec::COLOUR: {
         FRGB *value;
         if ((Target->get(Attr.field_hash, value) != ERR::Okay) or (not value)) return false;
         Out = format_anim_colour(*value);
         return true;
      }

      case AnimCodec::LENGTH: {
         Unit value;
         if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
         Out = format_anim_length(value);
         return true;
      }

      case AnimCodec::NUMBER:
      case AnimCodec::ANGLE: {
         double value;
         if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
         Out = animation_number(value);
         return true;
      }

      case AnimCodec::INTEGER:
      case AnimCodec::INT64:
      case AnimCodec::BOOL: {
         int64_t value;
         if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
         Out = std::to_string(value);
         return true;
      }

      case AnimCodec::ENUM: {
         int value;
         if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
         const auto token = format_anim_enum(Attr.enum_id, value);
         if (token.empty()) return false;
         Out = token;
         return true;
      }

      case AnimCodec::FLAGS: {
         int value;
         if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
         const auto &table = glAnimEnums[Attr.enum_id];
         std::string result;
         for (const auto &entry : std::span(glAnimEnumEntries).subspan(table.first, table.count)) {
            if (entry.primary and entry.value and ((value & entry.value) IS entry.value)) {
               if (not result.empty()) result += ' ';
               result += entry.token;
            }
         }
         Out = result.empty() ? "none" : result;
         return true;
      }

      case AnimCodec::STRING:
      case AnimCodec::HREF:
      case AnimCodec::URL_REF: {
         std::string value;
         if (Target->get(Attr.field_hash, value) != ERR::Okay) return false;
         Out = value;
         return true;
      }

      case AnimCodec::NUMBER_LIST:
      case AnimCodec::LENGTH_LIST: {
         std::span<double> values;
         if (Target->get(Attr.field_hash, values) != ERR::Okay) return false;
         const auto hash = strhash(Attr.name);
         if ((Target->classID() IS CLASSID::VECTORTEXT) and ((hash IS SVF_dx) or (hash IS SVF_dy))) {
            Out = format_text_offsets((objVectorText &)*Target, hash IS SVF_dx, values);
            return true;
         }
         std::string result;
         for (double value : values) {
            if (not result.empty()) result += ',';
            result += animation_number(value);
         }
         Out = result;
         return true;
      }

      default: return false;
   }
}

//********************************************************************************************************************
// Paints are cascaded through the live style of the target, so that currentColor and inherit follow animated
// ancestors.  The stored sample is resolved when the paints are refreshed.

static bool apply_live_paint(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Sample.restoring()) return false;
   auto it = SVG->LiveStyles.find(Target->UID);
   if (it IS SVG->LiveStyles.end()) return true;

   auto &anim = *Sample.anim;
   const auto property = paint_property(strhash(Attr.name));
   std::string value;
   if ((property IS SVF_stop_opacity) and not anim.non_interpolating and
       ((anim.calc_mode != CMODE::DISCRETE) or discrete_scalar_math(anim))) {
      value = animation_number(anim.sample_scalar(anim_leading_number));
   }
   else if (anim.non_interpolating or (anim.calc_mode IS CMODE::DISCRETE)) value = anim.get_string();
   else {
      const auto rgb = anim.get_colour_value((objVector &)*Target);
      value = std::format("rgba({},{},{},{})", rgb.Red * 255, rgb.Green * 255, rgb.Blue * 255, rgb.Alpha);
   }
   it->second.animated[property] = std::move(value);
   return true;
}

static bool read_live_paint(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   const auto property = paint_property(strhash(Attr.name));
   if (SVG->LiveStyles.contains(Target->UID)) {
      Out = resolved_paint(SVG, Target->UID, property);
      return true;
   }

   if ((property IS SVF_fill) or (property IS SVF_stroke)) {
      auto &vector = (objVector &)*Target;
      std::string_view value;
      const auto error = (property IS SVF_fill) ? vector.getFill(value) : vector.getStroke(value);
      if ((error IS ERR::Okay) and (not value.empty())) Out = value;
   }
   return true;
}

// An unset fill-opacity reports the inherited value held in Out.

static bool read_fill_opacity(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   auto &vector = (objVector &)*Target;
   if ((vector.FillOpacity != 1.0) or Out.empty()) Out = animation_number(vector.FillOpacity);
   return true;
}

//********************************************************************************************************************
// Animated classes are applied by update_animated_classes() before the value animations of each frame.

static bool apply_animated_class(extSVG *, Object *, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &) noexcept
{
   return true;
}

static bool read_animated_class(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   const auto it = SVG->LiveStyles.find(Target->UID);
   if (it IS SVG->LiveStyles.end()) return true;
   auto value = it->second.tag.attrib("class");
   Out = value ? *value : "";
   return true;
}

//********************************************************************************************************************

static bool apply_svg_display(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   set_svg_display((objVector &)*Target, Sample.restoring() ? std::string(Sample.value) : Sample.anim->get_string());
   return true;
}

static bool read_svg_display(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   Out = ((((objVector *)Target)->Flags & VF::DISPLAY_NONE) != VF::NIL) ? "none" : "inline";
   return true;
}

//********************************************************************************************************************
// clip-path and mask both select the vector's mask.  'none' removes it.

static bool apply_vector_clip_or_mask(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   const auto value = Sample.restoring() ? std::string(Sample.value) : Sample.anim->get_string();
   const auto trimmed = kt::font_traits::trim(value);
   auto &vector = (objVector &)*Target;
   if (trimmed.empty() or iequals(trimmed, "none")) return vector.setMask(nullptr) IS ERR::Okay;

   OBJECTPTR definition;
   const auto ref = uri_name(trimmed);
   if ((ref.empty()) or (SVG->Scene->findDef(ref, &definition) != ERR::Okay)) return false;
   return vector.setMask(definition) IS ERR::Okay;
}

static bool read_vector_clip_or_mask(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   OBJECTPTR mask = nullptr;
   if (((objVector *)Target)->getMask(mask) != ERR::Okay) return false;
   if (not mask) {
      Out = "none";
      return true;
   }
   std::string_view id;
   if ((((objVectorClip *)mask)->getSID(id) != ERR::Okay) or id.empty()) return false;
   Out = '#';
   Out += id;
   return true;
}

static bool read_vector_filter(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   std::string value;
   if (Target->get(kt::fieldhash("Filter"), value) != ERR::Okay) return false;
   Out = value.empty() ? "none" : value;
   return true;
}

// Use the same names and compliance rules as the static parser for discrete composite animations.

static bool apply_composite_operator(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   const auto compliance = SVG->Scene->Compliance;
   if (not Sample.anim) {
      const auto op = composite_modes::read(Sample.value);
      return op and (((objCompositeFX *)Target)->setOperator(*op) IS ERR::Okay);
   }

   const auto &anim = *Sample.anim;
   const auto &name = anim.target_attrib;
   if (name.find(':') != std::string::npos) {
      XTag *source;
      if ((compliance != VSC::NONE) or (SVG->XML->getTag(anim.source_tag_id, &source) != ERR::Okay) or
          kotuku_attrib(SVG, *source, name).empty()) return false;
   }

   const bool blend = Loc.tag_hash IS SVF_feBlend;
   if ((compliance != VSC::NONE) and (name != (blend ? "mode" : "operator"))) return false;
   const auto read = [&](std::string_view Value) { return read_svg_composite_operator(Value, compliance, blend); };
   if (not anim.non_interpolating) {
      if (anim.values.empty()) {
         if ((not read(anim.to)) or ((not anim.from.empty()) and (not read(anim.from)))) return false;
      }
      else if (not std::ranges::all_of(anim.values, [&](const auto &Value) { return read(Value).has_value(); })) {
         return false;
      }
   }
   const auto op = read(Sample.anim->get_string());
   return op and (((objCompositeFX *)Target)->setOperator(*op) IS ERR::Okay);
}

static bool read_composite_operator(extSVG *, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   OP op;
   ((objCompositeFX *)Target)->getOperator(op);
   if ((op < OP::OVER) or (op > OP::DEST_ATOP)) return false;
   if ((op IS OP::OVER) and (Loc.tag_hash IS SVF_feBlend)) Out = "normal";
   else Out = composite_modes::glOperators[int(op)].Name;
   return true;
}

//********************************************************************************************************************
// Lists and paths keep their dedicated samplers.  Restoration uses the static attribute parser.

static bool apply_dash_array(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Sample.restoring()) return false;
   std::vector<double> sample;
   if (not Sample.anim->sample_list(strhash(Attr.name), sample)) return false;
   if (std::ranges::any_of(sample, [](double V) { return V < 0; })) return false;
   if (std::ranges::all_of(sample, [](double V) { return V IS 0; })) sample.clear();
   return ((objVector *)Target)->setDashArray(sample) IS ERR::Okay;
}

static bool apply_points(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Sample.restoring() or (Target->classID() != CLASSID::VECTORPOLYGON)) return false;
   std::vector<double> sample;
   if (not Sample.anim->sample_list(strhash(Attr.name), sample)) return false;
   std::vector<VectorPoint> points;
   for (size_t i=0; i+1 < sample.size(); i+=2) points.push_back({ sample[i], sample[i+1] });
   return ((objVectorPolygon *)Target)->setPointsArray(points) IS ERR::Okay;
}

static bool read_points(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORPOLYGON) return false;
   std::span<VectorPoint> points;
   if (((objVectorPolygon *)Target)->getPointsArray(points) != ERR::Okay) return false;
   std::string result;
   for (const auto &point : points) result += std::format("{},{} ", point.X, point.Y);
   Out = result;
   return true;
}

static bool apply_path_data(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Sample.restoring() or (Target->classID() != CLASSID::VECTORPATH)) return false;
   Sample.anim->apply_path((objVectorPath &)*Target);
   return true;
}

static bool read_path_data(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORPATH) return false;
   Out = animation_path((objVectorPath &)*Target);
   return true;
}

static bool apply_view_box(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Sample.restoring() or (Target->classID() != CLASSID::VECTORVIEWPORT)) return false;
   std::vector<double> sample;
   if (not Sample.anim->sample_list(strhash(Attr.name), sample) or (sample[2] <= 0) or (sample[3] <= 0)) return false;
   auto &vp = (objVectorViewport &)*Target;
   vp.setViewX(sample[0]);
   vp.setViewY(sample[1]);
   vp.setViewWidth(sample[2]);
   vp.setViewHeight(sample[3]);
   return true;
}

static bool read_view_box(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORVIEWPORT) return false;
   auto &vp = (objVectorViewport &)*Target;
   double x, y, width, height;
   vp.getViewX(x);
   vp.getViewY(y);
   vp.getViewWidth(width);
   vp.getViewHeight(height);
   Out = std::format("{} {} {} {}", x, y, width, height);
   return true;
}

static bool apply_aspect_ratio(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORVIEWPORT) return false;
   const auto value = Sample.restoring() ? std::string(Sample.value) : Sample.anim->get_string();
   return ((objVectorViewport *)Target)->setAspectRatio(parse_aspect_ratio(value)) IS ERR::Okay;
}

static bool read_aspect_ratio(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORVIEWPORT) return false;
   Out = save_aspect_ratio(Target->get<ARF>(Attr.field_hash));
   return true;
}

//********************************************************************************************************************
// Links, images and uses select between their pre-discovered href choices.

static bool apply_live_href(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   auto it = SVG->LiveHrefs.find(Target->UID);
   if (it IS SVG->LiveHrefs.end()) return false;
   it->second.select((objVector &)*Target, Sample.restoring() ? std::string(Sample.value) : Sample.anim->get_string());
   return true;
}

static bool read_live_href(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   auto it = SVG->LiveHrefs.find(Target->UID);
   if (it IS SVG->LiveHrefs.end()) return false;
   Out = it->second.current;
   return true;
}

//********************************************************************************************************************
// Text positions resolve their units against the text's own layout.

static bool apply_text_position(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Sample.restoring() or (Target->classID() != CLASSID::VECTORTEXT)) return false;
   auto &text = (objVectorText &)*Target;
   const auto hash = strhash(Attr.name);
   std::vector<double> sample;
   if (not Sample.anim->sample_list(hash, sample, &text)) return false;
   return set_text_positions(text, hash, Unit(sample.front()), sample) IS ERR::Okay;
}

static bool read_text_position(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   auto &text = (objVectorText &)*Target;
   Unit value;
   if (text.get(Attr.field_hash, value) != ERR::Okay) return false;
   auto result = format_anim_length(value);
   std::span<double> positions;
   if (strhash(Attr.name) IS SVF_x) text.getCharX(positions);
   else text.getCharY(positions);
   for (size_t i=1; i < positions.size(); i++) result += " " + animation_number(positions[i]);
   Out = result;
   return true;
}

//********************************************************************************************************************
// Font properties.  These have no effect on other vectors; they reach text through the text cascade.

static bool apply_font_family(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return true;
   auto &text = (objVectorText &)*Target;
   if (Sample.restoring()) return text.setFace(Sample.value) IS ERR::Okay;
   std::string family;
   if (text_family(Sample.anim->get_string(), family)) text.setFace(family);
   return true;
}

static bool read_font_family(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   std::string_view face;
   if (((objVectorText *)Target)->getFace(face) != ERR::Okay) return false;
   Out = face;
   return true;
}

static bool apply_font_size(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return true;
   auto &text = (objVectorText &)*Target;
   if (Sample.restoring()) return text.setFontSize(Sample.value) IS ERR::Okay;
   auto &anim = *Sample.anim;
   if (anim.non_interpolating or ((anim.calc_mode IS CMODE::DISCRETE) and not discrete_scalar_math(anim))) {
      return text.setFontSize(anim.get_string()) IS ERR::Okay;
   }
   if (anim.calc_mode IS CMODE::DISCRETE) {
      const double base = svtonum<double>(anim.target_attrib_orig);
      const auto size = anim.sample_scalar([&](std::string_view Value) -> std::optional<double> {
         double pixels;
         if (text_length(Value, base, anim.root_font_size, true, pixels)) return pixels;
         return std::nullopt;
      });
      return text.setFontSize(animation_number(size)) IS ERR::Okay;
   }
   return text.setFontSize(animation_number(anim.get_dimension(text, 0))) IS ERR::Okay;
}

static bool read_font_size(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   std::string_view size;
   if (((objVectorText *)Target)->getFontSize(size) != ERR::Okay) return false;
   Out = size;
   return true;
}

static bool apply_font_style(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return true;
   set_animated_font_style((objVectorText &)*Target,
      Sample.restoring() ? std::string(Sample.value) : Sample.anim->get_string());
   return true;
}

static bool read_font_style(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   std::string definition;
   if (Target->get(kt::fieldhash("FontStyle"), definition) != ERR::Okay) return false;
   const auto style = kt::font_traits::style_part(definition);
   std::string result = kt::font_traits::style_traits(style).italic ? "italic" : "normal";
   kt::font_traits::for_each_descriptor(style, [&](auto Key, auto Value, bool HasValue) {
      if (HasValue and (Key IS "slant") and (svtonum<double>(Value) != 0)) {
         result = "oblique " + std::string(Value) + "deg";
      }
   });
   Out = result;
   return true;
}

// Relative weights resolve against the parent of the animation's target, which may be a group above the text.

static bool apply_font_weight(extSVG *SVG, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return true;
   auto &text = (objVectorText &)*Target;
   if (Sample.restoring()) return text.setWeight(svtonum<int>(Sample.value)) IS ERR::Okay;
   const auto it = SVG->TextCascade.find(Sample.anim->target_vector);
   const int parent_weight = it IS SVG->TextCascade.end() ? 400 : it->second.parent_weight;
   if (auto weight = text_weight(Sample.anim->get_string(), parent_weight)) text.setWeight(*weight);
   return true;
}

static bool read_font_weight(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   int weight;
   if (((objVectorText *)Target)->getWeight(weight) != ERR::Okay) return false;
   Out = std::to_string(weight);
   return true;
}

static bool apply_text_anchor(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return true;
   auto &text = (objVectorText &)*Target;
   if (Sample.restoring()) {
      return text.setAlign(Sample.value IS "end" ? ALIGN::RIGHT :
         (Sample.value IS "middle" ? ALIGN::HORIZONTAL : ALIGN::LEFT)) IS ERR::Okay;
   }
   switch (strhash(Sample.anim->get_string())) {
      case SVF_start:   text.setAlign(ALIGN::LEFT); break;
      case SVF_middle:  text.setAlign(ALIGN::HORIZONTAL); break;
      case SVF_end:     text.setAlign(ALIGN::RIGHT); break;
      case SVF_inherit: text.setAlign(ALIGN::NIL); break;
   }
   return true;
}

static bool read_text_anchor(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   const auto align = Target->get<ALIGN>(kt::fieldhash("Align"));
   if ((align & ALIGN::RIGHT) != ALIGN::NIL) Out = "end";
   else if ((align & ALIGN::HORIZONTAL) != ALIGN::NIL) Out = "middle";
   else Out = "start";
   return true;
}

// text-decoration replaces the decoration flags and leaves the others intact.

static bool apply_text_decoration(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return true;
   auto &text = (objVectorText &)*Target;
   const auto value = Sample.restoring() ? std::string(Sample.value) : Sample.anim->get_string();
   VTXF lines;
   if (not decoration_flags(value, lines)) return false;
   VTXF flags;
   if (text.getTextFlags(flags) != ERR::Okay) return false;
   return text.setTextFlags((flags & ~glDecorationMask) | lines) IS ERR::Okay;
}

static bool read_text_decoration(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORTEXT) return false;
   VTXF flags;
   if (((objVectorText *)Target)->getTextFlags(flags) != ERR::Okay) return false;
   std::string result;
   auto add = [&](VTXF Flag, std::string_view Name) {
      if ((flags & Flag) IS VTXF::NIL) return;
      if (not result.empty()) result += ' ';
      result += Name;
   };
   add(VTXF::UNDERLINE, "underline");
   add(VTXF::OVERLINE, "overline");
   add(VTXF::LINE_THROUGH, "line-through");
   add(VTXF::BLINK, "blink");
   Out = result.empty() ? "none" : result;
   return true;
}

//********************************************************************************************************************
// A <use> of a symbol renders as a viewport, beneath a group if the <use> has presentation attributes.  Its x, y,
// width and height belong to the viewport.

static objVectorViewport * use_viewport(Object *Target) noexcept
{
   if (Target->classID() IS CLASSID::VECTORVIEWPORT) return (objVectorViewport *)Target;
   if (Target->classID() != CLASSID::VECTORGROUP) return nullptr;
   for (auto child = ((objVector *)Target)->Child; child; child = child->Next) {
      if (child->classID() IS CLASSID::VECTORVIEWPORT) return (objVectorViewport *)child;
   }
   return nullptr;
}

static uint32_t use_geometry_field(const AnimAttrDesc &Attr) noexcept
{
   switch (strhash(Attr.name)) {
      case SVF_x:      return kt::fieldhash("X");
      case SVF_y:      return kt::fieldhash("Y");
      case SVF_width:  return kt::fieldhash("Width");
      case SVF_height: return kt::fieldhash("Height");
      default:         return 0;
   }
}

static bool apply_use_geometry(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   auto viewport = use_viewport(Target);
   const auto field_hash = use_geometry_field(Attr);
   if ((not viewport) or (not field_hash)) return false;

   Unit value;
   if (Sample.restoring()) {
      auto fixed = parse_fixed_length(*viewport, Attr, Sample.value, 16.0);
      if (not fixed) return false;
      value = *fixed;
   }
   else if (not sample_anim_length(*Sample.anim, *viewport, Attr, value)) return false;

   auto field = FindField(viewport, field_hash, nullptr);
   return field and (viewport->set(field, value) IS ERR::Okay);
}

static bool read_use_geometry(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   auto viewport = use_viewport(Target);
   const auto field_hash = use_geometry_field(Attr);
   if ((not viewport) or (not field_hash)) return false;
   Unit value;
   if (viewport->get(field_hash, value) != ERR::Okay) return false;
   Out = format_anim_length(value);
   return true;
}

//********************************************************************************************************************
// Groups have no position.  The group generated for the content of a <use> is offset with its SVG transform
// matrix, as for the use's static x and y.

static VectorMatrix * group_offset_matrix(objVector &Vector, bool Create) noexcept
{
   VectorMatrix *m = nullptr;
   Vector.getMatrices(m);
   for (; (m) and ((uint32_t)m->Tag != MTAG_SVG_TRANSFORM); m=m->Next);
   if ((not m) and Create) {
      if (Vector.newMatrix(&m, false) IS ERR::Okay) m->Tag = MTAG_SVG_TRANSFORM;
   }
   return m;
}

static bool apply_group_offset(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   const AnimSample &Sample) noexcept
{
   if (Target->classID() != CLASSID::VECTORGROUP) return false;
   auto &vector = (objVector &)*Target;

   double offset;
   if (Sample.restoring()) {
      auto parsed = anim_leading_number(Sample.value);
      if (not parsed) return false;
      offset = *parsed;
   }
   else offset = Sample.anim->get_dimension(vector, 0);

   auto m = group_offset_matrix(vector, true);
   if (not m) return false;
   if (strhash(Attr.name) IS SVF_x) m->TranslateX = offset;
   else m->TranslateY = offset;
   vec::FlushMatrix(m);
   return true;
}

static bool read_group_offset(extSVG *, Object *Target, const AnimTarget &, const AnimAttrDesc &Attr,
   std::string &Out) noexcept
{
   if (Target->classID() != CLASSID::VECTORGROUP) return false;
   auto m = group_offset_matrix((objVector &)*Target, false);
   if (not m) return false;
   Out = animation_number(strhash(Attr.name) IS SVF_x ? m->TranslateX : m->TranslateY);
   return true;
}

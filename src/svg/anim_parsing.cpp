
static ERR parse_spline(APTR Path, int Index, int Command, double X, double Y, anim_base::SPLINE_POINTS &Meta)
{
   Meta.emplace_back(kt::POINT<float> { float(X), float(Y) }, 0);

   if (Meta.size() > 1) {
      Meta[Meta.size()-2].angle = std::atan2(Meta.back().point.y - Meta[Meta.size()-2].point.y, Meta.back().point.x - Meta[Meta.size()-2].point.x);
      Meta[Meta.size()-2].cos_angle = std::cos(Meta[Meta.size()-2].angle);
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static std::optional<double> parse_timing_offset(std::string_view Value)
{
   Value = trim_ws(Value);
   if (Value.empty()) return 0.0;
   if ((Value.front() != '+') and (Value.front() != '-')) return std::nullopt;
   const bool negative = Value.front() IS '-';
   Value = trim_ws(Value.substr(1));
   if (Value.empty() or (Value.front() IS '-')) return std::nullopt;
   double number;
   const auto [end, error] = std::from_chars(Value.data(), Value.data() + Value.size(), number);
   if (error != std::errc() or not std::isfinite(number)) return std::nullopt;
   const auto unit = Value.substr(end - Value.data());
   if (unit.starts_with(':')) {
      if (auto offset = read_clock_tail(unit.substr(1), number); offset and std::isfinite(*offset)) {
         return negative ? -*offset : *offset;
      }
   }
   else if (unit.empty() or (unit IS "s") or (unit IS "ms") or (unit IS "min") or (unit IS "h")) {
      const auto offset = read_time(Value) * (negative ? -1 : 1);
      if (std::isfinite(offset)) return offset;
   }
   return std::nullopt;
}

//********************************************************************************************************************

static std::optional<anim_timeline::event_ref> parse_timing_event(std::string_view Value)
{
   for (auto prefix : { std::string_view("accessKey("), std::string_view("access-key(") }) {
      if (not Value.starts_with(prefix)) continue;
      auto key = Value.substr(prefix.size());
      int length;
      const auto code = UTF8ReadValue(key, &length);
      if (not code or (key.size() <= size_t(length)) or (key[length] != ')')) return std::nullopt;
      if (auto offset = parse_timing_offset(key.substr(length + 1))) {
         return anim_timeline::event_ref { ANIM_EVENT::ACCESS_KEY, {}, code, *offset };
      }
      return std::nullopt;
   }

   for (const auto &[name, kind] : {
      std::pair(std::string_view("click"), ANIM_EVENT::CLICK),
      { "mousedown", ANIM_EVENT::MOUSE_DOWN }, { "mouseup", ANIM_EVENT::MOUSE_UP },
      { "mouseover", ANIM_EVENT::MOUSE_OVER }, { "mouseout", ANIM_EVENT::MOUSE_OUT } }) {
      const auto position = Value.rfind(name);
      if (position IS std::string_view::npos) continue;
      if (position and ((position IS 1) or (Value[position-1] != '.'))) continue;
      if (auto offset = parse_timing_offset(Value.substr(position + name.size()))) {
         auto id = position ? Value.substr(0, position-1) : std::string_view();
         return anim_timeline::event_ref { kind, std::string(id), 0, *offset };
      }
   }
   return std::nullopt;
}

//********************************************************************************************************************

static double parse_timing_instance(anim_base &Anim, std::string_view Value, bool Begin)
{
   while (!Value.empty() and (Value.front() <= 0x20)) Value.remove_prefix(1);
   while (!Value.empty() and (Value.back() <= 0x20)) Value.remove_suffix(1);

   const double indefinite = std::numeric_limits<double>::infinity();
   if (Value.empty()) return indefinite;
   if (Value IS "indefinite") {
      if (not Begin) Anim.open_end = true;
      return indefinite;
   }

   if (auto event = parse_timing_event(Value)) {
      (Begin ? Anim.begin_events : Anim.end_events).push_back(std::move(*event));
      if (not Begin) Anim.open_end = true;
      return indefinite;
   }

   auto position = Value.rfind(".begin");
   const auto end_position = Value.rfind(".end");
   const bool end = (end_position != std::string_view::npos) and
      ((position IS std::string_view::npos) or (end_position > position));

   if (end) position = end_position;

   auto suffix = position + (end ? 4 : 6);
   int repeat = 0;
   const auto at = Value.rfind(".repeat(");
   if (at != std::string_view::npos and (position IS std::string_view::npos or at > position)) {
      position = at;
      const char *last = Value.data() + Value.size();
      auto [ptr, error] = std::from_chars(Value.data() + at + 8, last, repeat);
      if (error != std::errc() or repeat < 1 or ptr IS last or *ptr != ')') return indefinite;
      suffix = ptr + 1 - Value.data();
   }

   if (position != std::string_view::npos) {
      auto offset = parse_timing_offset(Value.substr(suffix));
      if (not offset) return indefinite;
      auto &refs = Begin ? Anim.begin_refs : Anim.end_refs;
      refs.push_back({ std::string(Value.substr(0, position)), *offset, end, repeat });
      if (repeat and not Begin) Anim.open_end = true;
      return indefinite;
   }

   if ((Value.front() >= '0' and Value.front() <= '9') or
      (Value.front() IS '.') or (Value.front() IS '-') or (Value.front() IS '+')) {
      if (Value.front() IS '+') Value.remove_prefix(1);
      return read_time(Value);
   }

   if (not Begin) Anim.open_end = true;
   return indefinite;
}

//********************************************************************************************************************
static const std::string * animation_href(const XTag &Tag)
{
   const auto attribs = Tag.Attribs | std::views::drop(1) | std::views::reverse;
   const auto href = std::ranges::find_if(attribs, [](const XMLAttrib &Attrib) {
      return (Attrib.Name IS "href") or (Attrib.Name IS "xlink:href");
   });
   return href IS attribs.end() ? nullptr : &href->Value;
}

//********************************************************************************************************************
// An explicit target may be declared later in the document or skipped by conditional processing.

static void set_animation_target(anim_base &Anim, const XTag &Tag, XTag **TargetTag = nullptr)
{
   auto href = animation_href(Tag);
   if (not href) return;

   const auto ref = uri_name(*href);
   if (TargetTag) {
      if (auto tag = find_href_tag(Anim.svg, ref)) *TargetTag = tag;
   }
   Anim.target_vector = 0;
   Anim.target_ref = ref;
}

//********************************************************************************************************************
// Set common animation properties.

static ERR set_anim_property(anim_base &Anim, const XTag &Tag, uint32_t Hash, const std::string_view Value)
{
   switch (Hash) {
      case SVF_id:
         Anim.id = Value;
         break;

      case SVF_attributeName: // Name of the target attribute affected by the From and To values.
         Anim.target_attrib = Value;
         break;

      case SVF_attributeType: // Namespace of the target attribute: XML, CSS, auto
         if ("XML" IS Value) Anim.attrib_type = ATT::XML;
         else if ("CSS" IS Value) Anim.attrib_type = ATT::CSS;
         else if ("auto" IS Value) Anim.attrib_type = ATT::AUTO;
         break;

      case SVF_fill: // freeze, remove
         if ("freeze" IS Value) Anim.freeze = true; // Keep the last frame after the duration ends.
         else if ("remove" IS Value) Anim.freeze = false; // The default: remove the effect when the duration ends.
         break;

      case SVF_additive: // replace, sum
         if ("replace" IS Value) Anim.additive = ADD::REPLACE; // The animation values replace the underlying values of the target vector's attributes.
         else if ("sum" IS Value) Anim.additive = ADD::SUM; // The animation adds to the underlying values of the target vector.
         break;

      case SVF_accumulate:
         if ("none" IS Value) Anim.accumulate = false; // Repeat iterations are not cumulative.  This is the default.
         else if ("sum" IS Value) Anim.accumulate = true; // Each repeated iteration builds on the last value of the previous iteration.
         break;

      case SVF_from: // The starting value of the animation.
         Anim.from = Value;
         break;

      // It is not legal to specify both 'by' and 'to' attributes - if both are specified, only the to attribute will
      // be used (the by will be ignored).

      case SVF_to: // Specifies the ending value of the animation.
         Anim.to = Value;
         break;

      case SVF_by: // Specifies a relative offset value for the animation.
         Anim.by = Value;
         break;

      case SVF_begin:
      case SVF_end: {
         const bool begin = Hash IS SVF_begin;
         auto &series = begin ? Anim.begin_series : Anim.end_series;
         series.clear();
         (begin ? Anim.begin_refs : Anim.end_refs).clear();
         (begin ? Anim.begin_events : Anim.end_events).clear();
         if (begin) Anim.begin_offset = std::numeric_limits<double>::infinity();
         else Anim.open_end = false;
         for (size_t start=0; start < Value.size(); ) {
            auto first = Value.find_first_not_of(" \t\r\n", start);
            auto end = Value.find(';', start);
            if ((first != std::string_view::npos) and (end != std::string_view::npos)) {
               const auto entry = Value.substr(first);
               if ((entry.starts_with("accessKey(;)")) or (entry.starts_with("access-key(;)"))) {
                  end = Value.find(';', end + 1);
               }
            }
            if (end IS std::string_view::npos) end = Value.size();
            const auto value = Value.substr(start, end - start);
            const double instance = parse_timing_instance(Anim, value, begin);
            if (std::isfinite(instance)) series.push_back(instance);
            start = end + 1;
         }
         break;
      }

      case SVF_dur: // 4s, 02:33, 12:10:53, 45min, 4ms, 12.93, 1h, 'media', 'indefinite'
         if ("media" IS Value) Anim.duration = -1; // Does not apply to animation
         else if ("indefinite" IS Value) Anim.duration = -1;
         else Anim.duration = read_time(Value);
         break;

      case SVF_min: // Specifies the minimum value of the active duration.
         if ("media" IS Value) Anim.min_duration = 0; // Does not apply to animation
         else Anim.min_duration = read_time(Value);
         break;

      case SVF_max: // Specifies the maximum value of the active duration.
         if (("media" IS Value) or ("indefinite" IS Value))
            Anim.max_duration = std::numeric_limits<double>::infinity(); // Does not apply to animation
         else Anim.max_duration = read_time(Value);
         break;

      case SVF_calcMode: // Specifies the interpolation mode for the animation.
         if ("discrete" IS Value)    Anim.calc_mode = CMODE::DISCRETE;
         else if ("linear" IS Value) Anim.calc_mode = CMODE::LINEAR;
         else if ("paced" IS Value)  Anim.calc_mode = CMODE::PACED;
         else if ("spline" IS Value) Anim.calc_mode = CMODE::SPLINE;
         break;

      case SVF_restart: // always, whenNotActive, never
         if ("always" IS Value) Anim.restart = RST::ALWAYS;
         else if ("whenNotActive" IS Value) Anim.restart = RST::WHEN_NOT_ACTIVE;
         else if ("never" IS Value) Anim.restart = RST::NEVER;
         break;

      case SVF_repeatDur: // Specifies the total duration for repeat.
         if ("indefinite" IS Value) Anim.repeat_duration = -1;
         else Anim.repeat_duration = read_time(Value);
         break;

      case SVF_repeatCount: // Specifies the number of iterations of the animation function.  Number, 'indefinite'
         if ("indefinite" IS Value) Anim.repeat_count = -1;
         else Anim.repeat_count = std::max(0.0, svtonum<double>(Value));
         break;

      // Similar to 'from' and 'to', this is a series of values that are interpolated over the time line.
      // If a list of values is specified, any from, to and by attribute values are ignored.

      case SVF_values: {
         Anim.values.clear();
         int s, v = 0;
         while (v < std::ssize(Value)) {
            while ((v < std::ssize(Value)) and (Value[v] <= 0x20)) v++;
            for (s=v; (s < std::ssize(Value)) and (Value[s] != ';'); s++);
            int end = s;
            while ((end > v) and (Value[end-1] <= 0x20)) end--;
            if (end > v) Anim.values.push_back(std::string(Value.substr(v, end-v)));
            v = s;
            if ((v < std::ssize(Value)) and (Value[v] IS ';')) v++;
         }
         break;
      }

      // Takes a semicolon-separated list of floating point values between 0 and 1 and indicates how far along
      // the motion path the object shall move at the moment in time specified by corresponding 'keyTimes'
      // value. Distance calculations use the user agent's distance along the path algorithm. Each progress
      // value in the list corresponds to a value in the 'keyTimes' attribute list.

      case SVF_keyPoints: {
         Anim.key_points.clear();
         int s, v = 0;
         while (v < std::ssize(Value)) {
            while (v < std::ssize(Value) and (Value[v] <= 0x20)) v++;
            for (s=v; s < std::ssize(Value) and (Value[s] != ';'); s++);
            std::string_view val = Value.substr(v, s-v);
            double fv = 0;
            auto [ ptr, error ] = std::from_chars(val.data(), val.data() + val.size(), fv);
            if ((error IS std::errc()) and (ptr IS val.data() + val.size())) {
               fv = std::clamp(fv, 0.0, 1.0);
               Anim.key_points.push_back(fv);
            }
            v = s;
            if ((v < std::ssize(Value)) and (Value[v] IS ';')) v++;
         }
         break;
      }

      // A semicolon-separated list of time values used to control the pacing of the animation. Each time in the
      // list corresponds to a value in the 'values' attribute list, and defines when the value is used in the
      // animation function. Each time value in the 'keyTimes' list is specified as a floating point value between
      // 0 and 1 (inclusive), representing a proportional offset into the simple duration of the animation
      // element.
      //
      // For animations specified with a 'values' list, the 'keyTimes' attribute if specified must have exactly as
      // many values as there are in the 'values' attribute. For from/to/by animations, the 'keyTimes' attribute
      // if specified must have two values.
      //
      // Each successive time value must be greater than or equal to the preceding time value.

      case SVF_keyTimes: {
         Anim.timing.clear();
         int s, v = 0;
         double last_val = 0.0;
         while (v < std::ssize(Value)) {
            while (v < std::ssize(Value) and (Value[v] <= 0x20)) v++;
            for (s=v; s < std::ssize(Value) and (Value[s] != ';'); s++);
            std::string_view val = Value.substr(v, s-v);
            if (auto value = kt::font_traits::parse_number(val)) {
               last_val = std::clamp(*value, last_val, 1.0);
               Anim.timing.push_back(last_val);
            }
            v = s;
            if ((v < std::ssize(Value)) and (Value[v] IS ';')) v++;
         }
         break;
      }

      // A set of Bezier control points associated with the 'keyTimes' list, defining a cubic Bezier function
      // that controls interval pacing. The attribute value is a semicolon-separated list of control point
      // descriptions. Each control point description is a set of four values: x1 y1 x2 y2, describing the
      // Bezier control points for one time segment. Note: SMIL allows these values to be separated either by
      // commas with optional whitespace, or by whitespace alone. The 'keyTimes' values that define the
      // associated segment are the Bezier "anchor points", and the 'keySplines' values are the control points.
      // Thus, there must be one fewer sets of control points than there are 'keyTimes'.
      //
      // The values must all be in the range 0 to 1.
      // This attribute is ignored unless the 'calcMode' is set to 'spline'.
      // Parsing errors must be propagated.

      case SVF_keySplines: {
         Anim.splines.clear();
         Anim.spline_paths.clear();
         int s, v = 0;
         while (v < std::ssize(Value)) {
            while (v < std::ssize(Value) and (Value[v] <= 0x20)) v++;
            for (s=v; s < std::ssize(Value) and (Value[s] != ';'); s++);
            auto quad = std::string_view(Value.substr(v, s-v));

            POINT<double> a(-1, -1), b(-1, -1);
            const auto tail = read_numseq(quad, { &a.x, &a.y, &b.x, &b.y });
            const auto valid = [](double Number) { return (Number >= 0.0) and (Number <= 1.0); };
            if ((not kt::font_traits::trim(tail).empty()) or
                (not valid(a.x)) or (not valid(a.y)) or (not valid(b.x)) or (not valid(b.y))) {
               return ERR::InvalidValue;
            }
            Anim.splines.push_back(std::make_pair(a, b));

            v = s;
            if ((v < std::ssize(Value)) and (Value[v] IS ';')) v++;
         }

         // Convert the splines into bezier paths and generate a point-based path in advance.

         for (auto &sp : Anim.splines) {
            APTR path;
            if (vec::GeneratePath("", &path) IS ERR::Okay) {
               anim_base::SPLINE_POINTS lookup;
               vec::MoveTo(path, 0, 0);
               vec::Curve4(path, sp.first.x, sp.first.y, sp.second.x, sp.second.y, 1.0, 1.0);
               auto func = C_FUNCTION(parse_spline, &lookup);
               auto error = vec::TracePath(path, &func, 512.0);
               FreeResource(path);
               if (error IS ERR::Okay) Anim.spline_paths.emplace_back(std::move(lookup));
            }
         }
         break;
      }

      case SVF_externalResourcesRequired:
         // Deprecated
         break;
   }

   return ERR::Okay;
}


//********************************************************************************************************************

static void set_animated_font_style(objVectorText &Text, std::string_view Value)
{
   std::string descriptors;
   if (not font_descriptors(SVF_font_style, Value, descriptors)) return;
   // Replace both slope descriptors while leaving independently animated weight, face and size intact.
   if (descriptors.empty()) Text.setMergeStyle("italic=no;slant=0");
   else if (descriptors.starts_with("italic=")) Text.setMergeStyle(descriptors + ";slant=0");
   else Text.setMergeStyle("italic=no;" + descriptors);
}

//********************************************************************************************************************
// Return the font size of a text target in pixels, or the CSS default.

static double anim_font_size(Object &Target) noexcept
{
   if (Target.classID() IS CLASSID::VECTORTEXT) {
      std::string_view size;
      if (((objVectorText &)Target).getFontSize(size) IS ERR::Okay) {
         const double pixels = svtonum<double>(size);
         if (pixels > 0) return pixels;
      }
   }
   return 16.0;
}

//********************************************************************************************************************
// Parse the entire frame before accepting any component. Lengths use the same units as static SVG lists.

static bool parse_animation_list(std::string_view Value, uint32_t Attribute, std::vector<double> &Result,
   objVectorText *Text, double RootSize, text_position_metrics *Metrics = nullptr, double FontSize = 0)
{
   if (Text) {
      const double font_size = (FontSize > 0) ? FontSize : anim_font_size(*Text);
      return read_text_positions(*Text, Attribute, Value, font_size, RootSize, Result, Metrics);
   }
   if (Attribute IS SVF_matrix) {
      std::array<double, 6> matrix;
      if (read_transform_numbers(Value, matrix) != std::ssize(matrix)) return false;
      Result.assign(matrix.begin(), matrix.end());
      return true;
   }
   Result.clear();
   Value = kt::font_traits::trim(Value);
   if ((Attribute IS SVF_stroke_dasharray) and (Value IS "none")) return true;
   while (not Value.empty()) {
      if (Value.front() IS '+') Value.remove_prefix(1);
      double value;
      if ((Attribute IS SVF_points) or (Attribute IS SVF_viewBox)) {
         const auto [end, error] = std::from_chars(Value.data(), Value.data() + Value.size(), value);
         if (error != std::errc()) return false;
         Value.remove_prefix(end - Value.data());
      }
      else {
         value = read_unit(Value);
         if (value IS DBL_MIN) return false;
      }
      if (not std::isfinite(value)) return false;
      Result.push_back(value);
      if (Value.empty()) break;
      if ((Value.front() != ',') and (Value.front() > 0x20)) return false;
      Value = kt::font_traits::trim(Value);
      if (Value.starts_with(',')) {
         Value.remove_prefix(1);
         Value = kt::font_traits::trim(Value);
         if (Value.empty()) return false;
      }
   }
   if (Attribute IS SVF_viewBox) return (Result.size() IS 4) and (Result[2] > 0) and (Result[3] > 0);
   if (Attribute IS SVF_points) return (Result.size() >= 4) and ((Result.size() % 2) IS 0);
   if (Attribute IS SVF_stroke_dasharray and std::ranges::any_of(Result, [](double V) { return V < 0; })) return false;
   return not Result.empty();
}

//********************************************************************************************************************

bool anim_value::prepare_list(uint32_t Attribute, objVectorText *Text)
{
   double font_size = 0;
   if (list_prepared) {
      const bool resized = Text and list_metrics.extent and
         (text_position_extent(Text->Owner, horizontal_text_position(Attribute)) != *list_metrics.extent);
      bool font_changed = false;
      if (Text and list_metrics.font_size) {
         font_size = anim_font_size(*Text);
         font_changed = font_size != *list_metrics.font_size;
      }
      if (not resized and not font_changed) return not list_frames.empty();
      list_frames.clear();
      list_distances.clear();
   }
   list_prepared = true;
   list_metrics = {};
   if (Text and (font_size <= 0)) font_size = anim_font_size(*Text);
   std::vector<number_list> frames;
   auto append = [&](const std::string &Value) {
      return parse_animation_list(Value, Attribute, frames.emplace_back(), Text, root_font_size, &list_metrics,
         font_size);
   };
   if (not values.empty()) {
      for (const auto &value : values) {
         if (not append(value)) return false;
      }
   }
   else {
      if ((not from.empty()) and (not append(from))) return false;
      if (not append(to.empty() ? by : to)) return false;
   }

   double distance = 0;
   if (calc_mode IS CMODE::PACED) list_distances.push_back(0);
   for (size_t i=1; i < frames.size(); i++) {
      const auto &a = frames[i-1];
      auto &b = frames[i];
      if ((a.size() != b.size()) and ((calc_mode != CMODE::DISCRETE) or (values.empty() and to.empty()))) {
         return false;
      }
      if (values.empty() and to.empty()) {
         for (size_t j=0; j < b.size(); j++) b[j] += a[j];
      }
      if (calc_mode IS CMODE::PACED) {
         if (Attribute IS SVF_points) {
            for (size_t j=0; j < b.size(); j+=2) distance += std::hypot(b[j]-a[j], b[j+1]-a[j+1]);
         }
         else for (size_t j=0; j < b.size(); j++) distance += std::abs(b[j]-a[j]);
         list_distances.push_back(distance);
      }
   }
   list_frames = std::move(frames);
   return true;
}

//********************************************************************************************************************

bool anim_value::sample_list(uint32_t Attribute, number_list &Result, objVectorText *Text)
{
   if (not prepare_list(Attribute, Text)) return false;
   const auto count = list_frames.size();
   const auto &last = list_frames.back();
   if (non_interpolating) {
      Result = last;
      return true;
   }

   const bool underlying_start = values.empty() and from.empty();
   number_list base;
   if (underlying_start or (additive IS ADD::SUM)) {
      if ((Attribute != SVF_stroke_dasharray) or not target_attrib_orig.empty()) {
         if (not parse_animation_list(target_attrib_orig, Attribute, base, Text, root_font_size)) return false;
      }
      // The vector getter duplicates odd-length dash patterns for the stroke renderer.
      if ((Attribute IS SVF_stroke_dasharray) and (last.size() % 2) and (base.size() IS 2 * last.size()) and
          std::equal(base.begin(), base.begin() + last.size(), base.begin() + last.size())) base.resize(last.size());
      if ((calc_mode != CMODE::DISCRETE) and (base.size() != last.size())) return false;
   }

   double progress = seek;
   size_t index = 0;
   if (calc_mode IS CMODE::DISCRETE) {
      const bool by_only = underlying_start and to.empty();
      const bool start = underlying_start and (discrete_index(2) IS 0);
      Result = start ? base : list_frames[discrete_index(count)];
      if ((by_only and not start) or ((additive IS ADD::SUM) and not underlying_start)) {
         if (Result.size() != base.size()) return false;
         for (size_t j=0; j < Result.size(); j++) Result[j] += base[j];
      }
      if (accumulate and repeat_index and (not underlying_start or by_only)) {
         if (Result.size() != last.size()) return false;
         for (size_t j=0; j < Result.size(); j++) Result[j] += repeat_index * last[j];
      }
      return std::ranges::all_of(Result, [](double V) { return std::isfinite(V); });
   }
   if (count > 1) {
      if (calc_mode IS CMODE::PACED) {
         const auto position = seek * list_distances.back();
         while ((index+2 < count) and (position >= list_distances[index+1])) index++;
         progress = interval_seek(position, list_distances[index], list_distances[index+1]);
      }
      else index = value_interval(count, progress);
   }
   if (calc_mode IS CMODE::SPLINE) {
      if (index >= spline_paths.size()) return false;
      progress = spline_seek(spline_paths[index], progress);
   }

   const auto &a = underlying_start ? base : list_frames[index];
   const bool hold = index+1 IS count;
   const auto &b = hold ? list_frames[index] : list_frames[index+1];
   Result.resize(a.size());
   for (size_t j=0; j < a.size(); j++) {
      double end = b[j];
      if (underlying_start and to.empty()) end += base[j];
      double value = std::lerp(a[j], end, progress);
      if (accumulate and (not underlying_start or to.empty())) value += repeat_index * last[j];
      if ((additive IS ADD::SUM) and (not underlying_start)) value += base[j];
      if (not std::isfinite(value)) return false;
      Result[j] = value;
   }
   return true;
}

//********************************************************************************************************************
// A grouped feImage has one authored animation target.  Apply the same sample, including restoration of
// the base value, to each of the additional producers.

static bool apply_animation_sample(extSVG *SVG, Object *Target, const AnimTarget &Loc, const AnimAttrDesc &Attr,
   const AnimSample &Sample)
{
   if (not apply_generated_attr(SVG, Target, Loc, Attr, Sample)) return false;
   if (Target->classID() IS CLASSID::IMAGEFX) {
      if (auto it = SVG->ImageOutputs.find(Target->UID); it != SVG->ImageOutputs.end()) {
         for (auto id : it->second) {
            kt::ScopedObjectLock<Object> output(id, 1000);
            if (output.granted()) apply_generated_attr(SVG, *output, Loc, Attr, Sample);
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Apply the animation's current sample to one attribute of a target.  Tag is the target's own element.

bool anim_value::set_value(Object &Target, const AnimAttrDesc &Attr, const AnimTarget &Loc)
{
   const AnimSample sample { this, { } };
   return apply_animation_sample(svg, &Target, Loc, Attr, sample);
}

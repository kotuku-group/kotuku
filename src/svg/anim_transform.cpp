
void anim_transform::perform()
{
   // Keyframe components: translate (x, y), scale (x, y), rotate (angle, cx, cy), skewX and skewY (angle)
   using FRAME = std::array<double, 3>;

   if (type IS AT::NIL) return;

   kt::ScopedObjectLock<objVector> vector(target_vector, 1000);
   if (not vector.granted()) return;

   auto read = [this](std::string_view Value) {
      FRAME frame {};
      switch (type) {
         case AT::TRANSLATE: read_numseq(Value, { &frame[0], &frame[1] }); break;
         case AT::ROTATE:    read_numseq(Value, { &frame[0], &frame[1], &frame[2] }); break;
         case AT::SCALE:
            frame[1] = std::numeric_limits<double>::quiet_NaN();
            read_numseq(Value, { &frame[0], &frame[1] });
            if (std::isnan(frame[1])) frame[1] = frame[0];
            break;
         default: read_numseq(Value, { &frame[0] }); break;
      }
      return frame;
   };

   vec::ResetMatrix(&matrix);

   FRAME t_from {}, t_to {};
   double seek_to = seek;
   bool defined = true;

   if (not values.empty()) {
      auto distance = [&](size_t A, size_t B) {
         const auto a = read(values[A]), b = read(values[B]);
         if ((type IS AT::TRANSLATE) or (type IS AT::SCALE)) return std::hypot(b[0] - a[0], b[1] - a[1]);
         return std::abs(b[0] - a[0]); // Rotation is paced by its angle alone
      };

      size_t first, second;
      select_values(distance, first, second, seek_to, true);
      t_from = read(values[first]);
      t_to   = read(values[second]);
   }
   else if (not from.empty()) {
      t_from = read(from);
      if (not to.empty()) t_to = read(to);
      else if (not by.empty()) {
         t_to = read(by);
         for (size_t i=0; i < t_to.size(); i++) t_to[i] += t_from[i];
      }
      else defined = false;
   }
   else if (to.empty() and not by.empty()) { // Placeholder; not correctly implemented
      t_to = read(by);
      if (type != AT::SCALE) t_from = t_to;
   }
   else defined = false; // SVG prohibits the use of a single 'to' value for transforms.

   if (defined) {
      if (values.empty()) seek_to = range_progress();

      // Each completed iteration contributes its final value.  Rotation accumulates the angle but not the pivot.
      const FRAME repeat_offset = (accumulate and (repeat_index > 0)) ?
         (values.empty() ? t_to : read(values.back())) : FRAME {};
      const size_t accumulated = (type IS AT::ROTATE) ? 1 : 2;

      FRAME frame;
      for (size_t i=0; i < frame.size(); i++) {
         frame[i] = t_from[i] + ((t_to[i] - t_from[i]) * seek_to);
         if (i < accumulated) frame[i] += repeat_offset[i] * repeat_index;
      }

      switch (type) {
         case AT::TRANSLATE:
            matrix.TranslateX = frame[0];
            matrix.TranslateY = frame[1];
            break;

         case AT::SCALE:
            matrix.ScaleX     *= frame[0];
            matrix.ShearX     *= frame[0];
            matrix.TranslateX *= frame[0];
            matrix.ShearY     *= frame[1];
            matrix.ScaleY     *= frame[1];
            matrix.TranslateY *= frame[1];
            break;

         case AT::ROTATE: vec::Rotate(&matrix, frame[0], frame[1], frame[2]); break;
         case AT::SKEW_X: matrix.ShearX = tan(frame[0] * DEG2RAD); break;
         case AT::SKEW_Y: matrix.ShearY = tan(frame[0] * DEG2RAD); break;
         default: break;
      }
   }

   svg->Animatrix[target_vector].transforms.push_back(this);
}

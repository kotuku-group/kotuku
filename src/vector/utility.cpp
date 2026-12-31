static bool read_transform_number(std::string_view &Value, double &Result);

//********************************************************************************************************************

CSTRING get_name(OBJECTPTR Vector)
{
   if (!Vector) return "nullptr";

   switch(Vector->classID()) {
      case CLASSID::VECTORCLIP:      return "Clip";
      case CLASSID::VECTORRECTANGLE: return "Rectangle";
      case CLASSID::VECTORELLIPSE:   return "Ellipse";
      case CLASSID::VECTORPATH:      return "Path";
      case CLASSID::VECTORPOLYGON:   return "Polygon";
      case CLASSID::VECTORTEXT:      return "Text";
      case CLASSID::VECTORFILTER:    return "Filter";
      case CLASSID::VECTORGROUP:     return "Group";
      case CLASSID::VECTORVIEWPORT:  return "Viewport";
      case CLASSID::VECTORWAVE:      return "Wave";
      default: break;
   }

   switch(Vector->baseClassID()) {
      case CLASSID::VECTORCOLOUR:    return "Colour";
      case CLASSID::VECTORFILTER:    return "Filter";
      case CLASSID::VECTORPATTERN:   return "Pattern";
      case CLASSID::VECTOR:          return "Vector";
      case CLASSID::VECTORSCENE:     return "Scene";
      default: break;
   }

   if (Vector->baseClassID() IS CLASSID::GRADIENT) return "Gradient";

   return "Unknown";
}

//********************************************************************************************************************
// Read a string-based series of vector commands and add them to Path.
//
// SVG position on error handling: Unrecognized contents within a path data stream (i.e., contents that are not part
// of the path data grammar) is an error.  The general rule for error handling in path data is that the SVG user agent
// shall render a ‘path’ element up to (but not including) the path command containing the first error in the path
// data specification. This will provide a visual clue to the user or developer about where the error might be in the
// path data specification.

ERR read_path(std::vector<PathCommand> &Path, std::string_view Value, bool EdgeOffsets)
{
   kt::Log log(__FUNCTION__);

   if ((not EdgeOffsets) and (Value.find('~') != std::string_view::npos)) return ERR::InvalidValue;

   PathCommand path = {};

   // Keep operand roles separate from values: arc radii share X2/Y2 storage with curve controls.

   // SVG arc flags are single characters, so they need no separator from the operand that follows them.  For
   // example 'A1 1 0 0020 10' has the flags 0 and 0 and the end point 20,10.

   constexpr int ARC_LARGE_FLAG = 3; // Operand positions of the arc flags
   constexpr int ARC_SWEEP_FLAG = 4;

   auto read_operands = [&](std::initializer_list<double *> Operands, bool Absolute, bool Arc = false) {
      int index = -1;
      for (auto operand : Operands) {
         index++;
         while ((not Value.empty()) and ((Value.front() <= 0x20) or (Value.front() IS ','))) {
            Value.remove_prefix(1);
         }

         if (Arc and ((index IS ARC_LARGE_FLAG) or (index IS ARC_SWEEP_FLAG))) {
            if (Value.empty()) *operand = 0; // Retain the legacy zero-fill policy for missing operands
            else if ((Value.front() IS '0') or (Value.front() IS '1')) {
               *operand = Value.front() - '0';
               Value.remove_prefix(1);
            }
            else return ERR::InvalidValue;
            continue;
         }

         const bool offset = Value.starts_with('~');
         PCO mode = PCO::NIL;

         if (operand IS &path.X) mode = PCO::X_OFFSET;
         else if (operand IS &path.Y) mode = PCO::Y_OFFSET;
         else if (not Arc) {
            if (operand IS &path.X2) mode = PCO::X2_OFFSET;
            else if (operand IS &path.Y2) mode = PCO::Y2_OFFSET;
            else if (operand IS &path.X3) mode = PCO::X3_OFFSET;
            else if (operand IS &path.Y3) mode = PCO::Y3_OFFSET;
         }

         if (offset) {
            if ((not EdgeOffsets) or (not Absolute) or (mode IS PCO::NIL)) return ERR::InvalidValue;
            Value.remove_prefix(1);
            if (Value.empty()) return ERR::Syntax;
         }

         double result = 0;

         if (offset) {
            CSTRING start = Value.data();
            CSTRING number = start;
            if (*number IS '+') {
               ++number;
               if ((number IS start + Value.size()) or (*number IS '-') or (*number IS '+')) return ERR::Syntax;
            }

            auto [next, error] = std::from_chars(number, start + Value.size(), result);
            if (error IS std::errc::result_out_of_range) return ERR::InvalidValue;
            if (error != std::errc()) return ERR::Syntax;
            Value.remove_prefix(next - start);
         }
         else if (not read_transform_number(Value, result)) {
            // Retain the legacy zero-fill policy for ordinary SVG operands.  Offset commands must be complete.
            if (path.Options != PCO::NIL) return ERR::Syntax;
            result = 0;
         }

         if (not std::isfinite(result)) return ERR::InvalidValue;

         if (offset and (not Value.empty())) {
            const auto next = Value.front();
            if ((next > 0x20) and (next != ',') and (next != '~') and (next != '+') and (next != '-') and
                (next != '.') and (not std::isdigit(uint8_t(next))) and
                (std::string_view("MLHVQTCSAZmlhvqtcsaz").find(next) IS std::string_view::npos)) {
               return ERR::Syntax;
            }
         }

         *operand = result;
         if (offset) path.Options |= mode;
      }

      return ERR::Okay;
   };

   uint8_t cmd = 0;
   while (not Value.empty()) {
      const auto before = Value.size();
      const auto current = Value.front();
      const bool use_previous_cmd = std::isdigit((uint8_t)current) or (current IS '-') or (current IS '+') or
         (current IS '.') or (current IS '~');

      if (std::isalpha((uint8_t)current)) {
         cmd = current;
         Value.remove_prefix(1);
      }
      else if ((current <= 0x20) or (current IS ',')) {
         Value.remove_prefix(1);
         continue;
      }
      else if (not use_previous_cmd) break;

      path = {};
      ERR error = ERR::Okay;
      const bool absolute = std::isupper(cmd);
      switch (cmd) {
         case 'M': case 'm': // MoveTo
            error = read_operands({ &path.X, &path.Y }, absolute);
            if (cmd IS 'M') {
               path.Type = PE::Move;
               cmd = 'L'; // Uninterrupted move pairs become line-to commands under SVG rules.
            }
            else {
               path.Type = PE::MoveRel;
               cmd = 'l';
            }
            break;

         case 'L': case 'l': // LineTo
            error = read_operands({ &path.X, &path.Y }, absolute);
            if (cmd IS 'L') path.Type = PE::Line;
            else path.Type = PE::LineRel;
            break;

         case 'V': case 'v': // Vertical LineTo
            path.X = 0; // Needs to be zero to satisfy any curve instructions that might follow
            error = read_operands({ &path.Y }, absolute);
            if (cmd IS 'V') path.Type = PE::VLine;
            else path.Type = PE::VLineRel;
            break;

         case 'H': case 'h': // Horizontal LineTo
            path.Y = 0; // Needs to be zero to satisfy any curve instructions that might follow
            error = read_operands({ &path.X }, absolute);
            if (cmd IS 'H') path.Type = PE::HLine;
            else path.Type = PE::HLineRel;
            break;

         case 'Q': case 'q': // Quadratic Curve To
            error = read_operands({ &path.X2, &path.Y2, &path.X, &path.Y }, absolute);
            if (cmd IS 'Q') path.Type = PE::QuadCurve;
            else path.Type = PE::QuadCurveRel;
            break;

         case 'T': case 't': // Quadratic Smooth Curve To
            error = read_operands({ &path.X, &path.Y }, absolute);
            if (cmd IS 'T') path.Type = PE::QuadSmooth;
            else path.Type = PE::QuadSmoothRel;
            break;

         case 'C': case 'c': // Curve To
            error = read_operands({ &path.X2, &path.Y2, &path.X3, &path.Y3, &path.X, &path.Y }, absolute);
            if (cmd IS 'C') path.Type = PE::Curve;
            else path.Type = PE::CurveRel;
            break;

         case 'S': case 's': // Smooth Curve To
            error = read_operands({ &path.X2, &path.Y2, &path.X, &path.Y }, absolute);
            if (cmd IS 'S') path.Type = PE::Smooth;
            else path.Type = PE::SmoothRel;
            break;

         case 'A': case 'a': { // Arc
            double largearc = 0, sweep = 0;
            error = read_operands({ &path.X2, &path.Y2, &path.Angle, &largearc, &sweep, &path.X, &path.Y },
               absolute, true);

            if (error != ERR::Okay) return error;
            if ((largearc != 1) and (largearc != 0)) return ERR::InvalidValue;
            if ((sweep != 1) and (sweep != 0)) return ERR::InvalidValue;

            if (largearc) path.Options |= PCO::LARGE_ARC;
            if (sweep) path.Options |= PCO::SWEEP;

            if (cmd IS 'A') path.Type = PE::Arc;
            else path.Type = PE::ArcRel;

            break;
         }

         // W3C: When a subpath ends in a "closepath," it differs in behaviour from what happens when "manually" closing
         // a subpath via a "lineto" command in how ‘stroke-linejoin’ and ‘stroke-linecap’ are implemented. With
         // "closepath", the end of the final segment of the subpath is "joined" with the start of the initial segment
         // of the subpath using the current value of ‘stroke-linejoin’. If you instead "manually" close the subpath
         // via a "lineto" command, the start of the first segment and the end of the last segment are not joined but
         // instead are each capped using the current value of ‘stroke-linecap’. At the end of the command, the new
         // current point is set to the initial point of the current subpath.

         case 'Z': case 'z': { // Close Path
            path.Type = PE::ClosePath;
            cmd = 0; // Close has no operands and cannot be repeated implicitly.
            break;
         }

         default: {
            log.warning("Invalid path command '%c'", cmd ? cmd : current);
            return ERR::InvalidValue;
         }
      }

      if (error != ERR::Okay) return error;

      if (path.Options != PCO::NIL) {
         auto remaining = Value;
         while ((not remaining.empty()) and ((remaining.front() <= 0x20) or (remaining.front() IS ','))) {
            remaining.remove_prefix(1);
         }

         if (not remaining.empty()) {
            const auto next = remaining.front();
            if ((next != '~') and (next != '+') and (next != '-') and (next != '.') and
                (not std::isdigit(uint8_t(next))) and
                (std::string_view("MLHVQTCSAZmlhvqtcsaz").find(next) IS std::string_view::npos)) return ERR::Syntax;
         }
      }

      // Implicit repeats with malformed operands can consume no input. Detect those independently
      // of the VectorPath command limit so large compound fills keep their winding and holes.
      if (Value.size() IS before) {
         Path.clear();
         return ERR::Syntax;
      }
      if (Path.size() >= 1000000) {
         Path.clear();
         return log.warning(ERR::BufferOverflow);
      }

      Path.push_back(path);
   }

   if ((Path.size() IS 1) and ((Path.front().Type IS PE::Move) or (Path.front().Type IS PE::MoveRel))) {
      return ERR::Okay;
   }
   return (Path.size() >= 2) ? ERR::Okay : ERR::InvalidData;
}

//********************************************************************************************************************
// Calculate the boundaries for a branch of the tree, including transforms, and return the combined maximum bound
// values.  NOTE: This function performs a full traversal (siblings and children) and this may extend beyond the
// viewport's visible boundary.
//
// See also VECTOR_GetBoundary(), for which this function is intended, and set_clip_region() for filters.

void calc_full_boundary(extVector *Vector, TClipRectangle<double> &Bounds, bool IncludeSiblings, bool IncludeTransforms, bool IncludeStrokes)
{
   if (!Vector) return;

   for (; Vector; Vector=(extVector *)Vector->Next) {
      if (Vector->dirty()) gen_vector_path(Vector);

      if (Vector->classID() != CLASSID::VECTORVIEWPORT) { // Don't consider viewport sizes when determining content dimensions.
         if (Vector->BasePath.total_vertices()) {
            const auto &area = paint_bounds(*Vector);
            double stroke = 0;
            if (IncludeTransforms) {
               if ((IncludeStrokes) and (Vector->Stroked)) {
                  stroke = Vector->fixed_stroke_width() * Vector->Transform.scale() * 0.5;
               }

               if (Vector->Transform.is_complex()) {
                  agg::conv_transform<agg::path_storage, agg::trans_affine> path(Vector->BasePath, Vector->Transform);
                  auto pb = get_bounds(path);
                  if (pb.left   - stroke < Bounds.left)   Bounds.left   = pb.left - stroke;
                  if (pb.top    - stroke < Bounds.top)    Bounds.top    = pb.top - stroke;
                  if (pb.right  + stroke > Bounds.right)  Bounds.right  = pb.right + stroke;
                  if (pb.bottom + stroke > Bounds.bottom) Bounds.bottom = pb.bottom + stroke;
               }
               else {
                  const double tx = Vector->Transform.tx, ty = Vector->Transform.ty;
                  if (area.left   - stroke + tx < Bounds.left)   Bounds.left   = area.left + tx - stroke;
                  if (area.top    - stroke + ty < Bounds.top)    Bounds.top    = area.top + ty - stroke;
                  if (area.right  + stroke + tx > Bounds.right)  Bounds.right  = area.right + tx + stroke;
                  if (area.bottom + stroke + ty > Bounds.bottom) Bounds.bottom = area.bottom + ty + stroke;
               }
            }
            else {
               if ((IncludeStrokes) and (Vector->Stroked)) stroke = Vector->fixed_stroke_width() * 0.5;

               if (area.left   - stroke < Bounds.left)   Bounds.left   = area.left - stroke;
               if (area.top    - stroke < Bounds.top)    Bounds.top    = area.top - stroke;
               if (area.right  + stroke > Bounds.right)  Bounds.right  = area.right + stroke;
               if (area.bottom + stroke > Bounds.bottom) Bounds.bottom = area.bottom + stroke;
            }
         }
      }

      if (Vector->Child) calc_full_boundary((extVector *)Vector->Child, Bounds, true, IncludeTransforms, IncludeStrokes);

      if (!IncludeSiblings) break;
   }
}

//********************************************************************************************************************
// Calculate the boundary of Vector and its children in the coordinate system of Vector, i.e. without Vector's own
// Transform applied.  The transforms of the children are expressed relative to Vector, so content that is scaled by
// a nested viewBox or transformed group is measured in the same units as Vector.  Siblings are not included.
//
// Used by filters to compute bounding-box regions, which are later mapped to the display by Vector->Transform.

static void extend_local_boundary(extVector *Vector, const agg::trans_affine &Base, const agg::trans_affine &Inverse,
   TClipRectangle<double> &Bounds, bool IncludeSiblings)
{
   for (; Vector; Vector=(extVector *)Vector->Next) {
      if (Vector->dirty()) gen_vector_path(Vector);

      // Viewport sizes are not considered when determining content dimensions.

      if ((Vector->classID() != CLASSID::VECTORVIEWPORT) and (Vector->BasePath.total_vertices())) {
         if (Vector->Transform.is_equal(Base)) {
            const auto &area = paint_bounds(*Vector);
            if (area.left   < Bounds.left)   Bounds.left   = area.left;
            if (area.top    < Bounds.top)    Bounds.top    = area.top;
            if (area.right  > Bounds.right)  Bounds.right  = area.right;
            if (area.bottom > Bounds.bottom) Bounds.bottom = area.bottom;
         }
         else {
            auto relative = Vector->Transform;
            relative.multiply(Inverse);
            agg::conv_transform<agg::path_storage, agg::trans_affine> path(Vector->BasePath, relative);
            auto pb = get_bounds(path);
            if (pb.left   < Bounds.left)   Bounds.left   = pb.left;
            if (pb.top    < Bounds.top)    Bounds.top    = pb.top;
            if (pb.right  > Bounds.right)  Bounds.right  = pb.right;
            if (pb.bottom > Bounds.bottom) Bounds.bottom = pb.bottom;
         }
      }

      if (Vector->Child) extend_local_boundary((extVector *)Vector->Child, Base, Inverse, Bounds, true);

      if (!IncludeSiblings) break;
   }
}

void calc_local_boundary(extVector *Vector, TClipRectangle<double> &Bounds)
{
   if (!Vector) return;

   if (Vector->dirty()) gen_vector_path(Vector);

   if (std::abs(Vector->Transform.determinant()) < agg::affine_epsilon) {
      // A degenerate transform cannot be inverted; fall back to the untransformed bounds of each vector.
      calc_full_boundary(Vector, Bounds, false, false);
      return;
   }

   auto inverse = Vector->Transform;
   inverse.invert();
   extend_local_boundary(Vector, Vector->Transform, inverse, Bounds, false);
}

//********************************************************************************************************************
// Read transform arguments in order, stopping at the first missing or invalid number.

ERR read_numseq(std::string_view &String, std::initializer_list<double *> Value)
{
   for (double *v : Value) {
      if (not read_transform_number(String, *v)) return ERR::Syntax;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

void next_value(std::string_view &Value)
{
   while ((not Value.empty()) and ((Value.front() <= 0x20) or (Value.front() IS ',') or (Value.front() IS '(') or
      (Value.front() IS ')'))) {
      Value.remove_prefix(1);
   }
}

//********************************************************************************************************************

static bool read_number(std::string_view &Value, double &Result)
{
   if (Value.empty()) return false;

   const char *start = Value.data();
   const char *parse_start = start;

   if (Value.front() IS '+') parse_start++;

   auto [ next, error ] = std::from_chars(parse_start, Value.data() + Value.size(), Result);
   if (error != std::errc()) return false;

   Value.remove_prefix(next - start);
   return true;
}

//********************************************************************************************************************

static bool read_transform_number(std::string_view &Value, double &Result)
{
   next_value(Value);
   return read_number(Value, Result);
}

//********************************************************************************************************************
// Read a length in CSS pixels or a percentage as a fraction, leaving the next argument in Value.

bool read_unit(std::string_view &Value, double &Result)
{
   while ((not Value.empty()) and (uint8_t(Value.front()) <= 0x20)) Value.remove_prefix(1);
   if (not read_number(Value, Result)) return false;

   double multiplier = 1.0;
   if (Value.starts_with('%')) {
      multiplier = 0.01;
      Value.remove_prefix(1);
   }
   else if (Value.starts_with("px")) Value.remove_prefix(2);
   else if (Value.starts_with("em") or Value.starts_with("pc")) {
      multiplier = (12.0 / 72.0) * DISPLAY_DPI;
      Value.remove_prefix(2);
   }
   else if (Value.starts_with("ex")) {
      multiplier = (6.0 / 72.0) * DISPLAY_DPI;
      Value.remove_prefix(2);
   }
   else if (Value.starts_with("in")) {
      multiplier = DISPLAY_DPI;
      Value.remove_prefix(2);
   }
   else if (Value.starts_with("cm")) {
      multiplier = (1.0 / 2.54) * DISPLAY_DPI;
      Value.remove_prefix(2);
   }
   else if (Value.starts_with("mm")) {
      multiplier = (1.0 / 25.4) * DISPLAY_DPI;
      Value.remove_prefix(2);
   }
   else if (Value.starts_with("pt")) {
      multiplier = (1.0 / 72.0) * DISPLAY_DPI;
      Value.remove_prefix(2);
   }

   Result *= multiplier;
   return true;
}

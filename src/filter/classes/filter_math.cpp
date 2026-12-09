/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
MathFX: Pointwise mathematical field and colour filter effect.

MathFX evaluates mathematical operators pointwise across up to three operands (`Input`, `Mix`, and `Third`, with
constant fallbacks #ValueA, #ValueB, and #ValueC).  Operands may be scalar fields (`SCALAR_F32`), 2D vector fields
(`VECTOR_F32`), or colour images (`RGBA8`).  #OutputMode selects whether the result is written as a `SCALAR`
(`SCALAR_F32`) field, a `VECTOR` (`VECTOR_F32`) field, or an `IMAGE` (`RGBA8`).

Operand A is read from the ordinary `Input` binding, operand B from `Mix` and operand C from #Third.  Setting a
binding to `NONE` selects the matching constant, so a MathFX with `SourceType` of `NONE` acts as a generator.
Unary operators read A only, and binary operators read A and B.  `POSITION` reads no operands, so its default
subregion is the filter region.  Bindings that the #Operator does not read are ignored, including when they are unset
or refer to a removed effect.

<header>Operators</header>

All angles are in radians.  Arithmetic uses double precision.

<types type="Operator">
<type name="ADD, SUBTRACT, MULTIPLY, DIVIDE">`A + B`, `A - B`, `A * B`, `A / B`.</type>
<type name="MODULO">Floored modulo `A - B * floor(A / B)`, in `[0, B)` when B is positive and `(B, 0]` when B is negative.</type>
<type name="MIN, MAX, POW, HYPOT">`min(A, B)`, `max(A, B)`, `pow(A, B)` with `0^0 = 1`, `hypot(A, B)`.</type>
<type name="SQRT, EXP, LOG">Square root, natural exponent and natural logarithm of A.</type>
<type name="NEGATE, ABS, SIGN">`-A`, `|A|`, and -1, 0 or 1 according to the sign of A.</type>
<type name="FLOOR, CEIL, ROUND, FRACT">Rounding of A.  `ROUND` rounds halfway cases away from zero, and `FRACT` returns `A - floor(A)` in `[0, 1)`.</type>
<type name="SIN, COS, TAN, ASIN, ACOS, ATAN">Trigonometric functions of A.</type>
<type name="ATAN2">`atan2(A, B)` with A as the Y component.  `atan2(0, 0)` is 0.</type>
<type name="LESS, LESS_EQUAL, GREATER, GREATER_EQUAL, EQUAL, NOT_EQUAL">1 if the comparison of A with B holds, otherwise 0.</type>
<type name="LERP">`A + C * (B - A)`.  C is not clamped, so extrapolation is permitted.</type>
<type name="CLAMP">Clamps A to the range `[B, C]`.</type>
<type name="SMOOTHSTEP">Smoothstep of A between the edges B and C.  Descending edges (B greater than C) invert the ramp.</type>
<type name="SELECT">B where A is non-zero, otherwise C.</type>
<type name="PACK">Assembles the scalars of A and B into a 2D vector.</type>
<type name="VEC_X, VEC_Y">The X or Y component of the vector A.</type>
<type name="LENGTH, DOT">The length of the vector A, and the dot product of the vectors A and B.</type>
<type name="NORMALISE">The unit vector in the direction of A.</type>
<type name="POSITION">The position of each pixel centre as a 2D vector, normalised to the primitive subregion so that
(0, 0) is its top-left corner and (1, 1) its bottom-right corner.  The position is measured in the client's user
space, so it follows the client's transform.  No operands are read.</type>
</types>

<header>Reading operands</header>

Samples outside of an input's valid region, and non-finite numerical samples, read as zero.  Scalars are read from
`SCALAR_F32` directly, from the X component of `VECTOR_F32`, and from `RGBA8` through #Channel.  Constants supply
their first value.

Componentwise operators in `VECTOR` mode broadcast a scalar `s` to `(s, s)`, and a single constant value likewise.
The vector operators `VEC_X`, `VEC_Y`, `LENGTH`, `DOT` and `NORMALISE` embed a scalar as `(s, 0)` instead.
Constants with two or more values supply `(x, y)`.

In `IMAGE` mode, componentwise operators evaluate colour channels in the effect's working colour space and are not
clamped until the result is stored.  `RGBA8` inputs are read as straight-alpha colour, `SCALAR_F32` as `(s, s, s, s)`
and `VECTOR_F32` as `(x, y, 0, 1)`.  Constants of one, two, three and four values are read as `(v, v, v, v)`,
`(x, y, 0, 1)`, `(r, g, b, 1)` and `(r, g, b, a)` respectively.  #AlphaMode controls the output alpha.  `PACK` and
`NORMALISE` and `POSITION` write `(x, y, 0)`, and the scalar vector operators write their result to all three colour
channels.

<header>Output and domain errors</header>

`SCALAR` and `VECTOR` results are stored as signed, unclamped 32-bit floats.  `PACK`, `NORMALISE` and `POSITION`
produce vectors and fail with `ERR::InvalidValue` in `SCALAR` mode.  An invalid domain (for instance `DIVIDE` by zero, `LOG` of a
non-positive value, `CLAMP` with B greater than C, or `NORMALISE` of a zero vector) or a result that is not finite
within the output format is handled by #DomainPolicy.  Only pixels within the primitive subregion are evaluated.

-END-

*********************************************************************************************************************/

static int math_operator_arity(MTH Operator)
{
   switch (Operator) {
      case MTH::POSITION:
         return 0;

      case MTH::SQRT:
      case MTH::EXP:
      case MTH::LOG:
      case MTH::NEGATE:
      case MTH::ABS:
      case MTH::SIGN:
      case MTH::FLOOR:
      case MTH::CEIL:
      case MTH::ROUND:
      case MTH::FRACT:
      case MTH::SIN:
      case MTH::COS:
      case MTH::TAN:
      case MTH::ASIN:
      case MTH::ACOS:
      case MTH::ATAN:
      case MTH::VEC_X:
      case MTH::VEC_Y:
      case MTH::LENGTH:
      case MTH::NORMALISE:
         return 1;

      case MTH::LERP:
      case MTH::CLAMP:
      case MTH::SMOOTHSTEP:
      case MTH::SELECT:
         return 3;

      default:
         return 2;
   }
}

static filter_surface_format math_output_format(FOM Mode)
{
   switch (Mode) {
      case FOM::VECTOR: return filter_surface_format::VECTOR_F32;
      case FOM::IMAGE:  return filter_surface_format::RGBA8;
      default:          return filter_surface_format::SCALAR_F32;
   }
}

static bool math_input_active(const extFilterEffect *Effect, size_t Slot);

class extMathFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MATHFX;
   static constexpr CSTRING CLASS_NAME = "MathFX";
   using create = kt::Create<extMathFX>;

   // Exported concrete fields are declared first, in the order of clMathFXFields, so offsets match.

   MTH Operator     = MTH::ADD;
   FOM OutputMode   = FOM::SCALAR;
   MCH Channel      = MCH::LUMINANCE;
   MAM AlphaMode    = MAM::PRESERVE;
   MDP DomainPolicy = MDP::ZERO;

   // Internal storage for virtual fields.

   std::array<double, 4> ValueA = { 0.0, 0.0, 0.0, 0.0 };
   std::array<double, 4> ValueB = { 1.0, 0.0, 0.0, 0.0 };
   std::array<double, 4> ValueC = { 0.5, 0.0, 0.0, 0.0 };
   uint8_t ValueACount = 1, ValueBCount = 1, ValueCCount = 1;

   std::array<filter_named_input, 1> MapInputs = {{
      { "Third", {
         .Kind = filter_input_kind::ANY,
         .ContributesRegion = true,
         .Optional = true
      } }
   }};

   filter_named_input &ThirdInput = MapInputs[0];

   filter_effect_extension Extension = {
      std::span(MapInputs),
      filter_surface_format::SCALAR_F32,
      math_input_active
   };

   extMathFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

static bool math_input_active(const extFilterEffect *Effect, size_t Slot)
{
   if (Slot != 0) return false;
   return math_operator_arity(((const extMathFX *)Effect)->Operator) >= 3;
}

//********************************************************************************************************************

static ERR math_set_constant(extMathFX *Self, std::span<const double> Array, std::array<double, 4> &Dest,
   uint8_t &Count)
{
   if (Array.empty() or (Array.size() > 4)) return ERR::InvalidValue;
   for (double value : Array) {
      if (not std::isfinite(value)) return ERR::InvalidValue;
   }

   // The input span can refer to the destination through a getter.
   std::array<double, 4> values {};
   std::copy(Array.begin(), Array.end(), values.begin());
   Dest = values;
   Count = uint8_t(Array.size());
   effect_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// SVG operator names, indexed by MTH.

static constexpr std::string_view glMathOperatorNames[] = {
   "add", "subtract", "multiply", "divide", "modulo", "min", "max", "pow", "hypot", "sqrt", "exp", "log", "negate",
   "abs", "sign", "floor", "ceil", "round", "fract", "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "less",
   "lessEqual", "greater", "greaterEqual", "equal", "notEqual", "lerp", "clamp", "smoothstep", "select", "pack",
   "vecX", "vecY", "length", "dot", "normalise", "position"
};

static_assert(std::size(glMathOperatorNames) IS size_t(MTH::POSITION) + 1);

//********************************************************************************************************************
// How an operand is read for the current operator and output mode.  See the -CLASS- documentation for the rules.

enum class math_read {
   SCALAR,    // A single scalar: SCALAR_F32, the X of VECTOR_F32, or the Channel of RGBA8
   BROADCAST, // Componentwise 2D: vectors as (x, y), scalars broadcast to (s, s)
   EMBED,     // Vector-structural 2D: vectors as (x, y), scalars embedded as (s, 0)
   RGBA       // Componentwise colour (r, g, b, a) in the working colour space
};

// Operators are grouped by how they consume and produce vectors.

enum class math_kind { COMPONENTWISE, PACK, STRUCTURAL, NORMALISE, POSITION };

static math_kind math_operator_kind(MTH Operator)
{
   switch (Operator) {
      case MTH::PACK:      return math_kind::PACK;
      case MTH::NORMALISE: return math_kind::NORMALISE;
      case MTH::POSITION:  return math_kind::POSITION;
      case MTH::VEC_X:
      case MTH::VEC_Y:
      case MTH::LENGTH:
      case MTH::DOT:       return math_kind::STRUCTURAL;
      default:             return math_kind::COMPONENTWISE;
   }
}

//********************************************************************************************************************
// 8-bit straight-alpha sRGB decoding tables.  Colour channels follow the working colour space, and luminance is
// always computed from linear values.

static const std::array<double, 256> & math_decode_table(bool Linear)
{
   static const auto srgb = [] {
      std::array<double, 256> table;
      for (size_t i = 0; i < table.size(); i++) table[i] = double(i) * (1.0 / 255.0);
      return table;
   }();

   static const auto linear = [] {
      std::array<double, 256> table;
      for (size_t i = 0; i < table.size(); i++) table[i] = double(glLinearRGB.convert16(uint8_t(i))) * (1.0 / 65535.0);
      return table;
   }();

   return Linear ? linear : srgb;
}

//********************************************************************************************************************
// A resolved operand: either a surface view or a constant.  RGBA8 views are straight-alpha sRGB.

struct math_operand {
   const filter_surface_view *View = nullptr; // Null for a constant operand
   const std::array<double, 4> *Value = nullptr;
   int Count = 1;    // Number of constant values
   int R = 0, G = 1, B = 2, A = 3; // Byte offsets of RGBA8 channels
   MCH Channel = MCH::LUMINANCE;
   const double *Colour = nullptr; // Decodes colour channels to the working colour space
   const double *Linear = nullptr; // Decodes colour channels to linear RGB for luminance

   double extract(const uint8_t *Pixel) const {
      switch (Channel) {
         case MCH::RED:   return Colour[Pixel[R]];
         case MCH::GREEN: return Colour[Pixel[G]];
         case MCH::BLUE:  return Colour[Pixel[B]];
         case MCH::ALPHA: return Pixel[A] * (1.0 / 255.0);
         default: return (0.2126 * Linear[Pixel[R]]) + (0.7152 * Linear[Pixel[G]]) + (0.0722 * Linear[Pixel[B]]);
      }
   }

   // Reads the operand at scene pixel (SX, SY).  Alpha receives the alpha that the operand preserves as operand A
   // in IMAGE mode.  Samples outside of the valid region, and non-finite samples, read as zero.

   void read(math_read Mode, int SX, int SY, std::array<double, 4> &Out, double &Alpha) const {
      if (not View) {
         const auto &v = *Value;
         Alpha = (Count IS 4) ? v[3] : 1.0;
         switch (Mode) {
            case math_read::SCALAR:    Out = { v[0], 0, 0, 0 }; break;
            case math_read::BROADCAST: Out = { v[0], (Count IS 1) ? v[0] : v[1], 0, 0 }; break;
            case math_read::EMBED:     Out = { v[0], (Count IS 1) ? 0.0 : v[1], 0, 0 }; break;
            case math_read::RGBA:
               switch (Count) {
                  case 1:  Out = { v[0], v[0], v[0], v[0] }; break;
                  case 2:  Out = { v[0], v[1], 0.0, 1.0 }; break;
                  case 3:  Out = { v[0], v[1], v[2], 1.0 }; break;
                  default: Out = v; break;
               }
               break;
         }
         return;
      }

      const auto &view = *View;
      const int x = SX - view.OriginX, y = SY - view.OriginY;
      if ((x < view.Valid.left) or (x >= view.Valid.right) or (y < view.Valid.top) or (y >= view.Valid.bottom)) {
         Out = { 0, 0, 0, 0 };
         Alpha = 0;
         return;
      }

      if (view.Format IS filter_surface_format::RGBA8) {
         const auto pixel = view.row(y) + std::ptrdiff_t(x) * 4;
         Alpha = pixel[A] * (1.0 / 255.0);
         if (Mode IS math_read::RGBA) Out = { Colour[pixel[R]], Colour[pixel[G]], Colour[pixel[B]], Alpha };
         else {
            const double s = extract(pixel);
            Out = { s, (Mode IS math_read::BROADCAST) ? s : 0.0, 0, 0 };
         }
         return;
      }

      filter_map_value sample;
      if (not read_numeric_sample(view, x, y, sample)) {
         Out = { 0, 0, 0, 0 };
         Alpha = 0;
         return;
      }

      Alpha = 1.0;
      const double vx = sample[0];
      if (view.Format IS filter_surface_format::VECTOR_F32) {
         const double vy = sample[1];
         if (Mode IS math_read::RGBA) Out = { vx, vy, 0.0, 1.0 };
         else Out = { vx, (Mode IS math_read::SCALAR) ? 0.0 : vy, 0, 0 };
      }
      else switch (Mode) {
         case math_read::RGBA:      Out = { vx, vx, vx, vx }; break;
         case math_read::BROADCAST: Out = { vx, vx, 0, 0 }; break;
         default:                   Out = { vx, 0, 0, 0 }; break;
      }
   }
};

//********************************************************************************************************************
// Evaluates a componentwise operator.  Returns false on a domain error.  Finiteness of the result is checked by the
// caller.

static inline bool math_componentwise(MTH Operator, double A, double B, double C, double &Result)
{
   switch (Operator) {
      case MTH::ADD:      Result = A + B; break;
      case MTH::SUBTRACT: Result = A - B; break;
      case MTH::MULTIPLY: Result = A * B; break;
      case MTH::DIVIDE:
         if (B IS 0.0) return false;
         Result = A / B;
         break;
      case MTH::MODULO: {
         if (B IS 0.0) return false;
         double remainder = std::fmod(A, B);
         if ((remainder != 0.0) and (std::signbit(remainder) != std::signbit(B))) remainder += B;
         // The adjustment can round a tiny remainder to the excluded bound.
         Result = (remainder IS B) ? 0.0 : remainder;
         break;
      }
      case MTH::MIN: Result = std::min(A, B); break;
      case MTH::MAX: Result = std::max(A, B); break;
      case MTH::POW:
         if ((A < 0.0) and (std::trunc(B) != B)) return false;
         if ((A IS 0.0) and (B < 0.0)) return false;
         Result = std::pow(A, B);
         break;
      case MTH::HYPOT: Result = std::hypot(A, B); break;
      case MTH::SQRT:
         if (A < 0.0) return false;
         Result = std::sqrt(A);
         break;
      case MTH::EXP: Result = std::exp(A); break;
      case MTH::LOG:
         if (A <= 0.0) return false;
         Result = std::log(A);
         break;
      case MTH::NEGATE: Result = -A; break;
      case MTH::ABS:    Result = std::fabs(A); break;
      case MTH::SIGN:   Result = (A > 0.0) ? 1.0 : ((A < 0.0) ? -1.0 : 0.0); break;
      case MTH::FLOOR:  Result = std::floor(A); break;
      case MTH::CEIL:   Result = std::ceil(A); break;
      case MTH::ROUND:  Result = std::round(A); break;
      case MTH::FRACT: {
         const double r = A - std::floor(A);
         Result = (r >= 1.0) ? 0.0 : r;
         break;
      }
      case MTH::SIN: Result = std::sin(A); break;
      case MTH::COS: Result = std::cos(A); break;
      case MTH::TAN: Result = std::tan(A); break;
      case MTH::ASIN:
         if ((A < -1.0) or (A > 1.0)) return false;
         Result = std::asin(A);
         break;
      case MTH::ACOS:
         if ((A < -1.0) or (A > 1.0)) return false;
         Result = std::acos(A);
         break;
      case MTH::ATAN:  Result = std::atan(A); break;
      case MTH::ATAN2: Result = ((A IS 0.0) and (B IS 0.0)) ? 0.0 : std::atan2(A, B); break;
      case MTH::LESS:          Result = (A < B) ? 1.0 : 0.0; break;
      case MTH::LESS_EQUAL:    Result = (A <= B) ? 1.0 : 0.0; break;
      case MTH::GREATER:       Result = (A > B) ? 1.0 : 0.0; break;
      case MTH::GREATER_EQUAL: Result = (A >= B) ? 1.0 : 0.0; break;
      case MTH::EQUAL:         Result = (A IS B) ? 1.0 : 0.0; break;
      case MTH::NOT_EQUAL:     Result = (A != B) ? 1.0 : 0.0; break;
      case MTH::LERP:          Result = A + (C * (B - A)); break;
      case MTH::CLAMP:
         if (B > C) return false;
         Result = std::min(std::max(A, B), C);
         break;
      case MTH::SMOOTHSTEP: {
         if (B IS C) return false;
         const double t = std::clamp((A - B) / (C - B), 0.0, 1.0);
         Result = t * t * (3.0 - (2.0 * t));
         break;
      }
      case MTH::SELECT: Result = (A != 0.0) ? B : C; break;
      default: return false;
   }
   return true;
}

//********************************************************************************************************************
// Evaluates one pixel.  Out receives up to four components and Alpha the output alpha for IMAGE mode.  Returns false
// if a domain error or non-finite result was found; under MDP::ZERO the affected components are already zeroed.

struct math_evaluator {
   MTH Operator;
   math_kind Kind;
   math_read Read;
   FOM Mode;
   MAM AlphaMode;
   int Arity;
   int Lanes; // Componentwise lanes
   std::array<math_operand, 3> Operands;
   // POSITION: normalised position = (PositionX . (sx, sy, 1), PositionY . (sx, sy, 1)) for scene pixel centre (sx, sy)
   std::array<double, 3> PositionX = {}, PositionY = {};

   bool valid(double Value) const {
      if (Mode IS FOM::IMAGE) return std::isfinite(Value);
      return std::abs(Value) <= double(std::numeric_limits<float>::max());
   }

   bool evaluate(int SX, int SY, std::array<double, 4> &Out, double &Alpha) const {
      std::array<double, 4> a = {}, b = {}, c = {};
      double alpha_a = 1.0, alpha_ignored;
      if (Arity >= 1) Operands[0].read(Read, SX, SY, a, alpha_a);
      if (Arity >= 2) Operands[1].read(Read, SX, SY, b, alpha_ignored);
      if (Arity >= 3) Operands[2].read(Read, SX, SY, c, alpha_ignored);

      bool ok = true;
      switch (Kind) {
         case math_kind::COMPONENTWISE:
            for (int lane = 0; lane < Lanes; lane++) {
               double result;
               if (math_componentwise(Operator, a[lane], b[lane], c[lane], result) and valid(result)) {
                  Out[lane] = result;
               }
               else {
                  Out[lane] = 0.0;
                  ok = false;
               }
            }

            if (Mode IS FOM::IMAGE) {
               if (AlphaMode IS MAM::COMPONENT) Alpha = Out[3];
               else Alpha = (AlphaMode IS MAM::OPAQUE) ? 1.0 : alpha_a;
            }
            else if (Mode IS FOM::SCALAR) Out[1] = 0.0;
            return ok;

         case math_kind::PACK:
            Out = { a[0], b[0], 0.0, 0.0 };
            for (int lane = 0; lane < 2; lane++) {
               if (not valid(Out[lane])) {
                  Out[lane] = 0.0;
                  ok = false;
               }
            }
            Alpha = (AlphaMode IS MAM::PRESERVE) ? alpha_a : 1.0;
            return ok;

         case math_kind::NORMALISE: {
            const double length = std::hypot(a[0], a[1]);
            if ((length IS 0.0) or (not std::isfinite(length))) {
               Out = { 0, 0, 0, 0 };
               ok = false;
            }
            else {
               Out = { a[0] / length, a[1] / length, 0.0, 0.0 };
               if ((not valid(Out[0])) or (not valid(Out[1]))) {
                  Out = { 0, 0, 0, 0 };
                  ok = false;
               }
            }
            Alpha = (AlphaMode IS MAM::PRESERVE) ? alpha_a : 1.0;
            return ok;
         }

         case math_kind::POSITION: {
            const double sx = double(SX) + 0.5, sy = double(SY) + 0.5;
            Out = { (PositionX[0] * sx) + (PositionX[1] * sy) + PositionX[2],
               (PositionY[0] * sx) + (PositionY[1] * sy) + PositionY[2], 0.0, 0.0 };
            for (int lane = 0; lane < 2; lane++) {
               if (not valid(Out[lane])) {
                  Out[lane] = 0.0;
                  ok = false;
               }
            }
            Alpha = 1.0;
            return ok;
         }

         case math_kind::STRUCTURAL: {
            double v;
            switch (Operator) {
               case MTH::VEC_X:  v = a[0]; break;
               case MTH::VEC_Y:  v = a[1]; break;
               case MTH::LENGTH: v = std::hypot(a[0], a[1]); break;
               default:          v = (a[0] * b[0]) + (a[1] * b[1]); break;
            }
            if (not valid(v)) {
               v = 0.0;
               ok = false;
            }
            Out = { v, v, v, v };
            if (AlphaMode IS MAM::COMPONENT) Alpha = v;
            else Alpha = (AlphaMode IS MAM::OPAQUE) ? 1.0 : alpha_a;
            return ok;
         }
      }
      return false;
   }
};

/*********************************************************************************************************************

-ACTION-
Draw: Render the mathematical filter effect to the active target surface.

*********************************************************************************************************************/

static ERR MATHFX_Draw(extMathFX *Self, struct acDraw *Args)
{
   kt::Log log;

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;

   const auto kind = math_operator_kind(Self->Operator);
   if ((Self->OutputMode IS FOM::SCALAR) and
       ((kind IS math_kind::PACK) or (kind IS math_kind::NORMALISE) or (kind IS math_kind::POSITION))) {
      log.warning("#%d: Operator '%s' produces a vector and cannot be used in SCALAR mode.", Self->UID,
         glMathOperatorNames[int(Self->Operator)].data());
      return ERR::InvalidValue;
   }

   const bool numeric = step->Format != filter_surface_format::RGBA8;
   if ((not numeric) and ((not Self->Target) or (Self->Target->BytesPerPixel != 4))) return ERR::InvalidState;

   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const auto &colour_table = math_decode_table(linear);
   const auto &linear_table = math_decode_table(true);

   const int arity = math_operator_arity(Self->Operator);

   // Resolve the operands.  An unset binding (ERR::Continue) falls back to the operand's constant.

   std::array<filter_surface_view, 3> raw, views;
   std::array<bool, 3> bound = { false, false, false };
   const std::array<const std::array<double, 4> *, 3> constants = { &Self->ValueA, &Self->ValueB, &Self->ValueC };
   const std::array<int, 3> counts = { Self->ValueACount, Self->ValueBCount, Self->ValueCCount };

   for (int i = 0; i < arity; i++) {
      ERR error;
      if (i IS 0) error = get_source_view(Self, raw[i], filter_input_role::INPUT);
      else if (i IS 1) error = get_source_view(Self, raw[i], filter_input_role::MIX);
      else {
         auto input = planned_named_input(Self, Self->ThirdInput.Name);
         error = input ? read_filter_input(Self, *input, raw[i]) : ERR::InvalidState;
      }

      if (error IS ERR::Continue) continue;
      if (error != ERR::Okay) return error;
      if (not raw[i].Data) continue;

      if (raw[i].Format IS filter_surface_format::RGBA8) {
         if ((not raw[i].Bitmap) or (raw[i].Bitmap->BytesPerPixel != 4)) return ERR::NoSupport;

         // Inputs that share a source share the converted view.
         int shared = -1;
         for (int j = 0; j < i; j++) {
            if (bound[j] and (raw[j].Data IS raw[i].Data)) shared = j;
         }

         if (shared >= 0) views[i] = views[shared];
         else if (auto error = working_input(Self, raw[i], CS::SRGB, filter_alpha::STRAIGHT, views[i]);
            error != ERR::Okay) return error;
      }
      else views[i] = raw[i];

      bound[i] = true;
   }

   if (not active_filter_step(Self)) return ERR::InvalidState;

   math_evaluator eval = {
      .Operator  = Self->Operator,
      .Kind      = kind,
      .Mode      = Self->OutputMode,
      .AlphaMode = Self->AlphaMode,
      .Arity     = arity
   };

   switch (kind) {
      case math_kind::COMPONENTWISE:
         if (Self->OutputMode IS FOM::IMAGE) eval.Read = math_read::RGBA;
         else eval.Read = (Self->OutputMode IS FOM::VECTOR) ? math_read::BROADCAST : math_read::SCALAR;
         break;
      case math_kind::PACK: eval.Read = math_read::SCALAR; break;
      default:              eval.Read = math_read::EMBED; break;
   }

   if (kind IS math_kind::POSITION) {
      // Scene pixel centre -> local bitmap coordinates -> client user coordinates -> normalised to the subregion.

      const auto &sub = step->Subregion;
      const auto &inv = render.Inverse;
      const double width = sub.width(), height = sub.height();
      const double ox = render.VectorClip.left, oy = render.VectorClip.top;
      eval.PositionX = { inv.sx / width, inv.shx / width,
         ((inv.tx - (inv.sx * ox) - (inv.shx * oy)) - sub.left) / width };
      eval.PositionY = { inv.shy / height, inv.sy / height,
         ((inv.ty - (inv.shy * ox) - (inv.sy * oy)) - sub.top) / height };
   }

   switch (Self->OutputMode) {
      case FOM::VECTOR: eval.Lanes = 2; break;
      case FOM::IMAGE:  eval.Lanes = (Self->AlphaMode IS MAM::COMPONENT) ? 4 : 3; break;
      default:          eval.Lanes = 1; break;
   }

   for (int i = 0; i < 3; i++) {
      auto &operand = eval.Operands[i];
      operand.Channel = Self->Channel;
      operand.Colour  = colour_table.data();
      operand.Linear  = linear_table.data();
      if (bound[i]) {
         operand.View = &views[i];
         if (views[i].Format IS filter_surface_format::RGBA8) {
            const auto &format = *views[i].Bitmap->ColourFormat;
            operand.R = format.RedPos >> 3;
            operand.G = format.GreenPos >> 3;
            operand.B = format.BluePos >> 3;
            operand.A = format.AlphaPos >> 3;
         }
      }
      else {
         operand.Value = constants[i];
         operand.Count = counts[i];
      }
   }

   // Determine the output region.  Both targets use local coordinates positioned at the processing rectangle.

   filter_surface_view target;
   float *dest = nullptr;
   TClipRectangle<int> clip;
   int origin_x, origin_y;
   if (numeric) {
      if (auto error = get_numeric_target(Self, target, dest); error != ERR::Okay) return error;
      clip = target.Valid;
      origin_x = target.OriginX;
      origin_y = target.OriginY;
   }
   else {
      const auto &bmp_clip = Self->Target->Clip;
      clip = { bmp_clip.Left, bmp_clip.Top, bmp_clip.Right, bmp_clip.Bottom };
      origin_x = render.VectorClip.left;
      origin_y = render.VectorClip.top;
   }

   const int width = clip.width(), height = clip.height();
   if ((width <= 0) or (height <= 0)) return ERR::Okay;

   // Pixels whose centres fall outside of the primitive subregion are left for clip_to_subregion(), so that they
   // cannot raise domain errors.  The common case covers the entire region and skips the test.

   const auto &sub = step->Subregion;
   auto region = render.FilterRegion;
   if (numeric) {
      region = { 0, 0, double(target.Width), double(target.Height) };
      transform_filter_region(region, render.Inverse);
   }
   const bool full = (sub.left <= region.left) and (sub.top <= region.top) and (sub.right >= region.right) and
      (sub.bottom >= region.bottom);

   std::atomic<bool> failed = false;
   const bool strict = Self->DomainPolicy IS MDP::ERROR;
   const int components = numeric ? filter_components(step->Format) : 4;
   const auto stride = numeric ? std::ptrdiff_t(target.Stride / sizeof(float)) : std::ptrdiff_t(0);

   objBitmap *bmp = Self->Target;
   int out_r = 0, out_g = 0, out_b = 0, out_a = 0;
   if (not numeric) {
      out_r = bmp->ColourFormat->RedPos >> 3;
      out_g = bmp->ColourFormat->GreenPos >> 3;
      out_b = bmp->ColourFormat->BluePos >> 3;
      out_a = bmp->ColourFormat->AlphaPos >> 3;
   }

   auto encode = [linear](double Value) -> uint8_t {
      Value = std::clamp(Value, 0.0, 1.0);
      if (linear) return glLinearRGB.invert16(uint16_t(std::lround(Value * 65535.0)));
      return uint8_t(std::lround(Value * 255.0));
   };

   filter_rows(width, 0, height, [&](int StartY, int EndY) {
      for (int y = clip.top + StartY; y < clip.top + EndY; y++) {
         if (strict and failed.load(std::memory_order_relaxed)) return;

         float *frow = numeric ? dest + std::ptrdiff_t(y) * stride : nullptr;
         uint8_t *brow = numeric ? nullptr : bmp->Data + std::ptrdiff_t(y) * bmp->LineWidth;
         const int sy = origin_y + y;

         for (int x = clip.left; x < clip.right; x++) {
            if (not full) {
               double px, py;
               map_filter_pixel_centre(render.Inverse, x, y, px, py);
               if (not sub.hit_test(px, py)) continue;
            }

            std::array<double, 4> out;
            double alpha = 1.0;
            if (not eval.evaluate(origin_x + x, sy, out, alpha)) {
               if (strict) {
                  failed.store(true, std::memory_order_relaxed);
                  return;
               }
            }

            if (numeric) {
               auto pixel = frow + std::ptrdiff_t(x) * components;
               // Normalise signed zero after conversion, including samples that underflow to zero.
               for (int lane = 0; lane < components; lane++) {
                  const auto sample = float(out[lane]);
                  pixel[lane] = (sample IS 0.0f) ? 0.0f : sample;
               }
            }
            else {
               auto pixel = brow + std::ptrdiff_t(x) * 4;
               if (not std::isfinite(alpha)) alpha = 0.0;
               const auto a = uint8_t(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0));
               if (not a) {
                  ((uint32_t *)pixel)[0] = 0;
                  continue;
               }
               pixel[out_r] = encode(out[0]);
               pixel[out_g] = encode(out[1]);
               pixel[out_b] = encode(out[2]);
               pixel[out_a] = a;
            }
         }
      }
   });

   if (failed) {
      log.warning("#%d: Domain error or non-finite result for operator '%s'.", Self->UID,
         glMathOperatorNames[int(Self->Operator)].data());
      return ERR::OutOfRange;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AlphaMode: Controls output alpha handling when #OutputMode is `IMAGE`.
Lookup: MAM

Defaults to `PRESERVE`.  Ignored when #OutputMode is `SCALAR` or `VECTOR`.

*********************************************************************************************************************/

static ERR MATHFX_SET_AlphaMode(extMathFX *Self, MAM Value)
{
   if ((int(Value) < int(MAM::PRESERVE)) or (int(Value) > int(MAM::OPAQUE))) return ERR::OutOfRange;
   if (Self->AlphaMode != Value) {
      Self->AlphaMode = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Channel: Selects the scalar channel extracted from `RGBA8` inputs.
Lookup: MCH

Defaults to `LUMINANCE`.  Ignored for numerical (`SCALAR_F32` / `VECTOR_F32`) inputs and for direct colour operations
in `IMAGE` mode.

*********************************************************************************************************************/

static ERR MATHFX_SET_Channel(extMathFX *Self, MCH Value)
{
   if ((int(Value) < int(MCH::RED)) or (int(Value) > int(MCH::LUMINANCE))) return ERR::OutOfRange;
   if (Self->Channel != Value) {
      Self->Channel = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
DomainPolicy: Selects how invalid mathematical domains and non-finite results are handled.
Lookup: MDP

Defaults to `ZERO`, substituting `0.0` for affected components.  Set to `ERROR` to fail drawing with `ERR::OutOfRange`
on the first invalid domain or non-finite result within the primitive subregion.

*********************************************************************************************************************/

static ERR MATHFX_SET_DomainPolicy(extMathFX *Self, MDP Value)
{
   if ((int(Value) < int(MDP::ZERO)) or (int(Value) > int(MDP::ERROR))) return ERR::OutOfRange;
   if (Self->DomainPolicy != Value) {
      Self->DomainPolicy = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Operator: Selects the mathematical operation evaluated per pixel.
Lookup: MTH

Defaults to `ADD`.

*********************************************************************************************************************/

static ERR MATHFX_SET_Operator(extMathFX *Self, MTH Value)
{
   if ((int(Value) < int(MTH::ADD)) or (int(Value) > int(MTH::POSITION))) return ERR::OutOfRange;
   if (Self->Operator != Value) {
      const bool arity_changed = math_operator_arity(Self->Operator) != math_operator_arity(Value);
      Self->Operator = Value;
      if (arity_changed and Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects the output surface format (`SCALAR`, `VECTOR`, or `IMAGE`).
Lookup: FOM

Defaults to `SCALAR` (`HEIGHT`), producing a single-component `SCALAR_F32` surface.  `NATIVE` is rejected with
`ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR MATHFX_SET_OutputMode(extMathFX *Self, FOM Value)
{
   if ((Value != FOM::SCALAR) and (Value != FOM::VECTOR) and (Value != FOM::IMAGE)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = math_output_format(Value);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Third: Optional upstream filter effect supplying operand C for ternary operators.

Setting a non-null producer sets #ThirdType to `REFERENCE`.  Setting `NULL` clears the reference and sets #ThirdType
to `NONE`.  Ignored by unary and binary operators.

*********************************************************************************************************************/

static ERR MATHFX_GET_Third(extMathFX *Self, objFilterEffect **Value)
{
   *Value = Self->ThirdInput.Reference;
   return ERR::Okay;
}

static ERR MATHFX_SET_Third(extMathFX *Self, objFilterEffect *Value)
{
   if (not Value) {
      if ((Self->ThirdInput.Source != VSF::NONE) or (Self->ThirdInput.Reference != nullptr)) {
         return set_named_filter_input(Self, Self->ThirdInput.Name, VSF::NONE, nullptr);
      }
      return ERR::Okay;
   }
   return set_named_filter_input(Self, Self->ThirdInput.Name, VSF::REFERENCE, Value);
}

/*********************************************************************************************************************

-FIELD-
ThirdType: Selects a standard source or `NONE` for operand C of ternary operators.
Lookup: VSF

Defaults to `NONE`, falling back to #ValueC.  Setting `NONE` or a supported standard source (`GRAPHIC`, `ALPHA`,
`BKGD`, `BKGD_ALPHA`) clears #Third.  Setting `REFERENCE` requires #Third to be bound before drawing.

*********************************************************************************************************************/

static ERR MATHFX_GET_ThirdType(extMathFX *Self, VSF &Value)
{
   Value = Self->ThirdInput.Source;
   return ERR::Okay;
}

static ERR MATHFX_SET_ThirdType(extMathFX *Self, VSF Value)
{
   if ((Value IS VSF::NONE) or ((Value >= VSF::GRAPHIC) and (Value <= VSF::BKGD_ALPHA))) {
      return set_named_filter_input(Self, Self->ThirdInput.Name, Value, nullptr);
   }

   if (Value IS VSF::REFERENCE) {
      if (Self->ThirdInput.Source != VSF::REFERENCE) {
         Self->ThirdInput.Source = VSF::REFERENCE;
         if (Self->Filter) Self->Filter->GraphRevision++;
         effect_modified(Self);
      }
      return ERR::Okay;
   }

   if ((int(Value) < int(VSF::NONE)) or (int(Value) > int(VSF::PREVIOUS))) return ERR::OutOfRange;
   return ERR::NoSupport;
}

/*********************************************************************************************************************

-FIELD-
ValueA: Constant fallback for operand A when `SourceType` is `NONE`.

Accepts between one and four finite double values; defaults to `{ 0.0 }`.

*********************************************************************************************************************/

static ERR MATHFX_GET_ValueA(extMathFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->ValueA.data(), Self->ValueACount);
   return ERR::Okay;
}

static ERR MATHFX_SET_ValueA(extMathFX *Self, std::span<const double> &Array)
{
   return math_set_constant(Self, Array, Self->ValueA, Self->ValueACount);
}

/*********************************************************************************************************************

-FIELD-
ValueB: Constant fallback for operand B when `MixType` is `NONE`.

Accepts between one and four finite double values; defaults to `{ 1.0 }`.

*********************************************************************************************************************/

static ERR MATHFX_GET_ValueB(extMathFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->ValueB.data(), Self->ValueBCount);
   return ERR::Okay;
}

static ERR MATHFX_SET_ValueB(extMathFX *Self, std::span<const double> &Array)
{
   return math_set_constant(Self, Array, Self->ValueB, Self->ValueBCount);
}

/*********************************************************************************************************************

-FIELD-
ValueC: Constant fallback for operand C when #ThirdType is `NONE`.

Accepts between one and four finite double values; defaults to `{ 0.5 }`.

*********************************************************************************************************************/

static ERR MATHFX_GET_ValueC(extMathFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->ValueC.data(), Self->ValueCCount);
   return ERR::Okay;
}

static ERR MATHFX_SET_ValueC(extMathFX *Self, std::span<const double> &Array)
{
   return math_set_constant(Self, Array, Self->ValueC, Self->ValueCCount);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR math_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extMathFX &)Base;
   Element.Name = "xvg:feMath";

   if (Effect.Operator != MTH::ADD) Element.attribute("operator", glMathOperatorNames[int(Effect.Operator)]);

   auto write_value = [&](std::string_view Name, const std::array<double, 4> &Value, uint8_t Count,
      double Default) {
      if ((Count IS 1) and (Value[0] IS Default)) return;
      Element.list(Name, std::span<const double>(Value.data(), Count));
   };

   write_value("valueA", Effect.ValueA, Effect.ValueACount, 0.0);
   write_value("valueB", Effect.ValueB, Effect.ValueBCount, 1.0);
   write_value("valueC", Effect.ValueC, Effect.ValueCCount, 0.5);

   if (Effect.OutputMode IS FOM::VECTOR) Element.attribute("xvg:outputMode", "vector");
   else if (Effect.OutputMode IS FOM::IMAGE) Element.attribute("xvg:outputMode", "image");

   write_filter_xml_channel(Element, "channel", Effect.Channel, MCH::LUMINANCE);

   if (Effect.AlphaMode IS MAM::COMPONENT) Element.attribute("alphaMode", "component");
   else if (Effect.AlphaMode IS MAM::OPAQUE) Element.attribute("alphaMode", "opaque");

   if (Effect.DomainPolicy IS MDP::ERROR) Element.attribute("domainPolicy", "error");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_math_def.c"

static const FieldArray clMathFXFields[] = {
   { "Operator",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MATHFX_SET_Operator, &clMathFXMTH },
   { "OutputMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MATHFX_SET_OutputMode, &clMathFXFOM },
   { "Channel",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MATHFX_SET_Channel, &clMathFXMCH },
   { "AlphaMode",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MATHFX_SET_AlphaMode, &clMathFXMAM },
   { "DomainPolicy", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, MATHFX_SET_DomainPolicy, &clMathFXMDP },
   // Virtual fields
   { "Third",        FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, MATHFX_GET_Third, MATHFX_SET_Third, CLASSID::FILTEREFFECT },
   { "ThirdType",    FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, MATHFX_GET_ThirdType, MATHFX_SET_ThirdType, &clMathFXVSF },
   { "ValueA",       FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, MATHFX_GET_ValueA, MATHFX_SET_ValueA },
   { "ValueB",       FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, MATHFX_GET_ValueB, MATHFX_SET_ValueB },
   { "ValueC",       FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, MATHFX_GET_ValueC, MATHFX_SET_ValueC },
   { "XMLDef",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_mathfx(void)
{
   clMathFX = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::MATHFX),
      fl::Name("MathFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clMathFXActions),
      fl::Fields(clMathFXFields),
      fl::Size(sizeof(extMathFX)),
      fl::Path(MOD_PATH));

   return clMathFX ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_mathfx(const extFilterEffect *Effect)
{
   const auto math = (const extMathFX *)Effect;
   const int arity = math_operator_arity(math->Operator);
   return {
      .Inputs = (arity >= 2) ? filter_inputs::DUAL : ((arity IS 1) ? filter_inputs::SINGLE : filter_inputs::GENERATOR),
      .Primary = filter_input_kind::ANY,
      .Format = math_output_format(math->OutputMode),
      .Secondary = filter_input_kind::ANY,
      .PrimaryOptional = true,
      .SecondaryOptional = true,
      .LocalCoordinates = (math->DomainPolicy != MDP::ERROR)
   };
}

ERR bind_math_xml(extFilterEffect *Effect, filter_xml_element &Element, const filter_positions &Positions,
   size_t Consumer, std::span<filter_xml_element> Graph)
{
   // Unset operands fall back to constants.  An explicit in="none" prevents the implicit previous result.
   const auto math = (const extMathFX *)Effect;
   const int arity = math_operator_arity(math->Operator);

   // A generating operator reads no operands, so its input is not exported.
   if (arity >= 1) {
      if (Effect->SourceType IS VSF::NONE) Element.attribute("in", "none");
      else if (auto error = bind_filter_xml_input(Element, "in", Effect->SourceType, Effect->Input, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }

   if ((arity >= 2) and (Effect->MixType != VSF::NONE)) {
      if (auto error = bind_filter_xml_input(Element, "in2", Effect->MixType, Effect->Mix, Positions,
          Consumer, Graph); error != ERR::Okay) return error;
   }

   if ((arity >= 3) and (math->ThirdInput.Source != VSF::NONE)) {
      if (auto error = bind_filter_xml_input(Element, "in3", math->ThirdInput.Source, math->ThirdInput.Reference,
          Positions, Consumer, Graph); error != ERR::Okay) return error;
   }
   return ERR::Okay;
}

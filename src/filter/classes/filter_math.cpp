/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
MathFX: Pointwise mathematical field and colour filter effect.

MathFX evaluates mathematical operators pointwise across up to three operands (`Input`, `Mix`, and `Third`, with
constant fallbacks #ValueA, #ValueB, and #ValueC).  Operands may be scalar fields (`SCALAR_F32`), 2D vector fields
(`VECTOR_F32`), or colour images (`RGBA8` or `RGBA_F32`).  #OutputMode selects a scalar field (`SCALAR_F32`),
a vector field (`VECTOR_F32`) or a colour image.

Operand A is read from the ordinary `Input` binding, operand B from `Mix` and operand C from #Third.  Setting a
binding to `NONE` selects the matching constant, so a MathFX with `SourceType` of `NONE` acts as a generator.
Unary operators read A only, and binary operators read A and B.  `POSITION` and `TIME` read no inputs and
default to the filter region.  Bindings that the #Operator does not read are ignored, including when they are
unset or refer to a removed effect.

Set #Expression to combine operations in one formula, such as `smoothstep(0, 0.2, a) * (1 - v)^2`.  Formulas can
also build and measure 2D vectors, for example `pos + (vec2(a, b) - 0.5) * 0.1` or `length(pos - 0.5)`.  A formula
without a vector result runs independently for each output component.  Double precision is retained until the
result is stored.  Only referenced operands contribute to the filter graph.  Preserved alpha comes from A when used
and is opaque otherwise.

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
<type name="TIME">Returns `Time * ValueA + ValueB` using @VectorScene.Time in seconds, or zero seconds for an unset
clock.  The scale defaults to 1 and the offset to 0.  In `VECTOR` mode each component has its own scale and offset,
with single values broadcast to both components.  Colour output follows the componentwise constant rules below.
Preserved alpha is opaque.</type>
</types>

<header>Reading operands</header>

Samples outside of an input's valid region, and non-finite numerical samples, read as zero.  Scalars are read from
`SCALAR_F32` directly, from the X component of `VECTOR_F32`, and from colour images through #Channel.  Constants supply
their first value.

Componentwise operators in `VECTOR` mode broadcast a scalar `s` to `(s, s)`, and a single constant value likewise.
The vector operators `VEC_X`, `VEC_Y`, `LENGTH`, `DOT` and `NORMALISE` embed a scalar as `(s, 0)` instead.
Constants with two or more values supply `(x, y)`.

For colour output, componentwise operators evaluate each channel in linear light for HDR or in the effect's
working colour space for byte images.  Colour inputs use straight alpha.  `SCALAR_F32` is read as `(s, s, s, s)`
and `VECTOR_F32` as `(x, y, 0, 1)`.  Constants of one, two, three and four values are read as `(v, v, v, v)`,
`(x, y, 0, 1)`, `(r, g, b, 1)` and `(r, g, b, a)` respectively.  #AlphaMode controls the output alpha.  `PACK` and
`NORMALISE` and `POSITION` write `(x, y, 0)`, and the scalar vector operators write their result to all three colour
channels.

<header>Output and domain errors</header>

`SCALAR` and `VECTOR` results are stored as signed, unclamped 32-bit floats.  `PACK`, `NORMALISE`, `POSITION` and
any #Expression with a vector result fail to draw with `ERR::InvalidValue` in `SCALAR` mode.  An invalid domain (for
instance `DIVIDE` by zero, `LOG` of a non-positive value, `CLAMP` with B greater than C, or `NORMALISE` of a zero
vector) or a result that is not finite within the output format is handled by #DomainPolicy.  Only pixels within the
primitive subregion are evaluated.

-END-

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"
#include "math_expr.h"

static int math_operator_arity(MTH Operator)
{
   switch (Operator) {
      case MTH::POSITION:
      case MTH::TIME:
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
      case FOM::HDR:    return filter_surface_format::RGBA_F32;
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

   std::string ExpressionText, ExpressionError;
   std::shared_ptr<const math_expr::program> ExprProgram;
   std::array<double, 4> ValueA = { 0.0, 0.0, 0.0, 0.0 };
   std::array<double, 4> ValueB = { 1.0, 0.0, 0.0, 0.0 };
   std::array<double, 4> ValueC = { 0.5, 0.0, 0.0, 0.0 };
   uint8_t ValueACount = 1, ValueBCount = 1, ValueCCount = 1;
   bool ValueASet = false, ValueBSet = false;

   std::array<filter_named_input, 1> MapInputs = {{
      { "Third", {
         .Kind = filter_input_kind::ANY,
         .ContributesRegion = true,
         .Optional = true
      }, "in3" }
   }};

   filter_named_input &ThirdInput = MapInputs[0];

   filter_effect_extension Extension = {
      .Inputs = MapInputs,
      .Format = filter_surface_format::SCALAR_F32,
      .Active = math_input_active,
      .XMLActiveOnly = true
   };

   extMathFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }
};

static bool math_input_active(const extFilterEffect *Effect, size_t Slot)
{
   if (Slot != 0) return false;
   const auto math = (const extMathFX *)Effect;
   return math->ExprProgram ? math->ExprProgram->UsesC : math_operator_arity(math->Operator) >= 3;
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
   "vecX", "vecY", "length", "dot", "normalise", "position", "time"
};

static_assert(std::size(glMathOperatorNames) IS size_t(MTH::TIME) + 1);

//********************************************************************************************************************
// How an operand is read for the current operator and output mode.  See the -CLASS- documentation for the rules.

enum class math_read {
   SCALAR,    // A single scalar: SCALAR_F32, the X of VECTOR_F32, or the Channel of RGBA8
   BROADCAST, // Componentwise 2D: vectors as (x, y), scalars broadcast to (s, s)
   EMBED,     // Vector-structural 2D: vectors as (x, y), scalars embedded as (s, 0)
   RGBA       // Componentwise colour (r, g, b, a) in the working colour space
};

// Operators are grouped by how they consume and produce vectors.

enum class math_kind { COMPONENTWISE, PACK, STRUCTURAL, NORMALISE, POSITION, TIME };

static math_kind math_operator_kind(MTH Operator)
{
   switch (Operator) {
      case MTH::PACK:      return math_kind::PACK;
      case MTH::NORMALISE: return math_kind::NORMALISE;
      case MTH::POSITION:  return math_kind::POSITION;
      case MTH::TIME:      return math_kind::TIME;
      case MTH::VEC_X:
      case MTH::VEC_Y:
      case MTH::LENGTH:
      case MTH::DOT:       return math_kind::STRUCTURAL;
      default:             return math_kind::COMPONENTWISE;
   }
}

static bool math_vector_result(const extMathFX *Effect)
{
   if (Effect->ExprProgram) return Effect->ExprProgram->IsVector;
   const auto kind = math_operator_kind(Effect->Operator);
   return (kind IS math_kind::PACK) or (kind IS math_kind::NORMALISE) or (kind IS math_kind::POSITION);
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
// Constant operands and surface offsets are resolved once per draw.  Each worker binds its own strip storage.

struct resolved_constant {
   std::array<double, 4> Values;
   double Alpha;
};

static resolved_constant resolve_math_constant(math_read Mode, const std::array<double, 4> &V, int Count)
{
   resolved_constant result = { { V[0] }, (Count IS 4) ? V[3] : 1.0 };
   if (Mode IS math_read::RGBA) {
      if (Count IS 1) result.Values.fill(V[0]);
      else result.Values = { V[0], V[1], V[2], result.Alpha };
   }
   else if (Mode IS math_read::BROADCAST) result.Values[1] = (Count IS 1) ? V[0] : V[1];
   else if (Mode IS math_read::EMBED) result.Values[1] = V[1];
   return result;
}

struct math_operand {
   const filter_surface_view *View = nullptr;
   resolved_constant Constant = { {}, 1 };
   int DX = 0, DY = 0;
   TClipRectangle<int> Valid = { 0 };
   int R = 0, G = 1, B = 2, A = 3;
   MCH Channel = MCH::LUMINANCE;
   const double *Colour = nullptr;
   const double *Linear = nullptr;

   double extract(const uint8_t *Pixel) const {
      switch (Channel) {
         case MCH::RED:   return Colour[Pixel[R]];
         case MCH::GREEN: return Colour[Pixel[G]];
         case MCH::BLUE:  return Colour[Pixel[B]];
         case MCH::ALPHA: return Pixel[A] * (1.0 / 255.0);
         default: return (0.2126 * Linear[Pixel[R]]) + (0.7152 * Linear[Pixel[G]]) + (0.0722 * Linear[Pixel[B]]);
      }
   }
};

//********************************************************************************************************************

struct math_evaluator {
   MTH Operator;
   math_kind Kind;
   math_read Read;
   FOM Mode;
   MAM AlphaMode;
   int Arity;
   int Lanes;
   std::array<math_operand, 3> Operands;
   std::array<double, 3> PositionX = {}, PositionY = {};
   std::array<double, 4> Time = {};
   math_kernels::channels Offset = {};
   bool Pair = false;
   bool AllInBounds = true;
   bool Linear = false;
   bool PartialCells = false;
};

static math_evaluator make_math_evaluator(const extMathFX *Self, const filter_step &Step,
   const filter_render_context &Render)
{
   const auto expr = Self->ExprProgram.get();
   const auto kind = expr ? math_kind::COMPONENTWISE : math_operator_kind(Self->Operator);
   const int arity = math_operator_arity(Self->Operator);
   math_evaluator eval = {
      .Operator  = Self->Operator,
      .Kind      = kind,
      .Mode      = (Step.Format IS filter_surface_format::RGBA_F32) ? FOM::HDR : Self->OutputMode,
      .AlphaMode = Self->AlphaMode,
      .Arity     = arity
   };

   switch (kind) {
      case math_kind::TIME:
      case math_kind::COMPONENTWISE:
         if ((eval.Mode IS FOM::IMAGE) or (eval.Mode IS FOM::HDR)) eval.Read = math_read::RGBA;
         else eval.Read = (Self->OutputMode IS FOM::VECTOR) ? math_read::BROADCAST : math_read::SCALAR;
         break;
      case math_kind::PACK: eval.Read = math_read::SCALAR; break;
      default:              eval.Read = math_read::EMBED; break;
   }

   if ((kind IS math_kind::POSITION) or (expr and (expr->UsesU or expr->UsesV))) {
      // Scene pixel centre -> local bitmap coordinates -> client user coordinates -> normalised to the subregion.

      const auto &sub = Step.Subregion;
      const auto &inv = Render.Inverse;
      eval.PartialCells = (Render.Scale < 1.0) and (inv.shx IS 0) and (inv.shy IS 0);
      const double width = sub.width(), height = sub.height();
      const double ox = Render.VectorClip.left, oy = Render.VectorClip.top;
      eval.PositionX = { inv.sx / width, inv.shx / width,
         ((inv.tx - (inv.sx * ox) - (inv.shx * oy)) - sub.left) / width };
      eval.PositionY = { inv.shy / height, inv.sy / height,
         ((inv.ty - (inv.shy * ox) - (inv.sy * oy)) - sub.top) / height };
   }

   // A vector result supplies X and Y even for colour targets.  Blue is zero and there is no alpha component.
   eval.Pair = math_vector_result(Self);
   if (eval.Pair and (eval.AlphaMode IS MAM::COMPONENT)) eval.AlphaMode = MAM::OPAQUE;

   if (eval.Pair or (eval.Mode IS FOM::VECTOR)) eval.Lanes = 2;
   else if ((eval.Mode IS FOM::IMAGE) or (eval.Mode IS FOM::HDR)) {
      eval.Lanes = (eval.AlphaMode IS MAM::COMPONENT) ? 4 : 3;
   }
   else eval.Lanes = 1;

   if (kind IS math_kind::TIME) {
      const auto scale = resolve_math_constant(eval.Read, Self->ValueA, Self->ValueACount);
      const auto offset = resolve_math_constant(eval.Read, Self->ValueB, Self->ValueBCount);
      for (int j = 0; j < eval.Lanes; j++) {
         eval.Time[j] = Render.scene_time() * scale.Values[j] + offset.Values[j];
      }
   }

   return eval;
}

//********************************************************************************************************************

static math_operand bind_math_operand(const filter_surface_view &View, MCH Channel, bool Linear,
   int OriginX, int OriginY, const TClipRectangle<int> &Clip)
{
   math_operand operand;
   operand.Channel = Channel;
   operand.Colour  = math_decode_table(Linear).data();
   operand.Linear  = math_decode_table(true).data();
   operand.View = &View;
   operand.DX = OriginX - View.OriginX;
   operand.DY = OriginY - View.OriginY;
   operand.Valid = { std::max(Clip.left, View.Valid.left - operand.DX),
      std::max(Clip.top, View.Valid.top - operand.DY), std::min(Clip.right, View.Valid.right - operand.DX),
      std::min(Clip.bottom, View.Valid.bottom - operand.DY) };
   if (View.Format IS filter_surface_format::RGBA8) {
      const auto &format = *View.Bitmap->ColourFormat;
      operand.R = format.RedPos >> 3;
      operand.G = format.GreenPos >> 3;
      operand.B = format.BluePos >> 3;
      operand.A = format.AlphaPos >> 3;
   }
   return operand;
}

//********************************************************************************************************************

static bool math_full_region(const filter_render_context &Render, const filter_step &Step,
   const TClipRectangle<int> &Clip)
{
   // Match the early return in clip_to_subregion().  For rotated and skewed targets also check the
   // corners of the processing rectangle so they cannot cause domain errors outside the primitive.

   const auto sub = filter_coverage_region(Render, Step.Subregion);
   auto region = Render.FilterRegion;
   if ((Step.Format != filter_surface_format::RGBA8) or (Render.Transform.shx != 0) or (Render.Transform.shy != 0)) {
      region = { double(Clip.left), double(Clip.top), double(Clip.right), double(Clip.bottom) };
      transform_filter_region(region, Render.Inverse);
   }
   return (sub.left <= region.left) and (sub.top <= region.top) and (sub.right >= region.right) and
      (sub.bottom >= region.bottom);
}

//********************************************************************************************************************

struct math_input_row {
   const uint8_t *Row = nullptr;
   int Left = 0, Right = 0;

   void begin_row(const math_operand &Input, int Y, bool AllInBounds) {
      if (AllInBounds or ((Y >= Input.Valid.top) and (Y < Input.Valid.bottom))) {
         Row = Input.View->row(Y + Input.DY);
         Left = Input.Valid.left;
         Right = Input.Valid.right;
      }
      else Left = Right = 0;
   }

   template<class Ops, bool InBounds>
   void load_into(const math_operand &Input, math_read Read, int X, int Count, double *Alpha,
      const std::array<double *, 4> &Data) const {
      int start = 0;
      if constexpr (not InBounds) {
         const int end = std::min(X + Count, Right);
         start = std::max(X, Left) - X;
         if (start or (end < X + Count)) {
            for (auto lane : Data) {
               if (lane) std::fill_n(lane, Count, 0.0);
            }
            if (Alpha) std::fill_n(Alpha, Count, 0.0);
            Count = end - X - start;
            if (Count <= 0) return;
         }
      }

      if (Alpha) Alpha += start;
      const int x = X + start + Input.DX;
      double *vx = Data[0] + start, *vy = Data[1] ? Data[1] + start : nullptr;
      if (Input.View->Format IS filter_surface_format::SCALAR_F32) {
         math_kernels::load_scalar_f32<Ops>((const float *)Row + x, vx, Count, Alpha);
      }
      else if (Input.View->Format IS filter_surface_format::VECTOR_F32) {
         auto opacity = (Read IS math_read::RGBA) ? Data[3] + start : Alpha;
         math_kernels::load_vector_f32_deinterleave<Ops>((const float *)Row + 2 * x, vx, vy, Count, opacity);
         if (Alpha and (Alpha != opacity)) std::copy_n(opacity, Count, Alpha);
      }
      else if (Input.View->Format IS filter_surface_format::RGBA_F32) {
         auto pixel = (const float *)Row + 4 * x;
         for (int i=0; i < Count; ++i, pixel += 4) {
            if (Read IS math_read::RGBA) {
               for (int j=0; j < 4; ++j) Data[j][start + i] = pixel[j];
            }
            else if (unsigned(Input.Channel) >= unsigned(MCH::LUMINANCE)) {
               vx[i] = 0.2126 * pixel[0] + 0.7152 * pixel[1] + 0.0722 * pixel[2];
            }
            else vx[i] = pixel[int(Input.Channel)];
            if (Alpha) Alpha[i] = pixel[3];
         }
      }
      else {
         auto pixel = Row + 4 * x;
         if (Read IS math_read::RGBA) {
            for (int i = 0; i < Count; i++, pixel += 4) {
               vx[i] = Input.Colour[pixel[Input.R]];
               vy[i] = Input.Colour[pixel[Input.G]];
               Data[2][start + i] = Input.Colour[pixel[Input.B]];
               Data[3][start + i] = pixel[Input.A] * (1.0 / 255.0);
            }
            if (Alpha) std::copy_n(Data[3] + start, Count, Alpha);
         }
         else {
            for (int i = 0; i < Count; i++, pixel += 4) {
               vx[i] = Input.extract(pixel);
               if (Alpha) Alpha[i] = pixel[Input.A] * (1.0 / 255.0);
            }
         }
      }
   }
};

// A scalar broadcasts by aliasing its strip.  Vector inputs still load both components for pairwise validity.

struct math_input_strip : math_input_row {
   math_kernels::strip Data[4];
   std::array<math_kernels::source, 4> Lane = {};

   void bind(const math_operand &Input, math_read Read) {
      if (not Input.View) {
         for (int j = 0; j < 4; j++) Lane[j].Value = Input.Constant.Values[j];
         return;
      }
      const auto format = Input.View->Format;
      Lane[0].Data = Data[0].Data;
      if (format IS filter_surface_format::VECTOR_F32) {
         Lane[1].Data = Data[1].Data;
         if (Read IS math_read::RGBA) Lane[3].Data = Data[3].Data;
      }
      else if (is_colour_format(format) and (Read IS math_read::RGBA)) {
         for (int j = 1; j < 4; j++) Lane[j].Data = Data[j].Data;
      }
      else if (Read IS math_read::BROADCAST) Lane[1] = Lane[0];
      else if (Read IS math_read::RGBA) Lane.fill(Lane[0]);
   }

   template<class Ops, bool InBounds>
   void load(const math_operand &Input, math_read Read, int X, int Count, double *Alpha) {
      load_into<Ops, InBounds>(Input, Read, X, Count, Alpha,
         { Data[0].Data, Data[1].Data, Data[2].Data, Data[3].Data });
   }
};

//********************************************************************************************************************

using math_encoder = void (*)(const math_kernels::colours &, const double *, uint8_t *, int,
   const math_kernels::channels &, bool &);

template<class Ops, bool Strict, bool Linear>
static math_encoder math_select_encoder(MAM Mode)
{
   using namespace math_kernels;
   switch (Mode) {
      case MAM::PRESERVE:  return store_rgba8<Linear, MAM::PRESERVE, Strict, Ops>;
      case MAM::COMPONENT: return store_rgba8<Linear, MAM::COMPONENT, Strict, Ops>;
      default:             return store_rgba8<Linear, MAM::OPAQUE, Strict, Ops>;
   }
}

//********************************************************************************************************************
// Bind the instruction once per worker, then reuse its source pointers for each strip of each row.

template<class Ops, bool Strict, bool InBounds>
static bool math_draw_rows(const math_evaluator &Eval, const filter_render_context &Render,
   const TClipRectangle<double> &Sub, const TClipRectangle<int> &Clip, bool Full, float *Dest,
   std::ptrdiff_t Stride, objBitmap *Bitmap)
{
   using namespace math_kernels;

   const bool image = (Eval.Mode IS FOM::IMAGE) or (Eval.Mode IS FOM::HDR);
   const auto mode = Eval.AlphaMode;
   const auto encode = Eval.Linear ? math_select_encoder<Ops, Strict, true>(mode) :
      math_select_encoder<Ops, Strict, false>(mode);
   const bool preserve = image and (mode IS MAM::PRESERVE);
   const auto &inv = Render.Inverse;
   std::atomic<bool> failed = false;

   row_kernel direct = nullptr;
   if (InBounds and (not Strict) and (Eval.Mode IS FOM::SCALAR)) {
      direct = select_row<Ops>(Eval.Operator);
      for (int i = 0; i < Eval.Arity; i++) {
         const auto view = Eval.Operands[i].View;
         if (view and (view->Format != filter_surface_format::SCALAR_F32)) direct = nullptr;
      }
   }

   // On small direct rows the barrier costs more than a second worker saves.
   const bool small = direct and (size_t(Clip.width()) * Clip.height() <= 64 * 1024);
   const int workers = small ? 1 : filter_row_workers(Clip.width(), Clip.height());
   filter_rows_limited(Clip.width(), Clip.top, Clip.bottom, [&](int StartY, int EndY) {
      math_input_strip input[3];
      strip result[4], alpha;
      inputs args[4];
      kernel run[4];
      colours output;
      for (int i = 0; i < Eval.Arity; i++) input[i].bind(Eval.Operands[i], Eval.Read);
      auto &a = input[0].Lane, &b = input[1].Lane, &c = input[2].Lane;
      if (preserve and (not Eval.Operands[0].View)) {
         std::fill_n(alpha.Data, STRIP_WIDTH, Eval.Operands[0].Constant.Alpha);
      }

      int lanes = 1;
      output.fill(result[0].Data);
      if (Eval.Kind IS math_kind::COMPONENTWISE) {
         // Scalar sources and uniform constants can share a single result across all output channels.
         for (int i = 0; i < Eval.Arity; i++) {
            const auto &lane = input[i].Lane;
            for (int j = 1; j < Eval.Lanes; j++) {
               if ((lane[j].Data != lane[0].Data) or
                   (std::bit_cast<uint64_t>(lane[j].Value) != std::bit_cast<uint64_t>(lane[0].Value))) {
                  lanes = Eval.Lanes;
               }
            }
         }
         for (int j = 0; j < lanes; j++) {
            args[j] = { a[j], b[j], c[j] };
            output[j] = result[j].Data;
         }
      }
      else if (Eval.Kind IS math_kind::TIME) {
         lanes = Eval.Lanes;
         for (int j = 0; j < lanes; j++) {
            args[j] = { { nullptr, Eval.Time[j] } };
            output[j] = result[j].Data;
         }
      }
      else if (Eval.Kind IS math_kind::POSITION) {
         lanes = 2;
         args[0] = { {}, { nullptr, Eval.PositionX[0] }, {}, { nullptr, Eval.PositionX[2] } };
         args[1] = { {}, { nullptr, Eval.PositionY[0] }, {}, { nullptr, Eval.PositionY[2] } };
      }
      else if (Eval.Kind IS math_kind::PACK) args[0] = { a[0], b[0] };
      else args[0] = { a[0], a[1], b[0], b[1] };

      if (Eval.Pair) {
         output[1] = result[1].Data;
         output[2] = result[2].Data;
         std::fill_n(result[2].Data, STRIP_WIDTH, 0.0);
      }

      bool invalid = true;
      for (int j = 0; j < lanes; j++) {
         run[j] = prepare<Ops>(Eval.Operator, args[j]);
         if (run[j] != invalid_strip) invalid = false;
      }

      for (int y = StartY; y < EndY; y++) {
         if (Strict and failed.load(std::memory_order_relaxed)) return;
         int left = Clip.left, right = Clip.right;
         if (not Full) {
            const double sy = double(y) + 0.5;
            intersect_filter_axis(inv.sx, inv.shx * sy, inv.tx, Sub.left, Sub.right, left, right);
            intersect_filter_axis(inv.shy, inv.sy * sy, inv.ty, Sub.top, Sub.bottom, left, right);
            if (left >= right) continue;
         }
         if (Strict and invalid) { failed.store(true, std::memory_order_relaxed); return; }

         if (Eval.Kind IS math_kind::POSITION) {
            const double sy = double(Render.VectorClip.top + y) + 0.5;
            args[0].C.Value = Eval.PositionX[1] * sy;
            args[1].C.Value = Eval.PositionY[1] * sy;
         }
         for (int i = 0; i < Eval.Arity; i++) {
            if (Eval.Operands[i].View) input[i].begin_row(Eval.Operands[i], y, InBounds);
         }

         auto frow = Dest ? Dest + y * Stride : nullptr;
         auto brow = Bitmap ? Bitmap->Data + std::ptrdiff_t(y) * Bitmap->LineWidth : nullptr;
         if (direct and (not invalid)) {
            rows src = {};
            for (int i = 0; i < Eval.Arity; i++) {
               const auto &op = Eval.Operands[i];
               if (op.View) src[i] = (const float *)input[i].Row + (left + op.DX);
            }
            left += direct(args[0], src, frow + left, right - left);
         }

         for (int x = left; x < right; x += STRIP_WIDTH) {
            const int n = std::min(STRIP_WIDTH, right - x);
            if (Eval.Kind IS math_kind::POSITION) {
               args[0].A.Value = args[1].A.Value = double(Render.VectorClip.left + x) + 0.5;
            }
            else if ((not invalid) or preserve) {
               for (int i = 0; i < Eval.Arity; i++) {
                  const auto &op = Eval.Operands[i];
                  if (op.View) {
                     auto opacity = (preserve and (i IS 0)) ? alpha.Data : nullptr;
                     input[i].load<Ops, InBounds>(op, Eval.Read, x, n, opacity);
                  }
               }
            }

            for (int j = 0; j < lanes; j++) run[j](args[j], result[j].Data, result[1].Data, n);
            if (Eval.PartialCells) {
               adjust_position_edges(result[0].Data, n, Eval.PositionX[0], 0);
               adjust_position_edges(result[1].Data, n, 0, Eval.PositionY[1]);
            }

            bool error = false;
            if (Eval.Mode IS FOM::HDR) {
               for (int i=0; i < n; ++i) {
                  const double opacity = preserve ? alpha.Data[i] : (mode IS MAM::OPAQUE ? 1.0 : output[3][i]);
                  store_hdr_f32(frow + 4 * (x + i), output[0][i], output[1][i], output[2][i], opacity, error);
               }
            }
            else if (image) encode(output, alpha.Data, brow + 4 * x, n, Eval.Offset, error);
            else if (Eval.Mode IS FOM::VECTOR) {
               store_vector_f32<Strict, Ops>(output[0], output[1], frow + 2 * x, n, error);
            }
            else store_scalar_f32<Strict, Ops>(output[0], frow + x, n, error);
            if (Strict and error) { failed.store(true, std::memory_order_relaxed); return; }
         }
      }
   }, workers);
   return not failed.load(std::memory_order_relaxed);
}

//********************************************************************************************************************

static ERR draw_math_expression(filter_render_context &, const filter_step &);

/*********************************************************************************************************************

-ACTION-
Draw: Render the mathematical filter effect to the active target surface.

*********************************************************************************************************************/

static ERR MATHFX_Draw(extMathFX *Self, struct acDraw *Args)
{
   kt::Log log;

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   auto &render = *Self->Filter->Render;

   if ((Self->OutputMode IS FOM::SCALAR) and math_vector_result(Self)) {
      if (Self->ExprProgram) {
         log.warning("#%d: Expression produces a vector and cannot be used in SCALAR mode.", Self->UID);
      }
      else {
         log.warning("#%d: Operator '%s' produces a vector and cannot be used in SCALAR mode.", Self->UID,
            glMathOperatorNames[int(Self->Operator)].data());
      }
      return ERR::InvalidValue;
   }
   if (Self->ExprProgram) return draw_math_expression(render, *step);

   const bool hdr = step->Format IS filter_surface_format::RGBA_F32;
   const bool floating = is_float_format(step->Format);
   if ((not floating) and ((not Self->Target) or (Self->Target->BytesPerPixel != 4))) return ERR::InvalidState;

   const bool linear = hdr or (effect_colour_space(Self) IS VCS::LINEAR_RGB);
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

   auto eval = make_math_evaluator(Self, *step, render);

   // Determine the output region.  Both targets use local coordinates positioned at the processing rectangle.

   filter_surface_view target;
   float *dest = nullptr;
   TClipRectangle<int> clip;
   int origin_x, origin_y;
   if (floating) {
      auto error = hdr ? get_hdr_target(Self, target, dest) : get_numeric_target(Self, target, dest);
      if (error != ERR::Okay) return error;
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

   if (not clip.valid()) return ERR::Okay;

   const auto sub = filter_coverage_region(render, step->Subregion);
   bool full = math_full_region(render, *step, clip);
   if ((not full) and (render.Inverse.shx IS 0) and (render.Inverse.shy IS 0)) {
      clip = intersect_subregion_box(render.Inverse, sub, clip);
      if (not clip.valid()) return ERR::Okay;
      full = true;
   }

   const int width = clip.width(), height = clip.height();
   for (int i = 0; i < arity; i++) {
      auto &operand = eval.Operands[i];
      if (bound[i]) {
         operand = bind_math_operand(views[i], Self->Channel, linear, origin_x, origin_y, clip);
         if ((operand.Valid.width() != width) or (operand.Valid.height() != height)) eval.AllInBounds = false;
      }
      else operand.Constant = resolve_math_constant(eval.Read, *constants[i], counts[i]);
   }

   const auto stride = std::ptrdiff_t(target.Stride / sizeof(float));
   if (not floating) {
      const auto &format = *Self->Target->ColourFormat;
      eval.Linear = linear;
      eval.Offset = { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
   }

   auto draw = [&]<class Ops, bool Strict>() {
      const auto rows = eval.AllInBounds ? math_draw_rows<Ops, Strict, true> : math_draw_rows<Ops, Strict, false>;
      return rows(eval, render, sub, clip, full, dest, stride, Self->Target);
   };
   auto dispatch = [&]<class Ops>() {
      if (Self->DomainPolicy IS MDP::ERROR) return draw.operator()<Ops, true>();
      return draw.operator()<Ops, false>();
   };

   bool ok;
#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) ok = dispatch.operator()<math_kernels::avx2>();
   else
#endif
#ifdef KOTUKU_SSE42
      ok = dispatch.operator()<math_kernels::sse42>();
#else
      ok = dispatch.operator()<math_kernels::scalar>();
#endif

   if (not ok) {
      log.warning("#%d: Domain error or non-finite result for operator '%s'.", Self->UID,
         glMathOperatorNames[int(Self->Operator)].data());
      return ERR::OutOfRange;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AlphaMode: Controls output alpha handling when #OutputMode is `IMAGE` or `HDR`.
Lookup: MAM

Defaults to `PRESERVE`.  Ignored when #OutputMode is `SCALAR` or `VECTOR`.

*********************************************************************************************************************/

static ERR MATHFX_SET_AlphaMode(extMathFX *Self, MAM Value)
{
   if (Self->AlphaMode != Value) {
      Self->AlphaMode = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Channel: Selects the scalar channel extracted from colour inputs.
Lookup: MCH

Defaults to `LUMINANCE`.  Ignored for numerical (`SCALAR_F32` / `VECTOR_F32`) inputs and for direct colour operations
in `IMAGE` mode.

*********************************************************************************************************************/

static ERR MATHFX_SET_Channel(extMathFX *Self, MCH Value)
{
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
   if (Self->DomainPolicy != Value) {
      Self->DomainPolicy = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Expression: A scalar or vector formula that takes precedence over #Operator.

The case-sensitive names `a`, `b` and `c` read the three operands, including their constant fallbacks.  The names
`u` and `v` give the normalised pixel centre as for `POSITION`.  The name `time` reads @VectorScene.Time in seconds
without scaling.  Constants include `pi`, `tau` and `e`.  Power (`^`) associates to the right and precedes unary
negation.  Functions use GLSL argument order, including `step(edge, x)` and `smoothstep(low, high, x)`.

The name `pos` is the vector `(u, v)`.  Create other vectors with `vec2(x, y)` or `vec2(s)`, and select components
with `.x`, `.y`, `.xx`, `.xy`, `.yx` or `.yy`.  The functions `dot`, `length` and `distance` return scalars, while
`normalise` (or `normalize`) returns a vector.  All other operators and functions apply to each component of a
vector, repeating a scalar where the two are mixed.

The formula determines how each operand is read:

<list type="bullet">
<li>An operand that is not combined with a vector is read one output component at a time.</li>
<li>An operand combined with a vector supplies `(x, y)`.  A scalar source, single constant or colour #Channel is
repeated as `(s, s)`.</li>
<li>An operand given directly to a component selector, `dot`, `length`, `distance` or `normalise` also supplies
`(x, y)`, but a single value is read as `(s, 0)`.  This rule takes precedence if both apply.</li>
<li>An argument of `vec2(x, y)` is read as a scalar.  The formula is rejected if the same operand is also used as a
vector.  Select a component instead, as in `vec2(a.x, a.y)`.</li>
</list>

A vector result requires an #OutputMode other than `SCALAR`.  Colour output stores `(x, y, 0)`, and an #AlphaMode of
`COMPONENT` is treated as `OPAQUE`.

Both branches of a conditional are evaluated.  With #DomainPolicy set to `ERROR`, any non-finite intermediate
fails the draw.  With `ZERO`, intermediate values remain in double precision and invalid results become zero at
the output.  For instance, `select(0, 1/0, 5)` returns 5 under `ZERO` and fails under `ERROR`.

Assigning an empty or blank string restores #Operator.  Invalid assignments leave the previous formula in effect
and set #ExpressionError.  See the XVG Reference Manual for the language and complexity limits.

*********************************************************************************************************************/

static ERR MATHFX_GET_Expression(extMathFX *Self, std::string_view &Value)
{
   Value = Self->ExpressionText;
   return ERR::Okay;
}

static ERR MATHFX_SET_Expression(extMathFX *Self, const std::string_view &Value)
{
   std::shared_ptr<math_expr::program> program;
   if ((Value.size() > math_expr::MAX_SOURCE) or (Value.find_first_not_of(" \t\r\n\f\v") != Value.npos)) {
      program = std::make_shared<math_expr::program>();
      std::string diagnostic;
      if (auto error = math_expr::compile(Value, *program, diagnostic); error != ERR::Okay) {
         Self->ExpressionError = std::move(diagnostic);
         return error;
      }
   }

   const auto previous = describe_mathfx(Self);
   const bool third = math_input_active(Self, 0);
   Self->ExpressionText = program ? Value : std::string_view{};
   Self->ExprProgram = std::move(program);
   Self->ExpressionError.clear();

   const bool clock = (not Self->ExprProgram) and (Self->Operator IS MTH::TIME);
   if (not Self->ValueASet) Self->ValueA[0] = clock ? 1.0 : 0.0;
   if (not Self->ValueBSet) Self->ValueB[0] = clock ? 0.0 : 1.0;

   const auto current = describe_mathfx(Self);
   if (Self->Filter and ((previous.ActivePrimary != current.ActivePrimary) or
       (previous.ActiveSecondary != current.ActiveSecondary) or (third != math_input_active(Self, 0)) or
       (previous.TimeKey != current.TimeKey))) Self->Filter->GraphRevision++;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ExpressionError: The diagnostic from the last failed #Expression assignment, including a one-based byte position.

A successful assignment clears this string.

*********************************************************************************************************************/

static ERR MATHFX_GET_ExpressionError(extMathFX *Self, std::string_view &Value)
{
   Value = Self->ExpressionError;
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
   if (Self->Operator != Value) {
      const bool arity_changed = math_operator_arity(Self->Operator) != math_operator_arity(Value);

      Self->Operator = Value;
      if (Self->ExprProgram) return ERR::Okay;

      // Keep explicit constants even when they were assigned before Operator.
      if (not Self->ValueASet) Self->ValueA[0] = (Value IS MTH::TIME) ? 1.0 : 0.0;
      if (not Self->ValueBSet) Self->ValueB[0] = (Value IS MTH::TIME) ? 0.0 : 1.0;
      if (arity_changed and Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects the output surface format (`SCALAR`, `VECTOR`, `IMAGE` or `HDR`).
Lookup: FOM

Defaults to `SCALAR` (`HEIGHT`), producing a single-component `SCALAR_F32` surface.  `IMAGE` follows
@VectorFilter.Precision.  `HDR` always stores straight linear colour in `RGBA_F32`.  Both read floating-point colour
directly.  Floating-point output preserves RGB outside zero to one and clamps alpha to this range.
`NATIVE` is rejected with `ERR::OutOfRange`.

*********************************************************************************************************************/

static ERR MATHFX_SET_OutputMode(extMathFX *Self, FOM Value)
{
   if ((Value != FOM::SCALAR) and (Value != FOM::VECTOR) and (Value != FOM::IMAGE) and (Value != FOM::HDR)) {
      return ERR::OutOfRange;
   }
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

   return ERR::NoSupport;
}

/*********************************************************************************************************************

-FIELD-
ValueA: Constant fallback for operand A when `SourceType` is `NONE`.

Accepts one to four finite doubles.  Defaults to `{ 0.0 }`, or `{ 1.0 }` for `TIME`.

*********************************************************************************************************************/

static ERR MATHFX_GET_ValueA(extMathFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->ValueA.data(), Self->ValueACount);
   return ERR::Okay;
}

static ERR MATHFX_SET_ValueA(extMathFX *Self, std::span<const double> &Array)
{
   auto error = math_set_constant(Self, Array, Self->ValueA, Self->ValueACount);
   if (error IS ERR::Okay) Self->ValueASet = true;
   return error;
}

/*********************************************************************************************************************

-FIELD-
ValueB: Constant fallback for operand B when `MixType` is `NONE`.

Accepts one to four finite doubles.  Defaults to `{ 1.0 }`, or `{ 0.0 }` for `TIME`.

*********************************************************************************************************************/

static ERR MATHFX_GET_ValueB(extMathFX *Self, std::span<double> &Array)
{
   Array = std::span<double>(Self->ValueB.data(), Self->ValueBCount);
   return ERR::Okay;
}

static ERR MATHFX_SET_ValueB(extMathFX *Self, std::span<const double> &Array)
{
   auto error = math_set_constant(Self, Array, Self->ValueB, Self->ValueBCount);
   if (error IS ERR::Okay) Self->ValueBSet = true;
   return error;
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

   const auto expr = Effect.ExprProgram.get();
   if (expr) Element.attribute("expression", Effect.ExpressionText);
   else if (Effect.Operator != MTH::ADD) Element.attribute("operator", glMathOperatorNames[int(Effect.Operator)]);

   auto write_value = [&](std::string_view Name, const std::array<double, 4> &Value, uint8_t Count,
      double Default) {
      if ((Count IS 1) and (Value[0] IS Default)) return;
      Element.list(Name, std::span<const double>(Value.data(), Count));
   };

   const bool clock = (not expr) and (Effect.Operator IS MTH::TIME);
   if ((not expr) or expr->UsesA) write_value("valueA", Effect.ValueA, Effect.ValueACount, clock ? 1.0 : 0.0);
   if ((not expr) or expr->UsesB) write_value("valueB", Effect.ValueB, Effect.ValueBCount, clock ? 0.0 : 1.0);
   if ((not expr) or expr->UsesC) write_value("valueC", Effect.ValueC, Effect.ValueCCount, 0.5);

   if (Effect.OutputMode IS FOM::VECTOR) Element.attribute("xvg:outputMode", "vector");
   else if (Effect.OutputMode IS FOM::HDR) Element.attribute("xvg:outputMode", "hdr");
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
   { "Expression",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, MATHFX_GET_Expression, MATHFX_SET_Expression },
   { "ExpressionError", FDF_VIRTUAL|FDF_CPPSTRING|FDF_R, MATHFX_GET_ExpressionError },
   { "Third",           FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, MATHFX_GET_Third, MATHFX_SET_Third,
      CLASSID::FILTEREFFECT },
   { "ThirdType",       FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, MATHFX_GET_ThirdType, MATHFX_SET_ThirdType,
      &clMathFXVSF },
   { "ValueA",          FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, MATHFX_GET_ValueA, MATHFX_SET_ValueA },
   { "ValueB",          FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, MATHFX_GET_ValueB, MATHFX_SET_ValueB },
   { "ValueC",          FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, MATHFX_GET_ValueC, MATHFX_SET_ValueC },
   { "XMLDef",          FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_mathfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::MATHFX),
      fl::Name("MathFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clMathFXActions),
      fl::Fields(clMathFXFields),
      fl::Size(sizeof(extMathFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_mathfx(const extFilterEffect *Effect)
{
   const auto math = (const extMathFX *)Effect;
   const int arity = math_operator_arity(math->Operator);
   const auto expr = math->ExprProgram.get();
   const bool primary = expr ? expr->UsesA : arity >= 1;
   const bool secondary = expr ? expr->UsesB : arity >= 2;
   const bool clock = expr ? expr->UsesTime : math->Operator IS MTH::TIME;
   return {
      .Inputs = secondary ? filter_inputs::DUAL : (primary ? filter_inputs::SINGLE : filter_inputs::GENERATOR),
      .Primary = filter_input_kind::ANY,
      .Format = math_output_format(math->OutputMode),
      .SupportsHDR = true,
      .ExplicitColourFormat = math->OutputMode IS FOM::HDR,
      .Secondary = filter_input_kind::ANY,
      .ActivePrimary = primary,
      .ActiveSecondary = secondary,
      .PrimaryOptional = true,
      .SecondaryOptional = true,
      .TimeKey = clock ? +[](const extFilterEffect *, double Time) { return Time; } : nullptr,
      .LocalCoordinates = (math->DomainPolicy != MDP::ERROR),
      .WritesFullTarget = true,
      .StrictErrors = math->DomainPolicy IS MDP::ERROR
   };
}

//********************************************************************************************************************

#include "filter_math_fusion.cpp"

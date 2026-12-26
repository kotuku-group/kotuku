/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
BlurFX: Applies a Gaussian blur effect to an input source.

The BlurFX class performs a Gaussian blur, or approximation thereof, on the input source.  The Gaussian blur kernel
is an approximation of the normalized convolution `G(x,y) = H(x)I(y)` where `H(x) = exp(-x2/ (2s2)) / sqrt(2* pi*s2)`
and `I(y) = exp(-y2/ (2t2)) / sqrt(2* pi*t2)` with 's' being the standard deviation in the x direction and 't' being
the standard deviation in the y direction, as specified by #SX and #SY.

If both #SX and #SY are zero, the effect copies its input.  With @VectorFilter.Precision set to `HDR`, image
blurs use a separable Gaussian in linear light.  Each axis extends to three standard deviations, up to 254 pixels.
The blur weights colour by alpha and returns straight colour, preserving highlights above one.

The blur is not restricted to whole pixels.  It changes continuously with the standard deviation and the display
scale, so a blur that covers less than a pixel still softens the input.

#SX and #SY accept parameter maps through @FilterEffect.SetKey() or xvg:param child elements.  Both axes use the
same destination pixel's mapped values, so the blur can vary across an image.  The mapped blur has a work limit
of 1 Gi source taps per draw.

-END-

W3C: Frequently this operation will take place on alpha-only images, such as that produced by the built-in input,
SourceAlpha.  The implementation may notice this and optimize the single channel case. If the input has infinite
extent and is constant (e.g  FillPaint where the fill is a solid color), this operation has no effect. If the input
has infinite extent and the filter result is the input to an feTile, the filter is evaluated with periodic boundary
conditions.

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"

static constexpr uint16_t glStackBlurMul[255] =
{
  512,512,456,512,328,456,335,512,405,328,271,456,388,335,292,512,
  454,405,364,328,298,271,496,456,420,388,360,335,312,292,273,512,
  482,454,428,405,383,364,345,328,312,298,284,271,259,496,475,456,
  437,420,404,388,374,360,347,335,323,312,302,292,282,273,265,512,
  497,482,468,454,441,428,417,405,394,383,373,364,354,345,337,328,
  320,312,305,298,291,284,278,271,265,259,507,496,485,475,465,456,
  446,437,428,420,412,404,396,388,381,374,367,360,354,347,341,335,
  329,323,318,312,307,302,297,292,287,282,278,273,269,265,261,512,
  505,497,489,482,475,468,461,454,447,441,435,428,422,417,411,405,
  399,394,389,383,378,373,368,364,359,354,350,345,341,337,332,328,
  324,320,316,312,309,305,301,298,294,291,287,284,281,278,274,271,
  268,265,262,259,257,507,501,496,491,485,480,475,470,465,460,456,
  451,446,442,437,433,428,424,420,416,412,408,404,400,396,392,388,
  385,381,377,374,370,367,363,360,357,354,350,347,344,341,338,335,
  332,329,326,323,320,318,315,312,310,307,304,302,299,297,294,292,
  289,287,285,282,280,278,275,273,271,269,267,265,263,261,259
};

static constexpr uint8_t glStackBlurShr[255] =
{
    9, 11, 12, 13, 13, 14, 14, 15, 15, 15, 15, 16, 16, 16, 16, 17,
   17, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 18, 18, 18, 19,
   19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 20, 20, 20,
   20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 21,
   21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
   21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22,
   22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22,
   22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 23,
   23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
   23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
   23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
   23, 23, 23, 23, 23, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24,
   24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24,
   24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24,
   24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24,
   24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24
};

constexpr double MIN_BLUR_RADIUS = 0.5 / 256.0; // Below this, the blend weight rounds to zero
constexpr int MAX_BLUR_RADIUS = 254;            // Limited by the size of the stack blur tables

enum blur_param : uint16_t { BLUR_PARAM_SX, BLUR_PARAM_SY };

static constexpr std::array glBlurParams {
   filter_param_desc { "SX", "sx", BLUR_PARAM_SX,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0,
      std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "SY", "sy", BLUR_PARAM_SY,
      filter_param_kind::DOUBLE, filter_param_cadence::PIXEL, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP }
};

static constexpr size_t BLUR_MAX_MAPPED_WORK = 1024u * 1024u * 1024u;

class extBlurFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::BLURFX;
   static constexpr CSTRING CLASS_NAME = "BlurFX";
   using create = kt::Create<extBlurFX>;

   double SX = 0, SY = 0;
   FEM EdgeMode = FEM::TRANSPARENT;
   FOM OutputMode = FOM::IMAGE;

   filter_effect_extension Extension { .Params = glBlurParams };

   extBlurFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   std::pair<double, double> radius_scales() const {
      const auto &render = *Filter->Render;
      const auto [unit_x, unit_y] = render.primitive_scales(true);
      const double scale = 2.0 * render.ToScene.scale();
      return { unit_x * scale, unit_y * scale };
   }

   // Computes the stack blur radius of each axis in bitmap pixels.  The radius is twice the standard deviation.

   void radii(double &RX, double &RY) const {
      const auto &render = *Filter->Render;
      const auto [unit_x, unit_y] = render.primitive_scales(true);
      const double scale = render.ToScene.scale();
      RX = SX * unit_x * 2 * scale;
      RY = SY * unit_y * 2 * scale;
   }

   filter_sampling sampling(bool HDR) const {
      double x, y;
      radii(x, y);
      const bool mapped = has_param_maps(this);
      if (mapped) {
         const auto [scale_x, scale_y] = radius_scales();
         const auto max_radius = [&](blur_param ID, double Constant, double Scale) {
            if (const auto map = active_filter_param(this, ID)) {
               return std::max({ Constant, map->Min.Value * Scale, map->Max.Value * Scale });
            }
            return Constant;
         };
         x = max_radius(BLUR_PARAM_SX, x, scale_x);
         y = max_radius(BLUR_PARAM_SY, y, scale_y);
      }
      if ((not std::isfinite(x)) or (not std::isfinite(y))) return { filter_access::BOUNDED, x, y };
      if (HDR) {
         // The stored radii are twice sigma.  A Gaussian needs three sigma on either side.
         x *= 1.5;
         y *= 1.5;
      }
      if (EdgeMode != FEM::TRANSPARENT) {
         const auto active = [&](double Radius) {
            return (HDR or (OutputMode IS FOM::HEIGHT)) ? Radius > 0 : Radius >= MIN_BLUR_RADIUS;
         };
         return { filter_access::FULL_INPUT, active(x) ? filter_sampling::UNBOUNDED : 0,
            active(y) ? filter_sampling::UNBOUNDED : 0, mapped };
      }
      return { filter_access::BOUNDED, std::ceil(std::clamp(x, 0.0, double(MAX_BLUR_RADIUS))) + 1,
         std::ceil(std::clamp(y, 0.0, double(MAX_BLUR_RADIUS))) + 1 };
   }
};

//********************************************************************************************************************

struct blur_edge {
   int Start, End;
   FEM Mode;

   int address(int64_t Index) const {
      return filter_edge_index(Index, Start, End, Mode);
   }
};

//********************************************************************************************************************
// SSE2 implementation of the stack blur pass.  The algorithm is identical to the scalar version below, but the
// per-channel running sums are held in packed 32-bit lanes so that all four channels advance per operation.  All
// arithmetic is integral, so the output is bit-identical to the scalar path.  Channel byte order is irrelevant
// because every channel is processed independently and identically.

#ifdef FILTER_SSE2

inline uint32_t blur_read32(const uint8_t *Pixel)
{
   uint32_t v;
   memcpy(&v, Pixel, 4);
   return v;
}

inline void blur_write32(uint8_t *Pixel, uint32_t Value)
{
   memcpy(Pixel, &Value, 4);
}

// Spread the four bytes of a pixel into 32-bit lanes, and vice versa.  Packing truncates each lane to its lowest
// byte, matching the scalar code's uint8_t assignment.

inline __m128i blur_unpack(uint32_t Pixel)
{
   auto v = _mm_cvtsi32_si128(int(Pixel));
   v = _mm_unpacklo_epi8(v, _mm_setzero_si128());
   return _mm_unpacklo_epi16(v, _mm_setzero_si128());
}

inline uint32_t blur_pack(__m128i Value)
{
   Value = _mm_and_si128(Value, _mm_set1_epi32(0xff));
   Value = _mm_packs_epi32(Value, Value);
   Value = _mm_packus_epi16(Value, Value);
   return uint32_t(_mm_cvtsi128_si32(Value));
}

// 32-bit low multiply; _mm_mullo_epi32 requires SSE4.1 so it is emulated with paired 32x32->64 multiplies.

inline __m128i blur_mullo32(__m128i A, __m128i B)
{
   auto even = _mm_mul_epu32(A, B);
   auto odd  = _mm_mul_epu32(_mm_srli_si128(A, 4), _mm_srli_si128(B, 4));
   return _mm_unpacklo_epi32(_mm_shuffle_epi32(even, _MM_SHUFFLE(0, 0, 2, 0)),
                             _mm_shuffle_epi32(odd, _MM_SHUFFLE(0, 0, 2, 0)));
}

// One full stack blur pass over an axis.  The horizontal pass walks lines of `Count` pixels stepping 4 bytes at a
// time; the vertical pass swaps the roles of LineStep and PixelStep so that lines become columns.

static void stack_blur_axis(const uint8_t *InData, uint8_t *OutData, int LineStep, int PixelStep,
   int Lines, int Count, int Radius, uint32_t MulSum, uint32_t ShrSum, const blur_edge &Edge)
{
   const uint32_t div = (Radius * 2) + 1;
   std::array<uint32_t, MAX_BLUR_RADIUS * 2 + 1> stack;

   const auto mul = _mm_set1_epi32(int(MulSum));
   const auto shr = _mm_cvtsi32_si128(int(ShrSum));

   for (int line=0; line < Lines; line++) {
      const uint8_t *line_in = InData + (LineStep * line);
      uint8_t *line_out = OutData + (LineStep * line);

      auto sum     = _mm_setzero_si128();
      auto sum_in  = _mm_setzero_si128();
      auto sum_out = _mm_setzero_si128();

      auto sample = [&](int64_t Index) {
         const int i = Edge.address(Index);
         return (i < 0) ? uint32_t(0) : blur_read32(line_in + (std::ptrdiff_t(i) * PixelStep));
      };

      for (int i=-Radius; i <= Radius; i++) {
         const auto px = sample(i);
         stack[i + Radius] = px;
         const auto v = blur_unpack(px);
         sum = _mm_add_epi32(sum, blur_mullo32(v, _mm_set1_epi32(Radius + 1 - std::abs(i))));
         if (i <= 0) sum_out = _mm_add_epi32(sum_out, v);
         else sum_in = _mm_add_epi32(sum_in, v);
      }

      uint32_t stack_ptr = Radius;
      for (int i=0; i < Count; i++) {
         const auto blurred = blur_pack(_mm_srl_epi32(blur_mullo32(sum, mul), shr));
         blur_write32(line_out + (std::ptrdiff_t(i) * PixelStep), blurred);

         sum = _mm_sub_epi32(sum, sum_out);

         uint32_t stack_start = stack_ptr + div - Radius;
         if (stack_start >= div) stack_start -= div;
         sum_out = _mm_sub_epi32(sum_out, blur_unpack(stack[stack_start]));

         const auto px = sample(int64_t(i) + Radius + 1);
         stack[stack_start] = px;
         sum_in = _mm_add_epi32(sum_in, blur_unpack(px));
         sum    = _mm_add_epi32(sum, sum_in);

         ++stack_ptr;
         if (stack_ptr >= div) stack_ptr = 0;
         const auto sv = blur_unpack(stack[stack_ptr]);
         sum_out = _mm_add_epi32(sum_out, sv);
         sum_in  = _mm_sub_epi32(sum_in, sv);
      }
   }
}

//********************************************************************************************************************
// Scalar implementation of the stack blur pass, with the same interface and output as the SSE2 version.

#else

static const uint8_t BLUR_ZERO[4] = { 0, 0, 0, 0 }; // Transparent pixel for samples outside of the line

static void stack_blur_axis(const uint8_t *InData, uint8_t *OutData, int LineStep, int PixelStep,
   int Lines, int Count, int Radius, uint32_t MulSum, uint32_t ShrSum, const blur_edge &Edge)
{
   const uint32_t div = (Radius * 2) + 1;
   std::array<std::array<uint8_t, 4>, MAX_BLUR_RADIUS * 2 + 1> stack;

   for (int line=0; line < Lines; line++) {
      const uint8_t *line_in = InData + (LineStep * line);
      uint8_t *line_out = OutData + (LineStep * line);

      uint32_t sum[4] = { 0, 0, 0, 0 }, sum_in[4] = { 0, 0, 0, 0 }, sum_out[4] = { 0, 0, 0, 0 };

      auto sample = [&](int64_t Index) {
         const int i = Edge.address(Index);
         return (i < 0) ? BLUR_ZERO : line_in + (std::ptrdiff_t(i) * PixelStep);
      };

      for (int i=-Radius; i <= Radius; i++) {
         const auto in = sample(i);
         const int weight = Radius + 1 - std::abs(i);
         for (int c=0; c < 4; c++) {
            stack[i + Radius][c] = in[c];
            sum[c] += in[c] * weight;
            if (i <= 0) sum_out[c] += in[c];
            else sum_in[c] += in[c];
         }
      }

      uint32_t stack_ptr = Radius;
      for (int i=0; i < Count; i++) {
         auto dst = line_out + (std::ptrdiff_t(i) * PixelStep);
         for (int c=0; c < 4; c++) dst[c] = uint8_t((sum[c] * MulSum) >> ShrSum);

         uint32_t stack_start = stack_ptr + div - Radius;
         if (stack_start >= div) stack_start -= div;
         auto &start = stack[stack_start];

         const auto in = sample(int64_t(i) + Radius + 1);

         for (int c=0; c < 4; c++) {
            sum[c]     -= sum_out[c];
            sum_out[c] -= start[c];
            start[c]    = in[c];
            sum_in[c]  += in[c];
            sum[c]     += sum_in[c];
         }

         ++stack_ptr;
         if (stack_ptr >= div) stack_ptr = 0;
         auto &next = stack[stack_ptr];

         for (int c=0; c < 4; c++) {
            sum_out[c] += next[c];
            sum_in[c]  -= next[c];
         }
      }
   }
}

#endif

//********************************************************************************************************************
// Blurs one axis of a Width x Height region with a fractional Radius.  The stack blur only supports integral radii,
// so the results of the two nearest radii are blended according to the fraction.  This keeps the blur continuous as
// the radius changes, so that a magnified graphic is blurred in proportion and small radii are not lost to
// truncation.  A radius below 1 is blended with the unblurred input.
//
// Transparent addressing also allows InData and OutData to refer to the same region.


static ERR blur_axis(extBlurFX *Effect, const uint8_t *InData, uint8_t *OutData, uint8_t *&Temp,
   int Width, int Height, int Stride, bool Vertical, double Radius, const blur_edge &Edge)
{
   const int line_step  = Vertical ? 4 : Stride;
   const int pixel_step = Vertical ? Stride : 4;
   const int lines      = Vertical ? Width : Height;
   const int count      = Vertical ? Height : Width;

   auto stack_blur = [&](const uint8_t *Src, uint8_t *Dest, int R) {
      stack_blur_axis(Src, Dest, line_step, pixel_step, lines, count, R,
         glStackBlurMul[R], glStackBlurShr[R], Edge);
   };

   if (Radius > MAX_BLUR_RADIUS) Radius = MAX_BLUR_RADIUS;
   const int lower  = int(Radius);
   const int weight = int(std::lround((Radius - lower) * 256.0)); // Weight of the upper radius, out of 256

   if (weight >= 256) {
      stack_blur(InData, OutData, lower + 1);
      return ERR::Okay;
   }

   uint8_t *upper = nullptr;
   if (weight > 0) { // The upper radius is rendered first because the lower pass may overwrite InData
      if (not Temp) {
         if (auto error = get_filter_scratch(Effect, size_t(Stride) * Height, Temp); error != ERR::Okay) return error;
      }
      upper = Temp;
      stack_blur(InData, upper, lower + 1);
   }

   if ((lower > 0) or (Edge.Mode != FEM::TRANSPARENT)) stack_blur(InData, OutData, lower);
   else if (InData != OutData) {
      for (int y=0; y < Height; y++) copymem(InData + (y * Stride), OutData + (y * Stride), Width * 4);
   }

   if (upper) {
      for (int y=0; y < Height; y++) {
         auto dst = OutData + (y * Stride);
         auto src = upper + (y * Stride);
         for (int i=0; i < Width * 4; i++) {
            dst[i] = uint8_t(dst[i] + ((((int(src[i]) - int(dst[i])) * weight) + 128) >> 8));
         }
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Each half of the native float kernel has weights that change by one across the window. Keep cumulative sums
// on two stacks so expiring a sample drops its contribution without subtracting it from a running total.

template<bool Ascending, int Lanes> class blur_weighted_window {
   using block = std::array<float, Lanes>;
   using sums = std::array<double, Lanes>;
   struct entry {
      block Sample;
      sums Sum, Weighted;
   };

   std::array<entry, MAX_BLUR_RADIUS + 1> Front;
   std::array<block, MAX_BLUR_RADIUS + 1> Back;
   int FrontCount = 0, BackCount = 0;
   sums BackSum = {}, BackWeighted = {};

   public:
   void push(const block &Samples) {
      for (int k=0; k < Lanes; ++k) {
         BackSum[k] += Samples[k];
         BackWeighted[k] += Ascending ? double(BackCount + 1) * Samples[k] : BackSum[k];
      }
      Back[BackCount++] = Samples;
   }

   const block & pop() {
      if (not FrontCount) {
         sums sum = {}, weighted = {};
         while (BackCount) {
            const auto &sample = Back[--BackCount];
            for (int k=0; k < Lanes; ++k) {
               sum[k] += sample[k];
               weighted[k] += Ascending ? sum[k] : double(FrontCount + 1) * sample[k];
            }
            Front[FrontCount++] = { sample, sum, weighted };
         }
         BackSum = BackWeighted = {};
      }
      return Front[--FrontCount].Sample;
   }

   double weighted_sum(int Lane) const {
      if (not FrontCount) return BackWeighted[Lane];
      const auto &front = Front[FrontCount - 1];
      // Appending the second stack increases the weights on one side by the length of the other side.
      const double offset = Ascending ? FrontCount * BackSum[Lane] : BackCount * front.Sum[Lane];
      return front.Weighted[Lane] + BackWeighted[Lane] + offset;
   }
};

template<int Lanes> struct blur_native_window {
   using block = std::array<float, Lanes>;
   blur_weighted_window<true, Lanes> Left;
   blur_weighted_window<false, Lanes> Right;

   void insert(const block &Samples, int Offset, int) {
      if (Offset <= 0) Left.push(Samples);
      else Right.push(Samples);
   }

   void advance(const block &, const block &, const block &Samples, int Radius) {
      Left.pop();
      if (Radius) {
         Left.push(Right.pop());
         Right.push(Samples);
      }
      else Left.push(Samples);
   }

   double value(int Lane, double Scale) const {
      return (Left.weighted_sum(Lane) + Right.weighted_sum(Lane)) * Scale;
   }
};

//********************************************************************************************************************

constexpr int BLUR_STRIP_WIDTH = 8;

#ifdef KOTUKU_AVX2
KOTUKU_TARGET_AVX2 static inline void advance_height_strip(double *Sum, double *Left, double *Right,
   const float *Old, const float *Middle, const float *Next)
{
   for (int k=0; k < BLUR_STRIP_WIDTH; k += 4) {
      auto left = _mm256_loadu_pd(Left + k);
      auto right = _mm256_add_pd(_mm256_loadu_pd(Right + k), _mm256_cvtps_pd(_mm_loadu_ps(Next + k)));
      auto sum = _mm256_sub_pd(_mm256_loadu_pd(Sum + k), left);
      auto middle = _mm256_cvtps_pd(_mm_loadu_ps(Middle + k));
      left = _mm256_sub_pd(left, _mm256_cvtps_pd(_mm_loadu_ps(Old + k)));
      _mm256_storeu_pd(Sum + k, _mm256_add_pd(sum, right));
      _mm256_storeu_pd(Left + k, _mm256_add_pd(left, middle));
      _mm256_storeu_pd(Right + k, _mm256_sub_pd(right, middle));
   }
}
#endif

template<int Lanes, bool AVX2 = false> struct blur_height_window {
   using block = std::array<float, Lanes>;
   double Sum[Lanes] = {}, Left[Lanes] = {}, Right[Lanes] = {};

   void insert(const block &Samples, int Offset, int Radius) {
      for (int k=0; k < Lanes; ++k) {
         Sum[k] += double(Samples[k]) * (Radius + 1 - std::abs(Offset));
         if (Offset <= 0) Left[k] += Samples[k];
         else Right[k] += Samples[k];
      }
   }

   void advance(const block &Old, const block &Middle, const block &Samples, int) {
#ifdef KOTUKU_AVX2
      if constexpr (AVX2) advance_height_strip(Sum, Left, Right, Old.data(), Middle.data(), Samples.data());
      else
#endif
      for (int k=0; k < Lanes; ++k) {
         Sum[k] -= Left[k];
         Left[k] -= Old[k];
         Right[k] += Samples[k];
         Sum[k] += Right[k];
         Left[k] += Middle[k];
         Right[k] -= Middle[k];
      }
   }

   double value(int Lane, double Scale) const { return std::clamp(Sum[Lane] * Scale, 0.0, 1.0); }
};

//********************************************************************************************************************
// Read one new sample per lane and position.  The smaller triangle consumes the larger triangle's previous
// incoming sample.  Round its normalised result to float before interpolating, as for two separate passes.

template<class Window, bool Fractional, class READ, class WRITE>
static void blur_numeric_strip(const READ &Read, const WRITE &Write, int Count, int Radius, double Blend)
{
   Window lower;
   std::conditional_t<Fractional, Window, std::nullptr_t> upper;
   constexpr int extra = Fractional ? 1 : 0;
   const int reach = Radius + extra;
   const double scale = 1.0 / ((Radius + 1) * (Radius + 1));
   const double upper_scale = 1.0 / ((reach + 1) * (reach + 1));
   constexpr int batch = 128;
   using block = typename Window::block;
   block samples[2 * MAX_BLUR_RADIUS + 1 + batch];
   const int window = 2 * reach + 1;
   Read(-reach, samples, window);
   for (int i=-reach; i <= reach; ++i) {
      const auto &next = samples[i + reach];
      if (std::abs(i) <= Radius) lower.insert(next, i, Radius);
      if constexpr (Fractional) upper.insert(next, i, reach);
   }

   auto store = [&](int I) {
      block output;
      for (size_t k=0; k < output.size(); ++k) {
         output[k] = float(lower.value(k, scale));
         if constexpr (Fractional) output[k] = float(std::lerp(double(output[k]), upper.value(k, upper_scale), Blend));
      }
      Write(I, output);
   };
   store(0);

   // The lower and upper triangles share this window.  Sliding it one batch at a time keeps individual taps
   // contiguous and moves only the overlap needed by the next batch.
   for (int pos=1; pos < Count;) {
      const int n = std::min(batch, Count - pos);
      Read(int64_t(pos) + reach, samples + window, n);
      for (int i=0; i < n; ++i) {
         const auto &middle = samples[i + reach + 1];
         lower.advance(samples[i + extra], middle, samples[i + window - extra], Radius);
         if constexpr (Fractional) upper.advance(samples[i], middle, samples[i + window], reach);
         store(pos + i);
      }
      pos += n;
      if (pos < Count) std::memmove(samples, samples + n, window * sizeof(block));
   }
}

//********************************************************************************************************************

template<class Window, class READ, class WRITE>
static void blur_numeric_line(const READ &Read, const WRITE &Write, int Count, double Radius)
{
   Radius = std::clamp(Radius, 0.0, double(MAX_BLUR_RADIUS));
   const int lower = int(Radius);
   const double blend = Radius - lower;
   if (blend > 0) blur_numeric_strip<Window, true>(Read, Write, Count, lower, blend);
   else blur_numeric_strip<Window, false>(Read, Write, Count, lower, blend);
}

#ifdef KOTUKU_AVX2
template<class READ, class WRITE>
#if defined(__GNUC__)
__attribute__((flatten))
#endif
KOTUKU_TARGET_AVX2 static void blur_columns_avx2(const READ &Read, const WRITE &Write, int Count,
   double Radius, bool HeightMode)
{
   constexpr int lanes = BLUR_STRIP_WIDTH;
   if (HeightMode) blur_numeric_line<blur_height_window<lanes, true>>(Read, Write, Count, Radius);
   else blur_numeric_line<blur_native_window<lanes>>(Read, Write, Count, Radius);
}
#endif

//********************************************************************************************************************

template<class READ>
static void blur_numeric_rows(const READ &Read, float *Dest, int Width, int Rows, int Stride, int Components,
   double Radius, const blur_edge &Edge, bool HeightMode)
{
   filter_rows(Width, 0, Rows, [&](int Start, int End) {
      for (int y=Start; y < End; ++y) {
         auto row = Dest + std::ptrdiff_t(y) * Stride;
         auto sample = [&](int64_t X, std::array<float, 1> *Out, int Count) {
            for (int i=0; i < Count;) {
               const int64_t pos = X + i;
               if ((pos >= std::max(0, Edge.Start)) and (pos < Edge.End)) {
                  const int n = std::min(Count - i, Edge.End - int(pos));
                  Read(int(pos), y, n, [&](int K, float V) { Out[i + K][0] = V; });
                  i += n;
               }
               else {
                  const int x = Edge.address(pos);
                  if (x < 0) Out[i][0] = 0;
                  else Read(x, y, 1, [&](int, float V) { Out[i][0] = V; });
                  ++i;
               }
            }
         };
         auto store = [&](int X, const std::array<float, 1> &Block) { row[std::ptrdiff_t(X) * Components] = Block[0]; };
         if (HeightMode) blur_numeric_line<blur_height_window<1>>(sample, store, Width, Radius);
         else blur_numeric_line<blur_native_window<1>>(sample, store, Width, Radius);
      }
   });
}

//********************************************************************************************************************

template<class READ>
static void blur_numeric_columns(const READ &Read, float *Dest, int Width, int Height, int Stride, int Components,
   double Radius, const blur_edge &Edge, bool HeightMode)
{
   constexpr int lanes = BLUR_STRIP_WIDTH;
   const int strips = Width / lanes + (Width % lanes != 0);
   filter_rows_limited(Height, 0, strips, [&](int Start, int End) {
      for (int strip=Start; strip < End; ++strip) {
         const int x = strip * lanes;
         const int count = std::min(lanes, Width - x);
         auto sample = [&](int64_t Y, std::array<float, lanes> *Out, int Rows) {
            for (int i=0; i < Rows; ++i) {
               const int y = Edge.address(Y + i);
               if (y < 0) Out[i].fill(0);
               else if (count IS lanes) Read(x, y, lanes, Out[i]);
               else Read(x, y, count, Out[i]);
            }
         };
         auto store = [&](int Y, const std::array<float, lanes> &Block) {
            auto row = Dest + std::ptrdiff_t(Y) * Stride + std::ptrdiff_t(x) * Components;
            if (Components IS 1) {
               if (count IS lanes) std::copy(Block.begin(), Block.end(), row);
               else std::copy_n(Block.begin(), count, row);
            }
            else for (int k=0; k < count; ++k) row[k * Components] = Block[k];
         };
#ifdef KOTUKU_AVX2
         if (simd_has_avx2()) {
            blur_columns_avx2(sample, store, Height, Radius, HeightMode);
            continue;
         }
#endif
         if (HeightMode) blur_numeric_line<blur_height_window<lanes>>(sample, store, Height, Radius);
         else blur_numeric_line<blur_native_window<lanes>>(sample, store, Height, Radius);
      }
   }, filter_row_workers(Height, strips, lanes));
}

//********************************************************************************************************************
// Convert the in-bounds part of a row together so alpha extraction and finite checks can be vectorised.

template<class STORE>
static void read_blur_row(const filter_surface_view &Source, int64_t X, int64_t Y, int Count, int Channel,
   int Alpha, const STORE &Store)
{
   if ((Y < Source.Valid.top) or (Y >= Source.Valid.bottom)) {
      for (int k=0; k < Count; ++k) Store(k, 0.0f);
      return;
   }

   const int first = int(std::clamp<int64_t>(Source.Valid.left - X, 0, Count));
   const int end = int(std::clamp<int64_t>(Source.Valid.right - X, first, Count));
   for (int k=0; k < first; ++k) Store(k, 0.0f);
   const auto row = Source.row(int(Y));
   if (Source.Format IS filter_surface_format::RGBA8) {
      for (int k=first; k < end; ++k) Store(k, filter_height_sample<false>(row, int(X + k), Alpha));
   }
   else if (Source.Format IS filter_surface_format::SCALAR_F32) {
      for (int k=first; k < end; ++k) Store(k, filter_height_sample<true>(row, int(X + k), 0));
   }
   else for (int k=first; k < end; ++k) {
      filter_map_value value;
      Store(k, read_numeric_sample(Source, int(X + k), int(Y), value) ? value[Channel] : 0.0f);
   }
   for (int k=end; k < Count; ++k) Store(k, 0.0f);
}

//********************************************************************************************************************

static ERR draw_numeric_blur(extBlurFX *Self, const filter_surface_view &Source, const filter_step *Producer,
   double RadiusX, double RadiusY)
{
   filter_surface_view target;
   float *dest;
   if (auto error = get_numeric_target(Self, target, dest); error != ERR::Okay) return error;

   const auto &clip = target.Valid;
   const int width = clip.width(), height = clip.height(), stride = target.Stride / sizeof(float);
   const int components = filter_components(target.Format);
   const bool height_mode = Self->OutputMode IS FOM::HEIGHT;
   dest += std::ptrdiff_t(clip.top) * stride + std::ptrdiff_t(clip.left) * components;
   const int x_shift = target.OriginX + clip.left - Source.OriginX;
   const int y_shift = target.OriginY + clip.top - Source.OriginY;
   int alpha = 0;
   if (Source.Format IS filter_surface_format::RGBA8) {
      if ((not Source.Bitmap) or (Source.Bitmap->BytesPerPixel != 4)) return ERR::NoSupport;
      alpha = Source.Bitmap->ColourFormat->AlphaPos >> 3;
   }

   const bool blur_x = RadiusX > 0, blur_y = RadiusY > 0;
   const auto region = filter_input_region(Self, Source, Producer, Self->EdgeMode);
   const blur_edge edge_x = { region.left - x_shift, region.right - x_shift, Self->EdgeMode };
   const blur_edge edge_y = { region.top - y_shift, region.bottom - y_shift, Self->EdgeMode };

   // Horizontal results are needed for the source rows that the vertical pass can address.
   const int rows = region.height();
   float *horizontal = nullptr;
   if (blur_x and blur_y and (rows > 0)) {
      if (auto error = get_filter_scratch(Self, size_t(width) * rows, horizontal); error != ERR::Okay) return error;
   }

   for (int c=0; c < components; ++c) {
      auto read = [&](int X, int Y, int Count, const auto &Store) {
         read_blur_row(Source, int64_t(x_shift) + X, int64_t(y_shift) + Y, Count, c, alpha, Store);
      };

      if (blur_x and (horizontal or (not blur_y))) {
         const int first_row = horizontal ? edge_y.Start : 0;
         auto read_row = [&](int X, int Y, int Count, const auto &Store) { read(X, Y + first_row, Count, Store); };
         blur_numeric_rows(read_row, horizontal ? horizontal : dest + c, width, horizontal ? rows : height,
            horizontal ? width : stride, horizontal ? 1 : components, RadiusX, edge_x, height_mode);
      }
      if (blur_y) {
         auto read_strip = [&](int X, int Y, int Count, auto &Block) {
            if (horizontal) {
               const auto row = horizontal + std::ptrdiff_t(Y - edge_y.Start) * width + X;
               std::copy_n(row, Count, Block.begin());
            }
            else read(X, Y, Count, [&](int K, float V) { Block[K] = V; });
            std::fill(Block.begin() + Count, Block.end(), 0.0f);
         };
         blur_numeric_columns(read_strip, dest + c, width, height, stride, components, RadiusY, edge_y, height_mode);
      }
      else if (not blur_x) {
         for (int y=0; y < height; ++y) {
            auto row = dest + std::ptrdiff_t(y) * stride + c;
            read(0, y, width, [&](int K, float V) { row[std::ptrdiff_t(K) * components] = V; });
         }
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Evaluate the same triangular approximation as the fixed stack blur. Both axes use the destination's radii,
// including all of the horizontal results read by the vertical kernel.

struct mapped_blur_radius {
   int Lower;
   double Fraction;

   template<class Channel>
   static mapped_blur_radius make(double Radius) {
      const double clamped = std::clamp(Radius, 0.0, double(MAX_BLUR_RADIUS));
      const int lower = int(clamped);
      if constexpr (std::is_same_v<Channel, uint8_t>) {
         const int weight = int(std::lround((clamped - lower) * 256.0));
         if (weight IS 256) return { lower + 1, 0.0 };
         return { lower, double(weight) };
      }
      else return { lower, clamped - lower };
   }

   int reach() const { return Lower + int(Fraction > 0.0); }
};

template<class Channel, size_t N, class Read>
static std::array<Channel, N> mapped_blur_axis(const mapped_blur_radius &Radius, bool HeightMode, Read Sample)
{
   if (not Radius.reach()) return Sample(0);
   using sum_type = std::conditional_t<std::is_same_v<Channel, uint8_t>, uint32_t, double>;
   std::array<sum_type, N> sum {}, outer_sum {};
   for (int i = -Radius.reach(); i <= Radius.reach(); ++i) {
      const auto pixel = Sample(i);
      const int weight = std::max(0, Radius.Lower + 1 - std::abs(i));
      for (size_t c = 0; c < N; ++c) {
         sum[c] += sum_type(pixel[c]) * sum_type(weight);
         outer_sum[c] += sum_type(pixel[c]);
      }
   }

   std::array<Channel, N> result;
   for (size_t c = 0; c < N; ++c) {
      if constexpr (std::is_same_v<Channel, uint8_t>) {
         const auto stack_value = [](uint32_t Sum, int R) {
            return int((Sum * glStackBlurMul[R]) >> glStackBlurShr[R]);
         };
         const int low = stack_value(sum[c], Radius.Lower);
         result[c] = uint8_t(low);
         if (Radius.Fraction > 0.0) {
            const int high = stack_value(sum[c] + outer_sum[c], Radius.Lower + 1);
            result[c] = uint8_t(low + ((((high - low) * int(Radius.Fraction)) + 128) >> 8));
         }
      }
      else {
         const auto normalise = [HeightMode](double Sum, int R) {
            const double value = Sum / ((R + 1) * (R + 1));
            return HeightMode ? std::clamp(value, 0.0, 1.0) : value;
         };
         const float low = float(normalise(sum[c], Radius.Lower));
         result[c] = low;
         if (Radius.Fraction > 0.0) {
            result[c] = float(std::lerp(double(low), normalise(sum[c] + outer_sum[c], Radius.Lower + 1),
               Radius.Fraction));
         }
      }
   }
   return result;
}

struct blur_maps {
   filter_param_sampler X, Y;

   bool variable() const {
      const auto varies = [](const filter_param_sampler &Map) {
         return Map.Bound and ((Map.Min != Map.Constant) or (Map.Max != Map.Constant));
      };
      return varies(X) or varies(Y);
   }
};

template<class Channel, size_t N, class Read, class Write>
static ERR draw_mapped_blur_rows(const extBlurFX &Effect, const filter_surface_view &Source,
   const TClipRectangle<int> &Region, const TClipRectangle<int> &Output, const blur_maps &Maps,
   Read Sample, Write Store)
{
   if (not Output.valid()) return ERR::Okay;
   auto max_radius = [](const filter_param_sampler &Map) {
      return mapped_blur_radius::make<Channel>(Map.Bound ? std::max({ Map.Min, Map.Max, Map.Constant }) : Map.Constant);
   };
   const auto max_x = max_radius(Maps.X), max_y = max_radius(Maps.Y);
   const size_t taps = size_t(2 * max_x.reach() + 1) * size_t(2 * max_y.reach() + 1);
   if (size_t(Output.width()) * Output.height() > BLUR_MAX_MAPPED_WORK / taps) return ERR::OutOfRange;

   const auto &origin = Effect.Filter->Render->VectorClip;
   const bool height_mode = Effect.OutputMode IS FOM::HEIGHT;
   const auto edge = Effect.EdgeMode;
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         const int64_t sy = int64_t(origin.top) + y;
         for (int x = Output.left; x < Output.right; ++x) {
            const int64_t sx = int64_t(origin.left) + x;
            const auto rx = mapped_blur_radius::make<Channel>(Maps.X.sample_pixel(sx, sy));
            const auto ry = mapped_blur_radius::make<Channel>(Maps.Y.sample_pixel(sx, sy));
            const int ix = int(sx - Source.OriginX), iy = int(sy - Source.OriginY);
            if ((not rx.reach()) and (not ry.reach())) {
               Store(x, y, ix, iy, std::array<Channel, N>{}, true);
               continue;
            }

            const auto value = mapped_blur_axis<Channel, N>(ry, height_mode, [&](int DY) {
               const int ty = filter_edge_index(int64_t(iy) + DY, Region.top, Region.bottom,
                  ry.reach() ? edge : FEM::TRANSPARENT);
               if (ty < 0) return std::array<Channel, N>{};
               return mapped_blur_axis<Channel, N>(rx, height_mode, [&](int DX) {
                  const int tx = filter_edge_index(int64_t(ix) + DX, Region.left, Region.right,
                     rx.reach() ? edge : FEM::TRANSPARENT);
                  return (tx < 0) ? std::array<Channel, N>{} : Sample(tx, ty);
               });
            });
            Store(x, y, ix, iy, value, false);
         }
      }
   }, taps);
   return ERR::Okay;
}

template<size_t N>
static ERR draw_mapped_blur_numeric(extBlurFX *Self, const filter_surface_view &Source,
   const TClipRectangle<int> &Region, const blur_maps &Maps, const filter_surface_view &Target, float *Dest)
{
   const bool bitmap = Source.Format IS filter_surface_format::RGBA8;
   const int alpha = bitmap ? Source.Bitmap->ColourFormat->AlphaPos >> 3 : 0;
   auto read = [&](int X, int Y) -> std::array<float, N> {
      if (not Source.Valid.hit_test(X, Y)) return {};
      if (bitmap) return { filter_height_sample<false>(Source.row(Y), X, alpha) };
      filter_map_value value;
      if (not read_numeric_sample(Source, X, Y, value)) return {};
      std::array<float, N> result;
      std::copy_n(value.begin(), N, result.begin());
      return result;
   };
   return draw_mapped_blur_rows<float, N>(*Self, Source, Region, Target.Valid, Maps, read,
      [&](int X, int Y, int SX, int SY, const auto &Value, bool Identity) {
         const auto pixel = Identity ? read(SX, SY) : Value;
         std::copy(pixel.begin(), pixel.end(), Dest + std::ptrdiff_t(Y) * (Target.Stride / sizeof(float)) + X * N);
      });
}

static ERR draw_mapped_blur(extBlurFX *Self, const filter_surface_view &Source, const filter_step *Producer,
   filter_surface_format OutputFormat, const blur_maps &Maps)
{
   const auto region = filter_input_region(Self, Source, Producer, Self->EdgeMode);
   if (OutputFormat != filter_surface_format::RGBA8) {
      if ((Source.Format IS filter_surface_format::RGBA8) and
          ((not Source.Bitmap) or (Source.Bitmap->BytesPerPixel != 4))) return ERR::NoSupport;
      filter_surface_view target;
      float *dest;
      if (auto error = get_numeric_target(Self, target, dest); error != ERR::Okay) return error;
      if (OutputFormat IS filter_surface_format::VECTOR_F32) {
         return draw_mapped_blur_numeric<2>(Self, Source, region, Maps, target, dest);
      }
      return draw_mapped_blur_numeric<1>(Self, Source, region, Maps, target, dest);
   }

   auto target = Self->Target;
   if ((not target) or (target->BytesPerPixel != 4)) return ERR::InvalidState;
   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   filter_surface_view input, straight;
   if (auto error = premultiplied_input(Self, Source, linear ? CS::LINEAR_RGB : CS::SRGB, input);
       error != ERR::Okay) return error;
   if (auto error = working_input(Self, Source, CS::SRGB, filter_alpha::STRAIGHT, straight);
       error != ERR::Okay) return error;

   auto channels = [](const objBitmap &Bitmap) {
      const auto &f = *Bitmap.ColourFormat;
      return std::array { f.RedPos >> 3, f.GreenPos >> 3, f.BluePos >> 3, f.AlphaPos >> 3 };
   };
   const auto c = channels(*input.Bitmap), sc = channels(*straight.Bitmap), tc = channels(*target);
   const auto &clip = target->Clip;
   const TClipRectangle<int> output { clip.Left, clip.Top, clip.Right, clip.Bottom };
   auto read = [&](int X, int Y) {
      const auto pixel = input.row(Y) + std::ptrdiff_t(X) * 4;
      return std::array { pixel[c[0]], pixel[c[1]], pixel[c[2]], pixel[c[3]] };
   };
   return draw_mapped_blur_rows<uint8_t, 4>(*Self, Source, region, output, Maps, read,
      [&](int X, int Y, int SX, int SY, const auto &Value, bool Identity) {
         auto dest = target->Data + std::ptrdiff_t(Y) * target->LineWidth + std::ptrdiff_t(X) * 4;
         if (Identity) {
            if (straight.Valid.hit_test(SX, SY)) {
               const auto pixel = straight.row(SY) + std::ptrdiff_t(SX) * 4;
               for (size_t i = 0; i < 4; ++i) dest[tc[i]] = pixel[sc[i]];
            }
            else std::memset(dest, 0, 4);
            return;
         }

         const int alpha = Value[3];
         for (size_t i = 0; i < 3; ++i) {
            const auto channel = alpha ? uint8_t(filter_unpremultiply(Value[i], alpha)) : uint8_t(0);
            dest[tc[i]] = linear ? glLinearRGB.invert(channel) : channel;
         }
         dest[tc[3]] = uint8_t(alpha);
      });
}

//********************************************************************************************************************
// A normalised Gaussian half-kernel.  Transparent taps retain their weight so energy can spread into empty space.

struct hdr_gaussian {
   using pixel = std::array<double, 4>;
   double Weight[MAX_BLUR_RADIUS + 1];
   int Reach;

   static int reach(double Radius) {
      return int(std::ceil(std::clamp(1.5 * Radius, 0.0, double(MAX_BLUR_RADIUS))));
   }

   explicit hdr_gaussian(double Radius) : Reach(reach(Radius)) {
      Weight[0] = 1;
      double sum = 1;
      for (int i=1; i <= Reach; ++i) {
         const double distance = 2.0 * i / Radius;
         Weight[i] = std::exp(-0.5 * distance * distance);
         sum += 2 * Weight[i];
      }
      for (int i=0; i <= Reach; ++i) Weight[i] /= sum;
   }

   template<class Read>
   pixel apply(int Centre, const blur_edge &Edge, Read Sample) const {
      if (not Reach) return Sample(Centre);
      pixel result = {};
      for (int i=-Reach; i <= Reach; ++i) {
         const int index = Edge.address(int64_t(Centre) + i);
         if (index < 0) continue;
         const auto p = Sample(index);
         const double w = Weight[std::abs(i)];
         for (int c=0; c < 4; ++c) result[c] += p[c] * w;
      }
      return result;
   }
};

static ERR draw_hdr_blur(extBlurFX *Self, const filter_surface_view &Source, const filter_step *Producer,
   double RX, double RY, const blur_maps *Maps = nullptr)
{
   if (Source.Format != filter_surface_format::RGBA_F32) return ERR::NoSupport;
   filter_surface_view target;
   float *dest;
   if (auto error = get_hdr_target(Self, target, dest); error != ERR::Okay) return error;
   const auto region = filter_input_region(Self, Source, Producer, Self->EdgeMode);
   const auto &clip = target.Valid;
   if ((not region.valid()) or (not clip.valid())) return ERR::Okay;
   const blur_edge ex = { region.left, region.right, Self->EdgeMode };
   const blur_edge ey = { region.top, region.bottom, Self->EdgeMode };
   const int dx = target.OriginX - Source.OriginX, dy = target.OriginY - Source.OriginY;
   using pixel = hdr_gaussian::pixel;
   auto row = [&](int X, int Y, const hdr_gaussian &Kernel) -> pixel {
      if ((Y < region.top) or (Y >= region.bottom)) return {};
      return Kernel.apply(X, ex, [&](int Index) -> pixel {
         if ((Index < region.left) or (Index >= region.right)) return {};
         const auto p = (const float *)Source.row(Y) + 4 * Index;
         const double a = p[3];
         return { p[0] * a, p[1] * a, p[2] * a, a };
      });
   };
   auto store = [&](int X, int Y, const pixel &P) {
      auto out = dest + Y * (target.Stride / sizeof(float)) + X * 4;
      const double scale = P[3] > 0 ? 1.0 / P[3] : 0;
      write_hdr_pixel(out, float(P[0] * scale), float(P[1] * scale), float(P[2] * scale), float(P[3]));
   };

   if (Maps) {
      // Both kernels belong to the destination pixel.  Its neighbours may use different radii.
      auto taps = [](const filter_param_sampler &Map) {
         const double radius = Map.Bound ? std::max({ Map.Min, Map.Max, Map.Constant }) : Map.Constant;
         return 2 * hdr_gaussian::reach(radius) + 1;
      };
      const size_t work = taps(Maps->X) * taps(Maps->Y);
      if (size_t(clip.width()) * clip.height() > BLUR_MAX_MAPPED_WORK / work) return ERR::OutOfRange;
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y=Start; y < End; ++y) {
            for (int x=clip.left; x < clip.right; ++x) {
               const int sx = target.OriginX + x, sy = target.OriginY + y;
               const hdr_gaussian kx(Maps->X.sample_pixel(sx, sy)), ky(Maps->Y.sample_pixel(sx, sy));
               store(x, y, ky.apply(y + dy, ey, [&](int Y) { return row(x + dx, Y, kx); }));
            }
         }
      }, work);
      return ERR::Okay;
   }

   // Keep just one column of horizontal results per worker, including rows revisited by wrapped edges.
   const hdr_gaussian kx(RX), ky(RY);
   const int workers = filter_row_workers(clip.height(), clip.width(), 1 + kx.Reach + ky.Reach);
   const bool two_pass = kx.Reach and ky.Reach;
   float *scratch = nullptr;
   if (two_pass) {
      const size_t count = size_t(workers) * region.height() * 4;
      if (auto error = get_filter_scratch(Self, count, scratch); error != ERR::Okay) return error;
   }
   filter_rows_limited(clip.height(), 0, workers, [&](int Start, int End) {
      for (int i=Start; i < End; ++i) {
         const int left = clip.left + i * clip.width() / workers;
         const int right = clip.left + (i + 1) * clip.width() / workers;
         auto column = scratch ? scratch + i * region.height() * 4 : nullptr;
         for (int x=left; x < right; ++x) {
            if (column) {
               for (int y=region.top; y < region.bottom; ++y) {
                  const auto p = row(x + dx, y, kx);
                  std::copy(p.begin(), p.end(), column + 4 * (y - region.top));
               }
            }
            for (int y=clip.top; y < clip.bottom; ++y) {
               store(x, y, ky.apply(y + dy, ey, [&](int Y) -> pixel {
                  if (not column) return row(x + dx, Y, kx);
                  const auto p = column + 4 * (Y - region.top);
                  return { p[0], p[1], p[2], p[3] };
               }));
            }
         }
      }
   }, workers);
   return ERR::Okay;
}

//********************************************************************************************************************
// This is the stack blur algorithm originally implemented in AGG.  It is intended to produce a near identical output
// to that of a standard gaussian blur algorithm.
//
// Note that blurring is always performed with premultiplied colour values; otherwise the function will output pixels
// that are darkly tinted.

static ERR BLURFX_Draw(extBlurFX *Self, struct acDraw *Args)
{
   auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto producer = step->Inputs.front().Producer;
   double rx, ry;
   Self->radii(rx, ry);

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (has_param_maps(Self)) {
      blur_maps maps;
      const auto [scale_x, scale_y] = Self->radius_scales();
      if (auto error = prepare_param_sampler(Self, BLUR_PARAM_SX, rx, maps.X, 1.0, scale_x);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, BLUR_PARAM_SY, ry, maps.Y, 1.0, scale_y);
          error != ERR::Okay) return error;
      if (maps.variable() and (step->Format IS filter_surface_format::RGBA_F32)) {
         return draw_hdr_blur(Self, source, producer, rx, ry, &maps);
      }
      if (maps.variable()) return draw_mapped_blur(Self, source, producer, step->Format, maps);
   }
   if (step->Format IS filter_surface_format::RGBA_F32) return draw_hdr_blur(Self, source, producer, rx, ry);
   if (step->Format != filter_surface_format::RGBA8) return draw_numeric_blur(Self, source, producer, rx, ry);

   auto outBmp = Self->Target;
   if ((not outBmp) or (outBmp->BytesPerPixel != 4)) return ERR::InvalidState;

   const bool blur_x = rx >= MIN_BLUR_RADIUS;
   const bool blur_y = ry >= MIN_BLUR_RADIUS;

   const bool linear = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   if ((not blur_x) and (not blur_y)) {
      const auto flags = linear ? BAF::LINEAR : BAF::NIL;
      return copy_filter_bitmap(source.Bitmap, outBmp, flags, 0, 0, source.Width, source.Height, 0, 0);
   }

   filter_surface_view input;
   const auto encoding = linear ? CS::LINEAR_RGB : CS::SRGB;
   if (auto error = premultiplied_input(Self, source, encoding, input); error != ERR::Okay) return error;

   const auto region = filter_input_region(Self, source, producer, Self->EdgeMode);
   const auto &clip = outBmp->Clip;
   const int w = clip.Right - clip.Left;
   const int h = clip.Bottom - clip.Top;
   const blur_edge edge_x = { region.left - clip.Left, region.right - clip.Left, Self->EdgeMode };
   const blur_edge edge_y = { region.top - clip.Top, region.bottom - clip.Top, Self->EdgeMode };

   auto bitmap_data = [&](objBitmap *Bitmap) {
      return Bitmap->Data + (std::ptrdiff_t(clip.Top) * Bitmap->LineWidth) + (std::ptrdiff_t(clip.Left) * 4);
   };
   auto in_data = input.row(clip.Top) + std::ptrdiff_t(clip.Left) * 4;
   auto out_data = bitmap_data(outBmp);
   auto horizontal = out_data;
   if (blur_x and blur_y and (Self->EdgeMode != FEM::TRANSPARENT)) {
      // Addressing can revisit a sample that a pass would overwrite if it ran in place.
      auto filter = Self->Filter;
      objBitmap *scratch;
      if (auto error = get_filter_bitmap(filter, filter->Render->WorkingSurfaces, scratch); error != ERR::Okay) {
         return error;
      }
      if (not active_filter_step(Self)) return ERR::InvalidState;
      horizontal = bitmap_data(scratch);
   }

   uint8_t *temp = nullptr;
   if (blur_x) {
      auto error = blur_axis(Self, in_data, horizontal, temp, w, h, outBmp->LineWidth, false, rx, edge_x);
      if (error != ERR::Okay) return error;
   }
   if (blur_y) {
      auto error = blur_axis(Self, blur_x ? horizontal : in_data, out_data, temp, w, h,
         outBmp->LineWidth, true, ry, edge_y);
      if (error != ERR::Okay) return error;
   }

   outBmp->Flags |= BMF::PREMUL; // Need to tell the bitmap it has premultiplied output before Demultiply()
   if (auto error = outBmp->demultiply(); error != ERR::Okay) return error;
   if (linear) {
      outBmp->ColourSpace = CS::LINEAR_RGB;
      return outBmp->convertToRGB();
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls how the blur samples beyond the edges of its input.
Lookup: FEM

`TRANSPARENT` (the default) uses transparent black.  `CLAMP` uses the nearest edge sample, `REPEAT` wraps to the
opposite edge and `MIRROR` reflects alternate copies of the input with the edge sample repeated at each join.

For standard inputs the sampling rectangle is the filter bitmap.  For a referenced effect the non-transparent modes
use the pixel-aligned bounding rectangle of its transformed primitive subregion, intersected with the filter bitmap.
The addressing mode applies along each axis with an active blur.

SVG reads and writes `CLAMP` as `edgeMode="duplicate"` and `REPEAT` as `edgeMode="wrap"`.
`MIRROR` uses the Kōtuku extension `xvg:edgeMode="mirror"`.

*********************************************************************************************************************/

static ERR BLURFX_SET_EdgeMode(extBlurFX *Self, FEM Value)
{
   if ((Value < FEM::TRANSPARENT) or (Value > FEM::MIRROR)) return ERR::OutOfRange;
   Self->EdgeMode = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects the output surface format.
Lookup: FOM

In `HEIGHT` mode, the input can be a native height or a bitmap whose alpha channel supplies the height.  Both axes
preserve fractional heights.  Bind the result to enhanced @LightingFX or another height-output blur.

In `NATIVE` mode, scalar and vector float inputs are blurred component-wise and keep their signed range and
original surface format.  Missing or invalid samples contribute zero.  Bitmap inputs use the usual RGBA blur.
SVG represents this mode with `xvg:outputMode="native"`.

*********************************************************************************************************************/

static ERR BLURFX_SET_OutputMode(extBlurFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT) and (Value != FOM::NATIVE)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = (Value IS FOM::HEIGHT) ? filter_surface_format::SCALAR_F32 :
         filter_surface_format::RGBA8;
      if (Self->Filter) Self->Filter->GraphRevision++;
   }
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SX: The standard deviation of the blur on the x axis.

The (SX,SY) field values define the standard deviation of the gaussian blur along each axis.

If either value is 0 or less, the effect is disabled on that axis.

*********************************************************************************************************************/

static ERR BLURFX_SET_SX(extBlurFX *Self, double Value)
{
   Self->SX = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SY: The standard deviation of the blur on the y axis.

The (SX,SY) field values define the standard deviation of the gaussian blur along each axis.

If either value is 0 or less, the effect is disabled on that axis.

*********************************************************************************************************************/

static ERR BLURFX_SET_SY(extBlurFX *Self, double Value)
{
   Self->SY = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR blur_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extBlurFX &)Base;
   Element.Name = "feGaussianBlur";
   Element.attribute("stdDeviation", Element.number(Effect.SX) + ' ' + Element.number(Effect.SY));

   switch (Effect.EdgeMode) {
      case FEM::CLAMP:  Element.attribute("edgeMode", "duplicate"); break;
      case FEM::REPEAT: Element.attribute("edgeMode", "wrap"); break;
      case FEM::MIRROR: Element.attribute("xvg:edgeMode", "mirror"); break;
      case FEM::TRANSPARENT: break;
      default: return ERR::InvalidValue;
   }

   if (Effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");
   else if (Effect.OutputMode IS FOM::NATIVE) Element.attribute("xvg:outputMode", "native");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_blur_def.c"

static const FieldArray clBlurFXFields[] = {
   { "SX",         FDF_DOUBLE|FDF_RW, nullptr, BLURFX_SET_SX },
   { "SY",         FDF_DOUBLE|FDF_RW, nullptr, BLURFX_SET_SY },
   { "EdgeMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, BLURFX_SET_EdgeMode, &clBlurFXFEM },
   { "OutputMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, BLURFX_SET_OutputMode, &clBlurFXFOM },
   { "XMLDef",     FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_blurfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::BLURFX),
      fl::Name("BlurFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clBlurFXActions),
      fl::Fields(clBlurFXFields),
      fl::Size(sizeof(extBlurFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_blurfx(const extFilterEffect *Effect)
{
   using enum filter_inputs;
   auto sampling = [](const filter_step &Step) {
      return ((const extBlurFX *)Step.Effect)->sampling(Step.Format IS filter_surface_format::RGBA_F32);
   };
   if (((const extBlurFX *)Effect)->OutputMode IS FOM::HEIGHT) {
      return { SINGLE, sampling, filter_input_kind::SCALAR_MAP, filter_surface_format::SCALAR_F32 };
   }
   return {
      .Inputs = SINGLE,
      .Sampling = sampling,
      .SupportsHDR = true,
      .InputFormat = ((const extBlurFX *)Effect)->OutputMode IS FOM::NATIVE
   };
}

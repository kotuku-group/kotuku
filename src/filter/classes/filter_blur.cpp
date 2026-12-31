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

constexpr int MAX_BOX_RADIUS = 254;     // Single-pass box reach limit (total 3-pass reach up to 762 px)
constexpr double MAX_BLUR_SIGMA = 254.0;
constexpr int MAX_HDR_BLUR_REACH = 254; // HDR Gaussian half-kernel limit (three standard deviations)

//********************************************************************************************************************
// Parameters for one pass of a symmetric fractional box filter: interior samples [-Radius, Radius] have weight 1,
// and the outer endpoints +/-(Radius + 1) have symmetric weight Edge in [0, 1).  Three identical passes produce a
// continuous C2 quadratic B-spline approximation whose discrete variance equals Sigma^2 exactly for all Sigma >= 0.

struct box_params {
   int Radius = 0;
   double Edge = 0.0;
   double Scale = 1.0;

   int pass_reach() const { return Radius + int(Edge > 0.0); }
   int total_reach() const { return 3 * pass_reach(); }
   bool active() const { return pass_reach() > 0; }
};

static box_params make_box_params(double Sigma)
{
   if (not (Sigma > 0.0)) return {};
   Sigma = std::min(Sigma, MAX_BLUR_SIGMA);

   const double variance = (Sigma * Sigma) / 3.0;
   int r = int(std::floor(0.5 * (std::sqrt(4.0 * Sigma * Sigma + 1.0) - 1.0)));
   if (r < 0) r = 0;
   while ((double(r + 1) * double(r + 2) / 3.0) <= variance) ++r;
   while ((r > 0) and ((double(r) * double(r + 1) / 3.0) > variance)) --r;

   const double base_variance = double(r) * double(r + 1) / 3.0;
   const double denom = 2.0 * (double(r + 1) * double(r + 1) - variance);
   double edge = (denom > 0.0) ? ((2.0 * r + 1.0) * (variance - base_variance) / denom) : 0.0;

   if (edge <= 1e-12) edge = 0.0;
   else if (edge >= 1.0 - 1e-12) {
      ++r;
      edge = 0.0;
   }

   if (r >= MAX_BOX_RADIUS) {
      r = MAX_BOX_RADIUS;
      edge = 0.0;
   }

   return { r, edge, 1.0 / (2.0 * r + 1.0 + 2.0 * edge) };
}

static inline uint8_t blur_round_byte(double Value)
{
   return uint8_t(int(std::clamp(Value, 0.0, 255.0) + 0.5));
}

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

   std::pair<double, double> sigma_scales() const {
      const auto &render = *Filter->Render;
      const auto [unit_x, unit_y] = render.primitive_scales(true);
      const double scale = render.ToScene.scale();
      return { unit_x * scale, unit_y * scale };
   }

   // Computes the standard deviation of each axis in bitmap pixels.

   void sigmas(double &SigmaX, double &SigmaY) const {
      const auto [scale_x, scale_y] = sigma_scales();
      SigmaX = SX * scale_x;
      SigmaY = SY * scale_y;
   }

   filter_sampling sampling(bool HDR) const {
      double x, y;
      sigmas(x, y);
      const bool mapped = has_param_maps(this);
      if (mapped) {
         const auto [scale_x, scale_y] = sigma_scales();
         const auto max_sigma = [&](blur_param ID, double Constant, double Scale) {
            if (const auto map = active_filter_param(this, ID)) {
               return std::max({ Constant, map->Min.Value * Scale, map->Max.Value * Scale });
            }
            return Constant;
         };
         x = max_sigma(BLUR_PARAM_SX, x, scale_x);
         y = max_sigma(BLUR_PARAM_SY, y, scale_y);
      }
      if ((not std::isfinite(x)) or (not std::isfinite(y))) return { filter_access::BOUNDED, x, y };

      const auto reach = [&](double Sigma) -> double {
         if (HDR) return double(int(std::ceil(std::clamp(3.0 * Sigma, 0.0, double(MAX_HDR_BLUR_REACH)))));
         return double(make_box_params(Sigma).total_reach());
      };
      const double rx = reach(x), ry = reach(y);
      if (EdgeMode != FEM::TRANSPARENT) {
         return { filter_access::FULL_INPUT, rx > 0 ? filter_sampling::UNBOUNDED : 0,
            ry > 0 ? filter_sampling::UNBOUNDED : 0, mapped };
      }
      return { filter_access::BOUNDED, rx, ry };
   }
};

//********************************************************************************************************************

struct blur_edge {
   int Start, End;
   FEM Mode;

   bool resolve(int64_t Index, int &Out) const {
      const int64_t length = int64_t(End) - Start;
      if (length <= 0) return false;
      const int64_t offset = filter_edge_index(Index - Start, int64_t(0), length, Mode);
      if (offset < 0) return false;
      Out = int(Start + offset);
      return true;
   }
};

//********************************************************************************************************************
// Return line buffers to the surface pool as soon as the axis finishes.  The next axis or component can reuse
// the same storage, while the horizontal image and any converted inputs remain live across passes.

static auto blur_scratch_scope(extBlurFX *Effect)
{
   auto filter = Effect->Filter;
   auto mark = filter->Render->WorkingSurfaces;
   return kt::Defer([filter, mark]() { release_filter_surfaces(filter, filter->Render->WorkingSurfaces, mark); });
}

template<class T>
static ERR get_blur_scratch(extBlurFX *Effect, size_t PerWorker, int &Workers, T *&Data)
{
   const size_t live = Effect->Filter->Render->LiveBytes;
   if (live >= MAX_FILTER_SURFACE_BYTES) return ERR::AllocMemory;
   const size_t available = MAX_FILTER_SURFACE_BYTES - live;
   const size_t capacity = available / sizeof(T) / PerWorker;
   if (not capacity) return ERR::AllocMemory;
   Workers = int(std::min(size_t(Workers), capacity));
   return get_filter_scratch(Effect, size_t(Workers) * PerWorker, Data);
}

//********************************************************************************************************************
// One pass of the symmetric fractional box blur over a contiguous RGBA double buffer (4 channels per pixel).
// Src holds OutCount + 2 * Params.pass_reach() pixels; Dest receives OutCount pixels.  AVX2, SSE2 and scalar paths
// use identical IEEE-754 double arithmetic and operation order.

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 static inline uint32_t pack_rgba_avx2(__m256d Val, __m256d Zero, __m256d Max255, __m256d Half)
{
   Val = _mm256_add_pd(_mm256_min_pd(_mm256_max_pd(Val, Zero), Max255), Half);
   const auto iv = _mm256_cvttpd_epi32(Val);
   const auto p16 = _mm_packs_epi32(iv, iv);
   const auto p8 = _mm_packus_epi16(p16, p16);
   return uint32_t(_mm_cvtsi128_si32(p8));
}

KOTUKU_TARGET_AVX2 static void unpack_rgba_to_double_avx2(const uint8_t *Src, double *Dest, int Count)
{
   for (int i = 0; i < Count; ++i) {
      uint32_t px;
      memcpy(&px, Src + std::ptrdiff_t(i) * 4, 4);
      const auto v = _mm256_cvtepi32_pd(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(int(px))));
      _mm256_storeu_pd(Dest + std::ptrdiff_t(i) * 4, v);
   }
}

KOTUKU_TARGET_AVX2 static void box_pass_rgba_avx2(const double *Src, double *Dest, int OutCount,
   const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm256_set1_pd(Params.Scale);
   const auto edge = _mm256_set1_pd(f);

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * 4;
         const auto out = _mm256_mul_pd(_mm256_add_pd(_mm256_loadu_pd(p0 + 4),
            _mm256_mul_pd(edge, _mm256_add_pd(_mm256_loadu_pd(p0), _mm256_loadu_pd(p0 + 8)))), scale);
         _mm256_storeu_pd(Dest + std::ptrdiff_t(i) * 4, out);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto sum = _mm256_setzero_pd();
   for (int k = 0; k < width; ++k) {
      sum = _mm256_add_pd(sum, _mm256_loadu_pd(Src + std::ptrdiff_t(has_edge + k) * 4));
   }

   if (has_edge) {
      for (int i = 0; i < OutCount; ++i) {
         const auto left = Src + std::ptrdiff_t(i) * 4;
         const auto right = Src + std::ptrdiff_t(i + span) * 4;
         const auto val = _mm256_add_pd(sum,
            _mm256_mul_pd(edge, _mm256_add_pd(_mm256_loadu_pd(left), _mm256_loadu_pd(right))));
         _mm256_storeu_pd(Dest + std::ptrdiff_t(i) * 4, _mm256_mul_pd(val, scale));

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i + 1) * 4;
            const auto in_p  = Src + std::ptrdiff_t(i + 1 + width) * 4;
            sum = _mm256_add_pd(_mm256_sub_pd(sum, _mm256_loadu_pd(out_p)), _mm256_loadu_pd(in_p));
         }
      }
   }
   else {
      for (int i = 0; i < OutCount; ++i) {
         const auto out = _mm256_mul_pd(sum, scale);
         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i) * 4;
            const auto in_p  = Src + std::ptrdiff_t(i + width) * 4;
            sum = _mm256_add_pd(_mm256_sub_pd(sum, _mm256_loadu_pd(out_p)), _mm256_loadu_pd(in_p));
         }
         _mm256_storeu_pd(Dest + std::ptrdiff_t(i) * 4, out);
      }
   }
}

KOTUKU_TARGET_AVX2 static void box_pass_rgba_to_u8_avx2(const double *Src, uint8_t *Dest, int OutCount,
   const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm256_set1_pd(Params.Scale);
   const auto edge = _mm256_set1_pd(f);
   const auto zero = _mm256_setzero_pd();
   const auto max255 = _mm256_set1_pd(255.0);
   const auto half = _mm256_set1_pd(0.5);

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * 4;
         const auto out = _mm256_mul_pd(_mm256_add_pd(_mm256_loadu_pd(p0 + 4),
            _mm256_mul_pd(edge, _mm256_add_pd(_mm256_loadu_pd(p0), _mm256_loadu_pd(p0 + 8)))), scale);
         const uint32_t packed = pack_rgba_avx2(out, zero, max255, half);
         memcpy(Dest + std::ptrdiff_t(i) * 4, &packed, 4);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto sum = _mm256_setzero_pd();
   for (int k = 0; k < width; ++k) {
      sum = _mm256_add_pd(sum, _mm256_loadu_pd(Src + std::ptrdiff_t(has_edge + k) * 4));
   }

   if (has_edge) {
      for (int i = 0; i < OutCount; ++i) {
         const auto left = Src + std::ptrdiff_t(i) * 4;
         const auto right = Src + std::ptrdiff_t(i + span) * 4;
         const auto val = _mm256_add_pd(sum,
            _mm256_mul_pd(edge, _mm256_add_pd(_mm256_loadu_pd(left), _mm256_loadu_pd(right))));
         const uint32_t packed = pack_rgba_avx2(_mm256_mul_pd(val, scale), zero, max255, half);
         memcpy(Dest + std::ptrdiff_t(i) * 4, &packed, 4);

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i + 1) * 4;
            const auto in_p  = Src + std::ptrdiff_t(i + 1 + width) * 4;
            sum = _mm256_add_pd(_mm256_sub_pd(sum, _mm256_loadu_pd(out_p)), _mm256_loadu_pd(in_p));
         }
      }
   }
   else {
      for (int i = 0; i < OutCount; ++i) {
         const uint32_t packed = pack_rgba_avx2(_mm256_mul_pd(sum, scale), zero, max255, half);
         memcpy(Dest + std::ptrdiff_t(i) * 4, &packed, 4);

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i) * 4;
            const auto in_p  = Src + std::ptrdiff_t(i + width) * 4;
            sum = _mm256_add_pd(_mm256_sub_pd(sum, _mm256_loadu_pd(out_p)), _mm256_loadu_pd(in_p));
         }
      }
   }
}

#endif // KOTUKU_AVX2

#ifdef FILTER_SSE2

static inline uint32_t pack_rgba_sse2(__m128d Lo, __m128d Hi, __m128d Zero, __m128d Max255, __m128d Half)
{
   Lo = _mm_add_pd(_mm_min_pd(_mm_max_pd(Lo, Zero), Max255), Half);
   Hi = _mm_add_pd(_mm_min_pd(_mm_max_pd(Hi, Zero), Max255), Half);
   const auto i32 = _mm_unpacklo_epi64(_mm_cvttpd_epi32(Lo), _mm_cvttpd_epi32(Hi));
   const auto p16 = _mm_packs_epi32(i32, i32);
   const auto p8 = _mm_packus_epi16(p16, p16);
   return uint32_t(_mm_cvtsi128_si32(p8));
}

static void unpack_rgba_to_double_fallback(const uint8_t *Src, double *Dest, int Count)
{
   const auto zero = _mm_setzero_si128();
   for (int i = 0; i < Count; ++i) {
      uint32_t px;
      memcpy(&px, Src + std::ptrdiff_t(i) * 4, 4);
      auto v = _mm_cvtsi32_si128(int(px));
      v = _mm_unpacklo_epi8(v, zero);
      v = _mm_unpacklo_epi16(v, zero);
      _mm_storeu_pd(Dest + std::ptrdiff_t(i) * 4, _mm_cvtepi32_pd(v));
      _mm_storeu_pd(Dest + std::ptrdiff_t(i) * 4 + 2, _mm_cvtepi32_pd(_mm_srli_si128(v, 8)));
   }
}

static void box_pass_rgba_fallback(const double *Src, double *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm_set1_pd(Params.Scale);
   const auto edge = _mm_set1_pd(f);

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * 4;
         const auto p1 = p0 + 4;
         const auto p2 = p0 + 8;
         const auto lo = _mm_mul_pd(_mm_add_pd(_mm_loadu_pd(p1),
            _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(p0), _mm_loadu_pd(p2)))), scale);
         const auto hi = _mm_mul_pd(_mm_add_pd(_mm_loadu_pd(p1 + 2),
            _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(p0 + 2), _mm_loadu_pd(p2 + 2)))), scale);
         _mm_storeu_pd(Dest + std::ptrdiff_t(i) * 4, lo);
         _mm_storeu_pd(Dest + std::ptrdiff_t(i) * 4 + 2, hi);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto sum_lo = _mm_setzero_pd();
   auto sum_hi = _mm_setzero_pd();
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * 4;
      sum_lo = _mm_add_pd(sum_lo, _mm_loadu_pd(p));
      sum_hi = _mm_add_pd(sum_hi, _mm_loadu_pd(p + 2));
   }

   for (int i = 0; i < OutCount; ++i) {
      auto val_lo = sum_lo, val_hi = sum_hi;
      if (has_edge) {
         const auto left = Src + std::ptrdiff_t(i) * 4;
         const auto right = Src + std::ptrdiff_t(i + span) * 4;
         val_lo = _mm_add_pd(val_lo, _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(left), _mm_loadu_pd(right))));
         val_hi = _mm_add_pd(val_hi, _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(left + 2), _mm_loadu_pd(right + 2))));
      }
      const auto out_lo = _mm_mul_pd(val_lo, scale);
      const auto out_hi = _mm_mul_pd(val_hi, scale);

      if (i + 1 < OutCount) {
         const auto out_p = Src + std::ptrdiff_t(i + has_edge) * 4;
         const auto in_p  = Src + std::ptrdiff_t(i + has_edge + width) * 4;
         sum_lo = _mm_add_pd(_mm_sub_pd(sum_lo, _mm_loadu_pd(out_p)), _mm_loadu_pd(in_p));
         sum_hi = _mm_add_pd(_mm_sub_pd(sum_hi, _mm_loadu_pd(out_p + 2)), _mm_loadu_pd(in_p + 2));
      }
      _mm_storeu_pd(Dest + std::ptrdiff_t(i) * 4, out_lo);
      _mm_storeu_pd(Dest + std::ptrdiff_t(i) * 4 + 2, out_hi);
   }
}

static void box_pass_rgba_to_u8_fallback(const double *Src, uint8_t *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm_set1_pd(Params.Scale);
   const auto edge = _mm_set1_pd(f);
   const auto zero = _mm_setzero_pd();
   const auto max255 = _mm_set1_pd(255.0);
   const auto half = _mm_set1_pd(0.5);

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * 4;
         const auto p1 = p0 + 4;
         const auto p2 = p0 + 8;
         const auto lo = _mm_mul_pd(_mm_add_pd(_mm_loadu_pd(p1),
            _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(p0), _mm_loadu_pd(p2)))), scale);
         const auto hi = _mm_mul_pd(_mm_add_pd(_mm_loadu_pd(p1 + 2),
            _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(p0 + 2), _mm_loadu_pd(p2 + 2)))), scale);
         const uint32_t packed = pack_rgba_sse2(lo, hi, zero, max255, half);
         memcpy(Dest + std::ptrdiff_t(i) * 4, &packed, 4);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto sum_lo = _mm_setzero_pd();
   auto sum_hi = _mm_setzero_pd();
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * 4;
      sum_lo = _mm_add_pd(sum_lo, _mm_loadu_pd(p));
      sum_hi = _mm_add_pd(sum_hi, _mm_loadu_pd(p + 2));
   }

   for (int i = 0; i < OutCount; ++i) {
      auto val_lo = sum_lo, val_hi = sum_hi;
      if (has_edge) {
         const auto left = Src + std::ptrdiff_t(i) * 4;
         const auto right = Src + std::ptrdiff_t(i + span) * 4;
         val_lo = _mm_add_pd(val_lo, _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(left), _mm_loadu_pd(right))));
         val_hi = _mm_add_pd(val_hi, _mm_mul_pd(edge, _mm_add_pd(_mm_loadu_pd(left + 2), _mm_loadu_pd(right + 2))));
      }
      const uint32_t packed = pack_rgba_sse2(_mm_mul_pd(val_lo, scale), _mm_mul_pd(val_hi, scale), zero, max255, half);
      memcpy(Dest + std::ptrdiff_t(i) * 4, &packed, 4);

      if (i + 1 < OutCount) {
         const auto out_p = Src + std::ptrdiff_t(i + has_edge) * 4;
         const auto in_p  = Src + std::ptrdiff_t(i + has_edge + width) * 4;
         sum_lo = _mm_add_pd(_mm_sub_pd(sum_lo, _mm_loadu_pd(out_p)), _mm_loadu_pd(in_p));
         sum_hi = _mm_add_pd(_mm_sub_pd(sum_hi, _mm_loadu_pd(out_p + 2)), _mm_loadu_pd(in_p + 2));
      }
   }
}

#else

static void unpack_rgba_to_double_fallback(const uint8_t *Src, double *Dest, int Count)
{
   for (int i = 0; i < Count; ++i) {
      const auto p = Src + std::ptrdiff_t(i) * 4;
      auto dst = Dest + std::ptrdiff_t(i) * 4;
      dst[0] = p[0]; dst[1] = p[1]; dst[2] = p[2]; dst[3] = p[3];
   }
}

static void box_pass_rgba_fallback(const double *Src, double *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * 4;
         const auto p1 = p0 + 4;
         const auto p2 = p0 + 8;
         auto dst = Dest + std::ptrdiff_t(i) * 4;
         for (int c = 0; c < 4; ++c) dst[c] = (p1[c] + f * (p0[c] + p2[c])) * scale;
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   double sum[4] = {};
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * 4;
      for (int c = 0; c < 4; ++c) sum[c] += p[c];
   }

   for (int i = 0; i < OutCount; ++i) {
      double out[4];
      if (has_edge) {
         const auto left = Src + std::ptrdiff_t(i) * 4;
         const auto right = Src + std::ptrdiff_t(i + span) * 4;
         for (int c = 0; c < 4; ++c) out[c] = (sum[c] + f * (left[c] + right[c])) * scale;
      }
      else {
         for (int c = 0; c < 4; ++c) out[c] = sum[c] * scale;
      }

      if (i + 1 < OutCount) {
         const auto out_p = Src + std::ptrdiff_t(i + has_edge) * 4;
         const auto in_p  = Src + std::ptrdiff_t(i + has_edge + width) * 4;
         for (int c = 0; c < 4; ++c) sum[c] = (sum[c] - out_p[c]) + in_p[c];
      }
      auto dst = Dest + std::ptrdiff_t(i) * 4;
      for (int c = 0; c < 4; ++c) dst[c] = out[c];
   }
}

static void box_pass_rgba_to_u8_fallback(const double *Src, uint8_t *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * 4;
         const auto p1 = p0 + 4;
         const auto p2 = p0 + 8;
         auto dst = Dest + std::ptrdiff_t(i) * 4;
         for (int c = 0; c < 4; ++c) dst[c] = blur_round_byte((p1[c] + f * (p0[c] + p2[c])) * scale);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   double sum[4] = {};
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * 4;
      for (int c = 0; c < 4; ++c) sum[c] += p[c];
   }

   for (int i = 0; i < OutCount; ++i) {
      auto dst = Dest + std::ptrdiff_t(i) * 4;
      if (has_edge) {
         const auto left = Src + std::ptrdiff_t(i) * 4;
         const auto right = Src + std::ptrdiff_t(i + span) * 4;
         for (int c = 0; c < 4; ++c) dst[c] = blur_round_byte((sum[c] + f * (left[c] + right[c])) * scale);
      }
      else {
         for (int c = 0; c < 4; ++c) dst[c] = blur_round_byte(sum[c] * scale);
      }

      if (i + 1 < OutCount) {
         const auto out_p = Src + std::ptrdiff_t(i + has_edge) * 4;
         const auto in_p  = Src + std::ptrdiff_t(i + has_edge + width) * 4;
         for (int c = 0; c < 4; ++c) sum[c] = (sum[c] - out_p[c]) + in_p[c];
      }
   }
}

#endif

// Runs three passes on BufA (pre-loaded with Count + 6*h pixels) using BufB (Count + 4*h pixels), writing the
// rounded Count RGBA8 pixels directly into OutBytes without a third double write-back.

static void box3_line_rgba_to_u8(double *BufA, double *BufB, uint8_t *OutBytes, int Count,
   const box_params &Params, bool UseAVX2)
{
   const int h = Params.pass_reach();
#ifdef KOTUKU_AVX2
   if (UseAVX2) {
      box_pass_rgba_avx2(BufA, BufB, Count + 4 * h, Params);
      box_pass_rgba_avx2(BufB, BufA, Count + 2 * h, Params);
      box_pass_rgba_to_u8_avx2(BufA, OutBytes, Count, Params);
      return;
   }
#endif
   (void)UseAVX2;
   box_pass_rgba_fallback(BufA, BufB, Count + 4 * h, Params);
   box_pass_rgba_fallback(BufB, BufA, Count + 2 * h, Params);
   box_pass_rgba_to_u8_fallback(BufA, OutBytes, Count, Params);
}

constexpr int BLUR_RGBA_STRIP_WIDTH = 4;

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 static inline __m256d blend_rgba_avx2(__m256d Sum, const double *Left, const double *Right,
   __m256d Edge, __m256d Scale)
{
   const auto ends = _mm256_add_pd(_mm256_loadu_pd(Left), _mm256_loadu_pd(Right));
   return _mm256_mul_pd(_mm256_add_pd(Sum, _mm256_mul_pd(Edge, ends)), Scale);
}

KOTUKU_TARGET_AVX2 static inline void store_rgba_strip_avx2(uint8_t *OutBase, int OutStride, int Y, int Count,
   __m256d V0, __m256d V1, __m256d V2, __m256d V3, __m256d Zero, __m256d Max255, __m256d Half)
{
   auto dst = OutBase + std::ptrdiff_t(Y) * OutStride;
   uint32_t px[4] = {
      pack_rgba_avx2(V0, Zero, Max255, Half),
      pack_rgba_avx2(V1, Zero, Max255, Half),
      pack_rgba_avx2(V2, Zero, Max255, Half),
      pack_rgba_avx2(V3, Zero, Max255, Half)
   };
   if (Count IS 4) memcpy(dst, px, 16);
   else memcpy(dst, px, size_t(Count) * 4);
}

KOTUKU_TARGET_AVX2 static void box_pass_rgba_strip_avx2(const double *Src, double *Dest, int OutCount,
   const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm256_set1_pd(Params.Scale);
   const auto edge = _mm256_set1_pd(f);
   constexpr std::ptrdiff_t row_step = BLUR_RGBA_STRIP_WIDTH * 4;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * row_step;
         const auto p1 = p0 + row_step;
         const auto p2 = p1 + row_step;
         auto dst = Dest + std::ptrdiff_t(i) * row_step;
         for (int s = 0; s < BLUR_RGBA_STRIP_WIDTH; ++s) {
            const auto off = std::ptrdiff_t(s) * 4;
            const auto out = _mm256_mul_pd(_mm256_add_pd(_mm256_loadu_pd(p1 + off),
               _mm256_mul_pd(edge, _mm256_add_pd(_mm256_loadu_pd(p0 + off), _mm256_loadu_pd(p2 + off)))), scale);
            _mm256_storeu_pd(dst + off, out);
         }
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto s0 = _mm256_setzero_pd(), s1 = _mm256_setzero_pd();
   auto s2 = _mm256_setzero_pd(), s3 = _mm256_setzero_pd();
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * row_step;
      s0 = _mm256_add_pd(s0, _mm256_loadu_pd(p));
      s1 = _mm256_add_pd(s1, _mm256_loadu_pd(p + 4));
      s2 = _mm256_add_pd(s2, _mm256_loadu_pd(p + 8));
      s3 = _mm256_add_pd(s3, _mm256_loadu_pd(p + 12));
   }

   if (has_edge) {
      for (int i = 0; i < OutCount; ++i) {
         const auto left = Src + std::ptrdiff_t(i) * row_step;
         const auto right = Src + std::ptrdiff_t(i + span) * row_step;
         auto dst = Dest + std::ptrdiff_t(i) * row_step;
         _mm256_storeu_pd(dst,      blend_rgba_avx2(s0, left,      right,      edge, scale));
         _mm256_storeu_pd(dst + 4,  blend_rgba_avx2(s1, left + 4,  right + 4,  edge, scale));
         _mm256_storeu_pd(dst + 8,  blend_rgba_avx2(s2, left + 8,  right + 8,  edge, scale));
         _mm256_storeu_pd(dst + 12, blend_rgba_avx2(s3, left + 12, right + 12, edge, scale));

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i + 1) * row_step;
            const auto in_p  = Src + std::ptrdiff_t(i + 1 + width) * row_step;
            s0 = _mm256_add_pd(_mm256_sub_pd(s0, _mm256_loadu_pd(out_p)),      _mm256_loadu_pd(in_p));
            s1 = _mm256_add_pd(_mm256_sub_pd(s1, _mm256_loadu_pd(out_p + 4)),  _mm256_loadu_pd(in_p + 4));
            s2 = _mm256_add_pd(_mm256_sub_pd(s2, _mm256_loadu_pd(out_p + 8)),  _mm256_loadu_pd(in_p + 8));
            s3 = _mm256_add_pd(_mm256_sub_pd(s3, _mm256_loadu_pd(out_p + 12)), _mm256_loadu_pd(in_p + 12));
         }
      }
   }
   else {
      for (int i = 0; i < OutCount; ++i) {
         auto dst = Dest + std::ptrdiff_t(i) * row_step;
         _mm256_storeu_pd(dst,      _mm256_mul_pd(s0, scale));
         _mm256_storeu_pd(dst + 4,  _mm256_mul_pd(s1, scale));
         _mm256_storeu_pd(dst + 8,  _mm256_mul_pd(s2, scale));
         _mm256_storeu_pd(dst + 12, _mm256_mul_pd(s3, scale));

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i) * row_step;
            const auto in_p  = Src + std::ptrdiff_t(i + width) * row_step;
            s0 = _mm256_add_pd(_mm256_sub_pd(s0, _mm256_loadu_pd(out_p)),      _mm256_loadu_pd(in_p));
            s1 = _mm256_add_pd(_mm256_sub_pd(s1, _mm256_loadu_pd(out_p + 4)),  _mm256_loadu_pd(in_p + 4));
            s2 = _mm256_add_pd(_mm256_sub_pd(s2, _mm256_loadu_pd(out_p + 8)),  _mm256_loadu_pd(in_p + 8));
            s3 = _mm256_add_pd(_mm256_sub_pd(s3, _mm256_loadu_pd(out_p + 12)), _mm256_loadu_pd(in_p + 12));
         }
      }
   }
}

KOTUKU_TARGET_AVX2 static void box_pass_rgba_strip_to_u8_avx2(const double *Src, uint8_t *OutBase, int OutStride,
   int Count, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm256_set1_pd(Params.Scale);
   const auto edge = _mm256_set1_pd(f);
   const auto zero = _mm256_setzero_pd();
   const auto max255 = _mm256_set1_pd(255.0);
   const auto half = _mm256_set1_pd(0.5);
   constexpr std::ptrdiff_t row_step = BLUR_RGBA_STRIP_WIDTH * 4;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * row_step;
         const auto p1 = p0 + row_step;
         const auto p2 = p1 + row_step;
         store_rgba_strip_avx2(OutBase, OutStride, i, Count,
            blend_rgba_avx2(_mm256_loadu_pd(p1),      p0,      p2,      edge, scale),
            blend_rgba_avx2(_mm256_loadu_pd(p1 + 4),  p0 + 4,  p2 + 4,  edge, scale),
            blend_rgba_avx2(_mm256_loadu_pd(p1 + 8),  p0 + 8,  p2 + 8,  edge, scale),
            blend_rgba_avx2(_mm256_loadu_pd(p1 + 12), p0 + 12, p2 + 12, edge, scale),
            zero, max255, half);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto s0 = _mm256_setzero_pd(), s1 = _mm256_setzero_pd();
   auto s2 = _mm256_setzero_pd(), s3 = _mm256_setzero_pd();
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * row_step;
      s0 = _mm256_add_pd(s0, _mm256_loadu_pd(p));
      s1 = _mm256_add_pd(s1, _mm256_loadu_pd(p + 4));
      s2 = _mm256_add_pd(s2, _mm256_loadu_pd(p + 8));
      s3 = _mm256_add_pd(s3, _mm256_loadu_pd(p + 12));
   }

   if (has_edge) {
      for (int i = 0; i < OutCount; ++i) {
         const auto left = Src + std::ptrdiff_t(i) * row_step;
         const auto right = Src + std::ptrdiff_t(i + span) * row_step;
         store_rgba_strip_avx2(OutBase, OutStride, i, Count,
            blend_rgba_avx2(s0, left,      right,      edge, scale),
            blend_rgba_avx2(s1, left + 4,  right + 4,  edge, scale),
            blend_rgba_avx2(s2, left + 8,  right + 8,  edge, scale),
            blend_rgba_avx2(s3, left + 12, right + 12, edge, scale),
            zero, max255, half);

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i + 1) * row_step;
            const auto in_p  = Src + std::ptrdiff_t(i + 1 + width) * row_step;
            s0 = _mm256_add_pd(_mm256_sub_pd(s0, _mm256_loadu_pd(out_p)),      _mm256_loadu_pd(in_p));
            s1 = _mm256_add_pd(_mm256_sub_pd(s1, _mm256_loadu_pd(out_p + 4)),  _mm256_loadu_pd(in_p + 4));
            s2 = _mm256_add_pd(_mm256_sub_pd(s2, _mm256_loadu_pd(out_p + 8)),  _mm256_loadu_pd(in_p + 8));
            s3 = _mm256_add_pd(_mm256_sub_pd(s3, _mm256_loadu_pd(out_p + 12)), _mm256_loadu_pd(in_p + 12));
         }
      }
   }
   else {
      for (int i = 0; i < OutCount; ++i) {
         store_rgba_strip_avx2(OutBase, OutStride, i, Count,
            _mm256_mul_pd(s0, scale), _mm256_mul_pd(s1, scale),
            _mm256_mul_pd(s2, scale), _mm256_mul_pd(s3, scale),
            zero, max255, half);

         if (i + 1 < OutCount) {
            const auto out_p = Src + std::ptrdiff_t(i) * row_step;
            const auto in_p  = Src + std::ptrdiff_t(i + width) * row_step;
            s0 = _mm256_add_pd(_mm256_sub_pd(s0, _mm256_loadu_pd(out_p)),      _mm256_loadu_pd(in_p));
            s1 = _mm256_add_pd(_mm256_sub_pd(s1, _mm256_loadu_pd(out_p + 4)),  _mm256_loadu_pd(in_p + 4));
            s2 = _mm256_add_pd(_mm256_sub_pd(s2, _mm256_loadu_pd(out_p + 8)),  _mm256_loadu_pd(in_p + 8));
            s3 = _mm256_add_pd(_mm256_sub_pd(s3, _mm256_loadu_pd(out_p + 12)), _mm256_loadu_pd(in_p + 12));
         }
      }
   }
}

#endif // KOTUKU_AVX2

static void box_pass_rgba_strip_fallback(const double *Src, double *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;
   constexpr int row_step = BLUR_RGBA_STRIP_WIDTH * 4;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * row_step;
         const auto p1 = p0 + row_step;
         const auto p2 = p1 + row_step;
         auto dst = Dest + std::ptrdiff_t(i) * row_step;
         for (int c = 0; c < row_step; ++c) dst[c] = (p1[c] + f * (p0[c] + p2[c])) * scale;
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   double sum[row_step] = {};
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * row_step;
      for (int c = 0; c < row_step; ++c) sum[c] += p[c];
   }

   for (int i = 0; i < OutCount; ++i) {
      auto dst = Dest + std::ptrdiff_t(i) * row_step;
      if (has_edge) {
         const auto left = Src + std::ptrdiff_t(i) * row_step;
         const auto right = Src + std::ptrdiff_t(i + span) * row_step;
         for (int c = 0; c < row_step; ++c) dst[c] = (sum[c] + f * (left[c] + right[c])) * scale;
      }
      else {
         for (int c = 0; c < row_step; ++c) dst[c] = sum[c] * scale;
      }

      if (i + 1 < OutCount) {
         const auto out_p = Src + std::ptrdiff_t(i + has_edge) * row_step;
         const auto in_p  = Src + std::ptrdiff_t(i + has_edge + width) * row_step;
         for (int c = 0; c < row_step; ++c) sum[c] = (sum[c] - out_p[c]) + in_p[c];
      }
   }
}

static void box_pass_rgba_strip_to_u8_fallback(const double *Src, uint8_t *OutBase, int OutStride, int Count,
   int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;
   constexpr int row_step = BLUR_RGBA_STRIP_WIDTH * 4;
   const int channels = Count * 4;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         const auto p0 = Src + std::ptrdiff_t(i) * row_step;
         const auto p1 = p0 + row_step;
         const auto p2 = p1 + row_step;
         auto dst = OutBase + std::ptrdiff_t(i) * OutStride;
         for (int c = 0; c < channels; ++c) dst[c] = blur_round_byte((p1[c] + f * (p0[c] + p2[c])) * scale);
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   double sum[row_step] = {};
   for (int k = 0; k < width; ++k) {
      const auto p = Src + std::ptrdiff_t(has_edge + k) * row_step;
      for (int c = 0; c < channels; ++c) sum[c] += p[c];
   }

   for (int i = 0; i < OutCount; ++i) {
      auto dst = OutBase + std::ptrdiff_t(i) * OutStride;
      if (has_edge) {
         const auto left = Src + std::ptrdiff_t(i) * row_step;
         const auto right = Src + std::ptrdiff_t(i + span) * row_step;
         for (int c = 0; c < channels; ++c) dst[c] = blur_round_byte((sum[c] + f * (left[c] + right[c])) * scale);
      }
      else {
         for (int c = 0; c < channels; ++c) dst[c] = blur_round_byte(sum[c] * scale);
      }

      if (i + 1 < OutCount) {
         const auto out_p = Src + std::ptrdiff_t(i + has_edge) * row_step;
         const auto in_p  = Src + std::ptrdiff_t(i + has_edge + width) * row_step;
         for (int c = 0; c < channels; ++c) sum[c] = (sum[c] - out_p[c]) + in_p[c];
      }
   }
}

//********************************************************************************************************************
// Blurs one axis of a Width x Height RGBA8 region using three symmetric fractional box passes.  Each line is
// gathered with a 3*h apron on both sides so that all three passes evaluate the exact edge-extended convolution
// without boundary truncation, and without overwriting unread samples when InData == OutData.

static ERR blur_axis_rgba(extBlurFX *Effect, const uint8_t *InData, uint8_t *OutData,
   int Width, int Height, int InStride, int OutStride, bool Vertical, const box_params &Params,
   const blur_edge &Edge)
{
   if ((Width <= 0) or (Height <= 0)) return ERR::Okay;
   auto release = blur_scratch_scope(Effect);
   const int h = Params.pass_reach();
   if (not h) {
      if (InData != OutData) {
         for (int y = 0; y < Height; ++y) copymem(InData + std::ptrdiff_t(y) * InStride,
            OutData + std::ptrdiff_t(y) * OutStride, Width * 4);
      }
      return ERR::Okay;
   }

   const bool use_avx2 =
#ifdef KOTUKU_AVX2
      simd_has_avx2();
#else
      false;
#endif

   auto unpack_run = [use_avx2](const uint8_t *Src, double *Dest, int Count) {
#ifdef KOTUKU_AVX2
      if (use_avx2) {
         unpack_rgba_to_double_avx2(Src, Dest, Count);
         return;
      }
#endif
      unpack_rgba_to_double_fallback(Src, Dest, Count);
   };

   if (not Vertical) {
      int workers = filter_row_workers(Width, Height, 6);
      const size_t len_a = size_t(Width + 6 * h) * 4;
      const size_t len_b = size_t(Width + 4 * h) * 4;
      const size_t per_worker = len_a + len_b;
      double *scratch = nullptr;
      if (auto error = get_blur_scratch(Effect, per_worker, workers, scratch); error != ERR::Okay) {
         return error;
      }

      const int total = Width + 6 * h;
      const int k_start = (Edge.Start < Edge.End) ? std::clamp(3 * h + Edge.Start, 0, total) : total;
      const int k_end = (Edge.Start < Edge.End) ? std::clamp(3 * h + Edge.End, k_start, total) : total;

      filter_rows_limited(Width, 0, workers, [&](int Start, int End) {
         for (int w = Start; w < End; ++w) {
            const int y_start = w * Height / workers;
            const int y_end = (w + 1) * Height / workers;
            auto buf_a = scratch + size_t(w) * per_worker;
            auto buf_b = buf_a + len_a;

            auto gather_edge = [&](const uint8_t *LineIn, int First, int Last) {
               for (int k = First; k < Last; ++k) {
                  auto dst = buf_a + std::ptrdiff_t(k) * 4;
                  int idx;
                  if (Edge.resolve(int64_t(k) - 3 * h, idx)) {
                     const auto p = LineIn + std::ptrdiff_t(idx) * 4;
                     dst[0] = p[0]; dst[1] = p[1]; dst[2] = p[2]; dst[3] = p[3];
                  }
                  else {
                     dst[0] = 0; dst[1] = 0; dst[2] = 0; dst[3] = 0;
                  }
               }
            };

            for (int y = y_start; y < y_end; ++y) {
               const auto line_in = InData + std::ptrdiff_t(y) * InStride;
               auto line_out = OutData + std::ptrdiff_t(y) * OutStride;

               gather_edge(line_in, 0, k_start);
               if (k_start < k_end) {
                  unpack_run(line_in + std::ptrdiff_t(k_start - 3 * h) * 4,
                     buf_a + std::ptrdiff_t(k_start) * 4, k_end - k_start);
               }
               gather_edge(line_in, k_end, total);

               box3_line_rgba_to_u8(buf_a, buf_b, line_out, Width, Params, use_avx2);
            }
         }
      }, workers);
      return ERR::Okay;
   }

   const int total = Height + 6 * h;
   const int k_start = (Edge.Start < Edge.End) ? std::clamp(3 * h + Edge.Start, 0, total) : total;
   const int k_end = (Edge.Start < Edge.End) ? std::clamp(3 * h + Edge.End, k_start, total) : total;

   // Pre-resolve top and bottom apron row indices once so strips do not repeat Edge.resolve() per column strip.
   std::array<int, 3 * MAX_BOX_RADIUS> top_rows;
   std::array<int, 3 * MAX_BOX_RADIUS> bottom_rows;
   const int top_count = std::min(k_start, int(top_rows.size()));
   for (int k = 0; k < top_count; ++k) {
      int idx;
      top_rows[k] = Edge.resolve(int64_t(k) - 3 * h, idx) ? idx : -1;
   }
   const int bottom_count = std::min(total - k_end, int(bottom_rows.size()));
   for (int k = 0; k < bottom_count; ++k) {
      int idx;
      bottom_rows[k] = Edge.resolve(int64_t(k_end + k) - 3 * h, idx) ? idx : -1;
   }

   const int strips = (Width + BLUR_RGBA_STRIP_WIDTH - 1) / BLUR_RGBA_STRIP_WIDTH;
   int workers = filter_row_workers(Height, strips, BLUR_RGBA_STRIP_WIDTH * 6);
   constexpr size_t strip_row = size_t(BLUR_RGBA_STRIP_WIDTH) * 4;
   const size_t len_a = size_t(Height + 6 * h) * strip_row;
   const size_t len_b = size_t(Height + 4 * h) * strip_row;
   const size_t per_worker = len_a + len_b;
   double *scratch = nullptr;
   auto scratch_err = get_blur_scratch(Effect, per_worker, workers, scratch);

   if (scratch_err IS ERR::AllocMemory) {
      // Fall back to single-column scratch buffers when one full strip exceeds the remaining surface budget.
      workers = filter_row_workers(Height, Width, 6);
      const size_t col_a = size_t(Height + 6 * h) * 4;
      const size_t col_b = size_t(Height + 4 * h) * 4;
      const size_t col_per_worker = col_a + col_b;
      if (auto error = get_blur_scratch(Effect, col_per_worker, workers, scratch); error != ERR::Okay) {
         return error;
      }

      filter_rows_limited(Height, 0, workers, [&](int Start, int End) {
         for (int w = Start; w < End; ++w) {
            const int x_start = w * Width / workers;
            const int x_end = (w + 1) * Width / workers;
            auto buf_a = scratch + size_t(w) * col_per_worker;
            auto buf_b = buf_a + col_a;

            for (int x = x_start; x < x_end; ++x) {
               auto gather_pixel = [&](int K, int RowIdx) {
                  auto dst = buf_a + std::ptrdiff_t(K) * 4;
                  if (RowIdx >= 0) {
                     const auto p = InData + std::ptrdiff_t(RowIdx) * InStride + std::ptrdiff_t(x) * 4;
                     dst[0] = p[0]; dst[1] = p[1]; dst[2] = p[2]; dst[3] = p[3];
                  }
                  else {
                     dst[0] = 0; dst[1] = 0; dst[2] = 0; dst[3] = 0;
                  }
               };

               for (int k = 0; k < k_start; ++k) {
                  int idx;
                  const int row_idx = (k < top_count) ? top_rows[k]
                     : (Edge.resolve(int64_t(k) - 3 * h, idx) ? idx : -1);
                  gather_pixel(k, row_idx);
               }
               for (int k = k_start; k < k_end; ++k) gather_pixel(k, k - 3 * h);
               for (int k = k_end; k < total; ++k) {
                  const int off = k - k_end;
                  int idx;
                  const int row_idx = (off < bottom_count) ? bottom_rows[off]
                     : (Edge.resolve(int64_t(k) - 3 * h, idx) ? idx : -1);
                  gather_pixel(k, row_idx);
               }

#ifdef KOTUKU_AVX2
               if (use_avx2) {
                  box_pass_rgba_avx2(buf_a, buf_b, Height + 4 * h, Params);
                  box_pass_rgba_avx2(buf_b, buf_a, Height + 2 * h, Params);
                  box_pass_rgba_avx2(buf_a, buf_b, Height, Params);
               }
               else
#endif
               {
                  box_pass_rgba_fallback(buf_a, buf_b, Height + 4 * h, Params);
                  box_pass_rgba_fallback(buf_b, buf_a, Height + 2 * h, Params);
                  box_pass_rgba_fallback(buf_a, buf_b, Height, Params);
               }

               for (int y = 0; y < Height; ++y) {
                  const auto src = buf_b + std::ptrdiff_t(y) * 4;
                  auto dst = OutData + std::ptrdiff_t(y) * OutStride + std::ptrdiff_t(x) * 4;
                  dst[0] = blur_round_byte(src[0]);
                  dst[1] = blur_round_byte(src[1]);
                  dst[2] = blur_round_byte(src[2]);
                  dst[3] = blur_round_byte(src[3]);
               }
            }
         }
      }, workers);
      return ERR::Okay;
   }
   else if (scratch_err != ERR::Okay) return scratch_err;

   filter_rows_limited(Height, 0, workers, [&](int Start, int End) {
      for (int w = Start; w < End; ++w) {
         const int strip_start = w * strips / workers;
         const int strip_end = (w + 1) * strips / workers;
         auto buf_a = scratch + size_t(w) * per_worker;
         auto buf_b = buf_a + len_a;

         for (int strip = strip_start; strip < strip_end; ++strip) {
            const int x0 = strip * BLUR_RGBA_STRIP_WIDTH;
            const int count = std::min(BLUR_RGBA_STRIP_WIDTH, Width - x0);

            auto gather_row = [&](int K, int RowIdx) {
               auto dst = buf_a + std::ptrdiff_t(K) * strip_row;
               if (RowIdx >= 0) {
                  const auto row = InData + std::ptrdiff_t(RowIdx) * InStride + std::ptrdiff_t(x0) * 4;
                  unpack_run(row, dst, count);
                  if (count < BLUR_RGBA_STRIP_WIDTH) {
                     std::fill_n(dst + std::ptrdiff_t(count) * 4, size_t(BLUR_RGBA_STRIP_WIDTH - count) * 4, 0.0);
                  }
               }
               else std::fill_n(dst, strip_row, 0.0);
            };

            for (int k = 0; k < k_start; ++k) {
               int idx;
               const int row_idx = (k < top_count) ? top_rows[k] : (Edge.resolve(int64_t(k) - 3 * h, idx) ? idx : -1);
               gather_row(k, row_idx);
            }
            for (int k = k_start; k < k_end; ++k) gather_row(k, k - 3 * h);
            for (int k = k_end; k < total; ++k) {
               const int off = k - k_end;
               int idx;
               const int row_idx = (off < bottom_count) ? bottom_rows[off]
                  : (Edge.resolve(int64_t(k) - 3 * h, idx) ? idx : -1);
               gather_row(k, row_idx);
            }

            auto out_base = OutData + std::ptrdiff_t(x0) * 4;
#ifdef KOTUKU_AVX2
            if (use_avx2) {
               box_pass_rgba_strip_avx2(buf_a, buf_b, Height + 4 * h, Params);
               box_pass_rgba_strip_avx2(buf_b, buf_a, Height + 2 * h, Params);
               box_pass_rgba_strip_to_u8_avx2(buf_a, out_base, OutStride, count, Height, Params);
            }
            else
#endif
            {
               box_pass_rgba_strip_fallback(buf_a, buf_b, Height + 4 * h, Params);
               box_pass_rgba_strip_fallback(buf_b, buf_a, Height + 2 * h, Params);
               box_pass_rgba_strip_to_u8_fallback(buf_a, out_base, OutStride, count, Height, Params);
            }
         }
      }
   }, workers);
   return ERR::Okay;
}

//********************************************************************************************************************
// Scalar box passes for numeric row blurs.  NATIVE mode uses a subtraction-free prefix/suffix block sum over Src so
// extreme spikes cannot leave cancellation drift after they exit the window.

static void box_pass_double(const double *Src, double *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) Dest[i] = (Src[i + 1] + f * (Src[i] + Src[i + 2])) * scale;
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   double sum = 0.0;
   for (int k = 0; k < width; ++k) sum += Src[has_edge + k];

   for (int i = 0; i < OutCount; ++i) {
      Dest[i] = (has_edge ? (sum + f * (Src[i] + Src[i + span])) : sum) * scale;
      if (i + 1 < OutCount) sum = (sum - Src[i + has_edge]) + Src[i + has_edge + width];
   }
}

static void box_pass_native(const double *Src, double *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) Dest[i] = (Src[i + 1] + f * (Src[i] + Src[i + 2])) * scale;
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   const double *in = Src + has_edge;
   double suffix[MAX_BOX_RADIUS * 2 + 1];

   for (int block = 0; block < OutCount; block += width) {
      const int count = std::min(width, OutCount - block);
      double s = 0.0;
      for (int k = width - 1; k >= 0; --k) {
         s += in[block + k];
         suffix[k] = s;
      }

      double prefix = 0.0;
      for (int j = 0; j < count; ++j) {
         const int i = block + j;
         const double total = suffix[j] + prefix;
         Dest[i] = (has_edge ? (total + f * (Src[i] + Src[i + span])) : total) * scale;
         if (j + 1 < count) prefix += in[i + width];
      }
   }
}

static void box3_line_scalar(double *BufA, double *BufB, int Count, const box_params &Params, bool HeightMode)
{
   const int h = Params.pass_reach();
   if (HeightMode) {
      box_pass_double(BufA, BufB, Count + 4 * h, Params);
      box_pass_double(BufB, BufA, Count + 2 * h, Params);
      box_pass_double(BufA, BufB, Count, Params);
   }
   else {
      box_pass_native(BufA, BufB, Count + 4 * h, Params);
      box_pass_native(BufB, BufA, Count + 2 * h, Params);
      box_pass_native(BufA, BufB, Count, Params);
   }
}

//********************************************************************************************************************

constexpr int BLUR_STRIP_WIDTH = 8;

#ifdef KOTUKU_AVX2
KOTUKU_TARGET_AVX2 static void box_pass_height_strip_avx2(const std::array<double, BLUR_STRIP_WIDTH> *Src,
   std::array<double, BLUR_STRIP_WIDTH> *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm256_set1_pd(Params.Scale);
   const auto edge = _mm256_set1_pd(f);

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         for (int k = 0; k < BLUR_STRIP_WIDTH; k += 4) {
            const auto p0 = _mm256_loadu_pd(Src[i].data() + k);
            const auto p1 = _mm256_loadu_pd(Src[i + 1].data() + k);
            const auto p2 = _mm256_loadu_pd(Src[i + 2].data() + k);
            const auto out = _mm256_mul_pd(_mm256_add_pd(p1, _mm256_mul_pd(edge, _mm256_add_pd(p0, p2))), scale);
            _mm256_storeu_pd(Dest[i].data() + k, out);
         }
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   auto sum0 = _mm256_setzero_pd();
   auto sum1 = _mm256_setzero_pd();
   for (int k = 0; k < width; ++k) {
      sum0 = _mm256_add_pd(sum0, _mm256_loadu_pd(Src[has_edge + k].data()));
      sum1 = _mm256_add_pd(sum1, _mm256_loadu_pd(Src[has_edge + k].data() + 4));
   }

   for (int i = 0; i < OutCount; ++i) {
      auto v0 = sum0, v1 = sum1;
      if (has_edge) {
         v0 = _mm256_add_pd(v0, _mm256_mul_pd(edge,
            _mm256_add_pd(_mm256_loadu_pd(Src[i].data()), _mm256_loadu_pd(Src[i + span].data()))));
         v1 = _mm256_add_pd(v1, _mm256_mul_pd(edge,
            _mm256_add_pd(_mm256_loadu_pd(Src[i].data() + 4), _mm256_loadu_pd(Src[i + span].data() + 4))));
      }
      _mm256_storeu_pd(Dest[i].data(), _mm256_mul_pd(v0, scale));
      _mm256_storeu_pd(Dest[i].data() + 4, _mm256_mul_pd(v1, scale));

      if (i + 1 < OutCount) {
         sum0 = _mm256_add_pd(_mm256_sub_pd(sum0, _mm256_loadu_pd(Src[i + has_edge].data())),
            _mm256_loadu_pd(Src[i + has_edge + width].data()));
         sum1 = _mm256_add_pd(_mm256_sub_pd(sum1, _mm256_loadu_pd(Src[i + has_edge].data() + 4)),
            _mm256_loadu_pd(Src[i + has_edge + width].data() + 4));
      }
   }
}

KOTUKU_TARGET_AVX2 static void box_pass_native_strip_avx2(const std::array<double, BLUR_STRIP_WIDTH> *Src,
   std::array<double, BLUR_STRIP_WIDTH> *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const auto scale = _mm256_set1_pd(Params.Scale);
   const auto edge = _mm256_set1_pd(f);

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         for (int k = 0; k < BLUR_STRIP_WIDTH; k += 4) {
            const auto p0 = _mm256_loadu_pd(Src[i].data() + k);
            const auto p1 = _mm256_loadu_pd(Src[i + 1].data() + k);
            const auto p2 = _mm256_loadu_pd(Src[i + 2].data() + k);
            const auto out = _mm256_mul_pd(_mm256_add_pd(p1, _mm256_mul_pd(edge, _mm256_add_pd(p0, p2))), scale);
            _mm256_storeu_pd(Dest[i].data() + k, out);
         }
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   const auto in = Src + has_edge;
   std::array<double, BLUR_STRIP_WIDTH> suffix[MAX_BOX_RADIUS * 2 + 1];

   for (int block = 0; block < OutCount; block += width) {
      const int count = std::min(width, OutCount - block);
      auto s0 = _mm256_setzero_pd();
      auto s1 = _mm256_setzero_pd();
      for (int k = width - 1; k >= 0; --k) {
         s0 = _mm256_add_pd(s0, _mm256_loadu_pd(in[block + k].data()));
         s1 = _mm256_add_pd(s1, _mm256_loadu_pd(in[block + k].data() + 4));
         _mm256_storeu_pd(suffix[k].data(), s0);
         _mm256_storeu_pd(suffix[k].data() + 4, s1);
      }

      auto p0 = _mm256_setzero_pd();
      auto p1 = _mm256_setzero_pd();
      for (int j = 0; j < count; ++j) {
         const int i = block + j;
         auto v0 = _mm256_add_pd(_mm256_loadu_pd(suffix[j].data()), p0);
         auto v1 = _mm256_add_pd(_mm256_loadu_pd(suffix[j].data() + 4), p1);
         if (has_edge) {
            v0 = _mm256_add_pd(v0, _mm256_mul_pd(edge,
               _mm256_add_pd(_mm256_loadu_pd(Src[i].data()), _mm256_loadu_pd(Src[i + span].data()))));
            v1 = _mm256_add_pd(v1, _mm256_mul_pd(edge,
               _mm256_add_pd(_mm256_loadu_pd(Src[i].data() + 4), _mm256_loadu_pd(Src[i + span].data() + 4))));
         }
         _mm256_storeu_pd(Dest[i].data(), _mm256_mul_pd(v0, scale));
         _mm256_storeu_pd(Dest[i].data() + 4, _mm256_mul_pd(v1, scale));

         if (j + 1 < count) {
            p0 = _mm256_add_pd(p0, _mm256_loadu_pd(in[i + width].data()));
            p1 = _mm256_add_pd(p1, _mm256_loadu_pd(in[i + width].data() + 4));
         }
      }
   }
}
#endif

static void box_pass_height_strip_scalar(const std::array<double, BLUR_STRIP_WIDTH> *Src,
   std::array<double, BLUR_STRIP_WIDTH> *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         for (int k = 0; k < BLUR_STRIP_WIDTH; ++k) {
            Dest[i][k] = (Src[i + 1][k] + f * (Src[i][k] + Src[i + 2][k])) * scale;
         }
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   double sum[BLUR_STRIP_WIDTH] = {};
   for (int j = 0; j < width; ++j) {
      for (int k = 0; k < BLUR_STRIP_WIDTH; ++k) sum[k] += Src[has_edge + j][k];
   }

   for (int i = 0; i < OutCount; ++i) {
      if (has_edge) {
         for (int k = 0; k < BLUR_STRIP_WIDTH; ++k) {
            Dest[i][k] = (sum[k] + f * (Src[i][k] + Src[i + span][k])) * scale;
         }
      }
      else {
         for (int k = 0; k < BLUR_STRIP_WIDTH; ++k) Dest[i][k] = sum[k] * scale;
      }

      if (i + 1 < OutCount) {
         for (int k = 0; k < BLUR_STRIP_WIDTH; ++k) {
            sum[k] = (sum[k] - Src[i + has_edge][k]) + Src[i + has_edge + width][k];
         }
      }
   }
}

static void box_pass_native_strip_scalar(const std::array<double, BLUR_STRIP_WIDTH> *Src,
   std::array<double, BLUR_STRIP_WIDTH> *Dest, int OutCount, const box_params &Params)
{
   if (OutCount <= 0) return;
   const int r = Params.Radius;
   const double f = Params.Edge;
   const double scale = Params.Scale;

   if (r IS 0) {
      for (int i = 0; i < OutCount; ++i) {
         for (int k = 0; k < BLUR_STRIP_WIDTH; ++k) {
            Dest[i][k] = (Src[i + 1][k] + f * (Src[i][k] + Src[i + 2][k])) * scale;
         }
      }
      return;
   }

   const int has_edge = int(f > 0.0);
   const int width = 2 * r + 1;
   const int span = 2 * (r + has_edge);
   const auto in = Src + has_edge;
   std::array<double, BLUR_STRIP_WIDTH> suffix[MAX_BOX_RADIUS * 2 + 1];

   for (int block = 0; block < OutCount; block += width) {
      const int count = std::min(width, OutCount - block);
      double s[BLUR_STRIP_WIDTH] = {};
      for (int k = width - 1; k >= 0; --k) {
         for (int c = 0; c < BLUR_STRIP_WIDTH; ++c) {
            s[c] += in[block + k][c];
            suffix[k][c] = s[c];
         }
      }

      double p[BLUR_STRIP_WIDTH] = {};
      for (int j = 0; j < count; ++j) {
         const int i = block + j;
         if (has_edge) {
            for (int c = 0; c < BLUR_STRIP_WIDTH; ++c) {
               Dest[i][c] = ((suffix[j][c] + p[c]) + f * (Src[i][c] + Src[i + span][c])) * scale;
            }
         }
         else {
            for (int c = 0; c < BLUR_STRIP_WIDTH; ++c) Dest[i][c] = (suffix[j][c] + p[c]) * scale;
         }

         if (j + 1 < count) {
            for (int c = 0; c < BLUR_STRIP_WIDTH; ++c) p[c] += in[i + width][c];
         }
      }
   }
}

//********************************************************************************************************************

template<class READ>
static ERR blur_numeric_rows(extBlurFX *Effect, const READ &Read, float *Dest, int Width, int Rows, int Stride,
   int Components, const box_params &Params, const blur_edge &Edge, bool HeightMode)
{
   if ((Width <= 0) or (Rows <= 0)) return ERR::Okay;
   auto release = blur_scratch_scope(Effect);
   const int h = Params.pass_reach();
   int workers = filter_row_workers(Width, Rows, 6);
   const size_t len_a = size_t(Width + 6 * h);
   const size_t len_b = size_t(Width + 4 * h);
   const size_t per_worker = len_a + len_b;
   double *scratch = nullptr;
   if (auto error = get_blur_scratch(Effect, per_worker, workers, scratch); error != ERR::Okay) {
      return error;
   }

   filter_rows_limited(Width, 0, workers, [&](int Start, int End) {
      for (int w = Start; w < End; ++w) {
         const int y_start = w * Rows / workers;
         const int y_end = (w + 1) * Rows / workers;
         auto buf_a = scratch + size_t(w) * per_worker;
         auto buf_b = buf_a + len_a;
         const int total = Width + 6 * h;

         for (int y = y_start; y < y_end; ++y) {
            for (int k = 0; k < total;) {
               const int64_t pos = int64_t(k) - 3 * h;
               if ((pos >= Edge.Start) and (pos < Edge.End)) {
                  const int n = std::min(total - k, int(Edge.End - pos));
                  Read(int(pos), y, n, [&](int Offset, float V) { buf_a[k + Offset] = V; });
                  k += n;
               }
               else {
                  int x;
                  if (Edge.resolve(pos, x)) Read(x, y, 1, [&](int, float V) { buf_a[k] = V; });
                  else buf_a[k] = 0.0;
                  ++k;
               }
            }

            box3_line_scalar(buf_a, buf_b, Width, Params, HeightMode);

            auto row = Dest + std::ptrdiff_t(y) * Stride;
            if (HeightMode) {
               for (int x = 0; x < Width; ++x) {
                  row[std::ptrdiff_t(x) * Components] = float(std::clamp(buf_b[x], 0.0, 1.0));
               }
            }
            else {
               for (int x = 0; x < Width; ++x) row[std::ptrdiff_t(x) * Components] = float(buf_b[x]);
            }
         }
      }
   }, workers);
   return ERR::Okay;
}

//********************************************************************************************************************

template<class READ>
static ERR blur_numeric_columns(extBlurFX *Effect, const READ &Read, float *Dest, int Width, int Height, int Stride,
   int Components, const box_params &Params, const blur_edge &Edge, bool HeightMode)
{
   if ((Width <= 0) or (Height <= 0)) return ERR::Okay;
   auto release = blur_scratch_scope(Effect);
   const int h = Params.pass_reach();
   constexpr int lanes = BLUR_STRIP_WIDTH;
   const int strips = Width / lanes + (Width % lanes != 0);
   int workers = filter_row_workers(Height, strips, lanes * 6);

   const int total = Height + 6 * h;
   const int k_start = (Edge.Start < Edge.End) ? std::clamp(3 * h + Edge.Start, 0, total) : total;
   const int k_end = (Edge.Start < Edge.End) ? std::clamp(3 * h + Edge.End, k_start, total) : total;

   std::array<int, 3 * MAX_BOX_RADIUS> top_rows;
   std::array<int, 3 * MAX_BOX_RADIUS> bottom_rows;
   const int top_count = std::min(k_start, int(top_rows.size()));
   for (int k = 0; k < top_count; ++k) {
      int y;
      top_rows[k] = Edge.resolve(int64_t(k) - 3 * h, y) ? y : -1;
   }
   const int bottom_count = std::min(total - k_end, int(bottom_rows.size()));
   for (int k = 0; k < bottom_count; ++k) {
      int y;
      bottom_rows[k] = Edge.resolve(int64_t(k_end + k) - 3 * h, y) ? y : -1;
   }

   using strip_block = std::array<double, lanes>;
   const size_t len_a = size_t(Height + 6 * h);
   const size_t len_b = size_t(Height + 4 * h);
   const size_t per_worker = len_a + len_b;
   strip_block *scratch = nullptr;
   auto scratch_err = get_blur_scratch(Effect, per_worker, workers, scratch);

   if (scratch_err IS ERR::AllocMemory) {
      // Fall back to single-column scratch buffers when one full strip exceeds the remaining surface budget.
      workers = filter_row_workers(Height, Width, 6);
      double *col_scratch = nullptr;
      if (auto error = get_blur_scratch(Effect, per_worker, workers, col_scratch); error != ERR::Okay) {
         return error;
      }

      filter_rows_limited(Height, 0, workers, [&](int Start, int End) {
         for (int w = Start; w < End; ++w) {
            const int x_start = w * Width / workers;
            const int x_end = (w + 1) * Width / workers;
            auto buf_a = col_scratch + size_t(w) * per_worker;
            auto buf_b = buf_a + len_a;
            std::array<float, lanes> row_in;

            for (int x = x_start; x < x_end; ++x) {
               auto gather_sample = [&](int K, int RowIdx) {
                  if (RowIdx >= 0) {
                     Read(x, RowIdx, 1, row_in);
                     buf_a[K] = row_in[0];
                  }
                  else buf_a[K] = 0.0;
               };

               for (int k = 0; k < k_start; ++k) {
                  int y;
                  const int row_idx = (k < top_count) ? top_rows[k]
                     : (Edge.resolve(int64_t(k) - 3 * h, y) ? y : -1);
                  gather_sample(k, row_idx);
               }
               for (int k = k_start; k < k_end; ++k) gather_sample(k, k - 3 * h);
               for (int k = k_end; k < total; ++k) {
                  const int off = k - k_end;
                  int y;
                  const int row_idx = (off < bottom_count) ? bottom_rows[off]
                     : (Edge.resolve(int64_t(k) - 3 * h, y) ? y : -1);
                  gather_sample(k, row_idx);
               }

               box3_line_scalar(buf_a, buf_b, Height, Params, HeightMode);

               if (HeightMode) {
                  for (int y = 0; y < Height; ++y) {
                     Dest[std::ptrdiff_t(y) * Stride + std::ptrdiff_t(x) * Components] =
                        float(std::clamp(buf_b[y], 0.0, 1.0));
                  }
               }
               else {
                  for (int y = 0; y < Height; ++y) {
                     Dest[std::ptrdiff_t(y) * Stride + std::ptrdiff_t(x) * Components] = float(buf_b[y]);
                  }
               }
            }
         }
      }, workers);
      return ERR::Okay;
   }
   else if (scratch_err != ERR::Okay) return scratch_err;

   const bool use_avx2 =
#ifdef KOTUKU_AVX2
      simd_has_avx2();
#else
      false;
#endif

   filter_rows_limited(Height, 0, workers, [&](int Start, int End) {
      for (int w = Start; w < End; ++w) {
         const int strip_start = w * strips / workers;
         const int strip_end = (w + 1) * strips / workers;
         auto buf_a = scratch + size_t(w) * per_worker;
         auto buf_b = buf_a + len_a;

         for (int strip = strip_start; strip < strip_end; ++strip) {
            const int x = strip * lanes;
            const int count = std::min(lanes, Width - x);
            std::array<float, lanes> row_in;

            auto gather_row = [&](int K, int RowIdx) {
               if (RowIdx >= 0) {
                  Read(x, RowIdx, count, row_in);
                  for (int s = 0; s < lanes; ++s) buf_a[K][s] = row_in[s];
               }
               else buf_a[K].fill(0.0);
            };

            for (int k = 0; k < k_start; ++k) {
               int y;
               const int row_idx = (k < top_count) ? top_rows[k] : (Edge.resolve(int64_t(k) - 3 * h, y) ? y : -1);
               gather_row(k, row_idx);
            }
            for (int k = k_start; k < k_end; ++k) gather_row(k, k - 3 * h);
            for (int k = k_end; k < total; ++k) {
               const int off = k - k_end;
               int y;
               const int row_idx = (off < bottom_count) ? bottom_rows[off]
                  : (Edge.resolve(int64_t(k) - 3 * h, y) ? y : -1);
               gather_row(k, row_idx);
            }

            if (HeightMode) {
#ifdef KOTUKU_AVX2
               if (use_avx2) {
                  box_pass_height_strip_avx2(buf_a, buf_b, Height + 4 * h, Params);
                  box_pass_height_strip_avx2(buf_b, buf_a, Height + 2 * h, Params);
                  box_pass_height_strip_avx2(buf_a, buf_b, Height, Params);
               }
               else
#endif
               {
                  box_pass_height_strip_scalar(buf_a, buf_b, Height + 4 * h, Params);
                  box_pass_height_strip_scalar(buf_b, buf_a, Height + 2 * h, Params);
                  box_pass_height_strip_scalar(buf_a, buf_b, Height, Params);
               }

               for (int y = 0; y < Height; ++y) {
                  auto row = Dest + std::ptrdiff_t(y) * Stride + std::ptrdiff_t(x) * Components;
                  for (int s = 0; s < count; ++s) {
                     row[std::ptrdiff_t(s) * Components] = float(std::clamp(buf_b[y][s], 0.0, 1.0));
                  }
               }
            }
            else {
#ifdef KOTUKU_AVX2
               if (use_avx2) {
                  box_pass_native_strip_avx2(buf_a, buf_b, Height + 4 * h, Params);
                  box_pass_native_strip_avx2(buf_b, buf_a, Height + 2 * h, Params);
                  box_pass_native_strip_avx2(buf_a, buf_b, Height, Params);
               }
               else
#endif
               {
                  box_pass_native_strip_scalar(buf_a, buf_b, Height + 4 * h, Params);
                  box_pass_native_strip_scalar(buf_b, buf_a, Height + 2 * h, Params);
                  box_pass_native_strip_scalar(buf_a, buf_b, Height, Params);
               }

               for (int y = 0; y < Height; ++y) {
                  auto row = Dest + std::ptrdiff_t(y) * Stride + std::ptrdiff_t(x) * Components;
                  for (int s = 0; s < count; ++s) row[std::ptrdiff_t(s) * Components] = float(buf_b[y][s]);
               }
            }
         }
      }
   }, workers);
   return ERR::Okay;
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
   double SigmaX, double SigmaY)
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

   const auto params_x = make_box_params(SigmaX);
   const auto params_y = make_box_params(SigmaY);
   const bool blur_x = params_x.active(), blur_y = params_y.active();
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
         if (auto error = blur_numeric_rows(Self, read_row, horizontal ? horizontal : dest + c, width,
             horizontal ? rows : height, horizontal ? width : stride, horizontal ? 1 : components,
             params_x, edge_x, height_mode); error != ERR::Okay) return error;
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
         if (auto error = blur_numeric_columns(Self, read_strip, dest + c, width, height, stride, components,
             params_y, edge_y, height_mode); error != ERR::Okay) return error;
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
// Evaluates the exact three-pass symmetric fractional box kernel for per-pixel mapped blurs.  Both axes use the
// destination pixel's standard deviations, matching the fixed three-pass blur wherever the parameter map is flat.

struct box3_kernel {
   double Weight[3 * MAX_BOX_RADIUS + 1];
   int Reach = 0;

   void build(const box_params &Params) {
      const int h = Params.pass_reach();
      Reach = 3 * h;
      if (not h) {
         Weight[0] = 1.0;
         return;
      }

      const int r = Params.Radius;
      const double f = Params.Edge;
      const double scale = Params.Scale;
      const int centre = 3 * h;

      double buf_a[6 * MAX_BOX_RADIUS + 1];
      double buf_b[7 * MAX_BOX_RADIUS + 1];
      std::fill_n(buf_a, 6 * h + 1, 0.0);
      for (int i = -r; i <= r; ++i) buf_a[centre + i] = scale;
      if (f > 0.0) {
         buf_a[centre - h] = f * scale;
         buf_a[centre + h] = f * scale;
      }

      // Pass 2 writes buf_b[h .. 5*h]; pass 3 reads buf_b[2*h .. 7*h], so only the trailing 2*h entries need zeroing.
      std::fill_n(buf_b + 5 * h + 1, 2 * h, 0.0);
      box_pass_double(buf_a, buf_b + h, 4 * h + 1, Params);
      box_pass_double(buf_b + 2 * h, Weight, 3 * h + 1, Params);
   }
};

template<class Channel, size_t N, class Read>
static std::array<Channel, N> mapped_blur_axis(const box3_kernel &Kernel, bool HeightMode, Read Sample)
{
   if (not Kernel.Reach) return Sample(0);
   std::array<double, N> sum {};
   for (int i = -Kernel.Reach; i <= Kernel.Reach; ++i) {
      const auto pixel = Sample(i);
      const double w = Kernel.Weight[std::abs(i)];
      for (size_t c = 0; c < N; ++c) sum[c] += double(pixel[c]) * w;
   }

   std::array<Channel, N> result;
   for (size_t c = 0; c < N; ++c) {
      if constexpr (std::is_same_v<Channel, uint8_t>) result[c] = blur_round_byte(sum[c]);
      else result[c] = float(HeightMode ? std::clamp(sum[c], 0.0, 1.0) : sum[c]);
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
   auto max_reach = [](const filter_param_sampler &Map) {
      const double sigma = Map.Bound ? std::max({ Map.Min, Map.Max, Map.Constant }) : Map.Constant;
      return make_box_params(sigma).total_reach();
   };
   const int max_x = max_reach(Maps.X), max_y = max_reach(Maps.Y);
   const size_t taps = size_t(2 * max_x + 1) * size_t(2 * max_y + 1);
   if (size_t(Output.width()) * Output.height() > BLUR_MAX_MAPPED_WORK / taps) return ERR::OutOfRange;

   const auto &origin = Effect.Filter->Render->VectorClip;
   const bool height_mode = Effect.OutputMode IS FOM::HEIGHT;
   const auto edge = Effect.EdgeMode;
   filter_rows(Output.width(), Output.top, Output.bottom, [&](int Start, int End) {
      double cached_sx = -1.0, cached_sy = -1.0;
      box3_kernel kx, ky;

      for (int y = Start; y < End; ++y) {
         const int64_t sy = int64_t(origin.top) + y;
         for (int x = Output.left; x < Output.right; ++x) {
            const int64_t sx = int64_t(origin.left) + x;
            const double sigma_x = std::clamp(Maps.X.sample_pixel(sx, sy), 0.0, MAX_BLUR_SIGMA);
            const double sigma_y = std::clamp(Maps.Y.sample_pixel(sx, sy), 0.0, MAX_BLUR_SIGMA);
            if (sigma_x != cached_sx) {
               kx.build(make_box_params(sigma_x));
               cached_sx = sigma_x;
            }
            const box3_kernel *ky_ptr = &kx;
            if (sigma_y != sigma_x) {
               if (sigma_y != cached_sy) {
                  ky.build(make_box_params(sigma_y));
                  cached_sy = sigma_y;
               }
               ky_ptr = &ky;
            }

            const int ix = int(sx - Source.OriginX), iy = int(sy - Source.OriginY);
            if ((not kx.Reach) and (not ky_ptr->Reach)) {
               Store(x, y, ix, iy, std::array<Channel, N>{}, true);
               continue;
            }

            const auto value = mapped_blur_axis<Channel, N>(*ky_ptr, height_mode, [&](int DY) {
               const int ty = filter_edge_index(int64_t(iy) + DY, Region.top, Region.bottom,
                  ky_ptr->Reach ? edge : FEM::TRANSPARENT);
               if (ty < 0) return std::array<Channel, N>{};
               return mapped_blur_axis<Channel, N>(kx, height_mode, [&](int DX) {
                  const int tx = filter_edge_index(int64_t(ix) + DX, Region.left, Region.right,
                     kx.Reach ? edge : FEM::TRANSPARENT);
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
   double Weight[MAX_HDR_BLUR_REACH + 1];
   int Reach;

   static int reach(double Sigma) {
      return int(std::ceil(std::clamp(3.0 * Sigma, 0.0, double(MAX_HDR_BLUR_REACH))));
   }

   explicit hdr_gaussian(double Sigma) : Reach(reach(Sigma)) {
      Weight[0] = 1;
      double sum = 1;
      for (int i=1; i <= Reach; ++i) {
         const double distance = double(i) / Sigma;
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
         int index;
         if (not Edge.resolve(int64_t(Centre) + i, index)) continue;
         const auto p = Sample(index);
         const double w = Weight[std::abs(i)];
         for (int c=0; c < 4; ++c) result[c] += p[c] * w;
      }
      return result;
   }
};

static ERR draw_hdr_blur(extBlurFX *Self, const filter_surface_view &Source, const filter_step *Producer,
   double SigmaX, double SigmaY, const blur_maps *Maps = nullptr)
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
         const double sigma = Map.Bound ? std::max({ Map.Min, Map.Max, Map.Constant }) : Map.Constant;
         return 2 * hdr_gaussian::reach(sigma) + 1;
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
   const hdr_gaussian kx(SigmaX), ky(SigmaY);
   int workers = filter_row_workers(clip.height(), clip.width(), 1 + kx.Reach + ky.Reach);
   const bool two_pass = kx.Reach and ky.Reach;
   float *scratch = nullptr;
   if (two_pass) {
      const size_t per_worker = size_t(region.height()) * 4;
      if (auto error = get_blur_scratch(Self, per_worker, workers, scratch); error != ERR::Okay) return error;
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
// Separable three-pass symmetric fractional box blur (variance-matched Gaussian approximation).
//
// Note that blurring is always performed with premultiplied colour values; otherwise the function will output pixels
// that are darkly tinted.

static ERR BLURFX_Draw(extBlurFX *Self, struct acDraw *Args)
{
   auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto producer = step->Inputs.front().Producer;
   double sx, sy;
   Self->sigmas(sx, sy);

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (has_param_maps(Self)) {
      blur_maps maps;
      const auto [scale_x, scale_y] = Self->sigma_scales();
      if (auto error = prepare_param_sampler(Self, BLUR_PARAM_SX, sx, maps.X, 1.0, scale_x);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, BLUR_PARAM_SY, sy, maps.Y, 1.0, scale_y);
          error != ERR::Okay) return error;
      if (maps.variable() and (step->Format IS filter_surface_format::RGBA_F32)) {
         return draw_hdr_blur(Self, source, producer, sx, sy, &maps);
      }
      if (maps.variable()) return draw_mapped_blur(Self, source, producer, step->Format, maps);
   }
   if (step->Format IS filter_surface_format::RGBA_F32) return draw_hdr_blur(Self, source, producer, sx, sy);
   if (step->Format != filter_surface_format::RGBA8) return draw_numeric_blur(Self, source, producer, sx, sy);

   auto outBmp = Self->Target;
   if ((not outBmp) or (outBmp->BytesPerPixel != 4)) return ERR::InvalidState;

   const auto params_x = make_box_params(sx);
   const auto params_y = make_box_params(sy);
   const bool blur_x = params_x.active();
   const bool blur_y = params_y.active();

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

   if (blur_x) {
      auto error = blur_axis_rgba(Self, in_data, out_data, w, h, input.Stride, outBmp->LineWidth,
         false, params_x, edge_x);
      if (error != ERR::Okay) return error;
   }
   if (blur_y) {
      auto error = blur_axis_rgba(Self, blur_x ? out_data : in_data, out_data, w, h,
         blur_x ? outBmp->LineWidth : input.Stride, outBmp->LineWidth, true, params_y, edge_y);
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

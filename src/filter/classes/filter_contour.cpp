/*********************************************************************************************************************

-CLASS-
ContourFX: Computes the Euclidean distance from each pixel to the boundary of a silhouette.

ContourFX measures how far each pixel lies from the outline of the shape in @FilterEffect.Input.  The input is a
mask: pixels at or above #Threshold are inside the shape, and other pixels are outside it.  For a colour input,
#Channel selects the component that supplies the mask, which is alpha by default.  A floating-point input, such as the
output of an effect with an `OutputMode` of `HEIGHT`, is read directly.

The result is a signed distance field.  By default distances are negative inside the shape, zero on its boundary and
positive outside it.  #Mode can restrict the field to one side of the boundary, or make it unsigned.  Distances are
measured in render pixels and are clamped to #Range, and #Units can normalise them to a fraction of the range.

A single distance field can drive several effects at once.  @GradientMapFX can draw it as concentric contour bands,
outlines and glows.  @MathFX can shape it into a bevel profile for @LightingFX.  Because the field is computed once,
changing the downstream effects does not require it to be computed again.

#Precision selects how the boundary is located.  The default of `ANTI_ALIASED` reconstructs the boundary to sub-pixel
accuracy from anti-aliased coverage, so that curves and diagonals produce smooth contours.  `BINARY` classifies each
pixel by the threshold alone and places the boundary midway between pixel centres.

#OutputMode selects what is produced.  `SCALAR`, the default, outputs the distance as a floating-point scalar map.
`VECTOR` outputs the unit direction away from the nearest boundary as a floating-point vector map.  `IMAGE` outputs a
greyscale or colour-mapped preview of the field.  Floating-point maps cannot be the final effect of a filter.

Distances are measured with an isotropic metric in render pixels.  A non-uniform client transform produces circular
contours on the display rather than elliptical contours in the client's user space.

-END-

Future work:

- Analytic path-space SDF / MSDF generator directly from `VectorPath` / `VectorText` geometry for infinite-zoom
  sharp corners.

- Optional `Anisotropic` / primitive-space EDT (`(dx / sx)² + (dy / sy)²`) if user-space distance under non-uniform
  transforms is later requested.

- Periodic (`FEM::REPEAT` / `FEM::MIRROR`) wrapped distance transforms for seamlessly tileable SDF height maps.

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"
#include "signed_distance.h"
#include "filter_derivatives.h"
#include "filter_colour_ramp.h"

// Coordinate and area limits for a distance transform. The draw's storage limit also applies to its workspace.

static constexpr double CONTOUR_MAX_RANGE = 4096;
static constexpr size_t CONTOUR_MAX_WORK = size_t(4096) * 4096;

static filter_surface_format contour_output_format(FOM Mode)
{
   switch (Mode) {
      case FOM::IMAGE:  return filter_surface_format::RGBA8;
      case FOM::VECTOR: return filter_surface_format::VECTOR_F32;
      default:          return filter_surface_format::SCALAR_F32;
   }
}

class extContourFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CONTOURFX;
   static constexpr CSTRING CLASS_NAME = "ContourFX";
   using create = kt::Create<extContourFX>;

   // Exported fields follow the order of the field table.  Eight-byte fields precede four-byte fields.
   std::string ColourMap;
   kt::vector<GradientStop> Stops;
   Unit Range = Unit(32.0);
   double Threshold = 0.5;
   CNM Mode = CNM::SIGNED;
   CNE Precision = CNE::ANTI_ALIASED;
   CNU Units = CNU::PIXELS;
   MCH Channel = MCH::ALPHA;
   FEM EdgeMode = FEM::TRANSPARENT;
   FOM OutputMode = FOM::SCALAR;

   // Private draw state starts here.

   extFilterCurve *ProfileCurve = nullptr;
   enum : uint16_t { PROFILE };
   static const std::array<filter_curve_slot, 1> CurveSlots;
   filter_effect_extension Extension = {
      .Format = filter_surface_format::SCALAR_F32,
      .Curves = CurveSlots,
      .CurveActive = [](const extFilterEffect *Effect, uint16_t Slot) {
         return ((const extContourFX *)Effect)->OutputMode != FOM::VECTOR;
      }
   };
   std::unique_ptr<GradientColours> Colours;

   extContourFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;
   }

   // The number of pixels beyond the range at which the result can depend on the input.

   int reach_padding() const {
      return (Precision IS CNE::BINARY) ? signed_distance::BINARY_REACH : signed_distance::ANTI_ALIASED_REACH;
   }

   filter_sampling sampling() const;
};

const std::array<filter_curve_slot, 1> extContourFX::CurveSlots {
   make_filter_curve_slot<extContourFX, &extContourFX::ProfileCurve>("Profile", "profile", PROFILE)
};

using CONTOURFX_Profile = filter_curve_fields<extContourFX::PROFILE>;

//********************************************************************************************************************
// Resolves Range in render pixels.  A percentage refers to the normalised diagonal of the filter region, and bounding
// box units to the normalised diagonal of the client bounds.  The larger axis scale of the client transform converts
// the length to render pixels, as the distance metric is isotropic in render pixels.  Returns ERR::NothingDone for a
// range that resolves to zero.

static ERR resolve_contour_range(const extContourFX &Effect, const filter_render_context &Render, double &Pixels)
{
   const double region = filter_render_context::normalised_diagonal(Render.FilterRegion.width(),
      Render.FilterRegion.height());
   const double unit_scale = (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) ?
      filter_render_context::normalised_diagonal(Render.ClientBounds.width(), Render.ClientBounds.height()) : 1.0;
   const double length = Effect.Range.Value * (Effect.Range.scaled() ? region : unit_scale);
   const auto [sx, sy] = Render.axis_scales();
   Pixels = length * std::max(sx, sy);

   if (not std::isfinite(Pixels)) return ERR::OutOfRange;
   if (Pixels > CONTOUR_MAX_RANGE) {
      kt::Log("ContourFX").warning("Range of %.1f render pixels exceeds the limit of %.0f.", Pixels,
         CONTOUR_MAX_RANGE);
      return ERR::OutOfRange;
   }
   if (Pixels <= 0) return ERR::NothingDone;
   return ERR::Okay;
}

//********************************************************************************************************************
// A distance can be reached from the boundary at up to the range, and the boundary is reconstructed from the input
// pixels around it.  Clamped pixels read the nearest edge of the input, which clamps_filter_input() reserves.

filter_sampling extContourFX::sampling() const
{
   constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
   if ((not Filter) or (not Filter->Render)) return { filter_access::BOUNDED, invalid, invalid };

   double range;
   if (auto error = resolve_contour_range(*this, *Filter->Render, range); error != ERR::Okay) {
      if (error IS ERR::NothingDone) return {};
      return { filter_access::BOUNDED, invalid, invalid, false, error };
   }

   const double reach = std::ceil(range) + reach_padding();
   return { filter_access::BOUNDED, reach, reach };
}

//********************************************************************************************************************
// SIMD row encoders for the final ContourFX output pass (SSE2, AVX2, NEON, scalar).

namespace contour_encode_simd {

inline void encode_scalar_row_scalar(const float *Src, float *Dst, int Count, float Scale)
{
   for (int x = 0; x < Count; x++) Dst[x] = (Src[x] * Scale) + 0.0f;
}

inline void encode_vector_row_scalar(const float *Src, float *Dst, int Count)
{
   for (int x = 0; x < Count; x++) Dst[x] = Src[x] + 0.0f;
}

inline void encode_image_row_scalar(const float *Src, uint8_t *Dst, int Count, float Scale, float Bias,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A, bool LinearRGB, const GradientColours *Colours)
{
   for (int x = 0; x < Count; x++) {
      const float value = std::clamp(Src[x] * Scale + Bias, 0.0f, 1.0f);
      const auto level = uint8_t(int(value * 255.0f + 0.5f));
      uint8_t *pixel = Dst + std::ptrdiff_t(x) * 4;
      if (Colours) {
         const auto &rgb = Colours->table[level];
         pixel[R] = rgb.r;
         pixel[G] = rgb.g;
         pixel[B] = rgb.b;
         pixel[A] = rgb.a;
      }
      else {
         pixel[R] = pixel[G] = pixel[B] = LinearRGB ? glLinearRGB.invert(level) : level;
         pixel[A] = 255;
      }
   }
}

#ifdef KOTUKU_SSE2

inline void encode_scalar_row_sse2(const float *Src, float *Dst, int Count, float Scale)
{
   const __m128 vscale = _mm_set1_ps(Scale);
   const __m128 zero = _mm_setzero_ps();
   int x = 0;
   for (; x + 4 <= Count; x += 4) {
      _mm_storeu_ps(Dst + x, _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(Src + x), vscale), zero));
   }
   if (x < Count) encode_scalar_row_scalar(Src + x, Dst + x, Count - x, Scale);
}

inline void encode_vector_row_sse2(const float *Src, float *Dst, int Count)
{
   const __m128 zero = _mm_setzero_ps();
   int x = 0;
   for (; x + 4 <= Count; x += 4) _mm_storeu_ps(Dst + x, _mm_add_ps(_mm_loadu_ps(Src + x), zero));
   if (x < Count) encode_vector_row_scalar(Src + x, Dst + x, Count - x);
}

inline void encode_image_row_sse2(const float *Src, uint8_t *Dst, int Count, float Scale, float Bias,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A, bool LinearRGB, const GradientColours *Colours)
{
   const __m128 vscale = _mm_set1_ps(Scale);
   const __m128 vbias = _mm_set1_ps(Bias);
   const __m128 zero = _mm_setzero_ps();
   const __m128 one = _mm_set1_ps(1.0f);
   const __m128 v255 = _mm_set1_ps(255.0f);
   const __m128 half = _mm_set1_ps(0.5f);
   const __m128i alpha_255 = _mm_set1_epi32(int(uint32_t(0xff) << (A * 8)));
   int x = 0;

   if ((not Colours) and (not LinearRGB)) {
      for (; x + 4 <= Count; x += 4) {
         const __m128 val = _mm_min_ps(_mm_max_ps(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(Src + x), vscale), vbias), zero),
            one);
         const __m128i lvl = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(val, v255), half));
         __m128i p = _mm_or_si128(lvl, _mm_slli_epi32(lvl, 8));
         p = _mm_or_si128(p, _mm_slli_epi32(p, 16));
         _mm_storeu_si128((__m128i *)(Dst + std::ptrdiff_t(x) * 4), _mm_or_si128(p, alpha_255));
      }
   }
   else {
      alignas(16) int32_t levels[4];
      for (; x + 4 <= Count; x += 4) {
         const __m128 val = _mm_min_ps(_mm_max_ps(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(Src + x), vscale), vbias), zero),
            one);
         _mm_store_si128((__m128i *)levels, _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(val, v255), half)));
         for (int k = 0; k < 4; k++) {
            uint8_t *pixel = Dst + std::ptrdiff_t(x + k) * 4;
            if (Colours) {
               const auto &rgb = Colours->table[uint8_t(levels[k])];
               pixel[R] = rgb.r;
               pixel[G] = rgb.g;
               pixel[B] = rgb.b;
               pixel[A] = rgb.a;
            }
            else {
               pixel[R] = pixel[G] = pixel[B] = glLinearRGB.invert(uint8_t(levels[k]));
               pixel[A] = 255;
            }
         }
      }
   }
   if (x < Count) {
      encode_image_row_scalar(Src + x, Dst + std::ptrdiff_t(x) * 4, Count - x, Scale, Bias, R, G, B, A,
         LinearRGB, Colours);
   }
}

#endif // KOTUKU_SSE2

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 inline void encode_scalar_row_avx2(const float *Src, float *Dst, int Count, float Scale)
{
   const __m256 vscale = _mm256_set1_ps(Scale);
   const __m256 zero = _mm256_setzero_ps();
   int x = 0;
   for (; x + 8 <= Count; x += 8) {
      _mm256_storeu_ps(Dst + x, _mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(Src + x), vscale), zero));
   }
   if (x < Count) encode_scalar_row_sse2(Src + x, Dst + x, Count - x, Scale);
}

KOTUKU_TARGET_AVX2 inline void encode_vector_row_avx2(const float *Src, float *Dst, int Count)
{
   const __m256 zero = _mm256_setzero_ps();
   int x = 0;
   for (; x + 8 <= Count; x += 8) _mm256_storeu_ps(Dst + x, _mm256_add_ps(_mm256_loadu_ps(Src + x), zero));
   if (x < Count) encode_vector_row_sse2(Src + x, Dst + x, Count - x);
}

KOTUKU_TARGET_AVX2 inline void encode_image_row_avx2(const float *Src, uint8_t *Dst, int Count, float Scale, float Bias,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A, bool LinearRGB, const GradientColours *Colours)
{
   const __m256 vscale = _mm256_set1_ps(Scale);
   const __m256 vbias = _mm256_set1_ps(Bias);
   const __m256 zero = _mm256_setzero_ps();
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m256 v255 = _mm256_set1_ps(255.0f);
   const __m256 half = _mm256_set1_ps(0.5f);
   const __m256i alpha_255 = _mm256_set1_epi32(int(uint32_t(0xff) << (A * 8)));
   int x = 0;

   if ((not Colours) and (not LinearRGB)) {
      for (; x + 8 <= Count; x += 8) {
         const __m256 val = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(Src + x), vscale),
            vbias), zero), one);
         const __m256i lvl = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(val, v255), half));
         __m256i p = _mm256_or_si256(lvl, _mm256_slli_epi32(lvl, 8));
         p = _mm256_or_si256(p, _mm256_slli_epi32(p, 16));
         _mm256_storeu_si256((__m256i *)(Dst + std::ptrdiff_t(x) * 4), _mm256_or_si256(p, alpha_255));
      }
   }
   else {
      alignas(32) int32_t levels[8];
      for (; x + 8 <= Count; x += 8) {
         const __m256 val = _mm256_min_ps(_mm256_max_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(Src + x), vscale),
            vbias), zero), one);
         _mm256_store_si256((__m256i *)levels, _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(val, v255), half)));
         for (int k = 0; k < 8; k++) {
            uint8_t *pixel = Dst + std::ptrdiff_t(x + k) * 4;
            if (Colours) {
               const auto &rgb = Colours->table[uint8_t(levels[k])];
               pixel[R] = rgb.r;
               pixel[G] = rgb.g;
               pixel[B] = rgb.b;
               pixel[A] = rgb.a;
            }
            else {
               pixel[R] = pixel[G] = pixel[B] = glLinearRGB.invert(uint8_t(levels[k]));
               pixel[A] = 255;
            }
         }
      }
   }
   if (x < Count) {
      encode_image_row_sse2(Src + x, Dst + std::ptrdiff_t(x) * 4, Count - x, Scale, Bias, R, G, B, A,
         LinearRGB, Colours);
   }
}

#endif // KOTUKU_AVX2

#ifdef KOTUKU_NEON

inline void encode_scalar_row_neon(const float *Src, float *Dst, int Count, float Scale)
{
   const float32x4_t vscale = vdupq_n_f32(Scale);
   const float32x4_t zero = vdupq_n_f32(0.0f);
   int x = 0;
   for (; x + 4 <= Count; x += 4) vst1q_f32(Dst + x, vaddq_f32(vmulq_f32(vld1q_f32(Src + x), vscale), zero));
   if (x < Count) encode_scalar_row_scalar(Src + x, Dst + x, Count - x, Scale);
}

inline void encode_vector_row_neon(const float *Src, float *Dst, int Count)
{
   const float32x4_t zero = vdupq_n_f32(0.0f);
   int x = 0;
   for (; x + 4 <= Count; x += 4) vst1q_f32(Dst + x, vaddq_f32(vld1q_f32(Src + x), zero));
   if (x < Count) encode_vector_row_scalar(Src + x, Dst + x, Count - x);
}

inline void encode_image_row_neon(const float *Src, uint8_t *Dst, int Count, float Scale, float Bias,
   uint8_t R, uint8_t G, uint8_t B, uint8_t A, bool LinearRGB, const GradientColours *Colours)
{
   const float32x4_t vscale = vdupq_n_f32(Scale);
   const float32x4_t vbias = vdupq_n_f32(Bias);
   const float32x4_t zero = vdupq_n_f32(0.0f);
   const float32x4_t one = vdupq_n_f32(1.0f);
   const float32x4_t v255 = vdupq_n_f32(255.0f);
   const float32x4_t half = vdupq_n_f32(0.5f);
   const uint32x4_t alpha_255 = vdupq_n_u32(uint32_t(0xff) << (A * 8));
   int x = 0;

   if ((not Colours) and (not LinearRGB)) {
      for (; x + 4 <= Count; x += 4) {
         const float32x4_t val = vminq_f32(vmaxq_f32(vmlaq_f32(vbias, vld1q_f32(Src + x), vscale), zero), one);
         uint32x4_t u = vreinterpretq_u32_s32(vcvtq_s32_f32(vmlaq_f32(half, val, v255)));
         u = vorrq_u32(u, vshlq_n_u32(u, 8));
         u = vorrq_u32(u, vshlq_n_u32(u, 16));
         vst1q_u8(Dst + std::ptrdiff_t(x) * 4, vreinterpretq_u8_u32(vorrq_u32(u, alpha_255)));
      }
   }
   else {
      alignas(16) int32_t levels[4];
      for (; x + 4 <= Count; x += 4) {
         const float32x4_t val = vminq_f32(vmaxq_f32(vmlaq_f32(vbias, vld1q_f32(Src + x), vscale), zero), one);
         vst1q_s32(levels, vcvtq_s32_f32(vmlaq_f32(half, val, v255)));
         for (int k = 0; k < 4; k++) {
            uint8_t *pixel = Dst + std::ptrdiff_t(x + k) * 4;
            if (Colours) {
               const auto &rgb = Colours->table[uint8_t(levels[k])];
               pixel[R] = rgb.r;
               pixel[G] = rgb.g;
               pixel[B] = rgb.b;
               pixel[A] = rgb.a;
            }
            else {
               pixel[R] = pixel[G] = pixel[B] = glLinearRGB.invert(uint8_t(levels[k]));
               pixel[A] = 255;
            }
         }
      }
   }
   if (x < Count) {
      encode_image_row_scalar(Src + x, Dst + std::ptrdiff_t(x) * 4, Count - x, Scale, Bias, R, G, B, A,
         LinearRGB, Colours);
   }
}

#endif // KOTUKU_NEON

} // namespace contour_encode_simd

//********************************************************************************************************************
// Runs the distance transforms on a thread pool that persists for the whole draw.

struct contour_dispatch {
   BS::thread_pool<> *Pool = nullptr;

   template <class Function>
   void operator()(int Count, const Function &Work) const {
      if ((not Pool) or (Count < 2)) Work(0, Count);
      else {
         Pool->detach_blocks(0, Count, Work);
         Pool->wait();
      }
   }
};

/*********************************************************************************************************************
-ACTION-
Draw: Render the distance field of the input to the effect's result.

-END-
*********************************************************************************************************************/

static ERR CONTOURFX_Draw(extContourFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   const auto output_mode = Self->OutputMode;

   // Image targets are bitmaps, and other targets are numerical surfaces.  Both use local coordinates positioned at
   // the processing rectangle.

   objBitmap *bitmap = nullptr;
   filter_surface_view numeric;
   float *numeric_data = nullptr;
   TClipRectangle<int> clip;
   if (output_mode IS FOM::IMAGE) {
      bitmap = Self->Target;
      if ((not bitmap) or (bitmap->BytesPerPixel != 4)) return ERR::InvalidState;
      clip = { bitmap->Clip.Left, bitmap->Clip.Top, bitmap->Clip.Right, bitmap->Clip.Bottom };
   }
   else {
      if (auto error = get_numeric_target(Self, numeric, numeric_data); error != ERR::Okay) return error;
      if (numeric.Format != contour_output_format(output_mode)) return ERR::InvalidState;
      clip = numeric.Valid;
   }

   double range_px;
   if (auto error = resolve_contour_range(*Self, render, range_px); error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   const auto coverage = filter_coverage_region(render, step->Subregion);
   const auto output = filter_producer_region(render.Transform, coverage, clip);
   if (not output.valid()) return ERR::Okay;

   filter_surface_view source;
   if (auto error = get_source_view(Self, source, filter_input_role::INPUT); error != ERR::Okay) return error;
   if (source.Format IS filter_surface_format::VECTOR_F32) return ERR::NoSupport;

   filter_scalar_source mask_source;
   if (auto error = mask_source.prepare(Self, source, step->Inputs.front().Producer, Self->Channel, Self->EdgeMode);
       error != ERR::Okay) return error;

   if (not active_filter_step(Self)) return ERR::InvalidState;

   // The working area spans the output and the input, each padded by the reach of the reconstruction, and is limited
   // to the reach of the result around the output.  Beyond the input, the mask is either empty or extends the edge of
   // the input perpendicular to it, so a boundary there is nearest to an output pixel within the padded span.

   const int padding = Self->reach_padding();
   const int reach = int(std::ceil(range_px)) + padding;
   const int input_x = render.VectorClip.left - source.OriginX - mask_source.Left;
   const int input_y = render.VectorClip.top - source.OriginY - mask_source.Top;
   const bool has_data = mask_source.Pixels.Data != nullptr;

   TClipRectangle<int64_t> work = { int64_t(output.left), int64_t(output.top), int64_t(output.right),
      int64_t(output.bottom) };
   if (has_data) {
      const auto &pixels = mask_source.Pixels;
      const TClipRectangle<int64_t> data = { int64_t(pixels.Left) - input_x, int64_t(pixels.Top) - input_y,
         int64_t(pixels.Right) - input_x, int64_t(pixels.Bottom) - input_y };
      work = {
         std::min(work.left, data.left) - padding, std::min(work.top, data.top) - padding,
         std::max(work.right, data.right) + padding, std::max(work.bottom, data.bottom) + padding
      };
      work.shrinking(TClipRectangle<int64_t> { int64_t(output.left) - reach, int64_t(output.top) - reach,
         int64_t(output.right) + reach, int64_t(output.bottom) + reach });
   }

   const int64_t work_w = work.width(), work_h = work.height();
   if ((work_w > 0xffff) or (work_h > 0xffff) or (size_t(work_w) * size_t(work_h) > CONTOUR_MAX_WORK)) {
      kt::Log("ContourFX").warning("The working area of %lldx%lld exceeds the work budget.", (long long)work_w,
         (long long)work_h);
      return ERR::OutOfRange;
   }

   const int width = int(work_w), height = int(work_h);
   const size_t count = size_t(width) * size_t(height);
   float *mask_data;
   if (auto error = get_filter_scratch(Self, count, mask_data); error != ERR::Okay) return error;
   std::span<float> mask(mask_data, count), distance;
   std::span<signed_distance::gradient> gradients;
   if (output_mode IS FOM::VECTOR) {
      signed_distance::gradient *data;
      if (auto error = get_filter_scratch(Self, count, data); error != ERR::Okay) return error;
      gradients = { data, count };
   }
   else {
      float *data;
      if (auto error = get_filter_scratch(Self, count, data); error != ERR::Okay) return error;
      distance = { data, count };
   }

   const int workers = filter_row_workers(width, height, 16);
   std::optional<BS::thread_pool<>> pool;
   if (workers > 1) pool.emplace(workers);
   const contour_dispatch dispatch { pool ? &*pool : nullptr };

   // Missing samples are NaN, which the engine treats as outside the silhouette.

   dispatch(height, [&](int Start, int End) {
      if (not has_data) {
         const size_t offset = size_t(Start) * width;
         std::fill(mask.begin() + offset, mask.begin() + size_t(End) * width, INVALID_FILTER_SAMPLE);
         return;
      }
      if (not mask_source.Resolver) {
         const auto &pixels = mask_source.Pixels;
         const int64_t sx0 = work.left + input_x;
         const int x_begin = int(std::clamp(int64_t(pixels.Left) - sx0, int64_t(0), int64_t(width)));
         const int x_end = int(std::clamp(int64_t(pixels.Right) - sx0, int64_t(0), int64_t(width)));
         const bool clamp_edge = Self->EdgeMode IS FEM::CLAMP;
         for (int y = Start; y < End; y++) {
            const int64_t sy = work.top + y + input_y;
            float *row = mask.data() + size_t(y) * width;
            if ((not clamp_edge) and ((sy < pixels.Top) or (sy >= pixels.Bottom))) {
               std::fill(row, row + width, INVALID_FILTER_SAMPLE);
               continue;
            }
            const int64_t cy = clamp_edge ? std::clamp(sy, int64_t(pixels.Top), int64_t(pixels.Bottom - 1)) : sy;
            if (x_begin > 0) {
               const float fill = clamp_edge ? *pixels.pixel(pixels.Left, cy) : INVALID_FILTER_SAMPLE;
               std::fill(row, row + x_begin, fill);
            }
            if (x_end > x_begin) {
               std::memcpy(row + x_begin, pixels.pixel(sx0 + x_begin, cy), size_t(x_end - x_begin) * sizeof(float));
            }
            if (x_end < width) {
               const float fill = clamp_edge ? *pixels.pixel(pixels.Right - 1, cy) : INVALID_FILTER_SAMPLE;
               std::fill(row + x_end, row + width, fill);
            }
         }
         return;
      }
      for (int y = Start; y < End; y++) {
         const int64_t sy = work.top + y + input_y;
         float *row = mask.data() + size_t(y) * width;
         for (int x = 0; x < width; x++) {
            const float *p = mask_source.addressed_pixel(work.left + x + input_x, sy);
            row[x] = p ? *p : INVALID_FILTER_SAMPLE;
         }
      }
   });

   const auto mode = signed_distance::mode(int(Self->Mode));
   const auto precision = (Self->Precision IS CNE::BINARY) ?
      signed_distance::precision::BINARY : signed_distance::precision::ANTI_ALIASED;
   const bool normalised = Self->Units IS CNU::NORMALISED;
   filter_curve_sampler profile;
   if (auto curve = live_filter_curve(Self->ProfileCurve)) {
      if (auto error = prepare_curve_sampler(Self, extContourFX::PROFILE, profile, curve);
          error != ERR::Okay) return error;
   }
   const bool normalise_during_transform = (bitmap or normalised or profile.Program) and
      (not distance.empty()) and (range_px < std::numeric_limits<float>::min());
   // TODO: A full mixed 3840x2160 mask can exhaust the 256 MiB draw budget in anti-aliased mode, even at Range=32.
   // Tile the transform scratch using ceil(range_px) + ANTI_ALIASED_REACH overlap and copy only tile interiors.
   signed_distance::workspace_budget budget { MAX_FILTER_SURFACE_BYTES - render.LiveBytes, size_t(workers) };
   if (not signed_distance::compute_signed_distance(mask, width, height, Self->Threshold, range_px, mode, precision,
       distance, gradients, dispatch, &budget, normalise_during_transform)) {
      if (not budget.Exhausted) return ERR::Failed;
      return kt::Log("ContourFX").warning(ERR::AllocMemory);
   }

   // The working area contains the output.

   const bool signed_mode = Self->Mode IS CNM::SIGNED;
   float scale = 1.0f;
   if (output_mode IS FOM::SCALAR) {
      if (not normalised) scale = float(1.0 / step->Scale);
      else if (not normalise_during_transform) scale = float(1.0 / range_px);
   }
   const float img_scale = bitmap ? float((signed_mode ? 0.5 : 1.0) /
      (normalise_during_transform ? 1.0 : range_px)) : 1.0f;
   const float img_bias = signed_mode ? 0.5f : 0.0f;
   const int out_w = output.width(), out_h = output.height();
   const int x_off = int(output.left - work.left);
   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const auto colours = Self->Colours.get();
   const auto float_stride = std::ptrdiff_t(numeric.Stride / sizeof(float));
#ifdef KOTUKU_AVX2
   const bool use_avx2 = simd_has_avx2();
#endif

   static_assert(sizeof(signed_distance::gradient) IS (2 * sizeof(float)));

   dispatch(out_h, [&](int Start, int End) {
      for (int ry = Start; ry < End; ry++) {
         const int y = output.top + ry;
         const size_t src_off = size_t(x_off) + size_t(y - work.top) * width;
         auto profile_at = [&](int X) {
            const double normal = double(distance[src_off + X]) / (normalise_during_transform ? 1.0 : range_px);
            const double t = signed_mode ? 0.5 + 0.5 * normal : normal;
            return profile.eval_pixel(t, render.VectorClip.left + output.left + X, render.VectorClip.top + y);
         };
         if (bitmap) {
            const uint8_t r = bitmap->ColourFormat->RedPos >> 3, g = bitmap->ColourFormat->GreenPos >> 3;
            const uint8_t b = bitmap->ColourFormat->BluePos >> 3, a = bitmap->ColourFormat->AlphaPos >> 3;
            uint8_t *dst = bitmap->Data + std::ptrdiff_t(y) * bitmap->LineWidth + std::ptrdiff_t(output.left) * 4;
            if (profile.Program) {
               for (int x = 0; x < out_w; x++, dst += 4) {
                  const double value = profile_at(x);
                  if (colours) write_colour_ramp_pixel(*colours, value, dst, r, g, b, a);
                  else {
                     const uint8_t level = uint8_t(std::lround(value * 255.0));
                     dst[r] = dst[g] = dst[b] = linear_rgb ? glLinearRGB.invert(level) : level;
                     dst[a] = 255;
                  }
               }
               continue;
            }
#ifdef KOTUKU_AVX2
            if (use_avx2) {
               contour_encode_simd::encode_image_row_avx2(distance.data() + src_off, dst, out_w, img_scale, img_bias,
                  r, g, b, a, linear_rgb, colours);
            }
            else {
               contour_encode_simd::encode_image_row_sse2(distance.data() + src_off, dst, out_w, img_scale, img_bias,
                  r, g, b, a, linear_rgb, colours);
            }
#elif defined(KOTUKU_SSE2)
            contour_encode_simd::encode_image_row_sse2(distance.data() + src_off, dst, out_w, img_scale, img_bias,
               r, g, b, a, linear_rgb, colours);
#elif defined(KOTUKU_NEON)
            contour_encode_simd::encode_image_row_neon(distance.data() + src_off, dst, out_w, img_scale, img_bias,
               r, g, b, a, linear_rgb, colours);
#else
            contour_encode_simd::encode_image_row_scalar(distance.data() + src_off, dst, out_w, img_scale, img_bias,
               r, g, b, a, linear_rgb, colours);
#endif
         }
         else if (output_mode IS FOM::VECTOR) {
            float *dst = numeric_data + std::ptrdiff_t(y) * float_stride + std::ptrdiff_t(output.left) * 2;
            const auto *src = (const float *)(gradients.data() + src_off);
#ifdef KOTUKU_AVX2
            if (use_avx2) contour_encode_simd::encode_vector_row_avx2(src, dst, out_w * 2);
            else contour_encode_simd::encode_vector_row_sse2(src, dst, out_w * 2);
#elif defined(KOTUKU_SSE2)
            contour_encode_simd::encode_vector_row_sse2(src, dst, out_w * 2);
#elif defined(KOTUKU_NEON)
            contour_encode_simd::encode_vector_row_neon(src, dst, out_w * 2);
#else
            contour_encode_simd::encode_vector_row_scalar(src, dst, out_w * 2);
#endif
         }
         else {
            float *dst = numeric_data + std::ptrdiff_t(y) * float_stride + output.left;
            if (profile.Program) {
               const double units = normalised ? 1.0 : range_px / step->Scale;
               for (int x = 0; x < out_w; x++) {
                  const double value = profile_at(x);
                  dst[x] = float(units * (signed_mode ? 2.0 * value - 1.0 : value));
               }
               continue;
            }
#ifdef KOTUKU_AVX2
            if (use_avx2) contour_encode_simd::encode_scalar_row_avx2(distance.data() + src_off, dst, out_w, scale);
            else contour_encode_simd::encode_scalar_row_sse2(distance.data() + src_off, dst, out_w, scale);
#elif defined(KOTUKU_SSE2)
            contour_encode_simd::encode_scalar_row_sse2(distance.data() + src_off, dst, out_w, scale);
#elif defined(KOTUKU_NEON)
            contour_encode_simd::encode_scalar_row_neon(distance.data() + src_off, dst, out_w, scale);
#else
            contour_encode_simd::encode_scalar_row_scalar(distance.data() + src_off, dst, out_w, scale);
#endif
         }
      }
   });

   return ERR::Okay;
}

//********************************************************************************************************************

template<class T>
static ERR update_contour(extContourFX *Self, T &Field, T Value)
{
   if (Field != Value) {
      Field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Channel: Selects the channel of a colour input that supplies the mask.
Lookup: MCH

The default is `ALPHA`, which measures the outline of a shape on a transparent background.  The red, green and blue
channels are read as stored, in the range 0 to 1, and `LUMINANCE` is computed in linear light.  Fully transparent
pixels give a mask value of zero.  This field is ignored for floating-point inputs.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Channel(extContourFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::OutOfRange;
   return update_contour(Self, Self->Channel, Value);
}

/*********************************************************************************************************************

-FIELD-
ColourMap: Draws `IMAGE` output through a pre-defined colour ramp.

The normalised distance of each pixel selects a colour from the named colourmap.  The following colourmaps from the
matplotlib and seaborn projects are supported: `cmap:crest`, `cmap:flare`, `cmap:icefire`, `cmap:inferno`,
`cmap:magma`, `cmap:mako`, `cmap:plasma`, `cmap:rocket`, `cmap:viridis`.  Refer to #OutputMode for the mapping of
distances to the ramp.

Setting a colourmap replaces custom #Stops.  Set an empty string to clear the ramp and draw in greyscale.  Other
output modes ignore the ramp.  Unknown names fail with `ERR::NotFound`.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_ColourMap(extContourFX *Self, const std::string_view &Value)
{
   if (auto error = set_colour_ramp_map(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
EdgeMode: Controls the mask beyond the input's region.
Lookup: FEM

The region is the primitive subregion of @FilterEffect.Input, or the filter region for a standard source.  The
default is `TRANSPARENT`, which treats everything beyond the input as outside the silhouette, so a shape that touches
the edge of the input has a boundary there.  `CLAMP` extends the edge of the input instead, so that a shape that fills
the input to its edge has no boundary at that edge.  `REPEAT` and `MIRROR` are unsupported.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_EdgeMode(extContourFX *Self, FEM Value)
{
   if ((Value != FEM::TRANSPARENT) and (Value != FEM::CLAMP)) return ERR::OutOfRange;
   return update_contour(Self, Self->EdgeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Mode: Selects the sign and the sides of the boundary that are measured.
Lookup: CNM

The default is `SIGNED`, which outputs negative distances inside the silhouette and positive distances outside it,
in the range `[-Range, Range]`.  `INSIDE` outputs distances inside the silhouette and zero outside it, which can serve
directly as the height of a bevel.  `OUTSIDE` outputs distances outside the silhouette and zero inside it, for
outlines and glows.  `UNSIGNED` outputs non-negative distances on both sides, for strokes centred on the boundary.
The one-sided modes compute a single distance transform and so are faster.

An empty mask is at the full range from any boundary, as is a full mask, subject to the side that each mode measures.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Mode(extContourFX *Self, CNM Value)
{
   if ((Value < CNM::SIGNED) or (Value > CNM::UNSIGNED)) return ERR::OutOfRange;
   return update_contour(Self, Self->Mode, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects what the effect produces from the distance field.
Lookup: FOM

`SCALAR`, the default, outputs the distance as a floating-point scalar map in the units selected by #Units.  `VECTOR`
outputs the unit vector pointing away from the nearest boundary as a floating-point vector map.  The vector points
outward in `SIGNED` mode, and away from the boundary in the other modes.  It is zero where the distance is clamped to
the range, where two boundaries are equally near, and on the side that a one-sided mode does not measure.

`IMAGE` outputs an opaque preview, which can be the final result of a filter.  Distances are normalised to the range
and mapped to `[0, 1]`, with the boundary at 0.5 in `SIGNED` mode and at 0 in other modes.  The value is drawn in
greyscale, or through #ColourMap or #Stops if either is set.  `NATIVE` is unsupported.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_OutputMode(extContourFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::SCALAR) and (Value != FOM::VECTOR)) return ERR::OutOfRange;
   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      Self->Extension.Format = contour_output_format(Value);
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Precision: Selects how precisely the boundary is located.
Lookup: CNE

The default is `ANTI_ALIASED`, which reconstructs the boundary to sub-pixel accuracy from anti-aliased coverage, or
from a smooth floating-point field.  Contours of curves and diagonals are smooth and are accurate to a small fraction
of a pixel.  Coverage reconstruction applies when #Threshold is 0.5; other thresholds interpolate the crossing of the
threshold between pixels.

`BINARY` classifies each pixel by #Threshold and places the boundary midway between the centres of neighbouring inside
and outside pixels, so that distances step by whole pixels from 0.5.  It is faster, and suits pixel art and masks
without anti-aliasing.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Precision(extContourFX *Self, CNE Value)
{
   if ((Value < CNE::ANTI_ALIASED) or (Value > CNE::BINARY)) return ERR::OutOfRange;
   return update_contour(Self, Self->Precision, Value);
}

/*********************************************************************************************************************

-FIELD-
Profile: Reshapes the normalised distance before encoding the result.

The curve receives the magnitude divided by #Range, with signed distances mapped from −1 to 1 into 0 to 1.
Scalar output converts the result back to the requested #Units and sign convention.  Image output uses
the result as its ramp position.  Vector output uses the unshaped gradient.  Assign an expression, preset
or a `#name` reference to a filter-owned @FilterCurve.

-FIELD-
ProfileCurve: Provides direct access to the @FilterCurve used by #Profile.

Assign a shared curve or NULL to clear the profile.

-FIELD-
Range: The greatest distance that is measured.
Range: (0,)

Distances beyond the range are clamped to it.  The range also sets how far beyond the output area the input is read,
so a large range costs memory and time on partial redraws.  The time taken to compute a full field does not depend on
the range.

The value is expressed in @VectorFilter.PrimitiveUnits and converted to render pixels by the larger scale of the
client's transform.  In bounding box units it is a multiple of the normalised diagonal of the client's bounding box.
A percentage refers to the normalised diagonal of the filter region.  The value must be finite and greater than zero,
and defaults to 32.  A draw fails with `ERR::OutOfRange` if the range exceeds 4096 pixels at the effect's
@FilterEffect.ResolutionScale.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Range(extContourFX *Self, Unit &Value)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Value.Value <= 0) return ERR::OutOfRange;

   auto &field = Self->Range;
   if ((field.Value != Value.Value) or (field.scaled() != Value.scaled())) {
      field = Value;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Stops: Draws `IMAGE` output through a custom colour ramp.

The normalised distance of each pixel selects a colour from the gradient defined by the stops.  At least two stops are
required, or the setter fails with `ERR::InvalidValue`.

Setting stops replaces any named #ColourMap.  Set an empty array to clear the ramp and draw in greyscale.  Other output
modes ignore the ramp.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Stops(extContourFX *Self, std::span<const GradientStop> &Value)
{
   if (auto error = set_colour_ramp_stops(*Self, Value); error != ERR::Okay) return error;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Threshold: The mask value that separates the inside of the silhouette from the outside.

Pixels with a mask value at or above the threshold are inside the silhouette.  The default of 0.5 places the boundary
along the middle of an anti-aliased edge.  The value must be finite.  Colour inputs supply mask values from 0 to 1,
so a threshold in that range is required to find a boundary in them.  Floating-point inputs can use any threshold.

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Threshold(extContourFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_contour(Self, Self->Threshold, Value);
}

/*********************************************************************************************************************

-FIELD-
Units: Selects the units of the output distances.
Lookup: CNU

The default is `PIXELS`, which outputs distances in base render pixels.  A contour width set on a downstream effect
keeps the same units at any @FilterEffect.ResolutionScale or #Range.  `NORMALISED` divides distances by the range,
giving values in `[-1, 1]` in `SIGNED` mode and `[0, 1]` in other modes.  This field only affects `SCALAR` output.

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feContour`, with unprefixed attributes named after the fields.  Fields at their default values are
omitted.  A colour ramp is written as a `colormap` attribute or as child `stop` elements.  Use
@VectorFilter.EffectXML to include the `in` reference.

-END-

*********************************************************************************************************************/

static ERR CONTOURFX_SET_Units(extContourFX *Self, CNU Value)
{
   if ((Value < CNU::PIXELS) or (Value > CNU::NORMALISED)) return ERR::OutOfRange;
   return update_contour(Self, Self->Units, Value);
}

//********************************************************************************************************************

ERR contour_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extContourFX &)Base;
   static constexpr CSTRING modes[] = { "signed", "inside", "outside", "unsigned" };
   static constexpr CSTRING precisions[] = { "antiAliased", "binary" };
   static constexpr CSTRING units[] = { "pixels", "normalised" };

   Element.Name = "xvg:feContour";
   if ((effect.Range.Value != 32.0) or effect.Range.scaled()) write_filter_xml_unit(Element, "range", effect.Range);
   if (effect.Threshold != 0.5) Element.attribute("threshold", effect.Threshold);
   if (effect.Mode != CNM::SIGNED) Element.attribute("mode", modes[int(effect.Mode)]);
   if (effect.Precision != CNE::ANTI_ALIASED) Element.attribute("precision", precisions[int(effect.Precision)]);
   if (effect.Units != CNU::PIXELS) Element.attribute("units", units[int(effect.Units)]);
   write_filter_xml_channel(Element, "channel", effect.Channel, MCH::ALPHA);
   if (effect.EdgeMode != FEM::TRANSPARENT) Element.attribute("edgeMode", filter_xml_edge_name(effect.EdgeMode));
   if (effect.OutputMode IS FOM::IMAGE) Element.attribute("outputMode", "image");
   else if (effect.OutputMode IS FOM::VECTOR) Element.attribute("outputMode", "vector");
   return colour_ramp_xml(effect, Element);
}

//********************************************************************************************************************

#include "filter_contour_def.c"

static const FieldArray clContourFXFields[] = {
   { "ColourMap",  FDF_CPPSTRING|FDF_RW, nullptr, CONTOURFX_SET_ColourMap },
   { "Stops",      FDF_VECTOR|FDF_STRUCT|FDF_RW, nullptr, CONTOURFX_SET_Stops, "GradientStop" },
   { "Range",      FDF_UNIT|FDF_RW, nullptr, CONTOURFX_SET_Range },
   { "Threshold",  FDF_DOUBLE|FDF_RW, nullptr, CONTOURFX_SET_Threshold },
   { "Mode",       FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CONTOURFX_SET_Mode, &clContourFXCNM },
   { "Precision",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CONTOURFX_SET_Precision, &clContourFXCNE },
   { "Units",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CONTOURFX_SET_Units, &clContourFXCNU },
   { "Channel",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CONTOURFX_SET_Channel, &clContourFXMCH },
   { "EdgeMode",   FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CONTOURFX_SET_EdgeMode, &clContourFXFEM },
   { "OutputMode", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, CONTOURFX_SET_OutputMode, &clContourFXFOM },
   // Virtual fields
   { "Profile",      FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, CONTOURFX_Profile::get_expression, CONTOURFX_Profile::set_expression },
   { "ProfileCurve", FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, CONTOURFX_Profile::get_curve, CONTOURFX_Profile::set_curve, CLASSID::FILTERCURVE },
   { "XMLDef",       FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_contourfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::CONTOURFX),
      fl::Name("ContourFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clContourFXActions),
      fl::Fields(clContourFXFields),
      fl::Size(sizeof(extContourFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_contourfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) { return ((const extContourFX *)Step.Effect)->sampling(); },
      .Primary = filter_input_kind::SCALAR_MAP,
      .Format = contour_output_format(((const extContourFX *)Effect)->OutputMode),
      .ClampsInput = [](const extFilterEffect *Effect) {
         return ((const extContourFX *)Effect)->EdgeMode IS FEM::CLAMP;
      }
   };
}

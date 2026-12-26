/*********************************************************************************************************************

Enhanced lighting, used when the scene's Compliance is VSC::NONE.  The SVG algorithm loses fine detail because its
3x3 Sobel gradient attenuates short features, and 8-bit heights produce terracing on gentle slopes.  This pipeline
replaces the gradient stage only; normals, kernel units and the light models are shared with the SVG path.

1. The alpha channel is converted to a float height buffer, padded with replicated edge values so that no special
   edge kernels are required.
2. For 8-bit heights, the default dequantiser applies a weighted mean where the 3x3 neighbourhood spans one alpha
   level or less. The wide pass first estimates a slope from successive one-level transitions that bound a
   terrace; with both enabled, the default dequantiser smooths only the samples that the wide pass leaves.
3. Gradients use a 4th-order central difference with light cross-axis smoothing.  The result is doubled to match the
   slope gain of the SVG interior kernel, so broad shapes are lit identically in both modes.  Where a kernel unit
   covers more than a pixel the stencil blends back to the SVG kernel, because magnified features are already wide
   enough for it and the 4th-order stencil would only amplify the quantisation steps.
4. Concave regions are darkened in proportion to their curvature, measured with an isotropic Laplacian.  This reveals
   creases and pits at the scale of a single pixel, where the gradient is zero at the centre of the feature.  Where a
   kernel unit covers more than a pixel the heights are first blurred to the scale of the kernel unit, so that the
   curvature is measured at the scale on which it is defined rather than on the quantisation steps.
5. Fine detail is given more slope than broad shapes.  A Gaussian base layer is subtracted from the height to give the
   detail, and only the component of its slope that reinforces the existing slope is boosted.  The boost is softly
   compressed so that it cannot tilt the surface far past the light, while the base slope is left exactly as it was.
6. Distant lights cast shadows.  The surface is swept from the side nearest the light, carrying the height of the
   shadow from pixel to pixel, so the cost per pixel does not depend on the length of the shadows.  The edge of the
   shadow is softened over a small angle, so the penumbra widens with distance from the occluder.  With Wrap, a
   second sweep casts shadows from the light raised by the wrap angle, for faces that turn away from the light.  Each
   distant light that casts shadows has its own sweep and shadow map; the heights and the worker pool are shared.
7. Specular highlights are anti-aliased with Toksvig's method.  Where the normals within a pixel's neighbourhood vary,
   the highlight is shaded with their mean and a reduced exponent, so that it spreads over the variation instead of
   sparkling.
8. The combined type evaluates the diffuse and specular light together and applies them to an albedo, with ambient
   light, clamping once on output.  Material terms (metalness, Fresnel, wrap, anisotropy and a matcap) select
   enhanced_material() for the draw; with all of them at their defaults enhanced_combined() is used, so the result is
   unchanged.  A matcap is converted once per draw to premultiplied colour in the filter's colour space, and sampled
   with the shading normal.  Anisotropy varies the specular exponent with the direction of the half vector about a
   brush direction that is uniform over the effect.
9. Several lights (combined type only) share the surface analysis: normals, cavity and the Toksvig rows are computed
   once per row, and enhanced_lights() accumulates the light of each one before the albedo, ambient light and matcap
   are applied and the result is encoded once.  A single light keeps the specialised path above.
10. A point or spot light with a range is attenuated by a smooth window times an inverse-square fall-off that is
   normalised to the sample nearest the light.  The nearest sample is found once per draw within the light's range;
   reach() extends the processing region by twice the range so that clipped draws see the same samples.
11. An ambient occlusion map multiplies the cavity term for indirect light only: the ambient light and the matcap.
   Each row is sampled once into a row buffer, and only when the draw has indirect light, so that an unbound map, or
   a draw without ambient light or a matcap, does the same arithmetic as before.
12. A roughness map replaces the constant specular exponent.  Each row is converted once into row buffers of
   exponents and highlight gains, and the Toksvig factor of SPECULAR_AA is computed with the exponent of each pixel.
   In legacy mode without a map the gain is exactly 1 and the exponent is the Exponent field.  Standard mode
   derives the exponent and reflection blur from roughness and computes the gain after Toksvig filtering.
13. With LOCAL_SHADOWS, point and spot lights cast shadows.  The surface is swept outwards from the light's projection
   in four regions, carrying the height of the shadow along each ray (refer to filter_local_shadows.h).  The penumbra
   is sampled with light heights fixed at the centre of the filter region, so that the shadows do not depend on the
   clip, and the effect reads its entire input because a shadow can cross the filter region.  Lights at the same
   position share one map, and Wrap adds a second sweep from the light raised by the wrap angle as for distant
   lights.

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"

constexpr int LIGHT_PAD = 3; // Padding on each side of the height buffer; the gradient stencil reaches 2 px.
constexpr int MAX_TERRACE = 16;

// Occlusion is 1 - Cavity * curvature for concave regions, limited to CAVITY_FLOOR.  Curvature is the Laplacian of
// the height in client units per kernel unit squared.

constexpr double CAVITY_FLOOR = 0.4;

// Curvature is scaled by the square of the kernel unit's length in pixels, which also scales the Laplacian of the
// 8-bit quantisation steps.  On magnified input that turned each step into a dark speckle.  Where a kernel unit is U
// pixels long, the Laplacian is measured on heights blurred with a sigma of CAVITY_SIGMA * sqrt(U^2 - 1) pixels.  The
// blur is zero at 1:1 and approaches half of a kernel unit as U grows, which smooths steps up to a kernel unit apart.

constexpr double CAVITY_SIGMA = 0.5;
constexpr double MIN_CAVITY_SIGMA = 0.25; // Smaller blurs are skipped

// The 4th-order gradient is used in full where a kernel unit is no longer than SHARPEN_FULL pixels, and is blended
// linearly into the SVG kernel by SHARPEN_NONE pixels.  At that scale the narrowest features already span several
// pixels and the 2nd-order kernel measures them equally well, while the 4th-order kernel would amplify the
// quantisation steps of the magnified heights.

constexpr double SHARPEN_FULL = 1.0;
constexpr double SHARPEN_NONE = 2.0;

// Gradient along the stencil axis at H, where Step is the distance between consecutive taps.  The weights are
// [1, -8, 0, 8, -1] / 12, multiplied by the SVG slope gain of 2.  The outer taps oppose the inner ones, so beside a
// hard edge the stencil reports a slope in the wrong direction and draws a bright or dark halo.  Where the result
// disagrees in sign with the 2nd-order difference [-1, 0, 1] / 2, the 2nd-order value is used instead.  Weight
// blends the result from the 2nd-order difference (0) to the 4th-order difference (1).

static inline float central_diff(const float *H, ptrdiff_t Step, float Weight)
{
   const float near = H[Step] - H[-Step];
   const float wide = (H[-2 * Step] - H[2 * Step] + 8.0f * near) * (2.0f / 12.0f);
   return (near * wide > 0.0f) ? near + Weight * (wide - near) : near;
}

// Detail is the height minus a Gaussian base layer of DETAIL_SIGMA kernel units, and its slope is multiplied by
// Detail.  The added slope is compressed with s / sqrt(1 + (s / SLOPE_KNEE)^2).  The base layer's radius is
// limited to MAX_SIGMA pixels to bound the cost of the blur.  A sigma of 1 confines the boost to features of a few
// kernel units: on the harness the 4 px band gains 14% of slope over the unboosted result and the 32 px band 1%.

constexpr double DETAIL_SIGMA = 1.0;
constexpr double SLOPE_KNEE = 1.0;
constexpr double MAX_SIGMA = 16.0;

// Detail smaller than CORE_LOW alpha levels is not boosted, which leaves residual quantisation steps alone.  The boost
// rises to its full strength at CORE_HIGH.

constexpr float CORE_LOW = 0.5f;
constexpr float CORE_HIGH = 1.5f;

// The shadow edge is a smoothstep over Penumbra degrees either side of the light's elevation, limited to half
// of the elevation so that a flat surface is never shadowed.  The sweep tracks SHADOW_LEVELS elevations across the
// penumbra and interpolates between them.  With the light at 30 degrees, a block 16 units high casts a shadow 28 px
// long on the harness, against 27.7 px expected.  MAX_SHADOW_LENGTH limits the distance beyond the page edge from
// which occluders are rendered.

constexpr int SHADOW_LEVELS = 4;
constexpr double MAX_SHADOW_LENGTH = 128;

constexpr int LIGHT_ROW_BUFFERS = 27;

struct lit_surface {
   const float *heights; // Padded, dequantised heights
   const float *detail;  // Padded, cored detail layer, or nullptr if detail is not boosted
   const float *curve;   // Padded heights from which curvature is measured
   const float *shadow;  // Fraction of the light reaching each pixel, unpadded, or nullptr
   const float *raised;  // As shadow, with the light raised by the wrap angle, or nullptr if it is unshadowed
   const float *heightfield_ao; // Visibility of indirect light across the heightfield, unpadded, or nullptr
   const uint8_t *albedo; // First pixel of the albedo for the combined type, or nullptr if it is opaque white
   const float *albedo_lut; // Converts byte channels to the working colour space, null for linear float albedo
   const ColourFormat *albedo_format;
   int albedo_stride;    // Bytes per row of the albedo
   int albedo_width, albedo_height; // Pixels beyond the albedo's extent are transparent
   bool albedo_premul;   // True if the albedo's colour is premultiplied
   int stride;
   int height;           // Height of the surface in pixels, excluding the padding
   map_height normal;    // Maps height gradients to slopes
   double curvature;     // Maps the Laplacian of the height to curvature per kernel unit
   float sharpen;        // Weight of the 4th-order gradient, from 0 to 1
   std::span<const lit_light> lights; // Every light, if more than one is rendered; otherwise empty
   double spot_height;   // Converts a height in alpha levels to pixels
   int width;            // Width of the surface in pixels
   const filter_surface_view *normal_map; // Optional RGB directions in scene coordinates
   double normal_strength;
   bool flip_normal_y;
   const filter_map_view *occlusion; // Ambient occlusion in scene coordinates, or nullptr if no indirect light reads it
   double occlusion_strength;
   const filter_map_view *roughness; // Material maps in scene coordinates, or nullptr to use the scalar fields
   const filter_map_view *metallic;
   const filter_map_view *reflectivity;
   int scene_x, scene_y;  // Scene coordinates of the first output pixel
   const lighting_material *material;
   const std::array<const filter_param_sampler *, glLightingParams.size()> *material_maps;
   bool other_material_terms;
   int tile_x = 0, tile_y = 0; // Output offset within the full draw
   int frame_width = 0, frame_height = 0;
   int interior = 0; // First output pixel in the asymmetric padded tile
};

struct lighting_pass {
   extLightingFX &Effect;
   const filter_surface_view &Source;
   const filter_surface_view *Albedo;
   std::span<lit_light> Lights;
   lit_surface &Surface;
   filter_pending_inputs *Pending;
   bool Wide, Legacy, Boost;
   double DetailSigma, CurveSigma, Radius;
   int Pad, Threads, ChunkSize;

   size_t estimate_enhanced_scratch_bytes() const;
   size_t adaptation_bytes() const;
   ERR dispatch();
   ERR draw_tiled();
};

// Dequantises elements Start to End of the row R1, where R0 and R2 are the rows above and below.  A neighbourhood
// spanning one level or less is a terrace step or a flat region, so its centre is replaced with a
// [1 2 1] x [1 2 1] / 16 mean.  UnresolvedOnly preserves samples already reconstructed by the wide pass.

template<bool UnresolvedOnly>
static void dequantise_span(const float *__restrict R0, const float *__restrict R1, const float *__restrict R2,
   float *__restrict Dest, int Start, int End)
{
   for (int x=Start; x < End; ++x) {
      if constexpr (UnresolvedOnly) {
         if (Dest[x] >= 0.0f) continue;
      }
      const float lo = std::min(std::min(std::min(R0[x - 1], R0[x]), std::min(R0[x + 1], R1[x - 1])),
         std::min(std::min(R1[x], R1[x + 1]), std::min(std::min(R2[x - 1], R2[x]), R2[x + 1])));
      const float hi = std::max(std::max(std::max(R0[x - 1], R0[x]), std::max(R0[x + 1], R1[x - 1])),
         std::max(std::max(R1[x], R1[x + 1]), std::max(std::max(R2[x - 1], R2[x]), R2[x + 1])));
      const float mean = ((R0[x - 1] + R0[x + 1] + R2[x - 1] + R2[x + 1])
         + 2.0f * (R0[x] + R1[x - 1] + R1[x + 1] + R2[x]) + 4.0f * R1[x]) * (1.0f / 16.0f);
      Dest[x] = (hi - lo <= 1.0f) ? mean : R1[x];
   }
}

//********************************************************************************************************************
// Midpoints between adjacent pixel centres locate the two quantisation thresholds. Interpolate between them
// only when both steps are one level in the same direction. Each reconstructed sample stays within its bin.

static void reconstruct_terraces(const float *Source, int Length, std::ptrdiff_t Step, auto Write)
{
   int start = 0;
   while (start < Length) {
      const float height = Source[start * Step];
      int end = start + 1;
      while ((end < Length) and (Source[end * Step] IS height)) ++end;

      const int length = end - start;
      float slope = 0.0f;
      if ((length <= MAX_TERRACE) and (start > 0) and (end < Length)) {
         const float rise = height - Source[(start - 1) * Step];
         if ((std::abs(rise) IS 1.0f) and (Source[end * Step] - height IS rise)) slope = rise / float(length);
      }

      const float centre = 0.5f * float(length - 1);
      for (int i=0; i < length; ++i) Write(start + i, height + (float(i) - centre) * slope, slope != 0.0f);
      start = end;
   }
}

//********************************************************************************************************************
// Weighted sum of Radius taps either side of each element from Start to End, with taps Step elements apart.

static void blur_span(const float *__restrict Source, float *__restrict Dest, const float *__restrict Weights,
   int Radius, int Start, int End, int Step)
{
   const float w0 = Weights[0];
   for (int x=Start; x < End; ++x) Dest[x] = w0 * Source[x];
   for (int i=1; i <= Radius; ++i) {
      const float wi = Weights[i];
      const float *__restrict before = Source - (i * Step), *__restrict after = Source + (i * Step);
      for (int x=Start; x < End; ++x) Dest[x] += wi * (before[x] + after[x]);
   }
}

//********************************************************************************************************************
// Replaces the blurred heights in Detail with the cored difference between Heights and the blur.

static void core_detail(const float *__restrict Heights, float *__restrict Detail, int Count)
{
   for (int x=0; x < Count; ++x) {
      const float diff = Heights[x] - Detail[x];
      const float weight = std::clamp((std::abs(diff) - CORE_LOW) * (1.0f / (CORE_HIGH - CORE_LOW)), 0.0f, 1.0f);
      Detail[x] = diff * weight;
   }
}

//********************************************************************************************************************
// Separable Gaussian blur of Source into Dest, clamping its indices to the buffer.  Work receives the horizontal pass.
// Finish(Y) is called for each row once its blur is complete.

static void gaussian_blur(const float *Source, float *Dest, float *Work, int Stride, int Rows, double Sigma,
   auto ForRows, auto Finish)
{
   const int radius = std::min(int(std::ceil(Sigma * 3.0)), (Stride - 1) / 2);
   std::array<float, int(MAX_SIGMA * 3.0) + 1> weight_storage;
   auto weights = std::span(weight_storage).first(radius + 1);
   double total = 0;
   for (int i=0; i <= radius; ++i) {
      weights[i] = float(exp(-(i * i) / (2.0 * Sigma * Sigma)));
      total += (i ? 2.0 : 1.0) * weights[i];
   }
   for (auto &w : weights) w = float(w / total);

   // The module is compiled without strict aliasing, so loop bounds and weights are copied to locals that stores
   // cannot affect, and buffers are marked as unaliased.  Otherwise the loops are not vectorised.

   ForRows(Rows, [&](int Start, int End) {
      const float *w = weights.data();
      const int stride = Stride, r = radius;
      for (int y=Start; y < End; ++y) {
         const float *__restrict src = Source + y * Stride;
         float *__restrict dest = Work + y * Stride;
         auto clamped = [&](int X) {
            float sum = w[0] * src[X];
            for (int i=1; i <= radius; ++i) {
               sum += w[i] * (src[std::max(X - i, 0)] + src[std::min(X + i, Stride - 1)]);
            }
            return sum;
         };
         for (int x=0; x < r; ++x) dest[x] = clamped(x);
         for (int x=stride - r; x < stride; ++x) dest[x] = clamped(x);
         blur_span(src, dest, w, r, r, stride - r, 1);
      }
   });

   ForRows(Rows, [&](int Start, int End) {
      const float *w = weights.data();
      const int stride = Stride, rows = Rows, r = radius;
      for (int y=Start; y < End; ++y) {
         if ((y >= r) and (y < rows - r)) blur_span(Work + y * stride, Dest + y * stride, w, r, 0, stride, stride);
         else { // Rows near the edge clamp to the buffer
            float *dest = Dest + y * stride;
            for (int x=0; x < stride; ++x) {
               float sum = w[0] * Work[y * stride + x];
               for (int i=1; i <= r; ++i) {
                  sum += w[i] * (Work[std::max(y - i, 0) * stride + x] + Work[std::min(y + i, rows - 1) * stride + x]);
               }
               dest[x] = sum;
            }
         }
         Finish(y);
      }
   });
}

//********************************************************************************************************************
// Detail layer: Source minus its Gaussian blur, cored to ignore quantisation residue.

static void detail_layer(const float *Source, float *Dest, float *Work, int Stride, int Rows, double Sigma,
   auto ForRows)
{
   gaussian_blur(Source, Dest, Work, Stride, Rows, Sigma, ForRows, [&](int Y) {
      core_detail(Source + Y * Stride, Dest + Y * Stride, Stride);
   });
}

//********************************************************************************************************************
// One step of the shadow sweep for Rows rows.  Prev and Cur hold the volumes for the previous and current step at
// each elevation, offset so that index -1 and Rows are the slots beside the band.  Heights are the rows' heights at
// this step, and Light receives the fraction of light reaching each row.  The parameters are restricted so that the
// loop can be vectorised; the module is compiled without strict aliasing.

static_assert(SHADOW_LEVELS IS 4);

static void sweep_rows(const float *__restrict Heights, const float *__restrict N0, const float *__restrict N1,
   const float *__restrict N2, const float *__restrict N3, float *__restrict V0, float *__restrict V1,
   float *__restrict V2, float *__restrict V3, float *__restrict Light, int Rows, int Side, float Frac,
   float Fall0, float Fall1, float Fall2, float Fall3)
{
   constexpr float RANGE = 1.0f / (SHADOW_LEVELS - 1);
   for (int r=0; r < Rows; ++r) {
      const float height = Heights[r];
      const float f0 = N0[r] + Frac * (N0[r + Side] - N0[r]) - Fall0;
      const float f1 = N1[r] + Frac * (N1[r + Side] - N1[r]) - Fall1;
      const float f2 = N2[r] + Frac * (N2[r + Side] - N2[r]) - Fall2;
      const float f3 = N3[r] + Frac * (N3[r + Side] - N3[r]) - Fall3;
      V0[r] = std::max(height, f0);
      V1[r] = std::max(height, f1);
      V2[r] = std::max(height, f2);
      V3[r] = std::max(height, f3);

      // Clearance above the fallen volume grows with elevation.  Each pair of elevations contributes the part of its
      // interval that lies in shadow, which interpolates the elevation of the shadow's edge.

      const float c0 = height - f0, c1 = height - f1, c2 = height - f2, c3 = height - f3;
      const float t = (std::clamp(-c0 / std::max(c1 - c0, 1e-6f), 0.0f, 1.0f) +
         std::clamp(-c1 / std::max(c2 - c1, 1e-6f), 0.0f, 1.0f) +
         std::clamp(-c2 / std::max(c3 - c2, 1e-6f), 0.0f, 1.0f)) * RANGE;
      Light[r] = 1.0f - (t * t * (3.0f - 2.0f * t));
   }
}

static inline void sweep_step(const float *Heights, float *const *Prev, float *const *Cur, float *Light, int Rows,
   int Side, float Frac, const float *Fall)
{
   sweep_rows(Heights, Prev[0] + 1, Prev[1] + 1, Prev[2] + 1, Prev[3] + 1, Cur[0] + 1, Cur[1] + 1, Cur[2] + 1,
      Cur[3] + 1, Light, Rows, Side, Frac, Fall[0], Fall[1], Fall[2], Fall[3]);
}

//********************************************************************************************************************
constexpr int SHADOW_TILE = 32;

static size_t shadow_band_size(size_t Rows)
{
   return (Rows + 2) * SHADOW_LEVELS * 2 + Rows * SHADOW_TILE * 2;
}

static void shadow_fall(double Penumbra, double Elevation, double Offset, double LevelSlope, float *Fall)
{
   const double penumbra = std::min(Penumbra * DEG2RAD, Elevation * 0.5);
   const double distance = sqrt(1.0 + Offset * Offset);
   for (int k=0; k < SHADOW_LEVELS; ++k) {
      const double e = std::min(Elevation - penumbra + (2.0 * penumbra * k / (SHADOW_LEVELS - 1)), 89.5 * DEG2RAD);
      Fall[k] = float(tan(e) * distance / LevelSlope);
   }
}

//********************************************************************************************************************
// Computes the fraction of a distant light that reaches each pixel of the Width x Height surface at Heights.  Pixels
// are visited along the axis that is closest to the light's direction, starting from the side nearest the light.  The
// upstream neighbour of a pixel is one step towards the light along that axis and a fraction of a pixel across it.
//
// For each of the tracked elevations, S is the height of the shadow volume above a pixel: the greater of the surface
// and the upstream volume after it has fallen by one step.  A pixel is lit at an elevation if the fallen volume is
// below it.  The light fraction interpolates the elevation at which the pixel passes into shadow.
//
// The image is divided into bands across the sweep.  Each band reads one row of its upstream neighbour, which the
// neighbour publishes as it goes, so the bands run concurrently as a wavefront.

static ERR cast_shadows(extLightingFX *Effect, const float *Heights, int Stride, int Width, int Height,
   float *Output, const point3 &Direction, double Elevation, double LevelSlope, int Workers, const auto &Launch)
{
   const bool x_major = std::abs(Direction.x) >= std::abs(Direction.y);
   const int along_n = x_major ? Width : Height;
   const int cross_n = x_major ? Height : Width;
   const ptrdiff_t h_along = x_major ? 1 : Stride, h_cross = x_major ? Stride : 1;
   const ptrdiff_t o_along = x_major ? 1 : Width, o_cross = x_major ? Width : 1;
   const double light_along = x_major ? Direction.x : Direction.y;
   const double offset = (x_major ? Direction.y : Direction.x) / std::abs(light_along);
   const int side = (offset > 0) ? 1 : -1;  // Direction of the upstream row across the sweep
   const float frac = float(std::abs(offset));

   // Height lost by the shadow volume per step at each elevation, in alpha levels

   float fall[SHADOW_LEVELS];
   shadow_fall(Effect->Penumbra, Elevation, offset, LevelSlope, fall);

   const int bands = std::clamp(cross_n / 16, 1, Workers);
   auto filter = Effect->Filter;
   auto &working = filter->Render->WorkingSurfaces;
   auto mark = working;
   auto release = kt::Defer([&]() { release_filter_surfaces(filter, working, mark); });
   float *edges;
   if (auto error = get_filter_scratch(Effect, size_t(bands) * along_n * SHADOW_LEVELS, edges); error != ERR::Okay) {
      return error;
   }
   auto progress = std::unique_ptr<std::atomic<int>[]>(new (std::nothrow) std::atomic<int>[bands]);
   if (not progress) return ERR::AllocMemory;
   for (int b=0; b < bands; ++b) progress[b].store(0);

   // A band is processed in tiles of up to TILE steps.  The heights of a tile are copied into a buffer ordered by step,
   // so that each step reads and writes its rows in sequence and the rows can be computed together.

   constexpr int TILE = SHADOW_TILE;
   constexpr float NO_VOLUME = -1e30f;
   const int max_rows = (cross_n + bands - 1) / bands;
   const size_t band_size = shadow_band_size(max_rows);
   float *band_buffers;
   if (auto error = get_filter_scratch(Effect, size_t(bands) * band_size, band_buffers); error != ERR::Okay) {
      return error;
   }

   auto sweep_band = [&](int Band) {
      const int j0 = int(int64_t(cross_n) * Band / bands), j1 = int(int64_t(cross_n) * (Band + 1) / bands);
      const int rows = j1 - j0;

      // The neighbour that holds this band's upstream rows, and the row that this band publishes for its own
      // dependant.  A band at the edge of the image treats its edge row as its own upstream row.

      const int upstream = ((frac > 0.0f) and (Band + side >= 0) and (Band + side < bands)) ? Band + side : -1;
      const int published = (side > 0) ? 0 : rows - 1;
      const int extra = (side > 0) ? rows : -1;
      const int edge_row = (side > 0) ? rows - 1 : 0;

      // Volumes for the previous and current step at each elevation, with a slot either side for the neighbouring
      // rows.  Index 0 is the slot before row 0.

      auto buffer = band_buffers + Band * band_size;
      std::fill_n(buffer, (rows + 2) * SHADOW_LEVELS * 2, NO_VOLUME);
      float *prev[SHADOW_LEVELS], *cur[SHADOW_LEVELS];
      for (int k=0; k < SHADOW_LEVELS; ++k) {
         prev[k] = buffer + (rows + 2) * k;
         cur[k] = buffer + (rows + 2) * (SHADOW_LEVELS + k);
      }
      float *tile_heights = buffer + (rows + 2) * SHADOW_LEVELS * 2;
      float *tile_light = tile_heights + rows * TILE;

      for (int p0=0; p0 < along_n; p0 += TILE) {
         const int count = std::min(TILE, along_n - p0);
         auto index = [&](int C) { return (light_along > 0) ? along_n - 1 - (p0 + C) : p0 + C; };

         for (int r=0; r < rows; ++r) {
            const float *src = Heights + ((j0 + r) * h_cross);
            for (int c=0; c < count; ++c) tile_heights[(c * rows) + r] = src[index(c) * h_along];
         }

         if (upstream >= 0) {
            while (progress[upstream].load(std::memory_order_acquire) < p0 + count - 1) std::this_thread::yield();
         }

         for (int c=0; c < count; ++c) {
            const int p = p0 + c;

            // Fill the slot beside the band with the upstream row from the previous step

            for (int k=0; k < SHADOW_LEVELS; ++k) {
               if (upstream < 0) prev[k][extra + 1] = prev[k][edge_row + 1];
               else if (p IS 0) prev[k][extra + 1] = NO_VOLUME;
               else prev[k][extra + 1] = edges[(size_t(upstream) * along_n + p - 1) * SHADOW_LEVELS + k];
            }

            sweep_step(tile_heights + (c * rows), prev, cur, tile_light + (c * rows), rows, side, frac, fall);

            for (int k=0; k < SHADOW_LEVELS; ++k) {
               edges[(size_t(Band) * along_n + p) * SHADOW_LEVELS + k] = cur[k][published + 1];
               std::swap(prev[k], cur[k]);
            }
         }

         progress[Band].store(p0 + count, std::memory_order_release);

         for (int r=0; r < rows; ++r) {
            float *dest = Output + ((j0 + r) * o_cross);
            for (int c=0; c < count; ++c) dest[index(c) * o_along] = tile_light[(c * rows) + r];
         }
      }
   };

   // Upstream bands are queued first, so that a band never waits on one that cannot start.

   Launch(bands, [&](int Index) { sweep_band((side > 0) ? bands - 1 - Index : Index); });
   return ERR::Okay;
}

//********************************************************************************************************************
// Slopes and occlusion for one row of Width pixels.  H is the row of heights from which curvature is measured, and
// the gradient is taken from the 1D differences across rows (X0 to X2, for the rows above, at and below) and along
// the row (Y, including the pixel either side).  The differences are smoothed across their axis with weights
// [1, Centre, 1] * Scale.  The parameters are restricted so that the loop can be vectorised.

#ifdef UNIT_TESTS
std::atomic<bool> glLightingDisableSIMD{ false };
#endif

#ifdef KOTUKU_AVX2

static inline bool lighting_use_avx2()
{
#ifdef UNIT_TESTS
   if (glLightingDisableSIMD.load(std::memory_order_relaxed)) return false;
#endif
   return simd_has_avx2();
}

//********************************************************************************************************************
// AVX2 height-to-normal and Toksvig kernels, processing eight adjacent pixels per iteration and falling back to the
// scalar tail for the remaining lanes.

KOTUKU_TARGET_AVX2 static void row_slopes_avx2(const float *__restrict H, int Stride, const float *__restrict X0,
   const float *__restrict X1, const float *__restrict X2, const float *__restrict Y, const map_height &Normal,
   float Centre, float Scale, float Cavity, float *__restrict SX, float *__restrict SY, float *__restrict Occlusion,
   int Width)
{
   const __m256 mx = _mm256_set1_ps(float(Normal.x));
   const __m256 my = _mm256_set1_ps(float(Normal.y));
   const __m256 mxy = _mm256_set1_ps(float(Normal.xy));
   const __m256 centre_v = _mm256_set1_ps(Centre);
   const __m256 scale_v = _mm256_set1_ps(Scale);
   const __m256 cavity_v = _mm256_set1_ps(Cavity);
   const __m256 floor_v = _mm256_set1_ps(float(CAVITY_FLOOR));
   const __m256 zero = _mm256_setzero_ps();
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m256 four = _mm256_set1_ps(4.0f);
   const __m256 twenty = _mm256_set1_ps(20.0f);
   const __m256 inv6 = _mm256_set1_ps(1.0f / 6.0f);
   const float *__restrict up = H - Stride;
   const float *__restrict down = H + Stride;

   int x = 0;
   for (; x + 8 <= Width; x += 8) {
      const __m256 gx = _mm256_mul_ps(_mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(X0 + x),
         _mm256_mul_ps(centre_v, _mm256_loadu_ps(X1 + x))), _mm256_loadu_ps(X2 + x)), scale_v);
      const __m256 gy = _mm256_mul_ps(_mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(Y + x - 1),
         _mm256_mul_ps(centre_v, _mm256_loadu_ps(Y + x))), _mm256_loadu_ps(Y + x + 1)), scale_v);
      _mm256_storeu_ps(SX + x, _mm256_add_ps(_mm256_mul_ps(gx, mx), _mm256_mul_ps(gy, mxy)));
      _mm256_storeu_ps(SY + x, _mm256_add_ps(_mm256_mul_ps(gx, mxy), _mm256_mul_ps(gy, my)));

      const __m256 corners = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(up + x - 1),
         _mm256_loadu_ps(up + x + 1)), _mm256_loadu_ps(down + x - 1)), _mm256_loadu_ps(down + x + 1));
      const __m256 cardinals = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(up + x),
         _mm256_loadu_ps(down + x)), _mm256_loadu_ps(H + x - 1)), _mm256_loadu_ps(H + x + 1));
      const __m256 lap = _mm256_mul_ps(_mm256_sub_ps(_mm256_add_ps(corners, _mm256_mul_ps(four, cardinals)),
         _mm256_mul_ps(twenty, _mm256_loadu_ps(H + x))), inv6);
      const __m256 occ = _mm256_max_ps(floor_v, _mm256_sub_ps(one, _mm256_mul_ps(cavity_v, _mm256_max_ps(lap, zero))));
      _mm256_storeu_ps(Occlusion + x, occ);
   }

   const float mx_s = float(Normal.x), my_s = float(Normal.y), mxy_s = float(Normal.xy);
   const float floor_s = float(CAVITY_FLOOR);
   for (; x < Width; ++x) {
      const float gx = (X0[x] + Centre * X1[x] + X2[x]) * Scale;
      const float gy = (Y[x - 1] + Centre * Y[x] + Y[x + 1]) * Scale;
      SX[x] = (gx * mx_s) + (gy * mxy_s);
      SY[x] = (gx * mxy_s) + (gy * my_s);
      const float laplacian = ((up[x - 1] + up[x + 1] + down[x - 1] + down[x + 1])
         + 4.0f * (up[x] + down[x] + H[x - 1] + H[x + 1]) - 20.0f * H[x]) * (1.0f / 6.0f);
      Occlusion[x] = std::max(floor_s, 1.0f - (Cavity * std::max(laplacian, 0.0f)));
   }
}

KOTUKU_TARGET_AVX2 static void row_normals_avx2(float *__restrict NX, float *__restrict NY, float *__restrict NZ,
   int Width)
{
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m256 zero = _mm256_setzero_ps();
   const __m256 sign = _mm256_set1_ps(-0.0f);

   int x = 0;
   for (; x + 8 <= Width; x += 8) {
      const __m256 sx = _mm256_loadu_ps(NX + x);
      const __m256 sy = _mm256_loadu_ps(NY + x);
      const __m256 len = _mm256_sqrt_ps(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(sx, sx), _mm256_mul_ps(sy, sy)), one));
      const __m256 scale = _mm256_div_ps(one, len);
      const __m256 ok = _mm256_cmp_ps(scale, zero, _CMP_GT_OQ);
      _mm256_storeu_ps(NX + x, _mm256_blendv_ps(zero, _mm256_xor_ps(_mm256_mul_ps(sx, scale), sign), ok));
      _mm256_storeu_ps(NY + x, _mm256_blendv_ps(zero, _mm256_xor_ps(_mm256_mul_ps(sy, scale), sign), ok));
      _mm256_storeu_ps(NZ + x, _mm256_blendv_ps(one, scale, ok));
   }

   for (; x < Width; ++x) {
      const float sx = NX[x], sy = NY[x];
      const float scale = 1.0f / std::sqrt((sx * sx) + (sy * sy) + 1.0f);
      if (scale > 0.0f) {
         NX[x] = -sx * scale;
         NY[x] = -sy * scale;
         NZ[x] = scale;
      }
      else {
         NX[x] = NY[x] = 0.0f;
         NZ[x] = 1.0f;
      }
   }
}

#endif

static void row_slopes(const float *__restrict H, int Stride, const float *__restrict X0, const float *__restrict X1,
   const float *__restrict X2, const float *__restrict Y, const map_height &Normal, float Centre, float Scale,
   float Cavity, float *__restrict SX, float *__restrict SY, float *__restrict Occlusion, int Width)
{
#ifdef KOTUKU_AVX2
   if ((Width >= 8) and lighting_use_avx2()) {
      row_slopes_avx2(H, Stride, X0, X1, X2, Y, Normal, Centre, Scale, Cavity, SX, SY, Occlusion, Width);
      return;
   }
#endif
   const float mx = float(Normal.x), my = float(Normal.y), mxy = float(Normal.xy);
   const float floor = float(CAVITY_FLOOR);
   const float *__restrict up = H - Stride, *__restrict down = H + Stride;
   for (int x=0; x < Width; ++x) {
      const float gx = (X0[x] + Centre * X1[x] + X2[x]) * Scale;
      const float gy = (Y[x - 1] + Centre * Y[x] + Y[x + 1]) * Scale;
      SX[x] = (gx * mx) + (gy * mxy);
      SY[x] = (gx * mxy) + (gy * my);

      // Isotropic Laplacian (1/6) [1 4 1; 4 -20 4; 1 4 1].  It is positive where the surface is concave.

      const float laplacian = ((up[x - 1] + up[x + 1] + down[x - 1] + down[x + 1])
         + 4.0f * (up[x] + down[x] + H[x - 1] + H[x + 1]) - 20.0f * H[x]) * (1.0f / 6.0f);
      Occlusion[x] = std::max(floor, 1.0f - (Cavity * std::max(laplacian, 0.0f)));
   }
}

//********************************************************************************************************************
// Adds the boosted slope of the detail layer to one row.  Only the change that the boost makes to the compressed slope
// is applied, so the slope is unaltered where there is no detail.  Project the boost onto the unboosted slope and
// discard opposing components: the detail blur must not invent slopes on flat ground beside a hard edge.  Boost is
// the slope multiplier.

static void row_boost(const float *__restrict X0, const float *__restrict X1, const float *__restrict X2,
   const float *__restrict Y, const map_height &Normal, float Centre, float Scale, double Boost,
   float *__restrict SX, float *__restrict SY, int Width)
{
   const float mx = float(Normal.x), my = float(Normal.y), mxy = float(Normal.xy);
   const float boost = float(Boost - 1.0);
   const float knee = float(1.0 / (SLOPE_KNEE * SLOPE_KNEE));
   for (int x=0; x < Width; ++x) {
      const float ddx = boost * (X0[x] + Centre * X1[x] + X2[x]) * Scale;
      const float ddy = boost * (Y[x - 1] + Centre * Y[x] + Y[x + 1]) * Scale;
      const float sx = SX[x], sy = SY[x];
      const float dx = (ddx * mx) + (ddy * mxy), dy = (ddx * mxy) + (ddy * my);
      const float slope2 = (sx * sx) + (sy * sy);
      const float along = std::max(0.0f, ((dx * sx) + (dy * sy)) / std::max(slope2, 1e-12f));
      const float bsx = sx + (along * sx), bsy = sy + (along * sy);
      const float boosted = 1.0f / std::sqrt(1.0f + ((bsx * bsx) + (bsy * bsy)) * knee);
      const float plain = 1.0f / std::sqrt(1.0f + ((sx * sx) + (sy * sy)) * knee);
      SX[x] = sx + (bsx * boosted) - (sx * plain);
      SY[x] = sy + (bsy * boosted) - (sy * plain);
   }
}

//********************************************************************************************************************
// Converts slopes to unit normals in place.

static void row_normals(float *__restrict NX, float *__restrict NY, float *__restrict NZ, int Width)
{
#ifdef KOTUKU_AVX2
   if ((Width >= 8) and lighting_use_avx2()) {
      row_normals_avx2(NX, NY, NZ, Width);
      return;
   }
#endif
   for (int x=0; x < Width; ++x) {
      const float sx = NX[x], sy = NY[x];
      const float scale = 1.0f / std::sqrt((sx * sx) + (sy * sy) + 1.0f);
      if (scale > 0.0f) {
         NX[x] = -sx * scale;
         NY[x] = -sy * scale;
         NZ[x] = scale;
      }
      else { // Extreme heights or scales can overflow the slope calculation.
         NX[x] = NY[x] = 0.0f;
         NZ[x] = 1.0f;
      }
   }
}

//********************************************************************************************************************
// Fills a table that converts an 8-bit channel to the filter's colour space, from 0 to 1.  LinearSource is true if the
// channel is linear, and Linear is true if the filter computes in linear RGB.

static void colour_table(std::array<float, 256> &Table, bool LinearSource, bool Linear)
{
   for (int i=0; i < 256; i++) {
      const float value = float(i) * (1.0f / 255.0f);
      if (Linear IS LinearSource) Table[i] = value;
      else if (Linear) Table[i] = rgb_to_linear::f_convert(value);
      else Table[i] = rgb_to_linear::f_invert(value);
   }
}

//********************************************************************************************************************
// Environment data prepared from the matcap of a VectorLighting.  It is held by the VectorLighting so that every
// effect in the scene shares one prefiltered pyramid, and freed by the Vector module through free_scene_env() when
// the pixels of the environment change.  Rotation is applied to each draw's copy of the pyramid's header, so changing
// MatcapRotation or MatcapAxis does not rebuild it.

struct scene_env_cache {
   struct slot {
      std::shared_ptr<lighting_env::env_pyramid> Env;
      lighting_env::env_options Options;
   };

   std::array<slot, 2> Slots; // Indexed by the linearity of the working colour space
};

static void free_scene_env(void *Cache)
{
   delete (scene_env_cache *)Cache;
}

// Copies the header of Source to Target, which refers to the texels of Source without owning them.

static void share_env(lighting_env::env_pyramid &Target, const lighting_env::env_pyramid &Source)
{
   Target.OwnedTexels.reset();
   Target.Texels = Source.Texels;
   Target.Source = Source.Source;
   Target.Levels = Source.Levels;
   Target.FloatCount = Source.FloatCount;
   Target.LevelCount = Source.LevelCount;
   Target.HasDiffuse = Source.HasDiffuse;
   Target.DiffusePeak = Source.DiffusePeak;
   Target.Diffuse = Source.Diffuse;
   Target.DrawDiffuse = Source.DrawDiffuse;
   Target.Equirectangular = Source.Equirectangular;
   Target.Rotated = Source.Rotated;
   Target.Rotation = Source.Rotation;
}

//********************************************************************************************************************
// Builds the environment of the scene's VectorLighting in the filter's working colour space.  An environment that
// was loaded from a file, including the floating point pixels of an HDR SVG, is retained by the VectorLighting and
// shared with the other effects of the scene.  A client bitmap, or a loaded bitmap that the client has read, is
// built afresh on every draw as its pixels can change.

ERR extLightingFX::prepare_scene_matcap(lighting_env::env_pyramid &DrawEnv, bool Blur, size_t &WorkBytes)
{
   const auto lighting = SceneLighting;
   if (not lighting) return ERR::Okay;

   const lighting_env::env_options options {
      .Equirectangular = matcap_projection() IS MTP::EQUIRECTANGULAR,
      .NeedsPyramid = Blur or (matcap_mode() IS MTC::ENVIRONMENT),
      .NeedsDiffuse = matcap_mode() IS MTC::ENVIRONMENT,
      .Brightness = matcap_brightness(),
      .Saturation = matcap_saturation()
   };

   const auto finish = [&](const lighting_env::env_pyramid &Env) {
      if (&Env != &DrawEnv) share_env(DrawEnv, Env);
      const auto &axis = matcap_axis();
      lighting_env::set_rotation(DrawEnv, matcap_rotation(), axis.x, axis.y, axis.z);
      MatcapEnv = &DrawEnv;
   };

   // Select the pixels.  HDR pixels are straight linear RGBA.

   const uint8_t *data;
   int stride, width, height;
   bool linear = true, has_alpha = true, premul = false;
   const bool hdr = lighting->MatcapHDR != nullptr;
   const ColourFormat *fmt = nullptr;

   if (hdr) {
      if ((lighting->MatcapWidth < 1) or (lighting->MatcapHeight < 1)) return ERR::Okay;
      data   = (const uint8_t *)lighting->MatcapHDR.get();
      width  = lighting->MatcapWidth;
      height = lighting->MatcapHeight;
      stride = width * 4 * int(sizeof(float));
   }
   else {
      const auto bmp = lighting->Matcap;
      if ((not bmp) or (bmp->BytesPerPixel != 4) or (bmp->Width < 1) or (bmp->Height < 1) or (not bmp->Data)) {
         return ERR::Okay;
      }
      data      = bmp->Data;
      stride    = bmp->LineWidth;
      width     = bmp->Width;
      height    = bmp->Height;
      linear    = bmp->ColourSpace IS CS::LINEAR_RGB;
      has_alpha = (bmp->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL;
      premul    = (bmp->Flags & BMF::PREMUL) != BMF::NIL;
      fmt       = bmp->ColourFormat;
   }

   const bool cache = hdr or (lighting->MatcapSource and (not lighting->MatcapExposed.load(std::memory_order_relaxed)));

   scene_env_cache *shared = nullptr;
   std::unique_lock<std::mutex> cache_lock;
   if (cache) {
      cache_lock = std::unique_lock(lighting->EnvCacheMutex);
      if (not lighting->EnvCache) {
         lighting->EnvCache = new (std::nothrow) scene_env_cache;
         if (not lighting->EnvCache) return ERR::AllocMemory;
         lighting->EnvCacheFree = free_scene_env;
      }
      shared = (scene_env_cache *)lighting->EnvCache;
      auto &slot = shared->Slots[Linear ? 1 : 0];
      if (slot.Env and slot.Env->Texels and slot.Options.satisfies(options)) {
         SceneEnvHold = slot.Env;
         finish(*slot.Env);
         return ERR::Okay;
      }
   }

   std::array<float, 256> lut;
   colour_table(lut, linear, Linear);
   const uint8_t R = hdr ? 0 : fmt->RedPos>>3, G = hdr ? 1 : fmt->GreenPos>>3;
   const uint8_t B = hdr ? 2 : fmt->BluePos>>3, A = hdr ? 3 : fmt->AlphaPos>>3;
   const size_t limit = (MAX_FILTER_SURFACE_BYTES - Filter->Render->LiveBytes) / sizeof(float);

   const auto upload = [&](std::span<float> Rows, int Start, int End) {
      float *out = Rows.data();
      for (int y=Start; y < End; ++y) {
         const uint8_t *pixel = data + (std::ptrdiff_t(y) * stride);
         if (hdr) {
            // Unclipped linear light is encoded with the extended sRGB curve if the filter does not work in linear RGB.
            auto rgba = (const float *)pixel;
            for (int x=0; x < width; ++x, rgba += 4, out += 4) {
               const float alpha = std::clamp(rgba[3], 0.0f, 1.0f);
               for (int c=0; c < 3; ++c) {
                  float value = std::isfinite(rgba[c]) ? std::max(0.0f, rgba[c]) : 0.0f;
                  if (not Linear) value = float(filter_linear_to_srgb_unclamped(value));
                  out[c] = value * alpha;
               }
               out[3] = 0;
            }
            continue;
         }
         for (int x=0; x < width; x++, pixel += 4, out += 4) {
            const int alpha = has_alpha ? pixel[A] : 255;
            out[3] = 0;
            if (not alpha) {
               out[0] = out[1] = out[2] = 0;
               continue;
            }

            int r = pixel[R], g = pixel[G], b = pixel[B];
            if ((premul) and (alpha < 255)) {
               r = filter_unpremultiply(r, alpha);
               g = filter_unpremultiply(g, alpha);
               b = filter_unpremultiply(b, alpha);
            }
            const float level = float(alpha) * (1.0f / 255.0f);
            out[0] = lut[r] * level;
            out[1] = lut[g] * level;
            out[2] = lut[b] * level;
         }
      }
   };

   auto built = cache ? std::make_shared<lighting_env::env_pyramid>() : nullptr;
   auto &env = cache ? *built : DrawEnv;

   filter_surface *work_surface = nullptr;
   const auto release_work = kt::Defer([&] { release_filter_surface(Filter, work_surface); });
   ERR allocation_error = ERR::AllocMemory;
   const auto allocate = [&](lighting_env::env_pyramid &Next, size_t Count, float *&Work, size_t WorkSize) {
      if (cache) {
         if (not Next.allocate_texels(Count)) return false;
      }
      else if (auto error = get_filter_scratch(this, Count, Next.Texels); error != ERR::Okay) {
         allocation_error = error;
         return false;
      }
      if (WorkSize) {
         if (auto error = acquire_filter_surface(Filter, WorkSize * sizeof(float), work_surface); error != ERR::Okay) {
            allocation_error = error;
            return false;
         }
         Work = (float *)work_surface->Data.get();
      }
      return true;
   };
   const auto for_rows = [](int Width, int Height, const auto &Work) { filter_rows(Width, 0, Height, Work); };
   if (not lighting_env::build_env_pyramid(env, width, height, options, limit, allocate, upload, for_rows)) {
      kt::Log(__FUNCTION__).warning("Cannot prepare %dx%d scene environment with %zu bytes available for filter "
         "storage.", width, height, limit * sizeof(float));
      return allocation_error;
   }

   if (cache) {
      auto &slot = shared->Slots[Linear ? 1 : 0];
      slot.Env = built;
      slot.Options = options;
      SceneEnvHold = std::move(built);
      finish(*SceneEnvHold);
   }
   else {
      if (work_surface) WorkBytes = work_surface->Bytes;
      finish(DrawEnv);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Builds the environment in the filter's working colour space.  A file-backed image can be retained until its
// source or prefilter settings change.  Client bitmaps and effect results are read afresh on every draw.  The
// environment of the scene's VectorLighting is prepared by prepare_scene_matcap().

ERR extLightingFX::prepare_matcap(lighting_env::env_pyramid &DrawEnv, lighting_env::rgba8_view &View,
   bool Blur, size_t &WorkBytes, size_t Reserved)
{
   if (SceneEnvActive) return prepare_scene_matcap(DrawEnv, Blur, WorkBytes);

   const lighting_env::env_options options {
      .Equirectangular = MatcapProjection IS MTP::EQUIRECTANGULAR,
      .NeedsPyramid = Blur or (MatcapMode IS MTC::ENVIRONMENT),
      .NeedsDiffuse = MatcapMode IS MTC::ENVIRONMENT,
      .Brightness = MatcapBrightness,
      .Saturation = MatcapSaturation
   };
   const bool cache = MatcapImage and (not MatcapExposed.load(std::memory_order_relaxed));
   auto &env = cache ? MatcapCache : DrawEnv;
   const auto finish = [&] {
      lighting_env::set_rotation(env, MatcapRotation, MatcapAxis.x, MatcapAxis.y, MatcapAxis.z);
      MatcapEnv = &env;
   };
   if (cache and MatcapCache.Texels and (MatcapCacheLinear IS Linear) and MatcapCacheOptions.satisfies(options)) {
      finish();
      return ERR::Okay;
   }
   MatcapCache = {};

   const uint8_t *data;
   int stride, width, height;
   bool linear, has_alpha, premul;
   bool hdr = false;
   const ColourFormat *fmt;
   filter_surface *adapted = nullptr;
   const auto release_adapted = kt::Defer([&] { release_filter_surface(Filter, adapted); });

   if (MatcapEffect.Reference) {
      // The frame is the producer's subregion in device pixels, limited to the pixels that it rendered.  An empty
      // subregion, or one that cannot be transformed, leaves the effect without a matcap.

      const auto input = planned_named_input(this, MatcapEffect.Name);
      if ((not input) or (not input->Producer)) return ERR::InvalidState;

      // A sharp lookup can read the producer directly.  Reduce supersampled inputs before building a float
      // pyramid and measure its frame on the same grid.  The temporary pixels are needed only during upload.
      auto &render = *Filter->Render;
      const auto &source = input->Producer->Result;
      filter_surface_view view = source;
      std::optional<step_render_frame> frame_grid;
      hdr = source.Format IS filter_surface_format::RGBA_F32;
      if (options.NeedsPyramid and (source.Scale > render.Scale)) {
         auto error = adapt_filter_surface(Filter, source, ScaleFilter,
            hdr ? VCS::LINEAR_RGB : effect_colour_space(this), adapted, view);
         if (error != ERR::Okay) return error;
      }
      else {
         frame_grid.emplace(render, input->Producer);
         if (frame_grid->Error != ERR::Okay) return frame_grid->Error;
      }
      const auto &transform = render.Transform;
      auto bounds = input->Producer->Subregion;
      if ((not bounds.valid()) or (not transform_filter_region(bounds, transform))) return ERR::Okay;

      if ((not view.Data) or ((not hdr) and ((not view.Bitmap) or (view.Bitmap->BytesPerPixel != 4)))) {
         return ERR::InvalidState;
      }

      // Pixels are clamped to the surface first, so that the conversion to int cannot overflow.

      const auto &valid = view.Valid;
      const auto clamp_x = [&](double X) { return int(std::clamp(X, double(valid.left), double(valid.right))); };
      const auto clamp_y = [&](double Y) { return int(std::clamp(Y, double(valid.top), double(valid.bottom))); };
      TClipRectangle<int> frame = { clamp_x(std::floor(bounds.left)), clamp_y(std::floor(bounds.top)),
         clamp_x(std::ceil(bounds.right)), clamp_y(std::ceil(bounds.bottom)) };
      if (not frame.valid()) return ERR::Okay;

      // A fractional viewport transform leaves partial coverage or cleared pixels at the primitive's edges.
      // Wrapping those pixels into a panorama makes a dark longitude seam.  Use fully covered texels on each
      // axis when available, keeping the original extent for a subpixel strip.

      if (options.Equirectangular and (transform.shx IS 0) and (transform.shy IS 0)) {
         const int left = clamp_x(std::ceil(bounds.left)), right = clamp_x(std::floor(bounds.right));
         const int top = clamp_y(std::ceil(bounds.top)), bottom = clamp_y(std::floor(bounds.bottom));
         if (left < right) {
            frame.left = left;
            frame.right = right;
         }
         if (top < bottom) {
            frame.top = top;
            frame.bottom = bottom;
         }
      }

      data      = view.row(frame.top) + std::ptrdiff_t(frame.left) * filter_pixel_bytes(view.Format);
      stride    = view.Stride;
      width     = frame.width();
      height    = frame.height();
      linear    = view.Encoding IS CS::LINEAR_RGB;
      has_alpha = true;
      premul    = view.Alpha IS filter_alpha::PREMULTIPLIED;
      fmt       = hdr ? nullptr : view.Bitmap->ColourFormat;
   }
   else {
      const auto bmp = Matcap;
      if ((not bmp) or (bmp->BytesPerPixel != 4) or (bmp->Width < 1) or (bmp->Height < 1) or (not bmp->Data)) {
         return ERR::Okay;
      }

      data      = bmp->Data;
      stride    = bmp->LineWidth;
      width     = bmp->Width;
      height    = bmp->Height;
      linear    = bmp->ColourSpace IS CS::LINEAR_RGB;
      has_alpha = (bmp->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL;
      premul    = (bmp->Flags & BMF::PREMUL) != BMF::NIL;
      fmt       = bmp->ColourFormat;
   }

   const uint8_t R = hdr ? 0 : fmt->RedPos>>3, G = hdr ? 1 : fmt->GreenPos>>3;
   const uint8_t B = hdr ? 2 : fmt->BluePos>>3, A = hdr ? 3 : fmt->AlphaPos>>3;
   const size_t limit = (MAX_FILTER_SURFACE_BYTES - Filter->Render->LiveBytes) / sizeof(float);

   // A producer's pixels stay pinned throughout this step, so a sharp reflection can read them directly.

   View = { data, stride, R, G, B, A, options, {} };
   auto &lut = View.Colour;
   colour_table(lut, linear, Linear);
   const size_t sharp_limit = limit - std::min(limit, Reserved / sizeof(float));
   if (MatcapEffect.Reference and (not hdr) and (not premul) and
       lighting_env::try_bind_sharp_view(env, View, width, height, sharp_limit)) {
      finish();
      return ERR::Okay;
   }

   const auto upload = [&](std::span<float> Rows, int Start, int End) {
      float *out = Rows.data();
      for (int y=Start; y < End; ++y) {
         const uint8_t *pixel = data + (std::ptrdiff_t(y) * stride);
         if (hdr) {
            auto rgba = (const float *)pixel;
            for (int x=0; x < width; ++x, rgba += 4, out += 4) {
               for (int c=0; c < 3; ++c) out[c] = std::max(0.0f, rgba[c]) * rgba[3];
               out[3] = 0;
            }
            continue;
         }
         for (int x=0; x < width; x++, pixel += 4, out += 4) {
            const int alpha = has_alpha ? pixel[A] : 255;
            out[3] = 0;
            if (not alpha) {
               out[0] = out[1] = out[2] = 0;
               continue;
            }

            int r = pixel[R], g = pixel[G], b = pixel[B];
            if ((premul) and (alpha < 255)) {
               r = filter_unpremultiply(r, alpha);
               g = filter_unpremultiply(g, alpha);
               b = filter_unpremultiply(b, alpha);
            }
            const float level = float(alpha) * (1.0f / 255.0f);
            out[0] = lut[r] * level;
            out[1] = lut[g] * level;
            out[2] = lut[b] * level;
         }
      }
   };

   // Keep cacheable texels across draws.  Uncached texels use the draw's working surfaces, and the temporary
   // convolution buffer returns to the same pool as soon as all mip levels are ready.
   filter_surface *work_surface = nullptr;
   const auto release_work = kt::Defer([&] { release_filter_surface(Filter, work_surface); });
   ERR allocation_error = ERR::AllocMemory;
   const auto allocate = [&](lighting_env::env_pyramid &Next, size_t Count, float *&Work, size_t WorkSize) {
      if (cache) {
         if (not Next.allocate_texels(Count)) return false;
      }
      else if (auto error = get_filter_scratch(this, Count, Next.Texels); error != ERR::Okay) {
         allocation_error = error;
         return false;
      }
      if (WorkSize) {
         if (auto error = acquire_filter_surface(Filter, WorkSize * sizeof(float), work_surface); error != ERR::Okay) {
            allocation_error = error;
            return false;
         }
         Work = (float *)work_surface->Data.get();
      }
      return true;
   };
   const auto for_rows = [](int Width, int Height, const auto &Work) { filter_rows(Width, 0, Height, Work); };
   if (not lighting_env::build_env_pyramid(env, width, height, options, limit, allocate, upload, for_rows)) {
      kt::Log(__FUNCTION__).warning("Cannot prepare %dx%d matcap with %zu bytes available for filter storage.",
         width, height, limit * sizeof(float));
      return allocation_error;
   }
   if (cache) {
      MatcapCacheOptions = options;
      MatcapCacheLinear = Linear;
   }
   else if (work_surface) WorkBytes = work_surface->Bytes;
   finish();
   return ERR::Okay;
}

//********************************************************************************************************************
// Reads the albedo at X from a row, or returns transparent black if X is beyond the albedo.  Without an albedo row the
// albedo is opaque white.

static inline albedo_sample read_albedo(const lit_surface &Surface, const uint8_t *Row, int X)
{
   if (not Surface.albedo) return { 1.0f, 1.0f, 1.0f, 1.0f };
   if ((not Row) or (X >= Surface.albedo_width)) return { 0, 0, 0, 0 };

   if (not Surface.albedo_lut) {
      const auto rgba = (const float *)Row + X * 4;
      return { rgba[0], rgba[1], rgba[2], rgba[3] };
   }
   const auto fmt = Surface.albedo_format;
   const uint8_t *pixel = Row + (X * 4);
   const int alpha = pixel[fmt->AlphaPos >> 3];
   if (not alpha) return { 0, 0, 0, 0 };

   int r = pixel[fmt->RedPos >> 3], g = pixel[fmt->GreenPos >> 3], b = pixel[fmt->BluePos >> 3];
   if ((Surface.albedo_premul) and (alpha < 255)) {
      r = filter_unpremultiply(r, alpha);
      g = filter_unpremultiply(g, alpha);
      b = filter_unpremultiply(b, alpha);
   }
   const float *lut = Surface.albedo_lut;
   return { lut[r], lut[g], lut[b], float(alpha) * (1.0f / 255.0f) };
}

//********************************************************************************************************************
// Toksvig's specular anti-aliasing for one row.  N is the mean of the unit normals over a pixel's 3x3 neighbourhood,
// weighted [1 2 1] x [1 2 1] / 16.  It is shorter than a unit vector where the normals vary, and Factor receives
// ft = |N| / (|N| + e (1 - |N|)), which scales the exponent e so that the highlight widens to cover the variation.
// MX, MY and MZ receive N normalised, which is the normal that the highlight is shaded with.  Shading the pixel's own
// normal with the reduced exponent would widen every glint instead of merging them, which increases sparkle.  A box
// mean was smoother than the SVG algorithm on the coarse_paper noise, so the tent keeps more of the detail.
//
// The rows above, at and below the pixel are given for each component, with one element either side of the row.
// Where the normals are all equal, as on a flat or evenly sloped surface, N is a unit vector and the factor is 1.
// Exponents is the exponent of each pixel if VARYING is true, as given by a roughness map, and otherwise a single
// value for the row.

#ifdef KOTUKU_AVX2

KOTUKU_TARGET_AVX2 static inline __m256 toksvig_sum3x3_avx2(const float *__restrict R0, const float *__restrict R1,
   const float *__restrict R2, int X, __m256 Two)
{
   const __m256 a = _mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(R0 + X - 1),
      _mm256_mul_ps(Two, _mm256_loadu_ps(R0 + X))), _mm256_loadu_ps(R0 + X + 1));
   const __m256 b = _mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(R1 + X - 1),
      _mm256_mul_ps(Two, _mm256_loadu_ps(R1 + X))), _mm256_loadu_ps(R1 + X + 1));
   const __m256 c = _mm256_add_ps(_mm256_add_ps(_mm256_loadu_ps(R2 + X - 1),
      _mm256_mul_ps(Two, _mm256_loadu_ps(R2 + X))), _mm256_loadu_ps(R2 + X + 1));
   return _mm256_add_ps(_mm256_add_ps(a, _mm256_mul_ps(Two, b)), c);
}

template <bool VARYING>
KOTUKU_TARGET_AVX2 static void row_toksvig_avx2(const float *__restrict X0, const float *__restrict X1,
   const float *__restrict X2, const float *__restrict Y0, const float *__restrict Y1, const float *__restrict Y2,
   const float *__restrict Z0, const float *__restrict Z1, const float *__restrict Z2,
   const float *__restrict Exponents, float *__restrict MX, float *__restrict MY, float *__restrict MZ,
   float *__restrict Factor, int Width)
{
   const __m256 two = _mm256_set1_ps(2.0f);
   const __m256 inv16 = _mm256_set1_ps(1.0f / 16.0f);
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m256 zero = _mm256_setzero_ps();
   const __m256 fixed_exp = VARYING ? zero : _mm256_set1_ps(Exponents[0]);

   int x = 0;
   for (; x + 8 <= Width; x += 8) {
      const __m256 exp_v = VARYING ? _mm256_loadu_ps(Exponents + x) : fixed_exp;
      const __m256 sx = toksvig_sum3x3_avx2(X0, X1, X2, x, two);
      const __m256 sy = toksvig_sum3x3_avx2(Y0, Y1, Y2, x, two);
      const __m256 sz = toksvig_sum3x3_avx2(Z0, Z1, Z2, x, two);
      const __m256 sum = _mm256_sqrt_ps(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(sx, sx), _mm256_mul_ps(sy, sy)),
         _mm256_mul_ps(sz, sz)));
      const __m256 length = _mm256_min_ps(_mm256_mul_ps(sum, inv16), one);
      const __m256 denom = _mm256_add_ps(length, _mm256_mul_ps(exp_v, _mm256_sub_ps(one, length)));
      _mm256_storeu_ps(Factor + x, _mm256_div_ps(length, denom));

      const __m256 ok = _mm256_cmp_ps(sum, zero, _CMP_GT_OQ);
      const __m256 safe_sum = _mm256_blendv_ps(one, sum, ok);
      _mm256_storeu_ps(MX + x, _mm256_blendv_ps(_mm256_loadu_ps(X1 + x), _mm256_div_ps(sx, safe_sum), ok));
      _mm256_storeu_ps(MY + x, _mm256_blendv_ps(_mm256_loadu_ps(Y1 + x), _mm256_div_ps(sy, safe_sum), ok));
      _mm256_storeu_ps(MZ + x, _mm256_blendv_ps(_mm256_loadu_ps(Z1 + x), _mm256_div_ps(sz, safe_sum), ok));
   }

   for (; x < Width; ++x) {
      const float exponent = VARYING ? Exponents[x] : Exponents[0];
      const float sx = (X0[x - 1] + 2.0f * X0[x] + X0[x + 1]) + 2.0f * (X1[x - 1] + 2.0f * X1[x] + X1[x + 1])
         + (X2[x - 1] + 2.0f * X2[x] + X2[x + 1]);
      const float sy = (Y0[x - 1] + 2.0f * Y0[x] + Y0[x + 1]) + 2.0f * (Y1[x - 1] + 2.0f * Y1[x] + Y1[x + 1])
         + (Y2[x - 1] + 2.0f * Y2[x] + Y2[x + 1]);
      const float sz = (Z0[x - 1] + 2.0f * Z0[x] + Z0[x + 1]) + 2.0f * (Z1[x - 1] + 2.0f * Z1[x] + Z1[x + 1])
         + (Z2[x - 1] + 2.0f * Z2[x] + Z2[x + 1]);
      const float sum = std::sqrt((sx * sx) + (sy * sy) + (sz * sz));
      const float length = std::min(sum / 16.0f, 1.0f);
      Factor[x] = length / (length + (exponent * (1.0f - length)));
      if (sum > 0.0f) {
         MX[x] = sx / sum;
         MY[x] = sy / sum;
         MZ[x] = sz / sum;
      }
      else {
         MX[x] = X1[x];
         MY[x] = Y1[x];
         MZ[x] = Z1[x];
      }
   }
}

#endif

template <bool VARYING>
static void row_toksvig(const float *__restrict X0, const float *__restrict X1, const float *__restrict X2,
   const float *__restrict Y0, const float *__restrict Y1, const float *__restrict Y2,
   const float *__restrict Z0, const float *__restrict Z1, const float *__restrict Z2,
   const float *__restrict Exponents, float *__restrict MX, float *__restrict MY, float *__restrict MZ,
   float *__restrict Factor, int Width)
{
#ifdef KOTUKU_AVX2
   if ((Width >= 8) and lighting_use_avx2()) {
      row_toksvig_avx2<VARYING>(X0, X1, X2, Y0, Y1, Y2, Z0, Z1, Z2, Exponents, MX, MY, MZ, Factor, Width);
      return;
   }
#endif
   for (int x=0; x < Width; ++x) {
      const float exponent = VARYING ? Exponents[x] : Exponents[0];
      const float sx = (X0[x - 1] + 2.0f * X0[x] + X0[x + 1]) + 2.0f * (X1[x - 1] + 2.0f * X1[x] + X1[x + 1])
         + (X2[x - 1] + 2.0f * X2[x] + X2[x + 1]);
      const float sy = (Y0[x - 1] + 2.0f * Y0[x] + Y0[x + 1]) + 2.0f * (Y1[x - 1] + 2.0f * Y1[x] + Y1[x + 1])
         + (Y2[x - 1] + 2.0f * Y2[x] + Y2[x + 1]);
      const float sz = (Z0[x - 1] + 2.0f * Z0[x] + Z0[x + 1]) + 2.0f * (Z1[x - 1] + 2.0f * Z1[x] + Z1[x + 1])
         + (Z2[x - 1] + 2.0f * Z2[x] + Z2[x + 1]);
      const float sum = std::sqrt((sx * sx) + (sy * sy) + (sz * sz));
      const float length = std::min(sum / 16.0f, 1.0f);
      Factor[x] = length / (length + (exponent * (1.0f - length)));
      if (sum > 0.0f) {
         MX[x] = sx / sum;
         MY[x] = sy / sum;
         MZ[x] = sz / sum;
      }
      else { // Opposing normals can cancel.  Use the centre's direction for reflection in that case.
         MX[x] = X1[x];
         MY[x] = Y1[x];
         MZ[x] = Z1[x];
      }
   }
}

//********************************************************************************************************************
// Split the available light between diffuse and specular once, after summing the lights.  The grazing limit is
// the reflection strength itself, so zero strength cannot produce a white rim.

static LIGHT_INLINE void write_standard(extLightingFX &FX, const lighting_material &Material, const point3 &Mean,
   const albedo_sample &Albedo, double Indirect, double DR, double DG, double DB, double SR, double SG, double SB,
   uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   const double strength = std::clamp(Material.Reflectivity, 0.0, 1.0);
   const double metalness = Material.Metalness;
   const double ambient = (1.0 - metalness) * Indirect;
   if (strength <= 0.0) {
      FX.write_lit(Albedo, 0, DR + FX.AmbientLight.Red * ambient, DG + FX.AmbientLight.Green * ambient,
         DB + FX.AmbientLight.Blue * ambient, 0, 0, 0, Output, R, G, B, A);
      return;
   }

   const double dielectric = FX.Fresnel > 0 ? FX.Fresnel : 0.08;
   const double q = 1.0 - std::clamp(Mean.z, 0.0, 1.0);
   const double q2 = q * q;
   const double grazing = q2 * q2 * q;
   const double glass = strength * (dielectric + (1.0 - dielectric) * grazing);

   double fr, fg, fb;
   if (metalness <= 0.0) {
      fr = fg = fb = glass;
   }
   else if (metalness >= 1.0) {
      const double scale = strength * (1.0 - grazing);
      const double bias = strength * grazing;
      fr = Albedo.r * scale + bias;
      fg = Albedo.g * scale + bias;
      fb = Albedo.b * scale + bias;
   }
   else {
      auto reflectance = [&](double Channel) {
         const double facing = strength * (dielectric + (Channel - dielectric) * metalness);
         return facing + (strength - facing) * grazing;
      };
      fr = reflectance(Albedo.r);
      fg = reflectance(Albedo.g);
      fb = reflectance(Albedo.b);
   }

   lighting_env::texel env{};
   if (FX.MatcapEnv and (not FX.LitSphere) and (Albedo.a > 0)) {
      env = FX.sample_matcap(Mean, Material.ReflectionBlur, true);
   }

   const double coverage = Indirect * Albedo.a;
   if (Albedo.a IS 1.0) {
      FX.write_lit(Albedo, 0, (DR + FX.AmbientLight.Red * ambient) * (1.0 - fr),
         (DG + FX.AmbientLight.Green * ambient) * (1.0 - fg), (DB + FX.AmbientLight.Blue * ambient) * (1.0 - fb),
         fr * (SR + env[0] * coverage), fg * (SG + env[1] * coverage), fb * (SB + env[2] * coverage),
         Output, R, G, B, A);
   }
   else {
      // Only the dielectric share can catch direct light outside the albedo's coverage.
      const double uncovered = glass * (1.0 - metalness) * (1.0 - Albedo.a);
      FX.write_lit(Albedo, 0, (DR + FX.AmbientLight.Red * ambient) * (1.0 - fr),
         (DG + FX.AmbientLight.Green * ambient) * (1.0 - fg), (DB + FX.AmbientLight.Blue * ambient) * (1.0 - fb),
         fr * (SR * Albedo.a + env[0] * coverage) + SR * uncovered,
         fg * (SG * Albedo.a + env[1] * coverage) + SG * uncovered,
         fb * (SB * Albedo.a + env[2] * coverage) + SB * uncovered, Output, R, G, B, A);
   }
}

//********************************************************************************************************************
// The combined type lit by one or more lights in the order in which they were added.  Each light has its own direction,
// spot cone, attenuation and shadows, and its diffuse and specular light are accumulated in floating point.  The terms
// of each light are those of enhanced_combined(), or of enhanced_material() if a material term is in use.  The
// reflectance does not depend on the light, so it is applied to the sum of the specular light.  Ambient light and the
// matcap are added once, and the result is composed and encoded once, so only the final output is clamped.  Cavity
// occludes the light of each light source, and Indirect, the cavity multiplied by the ambient occlusion map, occludes
// the ambient light and the matcap.  Gain scales the specular light of every light for a roughness map.  A LIGHT
// matcap replaces the diffuse light of every light, and takes the shadow of the first light, the key light.

template <bool Standard>
LIGHT_INLINE void extLightingFX::enhanced_lights(const lit_surface &Surface, const point3 &Normal, const point3 &Mean,
   double Exponent, double Gain, const albedo_sample &Albedo, int X, int Y, std::ptrdiff_t Offset, float Height,
   float Cavity, float Indirect,
   uint8_t *Output, uint8_t R, uint8_t G, uint8_t B, uint8_t A, const lighting_material &Material)
{
   const double indirect = Indirect;
   const double kd = Material.Active ? Constant * (1.0 - Material.Metalness) : Constant;
   // Standard gain follows the reduced exponent after Toksvig filtering.
   constexpr double INV_8PI = 1.0 / (8.0 * std::numbers::pi);
   const double ks = Material.SpecularConstant * (Standard ? (Exponent + 2.0) * INV_8PI : Gain);
   const bool need_spec = (not Standard) or ((ks > 0.0) and (Material.Reflectivity > 0.0));
   double dr = 0, dg = 0, db = 0, sr = 0, sg = 0, sb = 0;
   double key_nl = 1.0; // N.L of the key light, for a LIGHT matcap

   for (const auto &light : Surface.lights) {
      point3 stl, half;
      double falloff = 1.0;
      FRGB colour;

      if (light.kind IS LS::DISTANT) {
         stl = light.direction;
         half = light.half;
         colour = light.colour;
      }
      else {
         const double surface_z = double(Height) * (1.0 / 255.0) * Surface.spot_height;
         stl = point3(light.position.x - X, light.position.y - Y, light.position.z - surface_z);
         if (light.range > 0) {
            const double d2 = stl.dot(stl);
            falloff = light.attenuation(d2);
            const bool matcap_key = (LitSphere) and (&light IS Surface.lights.data());
            if ((falloff <= 0) and (not matcap_key)) continue;
            if (d2 < LIGHT_COINCIDENCE_SQUARED) stl = point3(0, 0, 1);
            else stl.normalise<Standard>();

            // The key light's direction still fades the matcap shadow outside its direct lighting range.
            if (falloff <= 0) {
               key_nl = Normal.dot(stl);
               continue;
            }
         }
         else stl.normalise<Standard>();

         half = point3::half_vector<Standard>(stl);
         colour = (light.kind IS LS::SPOT) ? light.spot_colour(stl) : light.colour;
      }

      const double occlusion = double(light.shadow ? Cavity * light.shadow[Offset] : Cavity) * falloff;
      const double nl = Normal.dot(stl);
      double diffuse;

      if (LitSphere) {
         if (&light IS Surface.lights.data()) key_nl = nl;
         diffuse = 0;
      }
      else if (Material.Active) {
         if ((not Standard) or (kd > 0.0)) {
            double diffuse_occlusion = occlusion;
            if ((light.wrap_shadows) and (nl < light.wrap_blend)) {
               const double raised = double(light.raised ? Cavity * light.raised[Offset] : Cavity) * falloff;
               const double turned = (nl <= 0) ? 1.0 : 1.0 - (nl / light.wrap_blend);
               diffuse_occlusion += turned * (raised - occlusion);
            }
            diffuse = kd * std::max(0.0, (nl + Wrap) * WrapScale) * diffuse_occlusion;
         }
         else diffuse = 0.0;
      }
      else diffuse = kd * std::max(0.0, nl) * occlusion;

      double specular = 0.0;
      if constexpr (Standard) {
         if (need_spec and (occlusion > 0.0)) {
            const double nh = Mean.dot(half);
            if (nh > 0.0) {
               const double exponent = Material.Anisotropic ? anisotropic_exponent(Mean, half, Exponent, Material) :
                  Exponent;
               specular = ks * ((nh >= 1.0) ? 1.0 : std::pow(nh, exponent)) * occlusion;
            }
            else if (Exponent <= 0.0) specular = ks * occlusion;
         }
      }
      else {
         const double exponent = Material.Anisotropic ? anisotropic_exponent(Mean, half, Exponent, Material) : Exponent;
         const double nh = std::max(0.0, Mean.dot(half));
         specular = ks * std::pow(nh, exponent) * occlusion;
      }
      dr += diffuse * colour.Red;
      dg += diffuse * colour.Green;
      db += diffuse * colour.Blue;
      sr += specular * colour.Red;
      sg += specular * colour.Green;
      sb += specular * colour.Blue;
   }

   if (Material.Active) {
      if constexpr (not Standard) apply_reflectance(Mean, Albedo, indirect, Material, sr, sg, sb);

      if (LitSphere) {
         const auto &key = Surface.lights.front();
         const auto light = sample_matcap(Normal, 0, false);
         const double shadow = key.shadow ? double(key.shadow[Offset]) : 1.0;
         const double scale = kd * indirect * lit_sphere_shadow(shadow, key_nl, key.wrap_blend);
         dr = light[0] * scale;
         dg = light[1] * scale;
         db = light[2] * scale;
      }
      else add_environment_diffuse(Normal, kd, indirect, dr, dg, db);
   }

   if constexpr (Standard) {
      write_standard(*this, Material, Mean, Albedo, indirect, dr, dg, db, sr, sg, sb, Output, R, G, B, A);
   }
   else write_lit(Albedo, indirect, dr, dg, db, sr, sg, sb, Output, R, G, B, A);
}

//********************************************************************************************************************
// Overwrites the height-derived normal where the map supplies a valid direction.

static void apply_normal_map_row(const filter_surface_view &Source, int SceneX, int SceneY, int Width,
   double Strength, bool FlipY, float *NX, float *NY, float *NZ)
{
   const int y = SceneY - Source.OriginY;
   if ((y < Source.Valid.top) or (y >= Source.Valid.bottom)) return;

   const int x = SceneX - Source.OriginX;
   const int first = std::max(0, Source.Valid.left - x);
   const int end = std::min(Width, Source.Valid.right - x);
   const auto row = Source.row(y);
   const auto format = Source.Bitmap->ColourFormat;
   const int r = format->RedPos >> 3, g = format->GreenPos >> 3, b = format->BluePos >> 3;
   const int a = format->AlphaPos >> 3;
   // For strengths above 1, divide the whole vector by Strength before normalising it.
   const float scale_xy = float(std::min(Strength, 1.0));
   const float scale_z = float(1.0 / std::max(Strength, 1.0));
   for (int i = first; i < end; ++i) {
      const auto pixel = row + std::ptrdiff_t(x + i) * 4;
      if (not pixel[a]) continue;
      const int raw_x = int(pixel[r]) - NORMAL_MAP_CENTRE;
      const int green = int(pixel[g]) - NORMAL_MAP_CENTRE;
      const int raw_y = FlipY ? -green : green;
      const int raw_z = int(pixel[b]) - NORMAL_MAP_CENTRE;
      if (not (raw_x or raw_y or raw_z)) continue;
      if ((Strength IS 0.0) or (not (raw_x or raw_y))) {
         NX[i] = NY[i] = 0.0f;
         NZ[i] = ((Strength > 0.0) and (raw_z < 0)) ? -1.0f : 1.0f;
         continue;
      }

      // A tangent normal keeps its direction at any positive strength, even if the strength rounds to zero.
      const float horizontal_scale = raw_z ? scale_xy : 1.0f;
      const float nx = float(raw_x) * horizontal_scale;
      const float ny = float(raw_y) * horizontal_scale;
      const float nz = float(raw_z) * scale_z;
      const float inv_length = 1.0f / std::sqrt((nx * nx) + (ny * ny) + (nz * nz));
      NX[i] = nx * inv_length;
      NY[i] = ny * inv_length;
      NZ[i] = nz * inv_length;
   }
}

//********************************************************************************************************************
// Reads a row of scalar map values at integer scene pixel centres, applying the map's channel, edge mode and fallback.
// Aligned NEAREST/TRANSPARENT maps hoist bounds, format and channel dispatch outside the pixel loop.

static void sample_scalar_map_row(const filter_map_view &Map, int SceneX, int SceneY, int Width, float *__restrict Dest,
   bool Clamp01)
{
   const float fallback = Map.Contract.Fallback[0];
   if (not Map.Source.Data) {
      std::fill_n(Dest, Width, fallback);
      return;
   }

   if ((Map.Contract.Interpolation != filter_interpolation::NEAREST) or (Map.Contract.Edge != FEM::TRANSPARENT)) {
      const double scene_y = double(SceneY) + 0.5;
      for (int i = 0; i < Width; ++i) {
         const float value = Map.sample(double(SceneX + i) + 0.5, scene_y)[0];
         if (not std::isfinite(value)) Dest[i] = fallback;
         else Dest[i] = Clamp01 ? std::clamp(value, 0.0f, 1.0f) : value;
      }
      return;
   }

   const auto &src = Map.Source;
   const int ly = SceneY - src.OriginY;
   if ((ly < src.Valid.top) or (ly >= src.Valid.bottom)) {
      std::fill_n(Dest, Width, fallback);
      return;
   }

   const int lx0 = SceneX - src.OriginX;
   const int first = std::clamp(src.Valid.left - lx0, 0, Width);
   const int end = std::clamp(src.Valid.right - lx0, first, Width);
   if (first > 0) std::fill_n(Dest, first, fallback);
   if (end < Width) std::fill_n(Dest + end, Width - end, fallback);
   if (first >= end) return;

   if (src.Format IS filter_surface_format::SCALAR_F32) {
      const float *__restrict row = (const float *)src.row(ly) + lx0;
      if (Clamp01) {
         for (int i = first; i < end; ++i) {
            const float value = row[i];
            Dest[i] = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
         }
      }
      else {
         for (int i = first; i < end; ++i) {
            const float value = row[i];
            Dest[i] = std::isfinite(value) ? value : fallback;
         }
      }
      return;
   }

   if (src.Format IS filter_surface_format::VECTOR_F32) {
      const float *__restrict row = (const float *)src.row(ly) + std::ptrdiff_t(lx0) * 2;
      for (int i = first; i < end; ++i) {
         const float v0 = row[std::ptrdiff_t(i) * 2], v1 = row[std::ptrdiff_t(i) * 2 + 1];
         if (std::isfinite(v0) and std::isfinite(v1)) Dest[i] = Clamp01 ? std::clamp(v0, 0.0f, 1.0f) : v0;
         else Dest[i] = fallback;
      }
      return;
   }

   if (src.Format IS filter_surface_format::RGBA_F32) {
      const float *__restrict row = (const float *)src.row(ly) + std::ptrdiff_t(lx0) * 4;
      for (int i = first; i < end; ++i) {
         const float value = Map.hdr_sample(row + std::ptrdiff_t(i) * 4)[0];
         if (not std::isfinite(value)) Dest[i] = fallback;
         else Dest[i] = Clamp01 ? std::clamp(value, 0.0f, 1.0f) : value;
      }
      return;
   }

   const uint8_t *__restrict row = src.row(ly) + std::ptrdiff_t(lx0) * 4;
   const auto &format = *src.Bitmap->ColourFormat;
   const int alpha_off = format.AlphaPos >> 3;
   const bool straight_stored = (src.Alpha IS filter_alpha::STRAIGHT) and
      ((Map.Contract.Transfer IS filter_map_transfer::STORED) or (src.Encoding != CS::SRGB));

   if (straight_stored) {
      using enum filter_map_channel;
      const auto channel = Map.Contract.XChannel;
      if (channel IS ALPHA) {
         for (int i = first; i < end; ++i) {
            Dest[i] = float(double(row[std::ptrdiff_t(i) * 4 + alpha_off]) / 255.0);
         }
         return;
      }
      if ((channel IS RED) or (channel IS GREEN) or (channel IS BLUE)) {
         const int ch_off = (channel IS RED) ? (format.RedPos >> 3) :
            (channel IS GREEN) ? (format.GreenPos >> 3) : (format.BluePos >> 3);
         if (Map.Contract.TransparentFallback) {
            for (int i = first; i < end; ++i) {
               const uint8_t *pixel = row + std::ptrdiff_t(i) * 4;
               Dest[i] = pixel[alpha_off] ? float(double(pixel[ch_off]) / 255.0) : fallback;
            }
         }
         else {
            for (int i = first; i < end; ++i) {
               Dest[i] = float(double(row[std::ptrdiff_t(i) * 4 + ch_off]) / 255.0);
            }
         }
         return;
      }
      if (channel IS LUMINANCE) {
         const int r_off = format.RedPos >> 3, g_off = format.GreenPos >> 3, b_off = format.BluePos >> 3;
         const bool trans_fb = Map.Contract.TransparentFallback;
         for (int i = first; i < end; ++i) {
            const uint8_t *pixel = row + std::ptrdiff_t(i) * 4;
            if (trans_fb and (not pixel[alpha_off])) Dest[i] = fallback;
            else {
               const float value = float(0.2126 * (double(pixel[r_off]) / 255.0) +
                  0.7152 * (double(pixel[g_off]) / 255.0) + 0.0722 * (double(pixel[b_off]) / 255.0));
               Dest[i] = Clamp01 ? std::clamp(value, 0.0f, 1.0f) : value;
            }
         }
         return;
      }
   }

   for (int i = first; i < end; ++i) {
      const float value = Map.rgba_sample(row + std::ptrdiff_t(i) * 4)[0];
      if (not std::isfinite(value)) Dest[i] = fallback;
      else Dest[i] = Clamp01 ? std::clamp(value, 0.0f, 1.0f) : value;
   }
}

//********************************************************************************************************************
// Reads a row of parameter-map values into Dest, hoisting bounds and format dispatch for aligned scalar maps.

static void sample_param_map_row(const filter_param_sampler &Param, int SceneX, int SceneY, int Width,
   double *__restrict Dest)
{
   if ((not Param.Bound) or (not Param.Map.Source.Data)) {
      std::fill_n(Dest, Width, Param.Constant);
      return;
   }

   const auto &map = Param.Map;
   const auto &src = map.Source;
   if ((map.Contract.Edge IS FEM::TRANSPARENT) and (not map.ProducerRegion) and
       (src.Format IS filter_surface_format::SCALAR_F32)) {
      const int64_t ly = int64_t(SceneY) - src.OriginY;
      const int64_t top = std::max<int64_t>(src.Valid.top, map.ParameterBounds.top);
      const int64_t bottom = std::min<int64_t>(src.Valid.bottom, map.ParameterBounds.bottom);
      if ((ly < top) or (ly >= bottom)) {
         std::fill_n(Dest, Width, Param.Constant);
         return;
      }

      const int64_t lx0 = int64_t(SceneX) - src.OriginX;
      const int64_t left = std::max<int64_t>(src.Valid.left, map.ParameterBounds.left);
      const int64_t right = std::min<int64_t>(src.Valid.right, map.ParameterBounds.right);
      const int first = int(std::clamp<int64_t>(left - lx0, 0, Width));
      const int end = int(std::clamp<int64_t>(right - lx0, first, Width));
      if (first > 0) std::fill_n(Dest, first, Param.Constant);
      if (end < Width) std::fill_n(Dest + end, Width - end, Param.Constant);
      if (first >= end) return;

      const float *__restrict row = (const float *)src.row(int(ly)) + lx0;
      const double constant = Param.Constant;
      if ((Param.Min IS 0.0) and (Param.Max IS 1.0)) {
         for (int i = first; i < end; ++i) {
            const float value = row[i];
            Dest[i] = std::isfinite(value) ? std::clamp(double(value), 0.0, 1.0) : constant;
         }
      }
      else {
         for (int i = first; i < end; ++i) {
            Dest[i] = Param.eval_unit(row[i]);
         }
      }
      return;
   }

   for (int i = 0; i < Width; ++i) Dest[i] = Param.sample_pixel(SceneX + i, SceneY);
}

//********************************************************************************************************************
// Multiplies a row of cavity terms by the ambient occlusion map, for indirect light.  The map is sampled at the centre
// of each output pixel, and its value ao is limited to 0 - 1 and applied as 1 + strength * (ao - 1).

static void occlusion_row(const lit_surface &Surface, int Y, const float *__restrict Cavity,
   float *__restrict Indirect, int Width)
{
   sample_scalar_map_row(*Surface.occlusion, Surface.scene_x, Surface.scene_y + Y, Width, Indirect, true);
   const double strength = Surface.occlusion_strength;
   for (int x=0; x < Width; ++x) {
      const double ao = double(Indirect[x]);
      Indirect[x] = Cavity[x] * float(std::max(0.0, 1.0 + (strength * (ao - 1.0))));
   }
}

//********************************************************************************************************************
// Standard material maps store normalised values in the selected channel.  A missing sample uses the scalar field.

static LIGHT_INLINE double material_sample(const filter_map_view &Map, double X, double Y)
{
   const float value = Map.sample(X + 0.5, Y + 0.5)[0];
   return std::isfinite(value) ? std::clamp(double(value), 0.0, 1.0) : Map.Contract.Fallback[0];
}

static LIGHT_INLINE double standard_exponent(double Roughness)
{
   const double r = std::max(0.045, Roughness);
   return std::clamp(2.0 / (r * r * r * r) - 2.0, 1.0, 2048.0);
}

static LIGHT_INLINE float standard_blur(double Roughness)
{
   return float(Roughness * (1.7 - 0.7 * Roughness));
}

static void standard_roughness_row(const lit_surface &Surface, int Y, float *__restrict Exponents,
   float *__restrict Blurs, int Width)
{
   sample_scalar_map_row(*Surface.roughness, Surface.scene_x, Surface.scene_y + Y, Width, Exponents, true);
   for (int x=0; x < Width; ++x) {
      const double r = double(Exponents[x]);
      Exponents[x] = float(standard_exponent(r));
      Blurs[x] = standard_blur(r);
   }
}

//********************************************************************************************************************
// Converts a row of the roughness map to specular exponents and gains.  The map is sampled at the centre of each output
// pixel, and its roughness r is limited to 0 - 1 and converted with roughness_exponent().  Reference is the Exponent
// field, at which SpecularConstant is calibrated, and the gain (n + 2) / (Reference + 2) makes the highlights of smooth
// areas brighter as they narrow.  A sample equal to the map's fallback, which is the roughness of the Exponent field,
// uses that field with a gain of exactly 1, so areas the map does not cover keep the constant highlight.

static void roughness_row(const lit_surface &Surface, int Y, double Reference, float *Exponents, float *Gains,
   int Width)
{
   const auto &map = *Surface.roughness;
   const float fallback = map.Contract.Fallback[0];
   const double inverse = 1.0 / (Reference + 2.0);
   const double scene_y = Surface.scene_y + Y + 0.5;
   for (int x=0; x < Width; ++x) {
      const float r = map.sample(Surface.scene_x + x + 0.5, scene_y)[0];
      if ((r IS fallback) or (not std::isfinite(r))) {
         Exponents[x] = float(Reference);
         Gains[x] = 1.0f;
         continue;
      }

      const double n = roughness_exponent(std::clamp(double(r), 0.0, 1.0));
      Exponents[x] = float(n);
      Gains[x] = float((n + 2.0) * inverse);
   }
}

//********************************************************************************************************************
// Renders cavity and heightfield ambient occlusion directly to opaque greyscale without computing surface normals.

template <bool Tiled>
void extLightingFX::render_export_ao(int StartY, int EndY, const lit_surface &Surface, int Width) const
{
   const int x0 = Tiled ? Surface.tile_x : 0;
   const int y0 = Tiled ? Surface.tile_y : 0;
   const int pitch = ExportAOScalar ? AOStride * int(sizeof(float)) : Target->LineWidth;
   auto dest_base = ExportAOScalar ? (uint8_t *)AOData :
      Target->Data + Target->Clip.Left * 4 + Target->Clip.Top * pitch;
   dest_base += std::ptrdiff_t(y0) * pitch + x0 * 4;

   // A visibility sample occupies four bytes as either a float or opaque grey RGBA.
   auto store = [&](uint8_t *Dest, float Value) {
      const auto vis = std::clamp(Value, 0.0f, 1.0f);
      if (ExportAOScalar) *(float *)Dest = vis;
      else {
         std::fill_n(Dest, 4, uint8_t(vis * 255.0f + 0.5f));
         Dest[Target->ColourFormat->AlphaPos >> 3] = 255;
      }
   };

   const int stride = Surface.stride;
   const int pad = (stride - Width) / 2;
   const int interior = Tiled ? Surface.interior : pad * stride + pad;
   const float floor = float(CAVITY_FLOOR);
   const float cavity = ((Features & LFX::CAVITY) != LFX::NIL) ? float(Cavity * Surface.curvature) : 0.0f;

   for (int y = StartY; y < EndY; ++y) {
      auto dptr = dest_base + std::ptrdiff_t(y) * pitch;
      const float *__restrict ao = Surface.heightfield_ao ?
         (Surface.heightfield_ao + (std::ptrdiff_t(y) * Width)) : nullptr;
      if (cavity != 0.0f) {
         const float *__restrict h = Surface.curve + std::ptrdiff_t(y) * stride + interior;
         const float *__restrict up = h - stride;
         const float *__restrict down = h + stride;
         for (int x = 0; x < Width; ++x, dptr += 4) {
            const float laplacian = ((up[x - 1] + up[x + 1] + down[x - 1] + down[x + 1])
               + 4.0f * (up[x] + down[x] + h[x - 1] + h[x + 1]) - 20.0f * h[x]) * (1.0f / 6.0f);
            float vis = std::max(floor, 1.0f - (cavity * std::max(laplacian, 0.0f)));
            if (ao) vis *= ao[x];
            store(dptr, vis);
         }
      }
      else if (ao) {
         for (int x = 0; x < Width; ++x, dptr += 4) {
            store(dptr, ao[x]);
         }
      }
      else {
         for (int x = 0; x < Width; ++x, dptr += 4) {
            store(dptr, 1.0f);
         }
      }
   }
}

//********************************************************************************************************************
// Renders rows StartY to EndY from the padded height buffer.  Delta(x, y, height) returns the surface-to-light unit
// vector and Tint(stl) returns the colour of the light arriving from that direction.  Falloff(x, y, height) returns
// the attenuation of a ranged light, or exactly 1.  With several lights, the shading of each pixel is delegated to
// enhanced_lights() and the three functions are not used.

#ifdef KOTUKU_AVX2

//********************************************************************************************************************
// Fast single-precision AVX2 power for unit-interval specular highlights: NH^Exp with NH in (0, 1) and Exp >= 0.
// Uses range-reduced log2(m) = 2u(1 + u^2/3 + u^4/5 + u^6/7) and degree-6 Taylor exp2(r) (~2e-7 relative error).

KOTUKU_TARGET_AVX2 static inline __m256 avx2_pow_unit_ps(__m256 NH, __m256 Exp)
{
   const __m256 zero = _mm256_setzero_ps();
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m256 pos = _mm256_cmp_ps(NH, zero, _CMP_GT_OQ);
   const __m256 ge_one = _mm256_cmp_ps(NH, one, _CMP_GE_OQ);
   const __m256 le_zero_exp = _mm256_cmp_ps(Exp, zero, _CMP_LE_OQ);

   // Clamp NH into (0, 1) for the polynomial; out-of-range lanes are masked back at the end.
   const __m256 safe_x = _mm256_max_ps(_mm256_min_ps(NH, one), _mm256_set1_ps(1.17549435e-38f));

   // Extract IEEE-754 exponent e and mantissa m in [1, 2), then shift m into [sqrt(0.5), sqrt(2)].
   const __m256i bits = _mm256_castps_si256(safe_x);
   const __m256i exp_i = _mm256_sub_epi32(_mm256_srli_epi32(bits, 23), _mm256_set1_epi32(127));
   __m256 e = _mm256_cvtepi32_ps(exp_i);
   const __m256i mant_bits = _mm256_or_si256(_mm256_and_si256(bits, _mm256_set1_epi32(0x007fffff)),
      _mm256_set1_epi32(0x3f800000));
   __m256 m = _mm256_castsi256_ps(mant_bits);

   const __m256 hi = _mm256_cmp_ps(m, _mm256_set1_ps(1.41421356237f), _CMP_GE_OQ);
   m = _mm256_blendv_ps(m, _mm256_mul_ps(m, _mm256_set1_ps(0.5f)), hi);
   e = _mm256_add_ps(e, _mm256_and_ps(hi, one));

   const __m256 u = _mm256_div_ps(_mm256_sub_ps(m, one), _mm256_add_ps(m, one));
   const __m256 u2 = _mm256_mul_ps(u, u);
   __m256 poly = _mm256_set1_ps(1.0f / 7.0f);
   poly = _mm256_add_ps(_mm256_mul_ps(poly, u2), _mm256_set1_ps(1.0f / 5.0f));
   poly = _mm256_add_ps(_mm256_mul_ps(poly, u2), _mm256_set1_ps(1.0f / 3.0f));
   poly = _mm256_add_ps(_mm256_mul_ps(poly, u2), one);
   const __m256 log2_m = _mm256_mul_ps(_mm256_mul_ps(u, poly), _mm256_set1_ps(2.88539008178f)); // 2 / ln(2)
   const __m256 log2_x = _mm256_add_ps(e, log2_m);

   const __m256 y = _mm256_mul_ps(Exp, log2_x);
   const __m256 underflow = _mm256_cmp_ps(y, _mm256_set1_ps(-126.0f), _CMP_LE_OQ);
   const __m256 yc = _mm256_max_ps(_mm256_min_ps(y, zero), _mm256_set1_ps(-126.0f));

   const __m256 k = _mm256_round_ps(yc, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
   const __m256 t = _mm256_mul_ps(_mm256_sub_ps(yc, k), _mm256_set1_ps(0.69314718056f));
   __m256 ep = _mm256_set1_ps(1.0f / 720.0f);
   ep = _mm256_add_ps(_mm256_mul_ps(ep, t), _mm256_set1_ps(1.0f / 120.0f));
   ep = _mm256_add_ps(_mm256_mul_ps(ep, t), _mm256_set1_ps(1.0f / 24.0f));
   ep = _mm256_add_ps(_mm256_mul_ps(ep, t), _mm256_set1_ps(1.0f / 6.0f));
   ep = _mm256_add_ps(_mm256_mul_ps(ep, t), _mm256_set1_ps(0.5f));
   ep = _mm256_add_ps(_mm256_mul_ps(ep, t), one);
   ep = _mm256_add_ps(_mm256_mul_ps(ep, t), one);

   const __m256i pow2k_bits = _mm256_slli_epi32(_mm256_add_epi32(_mm256_cvtps_epi32(k), _mm256_set1_epi32(127)), 23);
   __m256 res = _mm256_mul_ps(ep, _mm256_castsi256_ps(pow2k_bits));
   res = _mm256_andnot_ps(underflow, res);
   res = _mm256_blendv_ps(res, one, ge_one);
   res = _mm256_and_ps(res, pos);
   res = _mm256_blendv_ps(res, one, le_zero_exp);
   return res;
}

KOTUKU_TARGET_AVX2 static inline __m256 avx2_fresnel_ch(__m256 AlbedoCh, __m256 Strength, __m256 Dielectric,
   __m256 Metal, __m256 Grazing)
{
   const __m256 facing = _mm256_mul_ps(Strength,
      _mm256_add_ps(Dielectric, _mm256_mul_ps(_mm256_sub_ps(AlbedoCh, Dielectric), Metal)));
   return _mm256_add_ps(facing, _mm256_mul_ps(_mm256_sub_ps(Strength, facing), Grazing));
}

//********************************************************************************************************************
// AVX2 standard-material shading over a strip of up to 256 pixels for distant and point lights (including ranged
// point lights).  Processes eight adjacent pixels per iteration and returns the count shaded.

KOTUKU_TARGET_AVX2 static int shade_standard_strip_avx2(extLightingFX &FX, const lit_surface &Surface,
   const lighting_material &FixedMat, const float *__restrict NX, const float *__restrict NY,
   const float *__restrict NZ, const float *__restrict MX, const float *__restrict MY, const float *__restrict MZ,
   const float *__restrict H, const float *__restrict Cavity, const float *__restrict Indirect,
   const float *__restrict ExponentRow, const float *__restrict Factor, const float *__restrict MetallicBuf,
   const float *__restrict ReflBuf, const double *__restrict SpecBuf, const uint8_t *AlbedoRow,
   int X0, int Len, int TX, int TY, int Y, std::ptrdiff_t RowOff, double ReferenceExp, bool Rough, bool Toksvig,
   bool HasDiffuseDirect, uint8_t *__restrict Dptr, uint8_t R, uint8_t G, uint8_t B, uint8_t A)
{
   const int simd_len = Len & ~7;
   if (simd_len <= 0) return 0;

   const __m256 zero = _mm256_setzero_ps();
   const __m256 one = _mm256_set1_ps(1.0f);
   const __m256 two = _mm256_set1_ps(2.0f);
   const __m256 inv_8pi = _mm256_set1_ps(float(1.0 / (8.0 * std::numbers::pi)));
   const __m256 constant_v = _mm256_set1_ps(float(FX.Constant));
   const __m256 wrap_v = _mm256_set1_ps(float(FX.Wrap));
   const __m256 wrap_scale_v = _mm256_set1_ps(float(FX.WrapScale));
   const __m256 amb_r = _mm256_set1_ps(FX.AmbientLight.Red);
   const __m256 amb_g = _mm256_set1_ps(FX.AmbientLight.Green);
   const __m256 amb_b = _mm256_set1_ps(FX.AmbientLight.Blue);
   const __m256 dielectric = _mm256_set1_ps(float((FX.Fresnel > 0) ? FX.Fresnel : 0.08));
   const __m256 inv_dielectric = _mm256_sub_ps(one, dielectric);
   const __m256 fixed_metal = _mm256_set1_ps(float(FixedMat.Metalness));
   const __m256 fixed_refl = _mm256_set1_ps(float(FixedMat.Reflectivity));
   const __m256 fixed_spec = _mm256_set1_ps(float(FixedMat.SpecularConstant));
   const __m256 fixed_exp = _mm256_set1_ps(float(ReferenceExp));
   const __m256 spot_h_scale = _mm256_set1_ps(float(Surface.spot_height * (1.0 / 255.0)));
   const __m256 coinc2 = _mm256_set1_ps(float(LIGHT_COINCIDENCE_SQUARED));
   const __m256 lane_offsets = _mm256_setr_ps(0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f);
   const __m256 py_v = _mm256_set1_ps(float(TY + Y));
   const bool linear = FX.Linear;
   const __m256 scale_out = _mm256_set1_ps(linear ? 65535.0f : 255.0f);
   const __m256 half_f = _mm256_set1_ps(0.5f);
   const __m256 scale_alpha = _mm256_set1_ps(255.0f);

   for (int i = 0; i < simd_len; i += 8, Dptr += 32) {
      const int x = X0 + i;
      const __m256 nx_v = _mm256_loadu_ps(NX + x);
      const __m256 ny_v = _mm256_loadu_ps(NY + x);
      const __m256 nz_v = _mm256_loadu_ps(NZ + x);
      const __m256 mx_v = Toksvig ? _mm256_loadu_ps(MX + x) : nx_v;
      const __m256 my_v = Toksvig ? _mm256_loadu_ps(MY + x) : ny_v;
      const __m256 mz_v = Toksvig ? _mm256_loadu_ps(MZ + x) : nz_v;
      const __m256 cav_v = _mm256_loadu_ps(Cavity + x);
      const __m256 ind_v = _mm256_loadu_ps(Indirect + x);

      __m256 exp_v = Rough ? _mm256_loadu_ps(ExponentRow + x) : fixed_exp;
      if (Toksvig) exp_v = _mm256_mul_ps(exp_v, _mm256_loadu_ps(Factor + x));

      const __m256 metal_v = MetallicBuf ? _mm256_loadu_ps(MetallicBuf + i) : fixed_metal;
      const __m256 refl_v = ReflBuf ? _mm256_loadu_ps(ReflBuf + i) : fixed_refl;
      __m256 spec_c_v = fixed_spec;
      if (SpecBuf) {
         alignas(32) float tmp[8];
         for (int k = 0; k < 8; ++k) tmp[k] = float(SpecBuf[i + k]);
         spec_c_v = _mm256_load_ps(tmp);
      }

      const __m256 one_minus_metal = _mm256_sub_ps(one, metal_v);
      const __m256 kd_v = HasDiffuseDirect ? _mm256_mul_ps(constant_v, one_minus_metal) : zero;
      const __m256 spec_on = _mm256_and_ps(_mm256_cmp_ps(refl_v, zero, _CMP_GT_OQ),
         _mm256_cmp_ps(spec_c_v, zero, _CMP_GT_OQ));
      const __m256 ks_v = _mm256_and_ps(spec_on,
         _mm256_mul_ps(_mm256_mul_ps(spec_c_v, _mm256_add_ps(exp_v, two)), inv_8pi));
      const bool any_spec = _mm256_movemask_ps(spec_on) != 0;

      const __m256 px_v = _mm256_add_ps(_mm256_set1_ps(float(TX + x)), lane_offsets);
      const __m256 pz_v = _mm256_mul_ps(_mm256_loadu_ps(H + x), spot_h_scale);

      __m256 dr = zero, dg = zero, db = zero;
      __m256 sr = zero, sg = zero, sb = zero;
      const std::ptrdiff_t off = RowOff + x;

      for (const auto &light : Surface.lights) {
         __m256 stlx, stly, stlz, hx_v, hy_v, hz_v;
         __m256 falloff = one;

         if (light.kind IS LS::DISTANT) {
            stlx = _mm256_set1_ps(float(light.direction.x));
            stly = _mm256_set1_ps(float(light.direction.y));
            stlz = _mm256_set1_ps(float(light.direction.z));
            hx_v = _mm256_set1_ps(float(light.half.x));
            hy_v = _mm256_set1_ps(float(light.half.y));
            hz_v = _mm256_set1_ps(float(light.half.z));
         }
         else {
            if ((light.range > 0) and (not light.reaches)) continue;
            const __m256 dx = _mm256_sub_ps(_mm256_set1_ps(float(light.position.x)), px_v);
            const __m256 dy = _mm256_sub_ps(_mm256_set1_ps(float(light.position.y)), py_v);
            const __m256 dz = _mm256_sub_ps(_mm256_set1_ps(float(light.position.z)), pz_v);
            const __m256 d2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(dx, dx), _mm256_mul_ps(dy, dy)),
               _mm256_mul_ps(dz, dz));
            const __m256 dist = _mm256_sqrt_ps(d2);

            if (light.range > 0) {
               const __m256 range_v = _mm256_set1_ps(float(light.range));
               const __m256 in_range = _mm256_cmp_ps(dist, range_v, _CMP_LT_OQ);
               if (not _mm256_movemask_ps(in_range)) continue;

               const __m256 near_v = _mm256_set1_ps(float(light.nearest));
               const __m256 inv_span = _mm256_set1_ps(float(1.0 / (light.range - light.nearest)));
               const __m256 t = _mm256_max_ps(zero, _mm256_min_ps(one,
                  _mm256_mul_ps(_mm256_sub_ps(dist, near_v), inv_span)));
               const __m256 om_t = _mm256_sub_ps(one, t);
               const __m256 win = _mm256_mul_ps(_mm256_mul_ps(om_t, om_t),
                  _mm256_add_ps(one, _mm256_mul_ps(two, t)));
               const __m256 atten = _mm256_mul_ps(win,
                  _mm256_div_ps(_mm256_set1_ps(float(light.nearest_term)), _mm256_max_ps(d2, coinc2)));
               falloff = _mm256_and_ps(in_range, atten);
            }

            // Only ranged lights substitute +Z at coincidence.  An unlimited light keeps a zero direction.
            const __m256 far_enough = light.range > 0 ? _mm256_cmp_ps(d2, coinc2, _CMP_GE_OQ) :
               _mm256_cmp_ps(d2, zero, _CMP_GT_OQ);
            const __m256 inv_d = _mm256_div_ps(one, _mm256_blendv_ps(one, dist, far_enough));
            stlx = _mm256_and_ps(far_enough, _mm256_mul_ps(dx, inv_d));
            stly = _mm256_and_ps(far_enough, _mm256_mul_ps(dy, inv_d));
            stlz = _mm256_blendv_ps(light.range > 0 ? one : zero, _mm256_mul_ps(dz, inv_d), far_enough);

            // Match point3::half_vector() for lights directly behind the surface.
            const __m256 hzr = _mm256_add_ps(stlz, one);
            const __m256 h2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(stlx, stlx), _mm256_mul_ps(stly, stly)),
               _mm256_mul_ps(hzr, hzr));
            const __m256 h_ok = _mm256_cmp_ps(h2, _mm256_set1_ps(1.e-12f), _CMP_GE_OQ);
            const __m256 hlen = _mm256_sqrt_ps(_mm256_blendv_ps(one, h2, h_ok));
            const __m256 inv_h = _mm256_and_ps(h_ok, _mm256_div_ps(one, hlen));
            hx_v = _mm256_mul_ps(stlx, inv_h);
            hy_v = _mm256_mul_ps(stly, inv_h);
            hz_v = _mm256_mul_ps(hzr, inv_h);
         }

         __m256 occ = light.shadow ? _mm256_mul_ps(cav_v, _mm256_loadu_ps(light.shadow + off)) : cav_v;
         occ = _mm256_mul_ps(occ, falloff);

         const __m256 lr = _mm256_set1_ps(light.colour.Red);
         const __m256 lg = _mm256_set1_ps(light.colour.Green);
         const __m256 lb = _mm256_set1_ps(light.colour.Blue);

         if (HasDiffuseDirect) {
            const __m256 nl = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(nx_v, stlx), _mm256_mul_ps(ny_v, stly)),
               _mm256_mul_ps(nz_v, stlz));
            __m256 diff_occ = occ;
            if (light.wrap_shadows) {
               const __m256 wb = _mm256_set1_ps(float(light.wrap_blend));
               const __m256 need_wrap = _mm256_cmp_ps(nl, wb, _CMP_LT_OQ);
               if (_mm256_movemask_ps(need_wrap)) {
                  __m256 lifted = light.raised ? _mm256_mul_ps(cav_v, _mm256_loadu_ps(light.raised + off)) : cav_v;
                  lifted = _mm256_mul_ps(lifted, falloff);
                  const __m256 inv_wb = _mm256_set1_ps(float(1.0 / light.wrap_blend));
                  const __m256 turned = _mm256_max_ps(zero, _mm256_min_ps(one,
                     _mm256_sub_ps(one, _mm256_mul_ps(nl, inv_wb))));
                  const __m256 wrapped_occ = _mm256_add_ps(occ, _mm256_mul_ps(turned, _mm256_sub_ps(lifted, occ)));
                  diff_occ = _mm256_blendv_ps(occ, wrapped_occ, need_wrap);
               }
            }
            const __m256 lambert = _mm256_max_ps(zero, _mm256_mul_ps(_mm256_add_ps(nl, wrap_v), wrap_scale_v));
            const __m256 diff = _mm256_mul_ps(_mm256_mul_ps(kd_v, lambert), diff_occ);
            dr = _mm256_add_ps(dr, _mm256_mul_ps(diff, lr));
            dg = _mm256_add_ps(dg, _mm256_mul_ps(diff, lg));
            db = _mm256_add_ps(db, _mm256_mul_ps(diff, lb));
         }

         if (any_spec) {
            const __m256 occ_pos = _mm256_cmp_ps(occ, zero, _CMP_GT_OQ);
            if (_mm256_movemask_ps(occ_pos)) {
               const __m256 nh = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(mx_v, hx_v), _mm256_mul_ps(my_v, hy_v)),
                  _mm256_mul_ps(mz_v, hz_v));
               const __m256 pow_val = avx2_pow_unit_ps(nh, exp_v);
               const __m256 spec = _mm256_and_ps(occ_pos, _mm256_mul_ps(_mm256_mul_ps(ks_v, pow_val), occ));
               sr = _mm256_add_ps(sr, _mm256_mul_ps(spec, lr));
               sg = _mm256_add_ps(sg, _mm256_mul_ps(spec, lg));
               sb = _mm256_add_ps(sb, _mm256_mul_ps(spec, lb));
            }
         }
      }

      // Load 8 albedo samples.
      alignas(32) float ar_a[8], ag_a[8], ab_a[8], aa_a[8];
      for (int k = 0; k < 8; ++k) {
         const auto sample = read_albedo(Surface, AlbedoRow, x + k);
         ar_a[k] = sample.r;
         ag_a[k] = sample.g;
         ab_a[k] = sample.b;
         aa_a[k] = sample.a;
      }
      const __m256 ar = _mm256_load_ps(ar_a);
      const __m256 ag = _mm256_load_ps(ag_a);
      const __m256 ab = _mm256_load_ps(ab_a);
      const __m256 aa = _mm256_load_ps(aa_a);

      // Schlick Fresnel and standard energy split (write_standard + write_lit).
      const __m256 strength = _mm256_max_ps(zero, _mm256_min_ps(one, refl_v));
      const __m256 q = _mm256_sub_ps(one, _mm256_max_ps(zero, _mm256_min_ps(one, mz_v)));
      const __m256 q2 = _mm256_mul_ps(q, q);
      const __m256 grazing = _mm256_mul_ps(_mm256_mul_ps(q2, q2), q);
      const __m256 glass = _mm256_mul_ps(strength, _mm256_add_ps(dielectric, _mm256_mul_ps(inv_dielectric, grazing)));

      const __m256 fr = avx2_fresnel_ch(ar, strength, dielectric, metal_v, grazing);
      const __m256 fg = avx2_fresnel_ch(ag, strength, dielectric, metal_v, grazing);
      const __m256 fb = avx2_fresnel_ch(ab, strength, dielectric, metal_v, grazing);

      const __m256 amb_term = _mm256_mul_ps(one_minus_metal, ind_v);
      const __m256 diff_r = _mm256_mul_ps(_mm256_add_ps(dr, _mm256_mul_ps(amb_r, amb_term)), _mm256_sub_ps(one, fr));
      const __m256 diff_g = _mm256_mul_ps(_mm256_add_ps(dg, _mm256_mul_ps(amb_g, amb_term)), _mm256_sub_ps(one, fg));
      const __m256 diff_b = _mm256_mul_ps(_mm256_add_ps(db, _mm256_mul_ps(amb_b, amb_term)), _mm256_sub_ps(one, fb));

      const __m256 opaque_mask = _mm256_cmp_ps(aa, one, _CMP_EQ_OQ);
      __m256 out_r, out_g, out_b, out_a;

      if (_mm256_movemask_ps(opaque_mask) IS 0xff) {
         out_r = _mm256_add_ps(_mm256_mul_ps(ar, diff_r), _mm256_mul_ps(fr, sr));
         out_g = _mm256_add_ps(_mm256_mul_ps(ag, diff_g), _mm256_mul_ps(fg, sg));
         out_b = _mm256_add_ps(_mm256_mul_ps(ab, diff_b), _mm256_mul_ps(fb, sb));
         out_a = one;
      }
      else {
         const __m256 uncovered = _mm256_mul_ps(_mm256_mul_ps(glass, one_minus_metal), _mm256_sub_ps(one, aa));
         const __m256 spec_r = _mm256_add_ps(_mm256_mul_ps(fr, _mm256_mul_ps(sr, aa)), _mm256_mul_ps(sr, uncovered));
         const __m256 spec_g = _mm256_add_ps(_mm256_mul_ps(fg, _mm256_mul_ps(sg, aa)), _mm256_mul_ps(sg, uncovered));
         const __m256 spec_b = _mm256_add_ps(_mm256_mul_ps(fb, _mm256_mul_ps(sb, aa)), _mm256_mul_ps(sb, uncovered));
         const __m256 max_spec = _mm256_min_ps(one, _mm256_max_ps(spec_r, _mm256_max_ps(spec_g, spec_b)));
         out_a = _mm256_max_ps(aa, max_spec);
         const __m256 a_pos = _mm256_cmp_ps(out_a, zero, _CMP_GT_OQ);
         const __m256 demul = _mm256_and_ps(a_pos, _mm256_div_ps(one, _mm256_blendv_ps(one, out_a, a_pos)));
         out_r = _mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(ar, aa), diff_r), spec_r), demul);
         out_g = _mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(ag, aa), diff_g), spec_g), demul);
         out_b = _mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(ab, aa), diff_b), spec_b), demul);
         out_a = _mm256_and_ps(a_pos, out_a);
      }

      const __m256i qr = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(_mm256_max_ps(zero, _mm256_min_ps(one, out_r)),
         scale_out), half_f));
      const __m256i qg = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(_mm256_max_ps(zero, _mm256_min_ps(one, out_g)),
         scale_out), half_f));
      const __m256i qb = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(_mm256_max_ps(zero, _mm256_min_ps(one, out_b)),
         scale_out), half_f));
      const __m256i qa = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(out_a, scale_alpha), half_f));

      alignas(32) int32_t ir[8], ig[8], ib[8], ia[8];
      _mm256_store_si256((__m256i *)ir, qr);
      _mm256_store_si256((__m256i *)ig, qg);
      _mm256_store_si256((__m256i *)ib, qb);
      _mm256_store_si256((__m256i *)ia, qa);

      if (linear) {
         for (int k = 0; k < 8; ++k) {
            uint8_t *p = Dptr + (k * 4);
            p[R] = glLinearRGB.invert16(uint16_t(ir[k]));
            p[G] = glLinearRGB.invert16(uint16_t(ig[k]));
            p[B] = glLinearRGB.invert16(uint16_t(ib[k]));
            p[A] = uint8_t(ia[k]);
         }
      }
      else {
         for (int k = 0; k < 8; ++k) {
            uint8_t *p = Dptr + (k * 4);
            p[R] = uint8_t(ir[k]);
            p[G] = uint8_t(ig[k]);
            p[B] = uint8_t(ib[k]);
            p[A] = uint8_t(ia[k]);
         }
      }
   }

   return simd_len;
}

#endif

template <bool Tiled, bool Standard, class DELTA, class COLOUR, class FALLOFF>
void extLightingFX::render_enhanced(int StartY, int EndY, const lit_surface &Surface, int Width, float *Buffer,
   DELTA Delta, COLOUR Tint, FALLOFF Falloff)
{
   const uint8_t R = HDRData ? 0 : Target->ColourFormat->RedPos>>3;
   const uint8_t G = HDRData ? 1 : Target->ColourFormat->GreenPos>>3;
   const uint8_t B = HDRData ? 2 : Target->ColourFormat->BluePos>>3;
   const uint8_t A = HDRData ? 3 : Target->ColourFormat->AlphaPos>>3;
   const int bpp = HDRData ? 4 * sizeof(float) : Target->BytesPerPixel;
   const int pitch = HDRData ? HDRStride : Target->LineWidth;
   auto dest_base = HDRData ? (uint8_t *)HDRData : Target->Data + Target->Clip.Left * bpp + Target->Clip.Top * pitch;

   if constexpr (Tiled) dest_base += Surface.tile_x * bpp + Surface.tile_y * pitch;
   const int stride = Surface.stride;
   const auto &m = Surface.normal;

   // Each pixel's gradient smooths the 1D differences of its neighbours, so the differences are computed once per
   // row.  Across-row differences (dx) are kept for the three rows that the current row reads, and along-column
   // differences (dy) for the current row, including one pixel either side.

   // Only true frame edges replicate normals.  Compute the adjacent normals across interior Toksvig seams.
   const bool normal_map = Type IS LT::NORMAL;
   const bool toksvig = (not normal_map) and (Type != LT::DIFFUSE) and ((Features & LFX::SPECULAR_AA) != LFX::NIL);
   const int tx = Tiled ? Surface.tile_x : 0, ty = Tiled ? Surface.tile_y : 0;
   const int left = Tiled and toksvig and (tx > 0);
   const int right = Tiled and toksvig and (tx + Width < Surface.frame_width);
   const int centre_x = 1 + left;
   const int normal_width = Width + left + right;
   const int span = normal_width + 2;
   float *hx[3] = { Buffer, Buffer + span, Buffer + span * 2 };
   float *hy = Buffer + span * 3;
   float *dx[3] = { Buffer + span * 4, Buffer + span * 5, Buffer + span * 6 };
   float *dy = Buffer + span * 7;
   float *factor = Buffer + span * 8; // Toksvig factor for each pixel of the row
   float *mean_x = Buffer + span * 21; // Normalised mean normal for each pixel of the row
   float *mean_y = Buffer + span * 22;
   float *mean_z = Buffer + span * 23;
   float *indirect_row = Buffer + span * 24; // Cavity multiplied by ambient occlusion, if a map is read
   float *exponent_row = Buffer + span * 25; // Specular exponent for each pixel, if a roughness map is read
   float *gain_row = Buffer + span * 26;     // Specular gain for each pixel, if a roughness map is read

   // Surface normal and occlusion for each pixel, for three rows indexed by row number modulo 3.  Element 0 is the
   // pixel before the row, which replicates the first pixel, and element Width + 1 replicates the last.  Specular light
   // reads the rows above and below for the Toksvig factor; diffuse light needs the current row only.

   struct normal_row { float *x, *y, *z, *occlusion; };
   normal_row slots[3];
   for (int s=0; s < 3; ++s) {
      float *base = Buffer + span * (9 + (s * 4));
      slots[s] = { base, base + span, base + span * 2, base + span * 3 };
   }

   const bool ambient = (Type IS LT::DIFFUSE) and has_ambient();
   const int first_row = (Tiled and ty) ? -1 : 0;
   const int last_row = Surface.height - 1 + int(Tiled and (ty + Surface.height < Surface.frame_height));
   const int first = toksvig ? std::max(StartY - 1, first_row) : StartY;

   // Row points at the first pixel of an image row; Out[0] is the pixel before it.

   // Without SHARPEN, the 2nd-order difference [-1, 0, 1] and cross-axis smoothing [1, 2, 1] / 4 reproduce the
   // Sobel kernel of the SVG algorithm, including its slope gain of 2.  With the full weight of SHARPEN the smoothing
   // is [1, 6, 1] / 8, and partial weights blend the difference and the smoothing between the two.

   const float weight = Surface.sharpen;
   const bool sharpen = weight > 0.0f;
   const float centre = 2.0f + (4.0f * weight);
   const float smooth = 1.0f / (centre + 2.0f);

   auto row_dx = [span, sharpen, weight](const float *__restrict Row, float *__restrict Out) {
      if (sharpen) for (int x=0; x < span; ++x) Out[x] = central_diff(Row + x - 1, 1, weight);
      else for (int x=0; x < span; ++x) Out[x] = Row[x] - Row[x - 2];
   };
   auto row_dy = [stride, span, sharpen, weight](const float *__restrict Row, float *__restrict Out) {
      if (sharpen) for (int x=0; x < span; ++x) Out[x] = central_diff(Row + x - 1, stride, weight);
      else for (int x=0; x < span; ++x) Out[x] = Row[x + stride - 1] - Row[x - stride - 1];
   };

   const int pad = (stride - Width) / 2;
   const int interior = Tiled ? Surface.interior : pad * stride + pad;
   auto row_of = [&](const float *Base, int Y) { return Base + (Y * stride + interior - left); };

   for (int i=0; i < 2; ++i) {
      row_dx(row_of(Surface.heights, first - 1 + i), hx[i + 1]);
      if (Surface.detail) row_dx(row_of(Surface.detail, first - 1 + i), dx[i + 1]);
   }

   const float cavity = ((not normal_map) and ((Features & LFX::CAVITY) != LFX::NIL)) ?
      float(Cavity * Surface.curvature) : 0.0f;

   // Computes the normals of each row up to and including Y, in sequence.  A row shared with a neighbouring
   // chunk uses the same heights and normal map samples.

   int computed = first - 1;
   auto compute_to = [&](int Y) {
      while (computed < Y) {
         const int ry = ++computed;
         std::rotate(hx, hx + 1, hx + 3);
         row_dx(row_of(Surface.heights, ry + 1), hx[2]);
         row_dy(row_of(Surface.heights, ry), hy);
         if (Surface.detail) {
            std::rotate(dx, dx + 1, dx + 3);
            row_dx(row_of(Surface.detail, ry + 1), dx[2]);
            row_dy(row_of(Surface.detail, ry), dy);
         }

         const auto &slot = slots[(ry + (Tiled ? 3 : 0)) % 3];
         float *nx = slot.x + 1, *ny = slot.y + 1, *nz = slot.z + 1;
         row_slopes(row_of(Surface.curve, ry), stride, hx[0] + 1, hx[1] + 1, hx[2] + 1, hy + 1, m, centre, smooth,
            cavity, nx, ny, slot.occlusion + 1, normal_width);
         if (Surface.detail) row_boost(dx[0] + 1, dx[1] + 1, dx[2] + 1, dy + 1, m, centre, smooth, Detail, nx, ny,
            normal_width);
         row_normals(nx, ny, nz, normal_width);
         if (Surface.normal_map) {
            apply_normal_map_row(*Surface.normal_map, Surface.scene_x - left, Surface.scene_y + ry, normal_width,
               Surface.normal_strength, Surface.flip_normal_y, nx, ny, nz);
         }

         for (float *n : { slot.x, slot.y, slot.z }) {
            n[0] = n[1];
            n[normal_width + 1] = n[normal_width];
         }
      }
   };

   // With a roughness map, each pixel has its own exponent.  Standard lighting reuses the gain row for reflection
   // blur, since its gain follows the filtered exponent.  The lambdas capture by value: the
   // output is written through a byte pointer, which would otherwise force every captured value to be reloaded for
   // each pixel.

   const bool rough       = Surface.roughness and (not normal_map) and (Type != LT::DIFFUSE);
   const double reference = Standard ? standard_exponent(Roughness) : SpecularExponent;
   const bool mapped_blur = Standard and rough and (ReflectionBlur <= 0);
   const float exponent   = float(reference);

   // Hoist invariant standard-shading flags outside the row loop so distant lights avoid per-pixel dispatch.
   const auto &fixed_mat = *Surface.material;
   const auto bindings = Surface.material_maps;
   const bool only_spec_binding = Standard and bindings and (*bindings)[LIGHTING_PARAM_SPECULAR_CONSTANT] and
      (not (*bindings)[LIGHTING_PARAM_ANISOTROPY]) and (not (*bindings)[LIGHTING_PARAM_ANISOTROPY_ANGLE]) and
      (not (*bindings)[LIGHTING_PARAM_METALNESS]) and (not (*bindings)[LIGHTING_PARAM_REFLECTIVITY]) and
      (not (*bindings)[LIGHTING_PARAM_REFLECTION_BLUR]);
   const bool all_distant = Standard and (not Surface.lights.empty()) and
      std::ranges::all_of(Surface.lights, [](const lit_light &L) { return L.kind IS LS::DISTANT; });
   const bool all_distant_or_point = Standard and (not Surface.lights.empty()) and
      std::ranges::all_of(Surface.lights, [](const lit_light &L) {
         return (L.kind IS LS::DISTANT) or (L.kind IS LS::POINT);
      });
   const bool fast_standard = Standard and all_distant and (not LitSphere) and (not fixed_mat.Anisotropic) and
      ((not bindings) or only_spec_binding);
   const bool fast_single = fast_standard and (Surface.lights.size() IS 1);
#ifdef KOTUKU_AVX2
   const bool avx2_standard = Standard and all_distant_or_point and (not HDRData) and (bpp IS 4) and (not LitSphere) and
      (not MatcapEnv) and (not fixed_mat.Anisotropic) and ((not bindings) or only_spec_binding) and lighting_use_avx2();
#endif
   const bool has_diffuse_direct = Constant > 0.0;
   const bool has_env_diffuse = MatcapEnv and MatcapEnv->HasDiffuse and (not LitSphere);
   constexpr double INV_8PI = 1.0 / (8.0 * std::numbers::pi);

   auto pixel_exponent = [rough, toksvig, exponent_row, factor, reference](int X) {
      const double base = rough ? double(exponent_row[X]) : reference;
      return toksvig ? base * double(factor[X]) : base;
   };

   auto pixel_gain = [rough, gain_row](int X) { return rough ? double(gain_row[X]) : 1.0; };

   for (int y=StartY; y < EndY; ++y) {
      const auto &cur = slots[y % 3];
      if constexpr (Standard) {
         if (rough) standard_roughness_row(Surface, y, exponent_row, gain_row, Width);
      }
      else if (rough) roughness_row(Surface, y, SpecularExponent, exponent_row, gain_row, Width);

      if (toksvig) {
         compute_to(std::min(y + 1, last_row));
         const auto &above = slots[(std::max(y - 1, first_row) + (Tiled ? 3 : 0)) % 3];
         const auto &below = slots[std::min(y + 1, last_row) % 3];
         if (rough) {
            row_toksvig<true>(above.x + centre_x, cur.x + centre_x, below.x + centre_x,
               above.y + centre_x, cur.y + centre_x, below.y + centre_x,
               above.z + centre_x, cur.z + centre_x, below.z + centre_x,
               exponent_row, mean_x, mean_y, mean_z, factor, Width);
         }
         else {
            row_toksvig<false>(above.x + centre_x, cur.x + centre_x, below.x + centre_x,
               above.y + centre_x, cur.y + centre_x, below.y + centre_x,
               above.z + centre_x, cur.z + centre_x, below.z + centre_x,
               &exponent, mean_x, mean_y, mean_z, factor, Width);
         }
      }
      else compute_to(y);

      const float *nx = cur.x + centre_x, *ny = cur.y + centre_x, *nz = cur.z + centre_x;

      // The output row is separate from the prepared inputs and the material settings.

      uint8_t *__restrict dptr = dest_base + y * pitch;
      if (normal_map) {
         auto encode = [](float Component, float Fallback) -> uint8_t {
            return encode_normal_channel(std::isfinite(Component) ? Component : Fallback);
         };
         for (int x=0; x < Width; ++x, dptr += bpp) {
            dptr[R] = encode(nx[x], 0);
            dptr[G] = encode(ny[x], 0);
            dptr[B] = encode(nz[x], 1);
            dptr[A] = 255;
         }
         continue;
      }

      // Cavity is the occlusion from curvature alone.  Direct light is reduced by cavity and shadow.  Ambient
      // light and the matcap are reduced by cavity, the occlusion map and heightfield AO.

      const float *h = row_of(Surface.heights, y) + left;
      const float *cavity = cur.occlusion + centre_x;
      const float *indirect = cavity;
      if (Surface.occlusion) {
         occlusion_row(Surface, y, cavity, indirect_row, Width);
         indirect = indirect_row;
      }
      if (Surface.heightfield_ao) {
         const auto ao = Surface.heightfield_ao + (std::ptrdiff_t(y) * Width);
         for (int x=0; x < Width; ++x) indirect_row[x] = indirect[x] * ao[x];
         indirect = indirect_row;
      }

      const float *shadow = Surface.shadow ? Surface.shadow + (y * Width) : nullptr;
      const float *raised = Surface.raised ? Surface.raised + (y * Width) : nullptr;
      const uint8_t *albedo = ((Surface.albedo) and (y < Surface.albedo_height)) ?
         Surface.albedo + (std::ptrdiff_t(y) * Surface.albedo_stride) : nullptr;

      auto material_at = [&, fixed = *Surface.material, bindings = Surface.material_maps](int X) {
         auto material = fixed;
         const auto sx = Surface.scene_x + X, sy = Surface.scene_y + y;
         if constexpr (Standard) {
            if (Surface.metallic) material.Metalness = material_sample(*Surface.metallic, sx, sy);
            if (Surface.reflectivity) material.Reflectivity = material_sample(*Surface.reflectivity, sx, sy);
            if (mapped_blur) material.ReflectionBlur = gain_row[X];
         }
         if (not bindings) return material;
         const auto &maps = *bindings;
         if (const auto map = maps[LIGHTING_PARAM_METALNESS]) material.Metalness = map->sample_pixel(sx, sy);
         if (const auto map = maps[LIGHTING_PARAM_ANISOTROPY]) material.set_anisotropy(map->sample_pixel(sx, sy));
         if (const auto map = maps[LIGHTING_PARAM_ANISOTROPY_ANGLE]; map and material.Anisotropic) {
            material.set_brush_angle(map->sample_pixel(sx, sy));
         }
         if (const auto map = maps[LIGHTING_PARAM_SPECULAR_CONSTANT]) {
            material.SpecularConstant = map->sample_pixel(sx, sy);
         }
         if (const auto map = maps[LIGHTING_PARAM_REFLECTIVITY]) material.Reflectivity = map->sample_pixel(sx, sy);
         if (const auto map = maps[LIGHTING_PARAM_REFLECTION_BLUR]) {
            const float blur = float(map->sample_pixel(sx, sy));
            if ((not Standard) or (blur >= 0)) material.ReflectionBlur = blur;
         }
         material.Active = Surface.other_material_terms or material.Anisotropic or (material.Metalness > 0.0) or
            (material.SpecularConstant != fixed.SpecularConstant);
         return material;
      };

      if constexpr (Standard) {
#ifdef KOTUKU_AVX2
         if (avx2_standard) {
            constexpr int STRIP = 256;
            alignas(32) float metallic_buf[STRIP], refl_buf[STRIP];
            double spec_buf[STRIP];
            const bool has_metallic = Surface.metallic != nullptr;
            const bool has_refl = Surface.reflectivity != nullptr;
            const auto spec_param = only_spec_binding ? (*bindings)[LIGHTING_PARAM_SPECULAR_CONSTANT] : nullptr;
            const int scene_y = Surface.scene_y + y;
            const std::ptrdiff_t row_off = std::ptrdiff_t(y) * Width;

            for (int x0 = 0; x0 < Width; x0 += STRIP) {
               const int len = std::min(STRIP, Width - x0);
               if (has_metallic) {
                  sample_scalar_map_row(*Surface.metallic, Surface.scene_x + x0, scene_y, len, metallic_buf, true);
               }
               if (has_refl) {
                  sample_scalar_map_row(*Surface.reflectivity, Surface.scene_x + x0, scene_y, len, refl_buf, true);
               }
               if (spec_param) sample_param_map_row(*spec_param, Surface.scene_x + x0, scene_y, len, spec_buf);

               const int done = shade_standard_strip_avx2(*this, Surface, fixed_mat, nx, ny, nz, mean_x, mean_y,
                  mean_z, h, cavity, indirect, exponent_row, factor, has_metallic ? metallic_buf : nullptr,
                  has_refl ? refl_buf : nullptr, spec_param ? spec_buf : nullptr, albedo, x0, len, tx, ty, y,
                  row_off, reference, rough, toksvig, has_diffuse_direct, dptr, R, G, B, A);
               dptr += done * bpp;

               for (int i = done; i < len; ++i, dptr += bpp) {
                  const int x = x0 + i;
                  const point3 normal(nx[x], ny[x], nz[x]);
                  const auto sample = read_albedo(Surface, albedo, x);
                  const point3 mean = toksvig ? point3(mean_x[x], mean_y[x], mean_z[x]) : normal;
                  auto mat = fixed_mat;
                  if (has_metallic) mat.Metalness = double(metallic_buf[i]);
                  if (has_refl) mat.Reflectivity = double(refl_buf[i]);
                  if (mapped_blur) mat.ReflectionBlur = gain_row[x];
                  if (spec_param) mat.SpecularConstant = spec_buf[i];
                  enhanced_lights<Standard>(Surface, normal, mean, pixel_exponent(x), pixel_gain(x), sample, tx + x,
                     ty + y, row_off + x, h[x], cavity[x], indirect[x], dptr, R, G, B, A, mat);
               }
            }
            continue;
         }
#endif
         if (fast_standard) {
            constexpr int STRIP = 256;
            float metallic_buf[STRIP], refl_buf[STRIP];
            double spec_buf[STRIP];
            const bool has_metallic = Surface.metallic != nullptr;
            const bool has_refl = Surface.reflectivity != nullptr;
            const auto spec_param = only_spec_binding ? (*bindings)[LIGHTING_PARAM_SPECULAR_CONSTANT] : nullptr;
            const int scene_y = Surface.scene_y + y;
            const std::ptrdiff_t row_off = std::ptrdiff_t(y) * Width;

            if (fast_single) {
               const auto &light = Surface.lights[0];
               const point3 stl = light.direction;
               const point3 half = light.half;
               const FRGB colour = light.colour;
               const float *l_shadow = light.shadow ? light.shadow + row_off : nullptr;
               const float *l_raised = light.raised ? light.raised + row_off : nullptr;
               const bool l_wrap = light.wrap_shadows;
               const double l_wrap_blend = light.wrap_blend;
               const double wrap = Wrap, wrap_scale = WrapScale;

               for (int x0 = 0; x0 < Width; x0 += STRIP) {
                  const int len = std::min(STRIP, Width - x0);
                  if (has_metallic) {
                     sample_scalar_map_row(*Surface.metallic, Surface.scene_x + x0, scene_y, len, metallic_buf, true);
                  }
                  if (has_refl) {
                     sample_scalar_map_row(*Surface.reflectivity, Surface.scene_x + x0, scene_y, len, refl_buf, true);
                  }
                  if (spec_param) sample_param_map_row(*spec_param, Surface.scene_x + x0, scene_y, len, spec_buf);

                  for (int i = 0; i < len; ++i, dptr += bpp) {
                     const int x = x0 + i;
                     const point3 normal(nx[x], ny[x], nz[x]);
                     const auto sample = read_albedo(Surface, albedo, x);
                     const point3 mean = toksvig ? point3(mean_x[x], mean_y[x], mean_z[x]) : normal;
                     auto mat = fixed_mat;
                     if (has_metallic) mat.Metalness = double(metallic_buf[i]);
                     if (has_refl) mat.Reflectivity = double(refl_buf[i]);
                     if (mapped_blur) mat.ReflectionBlur = gain_row[x];
                     if (spec_param) mat.SpecularConstant = spec_buf[i];

                     const double cav = double(cavity[x]);
                     const double ind = double(indirect[x]);
                     const double occ = l_shadow ? cav * double(l_shadow[x]) : cav;
                     const double kd = has_diffuse_direct ? Constant * (1.0 - mat.Metalness) : 0.0;
                     double dr = 0.0, dg = 0.0, db = 0.0;
                     if (kd > 0.0) {
                        const double nl = normal.dot(stl);
                        double diff_occ = occ;
                        if (l_wrap and (nl < l_wrap_blend)) {
                           const double lifted = l_raised ? cav * double(l_raised[x]) : cav;
                           const double turned = (nl <= 0.0) ? 1.0 : 1.0 - (nl / l_wrap_blend);
                           diff_occ += turned * (lifted - occ);
                        }
                        const double diffuse = kd * std::max(0.0, (nl + wrap) * wrap_scale) * diff_occ;
                        dr = diffuse * colour.Red;
                        dg = diffuse * colour.Green;
                        db = diffuse * colour.Blue;
                        if (has_env_diffuse) add_environment_diffuse(normal, kd, ind, dr, dg, db);
                     }

                     double sr = 0.0, sg = 0.0, sb = 0.0;
                     if ((mat.Reflectivity > 0.0) and (mat.SpecularConstant > 0.0) and (occ > 0.0)) {
                        const double exp_v = pixel_exponent(x);
                        const double nh = mean.dot(half);
                        if (nh > 0.0) {
                           const double ks = mat.SpecularConstant * (exp_v + 2.0) * INV_8PI;
                           const double specular = ks * ((nh >= 1.0) ? 1.0 : std::pow(nh, exp_v)) * occ;
                           sr = specular * colour.Red;
                           sg = specular * colour.Green;
                           sb = specular * colour.Blue;
                        }
                        else if (exp_v <= 0.0) {
                           const double specular = mat.SpecularConstant * 2.0 * INV_8PI * occ;
                           sr = specular * colour.Red;
                           sg = specular * colour.Green;
                           sb = specular * colour.Blue;
                        }
                     }
                     write_standard(*this, mat, mean, sample, ind, dr, dg, db, sr, sg, sb, dptr, R, G, B, A);
                  }
               }
               continue;
            }

            const double wrap = Wrap, wrap_scale = WrapScale;
            for (int x0 = 0; x0 < Width; x0 += STRIP) {
               const int len = std::min(STRIP, Width - x0);
               if (has_metallic) {
                  sample_scalar_map_row(*Surface.metallic, Surface.scene_x + x0, scene_y, len, metallic_buf, true);
               }
               if (has_refl) {
                  sample_scalar_map_row(*Surface.reflectivity, Surface.scene_x + x0, scene_y, len, refl_buf, true);
               }
               if (spec_param) sample_param_map_row(*spec_param, Surface.scene_x + x0, scene_y, len, spec_buf);

               for (int i = 0; i < len; ++i, dptr += bpp) {
                  const int x = x0 + i;
                  const point3 normal(nx[x], ny[x], nz[x]);
                  const auto sample = read_albedo(Surface, albedo, x);
                  const point3 mean = toksvig ? point3(mean_x[x], mean_y[x], mean_z[x]) : normal;
                  auto mat = fixed_mat;
                  if (has_metallic) mat.Metalness = double(metallic_buf[i]);
                  if (has_refl) mat.Reflectivity = double(refl_buf[i]);
                  if (mapped_blur) mat.ReflectionBlur = gain_row[x];
                  if (spec_param) mat.SpecularConstant = spec_buf[i];

                  const double cav = double(cavity[x]);
                  const double ind = double(indirect[x]);
                  const double kd = has_diffuse_direct ? Constant * (1.0 - mat.Metalness) : 0.0;
                  const double exp_v = pixel_exponent(x);
                  const bool need_spec = (mat.Reflectivity > 0.0) and (mat.SpecularConstant > 0.0);
                  const double ks = need_spec ? mat.SpecularConstant * (exp_v + 2.0) * INV_8PI : 0.0;
                  const std::ptrdiff_t off = row_off + x;
                  double dr = 0.0, dg = 0.0, db = 0.0, sr = 0.0, sg = 0.0, sb = 0.0;

                  for (const auto &light : Surface.lights) {
                     const double occ = light.shadow ? cav * double(light.shadow[off]) : cav;
                     if (kd > 0.0) {
                        const double nl = normal.dot(light.direction);
                        double diff_occ = occ;
                        if (light.wrap_shadows and (nl < light.wrap_blend)) {
                           const double lifted = light.raised ? cav * double(light.raised[off]) : cav;
                           const double turned = (nl <= 0.0) ? 1.0 : 1.0 - (nl / light.wrap_blend);
                           diff_occ += turned * (lifted - occ);
                        }
                        const double diffuse = kd * std::max(0.0, (nl + wrap) * wrap_scale) * diff_occ;
                        dr += diffuse * light.colour.Red;
                        dg += diffuse * light.colour.Green;
                        db += diffuse * light.colour.Blue;
                     }
                     if (need_spec and (occ > 0.0)) {
                        const double nh = mean.dot(light.half);
                        double specular = 0.0;
                        if (nh > 0.0) specular = ks * ((nh >= 1.0) ? 1.0 : std::pow(nh, exp_v)) * occ;
                        else if (exp_v <= 0.0) specular = ks * occ;
                        sr += specular * light.colour.Red;
                        sg += specular * light.colour.Green;
                        sb += specular * light.colour.Blue;
                     }
                  }
                  if ((kd > 0.0) and has_env_diffuse) add_environment_diffuse(normal, kd, ind, dr, dg, db);
                  write_standard(*this, mat, mean, sample, ind, dr, dg, db, sr, sg, sb, dptr, R, G, B, A);
               }
            }
            continue;
         }
      }

      if (Standard or not Surface.lights.empty()) {
         for (int x=0; x < Width; ++x, dptr += bpp) {
            const point3 normal(nx[x], ny[x], nz[x]);
            const auto sample = read_albedo(Surface, albedo, x);
            const point3 mean = toksvig ? point3(mean_x[x], mean_y[x], mean_z[x]) : normal;
            enhanced_lights<Standard>(Surface, normal, mean, pixel_exponent(x), pixel_gain(x), sample, tx + x, ty + y,
               std::ptrdiff_t(y) * Width + x, h[x], cavity[x], indirect[x], dptr, R, G, B, A, material_at(x));
         }
         continue;
      }

      for (int x=0; x < Width; ++x, dptr += bpp) {
         const point3 normal(nx[x], ny[x], nz[x]);
         const double falloff = Falloff(tx + x, ty + y, h[x]); // Exactly 1 for an unlimited light
         const double occlusion = double(shadow ? cavity[x] * shadow[x] : cavity[x]) * falloff;
         point3 stl = Delta(tx + x, ty + y, h[x]);
         if (Type IS LT::DIFFUSE) {
            if (ambient) enhanced_ambient(normal, stl, Tint(stl), dptr, R, G, B, A, occlusion, indirect[x]);
            else enhanced_diffuse(normal, stl, Tint(stl), dptr, R, G, B, A, occlusion);
         }
         else if (Type IS LT::COMBINED) {
            const auto sample = read_albedo(Surface, albedo, x);
            const point3 mean = toksvig ? point3(mean_x[x], mean_y[x], mean_z[x]) : normal;
            const double exponent = pixel_exponent(x), gain = pixel_gain(x);
            const auto material = material_at(x);

            if (material.Active) {
               const double lifted = double(raised ? cavity[x] * raised[x] : cavity[x]) * falloff;
               enhanced_material(normal, mean, exponent, gain, stl, Tint(stl), sample, dptr, R, G, B, A, occlusion,
                  indirect[x], lifted, shadow ? double(shadow[x]) : 1.0, material);
            }
            else {
               enhanced_combined(normal, mean, exponent, gain, stl, Tint(stl), sample, dptr, R, G, B, A, occlusion,
                  indirect[x]);
            }
         }
         else if (toksvig) {
            enhanced_specular(point3(mean_x[x], mean_y[x], mean_z[x]), stl, Tint(stl), dptr, R, G, B, A,
               occlusion, pixel_exponent(x), pixel_gain(x));
         }
         else enhanced_specular(normal, stl, Tint(stl), dptr, R, G, B, A, occlusion, pixel_exponent(x),
            pixel_gain(x));
      }
   }
}

//********************************************************************************************************************

bool extLightingFX::boost_detail(double Sigma) const
{
   return ((Features & LFX::DETAIL) != LFX::NIL) and (Detail != 1.0) and (Sigma >= 0.5);
}

// Sigma in pixels of the blur applied to the heights before curvature is measured, or 0 if no blur is required.

double extLightingFX::cavity_sigma(double UnitSize) const
{
   if (Type IS LT::NORMAL) return 0;
   if (((Features & LFX::CAVITY) IS LFX::NIL) or (Cavity <= 0) or (UnitSize <= 1.0)) return 0;
   const double sigma = std::min(MAX_SIGMA, CAVITY_SIGMA * sqrt((UnitSize * UnitSize) - 1.0));
   return (sigma >= MIN_CAVITY_SIGMA) ? sigma : 0;
}

// Weight of the 4th-order gradient, from 0 for the SVG kernel to 1.

float extLightingFX::sharpen_weight(double UnitSize) const
{
   if ((Features & LFX::SHARPEN) IS LFX::NIL) return 0;
   return float(std::clamp((SHARPEN_NONE - UnitSize) / (SHARPEN_NONE - SHARPEN_FULL), 0.0, 1.0));
}

//********************************************************************************************************************
// Distance in pixels over which the lighting samples neighbouring pixels.  The SVG kernel is 3x3.  The enhanced
// gradient reaches 2 px into heights that are usually dequantised over 1 px, and the specular Toksvig factor averages the
// normals over a further 1 px.  The detail layer and the curvature blur add the larger of their blur radii.  Each
// addition applies only if its feature is enabled.
//
// Beyond that shared support, shadows read up to the length of the longest shadow of a distant light, limited to
// MAX_SHADOW_LENGTH, and a ranged light reads twice its range.  The nearest sample to the light normalises its
// attenuation, and any two samples within the light's sphere are no further apart than its diameter.  Heightfield
// AO reads up to its trace radius.  The longest of these distances is added to the shared support.

double extLightingFX::reach(filter_surface_format PrimaryFormat) const
{
   if (not enhanced(PrimaryFormat)) return 2;

   const double scale = Filter->Render->uniform_scale();
   const double unit_size = unit_length(kernel_unit_pixels(scale));
   const double sigma = std::min(MAX_SIGMA, DETAIL_SIGMA * unit_size);
   double blur = cavity_sigma(unit_size);
   if (boost_detail(sigma)) blur = std::max(blur, sigma);
   const int dequantise_reach = ((Features & LFX::DEQUANTISE_WIDE) != LFX::NIL) ? MAX_TERRACE : 1;
   const double result = 3 + dequantise_reach + std::ceil(blur * 3.0);
   if (Type IS LT::NORMAL) return result;

   double shadow_reach = 0, range_reach = 0;
   const bool shadows = (Features & LFX::SHADOWS) != LFX::NIL;
   const auto &active = lights();
   for (size_t i=0; i < light_count(); i++) {
      const auto &light = active[i];
      if (light.Kind IS LS::DISTANT) {
         if ((not shadows) or (not light.Shadows)) continue;
         const double elevation = light.Elevation * DEG2RAD;
         const double lowest = elevation - std::min(Penumbra * DEG2RAD, elevation * 0.5);
         if ((elevation > 0) and (elevation < 89.0 * DEG2RAD)) {
            shadow_reach = std::max(shadow_reach,
               std::ceil(std::min(MAX_SHADOW_LENGTH, std::abs(MapHeight) * scale / tan(lowest))));
         }
      }
      else if (light.Range > 0) {
         const double range = std::min(scaled_range(light.Range), std::numeric_limits<double>::max() * 0.5);
         range_reach = std::max(range_reach, std::ceil(2.0 * range));
      }
   }

   return result + std::max({ shadow_reach, range_reach, std::ceil(ao_radius()) });
}

//********************************************************************************************************************
// AO is read only by the enhanced path, where it modulates ambient light and the matcap.

double extLightingFX::ao_radius() const
{
   if ((AOStrength <= 0) or (AORadius <= 0) or (MapHeight <= 0) or (not has_indirect_light())) return 0;
   return std::min(heightfield_ao::MAX_AO_RADIUS, scaled_range(AORadius));
}

//********************************************************************************************************************
// Load a row of native heights in alpha-level units, aligned to the lighting output in scene coordinates.

static void load_lighting_height_row(const filter_surface_view &Source, float *Dest, int SceneX, int SceneY, int Width)
{
   const int y = SceneY - Source.OriginY;
   const int x = SceneX - Source.OriginX;
   std::fill_n(Dest, Width, 0.0f);
   if ((y < Source.Valid.top) or (y >= Source.Valid.bottom)) return;
   const auto row = Source.row(y);
   const int first = std::max(0, Source.Valid.left - x);
   const int end = std::min(Width, Source.Valid.right - x);
   if (Source.Format IS filter_surface_format::RGBA_F32) {
      for (int i=first; i < end; ++i) Dest[i] = 255.0f * ((const float *)row)[4 * (x + i) + 3];
   }
   else for (int i=first; i < end; ++i) Dest[i] = 255.0f * filter_height_sample<true>(row, x + i, 0);
}

//********************************************************************************************************************

template <class FOR_ROWS>
static void reconstruct_heights(const float *Raw, float *Heights, int Stride, int Rows, bool Wide, bool Legacy,
   FOR_ROWS ForRows)
{
   // Reconstruct terraces across both axes.  When legacy dequantisation is enabled, leave unresolved samples marked
   // for the local smoothing pass.

   if (Wide) {
      ForRows(Rows, [&](int Start, int End) {
         for (int y=Start; y < End; ++y) {
            float *dest = Heights + y * Stride;
            reconstruct_terraces(Raw + y * Stride, Stride, 1, [&](int X, float Value, bool Reconstructed) {
               dest[X] = Reconstructed ? Value : -1.0f; // A negative value marks an unresolved sample.
            });
         }
      });

      ForRows(Stride, [&](int Start, int End) {
         for (int x=Start; x < End; ++x) {
            reconstruct_terraces(Raw + x, Rows, Stride, [&](int Y, float Value, bool Reconstructed) {
               auto &dest = Heights[std::ptrdiff_t(Y) * Stride + x];
               if (dest < 0.0f) {
                  if (Reconstructed or (not Legacy)) dest = Value;
               }
               else if (Reconstructed) dest = (dest + Value) * 0.5f;
            });
         }
      });
   }

   if (Legacy) ForRows(Rows, [&](int Start, int End) {
      for (int py=Start; py < End; ++py) {
         const float *r0 = Raw + std::max(py - 1, 0) * Stride;
         const float *r1 = Raw + py * Stride;
         const float *r2 = Raw + std::min(py + 1, Rows - 1) * Stride;
         float *dest = Heights + py * Stride;
         auto dequantise_edge = [&](int X, int L, int R) { // Edge columns clamp their neighbours to the Buffer
            const float lo = std::min({ r0[L], r0[X], r0[R], r1[L], r1[X], r1[R], r2[L], r2[X], r2[R] });
            const float hi = std::max({ r0[L], r0[X], r0[R], r1[L], r1[X], r1[R], r2[L], r2[X], r2[R] });
            const float mean = ((r0[L] + r0[R] + r2[L] + r2[R]) + 2.0f * (r0[X] + r1[L] + r1[R] + r2[X])
               + 4.0f * r1[X]) * (1.0f / 16.0f);
            return (hi - lo <= 1.0f) ? mean : r1[X];
         };

         if ((not Wide) or (dest[0] < 0.0f)) dest[0] = dequantise_edge(0, 0, 1);

         if (Wide) dequantise_span<true>(r0, r1, r2, dest, 1, Stride - 1);
         else dequantise_span<false>(r0, r1, r2, dest, 1, Stride - 1);

         if ((not Wide) or (dest[Stride - 1] < 0.0f)) {
            dest[Stride - 1] = dequantise_edge(Stride - 1, Stride - 2, Stride - 1);
         }
      }
   });
}

//********************************************************************************************************************

template <bool Tiled>
static void shade_lighting_rows(extLightingFX &Effect, const lit_surface &Surface, const lit_light &First,
   int Start, int End, int Width, float *Buffer)
{
   const bool multiple = not Surface.lights.empty();
   const double SpotHeight = Surface.spot_height;

   // Surface positions for point and spot lights are measured from the dequantised height.

   auto surface_delta = [&First, SpotHeight](double X, double Y, float Alpha) -> point3 {
      const auto &lt = First.position;
      point3 direction(lt.x - X, lt.y - Y, lt.z - (double(Alpha) * (1.0 / 255.0) * SpotHeight));
      direction.normalise();
      return direction;
   };

   // A ranged light lights a sample that coincides with it from directly above.

   auto ranged_delta = [&First, SpotHeight](double X, double Y, float Alpha) -> point3 {
      const auto &lt = First.position;
      point3 direction(lt.x - X, lt.y - Y, lt.z - (double(Alpha) * (1.0 / 255.0) * SpotHeight));
      if (direction.dot(direction) < LIGHT_COINCIDENCE_SQUARED) return point3(0, 0, 1);
      direction.normalise();
      return direction;
   };

   auto ranged_falloff = [&First, SpotHeight](double X, double Y, float Alpha) -> double {
      const auto &lt = First.position;
      const point3 delta(lt.x - X, lt.y - Y, lt.z - (double(Alpha) * (1.0 / 255.0) * SpotHeight));
      return First.attenuation(delta.dot(delta));
   };

   // A single light is rendered with functions specialised for its kind.  Several lights are rendered by
   // enhanced_lights(), which does not use the functions.

   auto unlimited = [](double, double, float) -> double { return 1.0; };
   auto colour = [&First](const point3 &) -> const FRGB & { return First.colour; };
   auto spot_colour = [&First](const point3 &STL) { return First.spot_colour(STL); };

   if (Effect.MaterialModel IS LMM::STANDARD) {
      Effect.render_enhanced<Tiled, true>(Start, End, Surface, Width, Buffer,
         [&First](int, int, float) { return First.direction; }, colour, unlimited);
   }
   else if ((multiple) or (First.kind IS LS::DISTANT)) {
      Effect.render_enhanced<Tiled>(Start, End, Surface, Width, Buffer,
         [&First](int, int, float) { return First.direction; }, colour, unlimited);
   }
   else if (First.range > 0) {
      if (First.kind IS LS::SPOT) {
         Effect.render_enhanced<Tiled>(Start, End, Surface, Width, Buffer, ranged_delta, spot_colour, ranged_falloff);
      }
      else Effect.render_enhanced<Tiled>(Start, End, Surface, Width, Buffer, ranged_delta, colour, ranged_falloff);
   }
   else if (First.kind IS LS::SPOT) {
      Effect.render_enhanced<Tiled>(Start, End, Surface, Width, Buffer, surface_delta, spot_colour, unlimited);
   }
   else Effect.render_enhanced<Tiled>(Start, End, Surface, Width, Buffer, surface_delta, colour, unlimited);
}

//********************************************************************************************************************

ERR extLightingFX::draw_enhanced(const filter_surface_view &Source, const filter_surface_view *Albedo,
   const filter_surface_view *Normals, const filter_map_view *Occlusion, const filter_map_view *RoughnessInput,
   std::span<lit_light> Prepared, double SpotHeight, const map_height &NormalHeight, double UnitSize, int Width,
   int Height, filter_pending_inputs *Pending)
{
   const bool scalar = is_float_format(Source.Format);
   const bool wide = (not scalar) and ((Features & LFX::DEQUANTISE_WIDE) != LFX::NIL);
   const bool legacy = (not scalar) and ((Features & LFX::DEQUANTISE) != LFX::NIL);
   const bool dequantise = wide or legacy;

   // Extend the periodic halo beyond the derivative stencil to cover the detail blur and terrace reconstruction.
   const bool repeat = NormalEdge IS FEM::REPEAT;
   const double detail_sigma = std::min(MAX_SIGMA, DETAIL_SIGMA * UnitSize);
   const int halo = (boost_detail(detail_sigma) ? int(std::ceil(detail_sigma * 3.0)) : 0) +
      (wide ? MAX_TERRACE : int(legacy));
   const int pad = LIGHT_PAD + (repeat ? halo : 0);
   const int stride = Width + (pad * 2);
   const int rows = Height + (pad * 2);
   const size_t size = size_t(stride) * rows;
   const bool combined = Type IS LT::COMBINED;
   const bool standard = MaterialModel IS LMM::STANDARD;

   // The diffuse and specular output functions expect each channel of the light in the range 0 - 1, and apply the
   // intensity to the light's strength.  A spot light only scales the colour down, so limiting it here is sufficient.
   // The combined type takes the light at full intensity and clamps only byte output.  A light without a colour of its
   // own uses the effect's colour.

   const auto &records = lights();
   for (size_t i=0; i < Prepared.size(); i++) {
      const auto &record = records[i];
      auto &light = Prepared[i];
      light.colour = record.HasColour ? (Linear ? record.LinearColour : record.Colour) : LightColour;

      if (combined) {
         constexpr double channel_limit = std::numeric_limits<float>::max();
         const auto channel = [&](double Value) {
            return float(std::clamp(Value * record.Intensity, -channel_limit, channel_limit));
         };
         if ((standard or (matcap_mode() IS MTC::ENVIRONMENT)) and (not configured())) light.colour = { 0, 0, 0, 1 };
         else light.colour = { channel(light.colour.Red), channel(light.colour.Green), channel(light.colour.Blue), 1 };
         light.strength = Constant;
      }
      else {
         light.colour.Red   = std::clamp(light.colour.Red, 0.0f, 1.0f);
         light.colour.Green = std::clamp(light.colour.Green, 0.0f, 1.0f);
         light.colour.Blue  = std::clamp(light.colour.Blue, 0.0f, 1.0f);
         light.strength = Constant * record.Intensity;
      }
   }

   const lit_light no_light;
   const auto &first = Prepared.empty() ? no_light : Prepared.front();
   filter_map_view metallic, reflectivity;
   if (standard and MetallicMap.Reference) {
      if (auto error = get_filter_map(this, MetallicMap.Name, metallic, Pending); error != ERR::Okay) return error;
      metallic.Contract.XChannel = map_channel(MetallicChannel);
      metallic.Contract.Fallback[0] = float(Metalness);
   }
   if (standard and ReflectivityMap.Reference) {
      auto error = get_filter_map(this, ReflectivityMap.Name, reflectivity, Pending);
      if (error != ERR::Okay) return error;
      reflectivity.Contract.XChannel = map_channel(ReflectivityChannel);
      reflectivity.Contract.Fallback[0] = float(Reflectivity);
   }

   const bool multiple = Prepared.size() > 1;
   Strength = first.strength;
   WrapScale = 1.0 / (1.0 + Wrap);
   const bool other_material_terms = combined and (standard or (Fresnel != 0) or (Wrap != 0) or has_matcap());
   lighting_material material(combined ? Metalness : 0.0, combined ? Anisotropy : 0.0,
      AnisotropyAngle, SpecularConstant, Reflectivity, ReflectionBlur, other_material_terms);
   if (standard and (ReflectionBlur <= 0)) material.ReflectionBlur = standard_blur(Roughness);
   const bool mapped_material = combined and has_param_maps(this);
   std::array<filter_param_sampler, glLightingParams.size()> material_maps;
   std::array<const filter_param_sampler *, glLightingParams.size()> bound_material_maps{};
   if (mapped_material) {
      const std::array values {
         Anisotropy, AnisotropyAngle, Metalness, SpecularConstant, Reflectivity, ReflectionBlur
      };
      for (const auto &param : glLightingParams) {
         const auto id = param.ParamID;
         auto &map = material_maps[id];
         auto error = prepare_param_sampler(this, id, values[id], map, 1.0, 1.0, Pending);
         if (error != ERR::Okay) return error;
         // Uncovered blur samples defer to the local finish.  A covered zero explicitly asks for a sharp reflection.
         if (standard and (id IS LIGHTING_PARAM_REFLECTION_BLUR)) map.Constant = -1.0;
         if (map.Bound) bound_material_maps[id] = &map;
      }
      // An amount map can enable anisotropy even when its constant is zero.
      if (bound_material_maps[LIGHTING_PARAM_ANISOTROPY] and (not bound_material_maps[LIGHTING_PARAM_ANISOTROPY_ANGLE])
          and (not material.Anisotropic)) {
         material.set_brush_angle(AnisotropyAngle);
      }
   }

   // Ambient light in the filter's colour space, scaled by its alpha.

   AmbientLight = { 0, 0, 0, 0 };
   if (has_ambient()) {
      const auto &source = this->ambient();
      FRGB ambient = { std::max(0.0f, source.Red), std::max(0.0f, source.Green), std::max(0.0f, source.Blue), 1 };
      if (Linear) glLinearRGB.convert(ambient);
      const float level = std::min(source.Alpha, 1.0f);
      AmbientLight = { ambient.Red * level, ambient.Green * level, ambient.Blue * level, 1 };
   }

   // The albedo's channels are converted to the filter's colour space through a table.

   std::array<float, 256> albedo_lut;
   const bool hdr_albedo = Albedo and (Albedo->Format IS filter_surface_format::RGBA_F32);
   if (Albedo and (not hdr_albedo)) colour_table(albedo_lut, Albedo->Encoding IS CS::LINEAR_RGB, Linear);

   // The matcap's colour, for the combined type.

   lighting_env::rgba8_view matcap_view;
   lighting_env::env_pyramid draw_env;
   size_t environment_bytes = 0, environment_work_bytes = 0;
   auto &render = *Filter->Render;
   MatcapEnv = nullptr;
   LitSphere = false;
   const auto reset_env = kt::Defer([&]() {
      render.LiveBytes -= environment_bytes;
      MatcapEnv = nullptr;
      SceneEnvHold.reset();
   });
   const auto &origin = render.VectorClip;
   const int scene_x = origin.left + (not Target ? 0 : Target->Clip.Left);
   const int scene_y = origin.top + (not Target ? 0 : Target->Clip.Top);

   const int workers = tlFilterWorker ? 1 : filter_row_workers(Width, Height, PROCEDURAL_PIXEL_COST);
   auto pool = (workers > 1) ? filter_thread_pool() : nullptr;
   const int num_threads = pool ? std::min(workers, int(pool->get_thread_count())) : 1;
   const int chunk_size = std::max(4, Height / num_threads);
   const bool boost = boost_detail(detail_sigma);
   const double curve_sigma = cavity_sigma(UnitSize);
   const double radius = ao_radius();

   lit_surface surface = {
      .heights = nullptr, .detail = nullptr, .curve = nullptr, .shadow = nullptr, .raised = nullptr,
      .heightfield_ao = nullptr,
      .albedo = nullptr, .albedo_lut = hdr_albedo ? nullptr : albedo_lut.data(),
      .albedo_format = (Albedo and Albedo->Bitmap) ? Albedo->Bitmap->ColourFormat : nullptr,
      .albedo_stride = 0, .albedo_width = 0, .albedo_height = 0,
      .albedo_premul = false, .stride = stride, .height = Height, .normal = NormalHeight,
      .curvature = MapHeight * (1.0 / 255.0) * UnitSize * UnitSize, .sharpen = sharpen_weight(UnitSize),
      .lights = (multiple or standard) ? std::span<const lit_light>(Prepared) : std::span<const lit_light>(),
      .spot_height = SpotHeight, .width = Width, .normal_map = Normals,
      .normal_strength = NormalStrength, .flip_normal_y = NormalConvention IS NMC::Y_UP,
      // The map is skipped without indirect light to occlude.  With a strength of zero it would change nothing.
      .occlusion = Occlusion,
      .occlusion_strength = OcclusionStrength, .roughness = RoughnessInput,
      .metallic = (standard and MetallicMap.Reference) ? &metallic : nullptr,
      .reflectivity = (standard and ReflectivityMap.Reference) ? &reflectivity : nullptr,
      .scene_x = scene_x, .scene_y = scene_y,
      .material = &material, .material_maps = mapped_material ? &bound_material_maps : nullptr,
      .other_material_terms = other_material_terms
   };

   lighting_pass pass{ *this, Source, Albedo, Prepared, surface, Pending, wide, legacy, boost, detail_sigma,
      curve_sigma, radius, pad, num_threads, chunk_size };
   if (combined and has_matcap()) {
      const bool blur = (matcap_mode() != MTC::LIGHT) and ((ReflectionBlur > 0) or
         (standard and (RoughnessInput or (Roughness > 0))) or
         active_filter_param(this, LIGHTING_PARAM_REFLECTION_BLUR));

      auto error = prepare_matcap(draw_env, matcap_view, blur, environment_work_bytes,
         pass.adaptation_bytes() + pass.estimate_enhanced_scratch_bytes());

      if (error != ERR::Okay) return error;

      // Scratch-owned texels are already accounted for by get_filter_scratch().
      if ((MatcapEnv IS &MatcapCache) or SceneEnvHold) {
         // A retained pyramid can supply a sharp draw using only its base level.
         const auto &base = MatcapEnv->Levels[0];
         const size_t count = (blur or MatcapEnv->HasDiffuse) ?
            MatcapEnv->FloatCount : size_t(base.Width) * base.Height * 4;
         const size_t bytes = count * sizeof(float);

         if (bytes > MAX_FILTER_SURFACE_BYTES - render.LiveBytes) return ERR::AllocMemory;
         environment_bytes = bytes;
         render.LiveBytes += bytes;
         render.PeakLiveBytes = std::max(render.PeakLiveBytes, render.LiveBytes);
      }
   }
   LitSphere = MatcapEnv and (matcap_mode() IS MTC::LIGHT);

   if (not (has_ambient() or MatcapEnv)) surface.occlusion = nullptr;
   if (auto result = pass.dispatch(); result != ERR::Continue) return result;

   float *raw;
   if (auto error = get_filter_scratch(this, size, raw); error != ERR::Okay) return error;

   float *heights = raw;
   if (dequantise) {
      if (auto error = get_filter_scratch(this, size, heights); error != ERR::Okay) return error;
   }

   const auto bitmap = Source.Bitmap;

   // Submit each sweep as one FIFO batch.  Local-shadow tasks can wait on any peer, so their count must fit
   // the pool.  A draw inside a filter worker plans a single task and runs it on the caller.

   auto launch = [&](int Count, const auto &Function) {
      filter_rows_limited(Width, 0, Count, [&](int First, int Last) {
         for (int i = First; i < Last; ++i) Function(i);
      }, num_threads);
   };

   auto for_rows = [&](int Total, const auto &Function) {
      launch((Total + chunk_size - 1) / chunk_size, [&](int Chunk) {
         const int start = Chunk * chunk_size;
         Function(start, std::min(start + chunk_size, Total));
      });
   };

   // Only derived normal exports extend the height producer at its own edges.  A rotated or skewed producer
   // leaves empty corners in its device bounds, so resolve those taps in the producer's coordinates.

   const bool exporting = (Type IS LT::NORMAL) and (render.Plan.Terminal.get() IS this);
   auto tile = Source.Valid;
   std::optional<filter_tap_resolver> resolver;
   if (exporting) {
      const auto producer = active_filter_step(this)->Inputs.front().Producer;
      tile = filter_input_region(this, Source, producer, NormalEdge);
      if (not tile.valid()) return ERR::Okay;
      if (filter_resolves_taps(render.Transform, NormalEdge)) {
         auto domain = producer->Subregion;
         domain.shrinking(render.FilterRegion);
         if (not domain.valid()) return ERR::Okay;
         resolver = filter_region_resolver(render.Transform, domain, origin.left - Source.OriginX,
            origin.top - Source.OriginY, NormalEdge, Source.Format);
      }
   }

   for_rows(rows, [&](int Start, int End) {
      for (int py=Start; py < End; ++py) {
         float *dest = raw + py * stride;
         if (resolver) {
            const int alpha = scalar ? 0 : (bitmap->ColourFormat->AlphaPos >> 3);
            for (int px = 0; px < stride; ++px) {
               int64_t x = scene_x - Source.OriginX + px - pad, y = scene_y - Source.OriginY + py - pad;
               if (resolver->resolve(x, y, tile.left, tile.top, tile.right, tile.bottom) and
                   (x >= tile.left) and (x < tile.right) and (y >= tile.top) and (y < tile.bottom)) {
                  const auto row = Source.row(int(y));
                  dest[px] = scalar ? 255.0f * filter_height_sample<true>(row, int(x), 0) : row[x * 4 + alpha];
               }
               else dest[px] = 0;
            }
            continue;
         }
         if (exporting) {
            const int y = filter_edge_index(scene_y - Source.OriginY + py - pad, tile.top, tile.bottom, NormalEdge);
            const auto row = Source.row(y);
            const int alpha = scalar ? 0 : (bitmap->ColourFormat->AlphaPos >> 3);
            for (int px = 0; px < stride; ++px) {
               const int x = filter_edge_index(scene_x - Source.OriginX + px - pad, tile.left, tile.right, NormalEdge);
               dest[px] = scalar ? 255.0f * filter_height_sample<true>(row, x, 0) : row[x * 4 + alpha];
            }
            continue;
         }

         const int y = std::clamp(py - pad, 0, Height - 1);
         float *interior = dest + pad;

         if (scalar) load_lighting_height_row(Source, interior, scene_x, scene_y + y, Width);
         else {
            const int alpha = bitmap->ColourFormat->AlphaPos >> 3;
            const int bpp = bitmap->BytesPerPixel;
            const auto src = Source.row(bitmap->Clip.Top + y) + std::ptrdiff_t(bitmap->Clip.Left) * bpp + alpha;
            for (int x=0; x < Width; ++x) interior[x] = src[x * bpp];
         }

         std::fill_n(dest, pad, interior[0]);
         std::fill_n(interior + Width, pad, interior[Width - 1]);
      }
   });

   reconstruct_heights(raw, heights, stride, rows, wide, legacy, for_rows);

   // Detail layer for the boost.  The raw buffer is no longer needed once it has been dequantised, so it serves as the
   // blur's work space.

   float *detail = nullptr;
   float *work = dequantise ? raw : nullptr;

   if ((boost or (curve_sigma > 0)) and (not work)) {
      if (auto error = get_filter_scratch(this, size, work); error != ERR::Okay) return error;
   }

   if (boost) {
      if (auto error = get_filter_scratch(this, size, detail); error != ERR::Okay) return error;
      detail_layer(heights, detail, work, stride, rows, detail_sigma, for_rows);
   }

   // Heights for measuring curvature, blurred to the scale of the kernel unit if it covers more than a pixel.

   const float *curve = heights;
   if (curve_sigma > 0) {
      float *blurred;
      if (auto error = get_filter_scratch(this, size, blurred); error != ERR::Okay) return error;
      gaussian_blur(heights, blurred, work, stride, rows, curve_sigma, for_rows, [](int) { });
      curve = blurred;
   }

   // Shadows for distant lights, one map per light that casts them.  Heights are converted to pixels with the same
   // scale that positions the surface relative to point and spot lights.  A negative surface scale inverts the
   // surface, which is not supported.  The maps remain in scratch memory until the draw completes.
   //
   // With Wrap, faces that turn away from a light take their shadows from the light raised by the wrap angle, which
   // their own slope does not block.  The raised light is unshadowed within 1 degree of overhead.

   const bool shadows = ((Features & LFX::SHADOWS) != LFX::NIL) and (SpotHeight > 0);
   const float *surface_heights = heights + (pad * stride) + pad;
   float *ao = nullptr;
   if ((radius > 1.0) and (SpotHeight > 0) and (has_ambient() or MatcapEnv)) {
      if (auto error = get_filter_scratch(this, size_t(Width) * Height, ao); error != ERR::Okay) return error;
      const heightfield_ao::field field{ surface_heights, stride, Width, Height, ao, scene_x, scene_y };
      heightfield_ao::compute_heightfield_ao(field, SpotHeight * (1.0 / 255.0), radius, AOStrength, for_rows);
   }

   for (size_t i=0; i < Prepared.size(); i++) {
      auto &light = Prepared[i];
      const double elevation = light.elevation;
      if ((light.kind != LS::DISTANT) or (not shadows) or (not records[i].Shadows) or (elevation <= 0) or
          (elevation >= 89.0 * DEG2RAD)) continue;

      float *shadow;
      if (auto error = get_filter_scratch(this, size_t(Width) * Height, shadow); error != ERR::Okay) return error;
      auto error = cast_shadows(this, surface_heights, stride, Width, Height, shadow, light.direction, elevation,
         SpotHeight * (1.0 / 255.0), num_threads, launch);
      if (error != ERR::Okay) return error;
      light.shadow = shadow;
      light.wrap_blend = sin(std::min(Penumbra * DEG2RAD, elevation * 0.5));

      // A LIGHT matcap replaces the diffuse light that Wrap would extend, so it needs no raised shadows.

      light.wrap_shadows = combined and (Wrap > 0) and (not LitSphere);
      if (light.wrap_shadows) {
         const double lifted = elevation + asin(Wrap);
         if (lifted < 89.0 * DEG2RAD) {
            float *raised;
            if (auto error = get_filter_scratch(this, size_t(Width) * Height, raised); error != ERR::Okay) return error;

            auto error = cast_shadows(this, surface_heights, stride, Width, Height, raised, light.direction, lifted,
               SpotHeight * (1.0 / 255.0), num_threads, launch);
            if (error != ERR::Okay) return error;
            light.raised = raised;
         }
      }
   }

   // Shadows for point and spot lights.  The light's height is converted to alpha levels.  The penumbra's light
   // heights are chosen at the centre of the filter region, at height 0, so that they do not depend on the clip.
   // Lights at the same position share their maps.

   const bool local_shadows = ((Features & LFX::LOCAL_SHADOWS) != LFX::NIL) and (SpotHeight > 0);
   if (local_shadows) {
      const auto &render = *Filter->Render;
      double anchor_x = (render.FilterRegion.left + render.FilterRegion.right) * 0.5;
      double anchor_y = (render.FilterRegion.top + render.FilterRegion.bottom) * 0.5;
      render.Transform.transform(&anchor_x, &anchor_y);
      if (Target) {
         anchor_x -= Target->Clip.Left;
         anchor_y -= Target->Clip.Top;
      }
      const double to_levels = 255.0 / SpotHeight;

      // Sweeps one map for Source, which is in client units on the vertical axis

      auto sweep = [&](local_shadows::light Source, float *&Map) -> ERR {
         for (auto &z : Source.z) z = float(z * to_levels);
         if (auto error = get_filter_scratch(this, size_t(Width) * Height, Map); error != ERR::Okay) return error;
         const local_shadows::field field { surface_heights, stride, Width, Height, Map };
         if (not local_shadows::sweep_parallel(field, Source, num_threads, launch)) {
            return ERR::AllocMemory;
         }
         return ERR::Okay;
      };

      for (size_t i=0; i < Prepared.size(); i++) {
         auto &light = Prepared[i];
         if ((light.kind IS LS::DISTANT) or (not records[i].Shadows)) continue;

         bool shared = false;
         for (size_t j=0; j < i; j++) {
            const auto &other = Prepared[j];
            if ((other.kind != LS::DISTANT) and (other.shadow) and (other.position.x IS light.position.x) and
                (other.position.y IS light.position.y) and (other.position.z IS light.position.z)) {
               light.shadow = other.shadow;
               light.raised = other.raised;
               light.wrap_shadows = other.wrap_shadows;
               light.wrap_blend = other.wrap_blend;
               shared = true;
               break;
            }
         }
         if (shared) continue;

         const auto &lt = light.position;
         if (not local_shadows::valid_projection(lt.x, lt.y)) return ERR::OutOfRange;
         const double penumbra = Penumbra * DEG2RAD;
         float *shadow;
         if (auto error = sweep(local_shadows::penumbra_light(lt.x, lt.y, lt.z, anchor_x, anchor_y, 0, penumbra),
            shadow); error != ERR::Okay) return error;
         light.shadow = shadow;

         // As for distant lights, with the elevation seen at the anchor

         const double elevation = local_shadows::anchor_elevation(lt.x, lt.y, lt.z, anchor_x, anchor_y, 0);
         if (elevation > 0) light.wrap_blend = sin(std::min(penumbra, elevation * 0.5));
         light.wrap_shadows = combined and (Wrap > 0) and (elevation > 0) and (not LitSphere);
         if (light.wrap_shadows) {
            const double lift = asin(Wrap);
            if (elevation + lift < 89.0 * DEG2RAD) {
               float *raised;
               if (auto error = sweep(local_shadows::penumbra_light(lt.x, lt.y, lt.z, anchor_x, anchor_y, 0,
                  penumbra, lift), raised); error != ERR::Okay) return error;
               light.raised = raised;
            }
         }
      }
   }

   WrapShadows = first.wrap_shadows;
   WrapBlend = first.wrap_blend;

   // The nearest sample to each ranged light normalises its attenuation.  It is found among the samples of the
   // surface, excluding the padding, within the light's range.  Rows are reduced in chunks and the chunk minima are
   // combined, so the result does not depend on the order in which the chunks complete.

   std::vector<double> minima;
   for (auto &light : Prepared) {
      if ((light.kind IS LS::DISTANT) or (not (light.range > 0))) continue;

      const auto &lt = light.position;
      const double range = light.range;
      const int x0 = int(std::clamp(std::floor(lt.x - range), 0.0, double(Width)));
      const int x1 = int(std::clamp(std::ceil(lt.x + range) + 1.0, 0.0, double(Width)));
      const int y0 = int(std::clamp(std::floor(lt.y - range), 0.0, double(Height)));
      const int y1 = int(std::clamp(std::ceil(lt.y + range) + 1.0, 0.0, double(Height)));
      double nearest = std::numeric_limits<double>::infinity();

      if ((x0 < x1) and (y0 < y1)) {
         minima.assign((Height + chunk_size - 1) / chunk_size, std::numeric_limits<double>::infinity());
         for_rows(Height, [&](int Start, int End) {
            double result = std::numeric_limits<double>::infinity();
            for (int y=std::max(Start, y0); y < std::min(End, y1); ++y) {
               const float *h = heights + ((y + pad) * stride) + pad;
               const double dy = lt.y - y;
               for (int x=x0; x < x1; ++x) {
                  const double dx = lt.x - x;
                  const double dz = lt.z - (double(h[x]) * (1.0 / 255.0) * SpotHeight);
                  result = std::min(result, (dx * dx) + (dy * dy) + (dz * dz));
               }
            }
            minima[Start / chunk_size] = result;
         });
         for (double value : minima) nearest = std::min(nearest, value);
      }

      light.nearest = sqrt(nearest);
      light.reaches = light.nearest < range;
      light.nearest_term = std::max(nearest, LIGHT_COINCIDENCE_SQUARED);
   }

   surface.heights = heights;
   surface.detail = detail;
   surface.curve = curve;
   surface.shadow = first.shadow;
   surface.raised = first.raised;
   surface.heightfield_ao = ao;

   if (Albedo) { // The albedo is aligned with the height input, as for the other dual-input effects
      const auto &clip = Albedo->Valid;
      surface.albedo = Albedo->row(clip.top) + clip.left * filter_pixel_bytes(Albedo->Format);
      surface.albedo_stride = Albedo->Stride;
      surface.albedo_width  = clip.width();
      surface.albedo_height = clip.height();
      surface.albedo_premul = Albedo->Alpha IS filter_alpha::PREMULTIPLIED;
   }

   if (ExportAO) {
      for_rows(Height, [&](int Start, int End) { render_export_ao(Start, End, surface, Width); });
      return ERR::Okay;
   }

   const size_t chunk_floats = size_t(Width + 2) * LIGHT_ROW_BUFFERS;
   const size_t chunks = (Height + chunk_size - 1) / chunk_size;
   float *row_buffers;

   if (auto error = get_filter_scratch(this, chunks * chunk_floats, row_buffers); error != ERR::Okay) return error;

   for_rows(Height, [&](int Start, int End) {
      auto buffer = row_buffers + (Start / chunk_size) * chunk_floats;
      shade_lighting_rows<false>(*this, surface, first, Start, End, Width, buffer);
   });

   // The convolution buffer is idle while shading.  Include it alongside shading scratch when retaining slots
   // for the next rebuild, without charging it against the live working set for the whole lighting step.
   if (environment_work_bytes) {
      render.ScratchRetentionBytes = std::max(render.ScratchRetentionBytes, render.LiveBytes + environment_work_bytes);
   }
   return ERR::Okay;
}

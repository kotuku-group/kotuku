/*********************************************************************************************************************

-CLASS-
ScatterFX: Distributes copies of image motifs across an area with controlled random variation.

ScatterFX is a source effect that places copies of one or more pre-rendered motifs across its primitive subregion.
Each copy, or particle, can vary in motif choice, position, size, rotation, aspect ratio and opacity, and can be
tinted.  Use it for aggregate, terrazzo, foliage, flakes, confetti, debris, scratches and worn-surface overlays that
cannot be produced cleanly by continuous noise or regular tiling.

Motifs are declared in #Particles.  Each entry names an earlier effect in the same filter, such as @SourceFX,
@ImageFX or @FloodFX, or a standard source such as `SourceGraphic`, optionally cropped to a rectangle.  The motif is
read from the rendered result of that source, so every particle of an entry shares the same image.  Entries are
selected at random in proportion to their weights.

Particles are placed on a lattice of cells of #CellWidth by #CellHeight, anchored at #OriginX and #OriginY.  Each
cell receives #Density candidates on average, each displaced at random within its cell by up to #Jitter.  The
longest side of each particle is #Size, varied by #SizeJitter, and the motif's aspect ratio is preserved unless
#AspectJitter is set.  #Rotation and #RotationJitter turn each particle about its centre, and #FlipX and #FlipY
mirror a random share of the particles so that asymmetric motifs appear in both orientations.  #Opacity, #Tint and
#TintAmount control each particle's appearance, and #HueJitter, #ChromaJitter and #LightJitter vary each particle's
colour in the OKLCH colour space, so that a single motif can yield natural variation in foliage, minerals and
confetti.  #Spacing controls overlap within each layer.  Overlapping particles are stacked in a random order that
is fixed by #Seed.

#Density, #Size, #Rotation, #Opacity, #TintAmount, #HueJitter, #ChromaJitter, #LightJitter, #SizeJitter,
#RotationJitter and #AspectJitter accept parameter maps through @FilterEffect.SetKey().  For example,
`fx.acSetKey('Density', 'noise 0 3')` binds the particle density.  Each map is sampled at a
particle's centre, before the particle's random variation is applied, so a particle is never cut by a change in the
map.  Percentages in a mapped size refer to the normalised diagonal of the filter region, as for #Size.

Particles are drawn over #BkgdFilter, which can be an earlier effect or a standard source, or over the solid
#BkgdColour, which is transparent by default.

Set #OutputMode to `HEIGHT` to produce a floating-point height map instead of a colour image, so that scattered
aggregate, pebbles and flakes can be lit directly by @LightingFX.  Each particle contributes the alpha of its motif as
its height, and overlapping particles stack.  See #OutputMode.

Particle placement and overlap decisions are deterministic, so clipped, partial and full redraws produce identical
pixels.

Lengths are in primitive units.  Percentages in #CellWidth and #OriginX refer to the width of the filter region, and
percentages in #CellHeight and #OriginY refer to its height.  Percentages in #Size refer to the normalised diagonal of
the filter region (`sqrt((width^2 + height^2) / 2)`).  The particle sources do not contribute to the default
primitive subregion, which is the filter region unless X, Y, Width and Height are set.

In SVG, the effect is declared with the `xvg:feScatter` element, its motifs with `xvg:particle` children and its
parameter maps with `xvg:param` children.  See #XMLDef and the @SVG class for the attributes.

Rendering cost grows with the number of particles and the area each one covers.  Draw fails with `ERR::OutOfRange`
if more than one million cells or 250,000 drawn particles would be processed.  With #Spacing, each layer may use
up to one million candidate footprints.

-END-

*********************************************************************************************************************/

#include "scatter_pattern.h"

// Parameters that can be mapped.  Each is sampled once at a particle's centre, before its random variation.

enum scatter_param : uint16_t {
   SCATTER_PARAM_DENSITY,
   SCATTER_PARAM_SIZE,
   SCATTER_PARAM_ROTATION,
   SCATTER_PARAM_OPACITY,
   SCATTER_PARAM_TINT_AMOUNT,
   SCATTER_PARAM_HUE_JITTER,
   SCATTER_PARAM_CHROMA_JITTER,
   SCATTER_PARAM_LIGHT_JITTER, SCATTER_PARAM_SIZE_JITTER, SCATTER_PARAM_ROTATION_JITTER, SCATTER_PARAM_ASPECT_JITTER
};

static constexpr std::array glScatterParams {
   filter_param_desc { "Density", "density", SCATTER_PARAM_DENSITY,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, SCATTER_MAX_DENSITY, FEM::CLAMP },
   filter_param_desc { "Size", "size", SCATTER_PARAM_SIZE,
      filter_param_kind::UNIT, filter_param_cadence::POINT, 0.0, std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "Rotation", "rotation", SCATTER_PARAM_ROTATION,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, -std::numeric_limits<double>::infinity(),
      std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "Opacity", "opacity", SCATTER_PARAM_OPACITY,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0, FEM::CLAMP },
   filter_param_desc { "TintAmount", "tintAmount", SCATTER_PARAM_TINT_AMOUNT,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0, FEM::CLAMP },
   filter_param_desc { "HueJitter", "hueJitter", SCATTER_PARAM_HUE_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, SCATTER_MAX_HUE_JITTER, FEM::CLAMP },
   filter_param_desc { "ChromaJitter", "chromaJitter", SCATTER_PARAM_CHROMA_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, SCATTER_MAX_CHROMA_JITTER, FEM::CLAMP },
   filter_param_desc { "LightJitter", "lightJitter", SCATTER_PARAM_LIGHT_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, SCATTER_MAX_LIGHT_JITTER, FEM::CLAMP },
   filter_param_desc { "SizeJitter", "sizeJitter", SCATTER_PARAM_SIZE_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, 1.0, FEM::CLAMP },
   filter_param_desc { "RotationJitter", "rotationJitter", SCATTER_PARAM_ROTATION_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0,
      std::numeric_limits<double>::infinity(), FEM::CLAMP },
   filter_param_desc { "AspectJitter", "aspectJitter", SCATTER_PARAM_ASPECT_JITTER,
      filter_param_kind::DOUBLE, filter_param_cadence::POINT, 0.0, SCATTER_MAX_ASPECT, FEM::CLAMP }
};

static ERR bind_scatter_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph);

class extScatterFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SCATTERFX;
   static constexpr CSTRING CLASS_NAME = "ScatterFX";
   using create = kt::Create<extScatterFX>;

   // Exported fields are declared first, in the order of the field table, so that their concrete offsets match it.
   // Eight-byte aligned fields precede four-byte aligned fields to avoid padding between them.
   int64_t Seed = 0;
   Unit CellWidth = Unit(0.125, FD_SCALED);
   Unit CellHeight = Unit(0.125, FD_SCALED);
   Unit OriginX = Unit(0.0);
   Unit OriginY = Unit(0.0);
   Unit Size = Unit(0.1, FD_SCALED);
   double Density = 1.0;
   double Jitter = 1.0;
   double SizeJitter = 0.25;
   double Rotation = 0.0;
   double RotationJitter = 180.0;
   double AspectJitter = 0.0;
   double Opacity = 1.0;
   double TintAmount = 0.0;
   double HueJitter = 0.0;
   double ChromaJitter = 0.0;
   double LightJitter = 0.0;
   double FlipX = 0.0;
   double FlipY = 0.0;
   double LayerScale = 0.5;
   double LayerOpacity = 0.5;
   double Spacing = 0.0;
   FRGB BkgdColour = { 0.0f, 0.0f, 0.0f, 0.0f };
   FRGB Tint = { 1.0f, 1.0f, 1.0f, 1.0f };
   OP BlendMode = OP::OVER;
   VSM ResampleMethod = VSM::BILINEAR;
   int Layers = 1;
   int PeriodX = 0;
   int PeriodY = 0;
   FOM OutputMode = FOM::IMAGE;

   std::vector<ScatterParticle> Particles;
   std::vector<objFilterEffect *> Producers; // Resolved EffectID of each REFERENCE entry, otherwise null

   std::array<filter_named_input, 1> MapInputs = {{
      { "Background", { .ContributesRegion = false, .Optional = true, .ValidateProducerFormat = true },
         "background" }
   }};
   filter_named_input &BackgroundInput = MapInputs[0];
   filter_effect_extension Extension = {
      .Inputs = MapInputs,
      .Params = glScatterParams,
      .BindXML = bind_scatter_xml
   };

   extScatterFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::NONE;
      FilterExtension = &Extension;
   }
};

// The input contract of a particle source.  Referenced producers are read in full, wherever the particle is drawn.

static constexpr filter_input_contract glScatterParticleContract = {
   .Kind = filter_input_kind::IMAGE, .ContributesRegion = false, .Optional = true, .WholeProducer = true
};

// Returns true if a Particles entry takes part in drawing.

static bool scatter_particle_active(const ScatterParticle &Particle)
{
   return (Particle.SourceType != VSF::NONE) and (Particle.Weight > 0);
}

//********************************************************************************************************************
// An RGBA8 input in straight alpha, with a table that decodes its colour bytes to the working colour space.

struct scatter_image {
   filter_surface_view View = {};
   std::array<float, 256> ToWorking = {};
   uint8_t R = 0, G = 0, B = 0, A = 0;
};

static ERR scatter_prepare_image(extScatterFX *Self, const filter_surface_view &Raw, bool WorkingLinear,
   scatter_image &Image)
{
   if ((not Raw.Bitmap) or (Raw.Bitmap->BytesPerPixel != 4)) return ERR::InvalidState;

   filter_surface_view view;
   if (auto error = working_input(Self, Raw, Raw.Encoding, filter_alpha::STRAIGHT, view); error != ERR::Okay) {
      return error;
   }
   view.Valid.shrinking(Raw.Valid);

   const auto format = view.Bitmap->ColourFormat;
   Image.View = view;
   Image.R = format->RedPos >> 3;
   Image.G = format->GreenPos >> 3;
   Image.B = format->BluePos >> 3;
   Image.A = format->AlphaPos >> 3;

   const bool source_linear = view.Encoding IS CS::LINEAR_RGB;
   for (int i = 0; i < 256; i++) {
      const double v = double(i) / 255.0;
      double value;
      if (WorkingLinear) value = source_linear ? v : filter_srgb_to_linear(v);
      else value = source_linear ? filter_linear_to_srgb(v) : v;
      Image.ToWorking[i] = float(value);
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// A mipmap level of a motif, in premultiplied float RGBA of the working colour space.  Level 0 is not stored: it is
// read directly from the motif's source.

struct scatter_mip {
   const float *Data = nullptr;
   int Width = 0, Height = 0;
};

// A prepared motif.  UVToSample maps the motif's unit square to sample indices of its source, in which pixel centres
// are integers.  For a rotated or skewed client the source rectangle is not aligned with the bitmap, so taps outside
// it are clamped into it by the Resolver.  Otherwise the Sampler is limited to the pixels of the rectangle.

struct scatter_motif {
   scatter_image Image;
   filter_rgba_sampler Sampler = {};
   std::optional<filter_tap_resolver> Resolver;
   agg::trans_affine UVToSample;
   scatter_extent Extent = { 0, 0 }; // Source rectangle dimensions in primitive units
   std::vector<scatter_mip> Mips;    // Dimensions of every level; data for levels 1+ once built
   bool NeedsMips = false;           // True if a particle samples a level above 0
   bool HasPixels = false;

   bool has_alpha() const {
      for (int y = Sampler.Top; y < Sampler.Bottom; y++) {
         const auto row = Image.View.row(y);
         for (int x = Sampler.Left; x < Sampler.Right; x++) {
            if (row[std::ptrdiff_t(x) * 4 + Image.A] and ((not Resolver) or Resolver->inside(x, y))) return true;
         }
      }
      return false;
   }

   // Reads the motif at a sample index as straight-alpha bytes.

   void read(uint8_t *Bytes, double X, double Y, bool Nearest) const {
      if (Resolver) Sampler.sample(Bytes, X, Y, *Resolver, Nearest, Image.A);
      else if (Nearest) Sampler.sample<filter_interpolation::NEAREST, FEM::CLAMP>(Bytes, X, Y, FEM::CLAMP, Image.A);
      else Sampler.sample<filter_interpolation::BILINEAR, FEM::CLAMP>(Bytes, X, Y, FEM::CLAMP, Image.A);
   }

   // Reads the motif at a sample index as premultiplied working-space RGBA.

   void read(float *Output, double X, double Y, bool Nearest) const {
      uint8_t bytes[4];
      read(bytes, X, Y, Nearest);
      const float alpha = float(bytes[Image.A]) * (1.0f / 255.0f);
      Output[0] = Image.ToWorking[bytes[Image.R]] * alpha;
      Output[1] = Image.ToWorking[bytes[Image.G]] * alpha;
      Output[2] = Image.ToWorking[bytes[Image.B]] * alpha;
      Output[3] = alpha;
   }
};

// A particle prepared for rasterisation.  Coordinates are local pixel coordinates of the processing bitmap.

struct scatter_instance {
   agg::trans_affine ToUV;     // Local pixel coordinates to the unmirrored unit square for coverage
   agg::trans_affine ToSample; // Local pixel coordinates to sample indices of the motif
   double FootprintU, FootprintV; // Width of one pixel in UV units, for edge anti-aliasing
   float Opacity;
   scatter_colour_shift Shift; // OKLCH variation, if Colour is true
   float TintR, TintG, TintB;  // Multipliers in the working colour space
   float MipMix;               // Weight of MipUpper relative to MipLower
   int Left, Top, Right, Bottom; // Half-open pixel bounds, clipped to the bitmap
   uint32_t Motif;
   int8_t MipLower, MipUpper;  // Mipmap levels, if Mip is true
   bool Mip;                   // True if the particle is minified enough to sample mipmaps
   bool Colour;                // True if the particle's colour is shifted in OKLCH
   bool FlipX, FlipY;          // Reflections to apply when sampling mipmaps
};

// A band of the premultiplied float RGBA buffer, holding rows [Top, Bottom) of the processing bitmap.

struct scatter_band {
   float *Buffer;
   int Top, Bottom, Width;
   bool Nearest;
   bool LinearRGB;             // True if the working colour space is linear RGB
};

//********************************************************************************************************************
// Bilinear sample of a mipmap level at a UV position, clamped to the level's edge texels.

static void scatter_mip_sample(const scatter_mip &Level, double U, double V, float *Output)
{
   const double x = std::clamp((U * Level.Width) - 0.5, 0.0, double(Level.Width - 1));
   const double y = std::clamp((V * Level.Height) - 0.5, 0.0, double(Level.Height - 1));
   const int x0 = int(x), y0 = int(y);
   const int x1 = std::min(x0 + 1, Level.Width - 1), y1 = std::min(y0 + 1, Level.Height - 1);
   const float tx = float(x - double(x0)), ty = float(y - double(y0));
   const auto row0 = Level.Data + std::ptrdiff_t(y0) * Level.Width * 4;
   const auto row1 = Level.Data + std::ptrdiff_t(y1) * Level.Width * 4;
   for (int c = 0; c < 4; c++) {
      const float top = row0[x0 * 4 + c] + ((row0[x1 * 4 + c] - row0[x0 * 4 + c]) * tx);
      const float bottom = row1[x0 * 4 + c] + ((row1[x1 * 4 + c] - row1[x0 * 4 + c]) * tx);
      Output[c] = top + ((bottom - top) * ty);
   }
}

//********************************************************************************************************************
// Sets the mipmap level dimensions of a motif.  Level 0 has one texel per source pixel along each axis of the motif's
// unit square, and each further level halves both dimensions, rounding up, down to 1 x 1.

static void scatter_plan_mips(scatter_motif &Motif)
{
   const auto &m = Motif.UVToSample;
   const double w = std::ceil(std::hypot(m.sx, m.shy)), h = std::ceil(std::hypot(m.shx, m.sy));
   Motif.Mips.clear();
   if ((not std::isfinite(w)) or (not std::isfinite(h))) return;

   int width = int(std::clamp(w, 1.0, 65535.0)), height = int(std::clamp(h, 1.0, 65535.0));
   Motif.Mips.push_back({ nullptr, width, height });
   while ((width > 1) or (height > 1)) {
      width = (width + 1) / 2;
      height = (height + 1) / 2;
      Motif.Mips.push_back({ nullptr, width, height });
   }
}

// Builds mipmap levels 1 and above.  Level 1 averages the source at the centres of the level 0 texels it covers, and
// each further level box filters the one before it.  Storage is charged to the draw's surface budget.

static ERR scatter_build_mips(extScatterFX *Self, scatter_motif &Motif)
{
   if (Motif.Mips.size() < 2) return ERR::Okay;

   size_t total = 0;
   for (size_t l = 1; l < Motif.Mips.size(); l++) {
      total += size_t(Motif.Mips[l].Width) * size_t(Motif.Mips[l].Height) * 4;
   }

   float *data;
   if (auto error = get_filter_scratch(Self, total, data); error != ERR::Okay) return error;

   const int base_w = Motif.Mips[0].Width, base_h = Motif.Mips[0].Height;
   for (size_t l = 1; l < Motif.Mips.size(); l++) {
      auto &level = Motif.Mips[l];
      level.Data = data;
      data += size_t(level.Width) * size_t(level.Height) * 4;
   }

   // Level 1, from the source.

   auto dest = (float *)Motif.Mips[1].Data;
   for (int y = 0; y < Motif.Mips[1].Height; y++) {
      for (int x = 0; x < Motif.Mips[1].Width; x++, dest += 4) {
         float sum[4] = { 0, 0, 0, 0 };
         int count = 0;
         for (int ty = y * 2; ty < std::min(y * 2 + 2, base_h); ty++) {
            for (int tx = x * 2; tx < std::min(x * 2 + 2, base_w); tx++) {
               double sx = (double(tx) + 0.5) / double(base_w), sy = (double(ty) + 0.5) / double(base_h);
               Motif.UVToSample.transform(&sx, &sy);
               float texel[4];
               Motif.read(texel, sx, sy, false);
               for (int c = 0; c < 4; c++) sum[c] += texel[c];
               count++;
            }
         }
         const float scale = 1.0f / float(std::max(count, 1));
         for (int c = 0; c < 4; c++) dest[c] = sum[c] * scale;
      }
   }

   // Further levels, from the level before.

   for (size_t l = 2; l < Motif.Mips.size(); l++) {
      const auto &src = Motif.Mips[l - 1];
      auto out = (float *)Motif.Mips[l].Data;
      for (int y = 0; y < Motif.Mips[l].Height; y++) {
         for (int x = 0; x < Motif.Mips[l].Width; x++, out += 4) {
            float sum[4] = { 0, 0, 0, 0 };
            int count = 0;
            for (int ty = y * 2; ty < std::min(y * 2 + 2, src.Height); ty++) {
               for (int tx = x * 2; tx < std::min(x * 2 + 2, src.Width); tx++) {
                  const auto texel = src.Data + (std::ptrdiff_t(ty) * src.Width + tx) * 4;
                  for (int c = 0; c < 4; c++) sum[c] += texel[c];
                  count++;
               }
            }
            const float scale = 1.0f / float(std::max(count, 1));
            for (int c = 0; c < 4; c++) out[c] = sum[c] * scale;
         }
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Samples a particle at a pixel centre as premultiplied working-space RGBA and computes its edge coverage there.
// Returns false if the pixel centre lies outside of the particle.

static inline bool scatter_sample_particle(const scatter_band &Band, const scatter_instance &Instance,
   const scatter_motif &Motif, double PX, double PY, float *Output, float &Coverage)
{
   const auto &uv = Instance.ToUV;
   const auto &st = Instance.ToSample;
   const double u = (uv.sx * PX) + (uv.shx * PY) + uv.tx;
   const double v = (uv.shy * PX) + (uv.sy * PY) + uv.ty;

   double coverage;
   if (Band.Nearest) {
      if ((u < 0) or (u >= 1) or (v < 0) or (v >= 1)) return false;
      coverage = 1.0;
   }
   else {
      coverage = scatter_edge_coverage(u, Instance.FootprintU);
      if (coverage <= 0) return false;
      coverage *= scatter_edge_coverage(v, Instance.FootprintV);
      if (coverage <= 0) return false;
   }

   if (Instance.Mip) {
      const double sample_u = Instance.FlipX ? 1.0 - u : u;
      const double sample_v = Instance.FlipY ? 1.0 - v : v;
      if (Instance.MipLower IS 0) {
         const double sx = (st.sx * PX) + (st.shx * PY) + st.tx;
         const double sy = (st.shy * PX) + (st.sy * PY) + st.ty;
         Motif.read(Output, sx, sy, false);
      }
      else scatter_mip_sample(Motif.Mips[Instance.MipLower], sample_u, sample_v, Output);

      if (Instance.MipMix > 0) {
         float upper[4];
         scatter_mip_sample(Motif.Mips[Instance.MipUpper], sample_u, sample_v, upper);
         for (int c = 0; c < 4; c++) Output[c] += (upper[c] - Output[c]) * Instance.MipMix;
      }
   }
   else {
      const double sx = (st.sx * PX) + (st.shx * PY) + st.tx;
      const double sy = (st.shy * PX) + (st.sy * PY) + st.ty;
      Motif.read(Output, sx, sy, Band.Nearest);
   }

   Coverage = float(coverage);
   return true;
}

//********************************************************************************************************************
// Composites one particle onto the rows of a band.

template<scatter_mode MODE>
static void scatter_draw_particle(const scatter_band &Band, const scatter_instance &Instance,
   const scatter_motif &Motif)
{
   const int y0 = std::max(Band.Top, Instance.Top), y1 = std::min(Band.Bottom, Instance.Bottom);

   for (int y = y0; y < y1; y++) {
      const double py = filter_pixel_centre(y);
      auto dest = Band.Buffer + (std::ptrdiff_t(y - Band.Top) * Band.Width + Instance.Left) * 4;
      for (int x = Instance.Left; x < Instance.Right; x++, dest += 4) {
         float src[4], coverage;
         if (not scatter_sample_particle(Band, Instance, Motif, filter_pixel_centre(x), py, src, coverage)) continue;

         const float scale = coverage * Instance.Opacity;
         const float alpha = src[3] * scale;
         if (not (alpha > 0)) continue;

         if (Instance.Colour) {
            // The tinted colour is shifted in OKLCH, which requires straight linear RGB.

            const double inverse = 1.0 / double(src[3]);
            double r = double(src[0]) * inverse * Instance.TintR;
            double g = double(src[1]) * inverse * Instance.TintG;
            double b = double(src[2]) * inverse * Instance.TintB;
            if (not Band.LinearRGB) {
               r = filter_srgb_to_linear(r);
               g = filter_srgb_to_linear(g);
               b = filter_srgb_to_linear(b);
            }
            scatter_shift_colour(Instance.Shift, r, g, b);
            if (not Band.LinearRGB) {
               r = filter_linear_to_srgb(r);
               g = filter_linear_to_srgb(g);
               b = filter_linear_to_srgb(b);
            }
            src[0] = float(r) * alpha;
            src[1] = float(g) * alpha;
            src[2] = float(b) * alpha;
         }
         else {
            src[0] *= Instance.TintR * scale;
            src[1] *= Instance.TintG * scale;
            src[2] *= Instance.TintB * scale;
         }
         src[3] = alpha;
         scatter_composite<MODE>(dest, src);
      }
   }
}

//********************************************************************************************************************
// Accumulates the height of one particle onto the rows of a single-channel band.  The height of a particle is its
// motif's alpha, scaled by its edge coverage and opacity.  Heights are summed, or the greater height is kept if
// MAXIMUM is true.

template<bool MAXIMUM>
static void scatter_draw_height(const scatter_band &Band, const scatter_instance &Instance,
   const scatter_motif &Motif)
{
   const int y0 = std::max(Band.Top, Instance.Top), y1 = std::min(Band.Bottom, Instance.Bottom);

   for (int y = y0; y < y1; y++) {
      const double py = filter_pixel_centre(y);
      auto dest = Band.Buffer + std::ptrdiff_t(y - Band.Top) * Band.Width + Instance.Left;
      for (int x = Instance.Left; x < Instance.Right; x++, dest++) {
         float src[4], coverage;
         if (not scatter_sample_particle(Band, Instance, Motif, filter_pixel_centre(x), py, src, coverage)) continue;

         const float height = src[3] * coverage * Instance.Opacity;
         if (not (height > 0)) continue;
         if constexpr (MAXIMUM) *dest = std::max(*dest, height);
         else *dest += height;
      }
   }
}

static void scatter_draw_particle(scatter_mode Mode, const scatter_band &Band, const scatter_instance &Instance,
   const scatter_motif &Motif)
{
   switch (Mode) {
      case scatter_mode::OVER:       scatter_draw_particle<scatter_mode::OVER>(Band, Instance, Motif); break;
      case scatter_mode::ATOP:       scatter_draw_particle<scatter_mode::ATOP>(Band, Instance, Motif); break;
      case scatter_mode::MULTIPLY:   scatter_draw_particle<scatter_mode::MULTIPLY>(Band, Instance, Motif); break;
      case scatter_mode::SCREEN:     scatter_draw_particle<scatter_mode::SCREEN>(Band, Instance, Motif); break;
      case scatter_mode::DARKEN:     scatter_draw_particle<scatter_mode::DARKEN>(Band, Instance, Motif); break;
      case scatter_mode::LIGHTEN:    scatter_draw_particle<scatter_mode::LIGHTEN>(Band, Instance, Motif); break;
      case scatter_mode::OVERLAY:    scatter_draw_particle<scatter_mode::OVERLAY>(Band, Instance, Motif); break;
      case scatter_mode::HARD_LIGHT: scatter_draw_particle<scatter_mode::HARD_LIGHT>(Band, Instance, Motif); break;
      case scatter_mode::SOFT_LIGHT: scatter_draw_particle<scatter_mode::SOFT_LIGHT>(Band, Instance, Motif); break;
      case scatter_mode::DODGE:      scatter_draw_particle<scatter_mode::DODGE>(Band, Instance, Motif); break;
      case scatter_mode::BURN:       scatter_draw_particle<scatter_mode::BURN>(Band, Instance, Motif); break;
      case scatter_mode::DIFFERENCE: scatter_draw_particle<scatter_mode::DIFFERENCE>(Band, Instance, Motif); break;
      case scatter_mode::EXCLUSION:  scatter_draw_particle<scatter_mode::EXCLUSION>(Band, Instance, Motif); break;
      case scatter_mode::PLUS:       scatter_draw_particle<scatter_mode::PLUS>(Band, Instance, Motif); break;
      case scatter_mode::MINUS:      scatter_draw_particle<scatter_mode::MINUS>(Band, Instance, Motif); break;
   }
}

static bool scatter_blend_mode(OP, scatter_mode &);

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target bitmap.

Draw fails with `ERR::FieldNotSet` if #Particles is empty, with `ERR::InvalidValue` if #PeriodX or #PeriodY is not a
whole number of cells in every layer, and with `ERR::OutOfRange` if the lattice coordinates of the drawn area exceed
2^52, if more than one million cells would be enumerated across all layers, or if more than 250,000 particles would
be drawn.  When #Spacing is enabled, the cell limit includes neighbouring cells examined for overlap, and the draw
also fails with `ERR::OutOfRange` if a layer requires more than one million candidate footprints.
In `HEIGHT` #OutputMode, a #BlendMode other than `OVER`, `PLUS` or `LIGHTEN` fails with `ERR::NoSupport`.
-END-
*********************************************************************************************************************/

static ERR SCATTERFX_Draw(extScatterFX *Self, struct acDraw *Args)
{
   kt::Log log("ScatterFX");

   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;

   const bool scalar = step->Format IS filter_surface_format::SCALAR_F32;
   filter_surface_view layout;
   float *heights = nullptr;
   if (scalar) {
      if (auto error = get_numeric_target(Self, layout, heights); error != ERR::Okay) return error;
   }
   else if ((not Self->Target) or (Self->Target->BytesPerPixel != 4)) return ERR::InvalidState;

   if (Self->Particles.empty()) {
      log.warning("#%d: Particles must be set before drawing.", Self->UID);
      return ERR::FieldNotSet;
   }

   if (step->Inputs.size() < Self->Particles.size() + Self->MapInputs.size()) return ERR::InvalidState;

   scatter_mode blend_mode;
   if (not scatter_blend_mode(Self->BlendMode, blend_mode)) return ERR::InvalidState;
   if (scalar and (blend_mode != scatter_mode::OVER) and (blend_mode != scatter_mode::PLUS) and
       (blend_mode != scatter_mode::LIGHTEN)) {
      log.warning("#%d: HEIGHT output supports the OVER, PLUS and LIGHTEN blend modes only.", Self->UID);
      return ERR::NoSupport;
   }

   // Each layer's period must be a whole number of its own cells, or the layer would leave a seam.

   const int layer_count = std::clamp(Self->Layers, 1, SCATTER_MAX_LAYERS);
   std::array<int64_t, SCATTER_MAX_LAYERS> period_x = {}, period_y = {};
   for (int l = 0; l < layer_count; l++) {
      const double scale = std::pow(Self->LayerScale, double(l));
      if ((not scatter_layer_period(Self->PeriodX, scale, period_x[l])) or
          (not scatter_layer_period(Self->PeriodY, scale, period_y[l]))) {
         log.warning("#%d: The period of layer %d is not a whole number of its cells (LayerScale %g).", Self->UID,
            l, Self->LayerScale);
         return ERR::InvalidValue;
      }
   }

   const auto &render = *Self->Filter->Render;
   const auto clip = render.scratch_clip();
   const int width = clip.right;
   const int height = clip.bottom;
   if ((width <= 0) or (height <= 0)) return ERR::Okay;

   // Express the primitive subregion and filter region in primitiveUnits.

   primitive_frame frame;
   if (not frame.init(render)) return ERR::Okay;
   const auto region = frame.map(step->Subregion);
   const auto domain = frame.map(render.FilterRegion);

   const auto to_local = frame.transform(render.Transform); // Primitive units to local pixel coordinates
   agg::trans_affine to_primitive = to_local;
   if ((not finite_region(region)) or (not finite_region(domain)) or (not finite_transform(to_local)) or
       (not invert_filter_transform(to_primitive))) return ERR::InvalidValue;

   // Resolve Unit fields against the filter region in primitive units.

   const double domain_w = domain.width(), domain_h = domain.height();
   const double diagonal = filter_render_context::normalised_diagonal(domain_w, domain_h);

   const double cell_w = resolve_unit(Self->CellWidth, domain_w);
   const double cell_h = resolve_unit(Self->CellHeight, domain_h);
   const double origin_x = domain.left + resolve_unit(Self->OriginX, domain_w);
   const double origin_y = domain.top + resolve_unit(Self->OriginY, domain_h);
   const double size = resolve_unit(Self->Size, diagonal);
   if ((not std::isfinite(cell_w)) or (not std::isfinite(cell_h)) or (not std::isfinite(origin_x)) or
       (not std::isfinite(origin_y)) or (not std::isfinite(size))) return ERR::InvalidValue;

   // Parameter maps are sampled at each candidate's centre in scene pixels.  The largest density, size and opacity
   // that the maps can produce bound the candidates examined per cell and the reach of each particle.

   const bool mapped = has_param_maps(Self);
   filter_param_sampler density_map, size_map, rotation_map, opacity_map, tint_map;
   filter_param_sampler hue_map, chroma_map, light_map;
   filter_param_sampler size_jitter_map, rotation_jitter_map, aspect_jitter_map;
   double max_size_jitter = Self->SizeJitter;
   double max_density = Self->Density, max_size = size, max_opacity = Self->Opacity;
   agg::trans_affine to_scene; // Primitive units to scene pixels
   if (mapped) {
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_DENSITY, Self->Density, density_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_SIZE, size, size_map, diagonal);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_ROTATION, Self->Rotation, rotation_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_OPACITY, Self->Opacity, opacity_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_TINT_AMOUNT, Self->TintAmount, tint_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_HUE_JITTER, Self->HueJitter, hue_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_CHROMA_JITTER, Self->ChromaJitter, chroma_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_LIGHT_JITTER, Self->LightJitter, light_map);
          error != ERR::Okay) return error;

      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_SIZE_JITTER, Self->SizeJitter, size_jitter_map);
          error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_ROTATION_JITTER, Self->RotationJitter,
          rotation_jitter_map); error != ERR::Okay) return error;
      if (auto error = prepare_param_sampler(Self, SCATTER_PARAM_ASPECT_JITTER, Self->AspectJitter,
          aspect_jitter_map); error != ERR::Okay) return error;

      double lowest;
      param_range_bounds(Self, SCATTER_PARAM_SIZE_JITTER, Self->SizeJitter, lowest, max_size_jitter);
      param_range_bounds(Self, SCATTER_PARAM_DENSITY, Self->Density, lowest, max_density);
      param_range_bounds(Self, SCATTER_PARAM_SIZE, size, lowest, max_size, diagonal);
      param_range_bounds(Self, SCATTER_PARAM_OPACITY, Self->Opacity, lowest, max_opacity);
      if ((not std::isfinite(max_density)) or (not std::isfinite(max_size))) return ERR::InvalidValue;

      to_scene = frame.transform(render.ToScene);
      if (not finite_transform(to_scene)) return ERR::InvalidValue;
   }

   const bool linear_rgb = effect_colour_space(Self) IS VCS::LINEAR_RGB;
   const bool nearest = Self->ResampleMethod IS VSM::NEIGHBOUR;
   const bool spaced = Self->Spacing > 0;

   // Prepare the motif of every active particle entry.  Dormant entries are planned as unset inputs.

   const size_t motif_count = Self->Particles.size();
   std::vector<scatter_motif> motifs(motif_count);
   std::vector<double> weights(motif_count, 0.0);
   std::vector<scatter_extent> extents(motif_count, scatter_extent { 0, 0 });

   for (size_t m = 0; m < motif_count; m++) {
      const auto &particle = Self->Particles[m];
      if (not scatter_particle_active(particle)) continue;
      weights[m] = particle.Weight;

      const auto &input = step->Inputs[m];
      if (input.Role != filter_input_role::PARTICLE) return ERR::InvalidState;

      filter_surface_view raw;
      if (auto error = read_filter_input(Self, input, raw); error != ERR::Okay) {
         if (error IS ERR::Continue) continue;
         return error;
      }

      auto &motif = motifs[m];
      if (auto error = scatter_prepare_image(Self, raw, linear_rgb, motif.Image); error != ERR::Okay) return error;

      // The source rectangle in client user coordinates.

      TClipRectangle<double> source;
      if ((particle.Width > 0) and (particle.Height > 0)) {
         source = { frame.X + particle.X * frame.Width, frame.Y + particle.Y * frame.Height,
            frame.X + (particle.X + particle.Width) * frame.Width,
            frame.Y + (particle.Y + particle.Height) * frame.Height };
      }
      else if (input.Producer) source = input.Producer->Subregion;
      else source = render.FilterRegion;

      if ((not source.valid()) or (not finite_region(source))) continue;
      motif.Extent = { source.width() / frame.Width, source.height() / frame.Height };
      extents[m] = motif.Extent;

      const auto &view = motif.Image.View;
      motif.UVToSample.scale(source.width(), source.height());
      motif.UVToSample.translate(source.left, source.top);
      motif.UVToSample *= render.Transform;
      motif.UVToSample.translate(double(render.VectorClip.left - view.OriginX) - 0.5,
         double(render.VectorClip.top - view.OriginY) - 0.5);
      if (not finite_transform(motif.UVToSample)) continue;

      if ((render.Transform.shx != 0) or (render.Transform.shy != 0)) {
         if (not view.Valid.valid()) continue;
         motif.Sampler = { view.Data, view.Stride, view.Valid.left, view.Valid.top, view.Valid.right,
            view.Valid.bottom };
         motif.Resolver.emplace(filter_region_resolver(render.Transform, source,
            render.VectorClip.left - view.OriginX, render.VectorClip.top - view.OriginY, FEM::CLAMP, view.Format));
      }
      else {
         auto frame = filter_producer_region(render.Transform, source, view.Valid);
         if (not frame.valid()) continue;
         motif.Sampler = { view.Data, view.Stride, frame.left, frame.top, frame.right, frame.bottom };
      }
      motif.HasPixels = (not spaced) or motif.has_alpha();
      if (motif.HasPixels and (not nearest)) scatter_plan_mips(motif);
   }

   scatter_weights selector;
   if (not selector.build(weights)) {
      log.warning("#%d: Particles has no active entries.", Self->UID);
      return ERR::FieldNotSet;
   }

   // The background, read pointwise.  In HEIGHT mode it supplies the base height: a native scalar, or the alpha of
   // an image.

   scatter_image background;
   filter_surface_view base;
   bool has_background = false;
   if (const auto input = planned_named_input(Self, Self->BackgroundInput.Name); input and
       (input->Source != VSF::NONE)) {
      if (scalar) {
         if (auto error = read_filter_input(Self, *input, base); error != ERR::Okay) return error;
         if (not base.Data) return ERR::InvalidState;
         if ((base.Format IS filter_surface_format::RGBA8) and
             ((not base.Bitmap) or (base.Bitmap->BytesPerPixel != 4))) return ERR::InvalidState;
         if (base.Format IS filter_surface_format::VECTOR_F32) return ERR::NoSupport;
      }
      else {
         filter_surface_view raw;
         if (auto error = get_named_filter_bitmap(Self, Self->BackgroundInput.Name, raw); error != ERR::Okay) {
            return error;
         }
         if (auto error = scatter_prepare_image(Self, raw, linear_rgb, background); error != ERR::Okay) return error;
      }
      has_background = true;
   }

   auto working_colour = [&](float Value) {
      return float(linear_rgb ? filter_srgb_to_linear(Value) : std::clamp(double(Value), 0.0, 1.0));
   };
   const float bkgd_alpha = std::clamp(Self->BkgdColour.Alpha, 0.0f, 1.0f);
   const std::array<float, 4> bkgd_colour = {
      working_colour(Self->BkgdColour.Red) * bkgd_alpha,
      working_colour(Self->BkgdColour.Green) * bkgd_alpha,
      working_colour(Self->BkgdColour.Blue) * bkgd_alpha,
      bkgd_alpha
   };
   const double tint_r = working_colour(Self->Tint.Red);
   const double tint_g = working_colour(Self->Tint.Green);
   const double tint_b = working_colour(Self->Tint.Blue);

   // Enumerate the cells of every layer whose particles can reach the pixel centres of the processing bitmap that
   // lie inside the primitive subregion.

   std::vector<scatter_candidate> candidates;
   std::vector<scatter_instance> instances;

   const int max_candidates = scatter_max_candidates(max_density);
   const bool draws_particles = (max_candidates > 0) and (max_size > 0) and (max_opacity > 0) and
      (cell_w > 0) and (cell_h > 0);

   TClipRectangle<double> samples = { filter_pixel_centre(0), filter_pixel_centre(0),
      filter_pixel_centre(width - 1), filter_pixel_centre(height - 1) };
   if (not transform_filter_region(samples, to_primitive)) return ERR::InvalidValue;
   samples.shrinking(region);

   if (draws_particles and region.valid() and (samples.left <= samples.right) and
       (samples.top <= samples.bottom)) {
      // The anti-aliased fringe and half a pixel, in primitive units.

      const double pixel = std::max(std::hypot(to_primitive.sx, to_primitive.shy),
         std::hypot(to_primitive.shx, to_primitive.sy));

      std::array<scatter_layer, SCATTER_MAX_LAYERS> layers;
      std::array<scatter_cell_range, SCATTER_MAX_LAYERS> ranges, halo_ranges;
      double total_cells = 0;
      for (int l = 0; l < layer_count; l++) {
         const double scale = std::pow(Self->LayerScale, double(l));
         layers[l] = {
            .Seed              = scatter_layer_seed(Self->Seed, l),
            .OriginX           = origin_x,
            .OriginY           = origin_y,
            .CellWidth         = cell_w * scale,
            .CellHeight        = cell_h * scale,
            .Jitter            = Self->Jitter,
            .SizeScale         = scale,
            .FlipX             = Self->FlipX,
            .FlipY             = Self->FlipY,
            .OpacityScale      = std::pow(Self->LayerOpacity, double(l)),
            .Layer             = l,
            .PreciseCentres    = spaced
         };

         const double particle_radius = scatter_max_radius(max_size * scale, max_size_jitter);
         const double radius = particle_radius + 1.5 * pixel;
         if (not scatter_cells(layers[l], samples.left, samples.top, samples.right, samples.bottom, radius,
             ranges[l])) {
            log.warning("#%d: Lattice coordinates of the drawn area exceed 2^52.", Self->UID);
            return ERR::OutOfRange;
         }
         if (spaced) {
            const double conflict_radius = std::max(particle_radius * Self->Spacing,
               std::numeric_limits<double>::denorm_min());
            const double halo_radius = radius + 2.0 * conflict_radius;
            if (not scatter_cells(layers[l], samples.left, samples.top, samples.right, samples.bottom, halo_radius,
                halo_ranges[l])) {
               log.warning("#%d: Lattice coordinates of the overlap halo exceed 2^52.", Self->UID);
               return ERR::OutOfRange;
            }
            total_cells += halo_ranges[l].count();
         }
         else total_cells += ranges[l].count();
      }

      if (total_cells > double(SCATTER_MAX_CELLS)) {
         log.warning("#%d: The scatter requires %.0f cells, exceeding the limit of %" PRId64 ".", Self->UID,
            total_cells, SCATTER_MAX_CELLS);
         return ERR::OutOfRange;
      }

      const scatter_local constants = { Self->Density, size, Self->Rotation, Self->Opacity, Self->TintAmount,
         Self->HueJitter, Self->ChromaJitter, Self->LightJitter, Self->SizeJitter, Self->RotationJitter,
         Self->AspectJitter };
      auto local = [&]<bool Appearance = true>(double X, double Y) -> scatter_local {
         if (not mapped) return constants;
         to_scene.transform(&X, &Y);
         return { density_map.sample_point(X, Y), size_map.sample_point(X, Y), rotation_map.sample_point(X, Y),
            opacity_map.sample_point(X, Y), Appearance ? tint_map.sample_point(X, Y) : 0.0,
            Appearance ? hue_map.sample_point(X, Y) : 0.0, Appearance ? chroma_map.sample_point(X, Y) : 0.0,
            Appearance ? light_map.sample_point(X, Y) : 0.0, size_jitter_map.sample_point(X, Y),
            rotation_jitter_map.sample_point(X, Y), aspect_jitter_map.sample_point(X, Y) };
      };
      bool overflow = false;

      auto visit = [&](const scatter_candidate &Candidate) {
         if ((Candidate.Width <= 0) or (Candidate.Height <= 0) or (Candidate.Opacity <= 0)) return;
         auto &motif = motifs[Candidate.Motif];
         if (not motif.HasPixels) return;

         agg::trans_affine uv_to_local;
         uv_to_local.translate(-0.5, -0.5);
         uv_to_local.scale(Candidate.Width, Candidate.Height);
         if (Candidate.Angle != 0) uv_to_local.rotate(Candidate.Angle * agg::pi / 180.0);
         uv_to_local.translate(Candidate.X, Candidate.Y);
         uv_to_local *= to_local;
         if (not finite_transform(uv_to_local)) return;

         double min_x = DBL_MAX, min_y = DBL_MAX, max_x = -DBL_MAX, max_y = -DBL_MAX;
         for (auto [x, y] : { std::pair(0.0, 0.0), std::pair(1.0, 0.0), std::pair(0.0, 1.0), std::pair(1.0, 1.0) }) {
            uv_to_local.transform(&x, &y);
            min_x = std::min(min_x, x);
            min_y = std::min(min_y, y);
            max_x = std::max(max_x, x);
            max_y = std::max(max_y, y);
         }

         // Include a one pixel fringe for edge anti-aliasing.

         const double left = std::max(0.0, std::floor(min_x) - 1.0);
         const double top = std::max(0.0, std::floor(min_y) - 1.0);
         const double right = std::min(double(width), std::ceil(max_x) + 1.0);
         const double bottom = std::min(double(height), std::ceil(max_y) + 1.0);
         if ((not (left < right)) or (not (top < bottom))) return;

         scatter_instance instance;
         instance.ToUV = uv_to_local;
         if (not invert_filter_transform(instance.ToUV)) return;

         // Apply reflections only when sampling, so nearest-neighbour coverage keeps the same half-open edges.

         instance.ToSample = instance.ToUV;
         instance.FlipX = Candidate.FlipX;
         instance.FlipY = Candidate.FlipY;
         if (instance.FlipX or instance.FlipY) {
            instance.ToSample.scale(instance.FlipX ? -1.0 : 1.0, instance.FlipY ? -1.0 : 1.0);
            instance.ToSample.translate(double(instance.FlipX), double(instance.FlipY));
         }
         instance.ToSample *= motif.UVToSample;
         if (not finite_transform(instance.ToSample)) return;

         if (instances.size() >= SCATTER_MAX_INSTANCES) {
            overflow = true;
            return;
         }

         // Minified particles sample the motif's mipmaps, measuring the larger texel step of one pixel.

         instance.Mip = false;
         instance.MipLower = instance.MipUpper = 0;
         instance.MipMix = 0;
         if (not motif.Mips.empty()) {
            const auto &uv = instance.ToUV;
            const double texels_w = motif.Mips[0].Width, texels_h = motif.Mips[0].Height;
            const double rho = std::max(std::hypot(uv.sx * texels_w, uv.shy * texels_h),
               std::hypot(uv.shx * texels_w, uv.sy * texels_h));
            int lower, upper;
            float mix;
            if (scatter_mip_levels(rho, int(motif.Mips.size()), lower, upper, mix)) {
               instance.Mip = true;
               instance.MipLower = int8_t(lower);
               instance.MipUpper = int8_t(upper);
               instance.MipMix = mix;
               motif.NeedsMips = true;
            }
         }

         const double t = Candidate.TintAmount;
         instance.FootprintU = std::hypot(instance.ToUV.sx, instance.ToUV.shx);
         instance.FootprintV = std::hypot(instance.ToUV.shy, instance.ToUV.sy);
         instance.Opacity = float(Candidate.Opacity);
         instance.TintR = float(1.0 - t + t * tint_r);
         instance.TintG = float(1.0 - t + t * tint_g);
         instance.TintB = float(1.0 - t + t * tint_b);
         instance.Colour = (not scalar) and Candidate.ColourVaried;
         if (instance.Colour) instance.Shift = scatter_prepare_shift(Candidate);
         instance.Left = int(left);
         instance.Top = int(top);
         instance.Right = int(right);
         instance.Bottom = int(bottom);
         instance.Motif = Candidate.Motif;
         instances.push_back(instance);
         candidates.push_back(Candidate);
      };

      // Cells are keyed by their indices wrapped to the layer's period, so that the scatter repeats.

      if (not spaced) {
         for (int l = 0; (l < layer_count) and (not overflow); l++) {
            const auto &range = ranges[l];
            for (int64_t j = range.J0; (j <= range.J1) and (not overflow); j++) {
               const int64_t wj = cellular_wrap(j, period_y[l]);
               for (int64_t i = range.I0; (i <= range.I1) and (not overflow); i++) {
                  scatter_cell(layers[l], selector, extents, i, j, cellular_wrap(i, period_x[l]), wj, max_candidates,
                     local, visit);
               }
            }
         }
      }
      else {
         auto footprint_local = [&](double X, double Y) { return local.operator()<false>(X, Y); };
         auto has_pixels = [&](uint32_t Motif) { return motifs[Motif].HasPixels; };
         for (int l = 0; (l < layer_count) and (not overflow); l++) {
            const auto &layer = layers[l];
            const auto &range = ranges[l];
            scatter_halo_grid halo;
            if (not halo.build(layer, halo_ranges[l], [&](int64_t I, int64_t J, auto &Append) {
               scatter_cell_footprints(layer, selector, extents, I, J, cellular_wrap(I, period_x[l]),
                  cellular_wrap(J, period_y[l]), max_candidates, Self->Spacing, footprint_local, has_pixels, Append);
            })) {
               log.warning("#%d: The overlap halo for layer %d exceeds %zu candidate footprints.", Self->UID, l,
                  SCATTER_MAX_HALO_CANDIDATES);
               return ERR::OutOfRange;
            }

            for (int64_t j = range.J0; (j <= range.J1) and (not overflow); j++) {
               const int64_t wj = cellular_wrap(j, period_y[l]);
               for (int64_t i = range.I0; (i <= range.I1) and (not overflow); i++) {
                  uint32_t survivors = 0;
                  for (const auto &footprint : halo.cell(i, j)) {
                     if (not halo.blocked(layer, footprint)) {
                        survivors |= uint32_t(1) << footprint.K;
                     }
                  }
                  if (survivors) {
                     scatter_cell<true>(layer, selector, extents, i, j, cellular_wrap(i, period_x[l]), wj,
                        max_candidates, local, visit, survivors);
                  }
               }
            }
         }
      }

      if (overflow) {
         log.warning("#%d: More than %zu particles would be drawn.", Self->UID, SCATTER_MAX_INSTANCES);
         return ERR::OutOfRange;
      }
   }

   for (auto &motif : motifs) {
      if (not motif.NeedsMips) continue;
      if (auto error = scatter_build_mips(Self, motif); error != ERR::Okay) return error;
   }

   // Stack the particles in a clip-invariant order: by layer, then by each layer's random stacking key.

   std::vector<uint32_t> order(instances.size());
   for (size_t i = 0; i < order.size(); i++) order[i] = uint32_t(i);
   std::sort(order.begin(), order.end(), [&](uint32_t A, uint32_t B) {
      return scatter_before(candidates[A], candidates[B]);
   });

   // Bin the particles into horizontal bands, preserving the stacking order in each band.

   constexpr int SCATTER_BAND_HEIGHT = 32;
   const int band_height = std::min(SCATTER_BAND_HEIGHT, height);
   const int bands = (height + band_height - 1) / band_height;

   std::vector<size_t> band_start(size_t(bands) + 1, 0);
   for (const auto &instance : instances) {
      for (int b = instance.Top / band_height; b <= (instance.Bottom - 1) / band_height; b++) band_start[b + 1]++;
   }
   for (int b = 0; b < bands; b++) band_start[b + 1] += band_start[b];

   uint32_t *entries = nullptr;
   if (const auto total = band_start[bands]; total > 0) {
      if (auto error = get_filter_scratch(Self, total, entries); error != ERR::Okay) return error;
      std::vector<size_t> cursor(band_start.begin(), band_start.end() - 1);
      for (const auto index : order) {
         const auto &instance = instances[index];
         for (int b = instance.Top / band_height; b <= (instance.Bottom - 1) / band_height; b++) {
            entries[cursor[b]++] = index;
         }
      }
   }

   // One premultiplied float RGBA band buffer per worker, or a single height channel in HEIGHT mode, limited to 64MB
   // in total.

   const size_t band_floats = size_t(width) * size_t(band_height) * (scalar ? 1 : 4);
   int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, bands);
   threads = std::clamp(int((64 * 1024 * 1024) / (band_floats * sizeof(float))), 1, threads);

   float *buffers;
   if (auto error = get_filter_scratch(Self, band_floats * size_t(threads), buffers); error != ERR::Okay) {
      return error;
   }

   // Pixel centres outside of the primitive subregion are cleared.

   auto inside_region = [&](int X, int Y) {
      double px, py;
      map_filter_pixel_centre(to_primitive, X, Y, px, py);
      return (px >= region.left) and (px < region.right) and (py >= region.top) and (py < region.bottom);
   };

   // The base height of a pixel in HEIGHT mode.  Pixels outside of the background, and invalid samples, are zero.

   const float base_constant = std::clamp(Self->BkgdColour.Alpha, 0.0f, 1.0f);
   auto base_height = [&](int X, int Y) -> float {
      if (not has_background) return base_constant;
      if ((X < base.Valid.left) or (X >= base.Valid.right) or (Y < base.Valid.top) or (Y >= base.Valid.bottom)) {
         return 0.0f;
      }
      if (base.Format IS filter_surface_format::RGBA8) {
         return float(base.row(Y)[std::ptrdiff_t(X) * 4 + (base.Bitmap->ColourFormat->AlphaPos >> 3)]) *
            (1.0f / 255.0f);
      }
      filter_map_value value;
      return read_numeric_sample(base, X, Y, value) ? value[0] : 0.0f;
   };

   auto render_heights = [&](float *Buffer, int Band) {
      const int top = Band * band_height;
      const int bottom = std::min(height, top + band_height);

      for (int y = top; y < bottom; y++) {
         auto dest = Buffer + std::ptrdiff_t(y - top) * width;
         for (int x = 0; x < width; x++) dest[x] = base_height(x, y);
      }

      const scatter_band band = { Buffer, top, bottom, width, nearest, linear_rgb };
      const bool maximum = blend_mode IS scatter_mode::LIGHTEN;
      for (size_t e = band_start[Band]; e < band_start[Band + 1]; e++) {
         const auto &instance = instances[entries[e]];
         if (maximum) scatter_draw_height<true>(band, instance, motifs[instance.Motif]);
         else scatter_draw_height<false>(band, instance, motifs[instance.Motif]);
      }

      for (int y = top; y < bottom; y++) {
         auto src = Buffer + std::ptrdiff_t(y - top) * width;
         auto row = heights + std::ptrdiff_t(y) * (layout.Stride / std::ptrdiff_t(sizeof(float)));
         for (int x = 0; x < width; x++) row[x] = inside_region(x, y) ? src[x] : 0.0f;
      }
   };

   auto render_band = [&](float *Buffer, int Band) {
      if (scalar) {
         render_heights(Buffer, Band);
         return;
      }

      const auto target = Self->Target;
      const auto &target_format = *target->ColourFormat;
      const uint8_t tr = target_format.RedPos >> 3, tg = target_format.GreenPos >> 3;
      const uint8_t tb = target_format.BluePos >> 3, ta = target_format.AlphaPos >> 3;

      const int top = Band * band_height;
      const int bottom = std::min(height, top + band_height);

      // Fill the band with the background.

      for (int y = top; y < bottom; y++) {
         auto dest = Buffer + std::ptrdiff_t(y - top) * width * 4;
         if (not has_background) {
            for (int x = 0; x < width; x++, dest += 4) std::copy_n(bkgd_colour.data(), 4, dest);
            continue;
         }

         const auto &view = background.View;
         const bool row_valid = (y >= view.Valid.top) and (y < view.Valid.bottom);
         const auto row = row_valid ? view.row(y) : nullptr;
         for (int x = 0; x < width; x++, dest += 4) {
            if ((not row) or (x < view.Valid.left) or (x >= view.Valid.right)) {
               dest[0] = dest[1] = dest[2] = dest[3] = 0.0f;
               continue;
            }
            const auto pixel = row + std::ptrdiff_t(x) * 4;
            const float alpha = float(pixel[background.A]) * (1.0f / 255.0f);
            dest[0] = background.ToWorking[pixel[background.R]] * alpha;
            dest[1] = background.ToWorking[pixel[background.G]] * alpha;
            dest[2] = background.ToWorking[pixel[background.B]] * alpha;
            dest[3] = alpha;
         }
      }

      // Composite the band's particles in stacking order.

      const scatter_band band = { Buffer, top, bottom, width, nearest, linear_rgb };
      for (size_t e = band_start[Band]; e < band_start[Band + 1]; e++) {
         const auto &instance = instances[entries[e]];
         scatter_draw_particle(blend_mode, band, instance, motifs[instance.Motif]);
      }

      // Encode the band to the target in straight sRGB.  Pixel centres outside of the primitive subregion are
      // cleared.

      for (int y = top; y < bottom; y++) {
         auto src = Buffer + std::ptrdiff_t(y - top) * width * 4;
         auto row = target->Data + std::ptrdiff_t(y) * target->LineWidth;
         for (int x = 0; x < width; x++, src += 4) {
            auto pixel = row + std::ptrdiff_t(x) * 4;
            const float alpha = std::clamp(src[3], 0.0f, 1.0f);
            const auto a = uint8_t(std::lround(alpha * 255.0f));
            if ((not a) or (not inside_region(x, y))) {
               pixel[tr] = pixel[tg] = pixel[tb] = pixel[ta] = 0;
               continue;
            }

            auto encode = [&](float Premultiplied) -> uint8_t {
               const double value = std::clamp(double(Premultiplied) / double(alpha), 0.0, 1.0);
               if (linear_rgb) return glLinearRGB.invert16(uint16_t(std::lround(value * 65535.0)));
               return uint8_t(std::lround(value * 255.0));
            };
            pixel[tr] = encode(src[0]);
            pixel[tg] = encode(src[1]);
            pixel[tb] = encode(src[2]);
            pixel[ta] = a;
         }
      }
   };

   if (threads <= 1) {
      for (int band = 0; band < bands; band++) render_band(buffers, band);
   }
   else {
      BS::thread_pool pool(threads);
      for (int worker = 0; worker < threads; worker++) {
         pool.detach_task([&, worker]() {
            for (int band = worker; band < bands; band += threads) {
               render_band(buffers + band_floats * size_t(worker), band);
            }
         });
      }
      pool.wait();
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Field updates notify the scene only when the value changes.

static ERR update_scatter_range(extScatterFX *Self, double &Field, double Value, double Min, double Max)
{
   if (auto error = filter_check_range(Value, Min, Max); error != ERR::Okay) return error;
   return update_effect(Self, Field, Value);
}

static ERR update_scatter_unit(extScatterFX *Self, Unit &Field, const Unit &Value, bool Positive, bool NonNegative)
{
   const double minimum = (Positive or NonNegative) ? 0.0 : -std::numeric_limits<double>::infinity();
   if (auto error = filter_check_unit(Value, minimum, Positive); error != ERR::Okay) return error;
   return update_effect(Self, Field, Value);
}

static ERR update_scatter_colour(extScatterFX *Self, FRGB &Field, const FRGB *Value)
{
   if (not Value) return ERR::NullArgs;
   FRGB colour;
   if (auto error = filter_clamp_colour(*Value, colour); error != ERR::Okay) return error;
   return update_effect(Self, Field, colour);
}

/*********************************************************************************************************************

-FIELD-
AspectJitter: Maximum fractional random squeeze of one axis of each particle.

Each particle shrinks either its height or its width by a random fraction of up to this value, so that the motif's
proportions vary while its longest side never exceeds the varied #Size.  The value must lie in [0, 0.95] and
defaults to 0, which preserves the motif's aspect ratio.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_AspectJitter(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->AspectJitter, Value, 0.0, SCATTER_MAX_ASPECT);
}

/*********************************************************************************************************************

-FIELD-
BkgdFilter: Optional earlier effect drawn beneath the particles.

Bind an earlier effect in the same filter to draw the particles over its result.  Setting a non-null producer sets
#BkgdType to `REFERENCE`, and setting `NULL` sets it to `NONE`, which restores #BkgdColour.

*********************************************************************************************************************/

static ERR SCATTERFX_GET_BkgdFilter(extScatterFX *Self, objFilterEffect **Value)
{
   *Value = Self->BackgroundInput.Reference;
   return ERR::Okay;
}

static ERR SCATTERFX_SET_BkgdFilter(extScatterFX *Self, objFilterEffect *Value)
{
   if (not Value) {
      if ((Self->BackgroundInput.Source != VSF::NONE) or (Self->BackgroundInput.Reference != nullptr)) {
         return set_named_filter_input(Self, Self->BackgroundInput.Name, VSF::NONE, nullptr);
      }
      return ERR::Okay;
   }
   return set_named_filter_input(Self, Self->BackgroundInput.Name, VSF::REFERENCE, Value);
}

/*********************************************************************************************************************

-FIELD-
BkgdColour: Solid colour drawn beneath the particles when there is no #BkgdFilter.

Stored in straight sRGB RGBA format with components clamped to [0, 1].  Defaults to transparent.  Ignored unless
#BkgdType is `NONE`.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_BkgdColour(extScatterFX *Self, FRGB *Value)
{
   return update_scatter_colour(Self, Self->BkgdColour, Value);
}

/*********************************************************************************************************************

-FIELD-
BkgdType: Selects the source drawn beneath the particles.
Lookup: VSF

Defaults to `NONE`, which draws #BkgdColour.  Setting a standard source (`GRAPHIC`, `ALPHA`, `BKGD` or
`BKGD_ALPHA`) draws the particles over that source and clears #BkgdFilter.  Setting `REFERENCE` requires
#BkgdFilter to be bound before drawing.

*********************************************************************************************************************/

static ERR SCATTERFX_GET_BkgdType(extScatterFX *Self, VSF &Value)
{
   Value = Self->BackgroundInput.Source;
   return ERR::Okay;
}

static ERR SCATTERFX_SET_BkgdType(extScatterFX *Self, VSF Value)
{
   if ((Value IS VSF::NONE) or ((Value >= VSF::GRAPHIC) and (Value <= VSF::BKGD_ALPHA))) {
      return set_named_filter_input(Self, Self->BackgroundInput.Name, Value, nullptr);
   }

   if (Value IS VSF::REFERENCE) {
      if (Self->BackgroundInput.Source != VSF::REFERENCE) {
         Self->BackgroundInput.Source = VSF::REFERENCE;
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
BlendMode: Selects how each particle is composited over the particles and background beneath it.
Lookup: OP

Each particle is composited onto the background and the particles stacked beneath it, in the working colour space of
the effect.  The default is `OVER`.  The following operators are supported, all of which leave the destination
unchanged where a particle is transparent:

<types type="Operator">
<type name="OVER">Draws the particle over the destination.</type>
<type name="ATOP">Draws the particle only where the destination is opaque, preserving the destination's alpha.</type>
<type name="MULTIPLY, SCREEN, DARKEN, LIGHTEN, OVERLAY, HARD_LIGHT, SOFT_LIGHT, DODGE, BURN, DIFFERENCE, EXCLUSION">The separable blend modes of the W3C Compositing and Blending specification.  The result is drawn over the destination with the combined alpha of both.</type>
<type name="PLUS">Adds the particle to the destination, clamping each channel to 1.</type>
<type name="MINUS">Subtracts the particle's colour from the destination's colour.  The result's alpha is the greater of the two alphas, so particles do not cut transparent holes.</type>
</types>

`IN`, `OUT`, `XOR`, `ARITHMETIC`, `INVERT`, `INVERT_RGB` and `CONTRAST` fail with `ERR::NoSupport`, because they would
alter the destination outside of each particle.

*********************************************************************************************************************/

static bool scatter_blend_mode(OP Value, scatter_mode &Mode)
{
   switch (Value) {
      case OP::OVER:       Mode = scatter_mode::OVER; return true;
      case OP::ATOP:       Mode = scatter_mode::ATOP; return true;
      case OP::MULTIPLY:   Mode = scatter_mode::MULTIPLY; return true;
      case OP::SCREEN:     Mode = scatter_mode::SCREEN; return true;
      case OP::DARKEN:     Mode = scatter_mode::DARKEN; return true;
      case OP::LIGHTEN:    Mode = scatter_mode::LIGHTEN; return true;
      case OP::OVERLAY:    Mode = scatter_mode::OVERLAY; return true;
      case OP::HARD_LIGHT: Mode = scatter_mode::HARD_LIGHT; return true;
      case OP::SOFT_LIGHT: Mode = scatter_mode::SOFT_LIGHT; return true;
      case OP::DODGE:      Mode = scatter_mode::DODGE; return true;
      case OP::BURN:       Mode = scatter_mode::BURN; return true;
      case OP::DIFFERENCE: Mode = scatter_mode::DIFFERENCE; return true;
      case OP::EXCLUSION:  Mode = scatter_mode::EXCLUSION; return true;
      case OP::PLUS:       Mode = scatter_mode::PLUS; return true;
      case OP::MINUS:      Mode = scatter_mode::MINUS; return true;
      default:             return false;
   }
}

static ERR SCATTERFX_SET_BlendMode(extScatterFX *Self, OP Value)
{
   scatter_mode mode;
   if (not scatter_blend_mode(Value, mode)) {
      if ((int(Value) < int(OP::OVER)) or (int(Value) > int(OP::OVERLAY))) return ERR::OutOfRange;
      return ERR::NoSupport;
   }
   return update_effect(Self, Self->BlendMode, Value);
}

/*********************************************************************************************************************

-FIELD-
CellHeight: Vertical spacing of the placement lattice.

The value must be finite and greater than zero.  A percentage refers to the height of the filter region.  Defaults to
`12.5%`.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_CellHeight(extScatterFX *Self, Unit &Value)
{
   return update_scatter_unit(Self, Self->CellHeight, Value, true, false);
}

/*********************************************************************************************************************

-FIELD-
CellWidth: Horizontal spacing of the placement lattice.

The value must be finite and greater than zero.  A percentage refers to the width of the filter region.  Defaults to
`12.5%`.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_CellWidth(extScatterFX *Self, Unit &Value)
{
   return update_scatter_unit(Self, Self->CellWidth, Value, true, false);
}

/*********************************************************************************************************************

-FIELD-
ChromaJitter: Maximum random OKLCH chroma offset of each particle.

Each particle's colour receives a random chroma offset in `[-ChromaJitter, +ChromaJitter]`, applied in the OKLCH
colour space after #Tint.  Chroma does not fall below zero.  Gamut mapping reduces chroma as needed and clips colours
near the sRGB gamut boundary.  Neutral (grey) motifs stay neutral unless #HueJitter is also set.  The value must lie
in [0, 0.4] and defaults to 0.  See #HueJitter for the cost of colour variation.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_ChromaJitter(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->ChromaJitter, Value, 0.0, SCATTER_MAX_CHROMA_JITTER);
}

/*********************************************************************************************************************

-FIELD-
Density: Expected number of candidate particles per cell.

The value must lie in [0, 16] and defaults to 1.  A whole number gives exactly that many candidates in every cell, and
the fractional part gives the probability of one more.  When #Spacing is enabled, competing candidates reduce the
number of particles drawn.  Raising the density preserves candidate positions and can change which particles survive.
A value of 0 draws the background alone.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Density(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->Density, Value, 0.0, SCATTER_MAX_DENSITY);
}

/*********************************************************************************************************************

-FIELD-
FlipX: Probability that a particle is mirrored horizontally.

Each particle is reflected about its own vertical axis with this probability, before #Rotation and #RotationJitter
turn it, so asymmetric motifs such as leaves, footprints and scratches appear in both orientations.  A value of 0.5
gives the greatest variety.  The value must lie in [0, 1] and defaults to 0, which never mirrors.

The mirroring of #FlipX and #FlipY is drawn from #Seed independently of placement, so enabling it never moves a
particle or changes its motif, size, rotation or colour.  It does not add to the cost of drawing.

When #RotationJitter is 180, the default, a vertical flip looks the same as a horizontal flip combined with a half
turn, so #FlipX and #FlipY have the same effect and setting both adds no variety.  Use #FlipX alone for motifs that
keep an upright orientation through a limited #RotationJitter, and #FlipY where motifs may also turn upside down.

Mirroring reflects the motif's pixels only.  Motifs that encode directions in their colour channels, such as normal
maps, are not corrected for the reflection, just as they are not corrected for rotation.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_FlipX(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->FlipX, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
FlipY: Probability that a particle is mirrored vertically.

Each particle is reflected about its own horizontal axis with this probability, before #Rotation and #RotationJitter
turn it.  The value must lie in [0, 1] and defaults to 0, which never mirrors.  See #FlipX for how mirroring
interacts with rotation.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_FlipY(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->FlipY, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
HueJitter: Maximum random OKLCH hue rotation of each particle, in degrees.

Each particle's colour is rotated by a random angle in `[-HueJitter, +HueJitter]` around the OKLCH hue circle, after
#Tint is applied.  Every pixel of a particle receives the same offset, so a motif keeps its internal shading while
copies of it differ in hue.  Neutral (grey) colours have no hue to rotate; when #HueJitter is non-zero they are given
a random hue instead, which is only visible if #ChromaJitter is also set.  The value must lie in [0, 180] and
defaults to 0.

The offsets of #HueJitter, #ChromaJitter and #LightJitter are drawn from #Seed independently of placement, so
enabling them never moves a particle or changes its motif.  Colour variation converts each drawn pixel to OKLCH and
back, which makes particles noticeably more expensive to draw.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_HueJitter(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->HueJitter, Value, 0.0, SCATTER_MAX_HUE_JITTER);
}

/*********************************************************************************************************************

-FIELD-
Jitter: Random displacement of each particle within its cell.

The value must lie in [0, 1] and defaults to 1.  At 0, particles are centred in their cells, giving a regular grid.
At 1, a particle's centre can lie anywhere in its cell.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Jitter(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->Jitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
LayerOpacity: Multiplies particle opacity between consecutive layers.

Particles of layer `L` have their opacity multiplied by `LayerOpacity^L`, so finer layers can fade into the coarser
layers beneath them.  The value must lie in [0, 1] and defaults to 0.5.  It has no effect unless #Layers is greater
than 1.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_LayerOpacity(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->LayerOpacity, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Layers: Number of progressively smaller scatter layers.

Each layer scatters particles independently over its own lattice.  Layer `L` multiplies #CellWidth, #CellHeight and
#Size by `LayerScale^L` and particle opacity by `LayerOpacity^L`.  Layers are composited from the coarsest (layer 0)
to the finest, so smaller particles lie on top.  Adding a layer never moves the particles of existing layers.

The value must lie in [1, 8] and defaults to 1.  Rendering cost grows quickly with each layer, because a layer with
half the cell size has four times as many cells.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Layers(extScatterFX *Self, int Value)
{
   if ((Value < 1) or (Value > SCATTER_MAX_LAYERS)) return ERR::OutOfRange;
   return update_effect(Self, Self->Layers, Value);
}

/*********************************************************************************************************************

-FIELD-
LayerScale: Multiplies cell size and particle size between consecutive layers.

The value must lie in [0.1, 1] and defaults to 0.5, which halves the cells and particles of each successive layer.
It has no effect unless #Layers is greater than 1.  If #PeriodX or #PeriodY is set, the period of every layer must be
a whole number of that layer's cells; see #PeriodX.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_LayerScale(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->LayerScale, Value, SCATTER_MIN_LAYER_SCALE, 1.0);
}

/*********************************************************************************************************************

-FIELD-
LightJitter: Maximum random OKLCH lightness offset of each particle.

Each particle's colour receives a random lightness offset in `[-LightJitter, +LightJitter]`, applied in the OKLCH
colour space after #Tint, with the result clamped to [0, 1].  The value must lie in [0, 1] and defaults to 0.  See
#HueJitter for the cost of colour variation.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_LightJitter(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->LightJitter, Value, 0.0, SCATTER_MAX_LIGHT_JITTER);
}

/*********************************************************************************************************************

-FIELD-
Opacity: Multiplies the opacity of every particle.

The value must lie in [0, 1] and defaults to 1.  The background is not affected.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Opacity(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->Opacity, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
OriginX: Horizontal origin of the placement lattice.

The value must be finite and defaults to 0.  It is measured from the left edge of the filter region, and a
percentage refers to the width of the filter region.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_OriginX(extScatterFX *Self, Unit &Value)
{
   return update_scatter_unit(Self, Self->OriginX, Value, false, false);
}

/*********************************************************************************************************************

-FIELD-
OriginY: Vertical origin of the placement lattice.

The value must be finite and defaults to 0.  It is measured from the top edge of the filter region, and a percentage
refers to the height of the filter region.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_OriginY(extScatterFX *Self, Unit &Value)
{
   return update_scatter_unit(Self, Self->OriginY, Value, false, false);
}

/*********************************************************************************************************************

-FIELD-
PeriodX: Repeats the scatter horizontally after this number of cells.

When set, the particles of each cell are repeated every `PeriodX` cells across the lattice, so the output tiles
seamlessly with a horizontal period of `PeriodX * CellWidth` primitive units, measured from #OriginX.  Particles that
cross the period boundary reappear at the opposite edge.  Feed the result to @TileFX with a tile of that size to
repeat it efficiently.

The value counts cells of the base layer, must lie in [0, 1048576] and defaults to 0, which disables horizontal
repetition.  With several #Layers, `PeriodX / LayerScale^L` must be a whole number for every layer `L`, which is
always true for the default #LayerScale of 0.5.  Otherwise drawing fails with `ERR::InvalidValue`.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_PeriodX(extScatterFX *Self, int Value)
{
   if ((Value < 0) or (Value > SCATTER_MAX_PERIOD)) return ERR::OutOfRange;
   return update_effect(Self, Self->PeriodX, Value);
}

/*********************************************************************************************************************

-FIELD-
PeriodY: Repeats the scatter vertically after this number of cells.

The value counts cells of the base layer, must lie in [0, 1048576] and defaults to 0, which disables vertical
repetition.  The vertical period is `PeriodY * CellHeight` primitive units, measured from #OriginY.  See #PeriodX.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_PeriodY(extScatterFX *Self, int Value)
{
   if ((Value < 0) or (Value > SCATTER_MAX_PERIOD)) return ERR::OutOfRange;
   return update_effect(Self, Self->PeriodY, Value);
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects a colour image or a floating-point height map.
Lookup: FOM

`IMAGE`, the default, draws coloured particles to an RGBA8 image.  `HEIGHT` writes a floating-point `SCALAR_F32`
height map for numerical consumers such as @LightingFX, @CompositeFX and @MathFX.  A `HEIGHT` effect cannot be the
final step in a filter.  Other values fail with `ERR::OutOfRange`.

In `HEIGHT` mode, the height of a particle at each pixel is the alpha of its motif, multiplied by #Opacity (including
its parameter map), `LayerOpacity^L` and the anti-aliased coverage of the particle's edges.  A motif with a soft alpha
profile, such as a radial gradient, therefore produces a domed particle, while an opaque motif produces a flat-topped
one.  Colour, #Tint, #TintAmount and the OKLCH colour jitters are ignored.  #BlendMode selects how particles combine:

<types type="Operator">
<type name="OVER, PLUS">Particle heights are added to the height beneath them, so that overlapping particles stack and the edges of upper particles remain visible.  This is the default.</type>
<type name="LIGHTEN">Each pixel keeps the greater of its current height and the particle's height, so that overlapping particles merge rather than stack.</type>
</types>

Other blend modes fail with `ERR::NoSupport` when drawn.  Heights are not clamped, so stacked particles can exceed 1.

The background supplies the base height.  With #BkgdType set to `NONE`, the base is the alpha of #BkgdColour, which
is 0 by default.  Otherwise #BkgdFilter or the standard source is read as a native scalar height, such as the
`HEIGHT` output of @TurbulenceFX, or as the alpha of an image.  Pixels outside of the primitive subregion are 0.

The input requirement of #BkgdFilter follows the output mode: a native scalar producer can be bound only while
`OutputMode` is `HEIGHT`.  Set the output mode first, and note that returning to `IMAGE` with a scalar background
still bound makes the filter fail to draw.  In SVG, the mode is set with `xvg:outputMode="height"`.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_OutputMode(extScatterFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT)) return ERR::OutOfRange;

   if (Self->OutputMode != Value) {
      Self->OutputMode = Value;
      const bool scalar = Value IS FOM::HEIGHT;
      Self->Extension.Format = scalar ? filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8;
      Self->BackgroundInput.Contract.Kind = scalar ? filter_input_kind::SCALAR_MAP : filter_input_kind::IMAGE;
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Particles: The motifs to scatter, with their selection weights.

The list is an array of ScatterParticle structures.  Assigning an array replaces the entire list.  The new list is
validated before it is applied, so the existing list is retained if an error is returned.

!ScatterParticle

The SourceType of an entry is `REFERENCE`, `GRAPHIC`, `ALPHA`, `BKGD`, `BKGD_ALPHA` or `NONE`.  A `REFERENCE` entry
requires the EffectID of an earlier effect in the same filter that produces a colour image.  The EffectID is reset to
zero for all other source types.

X, Y, Width and Height optionally select a rectangle of the source in primitive units.  Set Width and Height to 0 to
use the whole subregion of a referenced effect, or the whole filter region for a standard source.  Otherwise both
must be greater than zero.

Each particle selects an entry at random with a probability in proportion to its Weight, which must be finite and
zero or greater.  An entry with a Weight of 0 or a SourceType of `NONE` is retained but is never selected and does
not read its source, so that entries can be toggled without rebuilding the list.  A non-empty list must have at
least one active entry.  The list is limited to 128 entries.

If a referenced effect is removed from the filter, the EffectID of its entry is reset to zero and the SourceType
remains `REFERENCE`, so drawing fails until a new list is assigned.

-ERRORS-
Okay:
ArrayFull: The list has more than 128 entries.
OutOfRange: A Weight is negative, or a rectangle has a negative size or only one zero dimension.
InvalidValue: A value is not finite, the list has no active entries, or a referenced effect does not belong to the
same filter or does not precede the ScatterFX.
NoSupport: A SourceType is not supported, or a referenced effect does not produce a colour image.
DoesNotExist: The EffectID of an active `REFERENCE` entry does not refer to an existing object.
Recursion: An entry references the ScatterFX itself.
-END-

*********************************************************************************************************************/

static ERR SCATTERFX_GET_Particles(extScatterFX *Self, std::span<ScatterParticle> &Value)
{
   Value = Self->Particles;
   return ERR::Okay;
}

static ERR SCATTERFX_SET_Particles(extScatterFX *Self, std::span<const ScatterParticle> &Value)
{
   if (Value.size() > SCATTER_MAX_PARTICLES) return ERR::ArrayFull;

   std::vector<ScatterParticle> particles;
   std::vector<objFilterEffect *> producers;
   particles.reserve(Value.size());
   producers.reserve(Value.size());
   bool active = false;

   for (size_t i = 0; i < Value.size(); i++) {
      auto particle = Value[i];

      if ((not std::isfinite(particle.Weight)) or (not std::isfinite(particle.X)) or
          (not std::isfinite(particle.Y)) or (not std::isfinite(particle.Width)) or
          (not std::isfinite(particle.Height))) return ERR::InvalidValue;
      if (particle.Weight < 0) return ERR::OutOfRange;
      if ((particle.Width < 0) or (particle.Height < 0)) return ERR::OutOfRange;
      if ((particle.Width > 0) != (particle.Height > 0)) return ERR::OutOfRange;

      objFilterEffect *effect = nullptr;
      switch (particle.SourceType) {
         case VSF::REFERENCE:
            if (particle.EffectID) {
               effect = (objFilterEffect *)GetObjectPtr(particle.EffectID);
               if (not effect) return ERR::DoesNotExist;
               if (auto error = check_filter_reference(Self, effect, filter_input_role::PARTICLE, i);
                   error != ERR::Okay) return error;
               if (auto error = validate_filter_input_format(Self, glScatterParticleContract, effect);
                   error != ERR::Okay) return error;
            }
            else if (particle.Weight > 0) return ERR::DoesNotExist;
            break;

         case VSF::NONE:
         case VSF::GRAPHIC:
         case VSF::ALPHA:
         case VSF::BKGD:
         case VSF::BKGD_ALPHA:
            particle.EffectID = 0;
            break;

         default:
            return ERR::NoSupport;
      }

      if (scatter_particle_active(particle)) active = true;
      particles.push_back(particle);
      producers.push_back(effect);
   }

   if ((not particles.empty()) and (not active)) return ERR::InvalidValue;

   Self->Particles = std::move(particles);
   Self->Producers = std::move(producers);
   if (Self->Filter) Self->Filter->GraphRevision++;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: Selects interpolation when motifs are resized and rotated.
Lookup: VSM

Accepts `AUTO`, `NEIGHBOUR` and `BILINEAR` (the default).  `AUTO` is drawn as `BILINEAR`, which also anti-aliases
the edges of each particle.  `NEIGHBOUR` reads the nearest motif pixel and gives particles hard edges.  Other values
fail with `ERR::NoSupport`.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_ResampleMethod(extScatterFX *Self, VSM Value)
{
   if ((Value != VSM::AUTO) and (Value != VSM::NEIGHBOUR) and (Value != VSM::BILINEAR)) return ERR::NoSupport;
   return update_effect(Self, Self->ResampleMethod, Value);
}

/*********************************************************************************************************************

-FIELD-
Rotation: Nominal clockwise rotation of each particle, in degrees.

The value must be finite and defaults to 0.  Particles rotate about their centres.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Rotation(extScatterFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   return update_effect(Self, Self->Rotation, Value);
}

/*********************************************************************************************************************

-FIELD-
RotationJitter: Maximum random rotation of each particle away from #Rotation, in degrees.

Each particle is rotated by a random angle within `±RotationJitter` of #Rotation.  The value must be finite and
zero or greater.  Defaults to 180, which gives every orientation.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_RotationJitter(extScatterFX *Self, double Value)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if (Value < 0) return ERR::OutOfRange;
   return update_effect(Self, Self->RotationJitter, Value);
}

/*********************************************************************************************************************

-FIELD-
Seed: Selects deterministic placement, motif choice, variation and stacking order.

Any 64-bit integer is accepted, including 0, which is the default.  The same seed always produces the same result.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Seed(extScatterFX *Self, int64_t Value)
{
   return update_effect(Self, Self->Seed, Value);
}

/*********************************************************************************************************************

-FIELD-
Size: Nominal length of the longest side of each particle.

The motif's aspect ratio is preserved, so its shorter side is scaled in proportion.  The value must be finite and
zero or greater.  A percentage refers to the normalised diagonal of the filter region.  Defaults to `10%`.  A value
of 0 draws no particles.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Size(extScatterFX *Self, Unit &Value)
{
   return update_scatter_unit(Self, Self->Size, Value, false, true);
}

/*********************************************************************************************************************

-FIELD-
SizeJitter: Maximum fractional random change in the size of each particle.

Each particle's size is multiplied by a random factor in `1 ± SizeJitter`.  The value must lie in [0, 1] and
defaults to 0.25.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_SizeJitter(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->SizeJitter, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
Spacing: Removes particles whose scaled footprints overlap, controlling overlap within each layer.

Each particle's footprint is its rotated bounding rectangle, scaled about its centre by this factor.  A candidate is
removed if its footprint overlaps the footprint of any candidate stacked above it in the same layer, so the topmost
particles always survive.  Footprints that only touch do not overlap.  Every higher candidate is tested, including
those that are themselves removed, so the result is a sparse spacing rather than the tightest packing.

A value of 1 prevents the bounding rectangles of particles from overlapping, although a motif that does not fill its
rectangle will leave visible gaps.  Lower values permit partial overlap, and higher values enforce a gap; two
particles of equal size and orientation that sit side by side are separated by at least `Spacing - 1` times their
width.  Particles in different #Layers never compete, and fully transparent particles and motifs without pixels
neither compete nor block others.

The value must lie in [0, 4] and defaults to 0, which disables overlap tests so that all candidates are drawn.
Enabling spacing increases the cost of drawing, because neighbouring cells must be examined for every drawn cell.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Spacing(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->Spacing, Value, 0.0, SCATTER_MAX_SPACING);
}

/*********************************************************************************************************************

-FIELD-
Tint: Colour that multiplies the colour of each particle.

Stored in straight sRGB RGBA format with components clamped to [0, 1].  The alpha component is ignored.  Defaults to
white.  #TintAmount controls the strength of the tint.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_Tint(extScatterFX *Self, FRGB *Value)
{
   return update_scatter_colour(Self, Self->Tint, Value);
}

/*********************************************************************************************************************

-FIELD-
TintAmount: Strength of the #Tint applied to each particle.

The value must lie in [0, 1] and defaults to 0.  At 0 particles keep the colours of their motif, and at 1 the motif
colours are multiplied by #Tint.

*********************************************************************************************************************/

static ERR SCATTERFX_SET_TintAmount(extScatterFX *Self, double Value)
{
   return update_scatter_range(Self, Self->TintAmount, Value, 0.0, 1.0);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feScatter`.  Each #Particles entry is written as an `xvg:particle` child with `in`, `rect` and
`weight` attributes, and each parameter map as an `xvg:param` child.  Fields at their default values are omitted.
-END-

*********************************************************************************************************************/

ERR scatter_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &Effect = (const extScatterFX &)Base;
   auto same_length = [](const Unit &A, const Unit &B) {
      return (A.Value IS B.Value) and (A.scaled() IS B.scaled());
   };

   Element.Name = "xvg:feScatter";

   if (Effect.BkgdColour.Red or Effect.BkgdColour.Green or Effect.BkgdColour.Blue or
       Effect.BkgdColour.Alpha) {
      write_filter_xml_colour(Element, "backgroundColour", Effect.BkgdColour);
   }

   if (Effect.Seed) Element.attribute("seed", Effect.Seed);

   const Unit default_cell(0.125, FD_SCALED);
   if ((not same_length(Effect.CellWidth, default_cell)) or (not same_length(Effect.CellHeight, default_cell))) {
      if (same_length(Effect.CellWidth, Effect.CellHeight)) {
         Element.attribute("cellSize", format_filter_xml_unit(Element, Effect.CellWidth));
      }
      else {
         Element.attribute("cellSize", format_filter_xml_units(Element, Effect.CellWidth, Effect.CellHeight));
      }
   }

   if ((Effect.OriginX.Value != 0) or (Effect.OriginY.Value != 0)) {
      Element.attribute("origin", format_filter_xml_units(Element, Effect.OriginX, Effect.OriginY));
   }

   if (Effect.Density != 1.0) Element.attribute("density", Effect.Density);
   if (Effect.Jitter != 1.0) Element.attribute("jitter", Effect.Jitter);
   if (not same_length(Effect.Size, Unit(0.1, FD_SCALED))) {
      Element.attribute("size", format_filter_xml_unit(Element, Effect.Size));
   }
   if (Effect.SizeJitter != 0.25) Element.attribute("sizeJitter", Effect.SizeJitter);
   if (Effect.Rotation != 0) Element.attribute("rotation", Effect.Rotation);
   if (Effect.RotationJitter != 180.0) Element.attribute("rotationJitter", Effect.RotationJitter);
   if (Effect.AspectJitter != 0) Element.attribute("aspectJitter", Effect.AspectJitter);
   if (Effect.Spacing != 0.0) Element.attribute("spacing", Effect.Spacing);
   if (Effect.FlipX != 0) Element.attribute("flipX", Effect.FlipX);
   if (Effect.FlipY != 0) Element.attribute("flipY", Effect.FlipY);
   if (Effect.Opacity != 1.0) Element.attribute("opacity", Effect.Opacity);

   // The alpha component of the tint is ignored, so only its colour is written.

   const FRGB tint = { Effect.Tint.Red, Effect.Tint.Green, Effect.Tint.Blue, 1.0f };
   if ((tint.Red != 1.0f) or (tint.Green != 1.0f) or (tint.Blue != 1.0f)) {
      write_filter_xml_colour(Element, "tint", tint);
   }

   if (Effect.TintAmount != 0) Element.attribute("tintAmount", Effect.TintAmount);
   if (Effect.HueJitter != 0) Element.attribute("hueJitter", Effect.HueJitter);
   if (Effect.ChromaJitter != 0) Element.attribute("chromaJitter", Effect.ChromaJitter);
   if (Effect.LightJitter != 0) Element.attribute("lightJitter", Effect.LightJitter);
   if (Effect.Layers != 1) Element.attribute("layers", Effect.Layers);
   if (Effect.LayerScale != 0.5) Element.attribute("layerScale", Effect.LayerScale);
   if (Effect.LayerOpacity != 0.5) Element.attribute("layerOpacity", Effect.LayerOpacity);

   switch (Effect.BlendMode) {
      case OP::OVER:       break;
      case OP::ATOP:       Element.attribute("blendMode", "atop"); break;
      case OP::MULTIPLY:   Element.attribute("blendMode", "multiply"); break;
      case OP::SCREEN:     Element.attribute("blendMode", "screen"); break;
      case OP::DARKEN:     Element.attribute("blendMode", "darken"); break;
      case OP::LIGHTEN:    Element.attribute("blendMode", "lighten"); break;
      case OP::OVERLAY:    Element.attribute("blendMode", "overlay"); break;
      case OP::HARD_LIGHT: Element.attribute("blendMode", "hard-light"); break;
      case OP::SOFT_LIGHT: Element.attribute("blendMode", "soft-light"); break;
      case OP::DODGE:      Element.attribute("blendMode", "colour-dodge"); break;
      case OP::BURN:       Element.attribute("blendMode", "colour-burn"); break;
      case OP::DIFFERENCE: Element.attribute("blendMode", "difference"); break;
      case OP::EXCLUSION:  Element.attribute("blendMode", "exclusion"); break;
      case OP::PLUS:       Element.attribute("blendMode", "plus"); break;
      case OP::MINUS:      Element.attribute("blendMode", "minus"); break;
      default:             return ERR::NoSupport;
   }

   if ((Effect.PeriodX != 0) or (Effect.PeriodY != 0)) {
      if (Effect.PeriodX IS Effect.PeriodY) Element.attribute("period", Effect.PeriodX);
      else Element.attribute("period", Element.number(Effect.PeriodX) + ' ' + Element.number(Effect.PeriodY));
   }

   write_filter_xml_resample_keyword(Element, Effect.ResampleMethod);

   if (Effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");

   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_scatter_def.c"

static const FieldArray clScatterFXFields[] = {
   { "Seed",              FDF_INT64|FDF_RW, nullptr, SCATTERFX_SET_Seed },
   { "CellWidth",         FDF_UNIT|FDF_RW, nullptr, SCATTERFX_SET_CellWidth },
   { "CellHeight",        FDF_UNIT|FDF_RW, nullptr, SCATTERFX_SET_CellHeight },
   { "OriginX",           FDF_UNIT|FDF_RW, nullptr, SCATTERFX_SET_OriginX },
   { "OriginY",           FDF_UNIT|FDF_RW, nullptr, SCATTERFX_SET_OriginY },
   { "Size",              FDF_UNIT|FDF_RW, nullptr, SCATTERFX_SET_Size },
   { "Density",           FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_Density },
   { "Jitter",            FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_Jitter },
   { "SizeJitter",        FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_SizeJitter },
   { "Rotation",          FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_Rotation },
   { "RotationJitter",    FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_RotationJitter },
   { "AspectJitter",      FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_AspectJitter },
   { "Opacity",           FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_Opacity },
   { "TintAmount",        FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_TintAmount },
   { "HueJitter",         FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_HueJitter },
   { "ChromaJitter",      FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_ChromaJitter },
   { "LightJitter",       FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_LightJitter },
   { "FlipX",             FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_FlipX },
   { "FlipY",             FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_FlipY },
   { "LayerScale",        FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_LayerScale },
   { "LayerOpacity",      FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_LayerOpacity },
   { "Spacing",           FDF_DOUBLE|FDF_RW, nullptr, SCATTERFX_SET_Spacing },
   { "BkgdColour",        FDF_STRUCT|FDF_RW, nullptr, SCATTERFX_SET_BkgdColour, "FRGB" },
   { "Tint",              FDF_STRUCT|FDF_RW, nullptr, SCATTERFX_SET_Tint, "FRGB" },
   { "BlendMode",         FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SCATTERFX_SET_BlendMode, &clScatterFXOP },
   { "ResampleMethod",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SCATTERFX_SET_ResampleMethod, &clScatterFXVSM },
   { "Layers",            FDF_INT|FDF_RW, nullptr, SCATTERFX_SET_Layers },
   { "PeriodX",           FDF_INT|FDF_RW, nullptr, SCATTERFX_SET_PeriodX },
   { "PeriodY",           FDF_INT|FDF_RW, nullptr, SCATTERFX_SET_PeriodY },
   { "OutputMode",        FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, SCATTERFX_SET_OutputMode, &clScatterFXFOM },
   // Virtual fields
   { "Particles",         FDF_VIRTUAL|FDF_STRUCT|FDF_ARRAY|FDF_RW|FDF_PURE, SCATTERFX_GET_Particles, SCATTERFX_SET_Particles, "ScatterParticle" },
   { "BkgdFilter",        FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, SCATTERFX_GET_BkgdFilter, SCATTERFX_SET_BkgdFilter, CLASSID::FILTEREFFECT },
   { "BkgdType",          FDF_VIRTUAL|FDF_INT|FDF_LOOKUP|FDF_RW|FDF_PURE, SCATTERFX_GET_BkgdType, SCATTERFX_SET_BkgdType, &clScatterFXVSF },
   { "XMLDef",            FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_scatterfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::SCATTERFX),
      fl::Name("ScatterFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clScatterFXActions),
      fl::Fields(clScatterFXFields),
      fl::Size(sizeof(extScatterFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

void clear_scatterfx_references(extFilterEffect *Effect, objFilterEffect *Producer)
{
   auto scatter = (extScatterFX *)Effect;
   for (size_t i = 0; i < scatter->Particles.size(); i++) {
      if ((not Producer) or (scatter->Producers[i] IS Producer)) {
         scatter->Particles[i].EffectID = 0;
         scatter->Producers[i] = nullptr;
      }
   }
}

size_t scatterfx_particle_count(const extFilterEffect *Effect)
{
   return ((const extScatterFX *)Effect)->Particles.size();
}

void scatterfx_particle_input(const extFilterEffect *Effect, size_t Index, VSF &Source, objFilterEffect *&Producer,
   filter_input_contract &Contract)
{
   const auto scatter = (const extScatterFX *)Effect;
   const bool active = scatter_particle_active(scatter->Particles[Index]);
   Source = active ? scatter->Particles[Index].SourceType : VSF::NONE;
   Producer = active ? scatter->Producers[Index] : nullptr;
   Contract = glScatterParticleContract;
}

void scatterfx_particle_source_rect(const extFilterEffect *Effect, size_t Index, const filter_render_context &Render,
   double UnitOX, double UnitOY, double UnitWidth, double UnitHeight, TClipRectangle<double> &Read)
{
   const auto &particle = ((const extScatterFX *)Effect)->Particles[Index];
   Read = Render.FilterRegion;
   if ((particle.Width > 0) and (particle.Height > 0)) {
      Read = { UnitOX + particle.X * UnitWidth, UnitOY + particle.Y * UnitHeight,
         UnitOX + (particle.X + particle.Width) * UnitWidth,
         UnitOY + (particle.Y + particle.Height) * UnitHeight };
      Read.shrinking(Render.FilterRegion);
   }
}

// Maps are sampled at the centres of drawn particles and at the centres of any neighbours that can block them.
// Include the anti-aliased fringe and allow one more pixel for bilinear sampling.

static std::pair<double, double> scatter_map_reach(const extFilterEffect *Base,
   const filter_render_context &Render, bool PointSampled, bool)
{
   if (not PointSampled) return {};

   const auto &effect = *(const extScatterFX *)Base;
   const bool bounding_box = Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX;
   const double scale_x = bounding_box ? Render.ClientBounds.width() : 1.0;
   const double scale_y = bounding_box ? Render.ClientBounds.height() : 1.0;
   if ((scale_x <= 0) or (scale_y <= 0)) return {};

   const double diagonal = filter_render_context::normalised_diagonal(Render.FilterRegion.width() / scale_x,
      Render.FilterRegion.height() / scale_y);
   double min_size, max_size;
   param_range_bounds(&effect, SCATTER_PARAM_SIZE, filter_length(effect.Size, diagonal, effect.Size.Value),
      min_size, max_size, diagonal);
   double min_jitter, max_jitter;
   param_range_bounds(&effect, SCATTER_PARAM_SIZE_JITTER, effect.SizeJitter, min_jitter, max_jitter);
   const double radius = scatter_max_radius(max_size, max_jitter) * (1.0 + 2.0 * effect.Spacing);
   if ((not std::isfinite(radius)) or (radius <= 0)) return {};

   agg::trans_affine to_scene;
   to_scene.scale(scale_x, scale_y);
   to_scene *= Render.ToScene;
   return { radius * std::hypot(to_scene.sx, to_scene.shx) + 3, radius * std::hypot(to_scene.shy, to_scene.sy) + 3 };
}

//********************************************************************************************************************

filter_operation describe_scatterfx(const extFilterEffect *Effect)
{
   return {
      .Inputs = filter_inputs::SCATTER,
      .Format = ((const extScatterFX *)Effect)->OutputMode IS FOM::HEIGHT ?
                filter_surface_format::SCALAR_F32 : filter_surface_format::RGBA8,
      .NumericClipValue = 0.0f,
      .PointReach = scatter_map_reach
   };
}

#ifdef UNIT_TESTS
#include "../filter_oklch.h"
#include "../tests/unit_filter_scatter.cpp"
#endif

static ERR bind_scatter_xml(const extFilterEffect &Effect, filter_xml_element &Element,
   const filter_positions &Positions, size_t Consumer, std::span<filter_xml_element> Graph)
{
   if (not Effect.Filter) return ERR::InvalidState;

   const auto &effect = (const extScatterFX &)Effect;
   for (size_t i = 0; i < effect.Particles.size(); i++) {
      const auto &particle = effect.Particles[i];
      auto &node = Element.child("xvg:particle");
      const bool unresolved = (particle.SourceType IS VSF::REFERENCE) and (not effect.Producers[i]);
      if ((particle.SourceType IS VSF::NONE) or (unresolved and (particle.Weight IS 0))) node.attribute("in", "none");
      else if (auto error = bind_filter_xml_input(node, "in", particle.SourceType, effect.Producers[i], Positions,
          Consumer, Graph); error != ERR::Okay) return error;

      if ((particle.Width > 0) and (particle.Height > 0)) {
         node.attribute("rect", node.number(particle.X) + ' ' + node.number(particle.Y) + ' ' +
            node.number(particle.Width) + ' ' + node.number(particle.Height));
      }
      if (particle.Weight != 1.0) node.attribute("weight", particle.Weight);
      if (not node.Valid) return ERR::InvalidValue;
   }
   return ERR::Okay;
}

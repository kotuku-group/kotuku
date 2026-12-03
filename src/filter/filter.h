// Private header for the Filter module.  The module implements VectorFilter, FilterEffect and the effect classes on
// top of the Vector module's private structures (../vector/vector.h, supplied as the precompiled header).

#pragma once

#include <bs_thread_pool.h>
#include "filter_sampling.h"
#include "../link/filter_resource.h"

extern OBJECTPTR clVectorFilter, clFilterEffect, clImageFX, clSourceFX, clBlurFX, clColourFX, clCompositeFX;
extern OBJECTPTR clConvolveFX, clFloodFX, clMergeFX, clMorphologyFX, clOffsetFX, clTileFX, clTurbulenceFX;
extern OBJECTPTR clRemapFX, clLightingFX, clDisplacementFX, clWaveFunctionFX, clCellularFX, clPavingFX;
extern OBJECTPTR clGradientMapFX, clMathFX, clLookupFX, clScatterFX, clFlowFX, clWeaveFX;
extern OBJECTPTR clRefractionFX, clEdgeFX, clPercentileFX, clChannelFX, clSymmetryFX;

extern ERR init_blurfx(void);
extern ERR init_cellularfx(void);
extern ERR init_channelfx(void);
extern ERR init_colourfx(void);
extern ERR init_compositefx(void);
extern ERR init_convolvefx(void);
extern ERR init_displacementfx(void);
extern ERR init_edgefx(void);
extern ERR init_filter(void);
extern ERR init_filtereffect(void);
extern ERR init_floodfx(void);
extern ERR init_flowfx(void);
extern ERR init_gradientmapfx(void);
extern ERR init_imagefx(void);
extern ERR init_lightingfx(void);
extern ERR init_lookupfx(void);
extern ERR init_refractionfx(void);
extern ERR init_mathfx(void);
extern ERR init_mergefx(void);
extern ERR init_morphfx(void);
extern ERR init_offsetfx(void);
extern ERR init_pavingfx(void);
extern ERR init_percentilefx(void);
extern ERR init_remapfx(void);
extern ERR init_scatterfx(void);
extern ERR init_sourcefx(void);
extern ERR init_symmetryfx(void);
extern ERR init_tilefx(void);
extern ERR init_turbulencefx(void);
extern ERR init_wavefunctionfx(void);
extern ERR init_weavefx(void);

#ifdef UNIT_TESTS
extern void filter_unit_tests(std::string_view, int &, int &);
#endif

//********************************************************************************************************************
// Resource limits for a single filter pipeline.

constexpr size_t MAX_FILTER_EFFECTS = 4096;                     // Maximum effects in one pipeline
constexpr size_t MAX_FILTER_INPUTS = 65536;                     // Maximum input bindings across all effects
constexpr size_t MAX_FILTER_SURFACE_BYTES = 256 * 1024 * 1024;  // Maximum live surface storage during a draw
constexpr size_t MAX_RETAINED_FILTER_BYTES = 64 * 1024 * 1024;  // Maximum idle storage retained between draws

enum class filter_surface_format { RGBA8, SCALAR_F32, VECTOR_F32 };

//********************************************************************************************************************
// A storage slot for an intermediate filter result.  Slots own their backing memory and are recycled through the
// filter's free list.  A bitmap is attached on demand when a slot holds an RGBA8 image.

struct filter_surface {
   filter_surface *Next = nullptr; // Link in the free list or a working list
   std::unique_ptr<uint8_t[]> Data; // Backing memory, shared with the attached bitmap if any
   size_t Bytes; // Size of Data
   bool Numerical; // True if the slot holds float samples; such slots are only recycled for numerical results
   OBJECTID BitmapID = 0; // Bitmap bound to Data on demand, otherwise zero

   ~filter_surface() {
      if (auto object = BitmapID ? GetObjectPtr(BitmapID) : nullptr; object) {
         auto bitmap = (objBitmap *)object;
         bitmap->Data = nullptr;
         bitmap->CreatorMeta = nullptr;
         FreeResource(bitmap);
      }
   }
};

//********************************************************************************************************************
// Enumerations that describe how effects consume their inputs.

enum class filter_input_role { INPUT, MIX, MERGE, NAMED, PARAMETER, PARTICLE };
enum class filter_inputs { GENERATOR, SINGLE, DUAL, MERGE, SCATTER };
enum class filter_input_kind { IMAGE, SCALAR_MAP, VECTOR_MAP, ANY };
enum class filter_access { POINTWISE, BOUNDED, FULL_INPUT };
enum class filter_map_channel { RED, GREEN, BLUE, ALPHA, LUMINANCE };
enum class filter_bitmap_conversion { NONE, UNIT_CHANNELS };
using filter_map_value = std::array<float, 2>;

inline filter_map_channel map_channel(MCH Channel)
{
   switch (Channel) {
      case MCH::GREEN:     return filter_map_channel::GREEN;
      case MCH::BLUE:      return filter_map_channel::BLUE;
      case MCH::ALPHA:     return filter_map_channel::ALPHA;
      case MCH::LUMINANCE: return filter_map_channel::LUMINANCE;
      default:             return filter_map_channel::RED;
   }
}

static_assert((sizeof(float) IS 4) and std::numeric_limits<float>::is_iec559);
constexpr float INVALID_FILTER_SAMPLE = std::numeric_limits<float>::quiet_NaN();

//********************************************************************************************************************
// Describes how far an effect reads beyond each output pixel.  The renderer sums the reach of every effect to size
// the processing margin around the filter region.

struct filter_sampling {
   static constexpr double UNBOUNDED = std::numeric_limits<double>::infinity();
   filter_access Access = filter_access::POINTWISE; // How the effect reads its input relative to each output pixel
   double X = 0, Y = 0; // Conservative device-pixel reach.  Full input may apply along only one axis.
   bool EntireRegion = false; // Process the full filter region, beyond the page margin, if it can be allocated
   ERR Error = ERR::Okay; // Error reported while resolving the sampling reach
};

//********************************************************************************************************************
// The input arrangement and sampling reach of an effect class.  See describe_filter_operation().

struct filter_step;

struct filter_operation {
   filter_inputs Inputs; // The standard input fields that the effect consumes
   // Returns the effect's sampling reach for its current settings and planned inputs.  The default is pointwise.
   filter_sampling (*Sampling)(const filter_step &) = [](const filter_step &) -> filter_sampling { return {}; };
   filter_input_kind Primary = filter_input_kind::IMAGE; // Contract kind of the ordinary Input binding
   filter_surface_format Format = filter_surface_format::RGBA8; // Result format for the effect's current settings
   bool InputFormat = false; // Inherit the Input format, subject to any non-IMAGE Primary contract
   bool InputRegion = true;  // The Input binding contributes to the default primitive subregion
   filter_input_kind Secondary = filter_input_kind::IMAGE; // Contract kind of the Mix binding of DUAL effects
   bool PrimaryOptional = false;   // Allow SourceType == VSF::NONE on Input
   bool SecondaryOptional = false; // Allow MixType == VSF::NONE on Mix
   float NumericClipValue = INVALID_FILTER_SAMPLE; // Fill value for unrendered or clipped numerical pixels
};

//********************************************************************************************************************
// The requirements that an effect places on one of its inputs, including how numerical maps are derived from RGBA8
// producers and how samples outside of the valid region are resolved.

struct filter_input_contract {
   filter_input_kind Kind = filter_input_kind::IMAGE; // An RGBA8 image, or a scalar or vector map
   bool ContributesRegion = true; // If true, the input is considered when defaulting the primitive subregion
   bool Optional = false;         // The binding can be unset if the consumer supplies its own fallback
   // RGBA8 channels that supply the map's X and Y components.  YChannel applies to vector maps only.
   filter_map_channel XChannel = filter_map_channel::ALPHA, YChannel = filter_map_channel::ALPHA;
   filter_map_transfer Transfer = filter_map_transfer::STORED; // LINEAR decodes sRGB colour channels before use
   filter_map_value Fallback = {};     // Map value for an unset input and for invalid or out-of-bounds samples
   filter_interpolation Interpolation = filter_interpolation::NEAREST; // Map sampling between pixel centres
   FEM Edge = FEM::TRANSPARENT;        // Edge mode for map samples outside of the producer's valid region
   filter_sampling Sampling = {};      // Reach of the input, added to the pipeline's processing margin
   filter_bitmap_conversion BitmapConversion = filter_bitmap_conversion::NONE; // Numerical-to-RGBA8 adapter for images
   bool TransparentFallback = false;    // Colour channels of RGBA8 map pixels with zero alpha read as the Fallback
   bool NativeOnly = false;             // A numerical input requires a native producer rather than RGBA8 map channels
   bool ValidateProducerFormat = false; // Check the producer format before assigning a reference.
   // Any output pixel can read any pixel of the producer's subregion, which is then always processed in full.
   bool WholeProducer = false;
   // The Fallback may be non-finite, so that the consumer can tell invalid samples from valid ones.  Requires
   // NEAREST interpolation, which returns the Fallback unaltered rather than blending it with valid taps.
   bool InvalidFallback = false;
};

//********************************************************************************************************************
// A named input slot declared by an effect extension.  The client assigns Source, and Reference when Source is
// VSF::REFERENCE, through set_named_filter_input().

struct filter_named_input {
   CSTRING Name; // Slot name, matched case-sensitively
   filter_input_contract Contract; // Requirements fixed by the effect
   VSF Source = VSF::NONE; // Assigned source; NONE leaves the slot unset
   objFilterEffect *Reference = nullptr; // Producer when Source is VSF::REFERENCE, otherwise null
};

//********************************************************************************************************************

enum class filter_param_kind : uint8_t { DOUBLE, UNIT };
enum class filter_param_cadence : uint8_t { PIXEL, POINT };

struct filter_param_desc {
   CSTRING Name;
   CSTRING XMLName;
   uint16_t ParamID;
   filter_param_kind Kind;
   filter_param_cadence Cadence;
   double MinLimit;
   double MaxLimit;
   FEM DefaultEdge = FEM::TRANSPARENT;
   CSTRING LegacyXMLName = nullptr;
};

//********************************************************************************************************************
// Optional extension for effects that declare named inputs or parameter maps, or produce numerical output.

struct filter_effect_extension {
   std::span<filter_named_input> Inputs = {}; // Named input slots, owned by the effect
   filter_surface_format Format = filter_surface_format::RGBA8; // Format of the effect's result
   // Optional.  Returns false for a slot that the effect's current settings do not read, which the planner then
   // treats as unset so that its binding is neither validated nor drawn for.  Null if every slot is read.
   bool (*Active)(const extFilterEffect *, size_t Slot) = nullptr;
   std::span<const filter_param_desc> Params = {};
   bool (*ParamsActive)(const extFilterEffect *) = nullptr; // Optional guard for the current effect settings
   bool (*ParamActive)(const extFilterEffect *, uint16_t ParamID) = nullptr; // Optional guard for individual maps
};

enum class filter_alpha { STRAIGHT, PREMULTIPLIED };

constexpr int NORMAL_MAP_CENTRE = 128;
constexpr int NORMAL_MAP_RANGE = 127;

//********************************************************************************************************************
// A read-only view of an intermediate result.  Valid is half-open in local coordinates, Origin locates (0,0) in scene
// device pixels, and Stride is in bytes.  Bitmap, Encoding and Alpha describe RGBA8 only.  Numerical rows hold one
// float or two interleaved floats per pixel.

struct filter_surface_view {
   const objBitmap *Bitmap = nullptr;     // Adapter for bitmap-based readers.  Null for numerical surfaces.
   const uint8_t *Data = nullptr;         // First byte of row zero
   int Width = 0, Height = 0, Stride = 0; // Surface dimensions in pixels; Stride is in bytes
   int OriginX = 0, OriginY = 0;          // Scene device-pixel position of local (0,0)
   CS Encoding = CS::SRGB;                // Colour encoding of RGBA8 data
   filter_alpha Alpha = filter_alpha::STRAIGHT; // Alpha representation of RGBA8 data
   TClipRectangle<int> Valid = { 0 };           // Half-open region of initialised pixels in local coordinates
   filter_surface_format Format = filter_surface_format::RGBA8; // Pixel format of Data
   bool NormalMap = false; // RGBA8 stores signed normal components as data rather than colour

   const uint8_t * row(int Y) const { return Data + std::ptrdiff_t(Y) * Stride; }
};

//********************************************************************************************************************
// Reads a height along a row, using the bitmap's stored alpha or a native float sample.  Missing samples read as zero.

template<bool Scalar>
inline float filter_height_sample(const uint8_t *Row, int X, int Alpha)
{
   if constexpr (Scalar) {
      const float height = ((const float *)Row)[X];
      return std::isfinite(height) ? height : 0.0f;
   }
   else return Row[std::ptrdiff_t(X) * 4 + Alpha] / 255.0f;
}

//********************************************************************************************************************
// A resolved input binding in the draw plan.  Producer is set for references to earlier effects, otherwise Source
// names a standard source.

struct filter_step;

struct filter_input {
   VSF Source;               // Source kind, or VSF::REFERENCE for a producer
   filter_input_role Role;   // The effect field that declared the binding
   size_t Slot;              // SourceList index, named slot index, parameter ID or zero
   filter_step *Producer;    // Producing step for references, otherwise null
   filter_input_contract Contract; // Requirements copied from the consumer
};

//********************************************************************************************************************
// One effect in the draw plan.  Consumers counts the remaining bindings that read Result, which is released when the
// count reaches zero.

struct filter_step {
   extFilterEffect *Effect;              // The effect drawn by this step
   filter_operation Operation;           // Input arrangement and sampling reach of the effect's class
   std::span<const filter_input> Inputs; // This step's bindings within filter_plan::Inputs
   filter_surface_format Format = filter_surface_format::RGBA8; // Format of Result
   TClipRectangle<double> Subregion = { 0.0 }; // Client user coordinates.
   size_t Consumers = 0;               // Remaining bindings that read Result
   filter_surface *Surface = nullptr;  // Storage for Result while it is live
   filter_surface_view Result = {};    // Output of the step, valid after it has drawn
};

//********************************************************************************************************************
// A lazily populated standard source (SourceGraphic, SourceAlpha, BackgroundImage or BackgroundAlpha), shared by its
// readers until the last planned use.

struct filter_standard_source {
   size_t Consumers = 0;              // Remaining planned reads
   filter_surface *Surface = nullptr; // Storage for View once populated
   filter_surface_view View = {};     // Populated on first read; empty until then
};

//********************************************************************************************************************
// The validated pipeline for a single draw, built by prepare_filter_plan().  Steps follow the effect order and their
// Inputs spans index into the shared Inputs array.

struct filter_plan {
   std::vector<filter_step> Steps;   // One step per effect, in authored order
   std::vector<filter_input> Inputs; // Bindings for all steps; reserved in advance so that spans remain valid
   filter_step *Final = nullptr;     // The last step, which supplies the filter's output
   // Standard sources from VSF::GRAPHIC to VSF::BKGD_ALPHA.  Index with standard_source().
   std::array<filter_standard_source, size_t(VSF::BKGD_ALPHA) - size_t(VSF::GRAPHIC) + 1> StandardSources;

   filter_standard_source & standard_source(VSF Source) {
      return StandardSources[size_t(Source) - size_t(VSF::GRAPHIC)];
   }
};

//********************************************************************************************************************
// State for a filter draw in progress.  It lives on the stack of render_filter() and is reachable from effects
// through extVectorFilter::Render for the duration of the draw.

struct filter_render_context {
   extVector *ClientVector;           // The vector that the filter is applied to
   extVectorViewport *ClientViewport; // The client's nearest viewport
   objBitmap *BkgdBitmap;             // Destination bitmap; null unless SourceGraphic or a background source is read
   int BkgdOriginX, BkgdOriginY;      // Scene device-pixel position of BkgdBitmap (0,0)
   VCS ClientColourSpace;             // The client's resolved colour space, used when capturing SourceGraphic
   const vector_render_services *Services; // Vector module functions, supplied with the render request
   uint64_t Revision;                 // Filter GraphRevision when the draw started.  A mismatch aborts the draw.
   bool Bounded = false;  // Limit processing to the page and margin, and tiles, even where effects need more
   bool Expanded = false; // True if processing includes extra input coverage that a bounded retry can omit
   filter_plan Plan;
   const filter_step *ActiveStep = nullptr;           // Step currently drawing, otherwise null
   TClipRectangle<int> VectorClip = { 0 };            // Processing rectangle in scene pixels.  Left/top are the bitmap origin.
   TClipRectangle<double> FilterClip = { 0.0 };       // Full filter bounds in scene pixels, before processing limits.
   TClipRectangle<double> ClientBounds = { 0.0 };     // Unrounded bounds of the subtree in client user coordinates.
   TClipRectangle<double> ClientPathBounds = { 0.0 }; // Client path alone in user coordinates.
   TClipRectangle<double> SceneBounds = { 0.0 };   // Unrounded subtree bounds in scene coordinates for per-axis units.
   TClipRectangle<double> FilterRegion = { 0.0 };  // Default primitive region in client user coordinates.
   double BoundWidth = 0, BoundHeight = 0;         // Rounded subtree dimensions used by legacy distance scaling.
   double ViewportWidth = 0, ViewportHeight = 0;   // Viewport dimensions in its user coordinates (viewBox if set).
   double ContainerWidth = 0, ContainerHeight = 0; // Fixed viewport dimensions used by legacy filter region lengths.
   VUNIT FilterUnits, PrimitiveUnits; // Filter settings captured at the start of the draw
   VFA AspectRatio;                // Filter setting captured at the start of the draw
   agg::trans_affine ToScene;      // Client user coordinates to scene coordinates.
   agg::trans_affine Transform;    // Client user coordinates to local bitmap coordinates.
   agg::trans_affine Inverse;      // Local bitmap coordinates to client user coordinates.
   filter_surface *WorkingSurfaces = nullptr;     // Scratch and converted inputs, released after each step
   int BitmapStride = 0;                          // Row stride of RGBA8 surfaces covering VectorClip
   size_t BitmapBytes = 0;                        // Size of RGBA8 surfaces covering VectorClip
   size_t LiveBytes = 0, PeakLiveBytes = 0;       // Checked-out surface storage, enforced by MAX_FILTER_SURFACE_BYTES
   size_t LiveSurfaces = 0, PeakLiveSurfaces = 0; // Checked-out surface count
   size_t Allocations = 0, AllocatedBytes = 0, Reuses = 0; // Storage statistics for diagnostic logging

   TClipRectangle<int> scratch_clip() const { return { 0, 0, VectorClip.width(), VectorClip.height() }; }

   std::pair<double, double> primitive_scales(bool AllowDiagonal) const {
      if (PrimitiveUnits != VUNIT::BOUNDING_BOX) return { 1, 1 };
      if (AllowDiagonal and (AspectRatio IS VFA::NONE)) {
         const auto diagonal = normalised_diagonal(BoundWidth, BoundHeight);
         return { diagonal, diagonal };
      }
      return { BoundWidth, BoundHeight };
   }

   static double normalised_diagonal(double Width, double Height) {
      return sqrt((Width * Width) + (Height * Height)) * INV_SQRT2;
   }

   std::pair<double, double> axis_scales() const {
      return { std::hypot(ToScene.sx, ToScene.shy), std::hypot(ToScene.shx, ToScene.sy) };
   }

   double uniform_scale() const {
      const auto [sx, sy] = axis_scales();
      return (sx IS sy) ? sx : normalised_diagonal(sx, sy);
   }
};

using filter_positions = std::unordered_map<objFilterEffect *, size_t>;

//********************************************************************************************************************
// Returns the number of floats per pixel for a numerical surface format.

inline int filter_components(filter_surface_format Format)
{
   return (Format IS filter_surface_format::VECTOR_F32) ? 2 : 1;
}

//********************************************************************************************************************
// Reads one pixel from a numerical surface.  Returns false if any component is not finite.

inline bool read_numeric_sample(const filter_surface_view &Source, int X, int Y, filter_map_value &Value)
{
   const auto components = filter_components(Source.Format);
   const auto pixel = (const float *)Source.row(Y) + std::ptrdiff_t(X) * components;
   Value = { pixel[0], (components IS 2) ? pixel[1] : 0.0f };
   return std::isfinite(Value[0]) and std::isfinite(Value[1]);
}

//********************************************************************************************************************
// Samples a scalar or vector map from a named input, applying the input contract's channel selection, transfer
// curve, interpolation, edge mode and fallback.

struct filter_map_view {
   filter_surface_view Source;
   filter_input_contract Contract;
   TClipRectangle<int64_t> ParameterBounds = { int64_t(0) }; // Addressing domain independent of the captured pixels.
   const TClipRectangle<double> *ProducerRegion = nullptr;
   const agg::trans_affine *ToProducer = nullptr;

   // Scene coordinates use pixel centres at Origin + local index + 0.5.

   template<bool Parameter = false>
   filter_map_value sample(double X, double Y, const double *LUT = nullptr) const {
      if (not Source.Data) return Contract.Fallback;
      const double x = X - Source.OriginX - 0.5, y = Y - Source.OriginY - 0.5;
      constexpr double limit = 0x1p52;
      if (not ((x > -limit) and (x < limit) and (y > -limit) and (y < limit))) return Contract.Fallback;

      if (Contract.Interpolation IS filter_interpolation::NEAREST) {
         return tap<Parameter>(int64_t(std::nearbyint(x)), int64_t(std::nearbyint(y)), LUT);
      }

      const int64_t x0 = int64_t(std::floor(x)), y0 = int64_t(std::floor(y));
      const double tx = x - double(x0), ty = y - double(y0);
      if constexpr (Parameter) {
         auto blend = [](double A, double B, double Weight) -> double {
            if (not Weight) return A;
            if ((not std::isfinite(A)) or (not std::isfinite(B))) return INVALID_FILTER_SAMPLE;
            return std::lerp(A, B, Weight);
         };
         const auto top = blend(tap<true>(x0, y0, LUT)[0], tap<true>(x0 + 1, y0, LUT)[0], tx);
         const auto bottom = blend(tap<true>(x0, y0 + 1, LUT)[0], tap<true>(x0 + 1, y0 + 1, LUT)[0], tx);
         return { float(blend(top, bottom, ty)), 0.0f };
      }

      const auto p00 = tap(x0, y0), p10 = tap(x0 + 1, y0), p01 = tap(x0, y0 + 1), p11 = tap(x0 + 1, y0 + 1);
      filter_map_value value;
      for (size_t i = 0; i < value.size(); i++) {
         const auto top = std::lerp(double(p00[i]), double(p10[i]), tx);
         const auto bottom = std::lerp(double(p01[i]), double(p11[i]), tx);
         value[i] = float(std::lerp(top, bottom, ty));
      }
      return value;
   }

   // Straight-alpha colour bytes can use the same transfer table for every channel and pixel.

   bool prepare_colour_lut(std::array<double, 256> &LUT) const {
      if ((Source.Format != filter_surface_format::RGBA8) or (Source.Alpha != filter_alpha::STRAIGHT) or
          (Contract.XChannel IS filter_map_channel::ALPHA)) return false;
      const bool linear = (Contract.Transfer IS filter_map_transfer::LINEAR) and (Source.Encoding IS CS::SRGB);
      for (size_t i = 0; i < LUT.size(); i++) {
         const auto stored = double(i) / 255.0;
         LUT[i] = linear ? decode_srgb(stored) : stored;
      }
      return true;
   }

   // Extracts the configured channels from a pixel whose address has already been resolved.

   filter_map_value rgba_sample(const uint8_t *Pixel, const double *LUT = nullptr) const {
      const auto &format = *Source.Bitmap->ColourFormat;
      const double alpha = double(Pixel[format.AlphaPos >> 3]) / 255.0;
      const bool empty = Contract.TransparentFallback and (not Pixel[format.AlphaPos >> 3]);

      auto colour = [&](int Shift) {
         if (LUT) return LUT[Pixel[Shift >> 3]];
         double value = double(Pixel[Shift >> 3]) / 255.0;
         if (Source.Alpha IS filter_alpha::PREMULTIPLIED) {
            value = alpha > 0.0 ? std::min(1.0, value / alpha) : 0.0;
         }

         if ((Contract.Transfer IS filter_map_transfer::LINEAR) and (Source.Encoding IS CS::SRGB)) {
            value = decode_srgb(value);
         }
         return value;
      };

      auto channel = [&](filter_map_channel Channel) -> float {
         using enum filter_map_channel;
         switch (Channel) {
            case RED: return float(colour(format.RedPos));
            case GREEN: return float(colour(format.GreenPos));
            case BLUE: return float(colour(format.BluePos));
            case ALPHA: return float(alpha);
            case LUMINANCE:
               return float(0.2126 * colour(format.RedPos) + 0.7152 * colour(format.GreenPos) +
                  0.0722 * colour(format.BluePos));
         }
         return 0.0f;
      };

      auto component = [&](filter_map_channel Channel, size_t Index) -> float {
         if (empty and (Channel != filter_map_channel::ALPHA)) return Contract.Fallback[Index];
         return channel(Channel);
      };

      return { component(Contract.XChannel, 0),
         (Contract.Kind IS filter_input_kind::VECTOR_MAP) ? component(Contract.YChannel, 1) : 0.0f };
   }

   private:
   friend struct filter_param_sampler;

   static double decode_srgb(double Value) {
      return Value <= 0.04045 ? Value / 12.92 : std::pow((Value + 0.055) / 1.055, 2.4);
   }

   template<bool Parameter = false>
   filter_map_value tap(int64_t X, int64_t Y, const double *LUT = nullptr) const {
      int x, y;
      if constexpr (Parameter) {
         const auto sx = filter_edge_index(X, ParameterBounds.left, ParameterBounds.right, Contract.Edge);
         const auto sy = filter_edge_index(Y, ParameterBounds.top, ParameterBounds.bottom, Contract.Edge);
         if ((sx < Source.Valid.left) or (sx >= Source.Valid.right) or
             (sy < Source.Valid.top) or (sy >= Source.Valid.bottom)) return Contract.Fallback;
         x = int(sx);
         y = int(sy);

         if (ProducerRegion) {
            double px = filter_pixel_centre(x), py = filter_pixel_centre(y);
            ToProducer->transform(&px, &py);
            if (not ProducerRegion->hit_test(px, py)) return Contract.Fallback;
         }
      }
      else {
         x = filter_edge_index(X, Source.Valid.left, Source.Valid.right, Contract.Edge);
         y = filter_edge_index(Y, Source.Valid.top, Source.Valid.bottom, Contract.Edge);
         if ((x < 0) or (y < 0)) return Contract.Fallback;
      }

      if (Source.Format != filter_surface_format::RGBA8) {
         filter_map_value value;
         return read_numeric_sample(Source, x, y, value) ? value : Contract.Fallback;
      }

      return rgba_sample(Source.row(y) + std::ptrdiff_t(x) * 4, Parameter ? LUT : nullptr);
   }
};

//********************************************************************************************************************
// Prepared once per draw.  Coordinates in both sampling functions are in scene device pixels.  sample_pixel()
// uses an integer pixel index, and sample_point() uses the continuous coordinate system of filter_map_view.

struct filter_param_sampler {
   filter_map_view Map = {};
   double Constant = 0.0;
   double Min = 0.0, Max = 0.0;
   bool Bound = false;
   bool UseLUT = false;
   std::array<double, 256> LUT = {};

   void prepare_lut() {
      UseLUT = Map.prepare_colour_lut(LUT);
   }

   double eval_unit(float Sample) const {
      if (not std::isfinite(Sample)) return Constant;
      return std::lerp(Min, Max, std::clamp(double(Sample), 0.0, 1.0));
   }

   double sample_pixel(int64_t X, int64_t Y) const {
      if ((not Bound) or (not Map.Source.Data)) return Constant;
      return eval_unit(Map.tap<true>(X - Map.Source.OriginX, Y - Map.Source.OriginY,
         UseLUT ? LUT.data() : nullptr)[0]);
   }

   double sample_point(double X, double Y) const {
      if (not Bound) return Constant;
      return eval_unit(Map.sample<true>(X, Y, UseLUT ? LUT.data() : nullptr)[0]);
   }
};

//********************************************************************************************************************
// SSE2 detection is shared via link/simd.h.  Filter effects use FILTER_SSE2 to guard their SIMD rendering
// paths, falling back to scalar code on other architectures.

#include "../link/simd.h"

#ifdef KOTUKU_SSE2
   #define FILTER_SSE2 1
#endif

//********************************************************************************************************************
// The resolved source tile and lattice of a TileFX step, in client user coordinates.  Shared by the draw path and
// the planner so that both agree on which pixels are read.

struct tile_geometry {
   TClipRectangle<double> Tile = { 0.0 };      // The source tile; its size is the period of the lattice
   TClipRectangle<double> Available = { 0.0 }; // Area holding content: producer subregion or filter region
   double ShiftX = 0, ShiftY = 0; // Lattice offset from the tile's top-left, in [0, cycle) where the cycle is the
                                  // tile size, or twice the tile size when mirrored
   bool Mirror = false;           // Alternate copies are reflected

   bool aligned() const { return (ShiftX IS 0.0) and (ShiftY IS 0.0); } // True if copies start at the tile corner
};

//********************************************************************************************************************
// Forward declarations.

static bool transform_filter_region(TClipRectangle<double> &, const agg::trans_affine &);
static double filter_length(const Unit &, double, double);
static bool resolve_tile_geometry(const filter_render_context &, const filter_step &, tile_geometry &);
static ERR get_source_view(extFilterEffect *, filter_surface_view &, filter_input_role, size_t = 0);
static ERR get_source_bitmap(extFilterEffect *, const objBitmap **, filter_input_role, size_t = 0);
static ERR get_source_graphic(extVectorFilter *, filter_surface_view &);
static ERR get_numeric_target(extFilterEffect *, filter_surface_view &, float *&);
static ERR get_named_filter_bitmap(extFilterEffect *, std::string_view, filter_surface_view &);
static const filter_input * planned_named_input(const extFilterEffect *, std::string_view);
static ERR read_filter_input(extFilterEffect *, const filter_input &, filter_surface_view &);
static ERR working_input(extFilterEffect *, const filter_surface_view &, CS, filter_alpha, filter_surface_view &);
static ERR premultiplied_input(extFilterEffect *, const filter_surface_view &, CS, filter_surface_view &);
static ERR draw_filter_capture(const extVectorFilter *, extVectorScene *, extVector *, objBitmap *, int, int,
   height_target * = nullptr);
static ERR get_filter_bitmap(extVectorFilter *, filter_surface *&, objBitmap *&);
template<class T> static ERR get_filter_scratch(extFilterEffect *, size_t, T *&);
static ERR acquire_filter_surface(extVectorFilter *, size_t, filter_surface *&, bool = false);
static void release_filter_surface(extVectorFilter *, filter_surface *&);
static void release_filter_surfaces(extVectorFilter *, filter_surface *&, const filter_surface * = nullptr);
static void unlink_filter_effect(extFilterEffect *);
static void clear_filter_references(extFilterEffect *, objFilterEffect * = nullptr);
static void update_filter_links(extVectorFilter *);
static ERR check_filter_reference(extFilterEffect *, objFilterEffect *, filter_input_role, size_t = 0,
   const filter_positions * = nullptr);
static ERR validate_filter_input_format(const extFilterEffect *, const filter_input_contract &, objFilterEffect *);
static ERR set_named_filter_input(extFilterEffect *, std::string_view, VSF, objFilterEffect * = nullptr);
static ERR get_filter_map(extFilterEffect *, std::string_view, filter_map_view &);
static ERR set_filter_param(extFilterEffect *, std::string_view, std::string_view);
static ERR get_filter_param(extFilterEffect *, std::string_view, std::string &);
static ERR prepare_param_sampler(extFilterEffect *, uint16_t, double, filter_param_sampler &, double = 1.0);
static void param_range_bounds(const extFilterEffect *, uint16_t, double, double &, double &, double = 1.0);
static bool has_param_maps(const extFilterEffect *);
static const filter_param_binding * active_filter_param(const extFilterEffect *, uint16_t);

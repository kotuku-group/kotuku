// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <bit>
#include <kotuku/modules/svg.h>
#include <functional>
#include <numbers>
#include <optional>
#include <ranges>
#include <bs_thread_pool.h>
#include "filter_sampling.h"
#include "../../link/filter_resource.h"
#include "../../link/srgb_transfer.h"

#ifdef UNIT_TESTS
extern void filter_unit_tests(std::string_view, int &, int &);
#endif

//********************************************************************************************************************
// Resource limits for a single filter pipeline.

constexpr size_t MAX_FILTER_EFFECTS = 4096;                     // Maximum effects in one pipeline
constexpr size_t MAX_FILTER_INPUTS = 65536;                     // Maximum input bindings across all effects
constexpr size_t MAX_FILTER_SURFACE_BYTES = 256 * 1024 * 1024;  // Maximum live surface storage during a draw
constexpr size_t MAX_RETAINED_FILTER_BYTES = 64 * 1024 * 1024;  // Maximum idle storage retained between draws
constexpr size_t MAX_CACHED_STEP_BYTES = 32 * 1024 * 1024;      // Maximum size of a single cached step surface

struct filter_image_source {
   kt::LocalResource Document;
   int Width = 0, Height = 0;
   SVGM Available = SVGM::NIL;
   bool Shareable = false;
   std::set<OBJECTID> RenderedFilters;

   void release_surfaces();
};

struct filter_image_sources {
   std::map<std::string, std::shared_ptr<filter_image_source>, std::less<>> Documents;

   ~filter_image_sources();
   void remember(std::string_view, const std::shared_ptr<filter_image_source> &);
   void release(std::string_view);
};

extern thread_local filter_image_source *glRenderingImageSource;

enum class filter_surface_format { RGBA8, SCALAR_F32, VECTOR_F32, RGBA_F32 };

constexpr bool is_colour_format(filter_surface_format Format)
{
   return (Format IS filter_surface_format::RGBA8) or (Format IS filter_surface_format::RGBA_F32);
}

constexpr bool is_numeric_format(filter_surface_format Format)
{
   return (Format IS filter_surface_format::SCALAR_F32) or (Format IS filter_surface_format::VECTOR_F32);
}

constexpr bool is_float_format(filter_surface_format Format)
{
   return is_numeric_format(Format) or (Format IS filter_surface_format::RGBA_F32);
}

enum class filter_surface_storage { WORKING, NUMERICAL, SCENE_SNAPSHOT };

//********************************************************************************************************************
// A storage slot for an intermediate filter result.  Slots own their backing memory and are recycled through the
// filter's free list.  A bitmap is attached on demand when a slot holds an RGBA8 image.

struct filter_surface {
   filter_surface *Next = nullptr; // Link in the free list or a working list
   std::unique_ptr<uint8_t[]> Data; // Backing memory, shared with the attached bitmap if any
   size_t Bytes; // Size of Data
   filter_surface_storage Storage = filter_surface_storage::WORKING;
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

enum class filter_input_role { INPUT, MIX, MERGE, NAMED, PARAMETER, PARTICLE, CURVE_PARAM };
enum class filter_inputs { GENERATOR, SINGLE, DUAL, MERGE, SCATTER };
enum class filter_input_kind { IMAGE, SCALAR_MAP, VECTOR_MAP, ANY };
enum class filter_access { POINTWISE, BOUNDED, FULL_INPUT };
enum class filter_map_channel { RED, GREEN, BLUE, ALPHA, LUMINANCE };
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
   double X = 0, Y = 0;       // Conservative device-pixel reach.  Full input may apply along only one axis.
   bool EntireRegion = false; // Process the full filter region, beyond the page margin, if it can be allocated
   ERR Error = ERR::Okay;     // Error reported while resolving the sampling reach
};

//********************************************************************************************************************
// A weak vector link and the two fields that locate the anchor in its local coordinates.

struct filter_xml_element;

struct filter_origin_ref {
   const Unit &X, &Y;
   mutable objVector *Target = nullptr;
   std::string TargetName;

   filter_origin_ref(const Unit &AnchorX, const Unit &AnchorY) : X(AnchorX), Y(AnchorY) { }
   filter_origin_ref(const filter_origin_ref &) = delete;
   ~filter_origin_ref() { if (Target) Target->unpinWeak(); }

   bool configured() const { return Target or (not TargetName.empty()); }
   ERR set_target(extFilterEffect *, objVector *);
   ERR set_name(extFilterEffect *, std::string_view);
   ERR write_xml(const extFilterEffect &, filter_xml_element &) const;
};

template<class T> struct filter_origin_fields {
   static ERR get_target(T *Self, objVector **Value) {
      validate_object_link(Self->OriginRef.Target);
      *Value = Self->OriginRef.Target;
      return ERR::Okay;
   }

   static ERR set_target(T *Self, objVector *Value) {
      return Self->OriginRef.set_target(Self, Value);
   }

   static ERR get_name(T *Self, std::string_view &Value) {
      Value = Self->OriginRef.TargetName;
      return ERR::Okay;
   }

   static ERR set_name(T *Self, const std::string_view &Value) {
      return Self->OriginRef.set_name(Self, Value);
   }
};

//********************************************************************************************************************
// The input arrangement and sampling reach of an effect class.  See describe_filter_operation().

struct filter_step;
struct filter_render_context;

struct filter_operation {
   filter_inputs Inputs; // The standard input fields that the effect consumes
   // Returns the effect's sampling reach for its current settings and planned inputs.  The default is pointwise.
   filter_sampling (*Sampling)(const filter_step &) = [](const filter_step &) -> filter_sampling { return {}; };
   filter_input_kind Primary = filter_input_kind::IMAGE; // Contract kind of the ordinary Input binding
   filter_surface_format Format = filter_surface_format::RGBA8; // Result format for the effect's current settings
   bool SupportsHDR = false;          // Read and write straight linear RGBA_F32 when the filter requests HDR
   bool ExplicitColourFormat = false; // Accept either colour input directly and honour the declared output format
   bool InputFormat = false;          // Inherit the Input format, subject to any non-IMAGE Primary contract
   bool InputRegion = true;           // The Input binding contributes to the default primitive subregion
   filter_input_kind Secondary = filter_input_kind::IMAGE; // Contract kind of the Mix binding of DUAL effects
   bool ActivePrimary = true;        // The operation reads Input
   bool ActiveSecondary = true;      // The operation reads Mix
   bool PrimaryOptional = false;      // Allow SourceType == VSF::NONE on Input
   bool PrimaryNativeOnly = false;    // A numerical Input requires a native producer rather than RGBA8 map channels
   bool PrimaryNativeGrid = false;    // Input is read at its producer's own pixel density (see NativeGrid)
   bool PrimaryNormalMap = false;     // Interpret the primary RGBA8 input as signed normals when resampling
   bool SecondaryOptional = false;    // Allow MixType == VSF::NONE on Mix
   float NumericClipValue = INVALID_FILTER_SAMPLE; // Fill value for unrendered or clipped numerical pixels
   bool NormalMap = false;                         // True if an RGBA8 result stores signed normal components as data
   NMC NormalOutput = NMC::Y_DOWN; // Export convention.  Resampling, cache entries and feedback use image axes.
   bool Cacheable = true;    // False for stateful or arbitrary-callback effects (e.g. CustomFX)
   bool ContentKeyed = false; // Drawn on every pass because it reads external state; its key digests the output
   double (*TimeKey)(const extFilterEffect *, double) = nullptr; // Clock-dependent part of the step key
   const filter_origin_ref *Origin = nullptr; // Pivot fields sampled before reach and cache lookup
   bool LocalCoordinates = false; // Can render with the full filter region as the device-pixel origin
   bool PropagatesNormalMap = false; // Preserve normal-map data from the primary producer
   bool ViewportOffsetKeyed = false; // Include the viewport offset when caching in local coordinates
   bool PointReachIncludesSampling = false; // Samples can contribute to output at a distance of Sampling
   bool WritesFullTarget = false; // Draw initialises every pixel, including those outside the primitive subregion
   bool StrictErrors = false;     // An unused result can still report an error
   bool (*ClampsInput)(const extFilterEffect *) = nullptr; // Primary input can read its nearest edge off-page
   // Additional reach on the step grid for bilinear point maps or named bindings to standard sources.
   std::pair<double, double> (*PointReach)(const extFilterEffect *, const filter_render_context &,
      bool PointSampled, bool StandardField) = nullptr;
};

//********************************************************************************************************************
// The requirements that an effect places on one of its inputs, including how numerical maps are derived from colour
// producers and how samples outside of the valid region are resolved.

struct filter_input_contract {
   filter_input_kind Kind = filter_input_kind::IMAGE; // Colour image, scalar or vector map
   bool ContributesRegion = true;       // If true, the input is considered when defaulting the primitive subregion
   bool Optional = false;               // The binding can be unset if the consumer supplies its own fallback
   // Colour channels that supply the map's X and Y components.  YChannel applies to vector maps only.
   filter_map_channel XChannel = filter_map_channel::ALPHA, YChannel = filter_map_channel::ALPHA;
   filter_map_transfer Transfer = filter_map_transfer::STORED; // LINEAR decodes sRGB colour channels before use
   filter_map_value Fallback = {};      // Map value for an unset input and for invalid or out-of-bounds samples
   filter_interpolation Interpolation = filter_interpolation::NEAREST; // Map sampling between pixel centres
   FEM Edge = FEM::TRANSPARENT;         // Edge mode for map samples outside of the producer's valid region
   filter_sampling Sampling = {};       // Reach of the input, added to the pipeline's processing margin
   bool TransparentFallback = false;    // Colour channels of transparent pixels read as the Fallback
   bool NativeOnly = false;             // A numerical input requires a native producer rather than RGBA8 map channels
   bool ValidateProducerFormat = false; // Check the producer format before assigning a reference.
   // Any output pixel can read any pixel of the producer's subregion, which is then always processed in full.
   bool WholeProducer = false;
   // The Fallback may be non-finite, so that the consumer can tell invalid samples from valid ones.  Requires
   // NEAREST interpolation, which returns the Fallback unaltered rather than blending it with valid taps.
   bool InvalidFallback = false;
   // The consumer addresses the input in its own pixel grid, described by the view's Scale and Origin, so a scaled
   // plan does not resample it to the consumer's grid.  Suits effects that sample arbitrary positions, which can then
   // read detail from a producer that runs at a higher ResolutionScale.
   bool NativeGrid = false;
};

//********************************************************************************************************************
// A named input slot declared by an effect extension.  The client assigns Source, and Reference when Source is
// VSF::REFERENCE, through set_named_filter_input().

struct filter_named_input {
   CSTRING Name;                         // Slot name, matched case-sensitively
   filter_input_contract Contract;       // Requirements fixed by the effect
   CSTRING XMLName = nullptr;            // SVG attribute; null when bound by a custom callback
   bool ReferenceOnly = false;           // The SVG attribute accepts only an earlier effect's result
   VSF Source = VSF::NONE;               // Assigned source; NONE leaves the slot unset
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
   bool ColourOnly = false; // Omit this map when the resolved effect output is numerical
};

//********************************************************************************************************************
// A FilterCurve slot declared by an effect extension, such as RemapFX.Profile.

class extFilterCurve;

struct filter_curve_slot {
   CSTRING Name;          // Field name, e.g. "Profile".  Also the key prefix that SetKey() forwards to the curve.
   CSTRING XMLName;       // SVG attribute name, e.g. "profile"
   uint16_t CurveSlotID;  // Unique within the effect class; encoded in filter_input::Slot for CURVE_PARAM inputs
   extFilterCurve * (*Read)(const extFilterEffect *);
   void (*Write)(extFilterEffect *, extFilterCurve *);

   extFilterCurve * Get(const extFilterEffect *Effect) const;
};

//********************************************************************************************************************

using filter_positions = std::unordered_map<objFilterEffect *, size_t>;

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
   ERR (*ValidateParam)(const extFilterEffect *, uint16_t ParamID, const Unit &Min, const Unit &Max) = nullptr;
   std::span<const filter_curve_slot> Curves = {}; // FilterCurve slots read by the effect
   // Optional.  Returns false for a curve slot that the effect's current settings do not read.
   bool (*CurveActive)(const extFilterEffect *, uint16_t CurveSlotID) = nullptr;
   void (*ParamSampling)(const extFilterEffect *, uint16_t ParamID, filter_sampling &) = nullptr;
   bool XMLActiveOnly = false; // Omit dormant named bindings when the effect's syntax depends on its active inputs
   ERR (*BindXML)(const extFilterEffect &, filter_xml_element &, const filter_positions &, size_t Consumer,
      std::span<filter_xml_element>) = nullptr;
};

enum class filter_alpha { STRAIGHT, PREMULTIPLIED };

constexpr int NORMAL_MAP_CENTRE = 128;
constexpr int NORMAL_MAP_RANGE = 127;

//********************************************************************************************************************
// Encodes a normal component as a normal map byte.  Components are clamped to [-1, 1] and computed at the precision
// of T.

template <class T> inline uint8_t encode_normal_channel(T Component)
{
   return uint8_t(NORMAL_MAP_CENTRE + NORMAL_MAP_RANGE * std::clamp(Component, T(-1), T(1)) + T(0.5));
}

//********************************************************************************************************************
// Apply the planned convention only on delivery.  Clipped pixels must remain transparent black.

inline uint8_t filter_output_green(NMC Convention, uint8_t Green, uint8_t Alpha)
{
   return ((Convention IS NMC::Y_UP) and Alpha) ? 255 - Green : Green;
}

//********************************************************************************************************************
// Converts a premultiplied 8-bit colour component to straight colour, rounded to nearest.  Alpha must be non-zero.

inline int filter_unpremultiply(int Component, int Alpha)
{
   return std::min(255, ((Component * 255) + (Alpha>>1)) / Alpha);
}

//********************************************************************************************************************
// A read-only view of an intermediate result.  Valid is half-open in local coordinates, Origin locates (0,0) in
// the step's pixel grid, and Stride is in bytes.  Only RGBA8 has a Bitmap.  RGBA_F32 holds four interleaved
// straight linear floats in RGBA order.  Numerical rows hold one or two floats per pixel.

struct filter_surface_view {
   const objBitmap *Bitmap = nullptr;     // Adapter for bitmap-based readers.  Null for float surfaces.
   const uint8_t *Data = nullptr;         // First byte of row zero
   int Width = 0, Height = 0, Stride = 0; // Surface dimensions in pixels; Stride is in bytes
   int OriginX = 0, OriginY = 0;          // Scene device-pixel position of local (0,0)
   CS Encoding = CS::SRGB;                // Colour encoding of colour data
   filter_alpha Alpha = filter_alpha::STRAIGHT; // Alpha representation of colour data
   TClipRectangle<int> Valid = { 0 };           // Half-open region of initialised pixels in local coordinates
   filter_surface_format Format = filter_surface_format::RGBA8; // Pixel format of Data
   bool NormalMap = false; // RGBA8 stores signed normal components as data rather than colour
   double Scale = 1.0;    // Pixel density relative to the base device grid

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
// 128-bit deterministic digest identifying a single filter_step output.  See filter_cache.h.

struct filter_cache_key {
   uint64_t Lo = 0;
   uint64_t Hi = 0;

   bool operator==(const filter_cache_key &Other) const noexcept = default;

   bool valid() const noexcept { return (Lo != 0) or (Hi != 0); }

   static filter_cache_key nonce(uint64_t Value) noexcept;
};

struct filter_cache_key_hash {
   size_t operator()(const filter_cache_key &Key) const noexcept {
      return size_t(Key.Lo ^ (Key.Hi * 0x9e3779b97f4a7c15ULL));
   }
};

struct filter_cache_entry;

//********************************************************************************************************************
// A resolved input binding in the draw plan.  Producer is set for references to earlier effects, otherwise Source
// names a standard source.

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
   double Scale = 1.0;
   VSM ScaleFilter = VSM::AUTO;
   TClipRectangle<int> StepClip = { 0 };       // Processing rectangle on this step's pixel grid
   TClipRectangle<double> Subregion = { 0.0 }; // Client user coordinates.
   TClipRectangle<double> RequiredOutput = { 0.0 }; // Scene pixels needed by consumers during source-read planning
   std::optional<agg::point_d> Pivot;  // Tracked point in client coordinates, independent of the step grid
   std::optional<agg::point_d> pivot(const filter_render_context &) const;
   bool CaptureInputs = false;         // This step supplies a consumer that requires off-page input pixels
   size_t Consumers = 0;               // Remaining bindings that read Result
   filter_surface *Surface = nullptr;  // Storage for Result while it is live, unless the step cache owns it
   filter_surface_view Result = {};    // Output of the step, valid after it has drawn
   filter_cache_key CacheKey = {};     // Identifies Result for consumers' keys; a nonce if the step is volatile
   filter_cache_key ExternalKey = {};  // Revision key of a SourceFX branch
   filter_cache_entry *CacheEntry = nullptr; // Pinned cache entry that holds Result, otherwise null
   int64_t ElapsedUS = 0;              // Execution cost for cache retention
   bool Volatile = false;              // Not cacheable, or reads a result that is not; never looked up or cached
   bool Required = true;               // False if no consumer needs this step after cache frontier lookup
   bool Retain = false;                // A place was budgeted for this result before drawing
   uint16_t CacheConsumers = 0;        // Planned bindings before a cache hit can retire any of them

   // A generator can still read earlier steps through named inputs or parameter maps.
   bool cache_root() const {
      return std::ranges::none_of(Inputs, [](const filter_input &Input) { return Input.Producer; });
   }
};

//********************************************************************************************************************
// Transient state for a contiguous run on one grid.  A cached output can supply later instructions in the run.

struct math_cluster_step {
   size_t Internal = 0;
   bool Output = false;
   bool Evaluate = false;
   bool Strict = false;
   bool Proven = false;
};

constexpr size_t MAX_MATH_CLUSTER = 192;

bool can_fuse_math(const filter_render_context &, const filter_step &, bool &);
ERR draw_math_cluster(filter_render_context &, std::span<const filter_step>, std::span<const math_cluster_step>);

//********************************************************************************************************************
// A lazily populated standard source (SourceGraphic, SourceAlpha, BackgroundImage or BackgroundAlpha), shared by its
// readers until the last planned use.

struct filter_standard_source {
   size_t Consumers = 0;              // Remaining planned reads
   filter_surface *Surface = nullptr; // Storage for View once populated
   filter_surface_view View = {};     // Populated on first read; empty until then
   filter_cache_key Digest = {};      // Content digest of View for step cache keys, computed once per draw
};

//********************************************************************************************************************
// A FeedbackFX frame to be retained once the draw has succeeded.  The capture holds one consumer count on
// SourceStep, so that its result outlives the step loop.

struct filter_feedback_capture {
   filter_step *FeedbackStep = nullptr; // The FeedbackFX step whose retained frame is replaced
   filter_step *SourceStep = nullptr;   // The step whose result becomes the retained frame
};

//********************************************************************************************************************
// A draw-local effect uses the filter's UID in its private cache.  It never enters the object registry or
// Effects list, so detach it before the base destructor attempts to unlink an authored effect.

template<class T>
struct filter_terminal : T {
   explicit filter_terminal(extVectorFilter *Parent) : T(FindClass(T::CLASS_ID), Parent->UID) {
      this->Filter = Parent;
      this->Target = nullptr;
      this->Input = this->Mix = nullptr;
      this->SourceType = VSF::REFERENCE;
      this->MixType = VSF::NONE;
   }

   ~filter_terminal() { this->Filter = nullptr; }
};

//********************************************************************************************************************
// The validated pipeline for a single draw, built by prepare_filter_plan().  Steps follow the effect order and their
// Inputs spans index into the shared Inputs array.

struct filter_plan {
   std::vector<filter_step> Steps;   // One step per effect, in authored order
   std::vector<filter_input> Inputs; // Bindings for all steps; reserved in advance so that spans remain valid
   std::vector<filter_feedback_capture> FeedbackCaptures; // Frames retained after a successful draw
   filter_step SourceCapture = {};   // Scene colour and alpha grid, independent of which readers survive pruning
   filter_step *Final = nullptr;     // The last step, which supplies the filter's output
   bool Scaled = false;             // At least one step uses a different grid from the composition
   VFM MapMode = VFM::FINAL;        // Snapshot the selection before any draw callbacks
   bool CacheNativeFinal = false;   // Cache mapped or HDR results on their native grid before delivery
   NMC MapOutput = NMC::Y_DOWN;     // Polarity adjustment on delivery of a bound normal image
   std::shared_ptr<extFilterEffect> Terminal; // Private conversion step, never linked into the authored graph
   // Standard sources from VSF::GRAPHIC to VSF::BKGD_ALPHA.  Index with standard_source().
   std::array<filter_standard_source, size_t(VSF::BKGD_ALPHA) - size_t(VSF::GRAPHIC) + 1> StandardSources;

   filter_standard_source & standard_source(VSF Source) {
      return StandardSources[size_t(Source) - size_t(VSF::GRAPHIC)];
   }
};

//********************************************************************************************************************
// A native capture is already on its largest reader's grid.  Smaller readers integrate its area coverage.

inline bool is_client_source(VSF Source)
{
   return (Source IS VSF::GRAPHIC) or (Source IS VSF::ALPHA);
}

inline VSM filter_input_scale_method(const filter_plan &Plan, const filter_step &Step, const filter_input &Input)
{
   return ((Plan.SourceCapture.Scale > 1.0) and is_client_source(Input.Source)) ? VSM::AUTO : Step.ScaleFilter;
}

//********************************************************************************************************************
// Geometry for one device grid.  User-space geometry is shared by all grids.

struct filter_render_frame {
   TClipRectangle<int> VectorClip = { 0 };      // Processing rectangle; left and top are the bitmap origin
   TClipRectangle<double> FilterClip = { 0.0 }; // Full filter bounds in this grid
   agg::trans_affine ToScene;                   // Client user coordinates to this grid
   agg::trans_affine Transform;                 // Client user coordinates to local bitmap coordinates
   agg::trans_affine Inverse;
   int BitmapStride = 0;
   size_t BitmapBytes = 0;
   double Scale = 1.0;
};

struct filter_adapted_input {
   const uint8_t *Data; // Original storage, held by its producer or standard source until released
   filter_surface_format Format;
   VCS ColourSpace;
   VSM Method;
   double TargetScale;
   TClipRectangle<int> TargetClip;
   filter_surface *Surface; // Owned by AdaptedInputs when shared across steps; nullptr if on WorkingSurfaces
   filter_surface_view View;
};

//********************************************************************************************************************
// State for a filter draw in progress.  It lives on the stack of render_filter() or render_filter_offscene() and is
// reachable from effects through extVectorFilter::Render for the duration of the draw.
//
// An off-scene draw has no client vector or viewport.  Its user space maps one-to-one to the scene pixels of an
// output area of PageWidth x PageHeight at (0,0), which also serves as the client bounds.

struct filter_render_context : filter_render_frame {
   extVector *ClientVector;           // The vector that the filter is applied to; null for an off-scene draw
   extVectorViewport *ClientViewport; // The client's nearest viewport; null for an off-scene draw
   objBitmap *BkgdBitmap;             // Destination bitmap; null unless SourceGraphic or a background source is read
   const grey_layer *GreyBackdrop = nullptr;
   const hdr_layer *HDRBackdrop = nullptr;
   const filter_chain_source *ChainSource = nullptr;
   bool HDROutput = false;
   bool DeferRootComposition = false;
   int BkgdOriginX, BkgdOriginY;      // Scene device-pixel position of BkgdBitmap (0,0)
   VCS ClientColourSpace;             // The client's resolved colour space, used when capturing SourceGraphic
   const vector_render_services *Services; // Vector module functions, supplied with the render request
   uint64_t Revision;                 // Filter GraphRevision when the draw started.  A mismatch aborts the draw.
   double Time = std::numeric_limits<double>::quiet_NaN(); // Scene seconds sampled for this draw
   double FeedbackTime = 0.0; // Shared sample for feedback, including the fallback when Time is unset
   int PageWidth = 0, PageHeight = 0; // Visible area in scene pixels: the client's page or the off-scene output
   TClipRectangle<double> OutputBounds = { 0.0 }; // Required output in scene device pixels; defaults to page_bounds()
   bool HasOutputBounds = false;
   agg::trans_affine SceneToDevice; // The enclosing capture grid, identity for a normal draw.
   const objBitmap *SourceBitmap = nullptr; // Off-scene SourceGraphic content at scene (0,0), or null if transparent
   bool Bounded = false;  // Limit processing to the page and margin, and tiles, even where effects need more
   bool Expanded = false; // True if processing includes extra input coverage that a bounded retry can omit
   bool Padded = false; // FilterRegion includes padding or the preceding pass's coverage.
   bool PreferLocalCoordinates = false; // Allow a whole-region draw for reuse across pans
   bool LocalCoordinates = false; // This pass uses the filter region as the device-pixel origin
   bool CacheFinalOnly = false; // The full result fits the cache, but the full graph does not
   bool InvokedCallback = false; // A retry must not repeat a callback.
   int OutputOffsetX = 0, OutputOffsetY = 0; // Scene position of a filter rendered in local device coordinates
   int ViewportOffsetX = 0, ViewportOffsetY = 0; // Local origin relative to the viewport's whole-pixel origin
   filter_plan Plan;
   const filter_step *ActiveStep = nullptr;           // Step currently drawing, otherwise null
   filter_render_frame BaseFrame;                    // Canonical composition and standard-source geometry
   filter_final_frame FinalFrame;                    // Snapshot of a FINAL pass's geometry, committed on completion
   TClipRectangle<double> ClientBounds = { 0.0 };     // Unrounded bounds of the subtree in client user coordinates.
   TClipRectangle<double> ClientPathBounds = { 0.0 }; // Client path alone in user coordinates.
   TClipRectangle<double> SceneBounds = { 0.0 };   // Unrounded subtree bounds in scene coordinates for per-axis units.
   TClipRectangle<double> FilterRegion = { 0.0 };  // Default primitive region in client user coordinates.
   double BoundWidth = 0, BoundHeight = 0;         // Rounded subtree dimensions used by legacy distance scaling.
   double ViewportWidth = 0, ViewportHeight = 0;   // Viewport dimensions in its user coordinates (viewBox if set).
   double ContainerWidth = 0, ContainerHeight = 0; // Fixed viewport dimensions for rejecting degenerate areas.
   VUNIT FilterUnits, PrimitiveUnits; // Filter settings captured at the start of the draw
   VFA AspectRatio;                // Filter setting captured at the start of the draw
   filter_surface *WorkingSurfaces = nullptr;     // Scratch and converted inputs, released after each step
   std::vector<filter_adapted_input> AdaptedInputs;
   std::vector<std::shared_ptr<filter_image_source>> MagnifiedSources; // SVG sources magnified during this pass
   size_t LiveBytes = 0, PeakLiveBytes = 0;       // Checked-out surface storage, enforced by MAX_FILTER_SURFACE_BYTES
   size_t ScratchRetentionBytes = 0;             // Retention floor for scratch used in successive phases of a step
   size_t LiveSurfaces = 0, PeakLiveSurfaces = 0; // Checked-out surface count
   size_t Allocations = 0, AllocatedBytes = 0, Reuses = 0; // Storage statistics for diagnostic logging
   size_t CacheHits = 0, CacheMisses = 0;         // Step cache statistics for diagnostic logging

   double scene_time() const { return std::isfinite(Time) ? Time : 0.0; }

   // Text generates its path around the first baseline and applies its position through Transform.  Other shapes
   // build the position into their path.  This is the text's position in its own user space, or zero otherwise.

   agg::point_d client_origin() const {
      if (ClientVector->classID() != CLASSID::VECTORTEXT) return { 0, 0 };
      return { ClientVector->FinalX, ClientVector->FinalY };
   }

   // Maps the client's user space, in which its filter coordinates are given, to the scene.

   agg::trans_affine client_transform() const {
      const auto origin = client_origin();
      return agg::trans_affine_translation(-origin.x, -origin.y) * ClientVector->Transform;
   }

   TClipRectangle<double> device_bounds(const TClipRectangle<double> &Bounds) const {
      return { Bounds.left * SceneToDevice.sx + SceneToDevice.tx, Bounds.top * SceneToDevice.sy + SceneToDevice.ty,
         Bounds.right * SceneToDevice.sx + SceneToDevice.tx, Bounds.bottom * SceneToDevice.sy + SceneToDevice.ty };
   }

   TClipRectangle<double> page_bounds() const { return device_bounds({ 0, 0, double(PageWidth), double(PageHeight) }); }

   TClipRectangle<double> output_bounds() const { return HasOutputBounds ? OutputBounds : page_bounds(); }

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

   static std::pair<double, double> axis_scales(const agg::trans_affine &Transform) {
      return { std::hypot(Transform.sx, Transform.shy), std::hypot(Transform.shx, Transform.sy) };
   }

   static double uniform_scale(const agg::trans_affine &Transform) {
      const auto [sx, sy] = axis_scales(Transform);
      return (sx IS sy) ? sx : normalised_diagonal(sx, sy);
   }

   std::pair<double, double> axis_scales() const { return axis_scales(ToScene); }
   double uniform_scale() const { return uniform_scale(ToScene); }
};

//********************************************************************************************************************
// Installs a planned step's geometry, or the base geometry, until scope exit.

class step_render_frame {
   filter_render_frame &Active;
   std::optional<filter_render_frame> Saved;

   void switch_frame(filter_render_context &, const filter_step *);

public:
   ERR Error = ERR::Okay;
   step_render_frame(filter_render_context &Render, const filter_step *Step = nullptr) : Active(Render) {
      if ((Step ? Step->Scale : 1.0) != Active.Scale) switch_frame(Render, Step);
   }
   ~step_render_frame() { if (Saved) Active = *Saved; }
   step_render_frame(const step_render_frame &) = delete;
   step_render_frame & operator=(const step_render_frame &) = delete;
};

//********************************************************************************************************************
// Returns the number of components per pixel, independent of the component type.

constexpr int filter_components(filter_surface_format Format)
{
   if (is_colour_format(Format)) return 4;
   return (Format IS filter_surface_format::VECTOR_F32) ? 2 : 1;
}

constexpr size_t filter_pixel_bytes(filter_surface_format Format)
{
   return is_float_format(Format) ? filter_components(Format) * sizeof(float) : 4;
}

inline float filter_clip_value(const filter_step &Step)
{
   return is_colour_format(Step.Format) ? 0.0f : Step.Operation.NumericClipValue;
}

//********************************************************************************************************************
// Reads one pixel from a numerical surface.  Returns false if any component is not finite.

inline bool read_numeric_sample(const filter_surface_view &Source, int X, int Y, filter_map_value &Value)
{
   if (not is_numeric_format(Source.Format)) return false;
   const auto components = filter_components(Source.Format);
   const auto pixel = (const float *)Source.row(Y) + std::ptrdiff_t(X) * components;
   Value = { pixel[0], (components IS 2) ? pixel[1] : 0.0f };
   return std::isfinite(Value[0]) and std::isfinite(Value[1]);
}

//********************************************************************************************************************
// IEC 61966-2-1 sRGB transfer functions.  The clamped forms limit the value to [0, 1] and suit byte and colour stop
// conversions.  The unclamped forms continue the piecewise curve outside [0, 1] for colour models that must carry
// out-of-gamut components through a conversion.

inline double filter_srgb_to_linear_unclamped(double Value)
{
   return srgb_transfer::to_linear(Value);
}

inline double filter_linear_to_srgb_unclamped(double Value)
{
   return srgb_transfer::to_srgb(Value);
}

inline double filter_srgb_to_linear(double Value)
{
   return filter_srgb_to_linear_unclamped(std::clamp(Value, 0.0, 1.0));
}

inline const std::array<float, 256> & filter_linear_lut()
{
   return srgb_transfer::linear_lut();
}

inline double filter_linear_to_srgb(double Value)
{
   return filter_linear_to_srgb_unclamped(std::clamp(Value, 0.0, 1.0));
}

//********************************************************************************************************************
// Returns the direction of an angle in degrees, exact at multiples of 90 degrees.

inline std::pair<double, double> filter_direction(double Degrees)
{
   if (not std::isfinite(Degrees)) return { 0.0, 0.0 };
   const double turn = std::fmod(Degrees, 360.0);
   const double quarter = turn / 90.0;
   if (quarter IS std::trunc(quarter)) {
      switch ((int(quarter) + 4) % 4) {
         case 0: return { 1.0, 0.0 };
         case 1: return { 0.0, 1.0 };
         case 2: return { -1.0, 0.0 };
         default: return { 0.0, -1.0 };
      }
   }
   const double radians = turn * (std::numbers::pi / 180.0);
   return { std::cos(radians), std::sin(radians) };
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

      const auto p00 = tap(x0, y0, LUT), p10 = tap(x0 + 1, y0, LUT);
      const auto p01 = tap(x0, y0 + 1, LUT), p11 = tap(x0 + 1, y0 + 1, LUT);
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
         LUT[i] = linear ? filter_srgb_to_linear_unclamped(stored) : stored;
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
            value = filter_srgb_to_linear_unclamped(value);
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

   filter_map_value hdr_sample(const float *Pixel) const {
      auto component = [&](filter_map_channel Channel, size_t Index) -> float {
         using enum filter_map_channel;
         if (Channel IS ALPHA) return Pixel[3];
         if (Contract.TransparentFallback and (Pixel[3] <= 0)) return Contract.Fallback[Index];
         if (Channel IS LUMINANCE) return float(0.2126 * Pixel[0] + 0.7152 * Pixel[1] + 0.0722 * Pixel[2]);
         return Pixel[size_t(Channel)];
      };
      return { component(Contract.XChannel, 0),
         (Contract.Kind IS filter_input_kind::VECTOR_MAP) ? component(Contract.YChannel, 1) : 0.0f };
   }

   bool parameter_address(int64_t X, int64_t Y, int &LocalX, int &LocalY) const {
      const auto sx = filter_edge_index(X, ParameterBounds.left, ParameterBounds.right, Contract.Edge);
      const auto sy = filter_edge_index(Y, ParameterBounds.top, ParameterBounds.bottom, Contract.Edge);
      if ((sx < Source.Valid.left) or (sx >= Source.Valid.right) or
          (sy < Source.Valid.top) or (sy >= Source.Valid.bottom)) return false;
      LocalX = int(sx);
      LocalY = int(sy);

      if (ProducerRegion) {
         double px = filter_pixel_centre(LocalX), py = filter_pixel_centre(LocalY);
         ToProducer->transform(&px, &py);
         if (not ProducerRegion->hit_test(px, py)) return false;
      }
      return true;
   }

   private:
   friend struct filter_param_sampler;

   template<bool Parameter = false>
   filter_map_value tap(int64_t X, int64_t Y, const double *LUT = nullptr) const {
      int x, y;
      if constexpr (Parameter) {
         if (not parameter_address(X, Y, x, y)) return Contract.Fallback;
      }
      else {
         x = filter_edge_index(X, Source.Valid.left, Source.Valid.right, Contract.Edge);
         y = filter_edge_index(Y, Source.Valid.top, Source.Valid.bottom, Contract.Edge);
         if ((x < 0) or (y < 0)) return Contract.Fallback;
      }

      if (Source.Format IS filter_surface_format::RGBA_F32) {
         return hdr_sample((const float *)Source.row(y) + std::ptrdiff_t(x) * 4);
      }
      if (is_numeric_format(Source.Format)) {
         filter_map_value value;
         return read_numeric_sample(Source, x, y, value) ? value : Contract.Fallback;
      }

      return rgba_sample(Source.row(y) + std::ptrdiff_t(x) * 4, LUT);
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
// FilterCurve support.  A curve's parameter maps are planned as CURVE_PARAM inputs of every step that reads the
// curve, with Slot encoding the effect's curve slot and the index of the map in the curve's MapBindings.

#include "filter_curve_eval.h"

constexpr size_t encode_curve_input(uint16_t CurveSlotID, size_t MapIndex)
{
   return (size_t(CurveSlotID) << 16) | MapIndex;
}

constexpr uint16_t curve_input_slot(size_t Slot) { return uint16_t(Slot >> 16); }
constexpr size_t curve_input_map(size_t Slot) { return Slot & 0xffff; }

struct filter_curve_binding {
   filter_curve::param_ref Ref;  // The mapped parameter
   filter_param_binding Binding; // Consumer is null; Desc carries the parameter's limits
   OBJECTID PendingProducer = 0; // Producer ID until the curve is initialised.
};

class extFilterCurve : public objFilterCurve {
   public:
   using create = kt::Create<extFilterCurve>;

   std::shared_ptr<const filter_curve::program> Program; // Immutable; replaced on every edit
   std::vector<filter_curve_binding> MapBindings;        // Parameter maps in map slot order
   std::vector<OBJECTID> Consumers;                      // Effects that read the curve through a slot
   std::string ExpressionText;                           // Canonical expression of Program
   extVectorFilter *Filter = nullptr;                    // Set while registered in a filter's Curves list
   extVectorFilter *MapFilter = nullptr;                 // Set while registered in a filter's MappedCurves list
   OBJECTID PendingMapFilter = 0;                        // Filter used to author pre-init maps
   uint64_t EditRevision = 1;                            // Monotonic edit counter for step cache keys
   bool Implicit = false;                                // Created by an effect's expression field

   extFilterCurve(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept;
   ~extFilterCurve();
};

inline extFilterCurve * live_filter_curve(extFilterCurve *Curve)
{
   return (Curve and (not Curve->collecting())) ? Curve : nullptr;
}

inline extFilterCurve * filter_curve_slot::Get(const extFilterEffect *Effect) const
{
   return live_filter_curve(Read(Effect));
}

// Evaluates a curve slot for one draw.  Prepared once per draw by prepare_curve_sampler(); a sampler without maps
// reads the curve's lookup table where it is accurate enough, so callers can branch on Spatial outside of pixel loops.
// Coordinates are scene device pixels, as for filter_param_sampler.

struct filter_curve_sampler {
   std::shared_ptr<const filter_curve::program> Program; // Null if no curve is bound, which is the identity
   std::vector<filter_param_sampler> Maps;               // Parallel to the curve's MapBindings
   bool Spatial = false;                                 // True if any parameter is mapped

   double eval(double T) const {
      return Program ? Program->evaluate_static(T) : filter_curve::clamp01(T);
   }

   double eval_pixel(double T, int64_t X, int64_t Y) const {
      if (not Spatial) return eval(T);
      std::array<double, filter_curve::MAX_MAPS> mapped;
      for (size_t i = 0; i < Maps.size(); i++) mapped[i] = Maps[i].sample_pixel(X, Y);
      return Program->evaluate(T, mapped.data());
   }

   double eval_point(double T, double X, double Y) const {
      if (not Spatial) return eval(T);
      std::array<double, filter_curve::MAX_MAPS> mapped;
      for (size_t i = 0; i < Maps.size(); i++) mapped[i] = Maps[i].sample_point(X, Y);
      return Program->evaluate(T, mapped.data());
   }

   // Area average of a cross-section for subpixel folds and yarns.  Read mapped parameters once per pixel.
   double mean_pixel(int64_t X, int64_t Y) const {
      constexpr int samples = 128;
      std::array<double, filter_curve::MAX_MAPS> mapped;
      if (Spatial) {
         for (size_t i = 0; i < Maps.size(); i++) mapped[i] = Maps[i].sample_pixel(X, Y);
      }
      double sum = 0.0;
      for (int i = 0; i < samples; i++) {
         const double t = (double(i) + 0.5) / samples;
         sum += Spatial ? Program->evaluate(t, mapped.data()) : eval(t);
      }
      return sum / samples;
   }
};

//********************************************************************************************************************
// SSE2 detection is shared via link/simd.h.  Filter effects use FILTER_SSE2 to guard their SIMD rendering
// paths, falling back to scalar code on other architectures.

#include "../../link/simd.h"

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
// Helpers for serialising effects to SVG filter XML.

struct filter_xml_element {
   std::string_view Name;
   std::string Result;
   std::vector<std::pair<std::string, std::string>> Attributes;
   std::vector<filter_xml_element> Children;
   bool Complete = false; // XMLDef historically includes brackets for lighting and transfer functions.
   bool Valid = true;

   void attribute(std::string_view Attribute, std::string_view Value) {
      Attributes.emplace_back(Attribute, Value);
   }

   template<class T> requires std::is_arithmetic_v<T>
   void attribute(std::string_view Attribute, T Value) {
      attribute(Attribute, number(Value));
   }

   template<class T> std::string number(T Value) {
      if constexpr (std::is_floating_point_v<T>) {
         if (not std::isfinite(Value)) {
            Valid = false;
            return {};
         }
      }
      char buffer[64];
      auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), Value);
      if (error != std::errc()) Valid = false;
      return std::string(buffer, end);
   }

   template<class T> void list(std::string_view Attribute, std::span<const T> Values) {
      std::string value;
      for (auto item : Values) {
         if (not value.empty()) value += ' ';
         value += number(item);
      }
      attribute(Attribute, value);
   }

   filter_xml_element & child(std::string_view TagName) {
      auto &child = Children.emplace_back();
      child.Name = TagName;
      return child;
   }

   ERR write(std::string &Output, bool Fragment = false) const {
      if (not Valid) return ERR::InvalidValue;
      if (not Fragment) Output += '<';
      Output += Name;
      for (const auto &[name, value] : Attributes) {
         Output += ' ';
         Output += name;
         Output += "=\"";
         for (char c : value) {
            switch (c) {
               case '&': Output += "&amp;"; break;
               case '<': Output += "&lt;"; break;
               case '"': Output += "&quot;"; break;
               case '\t': Output += "&#9;"; break;
               case '\n': Output += "&#10;"; break;
               case '\r': Output += "&#13;"; break;
               default:
                  if (uint8_t(c) < 0x20) return ERR::InvalidValue;
                  Output += c;
            }
         }
         Output += '"';
      }
      if (Fragment) return ERR::Okay;
      if (Children.empty()) Output += "/>";
      else {
         Output += '>';
         for (const auto &child : Children) {
            if (auto error = child.write(Output); error != ERR::Okay) return error;
         }
         Output += "</";
         Output += Name;
         Output += '>';
      }
      return ERR::Okay;
   }
};

using view_box = std::array<double, 4>;
enum { VB_X, VB_Y, VB_WIDTH, VB_HEIGHT };

// Sample positions within this distance of a pixel centre, in device pixels, are snapped to it.  Rounding in the
// coordinate transforms would otherwise turn an exact lookup into a bilinear blend with a negligible weight.

constexpr double LOOKUP_SNAP = 1e-6;

inline double lookup_snap(double Value)
{
#ifdef KOTUKU_SSE42
   const auto v = _mm_set_sd(Value);
   const double nearest = _mm_cvtsd_f64(_mm_round_sd(v, v, _MM_FROUND_CUR_DIRECTION | _MM_FROUND_NO_EXC));
#else
   const double nearest = std::nearbyint(Value);
#endif
   return (std::abs(Value - nearest) < LOOKUP_SNAP) ? nearest : Value;
}

struct lookup_affine {
   double XX, XY, Constant;
   double apply(double X, double Y) const { return (XX * X) + (XY * Y) + Constant; }
   bool finite() const { return std::isfinite(XX) and std::isfinite(XY) and std::isfinite(Constant); }
};

//********************************************************************************************************************
// Forward declarations.

extern const filter_interface glFilterInterface;

// filter_render_utils.cpp
bool same_colour(const FRGB &, const FRGB &);
bool finite_transform(const agg::trans_affine &);
bool invert_filter_transform(agg::trans_affine &);
bool finite_region(const TClipRectangle<double> &);
bool filter_raster_bounds(const TClipRectangle<double> &);
void map_filter_pixel_centre(const agg::trans_affine &, int, int, double &, double &);
filter_rgba_sampler filter_sampler(const objBitmap *);
filter_surface_view filter_view(const filter_render_context &, const objBitmap *);
const filter_step * active_filter_step(const extFilterEffect *);
ERR copy_filter_bitmap(const objBitmap *, objBitmap *, BAF, int, int, int, int, int, int);
ERR filter_image_transform(extFilterEffect *, int, int, ARF, agg::trans_affine &, agg::trans_affine &);
ERR render_to_filter(extFilterEffect *, objBitmap *, ARF, VSM, const TClipRectangle<int> * = nullptr);
ERR render_hdr_to_filter(extFilterEffect *, const filter_surface_view &, ARF, VSM);
ERR render_document_hdr(objSVG *, hdr_target &);
VCS effect_colour_space(const extFilterEffect *);
TClipRectangle<int> filter_input_region(const extFilterEffect *, const filter_surface_view &, const filter_step *, FEM);
bool filter_resolves_taps(const agg::trans_affine &, FEM);
filter_tap_resolver filter_region_resolver(const agg::trans_affine &, const TClipRectangle<double> &, int, int, FEM,
   filter_surface_format);

// filter_xml.cpp
void write_filter_xml_colour(filter_xml_element &, std::string_view, const FRGB &);
bool has_view_box(const view_box &);
std::span<double> view_box_field(view_box &);
ERR read_view_box(std::span<const double>, view_box &);
void write_filter_xml_view_box(filter_xml_element &, const view_box &);
std::string format_filter_xml_unit(filter_xml_element &, const Unit &);
std::string format_filter_xml_units(filter_xml_element &, const Unit &, const Unit &);
void write_filter_xml_unit(filter_xml_element &, std::string_view, const Unit &);
void write_filter_xml_subregion(filter_xml_element &, const objFilterEffect &);
void write_filter_xml_aspect(filter_xml_element &, ARF);
void write_filter_xml_channel(filter_xml_element &, std::string_view, MCH, MCH = MCH::RED);
ERR write_filter_xml_maps(std::string &, const filter_map_bindings &, const filter_positions &,
   std::span<filter_xml_element>);
CSTRING filter_xml_edge_name(FEM);
CSTRING filter_xml_map_name(VFM);
void write_filter_xml_resampling(filter_xml_element &, VSM, VSM = VSM::BILINEAR);
void write_filter_xml_resample_keyword(filter_xml_element &, VSM, VSM = VSM::BILINEAR);

// filter_geometry.cpp
TClipRectangle<double> box_filter_region(const extVectorFilter *, const TClipRectangle<double> &);
double filter_length(const Unit &, double, double);
ERR prepare_filter_geometry(extVectorFilter *, filter_chain_bounds *);

// filter_surfaces.cpp
void trim_filter_surfaces(extVectorFilter *, size_t);
ERR acquire_filter_surface(extVectorFilter *, size_t, filter_surface *&,
   filter_surface_storage = filter_surface_storage::WORKING);
void release_filter_surface(extVectorFilter *, filter_surface *&);
void release_filter_surfaces(extVectorFilter *, filter_surface *&, const filter_surface * = nullptr);
ERR bind_filter_bitmap(extVectorFilter *, filter_surface &, objBitmap *&, CSTRING = "dummy_fx_bitmap",
   const uint8_t * = nullptr, bool = true);
ERR acquire_filter_bitmap(extVectorFilter *, filter_surface *&, objBitmap *&, CSTRING = "dummy_fx_bitmap",
   bool = true);
ERR get_filter_bitmap(extVectorFilter *, filter_surface *&, objBitmap *&);
ERR filter_surface_size(int, int, size_t, size_t &, int &);
ERR acquire_float_target(extVectorFilter *, filter_surface_format, filter_surface *&, filter_surface_view &);
ERR get_numeric_target(extFilterEffect *, filter_surface_view &, float *&);
ERR get_hdr_target(extFilterEffect *, filter_surface_view &, float *&);

// Format-preserving kernels dispatch both numerical and colour float layouts.
inline ERR get_filter_float_target(extFilterEffect *Effect, filter_surface_format Format,
   filter_surface_view &Layout, float *&Data)
{
   if (Format IS filter_surface_format::RGBA_F32) return get_hdr_target(Effect, Layout, Data);
   return get_numeric_target(Effect, Layout, Data);
}
void write_hdr_bitmap(const filter_surface_view &, objBitmap *, int = 0, int = 0);
ERR convert_filter_colour(extVectorFilter *, const filter_surface_view &, filter_surface *&, filter_surface_view &);
void consume_filter_source(extVectorFilter *, filter_standard_source &);
void release_adapted_inputs(extVectorFilter *, const uint8_t * = nullptr);

// filter_inputs.cpp
// A consumer may defer cross-grid adaptations until it has budgeted the whole step.  Destination must remain
// alive until then.  It has the target geometry and channel layout but no readable pixels until filled.
struct filter_pending_input {
   const filter_input *Binding;
   filter_surface_view Source;
   filter_surface_view *Destination;
   VSM Method;
   size_t PaddingBytes;
   filter_map_view *Parameter = nullptr;
};

using filter_pending_inputs = std::vector<filter_pending_input>;

ERR prepare_normal_height(extVectorFilter *, const filter_step &, VSM, FEM, filter_surface_view &, filter_surface *&,
   size_t * = nullptr, const TClipRectangle<int> * = nullptr, std::span<uint8_t> = {});

ERR read_filter_input(extFilterEffect *, const filter_input &, filter_surface_view &,
   filter_pending_inputs * = nullptr, bool MapSampler = false);
ERR adapt_filter_surface(extVectorFilter *, const filter_surface_view &, VSM, VCS, filter_surface *&,
   filter_surface_view &, FEM = FEM::CLAMP);
ERR standard_source_digest(extVectorFilter *, VSF, filter_cache_key &);
ERR get_source_view(extFilterEffect *, filter_surface_view &, filter_input_role, size_t = 0);
ERR get_source_bitmap(extFilterEffect *, const objBitmap **, filter_input_role, size_t = 0);
const filter_input * planned_named_input(const extFilterEffect *, std::string_view);
ERR get_filter_map(extFilterEffect *, std::string_view, filter_map_view &, filter_pending_inputs * = nullptr,
   bool MapSampler = true);
void param_range_bounds(const extFilterEffect *, uint16_t, double, double &, double &, double = 1.0);
ERR prepare_param_sampler(extFilterEffect *, uint16_t, double, filter_param_sampler &, double = 1.0, double = 1.0,
   filter_pending_inputs * = nullptr);
ERR get_named_filter_bitmap(extFilterEffect *, std::string_view, filter_surface_view &);
ERR working_input(extFilterEffect *, const filter_surface_view &, CS, filter_alpha, filter_surface_view &);
ERR premultiplied_input(extFilterEffect *, const filter_surface_view &, CS, filter_surface_view &);
ERR draw_filter_capture(const extVectorFilter *, extVectorScene *, extVector *, objBitmap *, int, int,
   height_target * = nullptr, const agg::trans_affine & = {}, hdr_target * = nullptr);

// filter_links.cpp
ERR filter_input_error(const extFilterEffect *, filter_input_role, size_t, ERR, CSTRING, OBJECTID = 0);
ERR check_filter_reference(extFilterEffect *, objFilterEffect *, filter_input_role, size_t = 0,
   const filter_positions * = nullptr);
ERR set_named_filter_input(extFilterEffect *, std::string_view, VSF, objFilterEffect * = nullptr);
void clear_filter_references(extFilterEffect *, objFilterEffect * = nullptr);
void update_filter_links(extVectorFilter *);
void unlink_filter_effect(extFilterEffect *);

// One traversal of the filters reachable through SourceFX.  Results expire with the outer plan or format query.
struct filter_hdr_query {
   std::unordered_map<extVectorFilter *, bool> Results;

   bool has_hdr_output(extVectorFilter *);
};

// filter_operations.cpp
filter_operation describe_filter_operation(const extFilterEffect *, filter_hdr_query * = nullptr);
filter_input_kind filter_input_kind_of(filter_surface_format);
bool supports_filter_input(filter_surface_format, const filter_input_contract &);
ERR validate_filter_input_format(const extFilterEffect *, const filter_input_contract &, objFilterEffect *);
ERR validate_filter_producer_format(const extVectorFilter *, const filter_input_contract &, objFilterEffect *);

// filter_params.cpp
std::span<const filter_param_binding> active_filter_params(const extFilterEffect *);
bool has_param_maps(const extFilterEffect *);
const filter_param_binding * active_filter_param(const extFilterEffect *, uint16_t);
filter_input_contract filter_param_contract(const filter_param_binding &);
ERR set_filter_param(extFilterEffect *, std::string_view, std::string_view);
ERR get_filter_param(extFilterEffect *, std::string_view, std::string &);
ERR resolve_effect_curve_key(const extFilterEffect *, std::string_view, extFilterCurve *&, std::string_view &);

struct filter_key_route {
   extFilterEffect *Effect = nullptr; // The effect that handles the key, or null
   extFilterCurve *Curve = nullptr;   // The curve that handles the key, or null
   std::string_view Key;              // The remainder of the key for the handler
};

ERR resolve_filter_key(extVectorFilter *, std::string_view, filter_key_route &);
const filter_param_desc * find_filter_param(const extFilterEffect *, std::string_view);
ERR parse_filter_decimal(std::string_view, double &);
ERR parse_filter_param_binding(extVectorFilter *, std::string_view, filter_param_binding &);
void format_filter_param_binding(const filter_param_binding &, std::string &);
void write_filter_param_xml_attributes(const filter_param_binding &, filter_xml_element &);

// classes/filter_curve.cpp
extVectorFilter * curve_filter(const extFilterCurve *);
const filter_curve_slot * find_filter_curve_slot(const extFilterEffect *, std::string_view);
const filter_curve_slot * find_filter_curve_slot(const extFilterEffect *, uint16_t);
extFilterCurve * filter_effect_curve(const extFilterEffect *, uint16_t);
ERR attach_filter_curve(extFilterEffect *, uint16_t, extFilterCurve *);
void detach_filter_curves(extFilterEffect *, objFilterEffect * = nullptr);
size_t live_curve_consumers(const extFilterCurve *);
ERR find_filter_curve(const extVectorFilter *, std::string_view, extFilterCurve *&);
ERR set_filter_curve_key(extFilterCurve *, std::string_view, std::string_view);
ERR get_filter_curve_key(extFilterCurve *, std::string_view, std::string &);
void clear_curve_references(extVectorFilter *, objFilterEffect *);
void release_filter_curves(extVectorFilter *);
ERR prepare_curve_sampler(extFilterEffect *, uint16_t, filter_curve_sampler &, extFilterCurve * = nullptr);
ERR set_effect_curve(extFilterEffect *, uint16_t, objFilterCurve *);
ERR set_effect_curve_expression(extFilterEffect *, uint16_t, std::string_view);

template<class T, extFilterCurve * T::*Member>
constexpr filter_curve_slot make_filter_curve_slot(CSTRING Name, CSTRING XMLName, uint16_t ID)
{
   return { Name, XMLName, ID,
      [](const extFilterEffect *Effect) { return ((const T *)Effect)->*Member; },
      [](extFilterEffect *Effect, extFilterCurve *Curve) { ((T *)Effect)->*Member = Curve; } };
}

template<uint16_t Slot> struct filter_curve_fields {
   static ERR get_curve(extFilterEffect *Self, objFilterCurve **Value) {
      *Value = find_filter_curve_slot(Self, Slot)->Get(Self);
      return ERR::Okay;
   }

   static ERR set_curve(extFilterEffect *Self, objFilterCurve *Value) {
      return set_effect_curve(Self, Slot, Value);
   }

   static ERR get_expression(extFilterEffect *Self, std::string_view &Value) {
      const auto curve = find_filter_curve_slot(Self, Slot)->Get(Self);
      Value = curve ? std::string_view(curve->ExpressionText) : std::string_view();
      return ERR::Okay;
   }

   static ERR set_expression(extFilterEffect *Self, const std::string_view &Value) {
      return set_effect_curve_expression(Self, Slot, Value);
   }
};

// classes/filter_effect.cpp
ERR FILTEREFFECT_SET_Input(extFilterEffect *, extFilterEffect *);
ERR FILTEREFFECT_SET_SourceType(extFilterEffect *, VSF);

// classes/filter_class.cpp
ERR FILTEREFFECT_GET_XMLDef(extFilterEffect *, std::string &);
ERR bind_filter_xml_input(filter_xml_element &, CSTRING, VSF, objFilterEffect *, const filter_positions &, size_t,
   std::span<filter_xml_element>, std::string_view = {});

// filter_plan.cpp
enum class filter_output_format : uint8_t { RGBA8, SCALAR_F32, ANY };

inline bool is_scalar_map(VFM Mode)
{
   return (Mode IS VFM::BUMP) or (Mode IS VFM::AO) or (Mode IS VFM::ROUGHNESS) or
      (Mode IS VFM::METALLIC) or (Mode IS VFM::REFLECTIVITY);
}

filter_map_bindings resolve_filter_maps(extVectorFilter *, extFilterEffect *&);
std::shared_ptr<extFilterEffect> create_lighting_terminal(extVectorFilter *, extFilterEffect *, VFM, bool);
ERR draw_lighting_terminal(extFilterEffect *);
VFM available_filter_maps(extVectorFilter *);
ERR prepare_filter_plan(extVectorFilter *, filter_plan &, filter_output_format = filter_output_format::RGBA8,
   filter_hdr_query * = nullptr);
bool filter_has_hdr_output(extVectorFilter *);

// filter.cpp
BS::thread_pool<> * filter_thread_pool();
void shutdown_filter_thread_pool();

struct filter_offscene_request {
   int Width = 0, Height = 0;         // Output area in pixels, which is also the user space of the draw
   const objBitmap *Source = nullptr; // Optional SourceGraphic content, aligned to the output's (0,0)
   filter_output_format Output = filter_output_format::RGBA8;
   double Time = std::numeric_limits<double>::quiet_NaN();
   // Receives the final step after a successful draw, before its storage is released.
   std::function<ERR(const filter_step &)> Deliver;
};

ERR render_filter_offscene(extVectorFilter *, const filter_offscene_request &);

// filter_regions.cpp
bool transform_filter_region(TClipRectangle<double> &, const agg::trans_affine &);
ERR resolve_device_filter_region(extVectorFilter *, TClipRectangle<double> &);
ERR set_clip_region(extVectorFilter *);
ERR compute_subregion(const filter_render_context &, filter_step &);
void intersect_filter_axis(double, double, double, double, double, int &, int &);
void intersect_subregion_row(const agg::trans_affine &, const TClipRectangle<double> &, int, int &, int &);
TClipRectangle<int> intersect_subregion_box(const agg::trans_affine &, const TClipRectangle<double> &,
   TClipRectangle<int>);
TClipRectangle<double> filter_coverage_region(const filter_render_context &, const TClipRectangle<double> &);
TClipRectangle<int> filter_image_clip(const filter_render_context &, const TClipRectangle<double> &,
   TClipRectangle<int>);
void clear_filter_margins(const filter_step &, const TClipRectangle<int> &);
void clip_to_subregion(const filter_render_context &, const filter_step &);

// Per-class hooks used by the core pipeline.
filter_operation describe_blurfx(const extFilterEffect *);
filter_operation describe_gaborfx(const extFilterEffect *);
filter_operation describe_cellularfx(const extFilterEffect *);
filter_operation describe_cellstructurefx(const extFilterEffect *);
filter_operation describe_contourfx(const extFilterEffect *);
filter_operation describe_diffusionfx(const extFilterEffect *);
filter_operation describe_channelfx(const extFilterEffect *);
filter_operation describe_gradefx(const extFilterEffect *);
filter_operation describe_tonemapfx(const extFilterEffect *);
filter_operation describe_compositefx(const extFilterEffect *);
filter_operation describe_convolvefx(const extFilterEffect *);
filter_operation describe_displacementfx(const extFilterEffect *);
filter_operation describe_edgefx(const extFilterEffect *);
std::optional<double> edge_normal_height_scale(const extFilterEffect *, const extFilterEffect *);
std::optional<double> resolve_filter_bump_scale(extVectorFilter *);
ERR share_filter_svg(extVectorFilter *, objSVG *);
filter_operation describe_feedbackfx(const extFilterEffect *);
filter_operation describe_flowfx(const extFilterEffect *);
filter_operation describe_imagefx(const extFilterEffect *);
filter_operation describe_isolinefx(const extFilterEffect *);
filter_operation describe_lightingfx(const extFilterEffect *);
void resolve_lightingfx_scene(extFilterEffect *);
void mix_lightingfx_scene(const extFilterEffect *, class filter_cache_hasher &);
filter_operation describe_lookupfx(const extFilterEffect *);
filter_operation describe_mathfx(const extFilterEffect *);
filter_operation describe_morphfx(const extFilterEffect *);
filter_operation describe_motionblurfx(const extFilterEffect *);
filter_operation describe_slopeblurfx(const extFilterEffect *);
filter_operation describe_transformfx(const extFilterEffect *);
filter_operation describe_pavingfx(const extFilterEffect *);
filter_operation describe_halftonefx(const extFilterEffect *);
filter_operation describe_percentilefx(const extFilterEffect *);
filter_operation describe_radialblurfx(const extFilterEffect *);
filter_operation describe_refractionfx(const extFilterEffect *);
filter_operation describe_remapfx(const extFilterEffect *);
filter_operation describe_scatterfx(const extFilterEffect *);
filter_operation describe_sourcefx(const extFilterEffect *, filter_hdr_query *);
filter_cache_key sourcefx_revision_key(const extFilterEffect *);
bool trackable_capture_branch(const extVector *, const extVectorScene *, const extVectorFilter * = nullptr);
filter_operation describe_symmetryfx(const extFilterEffect *);
filter_operation describe_turbulencefx(const extFilterEffect *);
filter_operation describe_weavefx(const extFilterEffect *);

void clear_mergefx_references(extFilterEffect *, objFilterEffect *);
size_t mergefx_layer_count(const extFilterEffect *);
void mergefx_layer_input(const extFilterEffect *, size_t, VSF &, objFilterEffect *&);

void clear_feedbackfx_references(extFilterEffect *, objFilterEffect *);
void feedbackfx_capture_settings(const extFilterEffect *, objFilterEffect *&, bool &);
bool feedbackfx_is_normal_map(const extFilterEffect *);
bool feedbackfx_uses_seed(const filter_step &, const filter_render_context &);
uint64_t feedbackfx_state_revision(const extFilterEffect *);
void release_feedbackfx_state(extFilterEffect *);

void clear_scatterfx_references(extFilterEffect *, objFilterEffect *);
size_t scatterfx_particle_count(const extFilterEffect *);
void scatterfx_particle_input(const extFilterEffect *, size_t, VSF &, objFilterEffect *&, filter_input_contract &);
void scatterfx_particle_source_rect(const extFilterEffect *, size_t, const filter_render_context &, double, double,
   double, double, TClipRectangle<double> &);

std::optional<FLP> flow_profile_preset(const filter_curve_sampler &);

bool transformfx_svg_compatible(const extFilterEffect *);
TClipRectangle<double> transformfx_source_read(const filter_render_context &, const filter_step &,
   const TClipRectangle<double> &);
ERR radialblurfx_source_read(const filter_render_context &, const filter_step &, const TClipRectangle<double> &,
   TClipRectangle<double> &);
filter_sampling slopeblurfx_stencil_reach(const extFilterEffect *, const filter_render_context &);
bool resolve_tile_geometry(const filter_render_context &, const filter_step &, tile_geometry &);

// Per-class XML serialisation hooks.
ERR blur_xml(const extFilterEffect &, filter_xml_element &);
ERR cellular_xml(const extFilterEffect &, filter_xml_element &);
ERR cellstructure_xml(const extFilterEffect &, filter_xml_element &);
ERR contour_xml(const extFilterEffect &, filter_xml_element &);
ERR diffusion_xml(const extFilterEffect &, filter_xml_element &);
ERR channel_xml(const extFilterEffect &, filter_xml_element &);
ERR grade_xml(const extFilterEffect &, filter_xml_element &);
ERR tonemap_xml(const extFilterEffect &, filter_xml_element &);
ERR colour_xml(const extFilterEffect &, filter_xml_element &);
ERR composite_xml(const extFilterEffect &, filter_xml_element &);
ERR convolve_xml(const extFilterEffect &, filter_xml_element &);
ERR displacement_xml(const extFilterEffect &, filter_xml_element &);
ERR edge_xml(const extFilterEffect &, filter_xml_element &);
ERR feedback_xml(const extFilterEffect &, filter_xml_element &);
ERR flood_xml(const extFilterEffect &, filter_xml_element &);
ERR gabor_xml(const extFilterEffect &, filter_xml_element &);
ERR flow_xml(const extFilterEffect &, filter_xml_element &);
ERR gradientmap_xml(const extFilterEffect &, filter_xml_element &);
ERR halftone_xml(const extFilterEffect &, filter_xml_element &);
ERR isoline_xml(const extFilterEffect &, filter_xml_element &);
ERR image_xml(const extFilterEffect &, filter_xml_element &);
ERR lighting_xml(const extFilterEffect &, filter_xml_element &);
ERR lookup_xml(const extFilterEffect &, filter_xml_element &);
ERR math_xml(const extFilterEffect &, filter_xml_element &);
ERR morphology_xml(const extFilterEffect &, filter_xml_element &);
ERR motionblur_xml(const extFilterEffect &, filter_xml_element &);
ERR slopeblur_xml(const extFilterEffect &, filter_xml_element &);
ERR transform_xml(const extFilterEffect &, filter_xml_element &);
ERR paving_xml(const extFilterEffect &, filter_xml_element &);
ERR percentile_xml(const extFilterEffect &, filter_xml_element &);
ERR radialblur_xml(const extFilterEffect &, filter_xml_element &);
ERR refraction_xml(const extFilterEffect &, filter_xml_element &);
ERR remap_xml(const extFilterEffect &, filter_xml_element &);
ERR scatter_xml(const extFilterEffect &, filter_xml_element &);
ERR source_xml(const extFilterEffect &, filter_xml_element &);
ERR symmetry_xml(const extFilterEffect &, filter_xml_element &);
ERR tile_xml(const extFilterEffect &, filter_xml_element &);
ERR turbulence_xml(const extFilterEffect &, filter_xml_element &);
ERR weave_xml(const extFilterEffect &, filter_xml_element &);

#ifdef UNIT_TESTS
inline constexpr CSTRING glFilterSurfaceTestClass = "FilterSurfaceTestFX";

void filter_sampling_unit_tests(int &, int &);
void filter_composite_unit_tests(int &, int &);
void filter_cellular_unit_tests(int &, int &);
void filter_pptbf_unit_tests(int &, int &);
void filter_periodic_lattice_unit_tests(int &, int &);
void filter_convolve_unit_tests(int &, int &);
void filter_motionblur_unit_tests(int &, int &);
void filter_slopeblur_unit_tests(int &, int &);
void filter_contour_unit_tests(int &, int &);
void filter_diffusion_unit_tests(int &, int &);
void filter_marching_squares_unit_tests(int &, int &);
void filter_gradientmap_unit_tests(int &, int &);
void filter_gabor_unit_tests(int &, int &);
void filter_radialblur_unit_tests(int &, int &);
void filter_hdr_unit_tests(int &, int &);
void filter_resample_unit_tests(int &, int &);
void filter_feedback_unit_tests(int &, int &);
void filter_halftone_unit_tests(int &, int &);
void filter_lighting_env_unit_tests(int &, int &);
void filter_lighting_ao_unit_tests(int &, int &);
void filter_lighting_tile_unit_tests(int &, int &);
extern thread_local int glLightingTileWidth, glLightingTileHeight;
extern thread_local size_t glLightingExportBlocks;
#ifdef UNIT_TESTS
extern std::atomic<bool> glLightingDisableSIMD;
#endif
void filter_derivative_unit_tests(int &, int &);
void filter_lookup_unit_tests(int &, int &);
void filter_refraction_unit_tests(int &, int &);
void filter_edge_unit_tests(int &, int &);
void filter_tile_unit_tests(int &, int &);
void filter_scatter_unit_tests(int &, int &);
void filter_flow_unit_tests(int &, int &);
void filter_weave_unit_tests(int &, int &);
void filter_percentile_unit_tests(int &, int &);
void filter_channel_unit_tests(int &, int &);
void filter_grade_unit_tests(int &, int &);
void filter_tonemap_unit_tests(int &, int &);
void filter_math_unit_tests(int &, int &);
void filter_merge_unit_tests(int &, int &);
void filter_symmetry_unit_tests(int &, int &);
void filter_cache_unit_tests(int &, int &);
void filter_curve_unit_tests(int &, int &);
#endif

//********************************************************************************************************************
// Inline / template helpers shared across translation units.

template <bool Linear>
inline uint16_t composite_decode(uint8_t Value)
{
   if constexpr (Linear) return glLinearRGB.convert16(Value);
   else return uint16_t(Value * 257u);
}

template <bool Linear>
inline uint8_t composite_encode(uint16_t Value)
{
   if constexpr (Linear) return glLinearRGB.invert16(Value);
   else return uint8_t((Value + 128u) / 257u);
}

inline auto planned_filter_params(const extFilterEffect *Effect,
   filter_surface_format Format = filter_surface_format::RGBA8)
{
   return active_filter_params(Effect) | std::views::filter([Effect, Format](const filter_param_binding &Binding) {
      if (Binding.Desc->ColourOnly and is_numeric_format(Format)) return false;
      const auto active = Effect->FilterExtension->ParamActive;
      return (not active) or active(Effect, Binding.Desc->ParamID);
   });
}

//********************************************************************************************************************
// Field setter helpers.  filter_assign() stores Value and returns true if it differs from Field, so that callers can
// invalidate their caches and notify the scene only when a field changes.  The check functions validate a value
// without storing it, returning ERR::InvalidValue for non-finite input and ERR::OutOfRange for values out of bounds.

template <class T> inline bool filter_assign(T &Field, const T &Value)
{
   if (Field != Value) {
      Field = Value;
      return true;
   }
   return false;
}

// Units compare by value and scaling.  Only the FD_SCALED flag is retained.

inline bool filter_assign(Unit &Field, const Unit &Value)
{
   if ((Field.Value IS Value.Value) and (Field.scaled() IS Value.scaled())) return false;
   Field = Unit(Value.Value, Value.scaled() ? FD_SCALED : 0);
   return true;
}

inline bool filter_assign(FRGB &Field, const FRGB &Value)
{
   if (same_colour(Field, Value)) return false;
   Field = Value;
   return true;
}

// Stores Value in Field and notifies the scene if it changed.

template <class T> static inline ERR update_effect(extFilterEffect *Effect, T &Field, T Value)
{
   if (filter_assign(Field, Value)) effect_modified(Effect);
   return ERR::Okay;
}

inline ERR filter_check_range(double Value, double Min, double Max)
{
   if (not std::isfinite(Value)) return ERR::InvalidValue;
   if ((Value < Min) or (Value > Max)) return ERR::OutOfRange;
   return ERR::Okay;
}

// Unit values must be at least Minimum, or greater than Minimum if Exclusive.

inline ERR filter_check_unit(const Unit &Value, double Minimum, bool Exclusive = false)
{
   if (not std::isfinite(Value.Value)) return ERR::InvalidValue;
   if (Exclusive ? (Value.Value <= Minimum) : (Value.Value < Minimum)) return ERR::OutOfRange;
   return ERR::Okay;
}

// Validates a colour and returns it in Result with each component clamped to [0, 1].

inline ERR filter_clamp_colour(const FRGB &Value, FRGB &Result)
{
   if ((not std::isfinite(Value.Red)) or (not std::isfinite(Value.Green)) or
       (not std::isfinite(Value.Blue)) or (not std::isfinite(Value.Alpha))) return ERR::InvalidValue;
   Result = {
      std::clamp(Value.Red, 0.0f, 1.0f), std::clamp(Value.Green, 0.0f, 1.0f),
      std::clamp(Value.Blue, 0.0f, 1.0f), std::clamp(Value.Alpha, 0.0f, 1.0f)
   };
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolves a Unit against Reference, the length that a scaled (percentage) value is relative to.

inline double resolve_unit(const Unit &Length, double Reference)
{
   return Length.scaled() ? Length.Value * Reference : Length.Value;
}

//********************************************************************************************************************
// The coordinate frame of primitiveUnits.  In BOUNDING_BOX units the frame is the client's bounding box, otherwise it
// is the identity.  init() returns false if the bounding box is empty, in which case there is nothing to draw.

struct primitive_frame {
   double X = 0, Y = 0, Width = 1, Height = 1;

   bool init(const filter_render_context &Render) {
      if (Render.PrimitiveUnits IS VUNIT::BOUNDING_BOX) {
         const auto &bounds = Render.ClientBounds;
         X      = bounds.left;
         Y      = bounds.top;
         Width  = bounds.width();
         Height = bounds.height();
         if ((Width <= 0) or (Height <= 0)) return false;
      }
      return true;
   }

   // Maps an area in scene user space to primitive units.

   TClipRectangle<double> map(const TClipRectangle<double> &Area) const {
      return { (Area.left - X) / Width, (Area.top - Y) / Height, (Area.right - X) / Width, (Area.bottom - Y) / Height };
   }

   // Returns the transform from primitive units to the space that Base maps scene user space to.

   agg::trans_affine transform(const agg::trans_affine &Base) const {
      agg::trans_affine result;
      result.scale(Width, Height);
      result.translate(X, Y);
      result *= Base;
      return result;
   }
};

//********************************************************************************************************************
// Row-parallel processing.  Each worker receives at least MIN_ROWS_PER_WORKER rows and MIN_PIXELS_PER_WORKER pixels,
// scaled by the relative Cost of a pixel, so that small draws stay on the caller thread rather than pay for a thread
// pool.  A Cost of 1 suits a simple composite.  PROCEDURAL_PIXEL_COST suits effects that evaluate a pattern, shading
// model or large kernel for every pixel.

constexpr size_t MIN_PIXELS_PER_WORKER = 32 * 1024;
constexpr int MIN_ROWS_PER_WORKER = 4;
constexpr size_t PROCEDURAL_PIXEL_COST = 32;

// Returns the number of workers that suit Height rows of Width pixels, which is 1 if the work is too small to share.

inline int filter_row_workers(int Width, int Height, size_t Cost = 1)
{
   if ((Width <= 0) or (Height <= 0)) return 1;
   const size_t count = std::min({ size_t(std::thread::hardware_concurrency()), size_t(Height / MIN_ROWS_PER_WORKER),
      (size_t(Width) * size_t(Height) * Cost) / MIN_PIXELS_PER_WORKER });
   return std::max(int(count), 1);
}

// Calls Function(Start, End) for blocks of the rows StartY to EndY, in parallel if Workers permits.  Each call must
// write only to its own rows.  Nothing is called if the area is empty.  Nested calls from worker threads run inline.

inline thread_local bool tlFilterWorker = false;

template <class FUNCTION>
inline void filter_rows_limited(int Width, int StartY, int EndY, const FUNCTION &Function, int Workers)
{
   if ((Width <= 0) or (EndY <= StartY)) return;

   if ((Workers < 2) or tlFilterWorker) {
      Function(StartY, EndY);
      return;
   }

   if (auto pool = filter_thread_pool(); pool) {
      pool->submit_blocks(StartY, EndY, [&](int Start, int End) {
         tlFilterWorker = true;
         auto reset = kt::Defer([]() { tlFilterWorker = false; });
         Function(Start, End);
      }, Workers).wait();
   }
   else Function(StartY, EndY);
}

template <class FUNCTION>
inline void filter_rows(int Width, int StartY, int EndY, const FUNCTION &Function, size_t Cost = 1)
{
   if ((Width <= 0) or (EndY <= StartY)) return;
   filter_rows_limited(Width, StartY, EndY, Function, filter_row_workers(Width, EndY - StartY, Cost));
}

template<class T>
inline TClipRectangle<T> filter_producer_region(const agg::trans_affine &Transform,
   const TClipRectangle<double> &Subregion, const TClipRectangle<T> &Clip)
{
   const TClipRectangle<T> empty = { Clip.left, Clip.top, Clip.left, Clip.top };
   if ((not Subregion.valid()) or (not Clip.valid())) return empty;

   auto path = Subregion.as_path(Transform);
   const auto bounds = get_bounds(path);
   if ((not bounds.valid()) or (not finite_region(bounds))) return empty;

   // Primitive clipping includes the left and top edges in user space.  Reflection can put those edges on the
   // far side of the bitmap, so account for which bounds include a pixel centre that falls exactly on the edge.
   auto limit = [](double Coordinate, bool RoundPastCentre, T Low, T High) {
      const auto centre = Coordinate - 0.5;
      const auto index = RoundPastCentre ? std::floor(centre) + 1 : std::ceil(centre);
      return T(std::clamp(index, double(Low), double(High)));
   };
   const TClipRectangle<T> region = {
      limit(bounds.left, (Transform.sx < 0) or (Transform.shx < 0), Clip.left, Clip.right),
      limit(bounds.top, (Transform.shy < 0) or (Transform.sy < 0), Clip.top, Clip.bottom),
      limit(bounds.right, (Transform.sx <= 0) and (Transform.shx <= 0), Clip.left, Clip.right),
      limit(bounds.bottom, (Transform.shy <= 0) and (Transform.sy <= 0), Clip.top, Clip.bottom)
   };
   return region.valid() ? region : empty;
}

// Visit the same AGG kernel taps for height and linear colour.  The caller clamps each tap to its crop.

template<class Add>
inline void filter_image_kernel(const agg::image_filter_lut &Kernel, int X, int Y, double FX, double FY, Add Tap)
{
   constexpr int scale = agg::image_subpixel_scale;
   const auto weights = Kernel.weight_array();
   const int start = Kernel.start(), diameter = Kernel.diameter();
   const int phase_x = agg::image_subpixel_mask - int(FX * scale);
   const int phase_y = agg::image_subpixel_mask - int(FY * scale);
   for (int ky = 0; ky < diameter; ky++) {
      const double wy = weights[phase_y + ky * scale];
      for (int kx = 0; kx < diameter; kx++) {
         const double wx = weights[phase_x + kx * scale];
         Tap(X + start + kx, Y + start + ky, wx * wy);
      }
   }
}

template<class Sample>
inline ERR render_scalar_to_filter(extFilterEffect *Effect, int Width, int Height, ARF AspectRatio,
   VSM Method, bool Bounded, Sample Tap, bool Parallel = false)
{
   agg::trans_affine forward, inverse;
   if (auto error = filter_image_transform(Effect, Width, Height, AspectRatio, forward, inverse);
       error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   filter_surface_view layout;
   float *data;
   if (auto error = get_numeric_target(Effect, layout, data); error != ERR::Okay) return error;

   TClipRectangle<double> bounds { 0, 0, double(Width), double(Height) };
   if (not transform_filter_region(bounds, forward)) return ERR::OutOfRange;

   const auto &clip = layout.Valid;
   const int left   = int(std::clamp(std::floor(bounds.left), double(clip.left), double(clip.right)));
   const int right  = int(std::clamp(std::ceil(bounds.right), double(clip.left), double(clip.right)));
   const int top    = int(std::clamp(std::floor(bounds.top), double(clip.top), double(clip.bottom)));
   const int bottom = int(std::clamp(std::ceil(bounds.bottom), double(clip.top), double(clip.bottom)));

   const bool nearest  = Method IS VSM::NEIGHBOUR;
   const bool bilinear = (Method IS VSM::BILINEAR) or (Method IS VSM::AUTO);
   auto kernel = (nearest or bilinear) ? (agg::image_filter_lut *)nullptr :
      (agg::image_filter_lut *)vec::GetFilter(Method, inverse.sx, inverse.sy, 0);
   if ((not nearest) and (not bilinear) and (not kernel)) return ERR::AllocMemory;

   auto tap = [&](int X, int Y) {
      return Tap(std::clamp(X, 0, Width - 1), std::clamp(Y, 0, Height - 1));
   };

   auto render_row = [&](int Y) {
      auto row = data + std::ptrdiff_t(Y) * (layout.Stride / sizeof(float));
      for (int x = left; x < right; x++) {
         double sx, sy;
         map_filter_pixel_centre(inverse, x, Y, sx, sy);

         // Pixels outside the image (including letterboxing) retain the surface's invalid sample.

         if (not ((sx >= 0) and (sx < Width) and (sy >= 0) and (sy < Height))) continue;

         if (nearest) {
            row[x] = float(tap(int(sx), int(sy)));
            continue;
         }

         sx -= 0.5;
         sy -= 0.5;
         const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
         const double fx = sx - ix, fy = sy - iy;

         if (bilinear) {
            if ((fx IS 0.0) and (fy IS 0.0)) {
               row[x] = float(tap(ix, iy));
               continue;
            }

            const double a = std::lerp(tap(ix, iy), tap(ix + 1, iy), fx);
            const double b = std::lerp(tap(ix, iy + 1), tap(ix + 1, iy + 1), fx);
            row[x] = float(std::lerp(a, b, fy));
         }
         else {
            // Use the image kernel weights, accumulating the height itself without integer rounding.

            double height = 0;
            filter_image_kernel(*kernel, ix, iy, fx, fy, [&](int X, int Y, double Weight) {
               height += Weight * tap(X, Y);
            });
            constexpr double scale = agg::image_filter_scale;
            height /= scale * scale;
            row[x] = Bounded ? float(std::clamp(height, 0.0, 1.0)) : finite_hdr(float(height));
         }
      }
   };

   const int workers = Parallel ? filter_row_workers(right - left, bottom - top) : 1;
   filter_rows_limited(right - left, top, bottom, [&](int Start, int End) {
      for (int y = Start; y < End; y++) render_row(y);
   }, workers);

   return ERR::Okay;
}

//********************************************************************************************************************
// Checks out uninitialised scratch storage for Count elements, owned by the draw's working surfaces.  Acquisition only
// manages filter storage and cannot call client code, so the active step remains valid once it has been checked.

template<class T>
inline ERR get_filter_scratch(extFilterEffect *Effect, size_t Count, T *&Data)
{
   if (not active_filter_step(Effect)) return ERR::InvalidState;
   if (Count > MAX_FILTER_SURFACE_BYTES / sizeof(T)) return ERR::AllocMemory;

   auto filter = Effect->Filter;
   filter_surface *surface;
   if (auto error = acquire_filter_surface(filter, Count * sizeof(T), surface); error != ERR::Okay) return error;
   auto &working = filter->Render->WorkingSurfaces;
   surface->Next = working;
   working = surface;
   Data = (T *)surface->Data.get();
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_cache.h"

//********************************************************************************************************************

inline bool has_filter_draw_subscribers(const extFilterEffect *Effect)
{
   return Effect->NotifyFlags.load(std::memory_order_relaxed) & (1ULL << int(AC::Draw));
}

/*********************************************************************************************************************

-CLASS-
FeedbackFX: Feeds a frame of the pipeline back into the next draw.

FeedbackFX retains a frame of the filter pipeline at the end of each successful draw and outputs it on the next one.
This allows stateful effects that evolve over successive draws, such as motion trails, ink diffusion, ripple
simulations and progressive reaction-diffusion.

The frame retained is the result of the #FeedbackSource effect, or the final result of the filter if
#FeedbackSource is not set.  The source can follow the FeedbackFX in the pipeline, because it is read only once the
draw has completed.  A draw that fails or is repeated by the renderer leaves the retained frame unchanged.

Until a frame has been retained, the effect outputs its @FilterEffect.Input, which seeds the first frame.
If @FilterEffect.SourceType is `NONE`, the first frame is transparent for images and zero for numerical surfaces.
A frame is also seeded from the @FilterEffect.Input after #Reset() or a change of format.  #CoordinateSpace
controls alignment and #ResizeMode controls how the frame adapts to a change in dimensions or transform.

Retained frames count towards the storage that a @VectorFilter may hold between draws.  A frame that would exceed
that limit causes the draw to fail with `ERR::AllocMemory`, leaving the previous frame in place.

Each animated vector should use its own @VectorFilter, because a FeedbackFX holds a single frame regardless of how
many vectors use the filter.

FeedbackFX is a Kōtuku extension that requires a @VectorScene.Compliance of `NONE`.  SVG documents can use the effect
with the `xvg:feFeedback` element.  Refer to the XVG Reference Manual for its attributes.

-END-

Future work:

- Multi-substep execution (`VectorFilter.Step(Count)` or `FeedbackFX.Substeps`): Advance a feedback loop $k$ internal
  iterations per draw without copying intermediate frames to a display target (ideal for running 4–8
  reaction-diffusion or fluid-advection sub-steps per 60 Hz frame).

- Direct buffer seeding / snapshot readback API: Methods on `FeedbackFX` to upload an initial `objBitmap` /
  `array<float>` state directly or snapshot the retained buffer without triggering a full filter draw.

- Per-frame `DeltaTime` / `FrameIndex` exposure:** optional built-in uniforms or parameter bindings for time-varying
  forces and framerate-independent decay ($d^{\Delta t}$).

*********************************************************************************************************************/

#include <atomic>
#include "filter_feedback.h"

class extFeedbackFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FEEDBACKFX;
   static constexpr CSTRING CLASS_NAME = "FeedbackFX";
   using create = kt::Create<extFeedbackFX>;

   double Decay = 1.0;
   FOM OutputMode = FOM::NATIVE;
   FBR ResizeMode = FBR::RESET;
   FBC CoordinateSpace = FBC::LOCAL;
   int Paused = 0;

   // The field table follows the storage order above.  Private state starts here.

   objFilterEffect *FeedbackSource = nullptr;
   filter_feedback_state State;  // The frame retained by the last successful draw
   uint64_t StateRevision = 0; // Retained pixels and metadata used by the step cache while paused
   std::atomic_int64_t FrameCount = 0; // Status read independently of the parent filter lock
   bool OutputNormalMap = false; // The last draw output normal map data

   extFeedbackFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) { }

   // Unlinking here releases the retained frame while the filter is still charged for it.

   ~extFeedbackFX() { unlink_filter_effect(this); }

   // The format of the effect's result.  NATIVE inherits the format of the Input, which the planner resolves.

   filter_surface_format format() const {
      switch (OutputMode) {
         case FOM::SCALAR: return filter_surface_format::SCALAR_F32;
         case FOM::VECTOR: return filter_surface_format::VECTOR_F32;
         default: return filter_surface_format::RGBA8;
      }
   }
};

//********************************************************************************************************************
// The linear components of the transform to the step grid.  Translation is handled by the frame origins.

static std::array<double, 4> feedback_linear(const filter_render_context &Render)
{
   return { Render.ToScene.sx, Render.ToScene.shy, Render.ToScene.shx, Render.ToScene.sy };
}

static int feedback_filter_origin(double Coordinate)
{
   constexpr double limit = double(std::numeric_limits<int>::max());
   return int(std::clamp(std::floor(Coordinate), -limit, limit));
}

enum class feedback_transfer { SEED, COPY, RESAMPLE };

static feedback_transfer feedback_frame_transfer(const extFeedbackFX &Effect, int Width, int Height,
   filter_surface_format Format, double Scale, const std::array<double, 4> &Linear)
{
   const auto &state = Effect.State;
   if ((not state.Data) or (state.Format != Format)) return feedback_transfer::SEED;
   if (feedback_geometry_matches(state, Width, Height, Format, Scale, Linear)) return feedback_transfer::COPY;
   if (Effect.ResizeMode IS FBR::RESAMPLE) return feedback_transfer::RESAMPLE;
   if ((Effect.ResizeMode IS FBR::PRESERVE) and (state.Scale IS Scale) and
       feedback_linear_matches(state.Linear, Linear)) return feedback_transfer::COPY;
   return feedback_transfer::SEED;
}

//********************************************************************************************************************
// Resolve which pixels are retained on the current grid.  The renderer uses the same layout when deciding whether
// the seed contributes to a paused result's cache key.

struct feedback_draw_layout {
   feedback_transfer Transfer;
   int64_t OffsetX = 0, OffsetY = 0;
   TClipRectangle<int> Retained = { 0 };

   bool needs_seed(int Width, int Height) const {
      return (Transfer IS feedback_transfer::SEED) or ((Transfer IS feedback_transfer::COPY) and
         ((Retained.width() != Width) or (Retained.height() != Height)));
   }
};

static feedback_draw_layout feedback_layout(const extFeedbackFX &Effect, const filter_step &Step,
   const filter_render_context &Render)
{
   const auto &state = Effect.State;
   const auto &clip = Render.VectorClip;
   feedback_draw_layout layout{ feedback_frame_transfer(Effect, clip.width(), clip.height(), Step.Format,
      Render.Scale, feedback_linear(Render)) };
   if (layout.Transfer != feedback_transfer::COPY) return layout;

   layout.OffsetX = int64_t(state.OriginX) - clip.left;
   layout.OffsetY = int64_t(state.OriginY) - clip.top;
   if (Effect.CoordinateSpace IS FBC::LOCAL) {
      layout.OffsetX += int64_t(feedback_filter_origin(Render.FilterClip.left)) - state.FilterOriginX;
      layout.OffsetY += int64_t(feedback_filter_origin(Render.FilterClip.top)) - state.FilterOriginY;
   }

   const auto right = layout.OffsetX + state.Width, bottom = layout.OffsetY + state.Height;
   if ((right <= 0) or (bottom <= 0) or (layout.OffsetX >= clip.width()) or (layout.OffsetY >= clip.height())) {
      return { feedback_transfer::SEED };
   }
   layout.Retained = {
      int(std::max<int64_t>(0, layout.OffsetX)), int(std::max<int64_t>(0, layout.OffsetY)),
      int(std::min<int64_t>(clip.width(), right)), int(std::min<int64_t>(clip.height(), bottom))
   };
   return layout;
}

//********************************************************************************************************************
// Split an area around a contained rectangle into disjoint strips.

static std::array<TClipRectangle<int>, 4> feedback_border(const TClipRectangle<int> &Area,
   const TClipRectangle<int> &Interior)
{
   if (not Interior.valid()) return { Area, { 0 }, { 0 }, { 0 } };
   return { TClipRectangle<int>{ Area.left, Area.top, Area.right, Interior.top },
      { Area.left, Interior.bottom, Area.right, Area.bottom },
      { Area.left, Interior.top, Interior.left, Interior.bottom },
      { Interior.right, Interior.top, Area.right, Interior.bottom } };
}

static void clear_feedback_rect(const filter_feedback::target_view &Target, size_t PixelBytes,
   const TClipRectangle<int> &Rect)
{
   if (not Rect.valid()) return;
   const size_t bytes = size_t(Rect.width()) * PixelBytes;
   if (Rect.width() IS Target.Width) std::memset(Target.row(Rect.top), 0, bytes * Rect.height());
   else {
      const size_t start = size_t(Rect.left) * PixelBytes;
      for (int y = Rect.top; y < Rect.bottom; ++y) std::memset(Target.row(y) + start, 0, bytes);
   }
}

//********************************************************************************************************************
// Convert just the copied seed pixels with the bitmap's normal rounding and restore the target descriptor.

static ERR convert_feedback_seed(objBitmap &Target, const filter_surface_view &Input,
   const TClipRectangle<int> &Rect)
{
   const auto clip = Target.Clip;
   const auto flags = Target.Flags;
   const auto encoding = Target.ColourSpace;
   auto restore = kt::Defer([&]() {
      Target.Clip = clip;
      Target.Flags = flags;
      Target.ColourSpace = encoding;
   });

   Target.Clip = { Rect.left, Rect.top, Rect.right, Rect.bottom };
   Target.ColourSpace = Input.Encoding;
   if (Input.Alpha IS filter_alpha::PREMULTIPLIED) {
      Target.Flags |= BMF::PREMUL;
      if (auto error = Target.demultiply(); error != ERR::Okay) return error;
   }
   return Input.Encoding IS CS::SRGB ? ERR::Okay : Target.convertToRGB();
}

//********************************************************************************************************************
// Seed only the exposed strips.  Missing input and non-finite numerical values are filled with zero.

static ERR seed_feedback_frame(extFeedbackFX *Self, const filter_step &Step,
   const filter_feedback::target_view &Target, int OriginX, int OriginY, const TClipRectangle<int> &Retained)
{
   const auto pixel_bytes = filter_pixel_bytes(Step.Format);
   filter_surface_view input;
   const auto error = get_source_view(Self, input, filter_input_role::INPUT);
   if ((error != ERR::Okay) and (error != ERR::Continue)) return error;
   if ((error IS ERR::Okay) and (input.Format != Step.Format)) return ERR::NoSupport;

   const bool image = Step.Format IS filter_surface_format::RGBA8;
   const bool convert = image and ((input.Encoding != CS::SRGB) or (input.Alpha != filter_alpha::STRAIGHT));
   Self->OutputNormalMap = input.NormalMap and (not convert);
   const int64_t dx = int64_t(input.OriginX) - OriginX, dy = int64_t(input.OriginY) - OriginY;
   const TClipRectangle<int> valid{
      int(std::clamp<int64_t>(input.Valid.left + dx, 0, Target.Width)),
      int(std::clamp<int64_t>(input.Valid.top + dy, 0, Target.Height)),
      int(std::clamp<int64_t>(input.Valid.right + dx, 0, Target.Width)),
      int(std::clamp<int64_t>(input.Valid.bottom + dy, 0, Target.Height))
   };

   for (const auto &strip : feedback_border({ 0, 0, Target.Width, Target.Height }, Retained)) {
      if (not strip.valid()) continue;
      auto covered = strip;
      covered.shrinking(valid);
      for (const auto &blank : feedback_border(strip, covered)) clear_feedback_rect(Target, pixel_bytes, blank);
      if (not covered.valid()) continue;

      const size_t bytes = size_t(covered.width()) * pixel_bytes;
      const size_t source_offset = size_t(covered.left - dx) * pixel_bytes;
      const size_t target_offset = size_t(covered.left) * pixel_bytes;
      for (int y = covered.top; y < covered.bottom; ++y) {
         const auto source = input.row(int(y - dy)) + source_offset;
         const auto target = Target.row(y) + target_offset;
         if (image) std::memcpy(target, source, bytes);
         else {
            const auto samples = (const float *)source;
            const auto output = (float *)target;
            for (size_t i = 0; i < bytes / sizeof(float); ++i) {
               output[i] = std::isfinite(samples[i]) ? samples[i] : 0.0f;
            }
         }
      }
      if (convert) {
         if (auto error = convert_feedback_seed(*Self->Target, input, covered); error != ERR::Okay) return error;
      }
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// Outputs the retained frame, or the seed if there is none that suits the draw.  Retained pixels are aligned to the
// filter region in LOCAL coordinates and to the scene in SCENE coordinates, and pixels that the retained frame does
// not cover are seeded.

static ERR FEEDBACKFX_Draw(extFeedbackFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   const auto &render = *Self->Filter->Render;
   Self->OutputNormalMap = false;

   filter_feedback::target_view target;
   filter_feedback::options options = { .Decay = Self->Decay };

   if (step->Format IS filter_surface_format::RGBA8) {
      const auto bitmap = Self->Target;
      if (not bitmap) return ERR::InvalidState;
      options.AlphaByte = bitmap->ColourFormat->AlphaPos >> 3;
      options.BlueByte = bitmap->ColourFormat->BluePos >> 3;
      target = { { bitmap->Data, size_t(bitmap->Height) * size_t(bitmap->LineWidth) }, bitmap->Width, bitmap->Height,
         bitmap->LineWidth };
   }
   else {
      filter_surface_view layout;
      float *data;
      if (auto error = get_filter_float_target(Self, step->Format, layout, data); error != ERR::Okay) return error;
      target = { { (uint8_t *)data, size_t(layout.Height) * size_t(layout.Stride) }, layout.Width, layout.Height,
         layout.Stride };
   }

   const auto &state = Self->State;
   const auto layout = feedback_layout(*Self, *step, render);
   if (layout.Transfer IS feedback_transfer::RESAMPLE) {
      Self->OutputNormalMap = state.NormalMap;
      return filter_feedback::resample(state, target, options) ? ERR::Okay : ERR::InvalidState;
   }

   if (layout.needs_seed(target.Width, target.Height)) {
      const auto error = seed_feedback_frame(Self, *step, target, render.VectorClip.left, render.VectorClip.top,
         layout.Retained);
      if ((error != ERR::Okay) or (layout.Transfer IS feedback_transfer::SEED)) return error;
   }

   Self->OutputNormalMap = state.NormalMap;
   return filter_feedback::copy_overlap(state, target, layout.OffsetX, layout.OffsetY, options) ?
      ERR::Okay : ERR::InvalidState;
}

/*********************************************************************************************************************

-ACTION-
Reset: Discards the retained frame.

Reset releases the retained frame and sets #FrameCount to zero.  The next draw is seeded from the @FilterEffect.Input.

-ERRORS-
Okay
InUse: The parent filter is drawing.
TimeOut: The parent VectorFilter is locked by another thread.
-END-

*********************************************************************************************************************/

static ERR FEEDBACKFX_Reset(extFeedbackFX *Self)
{
   if (auto filter = Self->Filter) {
      // Drawing locks the filter before the effect.  Avoid waiting for the parent while holding the child lock.

      if (auto error = filter->lock(0); error != ERR::Okay) return error;
      const auto unlock = kt::Defer([&]() { filter->unlock(); });
      if (filter->Render) return ERR::InUse;

      release_feedbackfx_state(Self);
      effect_modified(Self);
   }
   else release_feedbackfx_state(Self);

   return ERR::Okay;
}

//********************************************************************************************************************
// These settings affect the render plan or how the retained frame is read and committed.

template <class T> static ERR update_feedback_plan(extFeedbackFX *Self, T &Field, T Value)
{
   if (filter_assign(Field, Value)) {
      if (Self->Filter) Self->Filter->GraphRevision++;
      effect_modified(Self);
   }
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
CoordinateSpace: Anchors the retained frame to the filter region or to the scene.
Lookup: FBC

`LOCAL`, the default, anchors the retained frame to the filter region, so that the frame moves with the client
vector.  The full filter region is processed where its surface can be allocated.

`SCENE` anchors the retained frame to the scene's device pixels, so that a moving vector leaves its trail in place.
Pixels that the retained frame does not cover are seeded from the @FilterEffect.Input.

*********************************************************************************************************************/

static ERR FEEDBACKFX_SET_CoordinateSpace(extFeedbackFX *Self, FBC Value)
{
   if ((Value != FBC::LOCAL) and (Value != FBC::SCENE)) return ERR::OutOfRange;
   return update_feedback_plan(Self, Self->CoordinateSpace, Value);
}

/*********************************************************************************************************************

-FIELD-
Decay: Scales the retained frame as it is output.
Range: [0,1]

Decay is applied to the retained frame each time that it is output, in the range `[0, 1]`.  The default of `1.0`
outputs the frame unaltered.  Images fade towards transparency without darkening their colour, and normal maps fade
towards a flat surface.  Numerical surfaces are multiplied by the Decay, so a value repeatedly fed back decays
geometrically.

*********************************************************************************************************************/

static ERR FEEDBACKFX_SET_Decay(extFeedbackFX *Self, double Value)
{
   if (auto error = filter_check_range(Value, 0.0, 1.0); error != ERR::Okay) return error;
   return update_effect(Self, Self->Decay, Value);
}

/*********************************************************************************************************************

-FIELD-
FeedbackSource: The effect whose result is retained at the end of each draw.

FeedbackSource names an effect of the same filter whose result is retained for the next draw.  It may precede or
follow the FeedbackFX.  If it is not set, the final result of the filter is retained.  The source must produce the
same kind of data as the FeedbackFX and use the same @FilterEffect.ResolutionScale.  Colour images convert to
the frame precision on capture.  Numerical fields and normal maps require matching formats.  Other mismatches
return `ERR::NoSupport`.  A final effect can only be retained at a ResolutionScale of `1.0`.

The reference is cleared if the source is removed from the filter.

*********************************************************************************************************************/

static ERR FEEDBACKFX_GET_FeedbackSource(extFeedbackFX *Self, objFilterEffect **Value)
{
   *Value = Self->FeedbackSource;
   return ERR::Okay;
}

static ERR FEEDBACKFX_SET_FeedbackSource(extFeedbackFX *Self, objFilterEffect *Value)
{
   if (Value) {
      if (Value IS Self) return ERR::Recursion;
      if (Value->Class->BaseClassID != CLASSID::FILTEREFFECT) return ERR::WrongClass;
      if ((not Self->Filter) or (((extFilterEffect *)Value)->Filter != Self->Filter) or Value->collecting()) {
         return ERR::InvalidValue;
      }
   }

   return update_feedback_plan(Self, Self->FeedbackSource, Value);
}

/*********************************************************************************************************************

-FIELD-
FrameCount: The number of frames retained since the effect was created or reset.

FrameCount is zero until a draw has retained a frame.  It increases by one with each successful draw.  A change
of format or a geometry change that resets the frame restarts the count at one.  The count stays fixed while
the effect is #Paused.

*********************************************************************************************************************/

static ERR FEEDBACKFX_GET_FrameCount(extFeedbackFX *Self, int64_t *Value)
{
   *Value = Self->FrameCount.load(std::memory_order_relaxed);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
HasState: True if a retained frame is resident.

*********************************************************************************************************************/

static ERR FEEDBACKFX_GET_HasState(extFeedbackFX *Self, int *Value)
{
   *Value = Self->FrameCount.load(std::memory_order_relaxed) > 0;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects the format of the retained frame.
Lookup: FOM

`NATIVE`, the default, uses the format of the @FilterEffect.Input, or `IMAGE` if the input is unset or a standard
source.  `IMAGE` retains straight colour in the filter's precision.  HDR frames retain linear RGB above one.
Decay reduces coverage and leaves straight RGB unchanged until the pixel becomes transparent.
`SCALAR` and `VECTOR` retain `SCALAR_F32` and `VECTOR_F32` surfaces,
and require an @FilterEffect.Input of the same format if one is set.

*********************************************************************************************************************/

static ERR FEEDBACKFX_SET_OutputMode(extFeedbackFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::SCALAR) and (Value != FOM::VECTOR) and (Value != FOM::NATIVE)) {
      return ERR::OutOfRange;
   }

   return update_feedback_plan(Self, Self->OutputMode, Value);
}

/*********************************************************************************************************************

-FIELD-
Paused: Outputs the retained frame without retaining a new one.

While Paused is true, the effect outputs the retained frame on every draw, subject to #Decay, and #FrameCount does
not change.  If no frame has been retained, the @FilterEffect.Input is output.

*********************************************************************************************************************/

static ERR FEEDBACKFX_SET_Paused(extFeedbackFX *Self, int Value)
{
   return update_feedback_plan(Self, Self->Paused, Value ? 1 : 0);
}

/*********************************************************************************************************************

-FIELD-
ResizeMode: Selects how the retained frame adapts to a change of geometry.
Lookup: FBR

ResizeMode applies when the dimensions of the draw, or the scale or rotation of the client, change between draws.
`RESET`, the default, seeds a new frame from the @FilterEffect.Input.  `PRESERVE` copies overlapping pixels in
the chosen #CoordinateSpace and seeds newly exposed pixels.  If the grid scale or linear transform changes,
`PRESERVE` seeds a new frame.  `RESAMPLE` bilinearly maps the retained frame across the new dimensions.

The preserved or resampled frame is subject to #Decay.  A change of format always reseeds the frame.

*********************************************************************************************************************/

static ERR FEEDBACKFX_SET_ResizeMode(extFeedbackFX *Self, FBR Value)
{
   if ((Value != FBR::RESET) and (Value != FBR::PRESERVE) and (Value != FBR::RESAMPLE)) return ERR::OutOfRange;
   return update_feedback_plan(Self, Self->ResizeMode, Value);
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.

The element is `xvg:feFeedback`, with unprefixed attributes named after the fields.  Fields at their default values
are omitted.  @VectorFilter.EffectXML writes the #FeedbackSource as a `source` reference, which may name a later
primitive.  The retained frame is not serialised.
-END-

*********************************************************************************************************************/

ERR feedback_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   const auto &effect = (const extFeedbackFX &)Base;
   Element.Name = "xvg:feFeedback";

   switch (effect.OutputMode) {
      case FOM::IMAGE:  Element.attribute("outputMode", "image"); break;
      case FOM::SCALAR: Element.attribute("outputMode", "scalar"); break;
      case FOM::VECTOR: Element.attribute("outputMode", "vector"); break;
      default: break;
   }

   if (effect.Decay != 1.0) Element.attribute("decay", effect.Decay);
   if (effect.Paused) Element.attribute("paused", "true");
   if (effect.ResizeMode IS FBR::PRESERVE) Element.attribute("resizeMode", "preserve");
   else if (effect.ResizeMode IS FBR::RESAMPLE) Element.attribute("resizeMode", "resample");
   if (effect.CoordinateSpace IS FBC::SCENE) Element.attribute("coordinateSpace", "scene");
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_feedback_def.c"

static const FieldArray clFeedbackFXFields[] = {
   { "Decay",           FDF_DOUBLE|FDF_RW, nullptr, FEEDBACKFX_SET_Decay },
   { "OutputMode",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FEEDBACKFX_SET_OutputMode, &clFeedbackFXFOM },
   { "ResizeMode",      FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FEEDBACKFX_SET_ResizeMode, &clFeedbackFXFBR },
   { "CoordinateSpace", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, FEEDBACKFX_SET_CoordinateSpace, &clFeedbackFXFBC },
   { "Paused",          FDF_INT|FDF_RW, nullptr, FEEDBACKFX_SET_Paused },
   // Virtual fields
   { "FeedbackSource",  FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, FEEDBACKFX_GET_FeedbackSource, FEEDBACKFX_SET_FeedbackSource, CLASSID::FILTEREFFECT },
   { "FrameCount",      FDF_VIRTUAL|FDF_INT64|FDF_R, FEEDBACKFX_GET_FrameCount },
   { "HasState",        FDF_VIRTUAL|FDF_INT|FDF_R, FEEDBACKFX_GET_HasState },
   { "XMLDef",          FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   END_FIELD
};

//********************************************************************************************************************

ERR init_feedbackfx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::FEEDBACKFX),
      fl::Name("FeedbackFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clFeedbackFXActions),
      fl::Fields(clFeedbackFXFields),
      fl::Size(sizeof(extFeedbackFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************
// LOCAL coordinates retain the whole filter region, so that the frame survives pans that move it off the page.

filter_operation describe_feedbackfx(const extFilterEffect *Effect)
{
   const auto self = (const extFeedbackFX *)Effect;
   const bool native = self->OutputMode IS FOM::NATIVE;
   return {
      .Inputs = filter_inputs::SINGLE,
      .Sampling = [](const filter_step &Step) -> filter_sampling {
         return { .EntireRegion = ((const extFeedbackFX *)Step.Effect)->CoordinateSpace IS FBC::LOCAL };
      },
      .Primary = native ? filter_input_kind::ANY : filter_input_kind_of(self->format()),
      .Format = self->format(),
      .SupportsHDR = true,
      .InputFormat = native,
      .InputRegion = false,
      .PrimaryOptional = true,
      .PrimaryNativeOnly = true,
      .NumericClipValue = 0.0f,
      .Cacheable = bool(self->Paused),
      .PropagatesNormalMap = native,
      .WritesFullTarget = true
   };
}

//********************************************************************************************************************

void clear_feedbackfx_references(extFilterEffect *Effect, objFilterEffect *Producer)
{
   auto self = (extFeedbackFX *)Effect;
   if ((not Producer) or (self->FeedbackSource IS Producer)) self->FeedbackSource = nullptr;
}

void feedbackfx_capture_settings(const extFilterEffect *Effect, objFilterEffect *&Source, bool &Paused)
{
   const auto self = (const extFeedbackFX *)Effect;
   Source = self->FeedbackSource;
   Paused = self->Paused;
}

bool feedbackfx_is_normal_map(const extFilterEffect *Effect)
{
   return ((const extFeedbackFX *)Effect)->OutputNormalMap;
}

bool feedbackfx_uses_seed(const filter_step &Step, const filter_render_context &Render)
{
   const auto layout = feedback_layout(*(const extFeedbackFX *)Step.Effect, Step, Render);
   return layout.needs_seed(Render.VectorClip.width(), Render.VectorClip.height());
}

uint64_t feedbackfx_state_revision(const extFilterEffect *Effect)
{
   return ((const extFeedbackFX *)Effect)->StateRevision;
}

//********************************************************************************************************************
// Frees the retained frame of a FeedbackFX, crediting its storage to the filter.  Other effects are ignored.

void release_feedbackfx_state(extFilterEffect *Effect)
{
   if (Effect->classID() != CLASSID::FEEDBACKFX) return;
   auto self = (extFeedbackFX *)Effect;
   auto &state = self->State;
   if (auto filter = Effect->Filter) {
      filter->FeedbackBytes -= state.Bytes;
      filter->SurfaceBytes -= state.Bytes;
   }
   state = {};
   ++self->StateRevision;
   self->FrameCount.store(0, std::memory_order_relaxed);
}

//********************************************************************************************************************
// Checks all captures and allocates any replacement storage before the result is delivered.  The retained budget
// applies to the frames after replacement, and allocations are also subject to the draw's live storage limit.

ERR prepare_feedbackfx_captures(extVectorFilter *Filter, std::vector<filter_feedback_frame> &Frames)
{
   kt::Log log(__FUNCTION__);
   auto &render = *Filter->Render;
   const auto &captures = render.Plan.FeedbackCaptures;

   size_t retained = Filter->FeedbackBytes;
   for (const auto &capture : captures) {
      retained -= ((const extFeedbackFX *)capture.FeedbackStep->Effect)->State.Bytes;
   }

   Frames.reserve(captures.size());
   size_t allocated = 0;
   for (const auto &capture : captures) {
      const auto effect = (extFeedbackFX *)capture.FeedbackStep->Effect;
      step_render_frame active_frame(render, capture.FeedbackStep);
      if (active_frame.Error != ERR::Okay) return active_frame.Error;

      auto &frame = Frames.emplace_back();
      const auto &result = capture.SourceStep->Result;
      if (result.Format != capture.FeedbackStep->Format) {
         filter_surface *surface;
         if (auto error = convert_filter_colour(Filter, result, surface, frame.Converted); error != ERR::Okay) {
            return error;
         }
         surface->Next = render.WorkingSurfaces;
         render.WorkingSurfaces = surface;
         if (allocated > MAX_FILTER_SURFACE_BYTES - render.LiveBytes) return log.warning(ERR::AllocMemory);
      }
      const auto &source = frame.Converted.Data ? frame.Converted : result;
      if ((not source.Data) or (source.Format != capture.FeedbackStep->Format) or (source.Width <= 0) or
          (source.Height <= 0)) {
         log.warning("%s #%d has no result from effect #%d to retain.", effect->className(), effect->UID,
            capture.SourceStep->Effect->UID);
         return ERR::NoData;
      }

      frame.Capture = capture;
      if (auto error = filter_surface_size(source.Width, source.Height, filter_pixel_bytes(source.Format),
            frame.Bytes, frame.Stride); error != ERR::Okay) return log.warning(error);

      const auto bytes = frame.Bytes;
      if (bytes > MAX_FEEDBACK_BYTES - retained) {
         log.warning("%s #%d needs %zu bytes for its frame with %zu retained (limit %zu).", effect->className(),
            effect->UID, bytes, retained, MAX_FEEDBACK_BYTES);
         return ERR::AllocMemory;
      }
      retained += bytes;

      if (bytes != effect->State.Bytes) {
         if (bytes > MAX_FILTER_SURFACE_BYTES - render.LiveBytes - allocated) return log.warning(ERR::AllocMemory);
         frame.Data.reset(new (std::nothrow) uint8_t[bytes]);
         if (not frame.Data) return log.warning(ERR::AllocMemory);
         allocated += bytes;
      }

      frame.FilterOriginX = feedback_filter_origin(render.FilterClip.left);
      frame.FilterOriginY = feedback_filter_origin(render.FilterClip.top);
      frame.Linear = feedback_linear(render);
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Applies the prepared replacements after delivery succeeds.  A sole capture can trade equal-sized buffers with
// its source just before the source slot goes back to the free list.  A scene's final result is still in use.

void commit_feedbackfx_captures(extVectorFilter *Filter, std::span<filter_feedback_frame> Frames)
{
   const auto &render = *Filter->Render;
   for (auto &frame : Frames) {
      const auto effect = (extFeedbackFX *)frame.Capture.FeedbackStep->Effect;
      auto &state = effect->State;
      const auto step = frame.Capture.SourceStep;
      auto &source = frame.Converted.Data ? frame.Converted : step->Result;
      const auto surface = step->Surface;
      const bool continued = feedback_frame_transfer(*effect, source.Width, source.Height, source.Format,
         source.Scale, frame.Linear) != feedback_transfer::SEED;
      const bool swap_storage = (not frame.Data) and (not step->CacheEntry) and (step->Consumers IS 1) and
         ((step != render.Plan.Final) or (not render.ClientVector)) and surface and (surface->Bytes IS frame.Bytes) and
         (source.Stride IS frame.Stride) and (source.Data IS surface->Data.get());

      if (frame.Data) {
         Filter->FeedbackBytes = Filter->FeedbackBytes - state.Bytes + frame.Bytes;
         Filter->SurfaceBytes = Filter->SurfaceBytes - state.Bytes + frame.Bytes;
         state.Data = std::move(frame.Data);
         state.Bytes = frame.Bytes;
      }

      if (swap_storage) {
         state.Data.swap(surface->Data);
         source.Data = surface->Data.get();
         if (auto bitmap = surface->BitmapID ? (objBitmap *)GetObjectPtr(surface->BitmapID) : nullptr; bitmap) {
            bitmap->Data = surface->Data.get();
            bitmap->CreatorMeta = bitmap->Data;
         }
      }
      else if (source.Stride IS frame.Stride) std::memcpy(state.Data.get(), source.Data, frame.Bytes);
      else {
         const auto row_bytes = size_t(frame.Stride);
         for (int y = 0; y < source.Height; ++y) {
            std::memcpy(state.Data.get() + size_t(y) * row_bytes, source.row(y), row_bytes);
         }
      }

      state.Width         = source.Width;
      state.Height        = source.Height;
      state.Stride        = frame.Stride;
      state.OriginX       = source.OriginX;
      state.OriginY       = source.OriginY;
      state.FilterOriginX = frame.FilterOriginX;
      state.FilterOriginY = frame.FilterOriginY;
      state.Format        = source.Format;
      state.Encoding      = source.Encoding;
      state.Alpha         = source.Alpha;
      state.NormalMap     = source.NormalMap;
      state.Scale         = source.Scale;
      state.Linear        = frame.Linear;
      ++effect->StateRevision;

      const auto count = continued ? effect->FrameCount.load(std::memory_order_relaxed) : 0;
      if (count < std::numeric_limits<int64_t>::max()) {
         effect->FrameCount.store(count + 1, std::memory_order_relaxed);
      }
   }
}

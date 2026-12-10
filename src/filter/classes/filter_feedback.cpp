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

FeedbackFX is a Kōtuku extension that requires a @VectorScene.Compliance of `NONE`.  SVG documents can use the
effect with the `xvg:feFeedback` element.  Refer to the @SVG class for its attributes.

-END-

*********************************************************************************************************************/

#include <atomic>
#include "../filter_feedback.h"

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
// Copies the Input into the target, which is already transparent or zero.  Non-finite numerical samples, such as the
// clip value outside a producer's subregion, are written as zero so that they cannot spread through a feedback loop.

static ERR seed_feedback_frame(extFeedbackFX *Self, const filter_step &Step,
   const filter_feedback::target_view &Target, int OriginX, int OriginY)
{
   filter_surface_view input;
   auto error = get_source_view(Self, input, filter_input_role::INPUT);
   if (error IS ERR::Continue) return ERR::Okay;
   if (error != ERR::Okay) return error;
   if (input.Format != Step.Format) return ERR::NoSupport;

   if (input.Format IS filter_surface_format::RGBA8) {
      filter_surface_view source;
      if (auto error = working_input(Self, input, CS::SRGB, filter_alpha::STRAIGHT, source); error != ERR::Okay) {
         return error;
      }
      input = source;
   }

   Self->OutputNormalMap = input.NormalMap;

   const auto pixel_bytes = filter_pixel_bytes(input.Format);
   const int64_t dx = int64_t(input.OriginX) - OriginX, dy = int64_t(input.OriginY) - OriginY;
   const int64_t left = std::max<int64_t>(input.Valid.left + dx, 0);
   const int64_t top = std::max<int64_t>(input.Valid.top + dy, 0);
   const int64_t right = std::min<int64_t>(input.Valid.right + dx, Target.Width);
   const int64_t bottom = std::min<int64_t>(input.Valid.bottom + dy, Target.Height);
   if ((left >= right) or (top >= bottom)) return ERR::Okay;

   const size_t row_bytes = size_t(right - left) * pixel_bytes;
   for (int64_t y = top; y < bottom; y++) {
      const auto source = input.row(int(y - dy)) + size_t(left - dx) * pixel_bytes;
      const auto target = Target.row(int(y)) + size_t(left) * pixel_bytes;
      if (input.Format IS filter_surface_format::RGBA8) std::memcpy(target, source, row_bytes);
      else {
         const auto samples = (const float *)source;
         const auto output = (float *)target;
         for (size_t i = 0; i < row_bytes / sizeof(float); i++) {
            output[i] = std::isfinite(samples[i]) ? samples[i] : 0.0f;
         }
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
      if (auto error = get_numeric_target(Self, layout, data); error != ERR::Okay) return error;
      target = { { (uint8_t *)data, size_t(layout.Height) * size_t(layout.Stride) }, layout.Width, layout.Height,
         layout.Stride };
   }

   const auto &state = Self->State;
   const int origin_x = render.VectorClip.left, origin_y = render.VectorClip.top;
   const auto transfer = feedback_frame_transfer(*Self, target.Width, target.Height, step->Format,
      render.Scale, feedback_linear(render));
   if (transfer IS feedback_transfer::SEED) return seed_feedback_frame(Self, *step, target, origin_x, origin_y);
   if (transfer IS feedback_transfer::RESAMPLE) {
      Self->OutputNormalMap = state.NormalMap;
      return filter_feedback::resample(state, target, options) ? ERR::Okay : ERR::InvalidState;
   }

   int64_t offset_x = int64_t(state.OriginX) - origin_x;
   int64_t offset_y = int64_t(state.OriginY) - origin_y;
   if (Self->CoordinateSpace IS FBC::LOCAL) {
      offset_x += int64_t(feedback_filter_origin(render.FilterClip.left)) - state.FilterOriginX;
      offset_y += int64_t(feedback_filter_origin(render.FilterClip.top)) - state.FilterOriginY;
   }

   const auto right = offset_x + state.Width, bottom = offset_y + state.Height;
   if ((right <= 0) or (bottom <= 0) or (offset_x >= target.Width) or (offset_y >= target.Height)) {
      return seed_feedback_frame(Self, *step, target, origin_x, origin_y);
   }
   if ((offset_x > 0) or (offset_y > 0) or (right < target.Width) or (bottom < target.Height)) {
      if (auto error = seed_feedback_frame(Self, *step, target, origin_x, origin_y); error != ERR::Okay) return error;
   }

   Self->OutputNormalMap = state.NormalMap;
   return filter_feedback::copy_overlap(state, target, offset_x, offset_y, options) ? ERR::Okay : ERR::InvalidState;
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
same format as the FeedbackFX and use the same @FilterEffect.ResolutionScale, otherwise the filter fails to draw with
`ERR::NoSupport`.  A final effect can only be retained at a ResolutionScale of `1.0`.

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
source.  `IMAGE` retains an RGBA8 image.  `SCALAR` and `VECTOR` retain `SCALAR_F32` and `VECTOR_F32` surfaces,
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
   { "FeedbackSource",  FDF_VIRTUAL|FDF_OBJECT|FDF_RW|FDF_PURE, FEEDBACKFX_GET_FeedbackSource,
      FEEDBACKFX_SET_FeedbackSource, CLASSID::FILTEREFFECT },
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
      .InputFormat = native,
      .InputRegion = false,
      .PrimaryOptional = true,
      .PrimaryNativeOnly = true,
      .NumericClipValue = 0.0f,
      .Cacheable = false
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
      const auto &source = capture.SourceStep->Result;
      if ((not source.Data) or (source.Format != capture.FeedbackStep->Format) or (source.Width <= 0) or
          (source.Height <= 0)) {
         log.warning("%s #%d has no result from effect #%d to retain.", effect->className(), effect->UID,
            capture.SourceStep->Effect->UID);
         return ERR::NoData;
      }

      auto &frame = Frames.emplace_back();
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

      step_render_frame active_frame(render, capture.FeedbackStep);
      if (active_frame.Error != ERR::Okay) return active_frame.Error;

      frame.FilterOriginX = feedback_filter_origin(render.FilterClip.left);
      frame.FilterOriginY = feedback_filter_origin(render.FilterClip.top);
      frame.Linear = feedback_linear(render);
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Applies the prepared replacements after delivery succeeds.  A frame that keeps its size is overwritten in place.

void commit_feedbackfx_captures(extVectorFilter *Filter, std::span<filter_feedback_frame> Frames)
{
   for (auto &frame : Frames) {
      const auto effect = (extFeedbackFX *)frame.Capture.FeedbackStep->Effect;
      auto &state = effect->State;
      const auto &source = frame.Capture.SourceStep->Result;
      const bool continued = feedback_frame_transfer(*effect, source.Width, source.Height, source.Format,
         source.Scale, frame.Linear) != feedback_transfer::SEED;

      if (frame.Data) {
         Filter->FeedbackBytes = Filter->FeedbackBytes - state.Bytes + frame.Bytes;
         Filter->SurfaceBytes = Filter->SurfaceBytes - state.Bytes + frame.Bytes;
         state.Data = std::move(frame.Data);
         state.Bytes = frame.Bytes;
      }

      const auto row_bytes = size_t(frame.Stride);
      for (int y = 0; y < source.Height; y++) {
         std::memcpy(state.Data.get() + size_t(y) * row_bytes, source.row(y), row_bytes);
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

      const auto count = continued ? effect->FrameCount.load(std::memory_order_relaxed) : 0;
      if (count < std::numeric_limits<int64_t>::max()) {
         effect->FrameCount.store(count + 1, std::memory_order_relaxed);
      }
   }
}

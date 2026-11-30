// Reading effect inputs, standard sources and parameter samplers.  Part of the filter.cpp unity build.

//********************************************************************************************************************
// Resolves an input binding to a surface view.  References return the producer's result, and standard sources are
// populated lazily and shared by their readers until their last planned use.  Returns ERR::Continue for an unset
// optional input.

static ERR read_filter_input(extFilterEffect *Effect, const filter_input &Input, filter_surface_view &Output)
{
   kt::Log log(__FUNCTION__);
   Output = {};
   auto filter = Effect->Filter;
   auto &render = *filter->Render;
   kt::SwitchContext ctx(filter);
   const auto &input = Input;

   log.msg(VLF::BRANCH|VLF::DETAIL, "%s #%d <- ID: #%u, Type: %d", Effect->className(), Effect->UID,
      input.Producer ? input.Producer->Effect->UID : 0, int(input.Source));

   if (not active_filter_step(Effect)) return ERR::InvalidState;

   if (input.Source IS VSF::REFERENCE) {
      if (not input.Producer->Result.Data) {
         return filter_input_error(Effect, input.Role, input.Slot, ERR::NoData, "producer has no result in this draw",
            input.Producer->Effect->UID);
      }
      Output = input.Producer->Result;
      return ERR::Okay;
   }

   if (input.Source IS VSF::NONE) return ERR::Continue;

   if (input.Source IS VSF::GRAPHIC) {
      auto error = get_source_graphic(filter, Output);
      if (error != ERR::Okay) return error;
      if (not active_filter_step(Effect)) return ERR::InvalidState;
      return ERR::Okay;
   }

   auto &source = render.Plan.standard_source(input.Source);
   if (not source.View.Bitmap) {
      objBitmap *bmp;
      if (auto error = acquire_filter_bitmap(filter, source.Surface, bmp); error != ERR::Okay) return error;
      if (not active_filter_step(Effect)) return ERR::InvalidState;

      if (input.Source IS VSF::ALPHA) {
         filter_surface_view graphic;

         if (auto error = get_source_graphic(filter, graphic); error != ERR::Okay) return error;
         if (not active_filter_step(Effect)) return ERR::InvalidState;

         for (int y = graphic.Valid.top; y < graphic.Valid.bottom; y++) {
            const auto src = (const uint32_t *)graphic.row(y);
            const auto dest = (uint32_t *)(bmp->Data + std::ptrdiff_t(y) * bmp->LineWidth);
            for (int x = graphic.Valid.left; x < graphic.Valid.right; x++) dest[x] = src[x] & 0xff000000;
         }

         consume_filter_source(filter, render.Plan.standard_source(VSF::GRAPHIC));
      }
      else {
         auto background = render.BkgdBitmap;
         if (background and ((background->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL)) {
            const auto &clip = render.VectorClip;
            auto save_data = background->offset(render.BkgdOriginX, render.BkgdOriginY);
            auto restore_data = kt::Defer([&]() { background->Data = save_data; });
            const int left = clip.left - render.BkgdOriginX;
            const int top = clip.top - render.BkgdOriginY;

            if (input.Source IS VSF::BKGD) {
               if (auto error = copy_filter_bitmap(background, bmp, BAF::NIL, left, top,
                   clip.width(), clip.height(), 0, 0); error != ERR::Okay) return error;
               if (background->ColourSpace IS CS::LINEAR_RGB) {
                  bmp->ColourSpace = CS::LINEAR_RGB;
                  if (auto error = bmp->convertToRGB(); error != ERR::Okay) return error;
               }
            }
            else {
               const int x0 = std::max(left, background->Clip.Left);
               const int x1 = std::min(left + clip.width(), background->Clip.Right);
               const int y0 = std::max(top, background->Clip.Top);
               const int y1 = std::min(top + clip.height(), background->Clip.Bottom);
               for (int y = y0; y < y1; y++) {
                  const auto src = (const uint32_t *)(background->Data + std::ptrdiff_t(y) * background->LineWidth);
                  const auto dest = (uint32_t *)(bmp->Data + std::ptrdiff_t(y - top) * bmp->LineWidth);
                  for (int x = x0; x < x1; x++) dest[x - left] = src[x] & 0xff000000;
               }
            }
         }
      }

      source.View = filter_view(render, bmp);
   }

   Output = source.View;
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns the view for the active effect's Input, Mix or SourceList[Slot] binding using its validated format.

static ERR get_source_view(extFilterEffect *Effect, filter_surface_view &Output, filter_input_role Role, size_t Slot)
{
   Output = {};
   const auto step = active_filter_step(Effect);
   const size_t index = (Role IS filter_input_role::MIX) ? 1 : Slot;

   if ((not step) or (Role IS filter_input_role::NAMED) or (index >= step->Inputs.size()) or
       (step->Inputs[index].Role != Role)) return ERR::InvalidState;

   return read_filter_input(Effect, step->Inputs[index], Output);
}

//********************************************************************************************************************
// As for get_source_view(), returning the bitmap alone.

static ERR get_source_bitmap(extFilterEffect *Effect, const objBitmap **Bitmap, filter_input_role Role, size_t Slot)
{
   filter_surface_view source;
   auto error = get_source_view(Effect, source, Role, Slot);
   *Bitmap = (error IS ERR::Okay) ? source.Bitmap : nullptr;
   if ((error IS ERR::Okay) and (not *Bitmap)) return ERR::NoSupport;
   return error;
}

//********************************************************************************************************************
// Returns the planned binding for a named input of the active effect.  Named inputs occupy the end of the step's
// input span, in declaration order.

static const filter_input * planned_named_input(const extFilterEffect *Effect, std::string_view Name)
{
   const auto step = active_filter_step(Effect);
   if ((not step) or (not Effect->FilterExtension)) return nullptr;

   const auto named = Effect->FilterExtension->Inputs;
   const auto inputs = step->Inputs.last(named.size());
   for (size_t i = 0; i < named.size(); i++) {
      if (Name IS named[i].Name) return &inputs[i];
   }

   return nullptr;
}

//********************************************************************************************************************
// Prepares a map view for a named map input of the active effect.  An unset input yields a view that returns the
// contract's fallback value.

static ERR get_filter_map(extFilterEffect *Effect, std::string_view Name, filter_map_view &Output)
{
   Output = {};
   const auto input = planned_named_input(Effect, Name);
   if (not input) return ERR::InvalidState;

   if ((input->Contract.Kind IS filter_input_kind::IMAGE) or (input->Contract.Kind IS filter_input_kind::ANY)) {
      return ERR::NoSupport;
   }

   Output.Contract = input->Contract;
   if (input->Source IS VSF::NONE) return ERR::Okay;
   return read_filter_input(Effect, *input, Output.Source);
}

//********************************************************************************************************************
// UnitReference is the primitive-space length used by the effect to resolve its corresponding constant Unit field.

static void param_range_bounds(const extFilterEffect *Effect, uint16_t ParamID, double Constant,
   double &OutMin, double &OutMax, double UnitReference)
{
   OutMin = OutMax = Constant;
   if (const auto binding = active_filter_param(Effect, ParamID)) {
      const auto min = filter_length(binding->Min, UnitReference, Constant);
      const auto max = filter_length(binding->Max, UnitReference, Constant);
      OutMin = std::min({ Constant, min, max });
      OutMax = std::max({ Constant, min, max });
   }
}

//********************************************************************************************************************

static ERR prepare_param_sampler(extFilterEffect *Effect, uint16_t ParamID, double Constant,
   filter_param_sampler &Output, double UnitReference)
{
   Output.Constant = Constant;
   Output.Bound = false;
   const auto step = active_filter_step(Effect);

   if (not step) return ERR::InvalidState;

   const auto input = std::ranges::find_if(step->Inputs, [&](const filter_input &Input) {
      return (Input.Role IS filter_input_role::PARAMETER) and (Input.Slot IS ParamID);
   });

   if (input IS step->Inputs.end()) return ERR::Okay;

   const auto binding = active_filter_param(Effect, ParamID);
   if (not binding) return ERR::InvalidState;

   Output.Min = filter_length(binding->Min, UnitReference, Constant);
   Output.Max = filter_length(binding->Max, UnitReference, Constant);
   if ((not std::isfinite(Output.Min)) or (not std::isfinite(Output.Max))) return ERR::OutOfRange;

   Output.Map.Contract = input->Contract;
   if (auto error = read_filter_input(Effect, *input, Output.Map.Source); error != ERR::Okay) return error;

   const auto &render = *Effect->Filter->Render;
   const auto &source = Output.Map.Source;
   auto local_edge = [](double Coordinate, int Origin) {
      constexpr double limit = 0x1p53; // Beyond the range of coordinates accepted by point sampling.
      return int64_t(std::clamp(std::trunc(Coordinate) - Origin, -limit, limit));
   };
   TClipRectangle<int64_t> address = {
      local_edge(render.FilterClip.left, source.OriginX), local_edge(render.FilterClip.top, source.OriginY),
      local_edge(render.FilterClip.right, source.OriginX), local_edge(render.FilterClip.bottom, source.OriginY)
   };
   Output.Map.ProducerRegion = nullptr;
   if (const auto producer = input->Producer) {
      const auto &transform = render.Transform;
      address = filter_producer_region(transform, producer->Subregion, address);
      if (((transform.sx != 0) and (transform.shx != 0)) or ((transform.sy != 0) and (transform.shy != 0))) {
         Output.Map.ProducerRegion = &producer->Subregion;
         Output.Map.ToProducer = &render.Inverse;
      }
   }
   Output.Map.ParameterBounds = address;

   Output.prepare_lut();
   Output.Bound = true;
   return ERR::Okay;
}

//********************************************************************************************************************
// Reads a named image input.  For inputs that permit unit-channel conversion, finite scalar values are grey and
// vectors use R/G.  Values clamp to [0,1] and round to 8 bits.  Invalid pixels remain transparent.

static ERR get_named_filter_bitmap(extFilterEffect *Effect, std::string_view Name,
   filter_surface_view &Output)
{
   Output = {};
   const auto input = planned_named_input(Effect, Name);
   if (not input) return ERR::InvalidState;
   if (input->Contract.Kind != filter_input_kind::IMAGE) return ERR::NoSupport;

   filter_surface_view source;

   if (auto error = read_filter_input(Effect, *input, source); error != ERR::Okay) return error;

   if (source.Bitmap) {
      Output = source;
      return ERR::Okay;
   }

   if (input->Contract.BitmapConversion != filter_bitmap_conversion::UNIT_CHANNELS) return ERR::NoSupport;

   auto filter = Effect->Filter;
   objBitmap *bitmap;
   if (auto error = get_filter_bitmap(filter, filter->Render->WorkingSurfaces, bitmap); error != ERR::Okay) {
      return error;
   }

   if (not active_filter_step(Effect)) return ERR::InvalidState;

   const auto &format = *bitmap->ColourFormat;
   const bool scalar = source.Format IS filter_surface_format::SCALAR_F32;
   const auto to_byte = [](float Value) { return uint8_t(std::lround(255.0 * std::clamp(Value, 0.0f, 1.0f))); };
   for (int y = source.Valid.top; y < source.Valid.bottom; y++) {
      auto dest = bitmap->Data + std::ptrdiff_t(y) * bitmap->LineWidth;
      for (int x = source.Valid.left; x < source.Valid.right; x++) {
         filter_map_value value;
         if (not read_numeric_sample(source, x, y, value)) continue;
         auto pixel = dest + std::ptrdiff_t(x) * 4;
         const auto red = to_byte(value[0]);
         pixel[format.RedPos >> 3] = red;
         pixel[format.GreenPos >> 3] = scalar ? red : to_byte(value[1]);
         pixel[format.BluePos >> 3] = scalar ? red : 0;
         pixel[format.AlphaPos >> 3] = 255;
      }
   }

   Output = filter_view(*filter->Render, bitmap);
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns the input in the requested encoding and alpha representation, copying it to a working surface only when
// a conversion is needed.  Decode before premultiplying.  The filter bank uses a common RGBA8 layout, so a working
// copy preserves the source bytes exactly before the bitmap conversion routines perform their usual rounding.

static ERR working_input(extFilterEffect *Effect, const filter_surface_view &Source, CS Encoding, filter_alpha Alpha,
   filter_surface_view &Output)
{
   if (not active_filter_step(Effect)) return ERR::InvalidState;
   if ((Source.Alpha IS Alpha) and (Source.Encoding IS Encoding)) {
      Output = Source;
      return ERR::Okay;
   }

   auto filter = Effect->Filter;
   objBitmap *work;
   if (auto error = get_filter_bitmap(filter, filter->Render->WorkingSurfaces, work); error != ERR::Okay) return error;
   if (not active_filter_step(Effect)) return ERR::InvalidState;

   const auto &valid = Source.Valid;
   for (int y = valid.top; y < valid.bottom; y++) {
      constexpr int pixel_size = 4;
      const auto start = valid.left * pixel_size;
      copymem(Source.row(y) + start, work->Data + std::ptrdiff_t(y) * work->LineWidth + start,
         size_t(valid.width()) * pixel_size);
   }

   work->ColourSpace = Source.Encoding;
   if (Source.Alpha IS filter_alpha::PREMULTIPLIED) {
      work->Flags |= BMF::PREMUL;
      if (auto error = work->demultiply(); error != ERR::Okay) return error;
   }

   if (Source.Encoding != Encoding) {
      auto error = (Encoding IS CS::LINEAR_RGB) ? work->convertToLinear() : work->convertToRGB();
      if (error != ERR::Okay) return error;
   }

   if (Alpha IS filter_alpha::PREMULTIPLIED) {
      if (auto error = work->premultiply(); error != ERR::Okay) return error;
   }
   Output = filter_view(*filter->Render, work);
   return ERR::Okay;
}

static ERR premultiplied_input(extFilterEffect *Effect, const filter_surface_view &Source, CS Encoding,
   filter_surface_view &Output)
{
   return working_input(Effect, Source, Encoding, filter_alpha::PREMULTIPLIED, Output);
}

//********************************************************************************************************************
// Suppress only this pipeline in the private scene that is drawing its raw input.  A request from any other
// scene will still detect an active instance, including indirect recursion through another filter.

static ERR draw_filter_capture(const extVectorFilter *Suppressed, extVectorScene *Scene, extVector *Root,
   objBitmap *Bitmap, int X, int Y, height_target *HeightTarget)
{
   filter_capture capture { Suppressed, Root, ERR::Okay, HeightTarget };
   auto saved_capture = std::exchange(Scene->FilterCapture, &capture);
   auto saved_bitmap = std::exchange(Scene->Bitmap, Bitmap);
   auto saved_x = std::exchange(Scene->RenderOriginX, X);
   auto saved_y = std::exchange(Scene->RenderOriginY, Y);
   auto restore = kt::Defer([&]() {
      Scene->RenderOriginX = saved_x;
      Scene->RenderOriginY = saved_y;
      Scene->Bitmap = saved_bitmap;
      Scene->FilterCapture = saved_capture;
   });

   if (auto error = acDraw(Scene); error != ERR::Okay) return error;
   return capture.Error;
}

//********************************************************************************************************************
// Render the client once per draw for SourceGraphic and SourceAlpha.  A failed capture is never published.

static ERR get_source_graphic(extVectorFilter *Self, filter_surface_view &Output)
{
   auto &render = *Self->Render;
   auto &source = render.Plan.standard_source(VSF::GRAPHIC);

   if (source.View.Bitmap) {
      Output = source.View;
      return ERR::Okay;
   }

   kt::SwitchContext ctx(Self);
   objBitmap *sg;
   if (auto error = acquire_filter_bitmap(Self, source.Surface, sg, "source_graphic"); error != ERR::Okay) {
      return error;
   }

   if ((Self->GraphRevision != render.Revision) or Self->collecting()) return ERR::InvalidState;

   const auto scene = render.ClientViewport->Scene;
   if (not Self->SourceScene) {
      auto source_scene = extVectorScene::create::local(fl::PageWidth(scene->PageWidth),
         fl::PageHeight(scene->PageHeight));

      if (not source_scene) return ERR::CreateObject;

      if (not extVectorViewport::create::global(fl::Owner(source_scene->UID))) {
         FreeResource(source_scene);
         return ERR::CreateObject;
      }

      Self->SourceScene = source_scene;
   }
   else if ((scene->PageWidth != Self->SourceScene->PageWidth) or
            (scene->PageHeight != Self->SourceScene->PageHeight)) {
      if (auto error = acResize(Self->SourceScene, scene->PageWidth, scene->PageHeight, 0); error != ERR::Okay) {
         return error;
      }
      mark_dirty(Self->SourceScene->Viewport, RC::DIRTY);
   }

   // The source is sRGB encoded.  It inherits the destination's blending preference and the client's resolved
   // colour space, independently of the colour space requested for filter arithmetic.

   auto preference = render.BkgdBitmap ? render.BkgdBitmap->BlendMode : BLM::AUTO;
   if ((preference IS BLM::LINEAR) or (preference IS BLM::NONE)) preference = BLM::AUTO;
   sg->BlendMode = preference;

   auto viewport = (extVectorViewport *)Self->SourceScene->Viewport;
   auto client = render.ClientVector;
   SharedObjectAccess access(client);
   if (not access.granted()) return access.error;
   auto saved_colour = std::exchange(viewport->ColourSpace, render.ClientColourSpace);
   auto restore_colour = kt::Defer([&]() { viewport->ColourSpace = saved_colour; });

   auto error = draw_filter_capture(Self, Self->SourceScene, client, sg, render.VectorClip.left, render.VectorClip.top);
   if (error != ERR::Okay) return error;
   if ((Self->GraphRevision != render.Revision) or Self->collecting() or client->collecting()) {
      return ERR::InvalidState;
   }

   Output = source.View = filter_view(render, sg);
   return ERR::Okay;
}

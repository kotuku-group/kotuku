// Reading effect inputs, standard sources and parameter samplers.

static ERR get_source_graphic(extVectorFilter *, filter_surface_view &);

//********************************************************************************************************************
// Returns a standard source, populating it on first use.  The caller must re-check its own state afterwards, because
// capturing SourceGraphic can run client code.

static ERR read_standard_source(extVectorFilter *Self, VSF Type, filter_surface_view &Output)
{
   if (Type IS VSF::GRAPHIC) return get_source_graphic(Self, Output);

   auto &render = *Self->Render;
   auto &source = render.Plan.standard_source(Type);
   if (not source.View.Bitmap) {
      objBitmap *bmp;
      if (auto error = acquire_filter_bitmap(Self, source.Surface, bmp); error != ERR::Okay) return error;

      if (Type IS VSF::ALPHA) {
         filter_surface_view graphic;

         if (auto error = get_source_graphic(Self, graphic); error != ERR::Okay) return error;
         if ((Self->GraphRevision != render.Revision) or Self->collecting()) return ERR::InvalidState;

         for (int y = graphic.Valid.top; y < graphic.Valid.bottom; y++) {
            const auto src = (const uint32_t *)graphic.row(y);
            const auto dest = (uint32_t *)(bmp->Data + std::ptrdiff_t(y) * bmp->LineWidth);
            for (int x = graphic.Valid.left; x < graphic.Valid.right; x++) dest[x] = src[x] & 0xff000000;
         }

         consume_filter_source(Self, render.Plan.standard_source(VSF::GRAPHIC));
      }
      else {
         auto background = render.BkgdBitmap;
         if (background and ((background->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL)) {
            const auto &clip = render.VectorClip;
            auto save_data = background->offset(render.BkgdOriginX, render.BkgdOriginY);
            auto restore_data = kt::Defer([&]() { background->Data = save_data; });
            const int left = clip.left - render.BkgdOriginX;
            const int top = clip.top - render.BkgdOriginY;

            if (Type IS VSF::BKGD) {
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
// Returns the content digest of a standard source for step cache keys, populating the source if necessary.  The
// digest is computed once per draw and shared by every consumer.  Fails with ERR::InvalidState if the filter graph
// changes while the source is captured.

ERR standard_source_digest(extVectorFilter *Self, VSF Type, filter_cache_key &Digest)
{
   auto &render = *Self->Render;
   auto &source = render.Plan.standard_source(Type);
   if (not source.Digest.valid()) {
      filter_surface_view view;
      if (auto error = read_standard_source(Self, Type, view); error != ERR::Okay) return error;
      if ((Self->GraphRevision != render.Revision) or Self->collecting()) return ERR::InvalidState;
      source.Digest = hash_filter_surface_view(view);
   }

   Digest = source.Digest;
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolves an input binding to a surface view.  References return the producer's result, and standard sources are
// populated lazily and shared by their readers until their last planned use.  Returns ERR::Continue for an unset
// optional input.

ERR read_filter_input(extFilterEffect *Effect, const filter_input &Input, filter_surface_view &Output)
{
   kt::Log log(__FUNCTION__);
   Output = {};
   auto filter = Effect->Filter;
   kt::SwitchContext ctx(filter);

   log.msg(VLF::BRANCH|VLF::DETAIL, "%s #%d <- ID: #%u, Type: %d", Effect->className(), Effect->UID,
      Input.Producer ? Input.Producer->Effect->UID : 0, int(Input.Source));

   if (not active_filter_step(Effect)) return ERR::InvalidState;

   if (Input.Source IS VSF::REFERENCE) {
      if (not Input.Producer->Result.Data) {
         return filter_input_error(Effect, Input.Role, Input.Slot, ERR::NoData, "producer has no result in this draw",
            Input.Producer->Effect->UID);
      }
      Output = Input.Producer->Result;
      return ERR::Okay;
   }

   if (Input.Source IS VSF::NONE) return ERR::Continue;

   if (auto error = read_standard_source(filter, Input.Source, Output); error != ERR::Okay) return error;
   if (not active_filter_step(Effect)) return ERR::InvalidState;
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns the view for the active effect's Input, Mix or SourceList[Slot] binding using its validated format.

ERR get_source_view(extFilterEffect *Effect, filter_surface_view &Output, filter_input_role Role, size_t Slot)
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

ERR get_source_bitmap(extFilterEffect *Effect, const objBitmap **Bitmap, filter_input_role Role, size_t Slot)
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

const filter_input * planned_named_input(const extFilterEffect *Effect, std::string_view Name)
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

ERR get_filter_map(extFilterEffect *Effect, std::string_view Name, filter_map_view &Output)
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

void param_range_bounds(const extFilterEffect *Effect, uint16_t ParamID, double Constant,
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

// Resolve percentage and unscaled endpoints independently when the primitive uses bounding box units.

ERR prepare_param_sampler(extFilterEffect *Effect, uint16_t ParamID, double Constant,
   filter_param_sampler &Output, double UnitReference, double UnitScale)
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

   const auto endpoint = [&](const Unit &Value) {
      if (not Value.defined()) return Constant;
      return Value.Value * (Value.scaled() ? UnitReference : UnitScale);
   };
   Output.Min = endpoint(binding->Min);
   Output.Max = endpoint(binding->Max);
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
// Reads a named image input.  Image inputs are always satisfied by an RGBA8 producer, so NoSupport is returned if
// the planned input does not resolve to a bitmap.

ERR get_named_filter_bitmap(extFilterEffect *Effect, std::string_view Name,
   filter_surface_view &Output)
{
   Output = {};
   const auto input = planned_named_input(Effect, Name);
   if (not input) return ERR::InvalidState;
   if (input->Contract.Kind != filter_input_kind::IMAGE) return ERR::NoSupport;

   filter_surface_view source;
   if (auto error = read_filter_input(Effect, *input, source); error != ERR::Okay) return error;
   if (not source.Bitmap) return ERR::NoSupport;

   Output = source;
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns the input in the requested encoding and alpha representation, copying it to a working surface only when
// a conversion is needed.  Decode before premultiplying.  The filter bank uses a common RGBA8 layout, so a working
// copy preserves the source bytes exactly before the bitmap conversion routines perform their usual rounding.

ERR working_input(extFilterEffect *Effect, const filter_surface_view &Source, CS Encoding, filter_alpha Alpha,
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

ERR premultiplied_input(extFilterEffect *Effect, const filter_surface_view &Source, CS Encoding,
   filter_surface_view &Output)
{
   return working_input(Effect, Source, Encoding, filter_alpha::PREMULTIPLIED, Output);
}

//********************************************************************************************************************
// Suppress only this pipeline in the private scene that is drawing its raw input.  A request from any other
// scene will still detect an active instance, including indirect recursion through another filter.

ERR draw_filter_capture(const extVectorFilter *Suppressed, extVectorScene *Scene, extVector *Root,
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
// Copies the off-scene source bitmap into a SourceGraphic surface as straight sRGB.  Source pixels map one-to-one
// to scene pixels.  Pixels outside the source's clipping region or bitmap bounds remain transparent.  A 32-bit
// source without an alpha channel is opaque.

static void copy_offscene_source(const filter_render_context &Render, objBitmap *Bitmap)
{
   const auto source = Render.SourceBitmap;
   if (not source) return;

   const auto &clip = Render.VectorClip;
   const int x0 = std::max({ clip.left, source->Clip.Left, 0 });
   const int y0 = std::max({ clip.top, source->Clip.Top, 0 });
   const int x1 = std::min({ clip.right, source->Clip.Right, source->Width });
   const int y1 = std::min({ clip.bottom, source->Clip.Bottom, source->Height });
   if ((x0 >= x1) or (y0 >= y1)) return;

   const auto &sf = *source->ColourFormat;
   const auto &df = *Bitmap->ColourFormat;
   const int sr = sf.RedPos >> 3, sg = sf.GreenPos >> 3, sb = sf.BluePos >> 3, sa = sf.AlphaPos >> 3;
   const int dr = df.RedPos >> 3, dg = df.GreenPos >> 3, db = df.BluePos >> 3, da = df.AlphaPos >> 3;
   const bool has_alpha = (source->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL;
   const bool premul = has_alpha and ((source->Flags & BMF::PREMUL) != BMF::NIL);
   const bool linear = source->ColourSpace IS CS::LINEAR_RGB;

   for (int y = y0; y < y1; y++) {
      auto src = source->Data + std::ptrdiff_t(y) * source->LineWidth + std::ptrdiff_t(x0) * 4;
      auto dest = Bitmap->Data + std::ptrdiff_t(y - clip.top) * Bitmap->LineWidth +
         std::ptrdiff_t(x0 - clip.left) * 4;
      for (int x = x0; x < x1; x++, src += 4, dest += 4) {
         const int alpha = has_alpha ? src[sa] : 255;
         if (not alpha) {
            ((uint32_t *)dest)[0] = 0;
            continue;
         }

         int red = src[sr], green = src[sg], blue = src[sb];
         if (premul and (alpha < 255)) {
            red = filter_unpremultiply(red, alpha);
            green = filter_unpremultiply(green, alpha);
            blue = filter_unpremultiply(blue, alpha);
         }

         if (linear) {
            red = glLinearRGB.invert(red);
            green = glLinearRGB.invert(green);
            blue = glLinearRGB.invert(blue);
         }

         dest[dr] = uint8_t(red);
         dest[dg] = uint8_t(green);
         dest[db] = uint8_t(blue);
         dest[da] = uint8_t(alpha);
      }
   }
}

//********************************************************************************************************************
// Render the client once per draw for SourceGraphic and SourceAlpha.  A failed capture is never published.  An
// off-scene draw copies its source bitmap instead.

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

   if (not render.ClientVector) {
      copy_offscene_source(render, sg);
      Output = source.View = filter_view(render, sg);
      return ERR::Okay;
   }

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

   auto error = draw_filter_capture(Self, Self->SourceScene, client, sg,
      render.VectorClip.left + render.OutputOffsetX, render.VectorClip.top + render.OutputOffsetY);
   if (error != ERR::Okay) return error;
   if ((Self->GraphRevision != render.Revision) or Self->collecting() or client->collecting()) {
      return ERR::InvalidState;
   }

   Output = source.View = filter_view(render, sg);
   return ERR::Okay;
}

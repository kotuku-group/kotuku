// Reading effect inputs, standard sources and parameter samplers.

#include "filter_resample.h"

static ERR get_source_graphic(extVectorFilter *, filter_surface_view &);

//********************************************************************************************************************
// Read the active premultiplied layer before this filter is composited.  Pixels outside it stay transparent.

static ERR read_hdr_backdrop(extVectorFilter *Self, VSF Type, filter_standard_source &Source)
{
   using filter_resample::detail::colour_byte;
   using filter_resample::detail::colour_word;
   const auto &render = *Self->Render;
   const auto &clip = render.VectorClip;
   const auto &layer = *render.HDRBackdrop;
   const bool hdr = Self->Precision IS VFP::HDR;
   objBitmap *bitmap = nullptr;

   if (hdr) {
      auto error = acquire_float_target(Self, filter_surface_format::RGBA_F32, Source.Surface, Source.View);
      if (error != ERR::Okay) return error;
      std::memset(Source.Surface->Data.get(), 0, Source.Surface->Bytes);
   }
   else {
      if (auto error = acquire_filter_bitmap(Self, Source.Surface, bitmap); error != ERR::Okay) return error;
      Source.View = filter_view(render, bitmap);
   }

   const int left = std::max(clip.left, layer.Clip.x1);
   const int right = std::min(clip.right, layer.Clip.x2 + 1);
   for (int y = std::max(clip.top, layer.Clip.y1); y < std::min(clip.bottom, layer.Clip.y2 + 1); ++y) {
      auto row = Source.Surface->Data.get() + std::ptrdiff_t(y - clip.top) * Source.View.Stride;
      for (int x = left; x < right; ++x) {
         const auto src = layer.at(x, y);
         if (src[3] <= 0) continue;
         const int offset = (x - clip.left) * 4;

         if (hdr) {
            auto dst = (float *)row + offset;
            if (Type IS VSF::BKGD) {
               for (int c = 0; c < 3; ++c) dst[c] = finite_hdr(src[c] / src[3]);
            }
            dst[3] = src[3];
         }
         else {
            const auto &format = *bitmap->ColourFormat;
            auto dst = row + offset;
            dst[format.AlphaPos >> 3] = colour_byte(src[3]);

            if ((Type IS VSF::BKGD) and dst[format.AlphaPos >> 3]) {
               dst[format.RedPos >> 3] = glLinearRGB.invert16(colour_word(src[0] / src[3]));
               dst[format.GreenPos >> 3] = glLinearRGB.invert16(colour_word(src[1] / src[3]));
               dst[format.BluePos >> 3] = glLinearRGB.invert16(colour_word(src[2] / src[3]));
            }
         }
      }
   }

   return ERR::Okay;
}

//********************************************************************************************************************
// Returns a standard source, populating it on first use.  The caller must re-check its own state afterwards, because
// capturing SourceGraphic can run client code.

static ERR read_standard_source(extVectorFilter *Self, VSF Type, filter_surface_view &Output)
{
   auto &render = *Self->Render;
   const auto &capture = render.Plan.SourceCapture;

   step_render_frame frame(render, (is_client_source(Type) and (capture.Scale > 1.0)) ? &capture : nullptr);

   if (frame.Error != ERR::Okay) return frame.Error;
   if (Type IS VSF::GRAPHIC) return get_source_graphic(Self, Output);

   auto &source = render.Plan.standard_source(Type);
   if (source.View.Data) {
      Output = source.View;
      return ERR::Okay;
   }

   if ((Type IS VSF::ALPHA) and (capture.Format IS filter_surface_format::RGBA_F32)) {
      filter_surface_view graphic;

      if (auto error = get_source_graphic(Self, graphic); error != ERR::Okay) return error;
      auto error = acquire_float_target(Self, capture.Format, source.Surface, source.View);
      if (error != ERR::Okay) return error;

      auto dst = (float *)source.Surface->Data.get();
      for (int y = 0; y < graphic.Height; ++y) {
         const auto src = (const float *)graphic.row(y);
         for (int x = 0; x < graphic.Width; ++x, dst += 4) {
            dst[0] = dst[1] = dst[2] = 0;
            dst[3] = src[x * 4 + 3];
         }
      }

      consume_filter_source(Self, render.Plan.standard_source(VSF::GRAPHIC));
   }
   else if (render.HDRBackdrop and (Type != VSF::ALPHA)) {
      if (auto error = read_hdr_backdrop(Self, Type, source); error != ERR::Okay) return error;
   }
   else {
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
      else if (auto layer = render.GreyBackdrop) {
         // BackgroundImage and BackgroundAlpha are RGBA8 inputs.  Convert only the requested area,
         // keeping the layer itself at full precision for subsequent composition.

         const auto &clip = render.VectorClip;
         const int left = std::max(clip.left, layer->Clip.x1);
         const int right = std::min(clip.right, layer->Clip.x2 + 1);
         const int alpha = bmp->ColourFormat->AlphaPos >> 3;
         for (int y = std::max(clip.top, layer->Clip.y1); y < std::min(clip.bottom, layer->Clip.y2 + 1); ++y) {
            auto row = bmp->Data + std::ptrdiff_t(y - clip.top) * bmp->LineWidth;
            for (int x = left; x < right; ++x) {
               const auto &src = layer->at(x, y);
               if (src.Alpha <= 0) continue;
               auto dst = row + (x - clip.left) * 4;
               if (Type IS VSF::BKGD) std::fill_n(dst, 4, uint8_t(quantise_grey16(src.Grey / src.Alpha) >> 8));
               dst[alpha] = uint8_t(src.Alpha * 255.0f + 0.5f);
            }
         }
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
// Allocate and fill an input or final result on the active grid.  The caller takes ownership of a successful
// surface.  Scratch used by the separable resampler shares the draw's storage limit.

ERR adapt_filter_surface(extVectorFilter *Self, const filter_surface_view &Source, VSM Method, VCS ColourSpace,
   filter_surface *&Surface, filter_surface_view &Output, FEM Edge)
{
   auto &render = *Self->Render;
   const auto &clip = render.VectorClip;
   filter_surface *surface = nullptr;
   auto release = kt::Defer([&]() { release_filter_surface(Self, surface); });
   filter_resample::options options{
      .Method = Method, .ColourSpace = (ColourSpace IS VCS::LINEAR_RGB) ? CS::LINEAR_RGB : CS::SRGB, .Edge = Edge
   };

   size_t bytes = render.BitmapBytes;
   int stride = render.BitmapStride;
   objBitmap *bitmap = nullptr;

   if (Source.Format IS filter_surface_format::RGBA8) {
      if (not Source.Bitmap) return ERR::InvalidState;
      if (auto error = acquire_filter_bitmap(Self, surface, bitmap, "dummy_fx_bitmap", false); error != ERR::Okay) {
         return error;
      }

      const auto &from = *Source.Bitmap->ColourFormat;
      const auto &to = *bitmap->ColourFormat;
      options.SourceChannels = { from.RedPos >> 3, from.GreenPos >> 3, from.BluePos >> 3, from.AlphaPos >> 3 };
      options.TargetChannels = { to.RedPos >> 3, to.GreenPos >> 3, to.BluePos >> 3, to.AlphaPos >> 3 };
   }
   else {
      const size_t pixel_bytes = filter_pixel_bytes(Source.Format);
      if (auto error = filter_surface_size(clip.width(), clip.height(), pixel_bytes, bytes, stride);
          error != ERR::Okay) return error;
      if (auto error = acquire_filter_surface(Self, bytes, surface, filter_surface_storage::NUMERICAL);
          error != ERR::Okay) return error;
   }

   if ((Self->GraphRevision != render.Revision) or Self->collecting()) return ERR::InvalidState;
   options.ScratchLimit = MAX_FILTER_SURFACE_BYTES - render.LiveBytes;
   const filter_resample::target_view target{ { surface->Data.get(), bytes }, clip, stride, render.Scale };
   if (auto error = filter_resample::resample(Source, Source.Scale, target, options); error != ERR::Okay) {
      return kt::Log(__FUNCTION__).warning(error);
   }

   Output = {
      .Bitmap = bitmap, .Data = surface->Data.get(), .Width = clip.width(), .Height = clip.height(), .Stride = stride,
      .OriginX = clip.left, .OriginY = clip.top, .Encoding = Source.Encoding,
      .Valid = render.scratch_clip(), .Format = Source.Format,
      .NormalMap = Source.NormalMap, .Scale = render.Scale
   };

   Surface = std::exchange(surface, nullptr);
   return ERR::Okay;
}

//********************************************************************************************************************
// Extend the height on its native grid before filtering it onto the normal grid.  Otherwise transparent pixels
// outside the primitive lower the boundary heights before LightingFX can apply its derivative edge mode.
// A rectangular clamp only needs a cropped view.  For periodic or transformed edges, fill the kernel's halo
// in temporary storage so the cached producer stays untouched.

ERR prepare_normal_height(extVectorFilter *Filter, const filter_step &Producer, VSM Method, FEM Edge,
   filter_surface_view &Source, filter_surface *&Padding, size_t *Estimate,
   const TClipRectangle<int> *Crop, std::span<uint8_t> Storage)
{
   auto &render = *Filter->Render;
   const double scale = render.Scale;
   step_render_frame frame(render, &Producer);
   if (frame.Error != ERR::Okay) return frame.Error;

   auto domain = Producer.Subregion;
   domain.shrinking(render.FilterRegion);
   const auto tile = filter_producer_region(render.Transform, domain, Source.Valid);
   if (not tile.valid()) return ERR::Okay;

   const bool transformed = filter_resolves_taps(render.Transform, Edge);
   const int halo = filter_resample::resample_halo(Source.Scale, scale, Method);
   const int pad = (transformed or (Edge IS FEM::REPEAT)) ? halo : 0;
   int left = tile.left - pad, top = tile.top - pad;
   int width = tile.width() + 2 * pad, height = tile.height() + 2 * pad;

   if (Crop and (transformed or pad)) {
      // Keep the actual kernel support in native coordinates, including the nearest clamped edge sample
      // when the requested output lies entirely outside the producer.
      const double ratio = Source.Scale / scale;
      auto crop = [&](int Start, int End, int Origin, int &First, int &Length) {
         const int last = First + Length;
         First = int(std::clamp(std::floor(Start * ratio) - Origin - halo - 1, double(First), double(last - 1)));
         Length = int(std::clamp(std::ceil(End * ratio) - Origin + halo + 1, double(First + 1), double(last))) - First;
      };
      crop(Crop->left, Crop->right, Source.OriginX, left, width);
      crop(Crop->top, Crop->bottom, Source.OriginY, top, height);
   }

   if ((int64_t(Source.OriginX) + left < std::numeric_limits<int>::min()) or
       (int64_t(Source.OriginY) + top < std::numeric_limits<int>::min())) return ERR::OutOfRange;

   const auto pixel_bytes = filter_pixel_bytes(Source.Format);
   if (Estimate) {
      *Estimate = (transformed or pad) ? size_t(width) * height * pixel_bytes : 0;
      return ERR::Okay;
   }

   if (transformed or pad) {
      size_t bytes;
      int stride;

      if (auto error = filter_surface_size(width, height, pixel_bytes, bytes, stride); error != ERR::Okay) return error;

      if (Crop) {
         if (Storage.size() < bytes) return ERR::AllocMemory;
      }
      else {
         if (auto error = acquire_filter_surface(Filter, bytes, Padding); error != ERR::Okay) return error;
         Storage = { Padding->Data.get(), bytes };
      }

      const auto resolver = filter_region_resolver(render.Transform, domain, 0, 0, Edge, Source.Format);
      filter_rows(width, 0, height, [&](int Start, int End) {
         for (int y = Start; y < End; ++y) {
            auto dest = Storage.data() + std::ptrdiff_t(y) * stride;
            if (not transformed) {
               const auto row = Source.row(filter_edge_index(y + top, tile.top, tile.bottom, Edge));
               for (int x = 0; x < width; ++x) {
                  const int sx = filter_edge_index(x + left, tile.left, tile.right, Edge);
                  std::memcpy(dest + x * pixel_bytes, row + sx * pixel_bytes, pixel_bytes);
               }
               continue;
            }

            for (int x = 0; x < width; ++x) {
               int64_t sx = x + left, sy = y + top;
               if (resolver.resolve(sx, sy, tile.left, tile.top, tile.right, tile.bottom) and
                   (sx >= tile.left) and (sx < tile.right) and (sy >= tile.top) and (sy < tile.bottom)) {
                  std::memcpy(dest + x * pixel_bytes, Source.row(int(sy)) + sx * pixel_bytes, pixel_bytes);
               }
               else std::memset(dest + x * pixel_bytes, 0, pixel_bytes);
            }
         }
      });
      Source.Data = Storage.data();
      Source.Stride = stride;
   }
   else Source.Data = Source.row(top) + left * pixel_bytes;

   Source.OriginX += left;
   Source.OriginY += top;
   Source.Width = width;
   Source.Height = height;
   Source.Valid = { 0, 0, width, height };
   return ERR::Okay;
}

//********************************************************************************************************************
// Write straight linear colour to an 8-bit destination.  An internal bitmap shares the source origin.
// RenderTo uses the page origin and can request linear bytes, premultiplied alpha or a smaller clip.

void write_hdr_bitmap(const filter_surface_view &Source, objBitmap *Target, int OriginX, int OriginY)
{
   using filter_resample::detail::colour_byte;
   using filter_resample::detail::colour_word;
   const auto &format = *Target->ColourFormat;
   const int r = format.RedPos >> 3, g = format.GreenPos >> 3, b = format.BluePos >> 3, a = format.AlphaPos >> 3;
   const bool linear = Target->ColourSpace IS CS::LINEAR_RGB;
   const bool alpha = (Target->Flags & BMF::ALPHA_CHANNEL) != BMF::NIL;
   const bool premul = alpha and ((Target->Flags & BMF::PREMUL) != BMF::NIL);
   const int left = std::max(0, Target->Clip.Left), top = std::max(0, Target->Clip.Top);
   const int right = std::min(Target->Width, Target->Clip.Right);
   const int bottom = std::min(Target->Height, Target->Clip.Bottom);
   if ((right <= left) or (bottom <= top)) return;

   const int64_t dx = int64_t(OriginX) - Source.OriginX, dy = int64_t(OriginY) - Source.OriginY;
   const int start = int(std::clamp<int64_t>(Source.Valid.left - dx, left, right));
   const int end = int(std::clamp<int64_t>(Source.Valid.right - dx, start, right));
   auto encode = [&](float Value, int Coverage) {
      const auto colour = finite_hdr(Value);
      const int byte = linear ? colour_byte(colour) : glLinearRGB.invert16(colour_word(colour));
      return uint8_t(premul ? (byte * Coverage + 127) / 255 : byte);
   };

   filter_rows(right - left, top, bottom, [&](int Start, int End) {
      for (int y = Start; y < End; ++y) {
         auto dst = Target->Data + std::ptrdiff_t(y) * Target->LineWidth;
         if ((y + dy < Source.Valid.top) or (y + dy >= Source.Valid.bottom) or (start IS end)) {
            std::memset(dst + left * 4, 0, (right - left) * 4);
            continue;
         }
         std::memset(dst + left * 4, 0, (start - left) * 4);
         std::memset(dst + end * 4, 0, (right - end) * 4);
         const auto src = (const float *)Source.row(int(y + dy));
         for (int x = start; x < end; ++x) {
            const auto pixel = src + (x + dx) * 4;
            auto out = dst + x * 4;
            const auto coverage = colour_byte(finite_hdr(pixel[3]));
            out[a] = alpha ? coverage : 0;
            out[r] = coverage ? encode(pixel[0], coverage) : 0;
            out[g] = coverage ? encode(pixel[1], coverage) : 0;
            out[b] = coverage ? encode(pixel[2], coverage) : 0;
         }
      }
   });
}

//********************************************************************************************************************
// Convert between the two straight-alpha inter-step formats.  Decoding uses the source grid.  Encoding
// uses the active grid, after any scaling, so filtering never averages clipped or quantised highlights.

ERR convert_filter_colour(extVectorFilter *Filter, const filter_surface_view &Source,
   filter_surface *&Surface, filter_surface_view &Output)
{
   using enum filter_surface_format;
   auto &render = *Filter->Render;
   if ((not Source.Data) or (Source.Alpha != filter_alpha::STRAIGHT) or Source.NormalMap) return ERR::InvalidState;

   const auto &clip = Source.Valid;
   filter_surface *surface = nullptr;

   auto release = kt::Defer([&]() { release_filter_surface(Filter, surface); });

   if ((Source.Format IS RGBA8) and Source.Bitmap and (Source.Encoding IS CS::SRGB)) {
      size_t bytes;
      int stride;

      if (auto error = filter_surface_size(Source.Width, Source.Height, filter_pixel_bytes(RGBA_F32), bytes, stride);
          error != ERR::Okay) return error;

      if (auto error = acquire_filter_surface(Filter, bytes, surface, filter_surface_storage::NUMERICAL);
          error != ERR::Okay) return error;

      const auto &format = *Source.Bitmap->ColourFormat;
      const int r = format.RedPos >> 3, g = format.GreenPos >> 3, b = format.BluePos >> 3, a = format.AlphaPos >> 3;
      const auto &linear = filter_linear_lut();
      if (clip.as_array() != TClipRectangle<int>(0, 0, Source.Width, Source.Height).as_array()) {
         std::memset(surface->Data.get(), 0, bytes);
      }

      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         for (int y = Start; y < End; ++y) {
            const auto src = Source.row(y);
            auto dst = (float *)(surface->Data.get() + std::ptrdiff_t(y) * stride);
            for (int x = clip.left; x < clip.right; ++x) {
               const auto pixel = src + x * 4;
               write_hdr_pixel(dst + x * 4, linear[pixel[r]], linear[pixel[g]], linear[pixel[b]], pixel[a] / 255.0f);
            }
         }
      });

      Output = Source;
      Output.Format = RGBA_F32;
      Output.Encoding = CS::LINEAR_RGB;
      Output.Bitmap = nullptr;
      Output.Data = surface->Data.get();
      Output.Stride = stride;
   }
   else if ((Source.Format IS RGBA_F32) and (Source.Encoding IS CS::LINEAR_RGB)) {
      if ((Source.Width != render.VectorClip.width()) or (Source.Height != render.VectorClip.height())) {
         return ERR::InvalidState;
      }

      objBitmap *bitmap;
      if (auto error = acquire_filter_bitmap(Filter, surface, bitmap, "dummy_fx_bitmap", false);
          error != ERR::Okay) return error;
      if ((Filter->GraphRevision != render.Revision) or Filter->collecting()) return ERR::InvalidState;

      write_hdr_bitmap(Source, bitmap, Source.OriginX, Source.OriginY);
      bitmap->Clip = { clip.left, clip.top, clip.right, clip.bottom };
      Output = filter_view(render, bitmap);
   }
   else return ERR::NoSupport;

   Surface = std::exchange(surface, nullptr);
   return ERR::Okay;
}

//********************************************************************************************************************
// Resolves an input binding to a surface view.  References return the producer's result, and standard sources are
// populated lazily and shared by their readers until their last planned use.  Returns ERR::Continue for an unset
// optional input.

ERR read_filter_input(extFilterEffect *Effect, const filter_input &Input, filter_surface_view &Output,
   filter_pending_inputs *Pending, bool MapSampler)
{
   kt::Log log(__FUNCTION__);
   Output = {};
   auto filter = Effect->Filter;
   kt::SwitchContext ctx(filter);

   log.msg(VLF::BRANCH|VLF::DETAIL, "%s #%d <- ID: #%u, Type: %d", Effect->className(), Effect->UID,
      Input.Producer ? Input.Producer->Effect->UID : 0, int(Input.Source));

   const auto step = active_filter_step(Effect);
   if (not step) return ERR::InvalidState;

   if (Input.Source IS VSF::REFERENCE) {
      if (not Input.Producer->Result.Data) {
         return filter_input_error(Effect, Input.Role, Input.Slot, ERR::NoData, "producer has no result in this draw",
            Input.Producer->Effect->UID);
      }

      Output = Input.Producer->Result;
   }
   else {
      if (Input.Source IS VSF::NONE) return ERR::Continue;
      if (auto error = read_standard_source(filter, Input.Source, Output); error != ERR::Okay) return error;
      if (not active_filter_step(Effect)) return ERR::InvalidState;
   }

   auto &render = *filter->Render;
   using enum filter_surface_format;
   const auto &clip = render.VectorClip;
   const bool scale = render.Plan.Scaled and (not Input.Contract.NativeGrid) and
      ((Output.Scale != render.Scale) or (Output.OriginX != clip.left) or (Output.OriginY != clip.top) or
       (Output.Width != clip.width()) or (Output.Height != clip.height()));
   auto format = Output.Format;
   const bool lighting = Effect->classID() IS CLASSID::LIGHTINGFX;
   const bool normal = lighting and (Input.Role IS filter_input_role::NAMED);

   // The same bitmap can supply both colour and signed normals.  Set the interpretation on this binding only.

   if (step->Operation.PrimaryNormalMap and (Input.Role IS filter_input_role::INPUT) and (format IS RGBA8)) {
      Output.NormalMap = true;
   }
   else if ((not MapSampler) and (not normal) and (step->Format IS RGBA_F32)) Output.NormalMap = false;

   if (is_colour_format(format) and (not MapSampler) and (not Output.NormalMap)) {
      const auto &op = step->Operation;

      // Display transforms decode byte inputs inline, except when a grid change needs linear resampling.
      // A normal map replacement always needs a byte image for its base, even on a different grid.

      if (op.ExplicitColourFormat and (not op.NormalMap)) {
         if (scale) format = RGBA_F32;
      }
      else if ((filter->Precision IS VFP::HDR) or (format IS RGBA_F32)) {
         // Math can extract channels from HDR operands for any output.  Named lighting inputs here are normals.
         const bool hdr = (step->Format IS RGBA_F32) or (Effect->classID() IS CLASSID::MATHFX) or
            ((Effect->classID() IS CLASSID::CHANNELFX) and (step->Format IS SCALAR_F32));
         format = (op.SupportsHDR and hdr and (not normal)) ? RGBA_F32 : RGBA8;
      }
   }

   const bool convert = format != Output.Format;
   if ((not scale) and (not convert)) return ERR::Okay;

   // A native-grid reader still needs colour conversion.  Size the bitmap and key the adapted view on
   // the producer's grid so the lookup retains its full resolution.

   std::optional<step_render_frame> native_frame;
   if (Input.Contract.NativeGrid and (Output.Scale != render.Scale)) {
      auto producer = is_client_source(Input.Source) ? &render.Plan.SourceCapture : Input.Producer;
      if (auto error = native_frame.emplace(render, producer).Error; error != ERR::Okay) return error;
   }

   const bool linear = (format IS RGBA_F32) or (Output.Format IS RGBA_F32);
   const bool linear_lighting = lighting and (step->Format IS RGBA_F32);
   const auto colour_space = (linear or linear_lighting) ? VCS::LINEAR_RGB : effect_colour_space(Effect);
   const auto method = scale ? filter_input_scale_method(render.Plan, *step, Input) : VSM::AUTO;

   auto defer = [&](size_t PaddingBytes) {
      Pending->push_back({ &Input, Output, &Output, method, PaddingBytes });
      if (Output.Bitmap and Effect->Target) Output.Bitmap = Effect->Target;
      Output.Data = nullptr;
      Output.Width = clip.width();
      Output.Height = clip.height();
      Output.Stride = int(filter_pixel_bytes(Output.Format)) * Output.Width;
      Output.Valid = render.scratch_clip();
      Output.Scale = render.Scale;
      Output.OriginX = clip.left;
      Output.OriginY = clip.top;
      return ERR::Okay;
   };

   // The private normal terminal is the final reader.  Its edge extension is specific to this input.

   if (scale and (Effect IS render.Plan.Terminal.get()) and step->Operation.NormalMap) {
      auto source = Output;
      filter_surface *padding = nullptr, *surface = nullptr;

      if (Pending and (not convert)) {
         size_t bytes = 0;
         auto error = prepare_normal_height(filter, *Input.Producer, method, Input.Contract.Edge, source, padding,
            &bytes);
         return (error IS ERR::Okay) ? defer(bytes) : error;
      }

      auto release = kt::Defer([&]() { release_filter_surface(filter, padding); });

      if (auto error = prepare_normal_height(filter, *Input.Producer, method, Input.Contract.Edge, source, padding);
          error != ERR::Okay) return error;

      if (auto error = adapt_filter_surface(filter, source, method, colour_space, surface, Output);
          error != ERR::Okay) return error;

      if (convert) {
         auto scaled = std::exchange(surface, nullptr);
         auto free_scaled = kt::Defer([&]() { release_filter_surface(filter, scaled); });
         const auto hdr = Output;
         if (auto error = convert_filter_colour(filter, hdr, surface, Output); error != ERR::Okay) return error;
      }

      surface->Next = render.WorkingSurfaces;
      render.WorkingSurfaces = surface;
      return ERR::Okay;
   }

   auto &adapted = render.AdaptedInputs;
   for (const auto &entry : adapted) {
      if ((entry.Data IS Output.Data) and (entry.Format IS Output.Format) and (entry.View.Format IS format) and
          (entry.ColourSpace IS colour_space) and (entry.Method IS method) and (entry.TargetScale IS render.Scale) and
          (entry.View.NormalMap IS Output.NormalMap) and (entry.TargetClip.as_array() IS clip.as_array())) {
         Output = entry.View;
         return ERR::Okay;
      }
   }

   // Deferred lighting tiles expect a bitmap or a scalar field.  Resolve float colour on the active grid.

   if (Pending and (not linear)) return defer(0);
   const auto source = Output;
   filter_surface *surface = nullptr, *intermediate = nullptr;
   auto release = kt::Defer([&]() { release_filter_surface(filter, intermediate); });

   if (scale and convert) {
      filter_surface_view hdr;
      if (format IS RGBA_F32) {
         if (auto error = convert_filter_colour(filter, source, intermediate, hdr); error != ERR::Okay) return error;
         if (auto error = adapt_filter_surface(filter, hdr, method, colour_space, surface, Output);
             error != ERR::Okay) return error;
      }
      else {
         if (auto error = adapt_filter_surface(filter, source, method, colour_space, intermediate, hdr);
             error != ERR::Okay) return error;
         if (auto error = convert_filter_colour(filter, hdr, surface, Output); error != ERR::Okay) return error;
      }
   }
   else if (convert) {
      if (auto error = convert_filter_colour(filter, source, surface, Output); error != ERR::Okay) return error;
   }
   else if (auto error = adapt_filter_surface(filter, source, method, colour_space, surface, Output);
            error != ERR::Okay) return error;

   const size_t remaining = Input.Producer ? Input.Producer->Consumers :
      render.Plan.standard_source(Input.Source).Consumers;

   if (remaining > 1) {
      adapted.push_back({ source.Data, source.Format, colour_space, method, render.Scale, clip, surface, Output });
   }
   else {
      surface->Next = render.WorkingSurfaces;
      render.WorkingSurfaces = surface;
   }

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

ERR get_filter_map(extFilterEffect *Effect, std::string_view Name, filter_map_view &Output,
   filter_pending_inputs *Pending, bool MapSampler)
{
   Output = {};
   const auto input = planned_named_input(Effect, Name);
   if (not input) return ERR::InvalidState;

   if ((input->Contract.Kind IS filter_input_kind::IMAGE) or (input->Contract.Kind IS filter_input_kind::ANY)) {
      return ERR::NoSupport;
   }

   Output.Contract = input->Contract;
   if (input->Source IS VSF::NONE) return ERR::Okay;
   return read_filter_input(Effect, *input, Output.Source, Pending, MapSampler);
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

static ERR bind_param_map(extFilterEffect *, const filter_input &, filter_param_sampler &,
   filter_pending_inputs * = nullptr);

// Resolve percentage and unscaled endpoints independently when the primitive uses bounding box units.

ERR prepare_param_sampler(extFilterEffect *Effect, uint16_t ParamID, double Constant,
   filter_param_sampler &Output, double UnitReference, double UnitScale, filter_pending_inputs *Pending)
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
   return bind_param_map(Effect, *input, Output, Pending);
}

//********************************************************************************************************************
// Reads a planned map input into a parameter sampler and prepares its addressing.  The sampler's Constant, Min and
// Max must already be set.

static ERR bind_param_map(extFilterEffect *Effect, const filter_input &Input, filter_param_sampler &Output,
   filter_pending_inputs *Pending)
{
   const auto input = &Input;
   Output.Map.Contract = input->Contract;
   if (auto error = read_filter_input(Effect, *input, Output.Map.Source, Pending, true);
       error != ERR::Okay) return error;

   const auto &render = *Effect->Filter->Render;
   if (Pending and (not Output.Map.Source.Data)) Pending->back().Parameter = &Output.Map;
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
// Prepares the curve bound to one of the active effect's curve slots for evaluation during the current draw.  An
// unbound slot yields a sampler that evaluates the identity curve.  Pixels with no map sample use the scalar value of
// the mapped parameter.

ERR prepare_curve_sampler(extFilterEffect *Effect, uint16_t CurveSlotID, filter_curve_sampler &Output,
   extFilterCurve *Curve)
{
   Output.Program.reset();
   Output.Maps.clear();
   Output.Spatial = false;

   const auto step = active_filter_step(Effect);
   if (not step) return ERR::InvalidState;

   auto curve = Curve;
   if (curve) {
      if (Effect->FilterExtension and Effect->FilterExtension->CurveActive and
          (not Effect->FilterExtension->CurveActive(Effect, CurveSlotID))) {
         curve = nullptr;
      }
   }
   else curve = filter_effect_curve(Effect, CurveSlotID);
   if (not curve) return ERR::Okay;

   Output.Program = curve->Program;
   const auto &bindings = curve->MapBindings;
   if (bindings.empty()) return ERR::Okay;

   Output.Maps.resize(bindings.size());
   std::vector<bool> bound(bindings.size());
   for (const auto &input : step->Inputs) {
      if ((input.Role != filter_input_role::CURVE_PARAM) or (curve_input_slot(input.Slot) != CurveSlotID)) continue;
      const auto index = curve_input_map(input.Slot);
      if ((index >= bindings.size()) or bound[index]) return ERR::InvalidState;

      const auto &binding = bindings[index];
      auto &sampler = Output.Maps[index];
      sampler.Constant = Output.Program->get_value(binding.Ref);
      sampler.Min = binding.Binding.Min.Value;
      sampler.Max = binding.Binding.Max.Value;
      if (auto error = bind_param_map(Effect, input, sampler); error != ERR::Okay) return error;
      bound[index] = true;
   }

   // The plan is fixed for the draw and the curve cannot be edited while the filter renders.
   if (std::ranges::find(bound, false) != bound.end()) return ERR::InvalidState;
   Output.Spatial = true;
   return ERR::Okay;
}

//********************************************************************************************************************
// Reads a named image input as a bitmap.  NoSupport means the planned input did not resolve to a bitmap.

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
// Converts the alpha representation of an input that is not on the active grid, such as a NativeGrid input from a
// producer at another ResolutionScale.  The copy keeps the source's layout, origin and scale.  Its Bitmap still
// describes the channel order but not the storage, so readers must use Data and Stride.  Colour encoding
// conversions are only available on the active grid.

static ERR off_grid_working_input(extVectorFilter *Filter, const filter_surface_view &Source, CS Encoding,
   filter_alpha Alpha, filter_surface_view &Output)
{
   if ((Source.Format != filter_surface_format::RGBA8) or (not Source.Bitmap) or (Source.Encoding != Encoding)) {
      return kt::Log(__FUNCTION__).warning(ERR::NoSupport);
   }

   const size_t bytes = size_t(Source.Stride) * size_t(Source.Height);
   filter_surface *surface;
   if (auto error = acquire_filter_surface(Filter, bytes, surface, filter_surface_storage::NUMERICAL);
       error != ERR::Okay) return error;
   surface->Next = Filter->Render->WorkingSurfaces;
   Filter->Render->WorkingSurfaces = surface;

   const int alpha = Source.Bitmap->ColourFormat->AlphaPos >> 3;
   const bool demultiply = Alpha IS filter_alpha::STRAIGHT;
   const auto &valid = Source.Valid;
   auto data = surface->Data.get();
   for (int y = valid.top; y < valid.bottom; y++) {
      auto src = Source.row(y) + std::ptrdiff_t(valid.left) * 4;
      auto dest = data + std::ptrdiff_t(y) * Source.Stride + std::ptrdiff_t(valid.left) * 4;
      for (int x = valid.left; x < valid.right; x++, src += 4, dest += 4) {
         const int a = src[alpha];
         for (int c = 0; c < 4; c++) {
            if (c IS alpha) dest[c] = uint8_t(a);
            else if (not a) dest[c] = 0;
            else if (demultiply) dest[c] = uint8_t(filter_unpremultiply(src[c], a));
            else dest[c] = uint8_t(((src[c] * a) + 127) / 255);
         }
      }
   }

   Output = Source;
   Output.Data = data;
   Output.Alpha = Alpha;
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
   auto &render = *filter->Render;
   const auto &clip = render.VectorClip;
   // A scaled plan adapts every input to the active grid unless the consumer reads it on its native grid.

   if (render.Plan.Scaled and ((Source.Scale != render.Scale) or (Source.OriginX != clip.left) or
       (Source.OriginY != clip.top) or (Source.Width != clip.width()) or (Source.Height != clip.height()) or
       (Source.Stride != render.BitmapStride))) {
      return off_grid_working_input(filter, Source, Encoding, Alpha, Output);
   }

   objBitmap *work;
   if (auto error = get_filter_bitmap(filter, render.WorkingSurfaces, work); error != ERR::Okay) return error;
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
   objBitmap *Bitmap, int X, int Y, height_target *HeightTarget, const agg::trans_affine &SceneToDevice,
   hdr_target *HDRTarget)
{
   filter_capture capture { Suppressed, Root, ERR::Okay, HeightTarget, SceneToDevice, HDRTarget };
   if (Suppressed) capture.DeferRootComposition = Suppressed->Render->DeferRootComposition;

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
// Place the previous pass on this capture grid.  Decode before scaling and encode afterwards to keep HDR
// highlights intact.  The usual standard_source_digest() hashes the resulting pixels for every cache lookup.

static ERR read_chain_source(extVectorFilter *Self, filter_standard_source &Source)
{
   auto &render = *Self->Render;
   const auto &chain = *render.ChainSource;
   const auto &bounds = chain.Bounds;
   filter_surface_view input {
      .Bitmap = chain.Bitmap,
      .Data = chain.Bitmap ? chain.Bitmap->Data : (const uint8_t *)chain.HDRData,
      .Width = bounds.width(), .Height = bounds.height(),
      .Stride = chain.Bitmap ? chain.Bitmap->LineWidth : bounds.width() * 4 * int(sizeof(float)),
      .OriginX = bounds.left - render.OutputOffsetX,
      .OriginY = bounds.top - render.OutputOffsetY,
      .Encoding = chain.Bitmap ? CS::SRGB : CS::LINEAR_RGB,
      .Valid = { 0, 0, bounds.width(), bounds.height() },
      .Format = chain.Bitmap ? filter_surface_format::RGBA8 : filter_surface_format::RGBA_F32
   };

   const auto format = render.Plan.SourceCapture.Format;
   filter_surface *temporary = nullptr;
   auto release = kt::Defer([&]() { release_filter_surface(Self, temporary); });
   if (chain.Bitmap and (format IS filter_surface_format::RGBA_F32)) {
      filter_surface_view decoded;
      if (auto error = convert_filter_colour(Self, input, temporary, decoded); error != ERR::Okay) return error;
      input = decoded;
   }

   const auto method = render.Scale IS 1.0 ? VSM::NEIGHBOUR : VSM::AUTO;
   const bool encode = input.Format != format;
   filter_surface_view adapted;
   auto error = adapt_filter_surface(Self, input, method, Self->ColourSpace, encode ? temporary : Source.Surface,
      adapted, FEM::TRANSPARENT);
   if (error != ERR::Okay) return error;
   if (encode) return convert_filter_colour(Self, adapted, Source.Surface, Source.View);
   Source.View = adapted;
   return ERR::Okay;
}

//********************************************************************************************************************
// Render the client once per draw for SourceGraphic and SourceAlpha.  A failed capture is never published.  An
// off-scene draw copies its source bitmap instead.

static ERR get_source_graphic(extVectorFilter *Self, filter_surface_view &Output)
{
   auto &render = *Self->Render;
   auto &source = render.Plan.standard_source(VSF::GRAPHIC);

   if (source.View.Data) {
      Output = source.View;
      return ERR::Okay;
   }

   kt::SwitchContext ctx(Self);
   if (render.ChainSource and render.ChainSource->Bounds.valid()) {
      if (auto error = read_chain_source(Self, source); error != ERR::Okay) return error;
      Output = source.View;
      return ERR::Okay;
   }

   objBitmap *sg = nullptr;
   filter_surface_view view;
   const auto format = render.Plan.SourceCapture.Format;
   if (format IS filter_surface_format::RGBA_F32) {
      if (auto error = acquire_float_target(Self, format, source.Surface, view); error != ERR::Okay) return error;
   }
   else if (auto error = acquire_filter_bitmap(Self, source.Surface, sg, "source_graphic"); error != ERR::Okay) {
      return error;
   }

   if ((Self->GraphRevision != render.Revision) or Self->collecting()) return ERR::InvalidState;

   // An empty preceding pass supplies transparent pixels on the receiving grid.  Bitmaps are already cleared.
   if (render.ChainSource) {
      if (not sg) std::memset(source.Surface->Data.get(), 0, source.Surface->Bytes);
      Output = source.View = sg ? filter_view(render, sg) : view;
      return ERR::Okay;
   }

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

   // Only the sRGB bitmap capture inherits the destination's blending preference.
   if (sg) {
      auto preference = render.BkgdBitmap ? render.BkgdBitmap->BlendMode : BLM::AUTO;
      if ((preference IS BLM::LINEAR) or (preference IS BLM::NONE)) preference = BLM::AUTO;
      sg->BlendMode = preference;
   }

   Self->SourceScene->Time = render.Time;
   auto viewport = (extVectorViewport *)Self->SourceScene->Viewport;
   auto client = render.ClientVector;
   SharedObjectAccess access(client);
   if (not access.granted()) return access.error;
   auto saved_colour = std::exchange(viewport->ColourSpace, render.ClientColourSpace);
   auto restore_colour = kt::Defer([&]() { viewport->ColourSpace = saved_colour; });

   auto scene_to_device = render.SceneToDevice;
   int origin_x = render.VectorClip.left;
   int origin_y = render.VectorClip.top;
   if (render.Scale > 1.0) {
      // Scale the base grid about its origin, which may be local to the filter region.
      scene_to_device.translate(-double(render.OutputOffsetX), -double(render.OutputOffsetY));
      scene_to_device.scale(render.Scale);
   }
   else {
      origin_x += render.OutputOffsetX;
      origin_y += render.OutputOffsetY;
   }
   hdr_target target { (float *)source.Surface->Data.get(), view.Width, view.Height, view.Stride / int(sizeof(float)),
      origin_x, origin_y, view.Valid };
   auto error = draw_filter_capture(Self, Self->SourceScene, client, sg, origin_x, origin_y, nullptr,
      scene_to_device, sg ? nullptr : &target);
   if (error != ERR::Okay) return error;
   if ((Self->GraphRevision != render.Revision) or Self->collecting() or client->collecting()) {
      return ERR::InvalidState;
   }

   Output = source.View = sg ? filter_view(render, sg) : view;
   return ERR::Okay;
}

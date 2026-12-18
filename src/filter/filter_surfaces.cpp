// Surface storage: acquisition, recycling and numeric targets.

//********************************************************************************************************************
// Reduces SurfaceBytes to Limit where possible.  Idle slots are trimmed first, keeping the most recently released,
// and then the least recently used cached results.  The draw owns every checked-out slot, pinned cache entries are in
// use by the draw or the composition, and the renderer owns the final slot until composition returns.

void trim_filter_surfaces(extVectorFilter *Self, size_t Limit)
{
   const auto excess = Self->SurfaceBytes > Limit ? Self->SurfaceBytes - Limit : 0;
   if (not excess) return;

   size_t idle_bytes = 0;
   for (auto slot = Self->FreeSurfaces; slot; slot = slot->Next) idle_bytes += slot->Bytes;
   size_t keep = idle_bytes > excess ? idle_bytes - excess : 0;

   for (auto link = &Self->FreeSurfaces; *link;) {
      auto slot = *link;
      if (slot->Bytes <= keep) {
         keep -= slot->Bytes;
         link = &slot->Next;
      }
      else {
         *link = slot->Next;
         Self->SurfaceBytes -= slot->Bytes;
         delete slot;
      }
   }

   if ((Self->SurfaceBytes > Limit) and Self->StepCache) {
      const auto cached = Self->StepCache->bytes();
      const auto over = Self->SurfaceBytes - Limit;
      Self->SurfaceBytes -= Self->StepCache->trim_to(cached > over ? cached - over : 0);
   }
}

//********************************************************************************************************************
// Checks out a surface of exactly Bytes from the free list, or allocates a new one.  The content of the surface is
// undefined.  Allocation is refused if the live storage of the draw would exceed MAX_FILTER_SURFACE_BYTES.

ERR acquire_filter_surface(extVectorFilter *Self, size_t Bytes, filter_surface *&Surface,
   filter_surface_storage Storage)
{
   auto &render = *Self->Render;
   if ((not Bytes) or (Bytes > MAX_FILTER_SURFACE_BYTES - render.LiveBytes)) {
      kt::Log("FilterStorage").warning("Filter #%d needs %zu additional bytes with %zu live (limit %zu).",
         Self->UID, Bytes, render.LiveBytes, MAX_FILTER_SURFACE_BYTES);
      return ERR::AllocMemory;
   }

   auto find_free = [&]() {
      auto link = &Self->FreeSurfaces;
      while (*link and (((*link)->Bytes != Bytes) or ((*link)->Storage != Storage))) link = &(*link)->Next;
      return link;
   };

   auto link = find_free();

   // Before storage is trimmed to make room, recycle the least recently used cached results so that a slot of the
   // right size can be reused without allocation.

   if ((not *link) and Self->StepCache and (Self->SurfaceBytes + Bytes > MAX_FILTER_SURFACE_BYTES)) {
      Self->StepCache->evict_to_free_list(Self->SurfaceBytes + Bytes - MAX_FILTER_SURFACE_BYTES, Self->FreeSurfaces);
      link = find_free();
   }

   if (*link) {
      Surface = *link;
      *link = Surface->Next;
      render.Reuses++;
   }
   else {
      trim_filter_surfaces(Self, MAX_FILTER_SURFACE_BYTES - Bytes);
      auto surface = std::unique_ptr<filter_surface>(new (std::nothrow) filter_surface);
      if (not surface) return ERR::AllocMemory;

      surface->Data.reset(new (std::nothrow) uint8_t[Bytes]);
      if (not surface->Data) return ERR::AllocMemory;
      surface->Bytes = Bytes;
      surface->Storage = Storage;
      Self->SurfaceBytes += Bytes;
      render.Allocations++;
      render.AllocatedBytes += Bytes;
      Surface = surface.release();
   }

   Surface->Next = nullptr;
   render.LiveBytes += Bytes;
   render.PeakLiveBytes = std::max(render.PeakLiveBytes, render.LiveBytes);
   render.LiveSurfaces++;
   render.PeakLiveSurfaces = std::max(render.PeakLiveSurfaces, render.LiveSurfaces);
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns a surface to the front of the free list and clears the caller's pointer.

void release_filter_surface(extVectorFilter *Self, filter_surface *&Surface)
{
   if (not Surface) return;
   auto slot = std::exchange(Surface, nullptr);
   if (auto render = Self->Render; render) {
      render->LiveBytes -= slot->Bytes;
      render->LiveSurfaces--;
   }
   slot->Next = Self->FreeSurfaces;
   Self->FreeSurfaces = slot;
}

//********************************************************************************************************************
// Releases each surface in a linked List, up to but not including Stop.

void release_filter_surfaces(extVectorFilter *Self, filter_surface *&List, const filter_surface *Stop)
{
   while (List != Stop) {
      auto slot = List;
      List = slot->Next;
      release_filter_surface(Self, slot);
   }
}

//********************************************************************************************************************
// Binds a tightly packed RGBA8 rectangle.  Copy the supplied pixels or clear the storage if requested.

ERR bind_filter_bitmap(extVectorFilter *Self, filter_surface &Surface, objBitmap *&Bitmap,
   CSTRING Name, const uint8_t *Pixels, bool Clear)
{
   const auto clip = Self->Render->scratch_clip();
   Bitmap = Surface.BitmapID ? (objBitmap *)GetObjectPtr(Surface.BitmapID) : nullptr;
   if (not Bitmap) {
      Bitmap = objBitmap::create::local(fl::Name(Name), fl::Owner(Self->UID), fl::Width(clip.right),
         fl::Height(clip.bottom), fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL|BMF::NO_DATA));
      if (not Bitmap) return ERR::CreateObject;
      Surface.BitmapID = Bitmap->UID;
   }

   Bitmap->Width = clip.right;
   Bitmap->Height = clip.bottom;
   Bitmap->Clip = { 0, 0, clip.right, clip.bottom };
   Bitmap->ByteWidth = Bitmap->LineWidth = Self->Render->BitmapStride;
   Bitmap->Size = Bitmap->PlaneMod = int(Surface.Bytes);
   Bitmap->ColourSpace = CS::SRGB;
   Bitmap->BlendMode = BLM::AUTO;
   Bitmap->Opacity = 255;
   Bitmap->Flags &= ~BMF::PREMUL;
   Bitmap->Data = Surface.Data.get();
   Bitmap->CreatorMeta = Bitmap->Data;
   if (Pixels) std::memcpy(Bitmap->Data, Pixels, Surface.Bytes);
   else if (Clear) std::memset(Bitmap->Data, 0, Surface.Bytes);
   return ERR::Okay;
}

//********************************************************************************************************************
// Acquires a surface sized for the processing region and binds an RGBA8 bitmap to it.

ERR acquire_filter_bitmap(extVectorFilter *Self, filter_surface *&Surface, objBitmap *&Bitmap,
   CSTRING Name, bool Clear)
{
   if (auto error = acquire_filter_surface(Self, Self->Render->BitmapBytes, Surface); error != ERR::Okay) return error;
   return bind_filter_bitmap(Self, *Surface, Bitmap, Name, nullptr, Clear);
}

//********************************************************************************************************************
// As for acquire_filter_bitmap(), but the surface is pushed onto List so that the caller can release it in bulk.

ERR get_filter_bitmap(extVectorFilter *Self, filter_surface *&List, objBitmap *&Bitmap)
{
   filter_surface *surface = nullptr;
   auto error = acquire_filter_bitmap(Self, surface, Bitmap);
   if (surface) {
      surface->Next = List;
      List = surface;
   }
   return error;
}

//********************************************************************************************************************
// Computes the stride and total size of a Width x Height surface, rejecting sizes that exceed the surface limit.

ERR filter_surface_size(int Width, int Height, size_t PixelBytes, size_t &Bytes, int &Stride)
{
   if ((Width <= 0) or (Height <= 0)) return ERR::NothingDone;

   if (size_t(Width) > size_t(std::numeric_limits<int>::max()) / PixelBytes) return ERR::OutOfRange;

   const size_t stride = size_t(Width) * PixelBytes;
   if (size_t(Height) > MAX_FILTER_SURFACE_BYTES / stride) return ERR::AllocMemory;

   Stride = int(stride);
   Bytes = stride * size_t(Height);
   return ERR::Okay;
}

//********************************************************************************************************************
// Acquires the output surface for a float effect and describes its layout.  The caller initialises the pixels
// before drawing effects that require a cleared target or when skipping an empty primitive subregion.

ERR acquire_float_target(extVectorFilter *Filter, filter_surface_format Format, filter_surface *&Surface,
   filter_surface_view &Result)
{
   if (not is_float_format(Format)) return ERR::NoSupport;
   const auto &render = *Filter->Render;
   const auto clip = render.scratch_clip();
   size_t bytes;
   int stride;

   const size_t pixel_bytes = filter_pixel_bytes(Format);
   if (auto error = filter_surface_size(clip.width(), clip.height(), pixel_bytes, bytes, stride); error != ERR::Okay) {
      return error;
   }

   if (auto error = acquire_filter_surface(Filter, bytes, Surface, filter_surface_storage::NUMERICAL);
       error != ERR::Okay) return error;

   Result = {
      .Data = Surface->Data.get(),
      .Width = clip.right, .Height = clip.bottom, .Stride = stride,
      .OriginX = render.VectorClip.left, .OriginY = render.VectorClip.top,
      .Encoding = is_colour_format(Format) ? CS::LINEAR_RGB : CS::SRGB,
      .Valid = clip, .Format = Format, .Scale = render.Scale
   };

   return ERR::Okay;
}

//********************************************************************************************************************
// Keep the numeric and HDR accessors separate so a numerical kernel cannot write into colour storage.

static ERR get_float_target(extFilterEffect *Effect, filter_surface_view &Layout, float *&Data, bool HDR)
{
   Layout = {};
   Data = nullptr;
   const auto step = active_filter_step(Effect);
   if (not step) return ERR::InvalidState;
   if (HDR ? (step->Format != filter_surface_format::RGBA_F32) : (not is_numeric_format(step->Format))) {
      return ERR::NoSupport;
   }

   Layout = step->Result;
   Data = (float *)step->Surface->Data.get();
   return ERR::Okay;
}

ERR get_numeric_target(extFilterEffect *Effect, filter_surface_view &Layout, float *&Data)
{
   return get_float_target(Effect, Layout, Data, false);
}

ERR get_hdr_target(extFilterEffect *Effect, filter_surface_view &Layout, float *&Data)
{
   return get_float_target(Effect, Layout, Data, true);
}

//********************************************************************************************************************
// Releases adapted input surfaces matching Data (or all adapted surfaces if Data is null).

void release_adapted_inputs(extVectorFilter *Self, const uint8_t *Data)
{
   auto render = Self->Render;
   if ((not render) or render->AdaptedInputs.empty()) return;

   auto &adapted = render->AdaptedInputs;
   if (not Data) {
      for (auto &entry : adapted) release_filter_surface(Self, entry.Surface);
      adapted.clear();
      return;
   }

   size_t out = 0;
   for (size_t i = 0; i < adapted.size(); ++i) {
      if (adapted[i].Data IS Data) release_filter_surface(Self, adapted[i].Surface);
      else {
         if (out != i) adapted[out] = adapted[i];
         ++out;
      }
   }
   adapted.resize(out);
}

//********************************************************************************************************************
// Consumes one planned use of a standard source, releasing its storage after the last use.

void consume_filter_source(extVectorFilter *Self, filter_standard_source &Source)
{
   if (not --Source.Consumers) {
      if (Source.View.Data) release_adapted_inputs(Self, Source.View.Data);
      Source.View = {};
      release_filter_surface(Self, Source.Surface);
   }
}

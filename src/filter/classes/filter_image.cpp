/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-CLASS-
ImageFX: Renders a bitmap or SVG image in the effect pipeline.

The ImageFX class will render a source image into a given rectangle within the current user coordinate system.  The
client has the option of providing a pre-allocated @Bitmap or the path to an image file as the source.

A pre-allocated bitmap is assigned to the #Bitmap field, or it can be created as a child of the uninitialised ImageFX.
The bitmap must be initialised before it is assigned, or before the ImageFX is initialised in the case of a child.
The default `IMAGE` mode requires 32 bits per pixel with an alpha channel.  The ImageFX keeps the bitmap alive
until it is replaced or the ImageFX is freed; an attempt to free it earlier is deferred.  Source images loaded from a
#Path are converted to the required format automatically.

The source can be replaced at any time, including after initialisation.  Setting #Path loads a new image file, and
setting #Bitmap binds a different bitmap.  A replacement that fails, for instance because the file cannot be read or
the current #ViewBox does not fit inside the new image, leaves the previous source active.  Use #Reload() to read
the file at #Path again after it has been modified on disk.

Changes to the pixels of a bound bitmap are not detected automatically.  Call Refresh() on the ImageFX after editing
the bitmap in place, so that buffered viewports that use the filter are redrawn.

Set #ViewBox to render a section of the bitmap, such as one cell of an image atlas.  The selected pixels are
fitted to the primitive subregion according to #AspectRatio, and resampling clamps to the edges of the section so
that neighbouring pixels do not bleed into the result.

Setting #OutputMode to `HEIGHT` produces a floating-point map for effects such as @TileFX and @LightingFX.
A `BMF::GREYSCALE` bitmap supplies its full 16-bit samples, including when loaded from a 16-bit greyscale PNG.
For other formats, #HeightChannel selects the stored channel to read, with red as the default.  Heights are
normalised to the range 0 to 1 for bitmap sources.  HDR SVG sources supply linear samples directly, including
values above 1.  Luminance uses the Rec. 709 coefficients.

ImageFX loads an SVG at its native size.  When a static SVG is enlarged, ImageFX renders it again at the
resolution required by the fitted image and the filter transform.  This preserves fine detail in vector artwork
and procedural materials.  An explicit #ViewBox selects pixels from the native image.  Animated documents and
filters with feedback also use the native image so that drawing the effect does not advance their state.

The path may carry document parameters as a query string, for example `weave.svg?seamless=1&colour=%23315e56`.
Set #SurfaceMap to use one of the document's surface maps, such as its unlit albedo or height field, in place of
its final image.  This allows a procedural material to be lit by the filter that uses it.

When the selected SVG output contains HDR colour, ImageFX retains straight linear floating-point samples.
An HDR @VectorFilter receives the full range.  An SDR filter receives clamped sRGB unless #OutputMode is
`HDR`, which preserves the full range for an individual input such as a @LightingFX.MatcapEffect environment.
The HDR source may occupy up to 256 MiB at 16 bytes per pixel.  An SVG that ends in an ordinary tone map
uses the same bitmap storage as other SDR images.

While the SVG parser builds a filter, ImageFX objects requesting the same static SVG path and query can share
the parsed document and its intermediate filter results.  Each selected map has separate pixels, crop and
sampling settings.  ImageFX retains the static document for subsequent draws.  Calling #Reload() or changing
#Path or #SurfaceMap opens a fresh document.

Technically the ImageFX object is represented by a new viewport, the bounds of which are defined by attributes `X`,
`Y`, `Width` and `Height`.  The placement and scaling of the referenced image is controlled by the #AspectRatio field.

-END-

*********************************************************************************************************************/

struct hdr_image_buffer {
   std::unique_ptr<float[]> Pixels;
   int Width = 0, Height = 0;

   const float * pixel(int X, int Y) const { return Pixels.get() + (Y * Width + X) * 4; }
};

struct magnified_svg_cache {
   kt::LocalResource Source;    // Owns the cached SDR bitmap, if any.
   objBitmap *Bitmap = nullptr;
   hdr_image_buffer HDR;
   int Width = 0, Height = 0;

   bool matches(int W, int H) const { return (Width IS W) and (Height IS H) and (Bitmap or HDR.Pixels); }
   void clear() {
      Source.reset();
      Bitmap = nullptr;
      HDR = {};
      Width = 0;
      Height = 0;
   }
};

class extImageFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::IMAGEFX;
   static constexpr CSTRING CLASS_NAME = "ImageFX";
   using create = kt::Create<extImageFX>;

   ARF AspectRatio = ARF::X_MID|ARF::Y_MID|ARF::MEET; // Aspect ratio flags.
   VSM ResampleMethod = VSM::BILINEAR; // Resample method.
   objBitmap *Bitmap = nullptr; // Bitmap containing source image data.
   FOM OutputMode = FOM::IMAGE;
   MCH HeightChannel = MCH::RED;
   VFM SurfaceMap = VFM::FINAL;
   hdr_image_buffer HDR;
   OBJECTPTR Source = nullptr;  // Owns an Image or an SDR SVG bitmap.
   std::string SourcePath;      // Path of the loaded file, as supplied by the client.
   bool BitmapPinned = false;  // True for a pinned child or external bitmap.
   view_box ViewBox { 0, 0, 0, 0 }; // Optional crop in bitmap pixels; zero size selects the whole bitmap.
   std::shared_ptr<filter_image_source> SVGSource; // Static document for higher resolution draws.
   magnified_svg_cache MagnifiedCache; // Last magnified raster, bounded by MAX_MAGNIFIED_CACHE_BYTES.
   std::optional<std::string> ImageHref; // Document-relative path supplied by the SVG parser.

   extImageFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS;
   }

   bool has_hdr_source() const { return HDR.Pixels != nullptr; }
   bool has_source() const { return Bitmap or has_hdr_source(); }
   int source_width() const { return Bitmap ? Bitmap->Width : HDR.Width; }
   int source_height() const { return Bitmap ? Bitmap->Height : HDR.Height; }

   ~extImageFX() {
      MagnifiedCache.clear();
      if (BitmapPinned) { Bitmap->unpin(true); BitmapPinned = false; }
      if (Source) FreeResource(Source);
   }
};

// Keep the replacement separate until it passes validation.  Only bitmap sources have an owning object.

struct image_file {
   OBJECTPTR Source = nullptr;
   objBitmap *Bitmap = nullptr;
   hdr_image_buffer HDR;
   std::shared_ptr<filter_image_source> SVGSource;
   bool StaticSVG = false;
};

static constexpr int MAX_SVG_SOURCE_SIZE = 16384; // Maximum dimension of an SVG source raster, in pixels.
static constexpr size_t MAX_CACHED_SVG_SOURCES = 4;
static constexpr size_t MAX_MAGNIFIED_CACHE_BYTES = 16 * 1024 * 1024; // Maximum retained magnified raster per ImageFX.

thread_local filter_image_source *glRenderingImageSource = nullptr;

//********************************************************************************************************************
// Keep the parsed scene for magnification and release the surfaces cached by its recent renders.

void filter_image_source::release_surfaces()
{
   kt::ScopedObjectLock<objSVG> svg(Document.get());
   if (not svg.granted()) return;

   for (auto id : RenderedFilters) {
      kt::ScopedObjectLock<extVectorFilter> filter(id);
      if ((not filter.granted()) or filter->Render or filter->Composing) continue;
      for (auto effect : filter->Effects) {
         effect->Target = nullptr;
         if (effect->classID() IS CLASSID::IMAGEFX) ((extImageFX *)effect)->MagnifiedCache.clear();
      }
      release_filter_surface(*filter, filter->LastOutput);
      trim_filter_surfaces(*filter, 0);
   }
   RenderedFilters.clear();
}

//********************************************************************************************************************

filter_image_sources::~filter_image_sources()
{
   for (auto &[path, source] : Documents) source->release_surfaces();
}

void filter_image_sources::remember(std::string_view Path, const std::shared_ptr<filter_image_source> &Source)
{
   if (Documents.size() >= MAX_CACHED_SVG_SOURCES) release(Documents.begin()->first);
   Documents.emplace(Path, Source);
}

void filter_image_sources::release(std::string_view Path)
{
   if (auto it = Documents.find(Path); it != Documents.end()) {
      it->second->release_surfaces();
      Documents.erase(it);
   }
}

//********************************************************************************************************************
// Populate native dimensions and available maps using the same defaults as SVG.SaveImage().

static ERR populate_filter_svg_source(objSVG *Document, std::string_view Path, filter_image_source &Source)
{
   kt::Log log(__FUNCTION__);

   if (auto error = Document->getAvailableMaps(Source.Available); error != ERR::Okay) return error;

   objVectorViewport *view = nullptr;
   if ((Document->getViewport(view) != ERR::Okay) or (not view)) return log.warning(ERR::NoData);

   double width = 0, height = 0;
   Unit view_width(0), view_height(0);
   if (view->getWidth(view_width) IS ERR::Okay) width = view_width;
   if (view->getHeight(view_height) IS ERR::Okay) height = view_height;
   if (not (width > 0)) view->getViewWidth(width);
   if (not (height > 0)) view->getViewHeight(height);
   if (not (width > 0)) width = 1920; // Also rejects NaN
   if (not (height > 0)) height = 1080;

   if ((width > MAX_SVG_SOURCE_SIZE) or (height > MAX_SVG_SOURCE_SIZE)) {
      log.warning("SVG '%.*s' is too large to render (%gx%g).", int(Path.size()), Path.data(), width, height);
      return ERR::OutOfRange;
   }

   Source.Width = int(std::ceil(width));
   Source.Height = int(std::ceil(height));
   Source.Shareable = defined(Document->Flags, SVF::STATIC);
   return ERR::Okay;
}

static ERR open_filter_svg(std::string_view Path, filter_image_source &Source)
{
   kt::Log log(__FUNCTION__);

   kt::Create<objSVG> svg({ fl::Path(Path) }, NF::UNTRACKED);
   if (not svg.ok()) return log.warning(ERR::CreateObject);
   if (auto error = populate_filter_svg_source(*svg, Path, Source); error != ERR::Okay) return error;

   log.detail("ImageFX opened SVG #%d '%.*s'.", svg->UID, int(Path.size()), Path.data());
   Source.Document.reset(svg.detach()->UID);
   return ERR::Okay;
}

//********************************************************************************************************************
// Registers an SVG document already opened by the SVG parser so feImage reuses it without re-parsing.

ERR share_filter_svg(extVectorFilter *Filter, objSVG *Document)
{
   if ((not Filter) or (not Filter->ImageSources) or (not Document)) return ERR::Args;
   if ((Document->Flags & SVF::STATIC) IS SVF::NIL) return ERR::NoSupport;

   std::string_view doc_path;
   if ((Document->getPath(doc_path) != ERR::Okay) or doc_path.empty()) return ERR::FieldNotSet;

   auto &sources = *Filter->ImageSources;
   if (sources.Documents.contains(doc_path)) return ERR::AlreadyDefined;

   auto source = std::make_shared<filter_image_source>();
   if (auto error = populate_filter_svg_source(Document, doc_path, *source); error != ERR::Okay) return error;

   // The parser and the consuming effects can both release the source independently of the filter's lifetime.
   if (auto error = SetOwner(Document, (OBJECTPTR)CurrentTask()); error != ERR::Okay) return error;
   source->Document.reset(Document->UID);
   sources.remember(doc_path, source);
   return ERR::Okay;
}

//********************************************************************************************************************
// A source can supply several maps, but each consumer owns its rendered pixels.

static ERR render_filter_svg(filter_image_source &Source, VFM Map, int Width, int Height, image_file &File)
{
   kt::Log log(__FUNCTION__);

   const auto mode = Map IS VFM::FINAL ? SVGM::FINAL : SVGM(Map);
   if ((Source.Available & mode) IS SVGM::NIL) return ERR::NoSupport;
   kt::ScopedObjectLock<objSVG> svg(Source.Document.get());
   if (not svg.granted()) return svg.error;
   if (auto error = svg->setOutputMode(mode); error != ERR::Okay) return error;

   // Only the host exports normals in the application convention.
   auto &internal = ((extVectorScene *)svg->Scene)->InternalNormalMap;
   const auto previous = std::exchange(internal, Map IS VFM::NORMAL);
   auto previous_source = std::exchange(glRenderingImageSource, &Source);
   auto restore = kt::Defer([&] {
      glRenderingImageSource = previous_source;
      internal = previous;
   });

   if (defined(svg->Flags, SVF::HDR)) {
      const size_t count = size_t(Width) * Height * 4;
      if (count > MAX_FILTER_SURFACE_BYTES / sizeof(float)) return log.warning(ERR::OutOfRange);

      std::unique_ptr<float[]> pixels(new (std::nothrow) float[count]);
      if (not pixels) return log.warning(ERR::AllocMemory);
      hdr_target target { pixels.get(), Width, Height, Width * 4, 0, 0, { 0, 0, Width, Height } };
      if (auto error = render_document_hdr(*svg, target); error != ERR::Okay) return log.warning(error);
      File.HDR = { std::move(pixels), Width, Height };
      File.StaticSVG = defined(svg->Flags, SVF::STATIC);
      log.detail("ImageFX rendered SVG #%d map=%d HDR bytes=%zu.", svg->UID, int(Map), count * sizeof(float));
      return ERR::Okay;
   }

   auto bitmap = objBitmap::create::local(fl::Width(Width), fl::Height(Height), fl::BitsPerPixel(32),
      fl::Flags(BMF::ALPHA_CHANNEL));
   if (not bitmap) return log.warning(ERR::CreateObject);

   // BMF::CLEAR uses an opaque background.  Leave unpainted SVG pixels transparent.
   gfx::DrawRectangle(bitmap, 0, 0, Width, Height, 0, BAF::FILL);

   if (auto error = svg->render(bitmap, 0, 0, Width, Height); error != ERR::Okay) {
      FreeResource(bitmap);
      return log.warning(error);
   }

   log.detail("ImageFX rendered SVG #%d map=%d.", svg->UID, int(Map));
   File = { bitmap, bitmap };
   File.StaticSVG = defined(svg->Flags, SVF::STATIC);
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR load_filter_svg(extVectorFilter *Filter, std::string_view Path, VFM Map, image_file &File)
{
   auto sources = Filter ? Filter->ImageSources.get() : nullptr;
   std::shared_ptr<filter_image_source> source;
   if (sources) {
      auto it = sources->Documents.find(Path);
      if (it != sources->Documents.end()) source = it->second;
   }

   if (not source) {
      source = std::make_shared<filter_image_source>();
      auto error = open_filter_svg(Path, *source);
      if (error != ERR::Okay) return error;

      // Keep a successful open even if this preference was unavailable.
      if (sources and source->Shareable) sources->remember(Path, source);
   }

   // The native pixels remain available to Bitmap and ViewBox regardless of the draw resolution.
   auto error = render_filter_svg(*source, Map, source->Width, source->Height, File);
   if ((error IS ERR::Okay) and File.StaticSVG) {
      if ((not sources) or (not source->Shareable)) source->release_surfaces();
      File.SVGSource = source;
   }
   return error;
}

//********************************************************************************************************************
// Loads an image file in the format that Mode requires.  Surface maps are only available from SVG documents.

static ERR load_filter_image(extVectorFilter *Filter, std::string_view Path, FOM Mode, VFM Map, image_file &File)
{
   if (filter_svg_file(Path.substr(0, filter_file_length(Path)))) return load_filter_svg(Filter, Path, Map, File);
   if (Map != VFM::FINAL) return ERR::NoSupport;

   objImage *image;
   if (Mode IS FOM::HEIGHT) {
      image = objImage::create::local(fl::Path(Path), fl::Flags(PCF::FORCE_ALPHA_32|PCF::RAW_SAMPLES));
   }
   else image = objImage::create::local(fl::Path(Path), fl::BitsPerPixel(32), fl::Flags(PCF::FORCE_ALPHA_32));

   if (not image) return ERR::CreateObject;
   File = { image, image->Bitmap };
   return ERR::Okay;
}

//********************************************************************************************************************
// Converts a view box to whole pixels within the source.  An unset rectangle selects the entire image.

static ERR image_crop(const view_box &Rect, int Width, int Height, TClipRectangle<int> &Crop)
{
   if (not has_view_box(Rect)) {
      Crop = TClipRectangle<int>(0, 0, Width, Height);
      return ERR::Okay;
   }

   const double right = Rect[VB_X] + Rect[VB_WIDTH], bottom = Rect[VB_Y] + Rect[VB_HEIGHT];
   if ((Rect[VB_X] < 0) or (Rect[VB_Y] < 0) or (right > Width) or (bottom > Height)) {
      return ERR::OutOfRange;
   }

   Crop = TClipRectangle<int>(int(Rect[VB_X]), int(Rect[VB_Y]), int(right), int(bottom));
   return ERR::Okay;
}

//********************************************************************************************************************
// Checks that a bitmap can supply the active output mode and contains the current view box.

static ERR check_image_bitmap(extImageFX *Self, objBitmap *Bitmap, FOM Mode)
{
   kt::Log log(__FUNCTION__);

   if (not Bitmap->initialised()) return log.warning(ERR::NotInitialised);

   if ((Mode != FOM::HEIGHT) and (Bitmap->BytesPerPixel != 4)) {
      log.warning("The source bitmap #%d has %d bytes per pixel; 4 are required.", Bitmap->UID, Bitmap->BytesPerPixel);
      return ERR::InvalidValue;
   }

   TClipRectangle<int> crop;
   return image_crop(Self->ViewBox, Bitmap->Width, Bitmap->Height, crop);
}

//********************************************************************************************************************
// A loaded file owns its bitmap.  Pin a client bitmap until it is replaced.  An empty file clears the image.

static void replace_image_source(extImageFX *Self, image_file File)
{
   const bool pin = File.Bitmap and not File.Source;
   if (pin) File.Bitmap->pin();
   auto old_bitmap = std::exchange(Self->Bitmap, File.Bitmap);
   auto old_pinned = std::exchange(Self->BitmapPinned, pin);
   auto old_source = std::exchange(Self->Source, File.Source);

   const bool was_hdr = Self->has_hdr_source();
   Self->HDR = std::move(File.HDR);
   Self->SVGSource = std::move(File.SVGSource);
   Self->MagnifiedCache.clear();
   if (Self->Filter and (Self->OutputMode IS FOM::IMAGE) and (was_hdr != Self->has_hdr_source())) {
      Self->Filter->GraphRevision++;
   }

   effect_modified(Self);
   if (old_pinned) old_bitmap->unpin(true);
   if (old_source) FreeResource(old_source);
}

//********************************************************************************************************************
// Path may refer to Self->SourcePath, so it is copied before the source is replaced.

static ERR replace_image_file(extImageFX *Self, std::string_view Path, FOM Mode, VFM Map)
{
   std::string path(Path);
   image_file file;
   auto filter = Self->initialised() ? nullptr : Self->Filter;
   if (auto error = load_filter_image(filter, path, Mode, Map, file); error != ERR::Okay) return error;

   if (file.HDR.Pixels) {
      TClipRectangle<int> crop;
      if (auto error = image_crop(Self->ViewBox, file.HDR.Width, file.HDR.Height, crop); error != ERR::Okay) {
         return error;
      }
   }
   else if (auto error = check_image_bitmap(Self, file.Bitmap, Mode); error != ERR::Okay) {
      FreeResource(file.Source);
      return error;
   }

   replace_image_source(Self, std::move(file));
   Self->SourcePath = std::move(path);
   return ERR::Okay;
}

//********************************************************************************************************************
// Read one height sample.  The caller clamps taps to the selected view box.

static double image_height_sample(objBitmap &Bitmap, MCH Channel, int X, int Y)
{
   if ((Bitmap.Flags & BMF::GREYSCALE) != BMF::NIL) {
      uint16_t sample;
      std::memcpy(&sample, Bitmap.Data + std::ptrdiff_t(Y) * Bitmap.LineWidth + std::ptrdiff_t(X) * 2, sizeof(sample));
      return sample * (1.0 / 65535.0);
   }

   RGB8 pixel {};
   Bitmap.ReadUCRPixel(&Bitmap, X, Y, &pixel);
   switch (Channel) {
      case MCH::GREEN: return pixel.Green * (1.0 / 255.0);
      case MCH::BLUE:  return pixel.Blue * (1.0 / 255.0);
      case MCH::ALPHA: return (Bitmap.Flags & BMF::ALPHA_CHANNEL) != BMF::NIL ? pixel.Alpha * (1.0 / 255.0) : 1.0;
      case MCH::LUMINANCE:
         return (0.2126 * pixel.Red + 0.7152 * pixel.Green + 0.0722 * pixel.Blue) * (1.0 / 255.0);
      default: return pixel.Red * (1.0 / 255.0);
   }
}

//********************************************************************************************************************
// SVG.Render scales uniformly.  Sample at the larger axis scale after aspect fitting and the
// active step transform, including rotation and resolution scaling.  Keep native samples for
// reductions, pixel atlas crops and magnifications beyond the source allocation limits.

static ERR magnify_filter_svg(extImageFX *Self, image_file &File, objBitmap *&Bitmap, const hdr_image_buffer *&HDR)
{
   auto source = Self->SVGSource;
   agg::trans_affine forward, inverse;
   auto error = filter_image_transform(Self, source->Width, source->Height, Self->AspectRatio, forward, inverse);
   if (error IS ERR::NothingDone) return ERR::Okay;
   if (error != ERR::Okay) return error;

   const double scale = std::max(std::hypot(forward.sx, forward.shy), std::hypot(forward.shx, forward.sy));
   if ((not std::isfinite(scale)) or (scale <= 1)) {
      Self->MagnifiedCache.clear();
      return ERR::Okay;
   }

   const double width = std::round(source->Width * scale), height = std::round(source->Height * scale);
   if ((width IS source->Width) and (height IS source->Height)) {
      Self->MagnifiedCache.clear();
      return ERR::Okay;
   }
   const size_t pixel_size = Self->has_hdr_source() ? 4 * sizeof(float) : 4;
   if ((width > MAX_SVG_SOURCE_SIZE) or (height > MAX_SVG_SOURCE_SIZE) or
       (width * height > MAX_FILTER_SURFACE_BYTES / pixel_size)) {
      Self->MagnifiedCache.clear();
      return ERR::Okay;
   }

   const int target_w = int(width), target_h = int(height);
   if (Self->MagnifiedCache.matches(target_w, target_h)) {
      Bitmap = Self->MagnifiedCache.Bitmap;
      HDR = &Self->MagnifiedCache.HDR;
      return ERR::Okay;
   }

   // Drop any stale magnified raster before allocating the new target.
   Self->MagnifiedCache.clear();

   // Defer surface release until the enclosing filter pass finishes so sibling maps share step caches.
   auto render = Self->Filter ? Self->Filter->Render : nullptr;
   if (render) {
      auto &magnified = render->MagnifiedSources;
      if (std::ranges::find(magnified, source) IS magnified.end()) {
         if (magnified.size() >= MAX_CACHED_SVG_SOURCES) {
            magnified.front()->release_surfaces();
            magnified.erase(magnified.begin());
         }
         magnified.push_back(source);
      }
   }

   error = render_filter_svg(*source, Self->SurfaceMap, target_w, target_h, File);
   if (not render) source->release_surfaces();
   if (error != ERR::Okay) return error;

   const size_t bytes = size_t(target_w) * target_h * (File.HDR.Pixels ? 4 * sizeof(float) : 4);
   if (bytes <= MAX_MAGNIFIED_CACHE_BYTES) {
      if (File.Source) {
         Self->MagnifiedCache.Source.reset(File.Source->UID);
         File.Source = nullptr;
      }
      Self->MagnifiedCache.Bitmap = std::exchange(File.Bitmap, nullptr);
      Self->MagnifiedCache.HDR = std::move(File.HDR);
      Self->MagnifiedCache.Width = target_w;
      Self->MagnifiedCache.Height = target_h;
      Bitmap = Self->MagnifiedCache.Bitmap;
      HDR = &Self->MagnifiedCache.HDR;
   }
   else {
      Bitmap = File.Bitmap;
      HDR = &File.HDR;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR draw_image_height(extImageFX *Self, const TClipRectangle<int> &Crop, objBitmap *Bitmap,
   const hdr_image_buffer &HDR)
{
   if (HDR.Pixels) {
      filter_map_view map;
      map.Contract.XChannel = map_channel(Self->HeightChannel);
      return render_scalar_to_filter(Self, Crop.width(), Crop.height(), Self->AspectRatio, Self->ResampleMethod,
         false, [&](int X, int Y) {
            return double(map.hdr_sample(HDR.pixel(Crop.left + X, Crop.top + Y))[0]);
         });
   }

   // Greyscale taps read the locked bitmap's memory directly.  Keep driver pixel callbacks on the calling thread.
   const bool parallel = (Bitmap->Flags & BMF::GREYSCALE) != BMF::NIL;
   return render_scalar_to_filter(Self, Crop.width(), Crop.height(), Self->AspectRatio, Self->ResampleMethod, true,
      [&](int X, int Y) {
         return image_height_sample(*Bitmap, Self->HeightChannel, Crop.left + X, Crop.top + Y);
      }, parallel);
}

/*********************************************************************************************************************
-ACTION-
Draw: Render the effect to the target surface.
-END-
*********************************************************************************************************************/

static ERR IMAGEFX_Draw(extImageFX *Self, struct acDraw *Args)
{
   const auto step = active_filter_step(Self);
   if (not step) return ERR::InvalidState;
   if (not Self->has_source()) return ERR::Okay; // A missing source produces transparent pixels.

   const bool cropped = has_view_box(Self->ViewBox);
   image_file enlarged;
   objBitmap *bitmap = Self->Bitmap;
   const hdr_image_buffer *hdr = &Self->HDR;
   if (Self->SVGSource and not cropped) {
      if (auto error = magnify_filter_svg(Self, enlarged, bitmap, hdr); error != ERR::Okay) return error;
   }
   else Self->MagnifiedCache.clear();
   auto release = kt::Defer([&]() { if (enlarged.Source) FreeResource(enlarged.Source); });

   std::optional<ScopedObjectAccess> access;
   if (bitmap and (not access.emplace(bitmap).granted())) return access->error;

   // The bitmap can be resized after the crop was validated, so the crop is checked on every draw.

   TClipRectangle<int> crop;
   const int width = bitmap ? bitmap->Width : hdr->Width, height = bitmap ? bitmap->Height : hdr->Height;
   if (auto error = image_crop(Self->ViewBox, width, height, crop); error != ERR::Okay) return error;

   if (Self->OutputMode IS FOM::HEIGHT) return draw_image_height(Self, crop, bitmap, *hdr);
   if (hdr->Pixels or (step->Format IS filter_surface_format::RGBA_F32)) {
      filter_surface_view source;
      if (bitmap) source = filter_view(*Self->Filter->Render, bitmap);
      else {
         source = { .Data = (const uint8_t *)hdr->Pixels.get(), .Width = width, .Height = height,
            .Stride = width * 16, .Encoding = CS::LINEAR_RGB, .Format = filter_surface_format::RGBA_F32 };
      }
      source.Valid = crop;
      return render_hdr_to_filter(Self, source, Self->AspectRatio, Self->ResampleMethod);
   }

   return render_to_filter(Self, bitmap, Self->AspectRatio, Self->ResampleMethod, cropped ? &crop : nullptr);
}

//********************************************************************************************************************
// A source is optional at this stage; one can be assigned to Bitmap or Path after initialisation.  A child
// bitmap is only validated here because it is attached before its own initialisation.

static ERR IMAGEFX_Init(extImageFX *Self)
{
   if (not Self->Bitmap) return ERR::Okay; // Float sources are validated when the file is loaded.

   if (auto error = check_image_bitmap(Self, Self->Bitmap, Self->OutputMode); error != ERR::Okay) {
      if (Self->BitmapPinned) { Self->Bitmap->unpin(); Self->BitmapPinned = false; }
      Self->Bitmap = nullptr;
      return error;
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// If the client attaches a bitmap as a child of our object, we use it as the primary image source.

static ERR IMAGEFX_NewChild(extImageFX *Self, struct acNewChild *Args)
{
   kt::Log log;
   if (Args->Object->classID() IS CLASSID::BITMAP) {
      // The SVG renderer's local bitmap is bound only after rendering and crop validation succeed.
      if (Args->Object->defined(NF::LOCAL)) return ERR::Okay;
      if (Self->SurfaceMap != VFM::FINAL) return ERR::UnsupportedOwner;

      if (Self->initialised() or Self->has_source()) log.warning(ERR::AlreadyDefined);
      else {
         Self->Bitmap = (objBitmap *)Args->Object;
         Self->Bitmap->pin();
         Self->BitmapPinned = true;
      }
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
AspectRatio: SVG compliant aspect ratio settings.
Lookup: ARF

Controls how the source image, or the section of it selected by #ViewBox, is aligned and scaled to fit the
primitive subregion.  The default is `X_MID|Y_MID|MEET`.

*********************************************************************************************************************/

static ERR IMAGEFX_SET_AspectRatio(extImageFX *Self, ARF Value)
{
   Self->AspectRatio = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Bitmap: The @Bitmap being used as the image source.

Reading the Bitmap field returns the @Bitmap that is being used as the image source.  For an SVG loaded from
#Path it returns the native bitmap even when the effect draws at a higher resolution.  An HDR SVG source returns
`NULL` because ImageFX keeps only its floating-point pixels.

Writing to the Bitmap field replaces the current source with a client-supplied @Bitmap.  The field can be set before
or after initialisation, and buffered viewports that use the filter are redrawn on their next draw.  Any image
previously loaded from #Path is released, and #Path reads as empty from then on.

The ImageFX pins the bitmap so that it remains valid while it is the source.  An attempt to free the bitmap in the
meantime is deferred until it is replaced or the ImageFX is freed.  The ImageFX does not detect changes to the
bitmap's pixels; call Refresh() after editing them.

*********************************************************************************************************************/

static ERR IMAGEFX_SET_Bitmap(extImageFX *Self, objBitmap *Value)
{
   if (not Value) return ERR::InvalidValue;
   if (Value->classID() != CLASSID::BITMAP) return ERR::WrongClass;
   if (Value IS Self->Bitmap) return ERR::Okay;
   if (Self->SurfaceMap != VFM::FINAL) return ERR::NoSupport;
   if (auto error = check_image_bitmap(Self, Value, Self->OutputMode); error != ERR::Okay) return error;

   replace_image_source(Self, { nullptr, Value });
   Self->SourcePath.clear();
   Self->ImageHref.reset();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
HeightChannel: Selects the stored channel to read in height mode.
Lookup: MCH

A 16-bit greyscale bitmap supplies its grey samples regardless of this setting.  For other bitmaps, alpha reads
as 1 when the bitmap has no alpha channel.

*********************************************************************************************************************/

static ERR IMAGEFX_SET_HeightChannel(extImageFX *Self, MCH Value)
{
   if ((Value < MCH::RED) or (Value > MCH::LUMINANCE)) return ERR::InvalidValue;
   Self->HeightChannel = Value;
   effect_modified(Self);
   return ERR::Okay;
}

//********************************************************************************************************************
// The SVG reference is retained even when its selected map is unavailable.

static ERR IMAGEFX_GET_ImageHref(extImageFX *Self, std::string_view &Value)
{
   if (not Self->ImageHref) return ERR::FieldNotSet;
   Value = *Self->ImageHref;
   return ERR::Okay;
}

static ERR IMAGEFX_SET_ImageHref(extImageFX *Self, const std::string_view &Value)
{
   if (Value.empty() and Self->has_source()) {
      replace_image_source(Self, {});
      Self->SourcePath.clear();
   }
   Self->ImageHref = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
OutputMode: Selects image, HDR colour or height output.
Lookup: FOM

Set this field before initialisation.  The default `IMAGE` mode follows the filter precision for HDR SVG sources.
`HDR` always produces linear floating-point colour, decoding bitmap samples as needed.
`HEIGHT` reads the channel selected by #HeightChannel.

*********************************************************************************************************************/

static ERR IMAGEFX_SET_OutputMode(extImageFX *Self, FOM Value)
{
   if ((Value != FOM::IMAGE) and (Value != FOM::HEIGHT) and (Value != FOM::HDR)) return ERR::InvalidValue;
   if (Self->initialised()) return ERR::Immutable;
   if (Value IS Self->OutputMode) return ERR::Okay;

   // Only raster files need a different decode for height samples.  Reuse a rendered SVG in every mode.

   const std::string_view path = Self->SourcePath;
   const bool change_decode = (Value IS FOM::HEIGHT) != (Self->OutputMode IS FOM::HEIGHT);
   if (change_decode and (not path.empty()) and (not filter_svg_file(path.substr(0, filter_file_length(path))))) {
      if (auto error = replace_image_file(Self, Self->SourcePath, Value, Self->SurfaceMap); error != ERR::Okay) {
         return error;
      }
   }

   Self->OutputMode = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Path: Path to an image file supported by the @Image class.

Setting the Path loads the referenced file as the image source, replacing any existing source.  The path can be set
before or after initialisation.  The image is converted to the format that #OutputMode requires.

A path that names an SVG document may be followed by a query string of document parameters, for example
`tile.svg?colour=red&size=2`.  The selected #SurfaceMap follows the same sizing rules as the final image.

Reading the Path returns an empty string if the source is a client bitmap.  SVG export requires a path relative to
the document folder.

*********************************************************************************************************************/

static ERR IMAGEFX_GET_Path(extImageFX *Self, std::string_view &Value)
{
   Value = Self->SourcePath;
   return ERR::Okay;
}

static ERR IMAGEFX_SET_Path(extImageFX *Self, const std::string_view &Value)
{
   if (Value.empty()) return ERR::InvalidValue;
   if (auto error = replace_image_file(Self, Value, Self->OutputMode, Self->SurfaceMap); error != ERR::Okay) {
      return error;
   }
   Self->ImageHref.reset();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
SurfaceMap: Selects a surface map of an SVG source in place of its final image.
Lookup: VFM

A surface texture written in SVG can declare the intermediate results of its filter, such as its unlit albedo and
height field, as surface maps (see the `xvg:maps` element of the XVG reference).  Setting SurfaceMap renders the
selected map of the SVG document at #Path instead of its final image.  The filter that uses the ImageFX can then
apply its own lighting to the material, rather than receiving an image that has been lit once already.

The default, `FINAL`, renders the complete document.  Scalar maps such as `BUMP`, `AO` and `ROUGHNESS` are rendered
as opaque greyscale.  Combine them with an #OutputMode of `HEIGHT` to use them as floating-point fields; their
precision is limited to 8 bits per sample.  With #OutputMode set to `IMAGE`, a `NORMAL` map keeps its signed
byte encoding and downward Y axis through @LookupFX and @TileFX, including in HDR filters.

The field can be set before or after #Path.  If a source has already been loaded from #Path, it is rendered again
with the new map.  A map other than `FINAL` is rejected with `ERR::NoSupport` if the source is not an SVG document,
or if the document does not provide that map.  The previous setting and source are then retained.

In SVG, the equivalent attribute is `xvg:map` on the `feImage` element, with values such as `diffuse` and `bump`.
An optional `xvg:outputMap` child names additional results.  Each name creates a separate ImageFX with the
same placement.  A missing additional map supplies transparent black.

*********************************************************************************************************************/

static ERR IMAGEFX_SET_SurfaceMap(extImageFX *Self, VFM Value)
{
   constexpr auto &maps = filter_map_bindings::Modes;
   if ((Value != VFM::FINAL) and (std::ranges::find(maps, Value) IS maps.end())) return ERR::InvalidValue;
   if (Value IS Self->SurfaceMap) return ERR::Okay;

   if (not Self->SourcePath.empty()) {
      if (auto error = replace_image_file(Self, Self->SourcePath, Self->OutputMode, Value); error != ERR::Okay) {
         return error;
      }
   }
   else if (Self->Bitmap and (Value != VFM::FINAL)) return ERR::NoSupport; // A client bitmap has no maps
   else effect_modified(Self);

   if (Self->Filter and (Self->OutputMode IS FOM::IMAGE) and
       ((Self->SurfaceMap IS VFM::NORMAL) != (Value IS VFM::NORMAL))) Self->Filter->GraphRevision++;
   Self->SurfaceMap = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
Reload: Reloads the image file referenced by #Path.

Reload reads the file at #Path again and replaces the current image with its new content.  Use it when the file has
been modified since it was loaded.  The #ViewBox, #OutputMode, #SurfaceMap and the document-relative reference
used for SVG export are retained.

If the file cannot be loaded, or the #ViewBox does not fit inside the new image, the previous image remains active.

-RESULT-
Okay:
FieldNotSet: The source is not a file, either because #Path has not been set or because a bitmap was assigned to #Bitmap.
CreateObject: The file could not be loaded.
InvalidValue: The image format is not supported by the #OutputMode.
OutOfRange: The #ViewBox does not fit inside the reloaded image.

-END-

*********************************************************************************************************************/

static ERR IMAGEFX_Reload(extImageFX *Self, APTR Void)
{
   if (Self->SourcePath.empty()) return ERR::FieldNotSet;
   return replace_image_file(Self, Self->SourcePath, Self->OutputMode, Self->SurfaceMap);
}

/*********************************************************************************************************************

-ACTION-
Refresh: Redraws filter clients after the pixels of the source bitmap are changed.

The ImageFX cannot detect edits to the pixels of its source @Bitmap.  Call Refresh after editing them so that
buffered viewports that use the filter discard their cached content.  Changes to the fields of the ImageFX are
detected automatically and do not need a Refresh.

If the Bitmap came from an SVG, subsequent draws use its edited pixels at all sizes.  Use #Reload() to restore
the original source and resume rendering the SVG at higher resolutions.

Refresh does not read the source file again; use #Reload() for that.  It also does not schedule drawing.
-END-
*********************************************************************************************************************/

static ERR IMAGEFX_Refresh(extImageFX *Self, APTR Void)
{
   if (Self->Bitmap) Self->SVGSource.reset();
   Self->MagnifiedCache.clear();
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ViewBox: Selects a section of the source bitmap, in pixels.

By default the entire source bitmap is rendered.  Set ViewBox to an array of four values, `{ x, y, width, height }`,
to render only a section of it, such as one cell of an image atlas.  The section is fitted to the primitive subregion
according to #AspectRatio, as if it were the whole image.  Unlike the `viewBox` of an SVG viewport, the section is a
strict crop: resampling clamps to its edges, so pixels outside of it never contribute to the result.

All values must be whole numbers, the width and height must be greater than zero, and the rectangle must lie inside
the current source bitmap if one is set.  Otherwise the new value is rejected with `ERR::OutOfRange` and the current
rectangle is retained.  An array that does not have four values is rejected with `ERR::InvalidValue`.

Set an empty array, or a zero width and height, to clear the rectangle.  Reading the field returns an empty array
when no rectangle is set.

If the source bitmap shrinks after the rectangle is set so that it no longer fits, drawing the effect fails with
`ERR::OutOfRange`.

In SVG, the equivalent attribute is `xvg:viewBox="x y width height"` on the `feImage` element.

*********************************************************************************************************************/

static ERR IMAGEFX_GET_ViewBox(extImageFX *Self, std::span<double> &Array)
{
   Array = view_box_field(Self->ViewBox);
   return ERR::Okay;
}

static ERR IMAGEFX_SET_ViewBox(extImageFX *Self, std::span<const double> &Array)
{
   view_box rect;
   if (auto error = read_view_box(Array, rect); error != ERR::Okay) return error;

   if (has_view_box(rect)) {
      for (double value : rect) {
         if (std::trunc(value) != value) return ERR::OutOfRange;
      }

      if (Self->has_source()) {
         TClipRectangle<int> crop;
         auto error = image_crop(rect, Self->source_width(), Self->source_height(), crop);
         if (error != ERR::Okay) return error;
      }
   }

   Self->ViewBox = rect;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
ResampleMethod: The resample algorithm to use for transforming the source image.

!VSM

*********************************************************************************************************************/

static ERR IMAGEFX_SET_ResampleMethod(extImageFX *Self, VSM Value)
{
   Self->ResampleMethod = Value;
   effect_modified(Self);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
XMLDef: Describes the primitive using the @FilterEffect.XMLDef format.
-END-

*********************************************************************************************************************/

ERR image_xml(const extFilterEffect &Base, filter_xml_element &Element)
{
   auto &Effect = (extImageFX &)Base;
   std::string_view reference;
   if (Effect.ImageHref) reference = *Effect.ImageHref;
   else {
      if (auto error = IMAGEFX_GET_Path(&Effect, reference); error != ERR::Okay) return error;
   }

   // An empty parser reference is a transparent primitive.  A client bitmap has no exportable reference.
   if (reference.empty() and not Effect.ImageHref) return ERR::NoSupport;
   if (not reference.empty() and (not safe_filter_path(reference) or reference.starts_with('#'))) {
      return ERR::NoSupport;
   }

   Element.Name = "feImage";
   Element.attribute("href", reference);
   write_filter_xml_aspect(Element, Effect.AspectRatio);
   write_filter_xml_view_box(Element, Effect.ViewBox);

   if (Effect.ResampleMethod IS VSM::LANCZOS) Element.attribute("image-rendering", "optimizeQuality");
   else write_filter_xml_resampling(Element, Effect.ResampleMethod);

   if (Effect.OutputMode IS FOM::HEIGHT) Element.attribute("xvg:outputMode", "height");
   else if (Effect.OutputMode IS FOM::HDR) Element.attribute("xvg:outputMode", "hdr");
   write_filter_xml_channel(Element, "xvg:heightChannel", Effect.HeightChannel);
   if (Effect.SurfaceMap != VFM::FINAL) {
      std::string map = filter_xml_map_name(Effect.SurfaceMap);
      if (not Effect.has_source()) map += " none";
      Element.attribute("xvg:map", map);
   }
   return ERR::Okay;
}

//********************************************************************************************************************

#include "filter_image_def.c"

static const FieldArray clImageFXFields[] = {
   { "AspectRatio",    FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, IMAGEFX_SET_AspectRatio, &clAspectRatio },
   { "ResampleMethod", FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, IMAGEFX_SET_ResampleMethod, &clImageFXVSM },
   { "Bitmap",         FDF_OBJECT|FDF_RW, nullptr, IMAGEFX_SET_Bitmap, CLASSID::BITMAP },
   { "OutputMode",     FDF_INT|FDF_LOOKUP|FDF_RI, nullptr, IMAGEFX_SET_OutputMode, &clImageFXFOM },
   { "HeightChannel",  FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, IMAGEFX_SET_HeightChannel, &clImageFXMCH },
   { "SurfaceMap",     FDF_INT|FDF_LOOKUP|FDF_RW, nullptr, IMAGEFX_SET_SurfaceMap, &clImageFXVFM },
   { "Path",           FDF_VIRTUAL|FDF_CPPSTRING|FDF_RW, IMAGEFX_GET_Path, IMAGEFX_SET_Path },
   { "ViewBox",        FDF_VIRTUAL|FDF_ARRAY|FDF_DOUBLE|FDF_RW|FDF_PURE, IMAGEFX_GET_ViewBox, IMAGEFX_SET_ViewBox },
   { "XMLDef",         FDF_VIRTUAL|FDF_CPPSTRING|FDF_STORE|FDF_R|FDF_PURE, FILTEREFFECT_GET_XMLDef },
   { "ImageHref",      FDF_VIRTUAL|FDF_SYSTEM|FDF_CPPSTRING|FDF_RW, IMAGEFX_GET_ImageHref, IMAGEFX_SET_ImageHref },
   END_FIELD
};

//********************************************************************************************************************

ERR init_imagefx(OBJECTPTR &Class)
{
   Class = objMetaClass::create::global(
      fl::BaseClassID(CLASSID::FILTEREFFECT),
      fl::ClassID(CLASSID::IMAGEFX),
      fl::Name("ImageFX"),
      fl::Category(CCF::GRAPHICS),
      fl::Actions(clImageFXActions),
      fl::Methods(clImageFXMethods),
      fl::Fields(clImageFXFields),
      fl::Size(sizeof(extImageFX)),
      fl::Path(MOD_PATH));

   return Class ? ERR::Okay : ERR::AddClass;
}

//********************************************************************************************************************

filter_operation describe_imagefx(const extFilterEffect *Effect)
{
   using enum filter_surface_format;
   const auto self = (const extImageFX *)Effect;
   const bool hdr = self->OutputMode IS FOM::HDR;
   const bool normal = (self->SurfaceMap IS VFM::NORMAL) and (self->OutputMode IS FOM::IMAGE);
   return {
      .Inputs = filter_inputs::GENERATOR,
      .Format = hdr ? RGBA_F32 : (self->OutputMode IS FOM::HEIGHT ? SCALAR_F32 : RGBA8),
      .SupportsHDR = (self->OutputMode IS FOM::IMAGE) and (not normal) and self->has_hdr_source(),
      .ExplicitColourFormat = hdr,
      .NormalMap = normal
   };
}

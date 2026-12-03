// Shared helpers for transforms, bitmap rendering and region mapping.  Part of the filter.cpp unity build.

//********************************************************************************************************************
// Runs Function(StartY, EndY) over Height rows, in parallel where the image is large enough to benefit.

template <class FUNCTION>
static void composite_rows(int Width, int Height, const FUNCTION &Function)
{
   constexpr size_t MIN_PIXELS_PER_WORKER = 32 * 1024;
   constexpr int MIN_ROWS_PER_WORKER = 4;
   if ((Width <= 0) or (Height <= 0)) return;

   const size_t blocks = std::min(size_t(Height / MIN_ROWS_PER_WORKER),
      (size_t(Width) * Height) / MIN_PIXELS_PER_WORKER);
   const size_t workers = (blocks < 2) ? blocks : std::min(blocks, size_t(std::thread::hardware_concurrency()));

   if (workers < 2) Function(0, Height);
   else {
      BS::thread_pool pool(workers);
      pool.detach_blocks(0, Height, Function);
      pool.wait();
   }
}

//********************************************************************************************************************

static bool same_colour(const FRGB &A, const FRGB &B)
{
   return (A.Red IS B.Red) and (A.Green IS B.Green) and (A.Blue IS B.Blue) and (A.Alpha IS B.Alpha);
}

//********************************************************************************************************************
// Returns true if every component of the transform is finite.

static bool finite_transform(const agg::trans_affine &Transform)
{
   return std::isfinite(Transform.sx) and std::isfinite(Transform.sy) and
      std::isfinite(Transform.shx) and std::isfinite(Transform.shy) and
      std::isfinite(Transform.tx) and std::isfinite(Transform.ty);
}

//********************************************************************************************************************
// Inverts the transform in place.  Returns false if the transform is singular or the result is not finite.

static bool invert_filter_transform(agg::trans_affine &Transform)
{
   const double determinant = Transform.determinant();
   if ((not finite_transform(Transform)) or (not std::isfinite(determinant)) or (determinant IS 0)) return false;
   Transform.invert();
   return finite_transform(Transform);
}

//********************************************************************************************************************
// Returns true if the edges and dimensions of the region are finite.

static bool finite_region(const TClipRectangle<double> &Region)
{
   return std::isfinite(Region.left) and std::isfinite(Region.top) and
      std::isfinite(Region.right) and std::isfinite(Region.bottom) and
      std::isfinite(Region.width()) and std::isfinite(Region.height());
}

//********************************************************************************************************************
// Returns true if the bounds can be rasterised.  Headroom is reserved for additions and differences in the
// rasteriser's fixed-point arithmetic.

static bool filter_raster_bounds(const TClipRectangle<double> &Bounds)
{
   constexpr double limit = double(agg::poly_max_coord) / agg::poly_subpixel_scale;
   return (Bounds.left >= -limit) and (Bounds.top >= -limit) and
      (Bounds.right <= limit) and (Bounds.bottom <= limit);
}

//********************************************************************************************************************
// Maps the centre of pixel (X, Y) through the transform.

static void map_filter_pixel_centre(const agg::trans_affine &Transform, int X, int Y, double &PX, double &PY)
{
   PX = filter_pixel_centre(X);
   PY = filter_pixel_centre(Y);
   Transform.transform(&PX, &PY);
}

//********************************************************************************************************************
// Returns an RGBA sampler that is limited to the bitmap's clipping region.

static filter_rgba_sampler filter_sampler(const objBitmap *Bitmap)
{
   const auto &clip = Bitmap->Clip;
   return { Bitmap->Data, Bitmap->LineWidth, clip.Left, clip.Top, clip.Right, clip.Bottom };
}

//********************************************************************************************************************
// Describes an RGBA8 filter bitmap as a surface view, positioned at the origin of the processing rectangle.

static filter_surface_view filter_view(const filter_render_context &Render, const objBitmap *Bitmap)
{
   return { Bitmap, Bitmap->Data, Bitmap->Width, Bitmap->Height, Bitmap->LineWidth,
      Render.VectorClip.left, Render.VectorClip.top, Bitmap->ColourSpace,
      ((Bitmap->Flags & BMF::PREMUL) != BMF::NIL) ? filter_alpha::PREMULTIPLIED : filter_alpha::STRAIGHT,
      { Bitmap->Clip.Left, Bitmap->Clip.Top, Bitmap->Clip.Right, Bitmap->Clip.Bottom } };
}

//********************************************************************************************************************
// Returns the plan step that is currently drawing Effect, or null if the effect is not active or the filter graph has
// changed since the plan was built.  Helpers re-check it after any operation that can run client code.

static const filter_step * active_filter_step(const extFilterEffect *Effect)
{
   const auto filter = Effect->Filter;
   const auto render = filter ? filter->Render : nullptr;
   if ((not render) or (not render->ActiveStep) or (render->ActiveStep->Effect != Effect) or
       (filter->GraphRevision != render->Revision) or filter->collecting()) return nullptr;
   return render->ActiveStep;
}

//********************************************************************************************************************
// The display blitter takes a mutable source object but only reads from it.

static ERR copy_filter_bitmap(const objBitmap *Source, objBitmap *Dest, BAF Flags,
   int X, int Y, int Width, int Height, int DestX, int DestY)
{
   return gfx::CopyArea(const_cast<objBitmap *>(Source), Dest, Flags, X, Y, Width, Height, DestX, DestY);
}

//********************************************************************************************************************
// Scales the alpha of straight-alpha colours by 8-bit coverage values.  The colour components are left unchanged, so
// partially covered pixels at the edge of an image keep the image's true colour.

static void apply_filter_coverage(agg::rgba8 *Colours, const agg::int8u *Covers, int Length)
{
   for (int i=0; i < Length; i++) {
      if (Covers[i] < 255) Colours[i].a = agg::int8u((int(Colours[i].a) * Covers[i] + 127) / 255);
   }
}

//********************************************************************************************************************
// A crop is a view into the original bitmap.  The sampler addresses it from (0,0) and clamps to its edges.

static void filter_source_pixels(agg::pixfmt_psl &Pixels, objBitmap &Bitmap, const TClipRectangle<int> *Crop)
{
   Pixels.setBitmap(Bitmap);
   if (Crop) {
      Pixels.mData = Pixels.row_ptr(Crop->top) + std::ptrdiff_t(Crop->left) * Pixels.mBytesPerPixel;
      Pixels.mWidth = Crop->width();
      Pixels.mHeight = Crop->height();
   }
}

//********************************************************************************************************************
// Resamples Bitmap into Target with a pure scale transform, splitting rows across worker threads when the region is
// large enough to benefit.  Dest is the image's rectangle in Target pixels.  The source is read with clamped edges and
// pixels that Dest covers in part receive that coverage in their alpha, as an anti-aliased rectangle would.

static void render_bilinear_upscale(objBitmap &Bitmap, objBitmap &Target, const agg::trans_affine &Transform,
   const agg::image_filter_lut &Filter, const TClipRectangle<double> &Dest, const TClipRectangle<int> *Crop)
{
   // The image can extend beyond the integer range even when its visible region is small.
   const auto &clip = Target.Clip;
   auto visible = Dest;
   visible.shrinking({ double(clip.Left), double(clip.Top), double(clip.Right), double(clip.Bottom) });
   if (not visible.valid()) return;

   const int left   = int(std::floor(visible.left));
   const int top    = int(std::floor(visible.top));
   const int right  = int(std::ceil(visible.right));
   const int bottom = int(std::ceil(visible.bottom));
   const int width = right - left, height = bottom - top;

   // Coverage of pixel Index by the span [Start, End), as an 8-bit value.
   auto coverage = [](int Index, double Start, double End) {
      const double cover = std::min(double(Index + 1), End) - std::max(double(Index), Start);
      return agg::int8u(std::lround(std::clamp(cover, 0.0, 1.0) * 255.0));
   };

   std::vector<agg::int8u> column_covers(width, 255);
   column_covers.front() = coverage(left, Dest.left, Dest.right);
   column_covers.back()  = std::min(column_covers.back(), coverage(right - 1, Dest.left, Dest.right));
   const bool edge_columns = (column_covers.front() < 255) or (column_covers.back() < 255);

   // The destination rectangle covers every pixel in the span.  Generate one full span per row, as the rasteriser
   // does, so the sampler keeps the same interpolation endpoints and edge behaviour.
   auto render_rows = [&](int StartY, int EndY) {
      agg::pixfmt_psl pix_source, pix_dest(Target);
      filter_source_pixels(pix_source, Bitmap, Crop);
      agg::span_interpolator_linear<> interpolator(Transform);
      agg::span_clamp<agg::pixfmt_psl> source(pix_source);
      agg::span_image_filter_rgba<decltype(source), decltype(interpolator)>
         sampler(source, interpolator, Filter, false);
      agg::span_allocator<agg::rgba8> span_alloc;
      std::vector<agg::int8u> row_covers;
      auto colours = span_alloc.allocate(width);

      for (int y=StartY; y < EndY; y++) {
         sampler.generate(colours, left, y, width);

         const auto row_cover = coverage(y, Dest.top, Dest.bottom);
         if (row_cover < 255) {
            row_covers.resize(width);
            for (int x=0; x < width; x++) row_covers[x] = agg::int8u((int(column_covers[x]) * row_cover + 127) / 255);
            apply_filter_coverage(colours, row_covers.data(), width);
         }
         else if (edge_columns) apply_filter_coverage(colours, column_covers.data(), width);

         pix_dest.copy_color_hspan(left, y, width, colours);
      }
   };

   constexpr size_t MIN_PIXELS_PER_WORKER = 32 * 1024;
   constexpr int MIN_ROWS_PER_WORKER = 4;
   const size_t thread_count = std::min({ size_t(std::thread::hardware_concurrency()),
      size_t(height / MIN_ROWS_PER_WORKER), (size_t(width) * height) / MIN_PIXELS_PER_WORKER });

   if (thread_count < 2) render_rows(top, bottom);
   else {
      BS::thread_pool pool(thread_count);
      pool.detach_blocks(top, bottom, render_rows);
      pool.wait();
   }
}

//********************************************************************************************************************
// Fits a bitmap to the primitive subregion and maps its pixel coordinates to the filter's local surface.

static ERR filter_image_transform(extFilterEffect *Effect, int Width, int Height, ARF AspectRatio,
   agg::trans_affine &Forward, agg::trans_affine &Inverse)
{
   const auto step = active_filter_step(Effect);
   if (not step) return ERR::InvalidState;
   const auto &subregion = step->Subregion;

   // The image is fitted to the primitive subregion, which render_filter() computes before drawing the effect.  In
   // objectBoundingBox mode the subregion is measured against the bounding box of the client vector, as per SVG.

   double p_x = std::round(subregion.left), p_y = std::round(subregion.top);
   double p_width = std::round(subregion.width()), p_height = std::round(subregion.height());

   if ((p_width <= 0) or (p_height <= 0)) return ERR::NothingDone;

   double x_scale = 1, y_scale = 1, align_x = 0, align_y = 0;
   calc_aspectratio("align_filter", AspectRatio, p_width, p_height, Width, Height, align_x, align_y,
      x_scale, y_scale);

   p_x += std::round(align_x);
   p_y += std::round(align_y);

   Forward = agg::trans_affine_scaling(x_scale, y_scale);
   Forward.translate(p_x, p_y);
   Forward *= Effect->Filter->Render->Transform;
   Inverse = Forward;
   return invert_filter_transform(Inverse) ? ERR::Okay : ERR::InvalidValue;
}

//********************************************************************************************************************
// Render a filter's bitmap without blending.  Sampling clamps to the source edges, and coverage of the
// transformed image rectangle is applied to alpha only.  Colour conversion waits until post-processing.

static ERR render_to_filter(extFilterEffect *Self, objBitmap *Bitmap, ARF AspectRatio, VSM SampleMethod,
   const TClipRectangle<int> *Crop = nullptr)
{
   const int width = Crop ? Crop->width() : Bitmap->Width;
   const int height = Crop ? Crop->height() : Bitmap->Height;
   agg::trans_affine forward, img_transform;
   if (auto error = filter_image_transform(Self, width, height, AspectRatio, forward, img_transform);
       error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }
   const auto &clip = Self->Target->Clip;
   TClipRectangle<double> samples { filter_pixel_centre(clip.Left), filter_pixel_centre(clip.Top),
      filter_pixel_centre(clip.Right), filter_pixel_centre(clip.Bottom) };
   if ((not transform_filter_region(samples, img_transform)) or (not filter_raster_bounds(samples))) {
      return ERR::OutOfRange;
   }

   if (Crop or img_transform.is_complex()) {
      // The transform maps destination pixels back to the source, so upscale factors are at most one.
      if (((SampleMethod IS VSM::BILINEAR) or (SampleMethod IS VSM::AUTO)) and
          (img_transform.shx IS 0.0) and (img_transform.shy IS 0.0) and
          (img_transform.sx > 0.0) and (img_transform.sx <= 1.0) and
          (img_transform.sy > 0.0) and (img_transform.sy <= 1.0)) {
         TClipRectangle<double> dest { 0, 0, double(width), double(height) };
         forward.transform(&dest.left, &dest.top);
         forward.transform(&dest.right, &dest.bottom);
         auto lut = (const agg::image_filter_lut *)vec::GetFilter(SampleMethod, img_transform.sx, img_transform.sy, 0);
         render_bilinear_upscale(*Bitmap, *Self->Target, img_transform, *lut, dest, Crop);
         return ERR::Okay;
      }

      // Coordinates are clipped in double precision, so an image that extends far beyond the target is safe.

      agg::rasterizer_scanline_aa<> raster;
      raster.clip_box(clip.Left, clip.Top, clip.Right, clip.Bottom);

      const double corners[4][2] = {
         { 0, 0 }, { double(width), 0 },
         { double(width), double(height) }, { 0, double(height) }
      };

      for (int i=0; i < 4; i++) {
         double x = corners[i][0], y = corners[i][1];
         forward.transform(&x, &y);
         if (i IS 0) raster.move_to(x, y);
         else raster.line_to(x, y);
      }

      raster.close_polygon();

      agg::renderer_base<agg::pixfmt_psl> render_base;
      agg::pixfmt_psl pix_dest(*Self->Target);
      agg::pixfmt_psl pix_source;
      filter_source_pixels(pix_source, *Bitmap, Crop);
      render_base.attach(pix_dest);
      render_base.clip_box(clip.Left, clip.Top, clip.Right - 1, clip.Bottom - 1);

      agg::span_interpolator_linear<> interpolator(img_transform);
      agg::span_clamp<agg::pixfmt_psl> source(pix_source);

      auto render = [&](auto &SpanGen) {
         agg::scanline_u8 scanline;
         agg::span_allocator<agg::rgba8> span_alloc;
         if (not raster.rewind_scanlines()) return;
         scanline.reset(raster.min_x(), raster.max_x());
         SpanGen.prepare();
         while (raster.sweep_scanline(scanline)) {
            const int y = scanline.y();
            auto span = scanline.begin();
            for (auto n = scanline.num_spans(); n > 0; n--, ++span) {
               const int length = std::abs(span->len);
               auto colours = span_alloc.allocate(length);
               SpanGen.generate(colours, span->x, y, length);
               apply_filter_coverage(colours, span->covers, length);
               render_base.copy_color_hspan(span->x, y, length, colours);
            }
         }
      };

      if (SampleMethod IS VSM::NEIGHBOUR) {
         agg::span_image_filter_rgba_nn<decltype(source), agg::span_interpolator_linear<>>
            spangen(source, interpolator);
         render(spangen);
      }
      else {
         auto ifilter = (const agg::image_filter_lut *)vec::GetFilter(SampleMethod, img_transform.sx, img_transform.sy, 0);
         agg::span_image_filter_rgba<decltype(source), agg::span_interpolator_linear<>>
            spangen(source, interpolator, *ifilter, false);
         render(spangen);
      }
   }
   else return gfx::CopyArea(Bitmap, Self->Target, BAF::NIL, 0, 0, width, height,
      -img_transform.tx, -img_transform.ty);

   return ERR::Okay;
}

//********************************************************************************************************************
// The colour space in which an effect processes its inputs: its own ColourSpace, or the filter's if it inherits.
// Results are stored in sRGB either way, so effects with different colour spaces can be chained freely.

static VCS effect_colour_space(const extFilterEffect *Effect)
{
   return (Effect->ColourSpace != VCS::INHERIT) ? Effect->ColourSpace : Effect->Filter->ColourSpace;
}

// Resolve the addressing domain of a referenced surface from its primitive bounds and the available pixels.

template<class T>
static TClipRectangle<T> filter_producer_region(const agg::trans_affine &Transform,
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

static TClipRectangle<int> filter_input_region(const extFilterEffect *Effect, const filter_surface_view &Source,
   const filter_step *Producer, FEM Edge)
{
   return ((Edge IS FEM::TRANSPARENT) or (not Producer)) ? Source.Valid :
      filter_producer_region(Effect->Filter->Render->Transform, Producer->Subregion, Source.Valid);
}

//********************************************************************************************************************
// Returns true if the edge mode of an input must be applied in its source region's own coordinates with a
// filter_tap_resolver.  That is the case when the mode extends the input and the client is rotated or skewed, so that
// the region does not fill the device rectangle that filter_input_region() addresses.

static bool filter_resolves_taps(const agg::trans_affine &Transform, FEM Edge)
{
   return (Edge != FEM::TRANSPARENT) and ((Transform.shx != 0) or (Transform.shy != 0));
}

// Builds the tap resolver for a source region in client user coordinates.  OriginX and OriginY convert local bitmap
// pixel indices to the sample indices of the input.

static filter_tap_resolver filter_region_resolver(const agg::trans_affine &Transform,
   const TClipRectangle<double> &Region, int OriginX, int OriginY, FEM Edge)
{
   const double width = Region.width(), height = Region.height();
   return { Transform.sx * width, Transform.shx * height,
      (Transform.sx * Region.left) + (Transform.shx * Region.top) + Transform.tx - 0.5 + OriginX,
      Transform.shy * width, Transform.sy * height,
      (Transform.shy * Region.left) + (Transform.sy * Region.top) + Transform.ty - 0.5 + OriginY, Edge };
}

//********************************************************************************************************************
// Fit a scalar grid like a bitmap, retaining float precision and leaving uncovered pixels invalid.

template<class Sample>
static ERR render_scalar_to_filter(extFilterEffect *Effect, int Width, int Height, ARF AspectRatio,
   VSM Method, double Maximum, Sample Tap)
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
   auto kernel = (nearest or bilinear) ? (agg::image_filter_lut *)nullptr : (agg::image_filter_lut *)vec::GetFilter(Method, inverse.sx, inverse.sy, 0);

   auto tap = [&](int X, int Y) {
      return Tap(std::clamp(X, 0, Width - 1), std::clamp(Y, 0, Height - 1));
   };

   for (int y = top; y < bottom; y++) {
      auto row = data + std::ptrdiff_t(y) * (layout.Stride / sizeof(float));
      for (int x = left; x < right; x++) {
         double sx, sy;
         map_filter_pixel_centre(inverse, x, y, sx, sy);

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

            const auto weights = kernel->weight_array();
            const int start = kernel->start(), diameter = kernel->diameter();
            constexpr int subpixel_scale = agg::image_subpixel_scale;
            const int phase_x = agg::image_subpixel_mask - int(fx * subpixel_scale);
            const int phase_y = agg::image_subpixel_mask - int(fy * subpixel_scale);
            double height = 0;

            for (int ky = 0; ky < diameter; ky++) {
               const double wy = weights[phase_y + ky * subpixel_scale];
               for (int kx = 0; kx < diameter; kx++) {
                  const double wx = weights[phase_x + kx * subpixel_scale];
                  height += wx * wy * tap(ix + start + kx, iy + start + ky);
               }
            }

            constexpr double scale = agg::image_filter_scale;
            row[x] = float(std::clamp(height / (scale * scale), 0.0, Maximum));
         }
      }
   }

   return ERR::Okay;
}

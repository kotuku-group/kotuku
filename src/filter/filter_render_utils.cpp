// Shared helpers for transforms, bitmap rendering and region mapping.

#include "../link/svg_render.h"
#include "filter_resample.h"

//********************************************************************************************************************
// Enter the SVG module with the same document lock and resource owner as SVG.Render().

ERR render_document_hdr(objSVG *Document, hdr_target &Target)
{
   kt::ScopedObjectLock<svg_render_source> source((svg_render_source *)Document);
   if (not source.granted()) return source.error;
   kt::SwitchContext context(Document);
   return source->RenderHDR(Document, Target, Target.Width, Target.Height);
}

//********************************************************************************************************************

bool same_colour(const FRGB &A, const FRGB &B)
{
   return (A.Red IS B.Red) and (A.Green IS B.Green) and (A.Blue IS B.Blue) and (A.Alpha IS B.Alpha);
}

//********************************************************************************************************************
// Returns true if every component of the transform is finite.

bool finite_transform(const agg::trans_affine &Transform)
{
   return std::isfinite(Transform.sx) and std::isfinite(Transform.sy) and
      std::isfinite(Transform.shx) and std::isfinite(Transform.shy) and
      std::isfinite(Transform.tx) and std::isfinite(Transform.ty);
}

//********************************************************************************************************************
// Inverts the transform in place.  Returns false if the transform is singular or the result is not finite.

bool invert_filter_transform(agg::trans_affine &Transform)
{
   const double determinant = Transform.determinant();
   if ((not finite_transform(Transform)) or (not std::isfinite(determinant)) or (determinant IS 0)) return false;
   Transform.invert();
   return finite_transform(Transform);
}

//********************************************************************************************************************
// Returns true if the edges and dimensions of the region are finite.

bool finite_region(const TClipRectangle<double> &Region)
{
   return std::isfinite(Region.left) and std::isfinite(Region.top) and
      std::isfinite(Region.right) and std::isfinite(Region.bottom) and
      std::isfinite(Region.width()) and std::isfinite(Region.height());
}

//********************************************************************************************************************
// Returns true if the bounds can be rasterised.  Headroom is reserved for additions and differences in the
// rasteriser's fixed-point arithmetic.

bool filter_raster_bounds(const TClipRectangle<double> &Bounds)
{
   constexpr double limit = double(agg::poly_max_coord) / agg::poly_subpixel_scale;
   return (Bounds.left >= -limit) and (Bounds.top >= -limit) and
      (Bounds.right <= limit) and (Bounds.bottom <= limit);
}

//********************************************************************************************************************
// Maps the centre of pixel (X, Y) through the transform.

void map_filter_pixel_centre(const agg::trans_affine &Transform, int X, int Y, double &PX, double &PY)
{
   PX = filter_pixel_centre(X);
   PY = filter_pixel_centre(Y);
   Transform.transform(&PX, &PY);
}

//********************************************************************************************************************
// Returns an RGBA sampler that is limited to the bitmap's clipping region.

filter_rgba_sampler filter_sampler(const objBitmap *Bitmap)
{
   const auto &clip = Bitmap->Clip;
   return { Bitmap->Data, Bitmap->LineWidth, clip.Left, clip.Top, clip.Right, clip.Bottom };
}

//********************************************************************************************************************
// Describes an RGBA8 filter bitmap as a surface view, positioned at the origin of the processing rectangle.

filter_surface_view filter_view(const filter_render_context &Render, const objBitmap *Bitmap)
{
   return { Bitmap, Bitmap->Data, Bitmap->Width, Bitmap->Height, Bitmap->LineWidth,
      Render.VectorClip.left, Render.VectorClip.top, Bitmap->ColourSpace,
      ((Bitmap->Flags & BMF::PREMUL) != BMF::NIL) ? filter_alpha::PREMULTIPLIED : filter_alpha::STRAIGHT,
      { Bitmap->Clip.Left, Bitmap->Clip.Top, Bitmap->Clip.Right, Bitmap->Clip.Bottom },
      filter_surface_format::RGBA8, false, Render.Scale };
}

//********************************************************************************************************************
// Returns the plan step that is currently drawing Effect, or null if the effect is not active or the filter graph has
// changed since the plan was built.  Helpers re-check it after any operation that can run client code.

const filter_step * active_filter_step(const extFilterEffect *Effect)
{
   const auto filter = Effect->Filter;
   const auto render = filter ? filter->Render : nullptr;
   if ((not render) or (not render->ActiveStep) or (render->ActiveStep->Effect != Effect) or
       (filter->GraphRevision != render->Revision) or filter->collecting()) return nullptr;
   return render->ActiveStep;
}

//********************************************************************************************************************
// The display blitter takes a mutable source object but only reads from it.

ERR copy_filter_bitmap(const objBitmap *Source, objBitmap *Dest, BAF Flags,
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
   const int width = right - left;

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
         sampler(source, interpolator, Filter, false, agg::has_straight_alpha(Bitmap));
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

   filter_rows(width, top, bottom, render_rows);
}

//********************************************************************************************************************
// Fits a bitmap to the primitive subregion and maps its pixel coordinates to the filter's local surface.

ERR filter_image_transform(extFilterEffect *Effect, int Width, int Height, ARF AspectRatio,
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

ERR render_to_filter(extFilterEffect *Self, objBitmap *Bitmap, ARF AspectRatio, VSM SampleMethod,
   const TClipRectangle<int> *Crop)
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
         if (not lut) return ERR::AllocMemory;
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
         if (not ifilter) return ERR::AllocMemory;
         agg::span_image_filter_rgba<decltype(source), agg::span_interpolator_linear<>>
            spangen(source, interpolator, *ifilter, false, agg::has_straight_alpha(*Bitmap));
         render(spangen);
      }
   }
   else return gfx::CopyArea(Bitmap, Self->Target, BAF::NIL, 0, 0, width, height,
      -img_transform.tx, -img_transform.ty);

   return ERR::Okay;
}

//********************************************************************************************************************
// Filter straight linear image samples.  Decode bitmap taps before interpolation and encode SDR only after
// filtering.  The valid rectangle is the ViewBox, so even wide kernels cannot reach adjacent atlas cells.

ERR render_hdr_to_filter(extFilterEffect *Self, const filter_surface_view &Source, ARF AspectRatio, VSM Method)
{
   const auto &crop = Source.Valid;
   const int width = crop.width(), height = crop.height();
   agg::trans_affine forward, inverse;
   if (auto error = filter_image_transform(Self, width, height, AspectRatio, forward, inverse);
       error != ERR::Okay) {
      return (error IS ERR::NothingDone) ? ERR::Okay : error;
   }

   filter_surface_view layout;
   float *data = nullptr;
   if (Self->Target) layout = filter_view(*Self->Filter->Render, Self->Target);
   else if (auto error = get_hdr_target(Self, layout, data); error != ERR::Okay) return error;

   const auto &clip = layout.Valid;
   TClipRectangle<double> samples { double(clip.left), double(clip.top), double(clip.right), double(clip.bottom) };
   if ((not transform_filter_region(samples, inverse)) or (not filter_raster_bounds(samples))) return ERR::OutOfRange;

   const bool aligned = (not inverse.is_complex()) and (inverse.tx IS std::trunc(inverse.tx)) and
      (inverse.ty IS std::trunc(inverse.ty));
   const bool nearest = aligned or (Method IS VSM::NEIGHBOUR);
   const bool bilinear = (Method IS VSM::BILINEAR) or (Method IS VSM::AUTO);
   const agg::image_filter_lut *kernel = nullptr;
   if (not (nearest or bilinear)) {
      kernel = (const agg::image_filter_lut *)vec::GetFilter(Method, inverse.sx, inverse.sy, 0);
      if (not kernel) return ERR::AllocMemory;
   }

   // Exactly one end of a conversion is a bitmap.  Float-to-float draws need no channel lookup.
   auto bitmap = Source.Bitmap ? Source.Bitmap : Self->Target;
   filter_resample::colour_channels channels;
   if (bitmap) {
      const auto &format = *bitmap->ColourFormat;
      channels = { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
   }
   const auto [r, g, b, a] = channels;
   const auto &linear = filter_linear_lut();
   const bool alpha = Source.Bitmap and defined(Source.Bitmap->Flags, BMF::ALPHA_CHANNEL);
   auto read = [&](int X, int Y, float *Pixel) {
      const auto row = Source.row(crop.top + std::clamp(Y, 0, height - 1));
      const int index = (crop.left + std::clamp(X, 0, width - 1)) * 4;
      if (not Source.Bitmap) {
         std::copy_n((const float *)row + index, 4, Pixel);
         return;
      }
      const auto p = row + index;
      const float opacity = alpha ? p[a] / 255.0f : 1.0f;
      auto decode = [&](int Channel) {
         int value = p[Channel];
         if (alpha and p[a] and (Source.Alpha IS filter_alpha::PREMULTIPLIED)) {
            value = filter_unpremultiply(value, p[a]);
         }
         return Source.Encoding IS CS::LINEAR_RGB ? value / 255.0f : linear[value];
      };
      write_hdr_pixel(Pixel, decode(r), decode(g), decode(b), opacity);
   };

   auto sample = [&](double X, double Y, float *Pixel) {
      if (nearest) return read(int(std::floor(X)), int(std::floor(Y)), Pixel);

      const int x = int(std::floor(X - 0.5)), y = int(std::floor(Y - 0.5));
      const double fx = X - 0.5 - x, fy = Y - 0.5 - y;
      filter_hdr_sum sum;
      auto add = [&](int SX, int SY, double Weight) {
         float tap[4];
         read(SX, SY, tap);
         sum.add(tap, Weight);
      };
      if (kernel) {
         filter_image_kernel(*kernel, x, y, fx, fy, add);
         constexpr double scale = agg::image_filter_scale;
         sum.store(Pixel, 1.0 / (scale * scale));
      }
      else {
         add(x, y, (1 - fx) * (1 - fy));
         add(x + 1, y, fx * (1 - fy));
         add(x, y + 1, (1 - fx) * fy);
         add(x + 1, y + 1, fx * fy);
         sum.store(Pixel);
      }
   };

   auto span = [&](int Y, int Left, int Right, const agg::int8u *Covers) {
      auto dst = data ? data + std::ptrdiff_t(Y) * (layout.Stride / sizeof(float)) : nullptr;
      if (aligned and dst and (not Source.Bitmap)) {
         const auto src = (const float *)Source.row(Y + int(inverse.ty) + crop.top);
         std::memcpy(dst + Left * 4, src + (Left + int(inverse.tx) + crop.left) * 4, (Right - Left) * 16);
         return;
      }

      for (int x = Left; x < Right; ++x) {
         float pixel[4];
         double sx, sy;
         map_filter_pixel_centre(inverse, x, Y, sx, sy);
         sample(sx, sy, pixel);
         if (Covers) pixel[3] *= Covers[x - Left] / 255.0f;
         if (dst) write_hdr_pixel(dst + x * 4, pixel[0], pixel[1], pixel[2], pixel[3]);
         else {
            using filter_resample::detail::colour_byte;
            using filter_resample::detail::colour_word;
            auto out = Self->Target->Data + std::ptrdiff_t(Y) * layout.Stride + x * 4;
            out[a] = colour_byte(pixel[3]);
            out[r] = out[a] ? glLinearRGB.invert16(colour_word(pixel[0])) : 0;
            out[g] = out[a] ? glLinearRGB.invert16(colour_word(pixel[1])) : 0;
            out[b] = out[a] ? glLinearRGB.invert16(colour_word(pixel[2])) : 0;
         }
      }
   };

   if (aligned) {
      const int left = std::max(clip.left, -int(inverse.tx)), right = std::min(clip.right, width - int(inverse.tx));
      const int top = std::max(clip.top, -int(inverse.ty)), bottom = std::min(clip.bottom, height - int(inverse.ty));
      filter_rows(right - left, top, bottom, [&](int Start, int End) {
         for (int y = Start; y < End; ++y) span(y, left, right, nullptr);
      });
   }
   else {
      // Rasterise only the transformed source quad.  Each worker owns its scanlines and coverage storage.
      const TClipRectangle<double> rect { 0, 0, double(width), double(height) };
      filter_rows(clip.width(), clip.top, clip.bottom, [&](int Start, int End) {
         agg::rasterizer_scanline_aa<> raster;
         raster.clip_box(clip.left, Start, clip.right, End);
         auto path = rect.as_path(forward);
         raster.add_path(path);
         if (not raster.rewind_scanlines()) return;
         agg::scanline_u8 line;
         line.reset(raster.min_x(), raster.max_x());
         while (raster.sweep_scanline(line)) {
            auto it = line.begin();
            for (auto n = line.num_spans(); n > 0; --n, ++it) {
               span(line.y(), it->x, it->x + it->len, it->covers);
            }
         }
      });
   }
   return ERR::Okay;
}

//********************************************************************************************************************
// The colour space in which an effect processes its inputs: its own ColourSpace, or the filter's if it inherits.
// Results are stored in sRGB either way, so effects with different colour spaces can be chained freely.

VCS effect_colour_space(const extFilterEffect *Effect)
{
   return (Effect->ColourSpace != VCS::INHERIT) ? Effect->ColourSpace : Effect->Filter->ColourSpace;
}

TClipRectangle<int> filter_input_region(const extFilterEffect *Effect, const filter_surface_view &Source,
   const filter_step *Producer, FEM Edge)
{
   return ((Edge IS FEM::TRANSPARENT) or (not Producer)) ? Source.Valid :
      filter_producer_region(Effect->Filter->Render->Transform, Producer->Subregion, Source.Valid);
}

//********************************************************************************************************************
// Returns true if the edge mode of an input must be applied in its source region's own coordinates with a
// filter_tap_resolver.  That is the case when the mode extends the input and the client is rotated or skewed, so that
// the region does not fill the device rectangle that filter_input_region() addresses.

bool filter_resolves_taps(const agg::trans_affine &Transform, FEM Edge)
{
   return (Edge != FEM::TRANSPARENT) and ((Transform.shx != 0) or (Transform.shy != 0));
}

// Builds the tap resolver for a source region in client user coordinates.  OriginX and OriginY convert local bitmap
// pixel indices to the sample indices of the input.  Only raster colour sources can have antialiased crop pixels.

filter_tap_resolver filter_region_resolver(const agg::trans_affine &Transform,
   const TClipRectangle<double> &Region, int OriginX, int OriginY, FEM Edge, filter_surface_format Format)
{
   const double width = Region.width(), height = Region.height();
   return { Transform.sx * width, Transform.shx * height,
      (Transform.sx * Region.left) + (Transform.shx * Region.top) + Transform.tx - 0.5 + OriginX,
      Transform.shy * width, Transform.sy * height,
      (Transform.shy * Region.left) + (Transform.sy * Region.top) + Transform.ty - 0.5 + OriginY, Edge,
      is_colour_format(Format) };
}

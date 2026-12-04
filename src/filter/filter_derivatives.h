#pragma once

#include "filter.h"

#include <optional>

enum class filter_derivative_boundary { FLAT, ZERO };

//********************************************************************************************************************
// The sampler's coordinates are relative to Left and Top in the source view.  A numerical source borrows its
// original rows.  Extracted image rows belong to the current draw's working surfaces.

struct filter_scalar_source {
   filter_float_sampler Pixels = {};
   std::optional<filter_tap_resolver> Resolver;
   FEM Edge = FEM::TRANSPARENT;
   int Left = 0, Top = 0;

   ERR prepare(extFilterEffect *Effect, const filter_surface_view &Source, const filter_step *Producer,
      MCH Channel, FEM EdgeMode)
   {
      *this = {};
      if (not active_filter_step(Effect)) return ERR::InvalidState;
      if ((Source.Format != filter_surface_format::SCALAR_F32) and (Source.Format != filter_surface_format::RGBA8)) {
         return ERR::NoSupport;
      }

      // Use the producer's extent even for transparent addressing.  RGBA8 rows are padded with clear pixels,
      // which are valid heights inside the producer but must count as missing outside it.

      const auto region = filter_input_region(Effect, Source, Producer, FEM::CLAMP);
      if ((not Source.Data) or (not region.valid())) return ERR::Okay;

      const auto &render = *Effect->Filter->Render;
      // Transparent addressing also uses the rotated domain to recognise missing taps in the bounding-box corners.
      if (filter_resolves_taps(render.Transform, FEM::CLAMP)) {
         auto domain = Producer ? Producer->Subregion : render.FilterRegion;
         domain.shrinking(render.FilterRegion);
         if (not domain.valid()) return ERR::Okay;
         Resolver = filter_region_resolver(render.Transform, domain,
            render.VectorClip.left - Source.OriginX - region.left, render.VectorClip.top - Source.OriginY - region.top,
            EdgeMode, Source.Format);
      }

      Edge = EdgeMode;
      Left = region.left;
      Top = region.top;
      const int width = region.width(), height = region.height();
      if (Source.Format IS filter_surface_format::SCALAR_F32) {
         Pixels = { Source.row(Top) + std::ptrdiff_t(Left) * sizeof(float), Source.Stride, 1, 0, 0, width, height };
         return ERR::Okay;
      }

      if (not Source.Bitmap) return ERR::InvalidState;
      float *data;
      if (auto error = get_filter_scratch(Effect, size_t(width) * height, data); error != ERR::Okay) return error;

      const filter_map_view map = { Source, {
         .Kind = filter_input_kind::SCALAR_MAP,
         .XChannel = map_channel(Channel),
         .Transfer = (Channel IS MCH::LUMINANCE) ? filter_map_transfer::LINEAR : filter_map_transfer::STORED,
         .TransparentFallback = true
      } };
      std::array<double, 256> lut;
      const double *table = map.prepare_colour_lut(lut) ? lut.data() : nullptr;
      for (int y = 0; y < height; y++) {
         const auto src = Source.row(y + Top) + std::ptrdiff_t(Left) * 4;
         auto dest = data + std::ptrdiff_t(y) * width;
         for (int x = 0; x < width; x++) dest[x] = map.rgba_sample(src + std::ptrdiff_t(x) * 4, table)[0];
      }

      Pixels = { (const uint8_t *)data, int(width * sizeof(float)), 1, 0, 0, width, height };
      return ERR::Okay;
   }

   // Read a covered sample directly, or apply the source's edge mode for an addressed tap.

   const float * centre(int64_t X, int64_t Y) const {
      if (Resolver and (not Resolver->inside(X, Y))) return nullptr;
      return Pixels.pixel(X, Y);
   }

   const float * addressed_pixel(int64_t X, int64_t Y) const {
      if (not Resolver) return Pixels.pixel(X, Y, Edge);
      if (Resolver->resolve(X, Y, Pixels.Left, Pixels.Top, Pixels.Right, Pixels.Bottom)) return Pixels.pixel(X, Y);
      return nullptr;
   }

   double tap(int64_t X, int64_t Y, double Fallback) const {
      const auto value = addressed_pixel(X, Y);
      return value ? *value : Fallback;
   }

   // Replace missing taps before interpolation so each keeps its original weight.  Integer positions only read
   // their own pixel.

   double bilinear(double X, double Y, double Fallback) const {
      if (not filter_addressable(X, Y)) return Fallback;
      const auto x = int64_t(std::floor(X)), y = int64_t(std::floor(Y));
      const double tx = X - double(x), ty = Y - double(y);
      auto row = [&](int64_t Row) {
         const auto left = tap(x, Row, Fallback);
         return tx ? std::lerp(left, tap(x + 1, Row, Fallback), tx) : left;
      };
      const auto top = row(y);
      return ty ? std::lerp(top, row(y + 1), ty) : top;
   }
};

//********************************************************************************************************************
// The derivative of a height field.  A missing centre under FLAT gives an invalid zero result.

struct filter_derivative {
   double Height = 0, DX = 0, DY = 0;
   bool Valid = false;
};

//********************************************************************************************************************
// Prepared once per draw.  Transform maps client user coordinates to device pixels.  UnitX and UnitY are resolved
// in user units, with NaN selecting the default spacing.  sample() returns the gradient in client user coordinates.

struct filter_derivatives {
   agg::trans_affine Transform;
   double StepXX = 1, StepXY = 0, StepYX = 0, StepYY = 1;
   double SpacingX = 1, SpacingY = 1;
   bool IntegerGrid = true;

   ERR prepare(const agg::trans_affine &Matrix, double UnitX, double UnitY)
   {
      const double det = Matrix.determinant();
      if ((not finite_transform(Matrix)) or (not std::isfinite(det)) or (det IS 0)) return ERR::InvalidValue;

      const bool default_x = std::isnan(UnitX), default_y = std::isnan(UnitY);
      if (((not default_x) and ((not std::isfinite(UnitX)) or (UnitX <= 0))) or
          ((not default_y) and ((not std::isfinite(UnitY)) or (UnitY <= 0)))) return ERR::OutOfRange;

      Transform = Matrix;
      IntegerGrid = default_x and default_y;
      if (IntegerGrid) return ERR::Okay;

      SpacingX = default_x ? 1.0 / std::hypot(Matrix.sx, Matrix.shy) : UnitX;
      SpacingY = default_y ? 1.0 / std::hypot(Matrix.shx, Matrix.sy) : UnitY;
      StepXX = Matrix.sx * SpacingX;
      StepXY = Matrix.shy * SpacingX;
      StepYX = Matrix.shx * SpacingY;
      StepYY = Matrix.sy * SpacingY;
      if ((not std::isfinite(SpacingX)) or (not std::isfinite(SpacingY)) or
          (not filter_addressable(StepXX, StepXY)) or (not filter_addressable(StepYX, StepYY)) or
          ((StepXX IS 0) and (StepXY IS 0)) or ((StepYX IS 0) and (StepYY IS 0))) return ERR::OutOfRange;

      // Reflected or exchanged unit axes use the same device stencil because the kernels are symmetric.
      IntegerGrid = (((std::abs(StepXX) IS 1) and (StepXY IS 0) and (StepYX IS 0) and (std::abs(StepYY) IS 1)) or
                     ((std::abs(StepXY) IS 1) and (StepXX IS 0) and (StepYY IS 0) and (std::abs(StepYX) IS 1)));
      return ERR::Okay;
   }

   std::pair<double, double> reach(FDM Kernel) const
   {
      if (IntegerGrid) return { 1.0, 1.0 };
      const double xx = std::abs(StepXX), xy = std::abs(StepXY), yx = std::abs(StepYX), yy = std::abs(StepYY);
      if (Kernel IS FDM::CENTRAL) return { std::ceil(std::max(xx, yx)) + 1.0, std::ceil(std::max(xy, yy)) + 1.0 };
      return { std::ceil(xx + yx) + 1.0, std::ceil(xy + yy) + 1.0 };
   }

   // ResolveCentre applies edge addressing to the centre as well as to the neighbours.  Sample neighbours
   // around the original coordinate so that wrapping and reflection apply to every tap independently.  FLAT
   // uses the centre height for missing taps.  ZERO treats any missing sample as zero, including the centre.

   filter_derivative sample(const filter_scalar_source &Source, int X, int Y, FDM Kernel,
      filter_derivative_boundary Boundary = filter_derivative_boundary::FLAT, bool ResolveCentre = false) const
   {
      const int64_t x = int64_t(X) - Source.Left, y = int64_t(Y) - Source.Top;
      const auto centre = ResolveCentre ? Source.addressed_pixel(x, y) : Source.centre(x, y);
      const bool zero_boundary = Boundary IS filter_derivative_boundary::ZERO;
      if ((not centre) and (not zero_boundary)) return {};
      const double height = centre ? *centre + 0.0 : 0.0;
      const double fallback = zero_boundary ? 0.0 : height;

      auto gradient = [&](auto Tap) -> std::array<double, 2> {
         const double dx = Tap(1, 0) - Tap(-1, 0);
         const double dy = Tap(0, 1) - Tap(0, -1);
         if (Kernel IS FDM::CENTRAL) return { dx * 0.5, dy * 0.5 };

         const double tl = Tap(-1, -1), tr = Tap(1, -1), bl = Tap(-1, 1), br = Tap(1, 1);
         const double outer = (Kernel IS FDM::SOBEL) ? 1.0 / 8.0 : 3.0 / 32.0;
         const double middle = (Kernel IS FDM::SOBEL) ? 2.0 / 8.0 : 10.0 / 32.0;
         return { middle * dx + outer * ((tr - tl) + (br - bl)), middle * dy + outer * ((bl - tl) + (br - tr)) };
      };

      if (IntegerGrid) {
         // The transpose of the user-to-device transform converts the device gradient to user space.
         const auto [dx, dy] = gradient([&](int DX, int DY) { return Source.tap(x + DX, y + DY, fallback); });
         return { height, Transform.sx * dx + Transform.shy * dy, Transform.shx * dx + Transform.sy * dy, true };
      }

      const auto [dx, dy] = gradient([&](int DX, int DY) {
         return Source.bilinear(double(x) + DX * StepXX + DY * StepYX, double(y) + DX * StepXY + DY * StepYY,
            fallback);
      });
      return { height, dx / SpacingX, dy / SpacingY, true };
   }
};

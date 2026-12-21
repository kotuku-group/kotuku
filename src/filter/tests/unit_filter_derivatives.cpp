/*********************************************************************************************************************

Unit tests for scalar height extraction and derivatives, including transformed spacing and missing taps.  Also
checks required named inputs in the filter planner.  Run through MODTest() with the option "filter:derivatives".

*********************************************************************************************************************/

#include "filter_derivatives.h"

#include "unit_filter_check.h"

namespace derivative_tests {

constexpr double DEFAULT_SPACING = std::numeric_limits<double>::quiet_NaN();
constexpr auto KERNELS = std::array { FDM::SOBEL, FDM::SCHARR, FDM::CENTRAL };

//********************************************************************************************************************
// Supplies an active filter step so preparing a source uses the same scratch pool as a real draw.

struct derivative_fixture {
   extVectorScene::create Scene { fl::PageWidth(16), fl::PageHeight(16) };
   extVectorFilter *Filter = Scene.ok() ? extVectorFilter::create::local(fl::Owner(Scene->UID)) : nullptr;
   extFilterEffect *Effect = nullptr;
   filter_render_context Render = {};
   filter_step Step = {};

   derivative_fixture() {
      if (not Filter) return;
      Effect = (extFilterEffect *)(objFilterEffect *)objFloodFX::create::local(fl::Owner(Filter->UID));
      if (not Effect) return;
      Step.Effect = Effect;
      Render.ActiveStep = &Step;
      Render.Revision = Filter->GraphRevision;
      Render.FilterRegion = { 0, 0, 16, 16 };
      Filter->Render = &Render;
   }

   ~derivative_fixture() {
      if (not Filter) return;
      release_filter_surfaces(Filter, Render.WorkingSurfaces);
      Filter->Render = nullptr;
      FreeResource(Filter);
   }
};

//********************************************************************************************************************

filter_surface_view scalar_view(const float *Data, int Width, int Height)
{
   return { .Data = (const uint8_t *)Data, .Width = Width, .Height = Height, .Stride = int(Width * sizeof(float)),
      .Valid = { 0, 0, Width, Height }, .Format = filter_surface_format::SCALAR_F32 };
}

bool near(double A, double B, double Tolerance = 1e-6)
{
   return std::abs(A - B) <= Tolerance;
}

//********************************************************************************************************************

bool test_linear_ramp(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");

   constexpr int size = 7;
   float data[size][size];
   for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) data[y][x] = float(3 * x - 2 * y);
   }
   auto view = scalar_view(&data[0][0], size, size);
   view.Valid = { 2, 1, 6, 6 };
   filter_scalar_source source;
   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::ALPHA, FEM::TRANSPARENT) IS ERR::Okay,
      "Prepare a cropped scalar source");
   CHECK((not fixture.Render.WorkingSurfaces) and (source.Pixels.Data IS (const uint8_t *)&data[1][2]),
      "Native scalar preparation should borrow the original rows");

   filter_derivatives derivative;
   CHECK(derivative.prepare({}, DEFAULT_SPACING, DEFAULT_SPACING) IS ERR::Okay, "Prepare the default stencil");
   for (const auto kernel : KERNELS) {
      const auto value = derivative.sample(source, 3, 3, kernel);
      CHECK(value.Valid and (value.Height IS 3) and (value.DX IS 3) and (value.DY IS -2),
         "Kernel %d should be exact on a linear ramp", int(kernel));
   }
   data[3][3] = -4;
   CHECK(derivative.sample(source, 3, 3, KERNELS[0]).Height IS -4, "A borrowed row should reflect a changed sample");
   CHECK(not derivative.sample(source, 1, 3, KERNELS[0]).Valid, "Pixels outside the valid crop are missing");
   return true;
}

//********************************************************************************************************************

bool test_rgba_channels(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   objBitmap::create bitmap({ fl::Width(4), fl::Height(3), fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL) });
   CHECK(bitmap.ok(), "Bitmap creation failed");
   const auto &format = *bitmap->ColourFormat;
   const int red = format.RedPos >> 3, green = format.GreenPos >> 3, blue = format.BluePos >> 3;
   const int alpha = format.AlphaPos >> 3;
   auto pixel = bitmap->Data + bitmap->LineWidth + 4;
   pixel[red] = 128;
   pixel[green] = 64;
   pixel[blue] = 32;
   pixel[alpha] = 160;
   std::copy_n(pixel, 4, pixel + 4);
   pixel[4 + alpha] = 0;

   auto view = filter_view(fixture.Render, bitmap.get());
   filter_step producer = {};
   producer.Subregion = { 1, 1, 3, 2 };
   filter_scalar_source source;
   filter_derivatives derivative;
   struct channel_case {
      MCH Channel;
      double Height;
   };
   const channel_case channels[] = {
      { MCH::RED, 128.0 / 255 }, { MCH::GREEN, 64.0 / 255 }, { MCH::BLUE, 32.0 / 255 },
      { MCH::ALPHA, 160.0 / 255 }, { MCH::LUMINANCE, 0.08360270446 }
   };

   for (const auto &channel : channels) {
      CHECK(source.prepare(fixture.Effect, view, &producer, channel.Channel, FEM::TRANSPARENT) IS ERR::Okay,
         "Prepare RGBA channel %d", int(channel.Channel));
      CHECK(source.AllFinite, "Extracted channels should contain only finite heights");
      CHECK((fixture.Render.LiveBytes IS 2 * sizeof(float)) and (source.Pixels.Stride IS 2 * sizeof(float)),
         "Only the producer rectangle should be extracted");
      const auto value = derivative.sample(source, 1, 1, KERNELS[0]);
      const auto clear = derivative.sample(source, 2, 1, KERNELS[0]);
      CHECK(value.Valid and near(value.Height, channel.Height), "Wrong height %g for channel %d", value.Height,
         int(channel.Channel));
      CHECK(clear.Valid and (clear.Height IS 0), "Transparent pixels should yield zero height");
      CHECK(not derivative.sample(source, 0, 1, KERNELS[0]).Valid, "Clear padding is not part of the producer");
      release_filter_surfaces(fixture.Filter, fixture.Render.WorkingSurfaces);
   }

   view.Encoding = CS::LINEAR_RGB;
   CHECK(source.prepare(fixture.Effect, view, &producer, MCH::LUMINANCE, FEM::CLAMP) IS ERR::Okay,
      "Prepare linear RGB luminance");
   CHECK(near(derivative.sample(source, 1, 1, KERNELS[0]).Height, (0.2126 * 128 + 0.7152 * 64 + 0.0722 * 32) / 255),
      "Linear RGB luminance should use the stored values directly");

   view.Alpha = filter_alpha::PREMULTIPLIED;
   CHECK(source.prepare(fixture.Effect, view, &producer, MCH::RED, FEM::CLAMP) IS ERR::Okay,
      "Prepare a premultiplied colour channel");
   CHECK(near(derivative.sample(source, 1, 1, KERNELS[0]).Height, 128.0 / 160),
      "Colour channels should use straight alpha values");
   return true;
}

//********************************************************************************************************************

bool test_edge_modes(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   const float data[] = { 1, 3, 7, 13 };
   const auto view = scalar_view(data, 4, 1);
   filter_scalar_source source;
   filter_derivatives grid, spaced;
   CHECK(spaced.prepare({}, 1.5, DEFAULT_SPACING) IS ERR::Okay, "Prepare a fractional horizontal step");

   struct edge_case {
      FEM Edge;
      double GridSlope, SpacedSlope;
   };
   const edge_case edges[] = {
      { FEM::TRANSPARENT, 1, 4.0 / 3 }, { FEM::CLAMP, 1, 4.0 / 3 },
      { FEM::REPEAT, -5, -5.0 / 3 }, { FEM::MIRROR, 1, 1 }
   };

   for (const auto &edge : edges) {
      CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::LUMINANCE, edge.Edge) IS ERR::Okay,
         "Prepare edge mode %d", int(edge.Edge));
      const auto integer = grid.sample(source, 0, 0, FDM::CENTRAL);
      const auto fractional = spaced.sample(source, 0, 0, FDM::CENTRAL);
      CHECK(integer.Valid and (integer.DX IS edge.GridSlope) and (integer.DY IS 0),
         "Wrong integer edge slope for mode %d", int(edge.Edge));
      CHECK(fractional.Valid and near(fractional.DX, edge.SpacedSlope) and (fractional.DY IS 0),
         "Wrong fractional edge slope for mode %d", int(edge.Edge));
      CHECK(not spaced.sample(source, -1, 0, KERNELS[0]).Valid, "Addressing should extend only the stencil");
   }
   return true;
}

//********************************************************************************************************************

bool test_extended_edges(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   constexpr auto flat = filter_derivative_boundary::FLAT;
   constexpr auto zero = filter_derivative_boundary::ZERO;
   float data[5][4];
   for (auto &row : data) std::fill_n(row, 4, 1.0f);
   const auto view = scalar_view(&data[0][0], 4, 5);
   filter_scalar_source source;
   filter_derivatives grid, spaced;
   CHECK(spaced.prepare({}, 1.5, DEFAULT_SPACING) IS ERR::Okay, "Prepare fractional spacing");

   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::LUMINANCE, FEM::TRANSPARENT) IS ERR::Okay,
      "Prepare a constant transparent-addressed source");
   for (const auto stencil : { &grid, &spaced }) {
      const double slope = stencil->IntegerGrid ? 0.5 : 1.0 / 3.0;
      for (const auto kernel : KERNELS) {
         const auto border = stencil->sample(source, 0, 2, kernel, zero);
         const auto halo = stencil->sample(source, -1, 2, kernel, zero);
         const auto far = stencil->sample(source, -3, 2, kernel, zero);
         const auto legacy = stencil->sample(source, 0, 2, kernel, flat);
         CHECK(border.Valid and near(border.DX, slope) and (border.Height IS 1) and (border.DY IS 0),
            "Zero padding should give a step at the inner border");
         CHECK(halo.Valid and near(halo.DX, slope) and (halo.Height IS 0) and (halo.DY IS 0),
            "Zero padding should give a step at the outer border");
         CHECK(far.Valid and (far.Height IS 0) and (far.DX IS 0) and (far.DY IS 0),
            "The virtual field should be flat beyond the stencil's reach");
         CHECK(legacy.Valid and (legacy.DX IS 0) and (legacy.DY IS 0), "Flat padding should preserve a flat border");
      }
   }

   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::LUMINANCE, FEM::CLAMP) IS ERR::Okay,
      "Prepare a constant clamped source");
   for (const auto stencil : { &grid, &spaced }) {
      for (const auto kernel : KERNELS) {
         for (int x : { -2, -1, 0 }) {
            const auto value = stencil->sample(source, x, 2, kernel, flat, true);
            CHECK(value.Valid and (value.Height IS 1) and (value.DX IS 0) and (value.DY IS 0),
               "Clamping should extend a constant height past the border");
         }
      }
   }

   const float ramp[] = { 1, 3, 7, 13 };
   for (auto &row : data) std::copy_n(ramp, 4, row);
   for (const auto edge : { FEM::REPEAT, FEM::MIRROR }) {
      CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::LUMINANCE, edge) IS ERR::Okay,
         "Prepare a periodic source");
      const int x = (edge IS FEM::REPEAT) ? 5 : 6;
      const double sign = (edge IS FEM::REPEAT) ? 1 : -1;
      for (const auto stencil : { &grid, &spaced }) {
         for (const auto kernel : KERNELS) {
            const auto inside = stencil->sample(source, 1, 2, kernel);
            const auto outside = stencil->sample(source, x, 2, kernel, flat, true);
            CHECK(inside.Valid and outside.Valid and (outside.Height IS inside.Height) and
               near(outside.DX, sign * inside.DX) and (outside.DY IS 0),
               "Extended mode %d should apply the same periodic addressing to the centre and stencil", int(edge));
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_reach(kt::Log &Log)
{
   struct reach_case {
      agg::trans_affine Transform;
      double UnitX, UnitY;
      std::pair<double, double> Central, Smoothed;
   };
   const reach_case cases[] = {
      { { 1, 1, -1, 1, 7, 1 }, DEFAULT_SPACING, DEFAULT_SPACING, { 1, 1 }, { 1, 1 } },
      { { 0, 2, -4, 0, 8, 4 }, 0.5, 0.25, { 1, 1 }, { 1, 1 } },
      { {}, 2.25, 0.5, { 4, 2 }, { 4, 2 } },
      { { 1, 1, -1, 1, 7, 1 }, 1.5, 0.75, { 3, 3 }, { 4, 4 } },
      { { 2, 0.5, -0.25, 1.5, 1, 2 }, 1.5, 1.25, { 4, 3 }, { 5, 4 } }
   };
   filter_derivatives derivative;
   for (const auto &item : cases) {
      CHECK(derivative.prepare(item.Transform, item.UnitX, item.UnitY) IS ERR::Okay, "Prepare a stencil for reach");
      for (const auto kernel : KERNELS) {
         const auto [x, y] = derivative.reach(kernel);
         const auto &expected = (kernel IS FDM::CENTRAL) ? item.Central : item.Smoothed;
         CHECK((x IS expected.first) and (y IS expected.second), "Unexpected reach (%g, %g) for kernel %d",
            x, y, int(kernel));
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_transformed_spacing(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   constexpr int size = 16;
   float data[size][size];
   const auto view = scalar_view(&data[0][0], size, size);
   filter_scalar_source source;
   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::LUMINANCE, FEM::CLAMP) IS ERR::Okay,
      "Prepare a scalar field");

   const agg::trans_affine transforms[] = {
      { 2, 0, 0, 4, 3, -2 }, { 0, 2, -4, 0, 8, 4 },
      agg::trans_affine_rotation(agg::pi / 6), { 2, 0.5, -0.25, 1.5, 1, 2 }
   };
   const double spacings[][2] = {
      { DEFAULT_SPACING, DEFAULT_SPACING }, { 0.75, 1.25 }, { DEFAULT_SPACING, 0.75 }, { 0.5, DEFAULT_SPACING }
   };

   for (const auto &transform : transforms) {
      auto inverse = transform;
      inverse.invert();
      for (int y = 0; y < size; y++) {
         for (int x = 0; x < size; x++) {
            double u = x, v = y;
            inverse.transform(&u, &v);
            data[y][x] = float(0.5 * u - 0.75 * v);
         }
      }

      filter_derivatives derivative;
      for (const auto &spacing : spacings) {
         CHECK(derivative.prepare(transform, spacing[0], spacing[1]) IS ERR::Okay, "Prepare transformed spacing");
         for (const auto kernel : KERNELS) {
            const auto value = derivative.sample(source, 8, 8, kernel);
            CHECK(value.Valid and near(value.DX, 0.5) and near(value.DY, -0.75),
               "Kernel %d changed the user-space slope: %g, %g", int(kernel), value.DX, value.DY);
         }
      }
   }

   filter_derivatives derivative;
   CHECK(derivative.prepare(transforms[0], 0.5, 0.25) IS ERR::Okay and derivative.IntegerGrid,
      "Exact axis-aligned unit spacing should use the integer grid");
   CHECK(derivative.prepare(transforms[1], 0.5, 0.25) IS ERR::Okay and derivative.IntegerGrid,
      "Exact quarter-turn unit spacing should use the integer grid");

   // A change of slope inside the stencil distinguishes each explicit step from a one-pixel difference.

   for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) data[y][x] = float(std::abs(x - 2) + 2 * std::abs(y - 2));
   }
   CHECK(derivative.prepare({}, 2, 2.5) IS ERR::Okay, "Prepare different horizontal and vertical steps");
   for (const auto kernel : KERNELS) {
      const auto value = derivative.sample(source, 3, 3, kernel);
      CHECK(value.Valid and (value.DX IS 0.5) and near(value.DY, 0.8),
         "Kernel %d should respect both explicit step lengths", int(kernel));
   }

   CHECK(derivative.prepare({}, 0, 1) IS ERR::OutOfRange, "Zero spacing should fail");
   CHECK(derivative.prepare({ 1, 1, 1, 1, 0, 0 }, 1, 1) IS ERR::InvalidValue, "A singular transform should fail");
   return true;
}

//********************************************************************************************************************

bool check_axis_samples(kt::Log &Log, const filter_derivatives &Stencil, const filter_scalar_source &Source, int Width)
{
   auto matches = [](const filter_derivative &A, const filter_derivative &B) {
      return (A.Valid IS B.Valid) and (A.Height IS B.Height) and near(A.DX, B.DX, 1e-12) and near(A.DY, B.DY, 1e-12);
   };
   auto reference = Stencil;
   reference.AxisAligned = false; // Force addressed bilinear taps throughout the field.
   for (auto kernel : KERNELS) {
      for (int y : { 0, 1, 5, 7, 8, 10, 14, 15 }) {
         std::vector<filter_derivative> row(Width);
         int count = 0;
         Stencil.sample_row(Source, 0, y, Width, kernel, [&](int X, const filter_derivative &Value) {
            row[X] = Value;
            count++;
         });
         CHECK(count IS Width, "Row sampling must cover the requested span");
         for (int x = 0; x < Width; x++) {
            for (auto boundary : { filter_derivative_boundary::FLAT, filter_derivative_boundary::ZERO }) {
               const auto expected = reference.sample(Source, x, y, kernel, boundary);
               const auto actual = Stencil.sample(Source, x, y, kernel, boundary);
               CHECK(matches(actual, expected), "Kernel %d at (%d, %d), steps (%g, %g), boundary %d",
                  int(kernel), x, y, Stencil.StepXX, Stencil.StepYY, int(boundary));
               if (boundary IS filter_derivative_boundary::FLAT) {
                  CHECK(matches(row[x], expected), "Row mismatch for kernel %d at (%d, %d)", int(kernel), x, y);
               }
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_axis_aligned_sampling(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");

   // Use a cropped field with a padded stride, two full batches and a partial batch.
   constexpr int width = 83, height = 16;
   fixture.Render.FilterRegion = { 0, 0, width, height };
   float data[height][width];
   auto view = scalar_view(&data[0][0], width, height);
   view.Valid = { 2, 1, width - 1, height - 1 };
   filter_scalar_source source;
   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::ALPHA, FEM::TRANSPARENT) IS ERR::Okay,
      "Prepare cropped floating-point heights");
   CHECK(not source.AllFinite, "Borrowed scalar data may have missing samples");

   const double spacings[][2] = { { 2, 3 }, { 3, 2 }, { 1.37, 2.00336 }, { 2.00336, 1.37 }, { 2, 0.75 } };
   filter_derivatives stencil;
   for (bool finite : { true, false }) {
      for (int y = 0; y < height; y++) {
         for (int x = 0; x < width; x++) data[y][x] = float((x * x + 7 * x * y + y * y) % 256) / 255;
      }
      source.AllFinite = finite;
      if (not finite) {
         data[6][9] = INVALID_FILTER_SAMPLE;
         data[8][22] = std::numeric_limits<float>::infinity();
         data[9][25] = -std::numeric_limits<float>::infinity();
      }

      for (const auto &spacing : spacings) {
         for (const auto &matrix : { agg::trans_affine(), agg::trans_affine(-1, 0, 0, 1, 0, 0),
            agg::trans_affine(-1, 0, 0, -1, 0, 0) }) {
            CHECK(stencil.prepare(matrix, spacing[0], spacing[1]) IS ERR::Okay, "Prepare axis-aligned steps");
            const bool integral = (std::floor(spacing[0]) IS spacing[0]) and (std::floor(spacing[1]) IS spacing[1]);
            CHECK(stencil.AxisAligned and (stencil.IntegerStep IS integral), "Unexpected stencil classification");
            if (not check_axis_samples(Log, stencil, source, width)) return false;
         }
      }
   }
   CHECK((stencil.prepare({}, 0x1p36, 2) IS ERR::Okay) and (not stencil.AxisAligned),
      "Steps too large for integer offsets should use addressed taps");
   CHECK((stencil.prepare({}, DEFAULT_SPACING, DEFAULT_SPACING) IS ERR::Okay) and stencil.IntegerGrid and
      (stencil.Horizontal.Pos IS 1) and (stencil.Vertical.Pos IS 1), "Reusing a stencil should restore unit offsets");
   return true;
}

//********************************************************************************************************************

bool test_rotated_edges(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   auto &render = fixture.Render;
   render.Transform = { 1, 1, -1, 1, 7, 1 };
   render.FilterRegion = { 0, 0, 6, 6 };
   auto inverse = render.Transform;
   inverse.invert();
   filter_step producer = {};
   producer.Subregion = render.FilterRegion;

   constexpr int size = 16;
   float data[size][size];
   for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) {
         double u = filter_pixel_centre(x), v = filter_pixel_centre(y);
         inverse.transform(&u, &v);
         data[y][x] = producer.Subregion.hit_test(u, v) ? 7.0f : 100.0f;
      }
   }

   const auto view = scalar_view(&data[0][0], size, size);
   filter_scalar_source source;
   filter_derivatives grid, spaced;
   CHECK(grid.prepare(render.Transform, DEFAULT_SPACING, DEFAULT_SPACING) IS ERR::Okay,
      "Prepare the device grid for a rotated source");
   CHECK(spaced.prepare(render.Transform, 1.5, 0.75) IS ERR::Okay, "Prepare transformed spacing for a rotated source");
   for (const auto edge : { FEM::TRANSPARENT, FEM::CLAMP, FEM::REPEAT, FEM::MIRROR }) {
      CHECK(source.prepare(fixture.Effect, view, &producer, MCH::LUMINANCE, edge) IS ERR::Okay,
         "Prepare a rotated source");
      for (const auto stencil : { &grid, &spaced }) {
         const auto value = stencil->sample(source, 6, 1, KERNELS[0]);
         CHECK(value.Valid and (value.Height IS 7) and (value.DX IS 0) and (value.DY IS 0),
            "Rotated mode %d should ignore padding at the boundary", int(edge));
         CHECK(not stencil->sample(source, 2, 2, KERNELS[0]).Valid,
            "Pixels inside the bounding box but outside the rotated region are missing");
      }
   }

   constexpr auto flat = filter_derivative_boundary::FLAT;
   constexpr auto zero = filter_derivative_boundary::ZERO;
   CHECK(source.prepare(fixture.Effect, view, &producer, MCH::LUMINANCE, FEM::TRANSPARENT) IS ERR::Okay,
      "Prepare a zero-padded rotated source");
   for (const auto stencil : { &grid, &spaced }) {
      for (const auto kernel : KERNELS) {
         const auto halo = stencil->sample(source, 6, 0, kernel, zero);
         CHECK(halo.Valid and (halo.Height IS 0) and (halo.DX > 0),
            "The outer halo should detect the rotated boundary against zero padding");
      }
   }

   CHECK(source.prepare(fixture.Effect, view, &producer, MCH::LUMINANCE, FEM::CLAMP) IS ERR::Okay,
      "Prepare a clamped rotated source");
   for (const auto stencil : { &grid, &spaced }) {
      for (const auto kernel : KERNELS) {
         const auto outside = stencil->sample(source, 2, 2, kernel, flat, true);
         CHECK(outside.Valid and (outside.Height IS 7) and (outside.DX IS 0) and (outside.DY IS 0),
            "The extended centre and stencil should clamp to the rotated region");
      }
   }

   for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) {
         double u = filter_pixel_centre(x), v = filter_pixel_centre(y);
         inverse.transform(&u, &v);
         if (producer.Subregion.hit_test(u, v)) data[y][x] = float(u + 2 * v + 1);
      }
   }

   for (const auto edge : { FEM::REPEAT, FEM::MIRROR }) {
      CHECK(source.prepare(fixture.Effect, view, &producer, MCH::LUMINANCE, edge) IS ERR::Okay,
         "Prepare a rotated periodic ramp");
      // At (u, v) = (9, 2.5), both modes address the interior point (3, 2.5).
      const double dx = (edge IS FEM::REPEAT) ? 1 : -1;
      for (const auto stencil : { &grid, &spaced }) {
         for (const auto kernel : KERNELS) {
            const auto outside = stencil->sample(source, 13, 12, kernel, flat, true);
            CHECK(outside.Valid and (outside.Height IS 9) and near(outside.DX, dx) and near(outside.DY, 2),
               "Rotated mode %d, integer grid %d, kernel %d: height %g, gradient (%g, %g)",
               int(edge), stencil->IntegerGrid, int(kernel), outside.Height, outside.DX, outside.DY);
         }
      }
   }
   return true;
}

//********************************************************************************************************************

bool test_missing_taps(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   const float data[] = { INVALID_FILTER_SAMPLE, 2, 4, std::numeric_limits<float>::infinity(), 8 };
   const auto view = scalar_view(data, 5, 1);
   filter_scalar_source source;
   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::ALPHA, FEM::CLAMP) IS ERR::Okay, "Prepare a scalar field");
   filter_derivatives grid, spaced;
   CHECK(spaced.prepare({}, 1.5, 1) IS ERR::Okay, "Prepare fractional spacing");
   for (const auto stencil : { &grid, &spaced }) {
      for (const auto kernel : KERNELS) {
         const auto finite = stencil->sample(source, 2, 0, kernel);
         CHECK(finite.Valid and (finite.Height IS 4) and (finite.DX IS 1) and (finite.DY IS 0),
            "Invalid neighbours should retain their weight and use the centre height");
         for (int x : { 0, 3 }) {
            const auto invalid = stencil->sample(source, x, 0, kernel);
            CHECK((not invalid.Valid) and (invalid.Height IS 0) and (invalid.DX IS 0) and (invalid.DY IS 0),
               "Invalid centres should give a flat zero result");
         }
         for (int x : { -1, 0, 3 }) {
            CHECK(not stencil->sample(source, x, 0, kernel, filter_derivative_boundary::FLAT, true).Valid,
               "Extended addressing must preserve holes in resolved centres");
         }
      }
   }

   CHECK(source.prepare(fixture.Effect, view, nullptr, MCH::ALPHA, FEM::TRANSPARENT) IS ERR::Okay,
      "Prepare a zero-padded source with missing samples");
   for (const auto stencil : { &grid, &spaced }) {
      const auto value = stencil->sample(source, 0, 0, FDM::CENTRAL, filter_derivative_boundary::ZERO);
      CHECK(value.Valid and (value.Height IS 0) and (value.DX IS 1) and (value.DY IS 0),
         "Zero padding should treat non-finite centres as zero and still measure the slope");
      const auto neighbour = stencil->sample(source, 2, 0, FDM::CENTRAL, filter_derivative_boundary::ZERO);
      const double slope = stencil->IntegerGrid ? -1 : 1;
      CHECK(neighbour.Valid and (neighbour.Height IS 4) and near(neighbour.DX, slope),
         "Zero padding should replace non-finite taps before interpolation");
   }

   auto empty = view;
   empty.Valid = { 0, 0, 0, 0 }; // TClipRectangle() leaves its members uninitialised
   for (const auto edge : { FEM::CLAMP, FEM::REPEAT, FEM::MIRROR }) {
      CHECK(source.prepare(fixture.Effect, empty, nullptr, MCH::ALPHA, edge) IS ERR::Okay, "Prepare an empty source");
      CHECK(not grid.sample(source, 0, 0, FDM::CENTRAL, filter_derivative_boundary::FLAT, true).Valid,
         "Extended addressing should leave an empty source uncovered");
   }
   return true;
}

//********************************************************************************************************************

bool test_required_named_inputs(kt::Log &Log)
{
   derivative_fixture fixture;
   CHECK(fixture.Effect, "Filter creation failed");
   filter_named_input slot { "HeightMap", { .Kind = filter_input_kind::SCALAR_MAP } };
   filter_effect_extension extension { std::span(&slot, 1) };
   fixture.Effect->FilterExtension = &extension;
   auto restore = kt::Defer([&]() { fixture.Effect->FilterExtension = nullptr; });

   auto plan = [&]() {
      filter_plan result;
      return prepare_filter_plan(fixture.Filter, result);
   };
   for (const auto kind : { filter_input_kind::IMAGE, filter_input_kind::SCALAR_MAP, filter_input_kind::VECTOR_MAP,
      filter_input_kind::ANY }) {
      slot.Contract.Kind = kind;
      slot.Contract.Optional = false;
      CHECK(plan() IS ERR::FieldNotSet, "Unset named input of kind %d should fail", int(kind));
      slot.Contract.Optional = true;
      CHECK(plan() IS ERR::Okay, "Unset optional named input of kind %d should be accepted", int(kind));
   }

   slot.Contract.Kind = filter_input_kind::SCALAR_MAP;
   slot.Contract.Optional = false;
   extension.Active = +[](const extFilterEffect *, size_t) { return false; };
   CHECK(plan() IS ERR::Okay, "An inactive named input should be ignored");
   extension.Active = nullptr;
   slot.Source = VSF::GRAPHIC;
   CHECK(plan() IS ERR::Okay, "A required scalar map can be bound to SourceGraphic");
   return true;
}

#undef CHECK

} // namespace derivative_tests

//********************************************************************************************************************

void filter_derivative_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterDerivativeTests");
   log.branch("Running filter derivative unit tests...");

   using namespace derivative_tests;
   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "linear_ramp", test_linear_ramp },
      { "rgba_channels", test_rgba_channels },
      { "edge_modes", test_edge_modes },
      { "extended_edges", test_extended_edges },
      { "reach", test_reach },
      { "transformed_spacing", test_transformed_spacing },
      { "axis_aligned_sampling", test_axis_aligned_sampling },
      { "rotated_edges", test_rotated_edges },
      { "missing_taps", test_missing_taps },
      { "required_named_inputs", test_required_named_inputs }
   };

   int passed = 0;
   for (const auto &[name, test] : tests) {
      if (test(log)) passed++;
      else log.error("Test '%s' failed.", name);
   }

   Passed += passed;
   Total += std::size(tests);
   log.msg("Passed %d of %zu filter derivative tests.", passed, std::size(tests));
}

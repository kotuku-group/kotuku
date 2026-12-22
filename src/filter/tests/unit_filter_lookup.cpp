/*********************************************************************************************************************

Unit tests for LookupFX: coordinate wrapping, the per-draw coordinate pipeline, and drawn lookups whose numerical
inputs and maps are written by test effects so that NaN, -0.0 and out-of-range values can be checked exactly.
Included by classes/filter_lookup.cpp and run through MODTest() with the option "filter:lookup".

*********************************************************************************************************************/

#include <bit>
#include <functional>
#include <utility>
#include <vector>

#include "unit_filter_scene.h"
#include "unit_filter_effect.h"
#include "unit_filter_check.h"

namespace lookup_tests {
constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
constexpr float POS_INF = std::numeric_limits<float>::infinity();

bool same_bits(float A, float B)
{
   return std::bit_cast<uint32_t>(A) IS std::bit_cast<uint32_t>(B);
}

bool same_bits(double A, double B)
{
   return std::bit_cast<uint64_t>(A) IS std::bit_cast<uint64_t>(B);
}

// Equal values, where NaN matches NaN and -0.0 only matches -0.0.

bool same_sample(float A, float B)
{
   return (std::isnan(A) and std::isnan(B)) or same_bits(A, B);
}

//********************************************************************************************************************
// A float producer that writes Value(SceneX, SceneY, Component) to every pixel of its target.  Subregion
// optionally sets the primitive subregion in user coordinates.

using field_function = std::function<float(int, int, int)>;

extLookupTestFX * field_producer(lookup_scene &Scene, const filter_effect_extension &Extension, field_function Value,
   const TClipRectangle<double> *Subregion = nullptr)
{
   auto effect = Subregion ?
      extLookupTestFX::create::local(Scene.owner(), fl::X(Subregion->left), fl::Y(Subregion->top),
         fl::Width(Subregion->width()), fl::Height(Subregion->height())) :
      extLookupTestFX::create::local(Scene.owner());
   if (not effect) return nullptr;
   effect->FilterExtension = &Extension;
   effect->DrawRoutine = [Value](extLookupTestFX *Self) -> ERR {
      filter_surface_view layout;
      float *data;
      const auto format = active_filter_step(Self)->Format;
      if (auto error = get_filter_float_target(Self, format, layout, data); error != ERR::Okay) return error;
      const int components = filter_components(layout.Format);
      for (int y = 0; y < layout.Height; y++) {
         auto row = (float *)((uint8_t *)data + std::ptrdiff_t(y) * layout.Stride);
         for (int x = 0; x < layout.Width; x++) {
            for (int c = 0; c < components; c++) {
               row[x * components + c] = Value(x + layout.OriginX, y + layout.OriginY, c);
            }
         }
      }
      return ERR::Okay;
   };
   return effect;
}

//********************************************************************************************************************
// The last effect of a test filter.  It reads its "Field" and "Reference" inputs at every page pixel centre, without
// interpolation, and stores the values in Field and Reference.  Invalid samples read as NaN.

struct field_capture {
   std::array<filter_named_input, 2> Inputs;
   filter_effect_extension Extension;
   std::vector<float> Field, Reference;
   int Components = 1;
   int Draws = 0;

   explicit field_capture(int pComponents) : Components(pComponents) {
      const auto kind = (Components IS 2) ? filter_input_kind::VECTOR_MAP : filter_input_kind::SCALAR_MAP;
      const filter_input_contract contract = {
         .Kind = kind, .ContributesRegion = false, .Optional = true, .Fallback = { NaN, NaN },
         .NativeOnly = true, .InvalidFallback = true
      };
      Inputs = {{ { "Field", contract }, { "Reference", contract } }};
      Extension = { std::span(Inputs) };
   }

   float field(int X, int Y, int Component = 0) const { return Field[(Y * SIZE + X) * Components + Component]; }
   float reference(int X, int Y, int Component = 0) const {
      return Reference[(Y * SIZE + X) * Components + Component];
   }

   extLookupTestFX * create(lookup_scene &Scene, objFilterEffect *FieldSource, objFilterEffect *ReferenceSource) {
      auto effect = extLookupTestFX::create::local(Scene.owner());
      if (not effect) return nullptr;
      effect->FilterExtension = &Extension;
      if (set_named_filter_input(effect, "Field", VSF::REFERENCE, FieldSource) != ERR::Okay) return nullptr;
      if (ReferenceSource) {
         if (set_named_filter_input(effect, "Reference", VSF::REFERENCE, ReferenceSource) != ERR::Okay) return nullptr;
      }

      effect->DrawRoutine = [this](extLookupTestFX *Self) -> ERR {
         filter_map_view field, reference;
         if (auto error = get_filter_map(Self, "Field", field); error != ERR::Okay) return error;
         if (auto error = get_filter_map(Self, "Reference", reference); error != ERR::Okay) return error;
         Field.assign(SIZE * SIZE * Components, NaN);
         Reference.assign(SIZE * SIZE * Components, NaN);
         for (int y = 0; y < SIZE; y++) {
            for (int x = 0; x < SIZE; x++) {
               const auto a = field.sample(x + 0.5, y + 0.5), b = reference.sample(x + 0.5, y + 0.5);
               for (int c = 0; c < Components; c++) {
                  Field[(y * SIZE + x) * Components + c] = a[c];
                  Reference[(y * SIZE + x) * Components + c] = b[c];
               }
            }
         }
         Draws++;
         return ERR::Okay;
      };
      return effect;
   }
};

const filter_effect_extension glScalarField = { {}, filter_surface_format::SCALAR_F32 };
const filter_effect_extension glVectorField = { {}, filter_surface_format::VECTOR_F32 };

// Distinct values that include negatives, values above 1, -0.0 and an invalid sample at (7, 2).

float test_value(int X, int Y, int Component)
{
   if ((X IS 3) and (Y IS 4)) return -0.0f;
   if ((X IS 5) and (Y IS 5)) return 1.0e6f;
   if ((X IS 7) and (Y IS 2)) return NaN;
   const float value = float((X * SIZE) + Y) * 0.37f - 20.0f;
   return Component ? (0.5f - (2.0f * value)) : value;
}

extLookupFX * create_lookup(lookup_scene &Scene, objFilterEffect *Input)
{
   auto lookup = extLookupFX::create::local(Scene.owner());
   if (not lookup) return nullptr;
   if (Input) {
      if (FILTEREFFECT_SET_Input(lookup, (extFilterEffect *)Input) != ERR::Okay) return nullptr;
   }
   else if (FILTEREFFECT_SET_SourceType(lookup, VSF::GRAPHIC) != ERR::Okay) return nullptr;
   return lookup;
}

//********************************************************************************************************************
// REPEAT wraps to [0, 1) and MIRROR is a triangle wave of period 2.  -0.0 becomes +0.0 and values that round up to
// the period wrap to zero.  Non-finite values stay non-finite.

template<FEM Edge>
bool test_rgba_bilinear(kt::Log &Log)
{
   uint8_t data[80];
   for (int i = 0; i < 80; i++) data[i] = uint8_t(i * 37);
   const filter_rgba_sampler sampler { data, 20, 1, 1, 4, 4 };
   for (int alpha : { -1, 0, 3 }) {
      for (int y = -1; y <= 4; y++) {
         for (int x = -1; x <= 4; x++) {
            auto tap = [&](int X, int Y) { return sampler.pixel(X, Y, Edge); };
            std::array<double, 4> actual, expected;
            filter_rgba_sampler::blend(expected.data(), tap(x, y), tap(x + 1, y), tap(x, y + 1),
               tap(x + 1, y + 1), 0.625, 0.25, alpha);
            sampler.sample<filter_interpolation::BILINEAR, Edge>(actual.data(), x + 0.625, y + 0.25, Edge, alpha);
            CHECK(actual IS expected, "RGBA tap mismatch at %d,%d", x, y);
         }
      }
   }
   return true;
}

bool test_wrap(kt::Log &Log)
{
   using enum FEM;
   const std::tuple<double, FEM, double> cases[] = {
      { 0.25, REPEAT, 0.25 }, { 1.25, REPEAT, 0.25 }, { -0.25, REPEAT, 0.75 }, { 1.0, REPEAT, 0.0 },
      { 3.0, REPEAT, 0.0 }, { -1e-18, REPEAT, 0.0 }, { -0.0, REPEAT, 0.0 }, { 0.0, REPEAT, 0.0 },
      { 0.25, MIRROR, 0.25 }, { 1.25, MIRROR, 0.75 }, { 1.0, MIRROR, 1.0 }, { 2.0, MIRROR, 0.0 },
      { -0.25, MIRROR, 0.25 }, { -1.25, MIRROR, 0.75 }, { 3.5, MIRROR, 0.5 }, { -0.0, MIRROR, 0.0 },
      { -1e-18, MIRROR, 0.0 }
   };

   for (const auto &[value, mode, expected] : cases) {
      const auto result = filter_wrap_normalised(value, mode);
      CHECK(same_bits(result, expected), "wrap(%g, %d) gave %g, expected %g", value, int(mode), result, expected);
   }

   for (auto mode : { REPEAT, MIRROR }) {
      for (double value : { std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
            -std::numeric_limits<double>::infinity() }) {
         CHECK(std::isnan(filter_wrap_normalised(value, mode)), "wrap(%g, %d) must not be finite", value, int(mode));
      }
   }
   return true;
}

//********************************************************************************************************************
// Checks lookup_prepare_axes() against an analytic mapping.  For each local pixel centre P, Expected maps the user
// coordinate Inverse(P) to the user coordinate that should be sampled, whose sample index is Transform(U) - 0.5 plus
// the origin offset.  Unbound axes are used throughout, as in a lookup without maps.

using user_mapping = std::function<std::pair<double, double>(double, double)>;

bool check_axes(kt::Log &Log, const extLookupFX *Lookup, const filter_render_context &Render,
   const TClipRectangle<double> &Region, const user_mapping &Expected, CSTRING Label)
{
   constexpr int ORIGIN_X = 3, ORIGIN_Y = -2;
   auto source_transform = Render.Transform;
   source_transform.translate(ORIGIN_X, ORIGIN_Y);
   const auto axes = lookup_prepare_axes(Lookup, Render, Region, source_transform);
   CHECK(axes.finite(), "%s: coordinate pipeline is not finite", Label);

   for (int y = -2; y < 18; y++) {
      for (int x = -2; x < 18; x++) {
         const double px = filter_pixel_centre(x), py = filter_pixel_centre(y);
         const double nx = axes.IdentityX.apply(px, py), ny = axes.IdentityY.apply(px, py);
         const double sx = lookup_snap(axes.SampleX.apply(nx, ny)), sy = lookup_snap(axes.SampleY.apply(nx, ny));

         double ux = px, uy = py;
         Render.Inverse.transform(&ux, &uy);
         auto [ex, ey] = Expected(ux, uy);
         Render.Transform.transform(&ex, &ey);
         ex += ORIGIN_X - 0.5;
         ey += ORIGIN_Y - 0.5;
         CHECK((std::abs(sx - ex) < 1e-9) and (std::abs(sy - ey) < 1e-9),
            "%s: pixel %d,%d sampled %.12g,%.12g, expected %.12g,%.12g", Label, x, y, sx, sy, ex, ey);
      }
   }
   return true;
}

bool test_coordinate_pipeline(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   auto lookup = extLookupFX::create::local(scene.owner());
   CHECK(lookup, "LookupFX creation failed");

   const TClipRectangle<double> region = { 1.25, -0.5, 13.75, 11.0 };
   const TClipRectangle<double> bounds = { 2.0, 3.0, 12.0, 9.0 };
   const agg::trans_affine transforms[] = {
      agg::trans_affine(),
      agg::trans_affine(1.7, 0, 0, 0.6, 0.3, -0.2),
      agg::trans_affine_rotation(agg::deg2rad(30)) * agg::trans_affine_translation(8, 8),
      agg::trans_affine(-1, 0, 0, 1, 16, 0),
      agg::trans_affine(0.9, 0.2, -0.35, 1.1, 0.5, 0.25)
   };

   const double height = region.height();

   for (const auto &transform : transforms) {
      filter_render_context render {};
      render.Transform = transform;
      render.Inverse = transform;
      render.Inverse.invert();
      render.ClientBounds = bounds;

      // The identity invariant holds exactly in every coordinate mode.

      for (auto units : { VUNIT::USERSPACE, VUNIT::BOUNDING_BOX }) {
         render.PrimitiveUnits = units;
         for (auto mode : { LCM::NORMALISED, LCM::PRIMITIVE }) {
            lookup->CoordinateMode = mode;
            lookup->ScaleX = lookup->ScaleY = 1;
            lookup->OffsetX = lookup->OffsetY = 0;

            auto source_transform = transform;
            source_transform.translate(3, -2);
            const auto axes = lookup_prepare_axes(lookup, render, region, source_transform);
            for (int y = -2; y < 18; y++) {
               for (int x = -2; x < 18; x++) {
                  const double px = filter_pixel_centre(x), py = filter_pixel_centre(y);
                  const double nx = axes.IdentityX.apply(px, py), ny = axes.IdentityY.apply(px, py);
                  const double sx = lookup_snap(axes.SampleX.apply(nx, ny));
                  const double sy = lookup_snap(axes.SampleY.apply(nx, ny));
                  CHECK((sx IS double(x + 3)) and (sy IS double(y - 2)),
                     "Identity at pixel %d,%d (mode %d, units %d) sampled %.17g,%.17g", x, y, int(mode), int(units),
                     sx, sy);
               }
            }
         }
      }

      // NORMALISED flip and scale-offset, relative to the source region.

      lookup->CoordinateMode = LCM::NORMALISED;
      lookup->ScaleX = -1;
      lookup->OffsetX = 1;
      lookup->ScaleY = 0.5;
      lookup->OffsetY = 0.25;
      if (not check_axes(Log, lookup, render, region, [&](double X, double Y) {
         return std::pair(region.left + region.right - X, region.top + (0.5 * (Y - region.top)) + (0.25 * height));
      }, "Normalised flip")) return false;

      // PRIMITIVE offsets in user units.

      lookup->CoordinateMode = LCM::PRIMITIVE;
      lookup->ScaleX = lookup->ScaleY = 1;
      lookup->OffsetX = 3;
      lookup->OffsetY = -1.5;
      render.PrimitiveUnits = VUNIT::USERSPACE;
      if (not check_axes(Log, lookup, render, region, [](double X, double Y) {
         return std::pair(X + 3, Y - 1.5);
      }, "Primitive user space")) return false;

      // PRIMITIVE offsets in fractions of the client's bounding box, with a scale that applies to the box fraction.

      lookup->ScaleX = 2;
      lookup->OffsetX = 0.25;
      lookup->ScaleY = 1;
      lookup->OffsetY = -0.5;
      render.PrimitiveUnits = VUNIT::BOUNDING_BOX;
      if (not check_axes(Log, lookup, render, region, [&](double X, double Y) {
         const double fx = (X - bounds.left) / bounds.width();
         return std::pair(bounds.left + ((2 * fx) + 0.25) * bounds.width(), Y - (0.5 * bounds.height()));
      }, "Primitive bounding box")) return false;

   }
   return true;
}

//********************************************************************************************************************
// Numerical identity: with no maps and the default scale and offset, a lookup returns its SCALAR_F32 or VECTOR_F32
// input bit-exactly for every client transform, except that -0.0 becomes +0.0.

bool test_numeric_identity(kt::Log &Log)
{
   static constexpr CSTRING transforms[] = { nullptr, "rotate(30 8 8)", "scale(-1 1) translate(-16 0)",
      "translate(0.5 0.25) scale(0.9)", "scale(1.5)" };

   for (int components : { 1, 2 }) {
      for (auto transform : transforms) {
         for (auto edge : { FEM::TRANSPARENT, FEM::CLAMP, FEM::REPEAT, FEM::MIRROR }) {
            // Wrapping edge modes fill the corners of a rotated region's bounding box, as TileFX does.
            if (transform and (transform[0] IS 'r') and ((edge IS FEM::REPEAT) or (edge IS FEM::MIRROR))) continue;

            for (auto method : { VSM::BILINEAR, VSM::NEIGHBOUR }) {
               lookup_scene scene(transform);
               CHECK(scene.ready(), "Scene setup failed");
               auto source = field_producer(scene, (components IS 1) ? glScalarField : glVectorField, test_value);
               auto lookup = create_lookup(scene, source);
               CHECK(source and lookup, "Effect creation failed");
               CHECK((LOOKUPFX_SET_EdgeMode(lookup, edge) IS ERR::Okay) and
                  (LOOKUPFX_SET_ResampleMethod(lookup, method) IS ERR::Okay), "Field assignment failed");
               field_capture capture(components);
               CHECK(capture.create(scene, lookup, source), "Capture creation failed");
               CHECK((scene.draw() IS ERR::Okay) and (capture.Draws IS 1), "Draw failed");

               int compared = 0;
               for (int y = 0; y < SIZE; y++) {
                  for (int x = 0; x < SIZE; x++) {
                     for (int c = 0; c < components; c++) {
                        const float ref = capture.reference(x, y, c), out = capture.field(x, y, c);
                        const float expected = std::isnan(ref) ? NaN : ref + 0.0f;
                        CHECK(same_sample(out, expected),
                           "Identity (%d components, '%s', edge %d, method %d) at %d,%d[%d]: %.9g, expected %.9g",
                           components, transform ? transform : "", int(edge), int(method), x, y, c, out, expected);
                        if (not std::isnan(ref)) compared++;
                     }
                  }
               }
               CHECK(compared > SIZE * components, "Too few valid samples were compared (%d)", compared);
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Numerical values are not clamped, -0.0 is written as +0.0, an invalid input sample is not interpolated with its
// neighbours, and bilinear sampling renormalises over the valid taps at the edge of the input region.

bool test_numeric_values(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   auto source = field_producer(scene, glScalarField, test_value);
   auto lookup = create_lookup(scene, source);
   CHECK(source and lookup, "Effect creation failed");
   field_capture capture(1);
   CHECK(capture.create(scene, lookup, source), "Capture creation failed");
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");

   CHECK(same_bits(capture.field(3, 4), 0.0f), "-0.0 must be written as +0.0, got %g", capture.field(3, 4));
   CHECK(same_bits(capture.reference(3, 4), -0.0f), "The producer must supply -0.0");
   CHECK(capture.field(5, 5) IS 1.0e6f, "Values above 1 must not be clamped, got %g", capture.field(5, 5));
   CHECK(capture.field(0, 0) IS -20.0f, "Negative values must not be clamped, got %g", capture.field(0, 0));
   CHECK(std::isnan(capture.field(7, 2)), "An invalid input sample must stay invalid");
   CHECK(std::isfinite(capture.field(6, 2)) and std::isfinite(capture.field(7, 3)),
      "Neighbours of an invalid sample must stay valid");

   // Half a pixel to the right of column 8 with the row constant: the mean of columns 8 and 9.

   lookup->ScaleX = 0;
   lookup->OffsetX = 9.0 / SIZE;
   effect_modified(lookup);
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");
   const float mean = (test_value(8, 9, 0) + test_value(9, 9, 0)) * 0.5f;
   CHECK(std::abs(capture.field(0, 9) - mean) < 1e-4f, "Bilinear midpoint gave %g, expected %g",
      capture.field(0, 9), mean);

   // Between the invalid sample at (7, 2) and its valid neighbour, only the neighbour contributes.

   lookup->OffsetX = 8.0 / SIZE;
   effect_modified(lookup);
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");
   CHECK(capture.field(0, 2) IS test_value(8, 2, 0), "Renormalised tap gave %g, expected %g", capture.field(0, 2),
      test_value(8, 2, 0));

   // Half a pixel beyond the left edge of the input region, with a TRANSPARENT edge, reads the edge sample alone.
   // Clamping the edge gives the same value, and a full pixel beyond the edge is invalid.

   lookup->OffsetX = 0;
   effect_modified(lookup);
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");
   CHECK(capture.field(4, 6) IS test_value(0, 6, 0), "Edge renormalisation gave %g, expected %g",
      capture.field(4, 6), test_value(0, 6, 0));

   lookup->OffsetX = -0.5 / SIZE;
   effect_modified(lookup);
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");
   CHECK(std::isnan(capture.field(4, 6)), "A sample a pixel beyond the region must be invalid, got %g",
      capture.field(4, 6));
   CHECK(LOOKUPFX_SET_EdgeMode(lookup, FEM::CLAMP) IS ERR::Okay, "EdgeMode assignment failed");
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");
   CHECK(capture.field(4, 6) IS test_value(0, 6, 0), "Clamped edge gave %g, expected %g", capture.field(4, 6),
      test_value(0, 6, 0));
   return true;
}

//********************************************************************************************************************
// REPEAT keeps an exact period over a source region that is a fractional number of pixels wide (D10).  Wrapping
// pixel indices instead would give a period of 10 or 11 pixels.

bool test_fractional_period(kt::Log &Log)
{
   constexpr double REGION = 10.5;
   lookup_scene scene(nullptr, REGION);
   CHECK(scene.ready(), "Scene setup failed");
   auto source = field_producer(scene, glScalarField, [](int X, int, int) { return float(X); });
   auto lookup = create_lookup(scene, source);
   CHECK(source and lookup, "Effect creation failed");
   CHECK((LOOKUPFX_SET_EdgeMode(lookup, FEM::REPEAT) IS ERR::Okay) and
      (LOOKUPFX_SET_ResampleMethod(lookup, VSM::NEIGHBOUR) IS ERR::Okay), "Field assignment failed");
   lookup->ScaleX = 2.5;
   field_capture capture(1);
   CHECK(capture.create(scene, lookup, nullptr), "Capture creation failed");
   CHECK(scene.draw() IS ERR::Okay, "Draw failed");

   for (int x = 0; x < 10; x++) {
      const double n = filter_wrap_normalised(2.5 * (x + 0.5) / REGION, FEM::REPEAT);
      const float expected = float(std::nearbyint((n * REGION) - 0.5));
      CHECK(capture.field(x, 3) IS expected, "Column %d read %g, expected %g", x, capture.field(x, 3), expected);
   }
   CHECK(std::isnan(capture.field(12, 3)), "Output beyond the filter region must be invalid");
   return true;
}

//********************************************************************************************************************
// Coordinates from a VECTOR_F32 map, and invalid map samples (D8).  A map that transposes the page is checked
// against the input, then NaN and infinite map samples must leave the output empty or invalid.

bool test_coordinate_maps(kt::Log &Log)
{
   auto transpose = [](int X, int Y, int Component) {
      if ((X IS 2) and (Y IS 9)) return NaN;
      if ((X IS 11) and (Y IS 4)) return Component ? POS_INF : 0.5f;
      return (Component ? (X + 0.5f) : (Y + 0.5f)) / float(SIZE);
   };

   // Numerical input.

   {
      lookup_scene scene;
      CHECK(scene.ready(), "Scene setup failed");
      auto source = field_producer(scene, glScalarField, test_value);
      auto map = field_producer(scene, glVectorField, transpose);
      auto lookup = create_lookup(scene, source);
      CHECK(source and map and lookup, "Effect creation failed");
      CHECK(LOOKUPFX_SET_Coordinates(lookup, map) IS ERR::Okay, "Coordinates assignment failed");
      field_capture capture(1);
      CHECK(capture.create(scene, lookup, source), "Capture creation failed");
      CHECK(scene.draw() IS ERR::Okay, "Draw failed");

      for (int y = 0; y < SIZE; y++) {
         for (int x = 0; x < SIZE; x++) {
            const bool invalid = ((x IS 2) and (y IS 9)) or ((x IS 11) and (y IS 4));
            const float ref = capture.reference(y, x);
            const float expected = (invalid or std::isnan(ref)) ? NaN : ref + 0.0f;
            CHECK(same_sample(capture.field(x, y), expected), "Transposed lookup at %d,%d gave %g, expected %g",
               x, y, capture.field(x, y), expected);
         }
      }
   }

   // RGBA8 input, with the same map split into scalar XMap and YMap fields.

   {
      lookup_scene scene;
      CHECK(scene.ready(), "Scene setup failed");
      auto map_x = field_producer(scene, glScalarField, [&](int X, int Y, int) { return transpose(X, Y, 0); });
      auto map_y = field_producer(scene, glScalarField, [&](int X, int Y, int) { return transpose(X, Y, 1); });
      auto lookup = create_lookup(scene, nullptr);
      CHECK(map_x and map_y and lookup, "Effect creation failed");
      CHECK((LOOKUPFX_SET_XMap(lookup, map_x) IS ERR::Okay) and (LOOKUPFX_SET_YMap(lookup, map_y) IS ERR::Okay),
         "Map assignment failed");
      CHECK(scene.draw() IS ERR::Okay, "Draw failed");
      for (int y = 0; y < SIZE; y++) {
         for (int x = 0; x < SIZE; x++) {
            const bool invalid = ((x IS 2) and (y IS 9)) or ((x IS 11) and (y IS 4));
            const auto alpha = scene.alpha(x, y);
            CHECK(alpha IS (invalid ? 0 : 255), "RGBA8 lookup alpha at %d,%d was %d", x, y, alpha);
         }
      }

      // The unbound Y axis falls back to the identity coordinate rather than reading the NaN fallback.

      CHECK(LOOKUPFX_SET_YMap(lookup, nullptr) IS ERR::Okay, "YMap could not be cleared");
      CHECK(scene.draw() IS ERR::Okay, "Draw failed");
      CHECK((scene.alpha(11, 4) IS 255) and (scene.alpha(2, 9) IS 0), "XMap alone gave the wrong coverage");
   }
   return true;
}

//********************************************************************************************************************
// The vector map transposes the axes and compresses source columns by two.  Its estimate uses the surviving
// neighbour at an invalid map boundary, and filtering discards invalid numerical results.

bool test_numeric_minification(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   auto source = field_producer(scene, glVectorField, [](int X, int Y, int Component) {
      if ((Y IS 2) or ((Y IS 1) and (X & 1) and Component)) return NaN;
      const float value = (X & 1) ? 24.0f : -8.0f;
      return Component ? (0.5f - 2.0f * value) : value;
   });
   auto coordinates = field_producer(scene, glVectorField, [](int X, int Y, int Component) {
      if ((X IS 3) and (Y IS 4)) return NaN;
      return (Component ? (X + 0.5f) : (2.0f * Y + 0.5f)) / SIZE;
   });
   auto lookup = create_lookup(scene, source);
   CHECK(source and coordinates and lookup, "Effect creation failed");
   CHECK(LOOKUPFX_SET_Coordinates(lookup, coordinates) IS ERR::Okay, "Coordinates assignment failed");
   CHECK(LOOKUPFX_SET_EdgeMode(lookup, FEM::REPEAT) IS ERR::Okay, "EdgeMode assignment failed");
   field_capture capture(2);
   CHECK(capture.create(scene, lookup, nullptr), "Capture creation failed");
   CHECK((scene.draw() IS ERR::Okay) and (capture.Draws IS 1), "Draw failed");

   for (int y = 0; y < SIZE; y++) {
      CHECK((capture.field(0, y, 0) IS 8.0f) and (capture.field(0, y, 1) IS -15.5f),
         "Minified vector stripes at row %d gave (%g, %g)", y, capture.field(0, y, 0), capture.field(0, y, 1));
      CHECK((capture.field(1, y, 0) IS -8.0f) and (capture.field(1, y, 1) IS 16.5f),
         "Invalid vector taps at row %d must be excluded", y);
      CHECK(std::isnan(capture.field(2, y, 0)) and std::isnan(capture.field(2, y, 1)),
         "An entirely invalid footprint at row %d must stay invalid", y);
   }
   CHECK((capture.field(3, 3, 0) IS 8.0f) and (capture.field(3, 5, 0) IS 8.0f),
      "A missing neighbour must use the one-sided derivative");
   CHECK(std::isnan(capture.field(3, 4, 0)) and std::isnan(capture.field(3, 4, 1)),
      "An invalid map centre must stay invalid");
   return true;
}

//********************************************************************************************************************
// A two-pixel footprint averages alternating columns equally.  Its centre lies a quarter of the way from an even
// column to an odd one, so single-tap bilinear, nearest and supersampled results are all distinct.

bool test_float_antialias(kt::Log &Log)
{
   using enum filter_surface_format;
   for (auto format : { SCALAR_F32, VECTOR_F32, RGBA_F32 }) {
      const filter_effect_extension extension = { {}, format };
      lookup_scene scene;
      CHECK(scene.ready(), "Scene setup failed");
      scene.Scene->setCompliance(VSC::NONE);
      if (format IS RGBA_F32) CHECK(scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay, "Set HDR precision");
      auto source = field_producer(scene, extension, [](int X, int Y, int Component) {
         if (Component IS 3) return 1.0f;
         return ((X & 1) ? 20.0f : -4.0f) + Component;
      });
      auto map = field_producer(scene, glVectorField, [](int X, int Y, int Component) {
         return (Component ? Y + 0.5f : X * 2 + 0.75f) / SIZE;
      });
      auto lookup = create_lookup(scene, source);
      CHECK(source and map and lookup, "Effect creation failed");
      CHECK(LOOKUPFX_SET_Coordinates(lookup, map) IS ERR::Okay, "Bind coordinates");
      CHECK(lookup->Antialias IS 1, "Antialias must default to enabled");
      const int channels = filter_components(format);
      std::vector<float> samples(SIZE * SIZE * channels);
      for (auto method : { VSM::BILINEAR, VSM::AUTO, VSM::NEIGHBOUR }) {
         CHECK(LOOKUPFX_SET_ResampleMethod(lookup, method) IS ERR::Okay, "Set resampling method");
         for (int enabled : { 1, 0, 1 }) {
            const auto revision = lookup->EditRevision;
            const bool changed = lookup->Antialias != enabled;
            CHECK(LOOKUPFX_SET_Antialias(lookup, enabled) IS ERR::Okay, "Set antialias");
            CHECK((lookup->EditRevision != revision) IS changed, "Only a change should invalidate the step");
            CHECK(scene.Filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate lookup");
            const float value = (method IS VSM::NEIGHBOUR) ? -4.0f : (enabled ? 8.0f : 2.0f);
            for (int c = 0; c < channels; c++) {
               const auto actual = samples[(SIZE * 3 + 3) * channels + c];
               const float expected = (c IS 3) ? 1.0f : value + c;
               CHECK(actual IS expected, "Format %d method %d antialias %d channel %d gave %g, expected %g",
                  int(format), int(method), enabled, c, actual, expected);
            }
         }
      }
   }
   return true;
}

//********************************************************************************************************************
// Apply the same compression without a coordinate map.  The two colours also encode unit X and Z normals, which
// must be normalised after interpolation even when the footprint contains only one bilinear sample.

bool test_byte_antialias(kt::Log &Log)
{
   for (bool normal : { false, true }) {
      lookup_scene scene;
      CHECK(scene.ready(), "Scene setup failed");
      auto source = extLookupTestFX::create::local(scene.owner());
      auto lookup = create_lookup(scene, source);
      CHECK(source and lookup, "Effect creation failed");
      source->DrawRoutine = [normal](extLookupTestFX *Self) {
         Self->Filter->Render->Plan.Steps.front().Operation.NormalMap = normal;
         const auto target = Self->Target;
         const auto &format = *target->ColourFormat;
         for (int y = 0; y < target->Height; y++) {
            auto pixel = target->Data + y * target->LineWidth;
            for (int x = 0; x < target->Width; x++, pixel += 4) {
               pixel[format.RedPos >> 3] = (x & 1) ? 128 : 255;
               pixel[format.GreenPos >> 3] = 128;
               pixel[format.BluePos >> 3] = (x & 1) ? 255 : 128;
               pixel[format.AlphaPos >> 3] = 255;
            }
         }
         return ERR::Okay;
      };
      lookup->ScaleX = 2;
      lookup->OffsetX = -0.25 / SIZE;
      std::array<float, SIZE * SIZE * 4> samples;
      for (int enabled : { 1, 0 }) {
         CHECK(LOOKUPFX_SET_Antialias(lookup, enabled) IS ERR::Okay, "Set antialias");
         CHECK(scene.Filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate lookup");
         const auto pixel = samples.data() + (SIZE * 3 + 3) * 4;
         const int red = normal ? (enabled ? 218 : 248) : (enabled ? 192 : 223);
         const int blue = normal ? (enabled ? 218 : 168) : (enabled ? 192 : 160);
         CHECK((std::lround(pixel[0] * 255) IS red) and (std::lround(pixel[2] * 255) IS blue) and (pixel[3] IS 1),
            "Normal %d antialias %d gave red %g and blue %g", normal, enabled, pixel[0] * 255, pixel[2] * 255);
      }
   }
   return true;
}

//********************************************************************************************************************
// Edge modes under rotation.  The input is a constant tile surrounded by a poison value, which marks pixels inside
// the tile's device bounding box but outside the rotated tile.  Lookups beyond the tile must wrap, mirror or clamp
// into the rotated tile, so every output pixel whose centre is inside the rotated filter region reads the constant.

bool test_rotated_edges(kt::Log &Log)
{
   constexpr float TILE = 7.5f, POISON = 1000.0f;
   const double angle = agg::deg2rad(30);
   const double cos_a = std::cos(angle), sin_a = std::sin(angle);

   // Inverse of rotate(30 8 8), from a scene coordinate to user space.
   auto to_user = [=](double X, double Y) {
      const double dx = X - 8, dy = Y - 8;
      return std::pair(8 + (dx * cos_a) + (dy * sin_a), 8 - (dx * sin_a) + (dy * cos_a));
   };

   for (auto edge : { FEM::REPEAT, FEM::MIRROR, FEM::CLAMP }) {
      for (auto method : { VSM::BILINEAR, VSM::NEIGHBOUR }) {
         lookup_scene scene("rotate(30 8 8)");
         CHECK(scene.ready(), "Scene setup failed");
         const TClipRectangle<double> tile = { 4, 4, 12, 12 };
         auto source = field_producer(scene, glScalarField, [&](int X, int Y, int) {
            const auto [ux, uy] = to_user(X + 0.5, Y + 0.5);
            return ((ux >= 4) and (ux < 12) and (uy >= 4) and (uy < 12)) ? TILE : POISON;
         }, &tile);
         CHECK(source, "Producer creation failed");
         auto lookup = create_lookup(scene, source);
         CHECK(lookup, "LookupFX creation failed");
         CHECK((LOOKUPFX_SET_EdgeMode(lookup, edge) IS ERR::Okay) and
            (LOOKUPFX_SET_ResampleMethod(lookup, method) IS ERR::Okay), "Field assignment failed");
         lookup->ScaleX = lookup->ScaleY = 2;
         lookup->OffsetX = lookup->OffsetY = -0.5;
         field_capture capture(1);
         CHECK(capture.create(scene, lookup, nullptr), "Capture creation failed");
         CHECK((scene.draw() IS ERR::Okay) and (capture.Draws IS 1), "Draw failed");

         int compared = 0;
         for (int y = 0; y < SIZE; y++) {
            for (int x = 0; x < SIZE; x++) {
               const auto [ux, uy] = to_user(x + 0.5, y + 0.5);
               if ((ux < 0) or (ux >= SIZE) or (uy < 0) or (uy >= SIZE)) continue;
               CHECK(capture.field(x, y) IS TILE, "Edge %d, method %d at %d,%d read %g, expected %g", int(edge),
                  int(method), x, y, capture.field(x, y), TILE);
               compared++;
            }
         }
         CHECK(compared > 150, "Too few pixels were compared (%d)", compared);
      }
   }
   return true;
}

//********************************************************************************************************************
// Binding Coordinates alongside XMap without the setters is rejected when drawing.  Clearing the conflict restores
// the draw.

bool test_conflicting_maps(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Scene setup failed");
   auto source = field_producer(scene, glScalarField, test_value);
   auto x_map = field_producer(scene, glScalarField, [](int, int, int) { return 0.5f; });
   auto coordinates = field_producer(scene, glVectorField, [](int, int, int) { return 8.5f / SIZE; });
   auto lookup = create_lookup(scene, source);
   CHECK(source and x_map and coordinates and lookup, "Effect creation failed");
   field_capture capture(1);
   CHECK(capture.create(scene, lookup, nullptr), "Capture creation failed");

   CHECK(LOOKUPFX_SET_XMap(lookup, x_map) IS ERR::Okay, "XMap assignment failed");
   CHECK(LOOKUPFX_SET_Coordinates(lookup, coordinates) IS ERR::InvalidState, "The setter must refuse Coordinates");
   CHECK(set_named_filter_input(lookup, "Coordinates", VSF::REFERENCE, coordinates) IS ERR::Okay,
      "Direct binding failed");
   scene.draw();
   CHECK(capture.Draws IS 0, "A conflicting lookup must fail before later effects draw");

   CHECK(LOOKUPFX_SET_XMap(lookup, nullptr) IS ERR::Okay, "XMap could not be cleared");
   CHECK((scene.draw() IS ERR::Okay) and (capture.Draws IS 1), "Draw failed after the conflict was cleared");
   CHECK(capture.field(4, 4) IS test_value(8, 8, 0), "Constant coordinates gave %g, expected %g",
      capture.field(4, 4), test_value(8, 8, 0));
   return true;
}

#undef CHECK

} // namespace lookup_tests

//********************************************************************************************************************

void filter_lookup_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterLookupTests");
   log.branch("Running LookupFX unit tests...");

   auto test_class = lookup_tests::register_test_class();
   if (not test_class.ok()) {
      Total++;
      log.error("The test effect class could not be registered.");
      return;
   }

   static constexpr std::pair<CSTRING, bool (*)(kt::Log &)> tests[] = {
      { "rgba_clamp", lookup_tests::test_rgba_bilinear<FEM::CLAMP> },
      { "rgba_repeat", lookup_tests::test_rgba_bilinear<FEM::REPEAT> },
      { "rgba_mirror", lookup_tests::test_rgba_bilinear<FEM::MIRROR> },
      { "rgba_transparent", lookup_tests::test_rgba_bilinear<FEM::TRANSPARENT> },
      { "wrap", lookup_tests::test_wrap },
      { "coordinate_pipeline", lookup_tests::test_coordinate_pipeline },
      { "numeric_identity", lookup_tests::test_numeric_identity },
      { "numeric_values", lookup_tests::test_numeric_values },
      { "fractional_period", lookup_tests::test_fractional_period },
      { "coordinate_maps", lookup_tests::test_coordinate_maps },
      { "numeric_minification", lookup_tests::test_numeric_minification },
      { "float_antialias", lookup_tests::test_float_antialias },
      { "byte_antialias", lookup_tests::test_byte_antialias },
      { "rotated_edges", lookup_tests::test_rotated_edges },
      { "conflicting_maps", lookup_tests::test_conflicting_maps }
   };

   for (const auto &[name, test] : tests) {
      Total++;
      if (test(log)) Passed++;
      else log.error("Test '%s' failed.", name);
   }

   log.msg("Passed %d of %d LookupFX tests.", Passed, Total);
}

// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#include "filter_cache.h"
#include "filter_resample.h"
#include "math_fusion.h"
#include "unit_filter_check.h"
#include "unit_filter_effect.h"
#include "unit_filter_scene.h"
#include <kotuku/modules/filesystem.h>
#include <numbers>

namespace {

using namespace lookup_tests;
using enum filter_surface_format;
using pixel = std::array<float, 4>;

static_assert(is_float_format(RGBA_F32) and is_colour_format(RGBA_F32) and (not is_numeric_format(RGBA_F32)));
static_assert((filter_components(RGBA_F32) IS 4) and (filter_pixel_bytes(RGBA_F32) IS 16));

bool test_samples(kt::Log &Log)
{
   std::array<pixel, 2> data = {{ { 4, -1, 0.5f, 0.75f }, {} }};
   filter_map_view map;
   map.Source = { .Data = (const uint8_t *)data.data(), .Width = 2, .Height = 1, .Stride = 32,
      .Encoding = CS::LINEAR_RGB, .Valid = { 0, 0, 2, 1 }, .Format = RGBA_F32 };
   map.Contract = { .Kind = filter_input_kind::VECTOR_MAP, .XChannel = filter_map_channel::LUMINANCE,
      .YChannel = filter_map_channel::ALPHA, .Fallback = { -1, -2 }, .TransparentFallback = true };
   CHECK(supports_filter_input(RGBA_F32, map.Contract), "A colour image can supply a vector map");
   map.Contract.NativeOnly = true;
   CHECK(not supports_filter_input(RGBA_F32, map.Contract), "Native vector maps must remain numerical");
   map.Contract.NativeOnly = false;
   auto pair = map.sample(0.5, 0.5);
   CHECK((std::abs(pair[0] - 0.1713f) < 1e-6f) and (pair[1] IS 0.75f), "Linear luminance and alpha");
   pair = map.sample(1.5, 0.5);
   CHECK((pair[0] IS -1) and (pair[1] IS 0), "Only colour channels use the transparent fallback");

   const auto hash = hash_filter_surface_view(map.Source);
   for (auto &component : data.back()) {
      component = 1;
      CHECK(hash_filter_surface_view(map.Source) != hash, "The cache must hash all four channels of the last pixel");
      component = -0.0f;
      CHECK(hash_filter_surface_view(map.Source) IS hash, "Signed zero must be canonical");
   }

   auto &out = data.back();
   write_hdr_pixel(out.data(), -2, 4, INVALID_FILTER_SAMPLE, 2);
   const pixel expected = { -2, 4, 0, 1 };
   CHECK(out IS expected, "Clamp coverage and sanitise non-finite values without clipping finite colour");
   write_hdr_pixel(out.data(), 3, 4, 5, std::numeric_limits<float>::infinity());
   CHECK(out IS pixel{}, "Invalid coverage must give transparent black");
   return true;
}

bool test_resampling(kt::Log &Log)
{
   using namespace filter_resample;
   const std::array<pixel, 2> data = {{ { 4, -1, 0.25f, 1 }, { 100, 200, 300, 0 } }};
   const filter_surface_view source = { .Data = (const uint8_t *)data.data(), .Width = 2, .Height = 1,
      .Stride = 32, .Encoding = CS::LINEAR_RGB, .Valid = { 0, 0, 2, 1 }, .Format = RGBA_F32 };
   std::array<pixel, 8> pixels;
   target_view target = { { (uint8_t *)pixels.data(), sizeof(pixels) }, { 0, 0, 4, 2 }, 64, 2 };
   for (auto method : { VSM::NEIGHBOUR, VSM::BILINEAR, VSM::BICUBIC }) {
      CHECK(resample(source, 1, target, { .Method = method }) IS ERR::Okay, "Resample method %d", int(method));
      CHECK((pixels.front() IS data.front()) and (pixels.back() IS pixel{}), "Clamp overshoot and clear zero alpha");
      const float alpha = pixels[1][3];
      if (method IS VSM::NEIGHBOUR) CHECK(alpha IS 1, "Nearest coverage");
      if (method IS VSM::BILINEAR) CHECK(alpha IS 0.75f, "Bilinear coverage");
      if (method IS VSM::BICUBIC) CHECK((alpha > 0.75f) and (alpha < 1), "Cubic coverage");
      for (const auto &p : pixels) {
         if (p[3] > 0) {
            CHECK((p[0] IS 4) and (p[1] IS -1) and (p[2] IS 0.25f), "Transparent taps must not bleed colour");
         }
      }
   }
   target.Stride = 32;
   CHECK(resample(source, 1, target) IS ERR::InvalidValue, "Reject a short HDR row");
   return true;
}

// Exercise the real planner, pool, clipper and delivery paths without relying on an upgraded colour effect.

bool test_pipeline(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create HDR scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   CHECK(filter->setPrecision(VFP::HDR) IS ERR::Okay, "Opt into HDR");
   auto effect = extLookupTestFX::create::local(scene.owner(), fl::X(2), fl::Y(2), fl::Width(8), fl::Height(8));
   CHECK(effect, "Create HDR producer");
   effect->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view view;
      float *data;
      if (auto error = get_hdr_target(Self, view, data); error != ERR::Okay) return error;
      if (view.Bitmap or Self->Target or (view.Encoding != CS::LINEAR_RGB) or
          (view.Alpha != filter_alpha::STRAIGHT) or (view.Stride != view.Width * 16)) return ERR::InvalidState;
      for (int i = 0; i < view.Width * view.Height * 4; i += 4) {
         for (int c = 0; c < 4; ++c) if (data[i + c] != 0) return ERR::InvalidState;
         write_hdr_pixel(data + i, 3.125f, 0.5f, -0.25f, 0.5f);
      }
      return ERR::Okay;
   };

   std::array<float, SIZE * SIZE * 4> samples;
   constexpr int offset = (SIZE * 4 + 4) * 4;
   for (double scale : { 1.0, 2.0 }) {
      CHECK(effect->setResolutionScale(scale) IS ERR::Okay, "Change HDR resolution");
      CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate HDR");
      for (int y = 0; y < SIZE; ++y) {
         for (int x = 0; x < SIZE; ++x) {
            const auto p = samples.data() + (y * SIZE + x) * 4;
            if ((x >= 2) and (y >= 2) and (x < 10) and (y < 10)) {
               CHECK((p[0] IS 3.125f) and (p[1] IS 0.5f) and (p[2] IS -0.25f) and (p[3] IS 0.5f),
                  "Evaluate must preserve raw HDR colour and alpha at %d,%d", x, y);
            }
            else CHECK((p[0] IS 0) and (p[1] IS 0) and (p[2] IS 0) and (p[3] IS 0), "Clear margins at %d,%d", x, y);
         }
      }
      CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Encode HDR for RenderTo");
      const auto format = scene.Bitmap->ColourFormat;
      const auto p = scene.Bitmap->Data + 4 * scene.Bitmap->LineWidth + 16;
      CHECK((p[format->RedPos >> 3] IS 255) and (p[format->GreenPos >> 3] IS 188) and
         (p[format->BluePos >> 3] IS 0) and (p[format->AlphaPos >> 3] IS 128), "Encode straight sRGB with clipping");
      scene.Bitmap->ColourSpace = CS::LINEAR_RGB;
      scene.Bitmap->Flags |= BMF::PREMUL;
      CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Render linear premultiplied bytes");
      CHECK((p[format->RedPos >> 3] IS 128) and (p[format->GreenPos >> 3] IS 64) and
         (p[format->BluePos >> 3] IS 0) and (p[format->AlphaPos >> 3] IS 128), "Premultiply in target space");
      scene.Bitmap->ColourSpace = CS::SRGB;
      scene.Bitmap->Flags &= ~BMF::PREMUL;
      CHECK((scene.draw() IS ERR::Okay) and (scene.alpha(4, 4) IS 128) and (scene.alpha(0, 0) IS 0),
         "Composite the converted image");
   }

   auto tile = objTileFX::create::local(scene.owner());
   CHECK(tile and (tile->setInput(effect) IS ERR::Okay), "Bind the HDR tile input");
   filter_plan plan;
   CHECK((prepare_filter_plan(filter, plan) IS ERR::Okay) and (plan.Final->Format IS RGBA_F32), "TileFX inherits HDR");
   CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Tile on the output grid");
   CHECK((samples[offset] IS 3.125f) and (samples[offset + 2] IS -0.25f), "Tiled colour remains unclamped");
   CHECK(filter->bindMap(VFM::DIFFUSE, effect, MCH::RED) IS ERR::Okay, "Bind HDR diffuse");
   CHECK((available_filter_maps(filter) & VFM::DIFFUSE) != VFM::NIL, "Expose HDR diffuse");
   filter->OutputMode = VFM::DIFFUSE;
   CHECK((filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay) and (samples[offset] IS 3.125f),
      "Direct diffuse evaluation preserves radiance");
   CHECK(filter->renderTo(scene.Bitmap.get(), nullptr) IS ERR::Okay, "Export HDR diffuse to a bitmap");

   filter->OutputMode = VFM::FINAL;
   CHECK(effect->setResolutionScale(1) IS ERR::Okay, "Match the feedback grid");
   auto feedback = objFeedbackFX::create::local(scene.owner());
   CHECK(feedback and (feedback->setSourceType(VSF::NONE) IS ERR::Okay) and
      (feedback->setFeedbackSource(effect) IS ERR::Okay), "Capture an HDR frame");
   CHECK((filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay) and (samples[offset + 3] IS 0),
      "Feedback starts transparent");
   CHECK(feedback->setDecay(0.5) IS ERR::Okay, "Fade the retained frame");
   CHECK((filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay) and (samples[offset] IS 3.125f) and
      (samples[offset + 1] IS 0.5f) and (samples[offset + 2] IS -0.25f) and (samples[offset + 3] IS 0.25f),
      "Feedback retains scene-linear colour and fades coverage");

   auto flood = objFloodFX::create::local(scene.owner());
   CHECK(flood and (flood->setColour({ 4, 0.5f, -1, 0.25f }) IS ERR::Okay), "Set extended linear FRGB");
   CHECK((filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay) and (samples[offset] IS 4) and
      (samples[offset + 1] IS 0.5f) and (samples[offset + 2] IS -1) and (samples[offset + 3] IS 0.25f),
      "Flood preserves floating point radiance and coverage");
   return true;
}

bool test_normal_plan(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create HDR normal fixture");
   scene.Scene->setCompliance(VSC::NONE);
   CHECK(scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay, "Select HDR");
   auto image = objImageFX::create::local(scene.owner());
   auto tile = objTileFX::create::local(scene.owner());
   auto lookup = objLookupFX::create::local(scene.owner());
   auto extract = objChannelFX::create::local(scene.owner());
   CHECK(image and tile and lookup and extract, "Create normal map pipeline");

   for (auto mode : { VFM::NORMAL, VFM::DIFFUSE }) {
      const auto revision = scene.Filter->GraphRevision.load();
      CHECK((image->setSurfaceMap(mode) IS ERR::Okay) and (scene.Filter->GraphRevision != revision),
         "Changing the image data kind must invalidate the plan");
      filter_plan plan;
      CHECK((prepare_filter_plan(scene.Filter, plan, filter_output_format::ANY) IS ERR::Okay) and
         (plan.Steps.size() IS 4), "Plan the image through tile and lookup");
      const bool normal = mode IS VFM::NORMAL;
      for (size_t i = 0; i < 3; ++i) {
         const auto &step = plan.Steps[i];
         const auto format = (normal or (i IS 0)) ? RGBA8 : RGBA_F32;
         CHECK((step.Operation.NormalMap IS normal) and (step.Format IS format),
            "Preserve byte normals and promote ordinary colour at step %zu", i);
      }
      CHECK((plan.Final->Format IS SCALAR_F32) and (not plan.Final->Operation.NormalMap),
         "Extraction terminates normal propagation");
   }
   return true;
}

// Alternating the working colour space forces separate draws without changing linear HDR arithmetic.
// Cross a strip boundary and vary coverage so that both alpha clamping and hidden RGB affect later steps.

bool test_math_fusion(kt::Log &Log)
{
   constexpr int WIDTH = math_kernels::STRIP_WIDTH + 3;
   using samples = std::array<float, WIDTH * SIZE * 4>;
   samples reference, fused;

   for (bool fuse : { false, true }) {
      lookup_scene scene(nullptr, WIDTH);
      CHECK(scene.ready(), "Create HDR MathFX scene");
      scene.Scene->setCompliance(VSC::NONE);
      CHECK(scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay, "Enable HDR arithmetic");
      auto source = extLookupTestFX::create::local(scene.owner());
      CHECK(source, "Create a float colour input");
      source->DrawRoutine = [](extLookupTestFX *Self) {
         filter_surface_view view;
         float *data;
         if (auto error = get_hdr_target(Self, view, data); error != ERR::Okay) return error;
         for (int y = 0; y < view.Height; ++y) {
            for (int x = 0; x < view.Width; ++x) {
               write_hdr_pixel(data + (y * view.Width + x) * 4, 1, -0.1f * x, 2.3f + y, (x % 4 + 1) * 0.25f);
            }
         }
         return ERR::Okay;
      };

      std::array<objMathFX *, 5> steps;
      for (size_t i = 0; i < steps.size(); ++i) {
         auto &step = steps[i];
         step = objMathFX::create::local(scene.owner());
         const auto colour = (fuse or (i % 2 IS 0)) ? VCS::SRGB : VCS::LINEAR_RGB;
         CHECK(step and (step->setOutputMode(i IS 1 ? FOM::HDR : FOM::IMAGE) IS ERR::Okay) and
            (step->setColourSpace(colour) IS ERR::Okay), "Create MathFX step %zu", i);
      }
      CHECK((steps[0]->setValueB(std::array{ 16777216., 0.1, -0.3, -0.25 }) IS ERR::Okay) and
         (steps[0]->setAlphaMode(MAM::COMPONENT) IS ERR::Okay) and
         (steps[1]->setOperator(MTH::SUBTRACT) IS ERR::Okay) and
         (steps[1]->setValueB(std::array{ 16777216., 0.2, 0.3 }) IS ERR::Okay) and
         (steps[2]->setOperator(MTH::MULTIPLY) IS ERR::Okay) and
         (steps[2]->setAlphaMode(MAM::COMPONENT) IS ERR::Okay) and
         (steps[2]->setValueB(std::array{ 0.75, 0.3, 1.1, 3. }) IS ERR::Okay) and
         (steps[3]->setOperator(MTH::VEC_X) IS ERR::Okay) and
         (steps[4]->setMix(steps[2]) IS ERR::Okay) and (steps[4]->setAlphaMode(MAM::OPAQUE) IS ERR::Okay),
         "Set up float cancellation, luminance and a shared input");

      auto &result = fuse ? fused : reference;
      const auto before = math_fusion::glFusedSteps;
      CHECK(scene.Filter->evaluate(WIDTH, SIZE, nullptr, result) IS ERR::Okay, "Evaluate the HDR chain");
      const auto count = math_fusion::glFusedSteps - before;
      CHECK(count IS (fuse ? steps.size() : 0), "Unexpected fused step count %zu", count);
      CHECK((result[0] IS 0) and (result[3] IS 1) and (result[6] > 1), "Restore opacity after clearing RGB");

      samples invalid;
      for (auto channel : { MCH(-1), MCH(5) }) {
         CHECK((steps[3]->setChannel(channel) IS ERR::Okay) and
            (scene.Filter->evaluate(WIDTH, SIZE, nullptr, invalid) IS ERR::Okay) and (invalid IS result),
            "Out-of-range channel %d must fall back to luminance", int(channel));
      }

      CHECK((steps[1]->setOperator(MTH::DIVIDE) IS ERR::Okay) and
         (steps[1]->setValueB(std::array{ 0. }) IS ERR::Okay) and
         (steps[1]->setDomainPolicy(MDP::ERROR) IS ERR::Okay) and
         (scene.Filter->evaluate(WIDTH, SIZE, nullptr, invalid) IS ERR::OutOfRange),
         "Report a strict domain error at an intermediate HDR step");
   }
   CHECK(std::memcmp(fused.data(), reference.data(), sizeof(fused)) IS 0, "HDR fusion changed float bits");
   return true;
}

bool test_shared_conversion(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create shared input scene");
   auto filter = scene.Filter;
   auto flood = objFloodFX::create::local(scene.owner());
   auto tile = objTileFX::create::local(scene.owner());
   CHECK(flood and tile, "Create producer and consumer");
   filter_render_context render = {};
   render.Revision = filter->GraphRevision;
   render.VectorClip = { 0, 0, 1, 1 };
   render.BitmapBytes = render.BitmapStride = 4;
   filter->Render = &render;
   auto release = kt::Defer([&]() {
      release_adapted_inputs(filter);
      release_filter_surfaces(filter, render.WorkingSurfaces);
      filter->Render = nullptr;
   });

   pixel colour = { 4, 0.125f, -1, 1 };
   filter_step producer = { .Effect = (extFilterEffect *)flood, .Format = RGBA_F32, .Consumers = 2,
      .Result = { .Data = (const uint8_t *)colour.data(), .Width = 1, .Height = 1, .Stride = 16,
         .Encoding = CS::LINEAR_RGB, .Valid = render.VectorClip, .Format = RGBA_F32 } };
   filter_step consumer = { .Effect = (extFilterEffect *)tile };
   filter_input input = { VSF::REFERENCE, filter_input_role::INPUT, 0, &producer, {} };
   render.ActiveStep = &consumer;
   const auto sdr = compute_step_cache_key(render, consumer, VCS::SRGB, {});
   consumer.Format = RGBA_F32;
   CHECK(compute_step_cache_key(render, consumer, VCS::SRGB, {}) != sdr, "Format must affect step keys");
   consumer.Format = RGBA8;
   filter->Precision = VFP::HDR;
   CHECK(compute_step_cache_key(render, consumer, VCS::SRGB, {}) != sdr, "Precision must affect step keys");
   filter_surface_view first, second, raw;
   CHECK(read_filter_input(consumer.Effect, input, first) IS ERR::Okay, "Read byte shim");
   CHECK(read_filter_input(consumer.Effect, input, second) IS ERR::Okay, "Reuse byte shim");
   CHECK(first.Bitmap and (first.Data IS second.Data) and (render.LiveBytes IS 4), "Share the converted surface");
   CHECK(read_filter_input(consumer.Effect, input, raw, nullptr, true) IS ERR::Okay, "Read native map");
   CHECK(raw.Data IS producer.Result.Data, "A map must bypass a cached byte shim");
   release_adapted_inputs(filter, raw.Data);
   CHECK((render.LiveBytes IS 0) and render.AdaptedInputs.empty(), "Release the conversion with its producer");
   return true;
}

bool test_round_trip(kt::Log &Log)
{
   filter_named_input input { "Image", {} };
   filter_effect_extension extension { .Inputs = { &input, 1 } };
   lookup_scene scene;
   CHECK(scene.ready(), "Create round-trip scene");
   scene.Scene->setCompliance(VSC::NONE);
   scene.Filter->Precision = VFP::HDR;
   auto effect = extLookupTestFX::create::local(scene.owner());
   CHECK(effect, "Create HDR reader");
   effect->FilterExtension = &extension;
   CHECK(set_named_filter_input(effect, "Image", VSF::GRAPHIC) IS ERR::Okay, "Bind SourceGraphic");
   effect->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view view, target;
      const auto binding = planned_named_input(Self, "Image");
      if (not binding) return ERR::InvalidState;
      if (auto error = read_filter_input(Self, *binding, view); error != ERR::Okay) return error;
      if ((view.Format != RGBA_F32) or (view.Encoding != CS::LINEAR_RGB)) return ERR::InvalidState;
      float *data;
      if (auto error = get_hdr_target(Self, target, data); error != ERR::Okay) return error;
      std::memcpy(data, view.Data, size_t(view.Height) * view.Stride);
      return ERR::Okay;
   };
   objBitmap::create source({ fl::Width(SIZE), fl::Height(SIZE), fl::BitsPerPixel(32), fl::Flags(BMF::ALPHA_CHANNEL) });
   CHECK(source.ok(), "Create byte source");
   for (int i = 0; i < 256; ++i) {
      RGB8 colour(i, 255 - i, i ^ 0x55, 255);
      source->DrawUCRPixel(source.get(), i % SIZE, i / SIZE, &colour);
   }
   CHECK(scene.Filter->renderTo(scene.Bitmap.get(), source.get()) IS ERR::Okay, "Round-trip byte image");
   for (int y = 0; y < SIZE; ++y) {
      CHECK(std::memcmp(source->Data + y * source->LineWidth, scene.Bitmap->Data + y * scene.Bitmap->LineWidth,
         SIZE * 4) IS 0, "Byte round trip differs on row %d", y);
   }
   return true;
}

//********************************************************************************************************************

bool test_bloom_energy(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create bloom scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   CHECK(filter->setPrecision(VFP::HDR) IS ERR::Okay, "Select floating-point bloom");
   auto dot = objFloodFX::create::local(scene.owner(), fl::X(8), fl::Y(8), fl::Width(1), fl::Height(1));
   auto blur = objBlurFX::create::local(scene.owner(), fl::X(0), fl::Y(0), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(dot and blur and (dot->setColour({ 8, 2, 0, 0.5f }) IS ERR::Okay) and
      (blur->setInput(dot) IS ERR::Okay) and (blur->setSX(1) IS ERR::Okay) and (blur->setSY(1) IS ERR::Okay),
      "Blur a translucent HDR impulse");
   std::array<float, SIZE * SIZE * 4> samples;
   CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate bloom");
   double energy = 0;
   for (size_t i = 0; i < samples.size(); i += 4) {
      const auto alpha = samples[i + 3];
      energy += double(samples[i]) * alpha;
      CHECK((samples[i] IS (alpha > 0 ? 8 : 0)) and (samples[i + 1] IS (alpha > 0 ? 2 : 0)),
         "Gaussian taps must retain straight colour at pixel %zu", i / 4);
   }
   constexpr int centre = 4 * (8 * SIZE + 8);
   const float peak = samples[centre + 3];
   CHECK((std::abs(energy - 4) < 1e-5) and (std::abs(peak - 0.07962056) < 1e-6),
      "Expected four units of integrated red and a Gaussian peak, got %g and %g", energy, peak);

   auto base = objFloodFX::create::local(scene.owner());
   auto sum = objCompositeFX::create::local(scene.owner(), kt::FieldValue("MixType", int(VSF::GRAPHIC)));
   CHECK(base and sum and (base->setColour({ 2, 0, 1, 1 }) IS ERR::Okay) and
      (sum->setInput(blur) IS ERR::Okay) and (sum->setMix(base) IS ERR::Okay) and
      (sum->setOperator(OP::PLUS) IS ERR::Okay), "Add bloom to an opaque base");
   CHECK(filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay, "Evaluate additive bloom");
   CHECK((std::abs(samples[centre] - (2 + 8 * peak)) < 1e-6) and (samples[centre + 3] IS 1) and
      (samples[0] IS 2), "PLUS must add premultiplied energy without clipping highlights");
   return true;
}

bool test_hdr_cache(kt::Log &Log)
{
   filter_step_cache cache;
   const TClipRectangle<int> clip = { 0, 0, 2, 1 };
   const auto key = filter_cache_key::nonce(11);
   const auto other = filter_cache_key::nonce(12);
   const std::array<pixel, 2> pixels = {{ { 7, -2, 0, 0.125f }, { 0.5f, 2, 3, 1 } }};
   auto insert = [&](filter_cache_key Key) {
      auto surface = std::make_unique<filter_surface>();
      surface->Bytes = sizeof(pixels);
      surface->Storage = filter_surface_storage::NUMERICAL;
      surface->Data.reset(new uint8_t[sizeof(pixels)]);
      std::memcpy(surface->Data.get(), pixels.data(), sizeof(pixels));
      filter_surface_view view = { .Data = surface->Data.get(), .Width = 2, .Height = 1, .Stride = sizeof(pixels),
         .Encoding = CS::LINEAR_RGB, .Valid = clip, .Format = RGBA_F32 };
      if (not cache.insert(Key, 10, clip, surface.get(), view)) return false;
      surface.release();
      return true;
   };
   CHECK(insert(key) and insert(other) and (cache.bytes() IS 2 * sizeof(pixels)), "Count all HDR bytes");
   CHECK(not cache.find(key, 10, RGBA8, clip), "A byte consumer must miss the float entry");
   auto hit = cache.find(key, 10, RGBA_F32, clip);
   CHECK(hit and (hit->View.Encoding IS CS::LINEAR_RGB) and
      (std::memcmp(hit->View.Data, pixels.data(), sizeof(pixels)) IS 0), "A hit retains signed linear samples");
   cache.unpin(hit);
   CHECK((cache.trim_to(sizeof(pixels)) IS sizeof(pixels)) and (not cache.find(other, 10, RGBA_F32, clip)),
      "Evict the least recently used HDR surface");
   hit = cache.find(key, 10, RGBA_F32, clip);
   CHECK(hit and (cache.trim_to(0) IS 0), "The recently used surface stays pinned during a read");
   cache.unpin(hit);
   CHECK((cache.trim_to(0) IS sizeof(pixels)) and cache.empty(), "All bytes can be reclaimed after delivery");
   return true;
}

// The caller owns a padded straight RGBA target.  Draw through the scene interface, including cached draws.

struct scene_samples {
   static constexpr int STRIDE = (SIZE + 1) * 4;
   std::array<float, STRIDE * SIZE> Data;
   hdr_target Target { Data.data(), SIZE, SIZE, STRIDE, 0, 0, { 0, 0, SIZE, SIZE } };

   ERR draw(lookup_scene &Scene) {
      Data.fill(-9);
      return draw_filter_capture(nullptr, Scene.Scene.get(), nullptr, nullptr, 0, 0, nullptr, {}, &Target);
   }

   const float * at(int X, int Y) const { return Data.data() + Y * STRIDE + X * 4; }
};

// A one-pixel emitter and a transparent neighbour between two blue atlas cells.

bool write_image_svg(std::string_view Path, int Width = 4, int Height = 2)
{
   const auto document = std::format(R"svg(<svg xmlns="http://www.w3.org/2000/svg"
      xmlns:xvg="http://www.kotuku.dev/xmlns/svg" width="{}" height="{}">
      <filter id="light" xvg:precision="hdr" x="0" y="0" width="100%" height="100%">
         <feFlood flood-color="rgb(412.5% 25% 0%)"/>
      </filter>
      <rect width="1" height="2" fill="blue"/>
      <rect x="1" width="1" height="2" filter="url(#light)"/>
      <rect x="3" width="1" height="2" fill="blue"/>
   </svg>)svg", Width, Height);
   objFile::create file = { fl::Path(Path), fl::Flags(FL::NEW|FL::WRITE) };
   return file.ok() and (acWrite(file.get(), { (const int8_t *)document.data(), document.size() }) IS ERR::Okay);
}

bool test_image_svg(kt::Log &Log)
{
   const auto path = std::format("temp:filter_hdr_image_{}.svg", CurrentTaskID());
   auto cleanup = kt::Defer([&] { DeleteFile(path, nullptr); });
   CHECK(write_image_svg(path), "Write HDR image");
   for (bool early : { false, true }) {
      lookup_scene scene;
      CHECK(scene.ready(), "Create image scene");
      scene.Scene->setCompliance(VSC::NONE);
      auto filter = scene.Filter;
      if (early) filter->setPrecision(VFP::HDR);
      auto image = objImageFX::create::local(scene.owner(), fl::Path(path), fl::AspectRatio(ARF::NONE));
      CHECK(image and (image->setResampleMethod(VSM::NEIGHBOUR) IS ERR::Okay), "Load HDR SVG");
      OBJECTPTR bitmap = nullptr;
      std::string_view name;
      CHECK((image->getBitmap(bitmap) IS ERR::Okay) and (not bitmap) and
         (image->getPath(name) IS ERR::Okay) and (name IS path), "Keep the path without a bitmap copy");
      std::array<float, SIZE * SIZE * 4> samples {};
      auto evaluate = [&] { return filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay; };
      auto at = [&](int X, int Y) { return samples.data() + 4 * (Y * SIZE + X); };
      const auto peak = at(5, 8);
      if (not early) {
         CHECK(evaluate() and (peak[0] IS 1) and (std::abs(peak[1] * 255 - 137) < 0.5),
            "SDR output must clamp and encode linear RGB, got %g %g", peak[0], peak[1]);
         CHECK(filter->setPrecision(VFP::HDR) IS ERR::Okay, "Select HDR after loading");
      }
      CHECK(evaluate() and (peak[0] IS 4.125f) and (peak[1] IS 0.25f), "Recover peak %g", peak[0]);
      CHECK(image->setViewBox(std::array{ 1., 0., 2., 2. }) IS ERR::Okay, "Select two atlas cells");
      CHECK(image->setViewBox(std::array{ 3., 0., 2., 2. }) IS ERR::OutOfRange, "Reject a crop past the edge");
      for (auto method : { VSM::NEIGHBOUR, VSM::BILINEAR, VSM::LANCZOS }) {
         CHECK((image->setResampleMethod(method) IS ERR::Okay) and evaluate(), "Resample %d", int(method));
         CHECK((at(0, 0)[3] > 0.99) and (at(15, 15)[3] < 0.01), "Clamp the atlas edges");
         if (method IS VSM::BILINEAR) CHECK(at(7, 8)[3] IS 0.5625f, "Interpolate alpha");
         for (int x = 0; x < SIZE; ++x) {
            auto p = at(x, 8);
            CHECK((p[2] IS 0) and (p[3] > 0 ? std::abs(p[0] - 4.125) < 1e-5 : p[0] IS 0),
               "No dark fringe or blue bleed at %d, got %g %g %g", x, p[0], p[2], p[3]);
         }
      }

      CHECK((image->setViewBox({}) IS ERR::Okay) and (image->setResampleMethod(VSM::NEIGHBOUR) IS ERR::Okay),
         "Reset the crop");
      const auto centre = ARF::X_MID|ARF::Y_MID;
      CHECK((image->setAspectRatio(centre|ARF::MEET) IS ERR::Okay) and evaluate() and
         (at(5, 3)[3] IS 0) and (at(5, 4)[0] IS 4.125f), "Meet must letterbox");
      CHECK((image->setViewBox(std::array{ 0., 0., 3., 2. }) IS ERR::Okay) and evaluate() and
         (at(7, 13)[0] IS 4.125f) and (std::abs(at(7, 13)[3] - 2.0 / 3.0) < 0.01) and (at(7, 14)[3] IS 0),
         "Fractional quad coverage affects only alpha, got %g %g", at(7, 13)[0], at(7, 13)[3]);
      CHECK(image->setViewBox({}) IS ERR::Okay, "Restore the full image");
      CHECK((image->setAspectRatio(centre|ARF::SLICE) IS ERR::Okay) and evaluate() and
         (at(0, 0)[0] IS 4.125f) and (at(15, 0)[3] IS 0), "Slice must trim both blue cells");
      CHECK((image->reload() IS ERR::Okay) and (image->refresh() IS ERR::Okay) and evaluate() and
         (peak[0] IS 4.125f), "Reload and refresh preserve the source");
      CHECK(write_image_svg(path, 4096, 4097) and (image->reload() IS ERR::OutOfRange) and
         (image->refresh() IS ERR::Okay) and evaluate() and (peak[0] IS 4.125f), "Reject over-budget replacement");
      CHECK(write_image_svg(path), "Restore small image");
   }
   return true;
}

bool test_image_modes(kt::Log &Log)
{
   const auto path = std::format("temp:filter_hdr_modes_{}.svg", CurrentTaskID());
   auto cleanup = kt::Defer([&] { DeleteFile(path, nullptr); });
   CHECK(write_image_svg(path), "Write HDR source");
   for (auto mode : { FOM::HEIGHT, FOM::HDR }) {
      lookup_scene scene;
      CHECK(scene.ready(), "Create SDR scene");
      scene.Scene->setCompliance(VSC::NONE);
      auto image = objImageFX::create::local(scene.owner(), fl::Path(path), kt::FieldValue("OutputMode", int(mode)),
         kt::FieldValue("ResampleMethod", int(VSM::NEIGHBOUR)), fl::AspectRatio(ARF::NONE));
      CHECK(image, "Create image in mode %d", int(mode));
      std::array<float, SIZE * SIZE * 4> samples {};
      auto evaluate = [&] {
         const size_t count = mode IS FOM::HEIGHT ? SIZE * SIZE : samples.size();
         return scene.Filter->evaluate(SIZE, SIZE, nullptr, std::span(samples).first(count));
      };
      if (mode IS FOM::HEIGHT) {
         CHECK((evaluate() IS ERR::Okay) and (samples[5] IS 4.125f), "Unclipped red height %g", samples[5]);
         CHECK((image->setHeightChannel(MCH::LUMINANCE) IS ERR::Okay) and (evaluate() IS ERR::Okay) and
            (std::abs(samples[5] - (0.2126 * 4.125 + 0.7152 * 0.25)) < 1e-6), "Linear luminance %g", samples[5]);
      }
      else {
         CHECK((evaluate() IS ERR::Okay) and (samples[20] IS 4.125f), "Explicit HDR in an SDR filter");
         scene.Scene->setCompliance(VSC::SVG2);
         CHECK((evaluate() IS ERR::Okay) and (samples[20] IS 4.125f), "Preserve explicit HDR under SVG 2");
         scene.Scene->setCompliance(VSC::NONE);
         gfx::DrawRectangle(scene.Bitmap.get(), 0, 0, SIZE, SIZE, 0xff804020, BAF::FILL);
         CHECK((image->setBitmap(scene.Bitmap.get()) IS ERR::Okay) and (evaluate() IS ERR::Okay) and
            (samples[0] IS filter_linear_lut()[128]) and (samples[3] IS 1), "Decode client bitmap %g", samples[0]);
      }
   }
   return true;
}

bool test_image_sdr(kt::Log &Log)
{
   const auto path = std::format("temp:filter_sdr_image_{}.svg", CurrentTaskID());
   auto cleanup = kt::Defer([&] { DeleteFile(path, nullptr); });
   constexpr std::string_view document = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">
      <rect width="16" height="16" fill="#4387ab"/>
   </svg>)svg";
   {
      objFile::create file = { fl::Path(path), fl::Flags(FL::NEW|FL::WRITE) };
      CHECK(file.ok() and (acWrite(file.get(), { (const int8_t *)document.data(), document.size() }) IS ERR::Okay),
         "Write SDR source");
   }

   lookup_scene scene;
   CHECK(scene.ready(), "Create SDR image scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto image = objImageFX::create::local(scene.owner(), fl::Path(path));
   OBJECTPTR bitmap = nullptr;
   CHECK(image and (image->getBitmap(bitmap) IS ERR::Okay) and bitmap, "Retain only the SDR bitmap");
   auto source = (objBitmap *)bitmap;
   for (auto precision : { VFP::SDR, VFP::HDR }) {
      CHECK(scene.Filter->setPrecision(precision) IS ERR::Okay, "Set filter precision");
      filter_plan plan;
      CHECK((prepare_filter_plan(scene.Filter, plan) IS ERR::Okay) and (plan.Final->Format IS RGBA8),
         "SDR sources keep byte storage in both modes");
      auto result = scene.Bitmap.get();
      CHECK(scene.Filter->renderTo(result, nullptr) IS ERR::Okay, "Render SDR source");
      CHECK((source->LineWidth IS SIZE * 4) and (result->LineWidth IS SIZE * 4) and
         (std::memcmp(source->Data, result->Data, SIZE * SIZE * 4) IS 0), "Retain every byte of the SDR image");
   }
   return true;
}

bool test_fragment_capture(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create fragment scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto emitter = objFloodFX::create::local(scene.owner());
   CHECK(emitter and (scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (emitter->setColour({ 10, 6, 2.5f, 1 }) IS ERR::Okay), "Create HDR fragment");

   auto clip = objVectorClip::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE));
   CHECK(clip and extVectorRectangle::create::global(fl::Owner(clip->Viewport->UID),
      fl::Width(8.5), fl::Height(SIZE)) and (scene.Client->setMask(clip) IS ERR::Okay), "Clip the emitter");

   auto filter = extVectorFilter::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::X(0), fl::Y(0), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(filter, "Create source filter");
   auto source = objSourceFX::create::local(fl::Owner(filter->UID));
   CHECK(source and (source->setSource(scene.Client) IS ERR::Okay), "Reference the emitter");
   std::array<float, SIZE * SIZE * 4> samples;
   auto evaluate = [&] { return filter->evaluate(SIZE, SIZE, nullptr, samples); };
   auto at = [&](int X) { return samples.data() + 4 * (SIZE * 8 + X); };
   CHECK((evaluate() IS ERR::Okay) and (at(4)[0] IS 1) and (not filter_has_hdr_output(filter)),
      "An SDR parent clamps the fragment in IMAGE mode");
   CHECK((source->setOutputMode(FOM::HDR) IS ERR::Okay) and filter_has_hdr_output(filter) and
      (evaluate() IS ERR::Okay) and (at(4)[0] IS 10), "Explicit HDR overrides SDR precision");
   for (auto mode : { VSC::SVG1, VSC::SVG2 }) {
      scene.Scene->setCompliance(mode);
      CHECK(filter_has_hdr_output(filter) and (evaluate() IS ERR::Okay) and (at(4)[0] IS 10),
         "An SVG scene must preserve the HDR fragment");
   }
   scene.Scene->setCompliance(VSC::NONE);
   CHECK((source->setOutputMode(FOM::IMAGE) IS ERR::Okay) and (filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (evaluate() IS ERR::Okay), "Capture the branch in automatic mode");
   const auto edge = at(8);
   CHECK((edge[0] IS 10) and (edge[1] IS 6) and (edge[2] IS 2.5f) and (std::abs(edge[3] - 0.5f) < 0.005f),
      "Preserve straight radiance at the clipped edge, got %g %g %g %g", edge[0], edge[1], edge[2], edge[3]);
   CHECK(source->setViewBox(std::array{ 6., 4., 8., 8. }) IS ERR::Okay, "Crop the fragment");
   for (double scale : { 1.0, 2.0 }) {
      CHECK((source->setResolutionScale(scale) IS ERR::Okay) and (evaluate() IS ERR::Okay),
         "Capture the crop at scale %g", scale);
      CHECK((at(2)[0] IS 10) and (at(2)[3] IS 1) and (at(7)[3] IS 0),
         "The crop moves the edge to x=5 at scale %g", scale);
   }
   CHECK((source->setOutputMode(FOM::HDR) IS ERR::Okay) and (source->setSource(nullptr) IS ERR::Okay) and
      (evaluate() IS ERR::Okay) and std::ranges::all_of(samples, [](float V) { return V IS 0; }),
      "An absent fragment clears all four float channels");
   return true;
}

bool test_fragment_detection(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create fragment detection scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto source = objSourceFX::create::local(scene.owner());
   auto defs = objVectorGroup::create::global(fl::Owner(scene.Viewport->UID), fl::Flags(VF::DISPLAY_NONE));
   CHECK(defs, "Create a hidden definition container");
   auto group = objVectorGroup::create::global(fl::Owner(defs->UID));
   CHECK(source and group and (source->setSource(group) IS ERR::Okay) and
      (scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay), "Capture a group");
   auto light = extVectorRectangle::create::global(fl::Owner(group->UID), fl::Width(SIZE), fl::Height(SIZE),
      kt::FieldValue("Fill", "white"));
   auto inner = extVectorFilter::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::X(0), fl::Y(0), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(light and inner and (inner->setPrecision(VFP::HDR) IS ERR::Okay) and
      (scene.Scene->addDef("light", inner) IS ERR::Okay), "Create a nested filter");
   auto flood = objFloodFX::create::local(fl::Owner(inner->UID));
   auto grade = objGradeFX::create::local(scene.owner());
   CHECK(flood and grade and (flood->setColour({ 10, 6, 2.5f, 1 }) IS ERR::Okay), "Create an emitter and consumer");
   auto format = [&](filter_surface_format Expected) {
      filter_plan plan;
      return (prepare_filter_plan(scene.Filter, plan) IS ERR::Okay) and (plan.Steps.front().Format IS Expected);
   };
   std::array<float, SIZE * SIZE * 4> samples;
   auto evaluate = [&] { return scene.Filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay; };
   CHECK(format(RGBA8) and evaluate() and (samples[0] IS 1), "An SDR branch keeps its byte path");
   CHECK((light->setFilter("url(#light)") IS ERR::Okay) and format(RGBA_F32) and evaluate() and
      (samples[0] IS 10) and evaluate(), "Replan after adding a nested filter");
   CHECK((scene.Filter->Effects.front()->TestDrawCount IS 3) and (scene.Filter->Effects.back()->TestDrawCount IS 2),
      "Redraw the consumer on a format change and reuse it for identical float content");
   CHECK((light->setVisibility(VIS::HIDDEN) IS ERR::Okay) and format(RGBA8), "Ignore a hidden emitter");
   CHECK((group->setVisibility(VIS::HIDDEN) IS ERR::Okay) and (light->setVisibility(VIS::INHERIT) IS ERR::Okay) and
      format(RGBA8), "Inherit hidden visibility");
   CHECK((light->setVisibility(VIS::VISIBLE) IS ERR::Okay) and format(RGBA_F32), "A child can restore visibility");
   CHECK((light->setFilter("") IS ERR::Okay) and (group->setFilter("url(#light)") IS ERR::Okay) and
      format(RGBA_F32) and evaluate() and (samples[0] IS 10),
      "A hidden group's filter preserves highlights when a child restores visibility");
   CHECK((group->setFilter("") IS ERR::Okay) and (light->setFilter("url(#light)") IS ERR::Okay),
      "Restore the child filter");
   CHECK((group->setOpacity(0) IS ERR::Okay) and format(RGBA8), "Skip a fully transparent group");
   CHECK((group->setOpacity(1) IS ERR::Okay) and (group->setVisibility(VIS::VISIBLE) IS ERR::Okay) and
      (source->setSource(defs) IS ERR::Okay) and format(RGBA8), "Skip display:none subtrees");
   CHECK((source->setSource(group) IS ERR::Okay) and format(RGBA_F32), "Ignore ancestors above the branch");
   auto tone = objToneMapFX::create::local(fl::Owner(inner->UID));
   CHECK(tone and format(RGBA8), "Byte tone mapping ends HDR output");
   CHECK((tone->setOutputMode(FOM::HDR) IS ERR::Okay) and format(RGBA_F32), "Follow explicit float output");
   auto outer = extVectorFilter::create::global(fl::Owner(scene.Scene->UID));
   CHECK(outer and (scene.Scene->addDef("outer", outer) IS ERR::Okay) and
      objFloodFX::create::local(fl::Owner(outer->UID)), "Create a byte filter");
   CHECK((group->setFilter("url(#outer)") IS ERR::Okay) and format(RGBA8), "Stop at a filtered group");
   CHECK((group->setFilter("") IS ERR::Okay) and (light->setFilter("url(#light) url(#outer)") IS ERR::Okay) and
      format(RGBA8), "Only the last filter in a chain determines its output");
   return true;
}

bool test_shared_fragment_plans(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create a scene with shared fragments");
   scene.Scene->setCompliance(VSC::NONE);
   auto leaf = scene.Filter;
   CHECK((leaf->setPrecision(VFP::HDR) IS ERR::Okay) and objFloodFX::create::local(scene.owner()),
      "Create the shared HDR emitter");

   // Each level references the previous one twice.  Probe formats without rendering the repeated artwork.
   auto branch = scene.Client;
   auto filter = leaf;
   constexpr int depth = 8;
   for (int i = 0; i < depth; ++i) {
      filter = extVectorFilter::create::global(fl::Owner(scene.Scene->UID));
      const auto name = "shared" + std::to_string(i);
      CHECK(filter and (filter->setPrecision(VFP::HDR) IS ERR::Okay) and
         (scene.Scene->addDef(name, filter) IS ERR::Okay), "Create shared filter %d", i);
      for (int j = 0; j < 2; ++j) {
         auto source = objSourceFX::create::local(fl::Owner(filter->UID));
         CHECK(source and (source->setSource(branch) IS ERR::Okay), "Reference shared branch %d", i);
      }
      branch = extVectorRectangle::create::global(fl::Owner(scene.Viewport->UID), fl::Width(SIZE), fl::Height(SIZE));
      CHECK(branch and (branch->setFilter("url(#" + name + ")") IS ERR::Okay), "Bind shared filter %d", i);
   }

   filter_hdr_query query;
   CHECK(query.has_hdr_output(filter) and (query.Results.size() IS depth + 1),
      "Share one HDR query across all references to each filter");
   CHECK(objToneMapFX::create::local(scene.owner()) and (not filter_has_hdr_output(filter)),
      "A new query must see the shared emitter's byte tone map");
   return true;
}

bool test_fragment_cycles(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create recursive fragment scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   auto source = objSourceFX::create::local(scene.owner());
   CHECK(source and (filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (source->setSource(scene.Client) IS ERR::Okay), "Create a direct cycle");
   auto draw = [&](extVectorFilter *Filter) { return Filter->renderTo(scene.Bitmap.get(), nullptr); };
   CHECK((not filter_has_hdr_output(filter)) and (draw(filter) IS ERR::Recursion), "Stop a direct cycle");

   auto other = extVectorFilter::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::X(0), fl::Y(0), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(other and (other->setPrecision(VFP::HDR) IS ERR::Okay) and
      (scene.Scene->addDef("other", other) IS ERR::Okay), "Create a second filter");
   auto branch = extVectorRectangle::create::global(fl::Owner(scene.Viewport->UID), fl::Width(SIZE), fl::Height(SIZE));
   auto nested = objSourceFX::create::local(fl::Owner(other->UID));
   CHECK(branch and nested and (branch->setFilter("url(#other)") IS ERR::Okay) and
      (nested->setSource(scene.Client) IS ERR::Okay) and (source->setSource(branch) IS ERR::Okay),
      "Create an indirect cycle");
   CHECK((not filter_has_hdr_output(filter)) and (not filter_has_hdr_output(other)) and
      (draw(filter) IS ERR::Recursion), "Stop an indirect cycle");
   CHECK((branch->setFilter("") IS ERR::Okay) and (source->setOutputMode(FOM::HDR) IS ERR::Okay) and
      filter_has_hdr_output(filter) and filter_has_hdr_output(other) and
      (draw(filter) IS ERR::Okay) and (draw(other) IS ERR::Okay), "Reuse both filters after breaking the cycle");
   return true;
}

bool test_svg_capture(kt::Log &Log)
{
   constexpr auto document = R"svg(<svg xmlns="http://www.w3.org/2000/svg"
      xmlns:xvg="http://www.kotuku.dev/xmlns/svg" width="8" height="4">
      <filter id="emitter" xvg:precision="hdr" x="0" y="0" width="100%" height="100%">
         <xvg:maps diffuse="peak"/>
         <feFlood flood-color="red" result="paint"/>
         <xvg:feGrade in="paint" exposure="2" result="peak"/>
         <xvg:feToneMap in="peak"/>
      </filter>
      <rect width="8" height="4" filter="url(#emitter)"/>
   </svg>)svg";
   lookup_scene host;
   CHECK(host.ready(), "Create SVG host");
   host.Scene->setCompliance(VSC::NONE);
   objSVG::create svg = { fl::Statement(document) };
   objSVG::create targeted = { fl::Target(host.Viewport), fl::Statement(document) };
   CHECK(svg.ok() and targeted.ok(), "Parse standalone and targeted SVG documents");
   auto scene = (extVectorScene *)svg->Scene;
   scene->setBitmap(host.Bitmap.get());
   scene->setPageWidth(31);
   scene->setPageHeight(19);

   scene_samples samples;
   samples.Target.Clip.left = 1;
   for (auto source : { svg.get(), targeted.get(), svg.get() }) {
      CHECK((source->setOutputMode(SVGM::DIFFUSE) IS ERR::Okay) and defined(source->Flags, SVF::HDR),
         "Select the HDR producer before the tone map");
      samples.Data.fill(-9);
      CHECK(render_document_hdr(source, samples.Target) IS ERR::Okay, "Render selected HDR document");
      auto p = samples.at(8, 8);
      CHECK((std::abs(p[0] - 4) < 1e-5f) and (p[1] IS 0) and (p[3] IS 1),
         "Expected unclipped red, got %g %g %g %g", p[0], p[1], p[2], p[3]);
      CHECK((samples.at(8, 3)[3] IS 0) and (samples.at(8, 4)[3] IS 1) and (samples.at(8, 12)[3] IS 0),
         "Scale uniformly and centre without including host scene artwork");
      CHECK((samples.at(0, 8)[0] IS -9) and (samples.at(SIZE, 8)[0] IS -9), "Respect clip and stride");
   }
   samples.Target.Stride = 1;
   CHECK(render_document_hdr(svg.get(), samples.Target) IS ERR::InvalidDimension, "Report scene capture errors");
   CHECK((scene->Bitmap IS host.Bitmap.get()) and (scene->PageWidth IS 31) and (scene->PageHeight IS 19) and
      (not scene->FilterCapture), "Restore the original scene after success and failure");
   CHECK((svg->setOutputMode(SVGM::FINAL) IS ERR::Okay) and (not defined(svg->Flags, SVF::HDR)) and
      (svg->render(host.Bitmap.get(), 0, 0, SIZE, SIZE) IS ERR::Okay), "Return to the byte render path");
   return true;
}

bool test_scene_composition(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create mixed scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto flood = objFloodFX::create::local(scene.owner());
   CHECK(flood and (scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (flood->setColour({ 8, 0, 0, 0.5f }) IS ERR::Okay), "Prepare bright red flood");

   scene_samples samples;
   samples.Target.Clip = { 1, 2, SIZE, SIZE };
   auto p = samples.at(4, 4);
   for (int pass = 0; pass < 2; ++pass) {
      CHECK(samples.draw(scene) IS ERR::Okay, "Draw HDR scene");
      CHECK((p[0] IS 8) and (p[3] IS 0.5f), "Straight output must preserve highlights and fractional alpha");
      CHECK((samples.at(0, 4)[0] IS -9) and (samples.at(4, 1)[0] IS -9) and (samples.at(SIZE, 4)[0] IS -9),
         "Respect the target clip and padded stride");
   }
   samples.Target.OriginX = -6;
   CHECK((samples.draw(scene) IS ERR::Okay) and (p[3] IS 0) and (samples.at(10, 4)[0] IS 8),
      "Map a negative capture origin onto the scene");
   samples.Target.OriginX = 0;
   samples.Target.Stride = SIZE * 4 - 1;
   CHECK(samples.draw(scene) IS ERR::InvalidDimension, "Reject a short row before drawing");
   samples.Target.Stride = scene_samples::STRIDE;
   CHECK((scene.draw() IS ERR::Okay) and (scene.alpha(4, 4) IS 128), "Return to normal bitmap delivery");
   CHECK((scene.Client->setFilter("") IS ERR::Okay) and (scene.Client->setFill("#008000") IS ERR::Okay),
      "Paint an SDR background");
   auto light = extVectorRectangle::create::global(fl::Owner(scene.Viewport->UID), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(light and (light->setFilter("url(#lookup)") IS ERR::Okay), "Layer the HDR flood over green");
   CHECK(samples.draw(scene) IS ERR::Okay, "Draw on an opaque background");
   const float green = float(filter_srgb_to_linear(128.0 / 255.0));
   CHECK((p[0] IS 4) and (std::abs(p[1] - 0.5f * green) < 1e-6f) and (p[3] IS 1),
      "Blend in linear light, got %g %g %g", p[0], p[1], p[3]);

   auto front = extVectorRectangle::create::global(fl::Owner(scene.Viewport->UID), fl::Width(SIZE), fl::Height(SIZE),
      kt::FieldValue("Fill", "#0000ff"), fl::Opacity(0.5));
   CHECK(front and (samples.draw(scene) IS ERR::Okay), "Draw translucent blue over HDR");
   CHECK((std::abs(p[2] - 0.5f) < 0.005f) and (std::abs(p[0] - 4 * (1 - p[2])) < 1e-6f) and
      (std::abs(p[1] - green * 0.5f * (1 - p[2])) < 1e-6f), "SDR coverage attenuates HDR without clamping");
   return true;
}

bool test_scene_layers(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create isolated scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto flood = objFloodFX::create::local(scene.owner());
   CHECK(flood and (scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (flood->setColour({ 6, 0, 0, 1 }) IS ERR::Okay), "Prepare HDR emitter");
   CHECK(scene.Client->setVisibility(VIS::HIDDEN) IS ERR::Okay, "Hide the fixture rectangle");
   auto group = objVectorGroup::create::global(fl::Owner(scene.Viewport->UID), fl::Flags(VF::ISOLATED),
      fl::Opacity(0.5));
   CHECK(group, "Create isolated group");
   for (int i = 0; i < 2; ++i) {
      auto light = extVectorRectangle::create::global(fl::Owner(group->UID), fl::Width(SIZE), fl::Height(SIZE));
      CHECK(light and (light->setFilter("url(#lookup)") IS ERR::Okay), "Create overlapping emitter");
   }

   auto clip = objVectorClip::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE));
   CHECK(clip and extVectorRectangle::create::global(fl::Owner(clip->Viewport->UID),
      fl::Width(8.5), fl::Height(SIZE)),
      "Create a fractional clip edge");
   CHECK(group->setMask(clip) IS ERR::Okay, "Mask the group");
   scene_samples samples;
   auto p = samples.at(4, 4);
   auto outside = samples.at(12, 4);
   for (int buffered : { 0, 1 }) {
      scene.Viewport->vpBuffered = buffered;
      CHECK(samples.draw(scene) IS ERR::Okay, "Draw isolated group, buffered=%d", buffered);
      const auto edge = samples.at(8, 4);
      CHECK((edge[0] IS 6) and (std::abs(edge[3] - 0.25f) < 0.005f),
         "Apply fractional edge coverage once to overlapping children, got %g %g", edge[0], edge[3]);
      CHECK((p[0] IS 6) and (p[3] IS 0.5f) and (outside[0] IS 0) and (outside[3] IS 0),
         "Apply group opacity once and preserve the mask, got %g %g outside %g %g", p[0], p[3], outside[0], outside[3]);
   }

   auto outer = extVectorFilter::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::X(0), fl::Y(0), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(outer and (outer->setPrecision(VFP::HDR) IS ERR::Okay) and
      (scene.Scene->addDef("outer", outer) IS ERR::Okay), "Create outer HDR filter");
   auto grade = objGradeFX::create::local(fl::Owner(outer->UID));
   CHECK(grade and (grade->setExposure(1) IS ERR::Okay) and (group->setFilter("url(#outer)") IS ERR::Okay),
      "Grade the nested SourceGraphic");
   for (double scale : { 1.0, 2.0 }) {
      CHECK((grade->setResolutionScale(scale) IS ERR::Okay) and (samples.draw(scene) IS ERR::Okay),
         "Draw nested HDR filters at %g", scale);
      CHECK((std::abs(p[0] - 12) < 1e-5f) and (p[3] IS 0.5f) and (outside[0] IS 0) and (outside[3] IS 0),
         "Keep nested radiance, defer root mask and opacity, got %g %g", p[0], p[3]);
   }
   CHECK((flood->setColour({ 6, 0, 0, 0.25f }) IS ERR::Okay) and
      (grade->setSourceType(VSF::ALPHA) IS ERR::Okay) and (samples.draw(scene) IS ERR::Okay),
      "Read SourceAlpha from the supersampled float capture");
   CHECK((p[0] IS 0) and (p[3] IS 0.21875f), "Preserve unquantised source alpha, got %g", p[3]);
   return true;
}

bool test_scene_backdrop(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create backdrop scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto flood = objFloodFX::create::local(scene.owner());
   CHECK(flood and (scene.Filter->setPrecision(VFP::HDR) IS ERR::Okay) and
      (flood->setColour({ 4, 0, 0, 0.25f }) IS ERR::Okay), "Prepare translucent HDR backdrop");

   auto reader = extVectorFilter::create::global(fl::Owner(scene.Scene->UID), fl::Units(VUNIT::USERSPACE),
      fl::X(0), fl::Y(0), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(reader and (reader->setPrecision(VFP::HDR) IS ERR::Okay) and
      (scene.Scene->addDef("reader", reader) IS ERR::Okay), "Create backdrop reader");
   auto grade = objGradeFX::create::local(fl::Owner(reader->UID));
   auto front = extVectorRectangle::create::global(fl::Owner(scene.Viewport->UID), fl::Width(SIZE), fl::Height(SIZE));
   CHECK(grade and front and (front->setFilter("url(#reader)") IS ERR::Okay), "Attach backdrop filter");
   scene_samples samples;
   auto p = samples.at(4, 4);
   for (auto source : { VSF::BKGD, VSF::BKGD_ALPHA }) {
      CHECK((grade->setSourceType(source) IS ERR::Okay) and (samples.draw(scene) IS ERR::Okay),
         "Read HDR backdrop");
      const float red = (source IS VSF::BKGD) ? 4.0f : 0.75f / 0.4375f;
      CHECK((p[3] IS 0.4375f) and (std::abs(p[0] - red) < 1e-6f),
         "Unpremultiply backdrop or extract its alpha, got %g %g", p[0], p[3]);
   }

   CHECK((reader->setPrecision(VFP::SDR) IS ERR::Okay) and (grade->setSourceType(VSF::BKGD) IS ERR::Okay) and
      (samples.draw(scene) IS ERR::Okay), "Read backdrop from a byte filter");
   CHECK((std::abs(p[0] - 1.0f / p[3]) < 1e-5f) and (std::abs(p[3] - 0.4382353f) < 1e-6f),
      "Only the byte input clips, got %g %g", p[0], p[3]);
   return true;
}

// Simulate a nearly full surface pool without requiring a large image or a particular CPU count.

bool test_blur_scratch_budget(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create blur scene");
   auto filter = scene.Filter;
   auto source = objMathFX::create::local(scene.owner());
   auto blur = objBlurFX::create::local(scene.owner());
   CHECK(source and blur and (blur->setOutputMode(FOM::HEIGHT) IS ERR::Okay) and
      (blur->setSX(1) IS ERR::Okay) and (blur->setSY(1) IS ERR::Okay), "Prepare height blur");

   constexpr int width = 64, height = 256;
   std::vector<float> samples(width * height, 1.0f);
   filter_render_context render = {};
   render.VectorClip = { 0, 0, width, height };
   render.PrimitiveUnits = VUNIT::USERSPACE;
   render.Revision = filter->GraphRevision;
   filter_step producer = { .Effect = (extFilterEffect *)source, .Format = SCALAR_F32,
      .Result = { .Data = (const uint8_t *)samples.data(), .Width = width, .Height = height,
         .Stride = width * sizeof(float), .Valid = render.VectorClip, .Format = SCALAR_F32 } };
   const filter_input input = { VSF::REFERENCE, filter_input_role::INPUT, 0, &producer, {} };
   filter_step step = { .Effect = (extFilterEffect *)blur, .Inputs = { &input, 1 }, .Format = SCALAR_F32 };
   render.ActiveStep = &step;
   filter->Render = &render;
   auto release = kt::Defer([&]() {
      release_filter_surfaces(filter, render.WorkingSurfaces);
      release_filter_surface(filter, step.Surface);
      filter->Render = nullptr;
   });
   CHECK(acquire_float_target(filter, SCALAR_F32, step.Surface, step.Result) IS ERR::Okay, "Allocate blur target");

   // Allow the horizontal image and one column strip.  The row buffers must be returned before the strip fits.
   render.LiveBytes = MAX_FILTER_SURFACE_BYTES - samples.size() * sizeof(float) - 33 * 1024;
   CHECK(blur->draw() IS ERR::Okay, "Reduce parallelism to fit the remaining scratch budget");
   const auto out = (const float *)step.Result.Data;
   CHECK((out[0] > 0) and (out[0] < 1) and (out[width * 128 + 32] IS 1) and
      (out[width * height - 1] IS out[0]), "Process the full image with one strip worker");

   // Below one 8-lane strip (33.4 KB), HEIGHT and NATIVE vertical passes must fall back to single-column buffers.
   for (auto mode : { FOM::HEIGHT, FOM::NATIVE }) {
      release_filter_surfaces(filter, render.WorkingSurfaces);
      CHECK(blur->setOutputMode(mode) IS ERR::Okay, "Switch blur output mode");
      render.Revision = filter->GraphRevision;
      render.LiveBytes = MAX_FILTER_SURFACE_BYTES - samples.size() * sizeof(float) - 6 * 1024;
      CHECK(blur->draw() IS ERR::Okay, "Fall back to single-column scratch for mode %d", int(mode));
      CHECK((out[0] > 0) and (out[0] < 1) and (out[width * 128 + 32] IS 1) and
         (out[width * height - 1] IS out[0]), "Single-column fallback output for mode %d", int(mode));
   }
   return true;
}

bool test_sdr_identity(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create SDR scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   auto paint = objFloodFX::create::local(scene.owner());
   auto blur = objBlurFX::create::local(scene.owner());
   CHECK(paint and blur and (filter->Precision IS VFP::SDR) and
      (paint->setColour({ 0.25f, 0.5f, 1, 1 }) IS ERR::Okay) and (blur->setInput(paint) IS ERR::Okay) and
      (blur->setSX(2) IS ERR::Okay) and (blur->setSY(2) IS ERR::Okay), "Prepare the default byte pipeline");
   const auto bitmap = scene.Bitmap.get();
   std::array<uint8_t, SIZE * SIZE * 4> original;
   CHECK((bitmap->LineWidth IS SIZE * 4) and (filter->renderTo(bitmap, nullptr) IS ERR::Okay), "Render SDR");
   std::memcpy(original.data(), bitmap->Data, original.size());
   CHECK((original[bitmap->ColourFormat->RedPos >> 3] > 0) and (scene.alpha(0, 0) < scene.alpha(8, 8)),
      "SDR reference contains colour and a softened edge");
   CHECK((filter->setPrecision(VFP::HDR) IS ERR::Okay) and (filter->renderTo(bitmap, nullptr) IS ERR::Okay),
      "Render in HDR with the same graph");
   CHECK((filter->setPrecision(VFP::SDR) IS ERR::Okay) and (filter->renderTo(bitmap, nullptr) IS ERR::Okay) and
      (std::memcmp(original.data(), bitmap->Data, original.size()) IS 0), "Switching back restores every SDR byte");
   return true;
}

bool test_standard_material(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create material scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   CHECK(filter->setPrecision(VFP::HDR) IS ERR::Okay, "Select HDR material output");
   auto white = objFloodFX::create::local(scene.owner());
   auto map = extLookupTestFX::create::local(scene.owner());
   auto light = objLightingFX::create::local(scene.owner());
   CHECK(white and map and light, "Create material inputs");
   CHECK(white->setColour({ 1, 1, 1, 1 }) IS ERR::Okay, "Set white albedo");
   map->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view view;
      float *data;
      if (auto error = get_hdr_target(Self, view, data); error != ERR::Okay) return error;
      for (int y=0; y < view.Height; ++y) {
         auto row = data + y * view.Width * 4;
         for (int x=0; x < view.Width; ++x) write_hdr_pixel(row + x * 4, 0.25f, 0.5f, 1, 0.5f);
         write_hdr_pixel(row + 4, 0, 0, 0, 0);
         write_hdr_pixel(row + 8, 0, 0, 0, 1);
      }
      return ERR::Okay;
   };

   double value;
   LMM model;
   MCH channel;
   CHECK((light->getMaterialModel(model) IS ERR::Okay) and (model IS LMM::LEGACY) and
      (light->getReflectivity(value) IS ERR::Okay) and (value IS 1), "Legacy defaults");
   CHECK((light->setMaterialModel(LMM::STANDARD) IS ERR::InvalidState) and
      (light->setType(LT::COMBINED) IS ERR::Okay) and (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and
      (light->setType(LT::NORMAL) IS ERR::InvalidState), "Only combined lighting accepts standard materials");
   CHECK((light->getReflectivity(value) IS ERR::Okay) and (value IS 0.5) and
      (light->getRoughness(value) IS ERR::Okay) and (value IS 0.5) and
      (light->getMetallicChannel(channel) IS ERR::Okay) and (channel IS MCH::RED) and
      (light->getReflectivityChannel(channel) IS ERR::Okay) and (channel IS MCH::RED), "Standard defaults");
   CHECK((light->setInput(white) IS ERR::Okay) and (light->setMix(white) IS ERR::Okay) and
      (light->setFeatures(LFX::NIL) IS ERR::Okay) and (light->setDistantLight(0, 90) IS ERR::Okay) and
      (light->setConstant(0) IS ERR::Okay), "Isolate a facing highlight");
   std::array<float, SIZE * SIZE * 4> samples{};
   auto evaluate = [&] { return filter->evaluate(SIZE, SIZE, nullptr, samples) IS ERR::Okay; };
   constexpr double smooth = 2050.0 / (8 * std::numbers::pi);
   constexpr double medium = 32.0 / (8 * std::numbers::pi);
   CHECK(evaluate() and (std::abs(samples[0] - 0.04 * medium) < 1e-5), "Default peak %g", samples[0]);
   CHECK((light->setRoughness(0) IS ERR::Okay) and (light->setExponent(128) IS ERR::Okay) and evaluate() and
      (std::abs(samples[0] - 0.04 * smooth) < 1e-5), "Unclipped smooth peak %g", samples[0]);
   CHECK((light->addDistantLight(0, 90) IS ERR::Okay) and evaluate() and
      (std::abs(samples[0] - 0.08 * smooth) < 1e-5), "Two lights share reflectance %g", samples[0]);
   CHECK((light->setDistantLight(0, 90) IS ERR::Okay) and (light->setRoughnessMap(map) IS ERR::Okay) and
      (light->setRoughnessChannel(MCH::GREEN) IS ERR::Okay) and (light->setReflectivityMap(map) IS ERR::Okay) and
      (light->setMetallicMap(map) IS ERR::Okay) and (light->setMetallicChannel(MCH::BLUE) IS ERR::Okay),
      "Bind packed finish map");
   CHECK(evaluate() and (std::abs(samples[0] - 0.25 * medium) < 1e-5) and
      (std::abs(samples[4] - 0.04 * smooth) < 1e-5) and (samples[8] IS 0),
      "Straight values, transparent fallback and opaque zero %g %g %g", samples[0], samples[4], samples[8]);
   extFilterEffect *lighting = nullptr;
   auto maps = resolve_filter_maps(filter, lighting);
   CHECK((maps[VFM::METALLIC].Effect IS map) and (maps[VFM::METALLIC].Channel IS MCH::BLUE) and
      (maps[VFM::ROUGHNESS].Channel IS MCH::GREEN) and (maps[VFM::REFLECTIVITY].Channel IS MCH::RED),
      "Infer the original map and channels before shading");
   CHECK((light->setReflectivityChannel(MCH::ALPHA) IS ERR::Okay) and evaluate() and (samples[4] IS 0),
      "Alpha zero is data");
   const auto binding = std::format("in=#{} min=0 max=1", map->UID);
   CHECK((acSetKey(light, "Reflectivity", binding) IS ERR::InvalidState) and
      (light->setMetallicMap(nullptr) IS ERR::Okay) and (acSetKey(light, "Metalness", binding) IS ERR::Okay) and
      (light->setMetallicMap(map) IS ERR::InvalidState), "Reject conflicting bindings in either order");
   CHECK((acSetKey(light, "Metalness", "none") IS ERR::Okay) and (light->setReflectivityMap(nullptr) IS ERR::Okay) and
      (light->setReflectivity(0) IS ERR::Okay) and (light->setMatcapEffect(white) IS ERR::Okay) and evaluate() and
      (samples[0] IS 0), "Zero strength suppresses direct and environment specular");
   CHECK((light->setAmbient({ 1, 1, 1, 1 }) IS ERR::Okay) and (light->setMetalness(0.5) IS ERR::Okay) and
      evaluate() and (std::abs(samples[0] - 0.5) < 1e-5), "Ambient is independent of Constant");
   CHECK((light->setMaterialModel(LMM::LEGACY) IS ERR::Okay) and (light->setReflectivity(1) IS ERR::Okay) and
      (light->setMaterialModel(LMM::STANDARD) IS ERR::Okay) and (light->getReflectivity(value) IS ERR::Okay) and
      (value IS 1), "Switching models preserves an explicit legacy default");
   return true;
}

//********************************************************************************************************************

bool test_lighting_tiles(kt::Log &Log)
{
   lookup_scene scene;
   CHECK(scene.ready(), "Create lighting scene");
   scene.Scene->setCompliance(VSC::NONE);
   auto filter = scene.Filter;
   CHECK(filter->setPrecision(VFP::HDR) IS ERR::Okay, "Select HDR lighting");
   auto env = extLookupTestFX::create::local(scene.owner());
   auto surface = extLookupTestFX::create::local(scene.owner());
   auto paint = objFloodFX::create::local(scene.owner());
   auto bytes = objToneMapFX::create::local(scene.owner());
   auto light = objLightingFX::create::local(scene.owner());
   CHECK(env and surface and paint and bytes and light, "Create lighting inputs");
   env->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view view;
      float *data;
      if (auto error = get_hdr_target(Self, view, data); error != ERR::Okay) return error;
      for (int i=0; i < view.Width * view.Height; ++i) write_hdr_pixel(data + i * 4, 8, -2, 0.5f, 0.5f);
      return ERR::Okay;
   };
   surface->DrawRoutine = [](extLookupTestFX *Self) {
      filter_surface_view view;
      float *data;
      if (auto error = get_hdr_target(Self, view, data); error != ERR::Okay) return error;
      for (int y=0; y < view.Height; ++y) {
         for (int x=0; x < view.Width; ++x) {
            write_hdr_pixel(data + (y * view.Width + x) * 4, 0, 2 + x * 0.125f, 0, 0.5f + y * 0.0123f);
         }
      }
      return ERR::Okay;
   };
   CHECK((light->setType(LT::COMBINED) IS ERR::Okay) and (light->setInput(surface) IS ERR::Okay) and
      (light->setMix(surface) IS ERR::Okay) and (light->setMatcapEffect(env) IS ERR::Okay) and
      (light->setDistantLight(0, 90) IS ERR::Okay) and (light->setConstant(0) IS ERR::Okay) and
      (light->setSpecularConstant(0) IS ERR::Okay) and (light->setAmbient({ 1, 1, 1, 1 }) IS ERR::Okay),
      "Bind HDR albedo, height and environment");
   const auto reset = kt::Defer([] { glLightingTileWidth = glLightingTileHeight = 0; });
   std::array<float, SIZE * SIZE * 4> full, tiles;
   for (double blur : { 0.0, 0.5 }) {
      CHECK(light->setReflectionBlur(blur) IS ERR::Okay, "Set reflection blur");
      for (double scale : { 1.0, 2.0 }) {
         CHECK((env->setResolutionScale(scale) IS ERR::Okay) and (surface->setResolutionScale(scale) IS ERR::Okay),
            "Scale HDR sources");
         glLightingTileWidth = glLightingTileHeight = 0;
         CHECK(filter->evaluate(SIZE, SIZE, nullptr, full) IS ERR::Okay, "Evaluate full lighting");
         CHECK((std::abs(full[0] - 2) < 0.05) and (std::abs(full[1] - 1) < 0.08) and
            (std::abs(full[2] - 0.125f) < 0.01) and (full[3] IS 1),
            "Premultiplied reflection and linear albedo at scale %g, blur %g: %g %g %g %g",
            scale, blur, full[0], full[1], full[2], full[3]);
         glLightingTileWidth = 7;
         glLightingTileHeight = 5;
         if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
         CHECK(filter->evaluate(SIZE, SIZE, nullptr, tiles) IS ERR::Okay, "Evaluate lighting tiles");
         CHECK(std::memcmp(full.data(), tiles.data(), sizeof(full)) IS 0,
            "Tiled HDR lighting differs at scale %g and blur %g", scale, blur);
      }
   }
   CHECK((paint->setColour({ 1, 0.5f, 0, 1 }) IS ERR::Okay) and (bytes->setInput(paint) IS ERR::Okay) and
      (bytes->setOperator(TMO::CLAMP) IS ERR::Okay) and (bytes->setResolutionScale(2) IS ERR::Okay) and
      (light->setInput(bytes) IS ERR::Okay) and (light->setMix(bytes) IS ERR::Okay) and
      (light->setMatcapEffect(nullptr) IS ERR::Okay) and (light->setSpecularConstant(3) IS ERR::Okay),
      "Use scaled byte height and albedo with a bright direct highlight");
   glLightingTileWidth = glLightingTileHeight = 0;
   CHECK(filter->evaluate(SIZE, SIZE, nullptr, full) IS ERR::Okay, "Evaluate byte albedo");
   CHECK((std::abs(full[0] - 4) < 1e-4) and (std::abs(full[1] - 3.214f) < 0.01) and
      (std::abs(full[2] - 3) < 1e-4) and (full[3] IS 1),
      "Expected a linear orange surface and white highlight, got %g %g %g %g", full[0], full[1], full[2], full[3]);
   glLightingTileWidth = 7;
   glLightingTileHeight = 5;
   if (filter->StepCache) filter->SurfaceBytes -= filter->StepCache->clear();
   CHECK(filter->evaluate(SIZE, SIZE, nullptr, tiles) IS ERR::Okay, "Evaluate deferred byte inputs");
   CHECK(std::memcmp(full.data(), tiles.data(), sizeof(full)) IS 0, "Scaled byte inputs differ with tiling");
   return true;
}

} // namespace

#undef CHECK

void filter_hdr_unit_tests(int &Passed, int &Total)
{
   kt::Log log("FilterHDRTests");
   auto test_class = lookup_tests::register_test_class();
   if (not test_class.ok()) {
      ++Total;
      log.error("The test effect class could not be registered.");
      return;
   }
   for (auto test : { test_samples, test_resampling, test_pipeline, test_shared_conversion, test_round_trip,
      test_normal_plan, test_math_fusion, test_bloom_energy, test_hdr_cache, test_scene_composition,
      test_scene_layers, test_scene_backdrop, test_svg_capture, test_image_svg, test_image_modes, test_image_sdr,
      test_blur_scratch_budget, test_sdr_identity, test_fragment_capture, test_fragment_detection,
      test_shared_fragment_plans, test_fragment_cycles, test_standard_material, test_lighting_tiles }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

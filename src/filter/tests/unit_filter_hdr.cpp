// Copyright Paul Manias (c) 2026.  SPDX-License-Identifier: LGPL-3.0-or-later

#include "filter_cache.h"
#include "filter_resample.h"
#include "unit_filter_check.h"
#include "unit_filter_effect.h"
#include "unit_filter_scene.h"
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
      test_bloom_energy, test_hdr_cache, test_sdr_identity, test_standard_material, test_lighting_tiles }) {
      ++Total;
      if (test(log)) ++Passed;
   }
}

// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
// Included by filter_lighting.cpp.  Keep the budget decision outside the full-frame row and pixel loops.

#ifdef UNIT_TESTS
thread_local int glLightingTileWidth = 0, glLightingTileHeight = 0;
thread_local size_t glLightingExportBlocks = 0;
#endif

//********************************************************************************************************************
// Count each adapted grid once, just as read_filter_input() shares a result between bindings.

size_t lighting_pass::adaptation_bytes() const
{
   size_t bytes = 0;
   if (Pending) for (const auto &input : *Pending) {
      bool shared = false;
      for (const auto &other : *Pending) {
         if (&other IS &input) break;
         if ((other.Source.Data IS input.Source.Data) and (other.Method IS input.Method) and
             (other.Source.Format IS input.Source.Format)) shared = true;
      }
      if (not shared) bytes += size_t(input.Destination->Stride) * input.Destination->Height;
   }
   return bytes;
}

static bool distant_shadow(const lighting_pass &Pass, size_t Index)
{
   const auto &light = Pass.Lights[Index];
   return (light.kind IS LS::DISTANT) and (Pass.Surface.spot_height > 0) and Pass.Effect.lights()[Index].Shadows and
      ((Pass.Effect.Features & LFX::SHADOWS) != LFX::NIL) and
      (light.elevation > 0) and (light.elevation < 89 * DEG2RAD);
}

static bool local_shadow(const lighting_pass &Pass, size_t Index)
{
   return (Pass.Lights[Index].kind != LS::DISTANT) and (Pass.Surface.spot_height > 0) and
      Pass.Effect.lights()[Index].Shadows and ((Pass.Effect.Features & LFX::LOCAL_SHADOWS) != LFX::NIL);
}

static int padded_layers(const lighting_pass &Pass)
{
   return 1 + int(Pass.Wide or Pass.Legacy or Pass.Boost or (Pass.CurveSigma > 0)) +
      int(Pass.Boost) + int(Pass.CurveSigma > 0);
}

// The band buffers and published edges are live only during a sweep.  Compare that high water mark with
// shading, where the completed maps and all row buffers are live together.

size_t lighting_pass::estimate_enhanced_scratch_bytes() const
{
   const int w = Surface.width, h = Surface.height;
   const size_t area = size_t(w) * h;
   size_t count = size_t(w + 2 * Pad) * (h + 2 * Pad) * padded_layers(*this);
   if ((Radius > 1) and (Surface.spot_height > 0) and (Effect.has_ambient() or Effect.MatcapEnv)) count += area;
   size_t peak = count;
   const bool wrap = (Effect.Type IS LT::COMBINED) and (Effect.Wrap > 0) and (not Effect.LitSphere);
   for (size_t i=0; i < Lights.size(); ++i) {
      if (not distant_shadow(*this, i)) continue;
      const auto &light = Lights[i];
      const bool horizontal = std::abs(light.direction.x) >= std::abs(light.direction.y);
      const int along = horizontal ? w : h, cross = horizontal ? h : w;
      const int bands = std::clamp(cross / 16, 1, Threads);
      const size_t rows = (cross + bands - 1) / bands;
      const size_t band = size_t(along) * SHADOW_LEVELS + shadow_band_size(rows);
      count += area;
      if (wrap and (light.elevation + asin(Effect.Wrap) < 89 * DEG2RAD)) count += area;
      peak = std::max(peak, count + bands * band);
   }

   for (size_t i=0; i < Lights.size(); ++i) {
      if (not local_shadow(*this, i)) continue;
      const auto &pos = Lights[i].position;
      bool shared = false;
      for (size_t j=0; j < i; ++j) {
         const auto &other = Lights[j].position;
         if (local_shadow(*this, j) and (pos.x IS other.x) and (pos.y IS other.y) and (pos.z IS other.z)) shared = true;
      }
      if (shared) continue;
      count += area;
      if (wrap) {
         const auto &render = *Effect.Filter->Render;
         double x = (render.FilterRegion.left + render.FilterRegion.right) * 0.5;
         double y = (render.FilterRegion.top + render.FilterRegion.bottom) * 0.5;
         render.Transform.transform(&x, &y);
         const double elevation = local_shadows::anchor_elevation(pos.x, pos.y, pos.z,
            x - (Effect.Target ? Effect.Target->Clip.Left : 0), y - (Effect.Target ? Effect.Target->Clip.Top : 0), 0);
         if ((elevation > 0) and (elevation + asin(Effect.Wrap) < 89 * DEG2RAD)) count += area;
      }
   }
   if (not Effect.ExportAO) count += size_t(w + 2) * LIGHT_ROW_BUFFERS * ((h + ChunkSize - 1) / ChunkSize);
   return sizeof(float) * std::max(peak, count);
}

ERR lighting_pass::dispatch()
{
   const auto &render = *Effect.Filter->Render;
   // The target and eager float colour adaptations are already charged at their actual stride in LiveBytes.
   const size_t available = MAX_FILTER_SURFACE_BYTES - render.LiveBytes;
   const size_t inputs = adaptation_bytes();
   size_t required = estimate_enhanced_scratch_bytes();
   // Each adaptation runs before shading.  Its padding remains live while the resampler builds its tap
   // tables and processes at least one band.  Additional workers are limited by the remaining budget.
   if (Pending) for (const auto &input : *Pending) {
      const auto &dest = *input.Destination;
      const auto scratch = filter_resample::crop_workspace(dest.Width, dest.Height, input.Source.Scale / dest.Scale,
         input.Method, input.Source.Format);
      required = std::max(required, input.PaddingBytes + scratch);
   }

   bool tiled = inputs + required > available;
#ifdef UNIT_TESTS
   if ((glLightingTileHeight > 0) or std::getenv("KOTUKU_TEST_LIGHTING_TILES")) tiled = true;
#endif
   if (tiled) {
      // Radial local-shadow sweeps need the complete heightfield.  Never silently omit an active shadow.
      for (size_t i=0; i < Lights.size(); ++i) {
         if (local_shadow(*this, i)) return ERR::AllocMemory;
      }
      return draw_tiled();
   }

   if (Pending) for (const auto &input : *Pending) {
      // Only native byte and scalar reads can be deferred.  Keep the format used to plan the row readers.
      auto error = read_filter_input(&Effect, *input.Binding, *input.Destination, nullptr, true);
      if (error != ERR::Okay) return error;
   }
   return ERR::Continue;
}

//********************************************************************************************************************
// A sweep publishes two edges.  Along the major axis it publishes the last volume.  Across the minor axis it
// publishes the previous step's volume, including the diagonal corner.  This lets a neighbour consume both
// edges without revisiting any other tile.  Compatible lights overwrite each frontier in place.  For opposing
// lights the outgoing edges of a pre-pass are retained separately at each seam and read back during shading.

namespace lighting_tiles {

using rect = TClipRectangle<int>;

struct shadow_sweep {
   bool Horizontal, ReverseX, ReverseY;
   float Fraction, Fall[SHADOW_LEVELS];
   float *Output = nullptr, *Edges = nullptr;

   shadow_sweep(const lighting_pass &Pass, const lit_light &Light, double Elevation) {
      const auto &dir = Light.direction;
      Horizontal = std::abs(dir.x) >= std::abs(dir.y);
      ReverseX = dir.x > 0;
      ReverseY = dir.y > 0;
      const double offset = Horizontal ? dir.y / std::abs(dir.x) : dir.x / std::abs(dir.y);
      Fraction = float(std::abs(offset));
      shadow_fall(Pass.Effect.Penumbra, Elevation, offset, Pass.Surface.spot_height * (1.0 / 255.0), Fall);
   }

   void run(const lit_surface &Tile, int TileWidth, int TileHeight, float *Work, bool Checkpoint, bool Replay) const {
      const int w = Tile.width, h = Tile.height;
      const int along = Horizontal ? w : h, cross = Horizontal ? h : w;
      const int step = Horizontal ? 1 : Tile.stride, row = Horizontal ? Tile.stride : 1;
      const bool reverse = Horizontal ? ReverseX : ReverseY;
      const int side = (Horizontal ? ReverseY : ReverseX) ? 1 : -1;
      const int extra = side > 0 ? cross + 1 : 0, published = side > 0 ? 1 : cross;
      const int upstream = side > 0 ? cross : 1;
      const int nx = (Tile.frame_width + TileWidth - 1) / TileWidth;
      const int ny = (Tile.frame_height + TileHeight - 1) / TileHeight;
      const int ix = Tile.tile_x / TileWidth, iy = Tile.tile_y / TileHeight;
      const int col = ReverseX ? nx - ix - 1 : ix, line = ReverseY ? ny - iy - 1 : iy;
      const int major = Horizontal ? col : line, minor = Horizontal ? line : col;
      const int rows = Horizontal ? Tile.frame_height : Tile.frame_width;
      const int cols = Horizontal ? Tile.frame_width : Tile.frame_height;
      const int seams = Checkpoint ? (Horizontal ? nx : ny) : 1;
      float *end = Edges + ((Checkpoint ? size_t(major) * rows : 0) +
         (Horizontal ? Tile.tile_y : Tile.tile_x)) * SHADOW_LEVELS;
      float *edge = Edges + (size_t(seams) * rows + (Checkpoint ? size_t(minor) * cols : 0) +
         (Horizontal ? Tile.tile_x : Tile.tile_y)) * SHADOW_LEVELS;
      constexpr float empty = -1e30f;
      float *prev[SHADOW_LEVELS], *cur[SHADOW_LEVELS];
      for (int k=0; k < SHADOW_LEVELS; ++k) {
         prev[k] = Work + k * (cross + 2);
         cur[k] = prev[k] + SHADOW_LEVELS * (cross + 2);
         for (int r=0; r < cross; ++r) {
            const auto index = (r - (Checkpoint ? rows : 0)) * SHADOW_LEVELS + k;
            prev[k][r + 1] = major ? end[index] : empty;
         }
      }
      float *samples = Work + 2 * SHADOW_LEVELS * (cross + 2);
      float *values = samples + cross;
      for (int p=0; p < along; ++p) {
         const int a = reverse ? along - p - 1 : p;
         const auto src = Tile.heights + Tile.interior + a * step;
         for (int r=0; r < cross; ++r) samples[r] = src[r * row];
         for (int k=0; k < SHADOW_LEVELS; ++k) {
            const auto index = (a - (Checkpoint ? cols : 0)) * SHADOW_LEVELS + k;
            prev[k][extra] = minor ? edge[index] : prev[k][upstream];
            if (not Replay) edge[a * SHADOW_LEVELS + k] = prev[k][published];
         }
         sweep_step(samples, prev, cur, values, cross, side, Fraction, Fall);
         if (Replay or (not Checkpoint)) {
            for (int r=0; r < cross; ++r) Output[Horizontal ? r * w + a : a * w + r] = values[r];
         }
         std::swap(prev, cur);
      }
      if (not Replay) for (int r=0; r < cross; ++r) {
         for (int k=0; k < SHADOW_LEVELS; ++k) end[r * SHADOW_LEVELS + k] = prev[k][r + 1];
      }
   }
};

//********************************************************************************************************************
// Adaptive inputs are filled on the absolute step grid.  Small blocks bound the resampler's tap tables and
// separable row rings independently of the width of a strip.  Normal exports and parameter maps can address
// distant pixels (repeat, reflection or rotation), so gather those through a block of resolved samples.

constexpr int BLOCK_WIDTH = 128, BLOCK_HEIGHT = 32;
constexpr size_t BLOCK_BYTES = BLOCK_WIDTH * BLOCK_HEIGHT * 4;

// A repeating region can straddle both a row and a column boundary.  Retain all four intersecting blocks
// so alternating between them does not resample a whole block for each output pixel.

struct sample_cache {
   static constexpr size_t COUNT = 4;
   static constexpr size_t BYTES = COUNT * BLOCK_BYTES;
   std::array<rect, COUNT> Blocks;
   size_t Current = 0, Next = 0;

   sample_cache() { Blocks.fill(rect{ 0 }); }
};

struct scaled_input {
   filter_pending_input &Input;
   filter_surface_view Layout;
   filter_map_view Parameter;
   filter_resample::options Options;
   uint8_t *Pixels = nullptr;
   size_t Scratch, Padding, CacheBytes;
   bool Height, Normal, Export;

   scaled_input(const lighting_pass &Pass, filter_pending_input &Pending, bool Exporting) :
      Input(Pending), Layout(*Pending.Destination),
      Parameter(Pending.Parameter ? *Pending.Parameter : filter_map_view{}),
      Height(&Pass.Source IS Pending.Destination), Normal(Pass.Surface.normal_map IS Pending.Destination),
      Export(Height and Exporting)
   {
      const auto &source = Pending.Source;
      Options.Method = Pending.Method;
      Options.ColourSpace = Pass.Effect.Linear ? CS::LINEAR_RGB : CS::SRGB;
      if (source.Bitmap) {
         auto channels = [](const ColourFormat &Format) -> filter_resample::colour_channels {
            return { Format.RedPos >> 3, Format.GreenPos >> 3, Format.BluePos >> 3, Format.AlphaPos >> 3 };
         };
         Options.SourceChannels = channels(*source.Bitmap->ColourFormat);
         Options.TargetChannels = (not Pass.Effect.Target) ? Options.SourceChannels :
            channels(*Pass.Effect.Target->ColourFormat);
      }

      const double ratio = source.Scale / Layout.Scale;
      const int halo = filter_resample::resample_halo(source.Scale, Layout.Scale, Pending.Method);
      const int w = int(std::ceil(BLOCK_WIDTH * ratio)) + 2 * halo + 4;
      const int h = int(std::ceil(BLOCK_HEIGHT * ratio)) + 2 * halo + 4;
      Padding = Pending.PaddingBytes ? size_t(w) * h * 4 : 0;
      const size_t bytes = filter_resample::crop_workspace(BLOCK_WIDTH, BLOCK_HEIGHT, ratio, Options.Method,
         source.Format);
      CacheBytes = (Export or Pending.Parameter) ? sample_cache::BYTES : 0;
      Scratch = (bytes + Padding + CacheBytes + 15) & ~size_t(15);
   }

   ERR block(extLightingFX &Effect, const rect &Clip, uint8_t *Dest, int Stride, uint8_t *Work) const {
      auto source = Input.Source;
      if (Export) {
#ifdef UNIT_TESTS
         ++glLightingExportBlocks;
#endif
         filter_surface *unused = nullptr;
         auto error = prepare_normal_height(Effect.Filter, *Input.Binding->Producer, Input.Method,
            Input.Binding->Contract.Edge, source, unused, nullptr, &Clip, { Work + Scratch - Padding, Padding });
         if (error != ERR::Okay) return error;
      }
      const size_t bytes = size_t(Stride) * (Clip.height() - 1) + size_t(Clip.width()) * 4;
      auto options = Options;
      options.Workspace = { Work + CacheBytes, Scratch - Padding - CacheBytes };
      return filter_resample::resample(source, source.Scale, { { Dest, bytes }, Clip, Stride, Layout.Scale }, options);
   }

   ERR fill(extLightingFX &Effect, const rect &Clip, uint8_t *Work, size_t Pitch, int Workers) {
      auto &view = *Input.Destination;
      view = Layout;
      view.Data = Pixels;
      view.OriginX = Clip.left;
      view.OriginY = Clip.top;
      view.Width = Clip.width();
      view.Height = Clip.height();
      view.Valid = { 0, 0, view.Width, view.Height };
      view.Stride = view.Width * 4;
      if (Input.Parameter) {
         view.Format = filter_surface_format::SCALAR_F32;
         view.Bitmap = nullptr;
         Input.Parameter->ParameterBounds = { 0, 0, view.Width, view.Height };
         Input.Parameter->ProducerRegion = nullptr;
      }

      std::atomic<ERR> result{ ERR::Okay };
      filter_rows_limited(view.Width, 0, Workers, [&](int Start, int End) {
         for (int i=Start; i < End; ++i) {
            auto work = Work + i * Pitch;
            const int columns = (view.Width + BLOCK_WIDTH - 1) / BLOCK_WIDTH;
            const int count = columns * ((view.Height + BLOCK_HEIGHT - 1) / BLOCK_HEIGHT);
            for (int index=i; index < count; index += Workers) {
               const int x = (index % columns) * BLOCK_WIDTH, y = (index / columns) * BLOCK_HEIGHT;
               const int w = std::min(BLOCK_WIDTH, view.Width - x), h = std::min(BLOCK_HEIGHT, view.Height - y);
               auto dest = Pixels + y * view.Stride + x * 4;
               if (Input.Parameter) {
                  auto error = gather(Effect, Clip.left + x, Clip.top + y, w, h, dest, view.Stride, work);
                  if (error != ERR::Okay) { result.store(error); return; }
               }
               else {
                  rect area{ Clip.left + x, Clip.top + y, Clip.left + x + w, Clip.top + y + h };
                  auto error = block(Effect, area, dest, view.Stride, work);
                  if (error != ERR::Okay) { result.store(error); return; }
               }
            }
         }
      }, Workers);
      return result.load();
   }

   // Resolve the parameter's addressing on the full grid before cropping.  Store the extracted channel so that
   // a transparent or out-of-domain sample can retain the parameter's fallback, including a NaN constant marker.

   ERR gather(extLightingFX &Effect, int X, int Y, int W, int H, uint8_t *Dest, int Stride, uint8_t *Work) const {
      sample_cache cached;
      for (int y=0; y < H; ++y) {
         auto out = (float *)(Dest + y * Stride);
         for (int x=0; x < W; ++x) {
            int sx, sy;
            if (not Parameter.parameter_address(X + x - Layout.OriginX, Y + y - Layout.OriginY, sx, sy)) {
               out[x] = Parameter.Contract.Fallback[0];
               continue;
            }
            const uint8_t *pixel;
            if (auto error = sample(Effect, sx, sy, cached, Work, pixel); error != ERR::Okay) return error;
            if (Layout.Bitmap) out[x] = Parameter.rgba_sample(pixel)[0];
            else {
               const auto value = *(const float *)pixel;
               out[x] = std::isfinite(value) ? value : Parameter.Contract.Fallback[0];
            }
         }
      }
      return ERR::Okay;
   }

   ERR sample(extLightingFX &Effect, int X, int Y, sample_cache &Cache, uint8_t *Work, const uint8_t *&Pixel) const {
      auto contains = [&](const rect &Block) {
         return (X >= Block.left) and (X < Block.right) and (Y >= Block.top) and (Y < Block.bottom);
      };
      if (not contains(Cache.Blocks[Cache.Current])) {
         const auto match = std::ranges::find_if(Cache.Blocks, contains);
         if (match != Cache.Blocks.end()) Cache.Current = size_t(match - Cache.Blocks.begin());
         else {
            Cache.Current = Cache.Next;
            Cache.Next = (Cache.Next + 1) % Cache.Blocks.size();
            auto &cached = Cache.Blocks[Cache.Current];
            const int left = (X / BLOCK_WIDTH) * BLOCK_WIDTH, top = (Y / BLOCK_HEIGHT) * BLOCK_HEIGHT;
            cached = { left, top, std::min(Layout.Width, left + BLOCK_WIDTH),
               std::min(Layout.Height, top + BLOCK_HEIGHT) };
            rect area{ left + Layout.OriginX, top + Layout.OriginY,
               cached.right + Layout.OriginX, cached.bottom + Layout.OriginY };
            auto error = block(Effect, area, Work + Cache.Current * BLOCK_BYTES, BLOCK_WIDTH * 4, Work);
            if (error != ERR::Okay) return error;
         }
      }
      const auto &cached = Cache.Blocks[Cache.Current];
      Pixel = Work + Cache.Current * BLOCK_BYTES + ((Y - cached.top) * BLOCK_WIDTH + X - cached.left) * 4;
      return ERR::Okay;
   }
};

//********************************************************************************************************************

struct grid {
   int Width, Height, Workers;
   size_t Padded, Edges, Floats;

   template<class Visit>
   ERR visit(int W, int H, bool ReverseX, bool ReverseY, Visit Function) const {
      const int nx = (W + Width - 1) / Width, ny = (H + Height - 1) / Height;
      for (int j=0; j < ny; ++j) {
         const int y = (ReverseY ? ny - j - 1 : j) * Height;
         for (int i=0; i < nx; ++i) {
            const int x = (ReverseX ? nx - i - 1 : i) * Width;
            rect tile{ x, y, std::min(W, x + Width), std::min(H, y + Height) };
            if (auto error = Function(tile); error != ERR::Okay) return error;
         }
      }
      return ERR::Okay;
   }
};

} // namespace lighting_tiles

//********************************************************************************************************************

ERR lighting_pass::draw_tiled()
{
   using namespace lighting_tiles;
   auto &render = *Effect.Filter->Render;
   const int w = Surface.width, h = Surface.height;
   const size_t available = (MAX_FILTER_SURFACE_BYTES - render.LiveBytes) / sizeof(float);
   const bool exporting = (Effect.Type IS LT::NORMAL) and (render.Plan.Terminal.get() IS &Effect);
   const bool trace = (Radius > 1) and (Surface.spot_height > 0) and (Effect.has_ambient() or Effect.MatcapEnv);
   const bool toksvig = (Effect.Type != LT::NORMAL) and (Effect.Type != LT::DIFFUSE) and
      ((Effect.Features & LFX::SPECULAR_AA) != LFX::NIL);
   const int blur = int(std::ceil(3.0 * std::max(Boost ? DetailSigma : 0.0, CurveSigma)));
   const int ao_halo = trace ? int(std::ceil(Radius)) + 1 : 0;
   const int dequant = Wide ? MAX_TERRACE : int(Legacy);
   const int halo = std::max(LIGHT_PAD + blur, ao_halo) + dequant;
   const double slope = Surface.spot_height * (1.0 / 255.0);
   const int scene_x = Surface.scene_x, scene_y = Surface.scene_y;
   auto region = Source.Valid;
   std::optional<filter_tap_resolver> resolver;
   if (exporting) {
      const auto producer = active_filter_step(&Effect)->Inputs.front().Producer;
      region = filter_input_region(&Effect, Source, producer, Effect.NormalEdge);
      if (not region.valid()) return ERR::Okay;
      if (filter_resolves_taps(render.Transform, Effect.NormalEdge)) {
         auto domain = producer->Subregion;
         domain.shrinking(render.FilterRegion);
         if (not domain.valid()) return ERR::Okay;
         resolver = filter_region_resolver(render.Transform, domain, render.VectorClip.left - Source.OriginX,
            render.VectorClip.top - Source.OriginY, Effect.NormalEdge, Source.Format);
      }
   }

   std::vector<scaled_input> inputs;
   size_t pitch = 0;
   if (Pending) for (auto &input : *Pending) {
      auto &scaled = inputs.emplace_back(*this, input, exporting);
      pitch = std::max(pitch, scaled.Scratch);
   }

   std::vector<shadow_sweep> sweeps;
   bool reverse_x = false, reverse_y = false, checkpoints = false;
   for (size_t i=0; i < Lights.size(); ++i) {
      if (not distant_shadow(*this, i)) continue;
      auto &light = Lights[i];
      auto &sweep = sweeps.emplace_back(*this, light, light.elevation);
      if ((sweeps.size() > 1) and ((reverse_x != sweep.ReverseX) or (reverse_y != sweep.ReverseY))) checkpoints = true;
      reverse_x = sweep.ReverseX;
      reverse_y = sweep.ReverseY;
      light.wrap_blend = sin(std::min(Effect.Penumbra * DEG2RAD, light.elevation * 0.5));
      light.wrap_shadows = (Effect.Type IS LT::COMBINED) and (Effect.Wrap > 0) and (not Effect.LitSphere);
      if (light.wrap_shadows and (light.elevation + asin(Effect.Wrap) < 89 * DEG2RAD)) {
         sweeps.emplace_back(*this, light, light.elevation + asin(Effect.Wrap));
      }
   }

   // Shape a single reusable allocation.  Account for the extra derivative lane read when computing a neighbour
   // normal, even though the outermost dx lane is discarded.  Prefer narrower strips to losing row parallelism.

   auto measure = [&](int Width, int Height, int Workers) {
      const size_t area = size_t(Width) * Height;
      const int margin = int(toksvig and (Width < w));
      const int stride = std::min(w + Pad * 2, Width + 2 * (halo + margin));
      const int rows = std::min(h + Pad * 2, Height + 2 * halo);
      const size_t padded = size_t(stride) * rows;
      const size_t edges = (size_t(w) * (checkpoints ? (h + Height - 1) / Height : 1) +
         size_t(h) * (checkpoints ? (w + Width - 1) / Width : 1)) * SHADOW_LEVELS;
      size_t count = padded_layers(*this) * padded + int(trace) * area + sweeps.size() * (area + edges);
      if (not sweeps.empty()) count += size_t(std::max(Width, Height) + 2) * (2 * SHADOW_LEVELS + 2);
      if (not Effect.ExportAO) count += size_t(Width + 4) * LIGHT_ROW_BUFFERS * Workers;
      count += pitch / 4 * (exporting ? 1 : Workers);
      for (const auto &input : inputs) {
         if (input.Height) count += input.Export ? 0 : padded;
         else if (input.Normal) count += size_t(Width + 2) * (Height + 2);
         else count += area;
      }
      return grid{ Width, Height, Workers, padded, edges, count };
   };

   grid tiles{};
   auto choose = [&](int Width, int Height, size_t Limit, int Threads) {
      const auto candidate = measure(Width, Height, std::min(Threads, std::max(1, Height / 4)));
      if (candidate.Floats > Limit) return false;
      tiles = candidate;
      return true;
   };
#ifdef UNIT_TESTS
   if (glLightingTileHeight > 0) {
      if (not choose(glLightingTileWidth ? std::min(w, glLightingTileWidth) : w,
          std::min(h, glLightingTileHeight), available, Threads)) return ERR::AllocMemory;
   }
#endif
   for (const size_t limit : { std::min(available / 2, size_t(4) << 20), available }) {
      for (int workers=Threads; (not tiles.Width) and workers; workers /= 2) {
         for (int height=512; height >= 64; height /= 2) {
            if (choose(w, std::min(h, height), limit, workers)) break;
         }
         if (tiles.Width) break;
         for (int size=512; size >= 1; size /= 2) {
            if (choose(std::min(w, size), std::min(h, size), limit, workers)) break;
         }
      }
   }
   if (not tiles.Width) return ERR::AllocMemory;

   float *storage;
   if (auto error = get_filter_scratch(&Effect, tiles.Floats, storage); error != ERR::Okay) return error;
   kt::Log("LightingFX").detail("Tiles %dx%d workers=%d scratch=%zu live_bytes=%zu", tiles.Width, tiles.Height,
      tiles.Workers, tiles.Floats * sizeof(float), render.LiveBytes);
   auto take = [&](size_t Count) { auto ptr = storage; storage += Count; return ptr; };
   auto resample_work = (uint8_t *)take(pitch / 4 * (exporting ? 1 : tiles.Workers));
   const size_t area = size_t(tiles.Width) * tiles.Height;
   float *raw = take(tiles.Padded);
   float *heights = dequant ? take(tiles.Padded) : raw;
   float *work = dequant ? raw : ((Boost or (CurveSigma > 0)) ? take(tiles.Padded) : nullptr);
   float *detail = Boost ? take(tiles.Padded) : nullptr;
   float *curve = (CurveSigma > 0) ? take(tiles.Padded) : heights;
   float *ao = trace ? take(area) : nullptr;
   const size_t row_size = size_t(tiles.Width + 4) * LIGHT_ROW_BUFFERS;
   float *buffers = Effect.ExportAO ? nullptr : take(row_size * tiles.Workers);
   float *volume = sweeps.empty() ? nullptr : take(size_t(std::max(tiles.Width, tiles.Height) + 2) *
      (2 * SHADOW_LEVELS + 2));
   for (auto &sweep : sweeps) {
      sweep.Edges = take(tiles.Edges);
      sweep.Output = take(area);
   }

   size_t next = 0;
   for (size_t i=0; i < Lights.size(); ++i) {
      if (not distant_shadow(*this, i)) continue;
      auto &light = Lights[i];
      light.shadow = sweeps[next++].Output;
      if (light.wrap_shadows and (light.elevation + asin(Effect.Wrap) < 89 * DEG2RAD)) {
         light.raised = sweeps[next++].Output;
      }
   }
   const lit_light no_light;
   const auto &first = Lights.empty() ? no_light : Lights.front();
   Effect.WrapShadows = first.wrap_shadows;
   Effect.WrapBlend = first.wrap_blend;

   scaled_input *primary = nullptr;
   for (auto &input : inputs) {
      if (input.Height) {
         primary = &input;
         if (not exporting) input.Pixels = (uint8_t *)take(tiles.Padded);
      }
      else if (input.Normal) input.Pixels = (uint8_t *)take(size_t(tiles.Width + 2) * (tiles.Height + 2));
      else input.Pixels = (uint8_t *)take(area);
   }

   auto for_rows = [&](int Count, const auto &Function) {
      filter_rows_limited(tiles.Width, 0, Count, Function, std::min(tiles.Workers, std::max(1, Count / 4)));
   };

   lit_surface tile = Surface;
   tile.heights = heights;
   tile.detail = detail;
   tile.curve = curve;
   tile.heightfield_ao = ao;
   tile.shadow = first.shadow;
   tile.raised = first.raised;
   tile.frame_width = w;
   tile.frame_height = h;
   const bool scalar = is_float_format(Source.Format);
   const int alpha = scalar ? 0 : Source.Bitmap->ColourFormat->AlphaPos >> 3;
   const int margin = int(toksvig and (tiles.Width < w));
   rect padded{ 0 };

   auto load = [&](const rect &Box, bool Shading) -> ERR {
      tile.tile_x = Box.left;
      tile.tile_y = Box.top;
      tile.scene_x = scene_x + Box.left;
      tile.scene_y = scene_y + Box.top;
      tile.width = Box.width();
      tile.height = Box.height();
      const int reach = Shading ? halo : LIGHT_PAD + dequant;
      const int horizontal = reach + (Shading ? margin : 0);
      padded = { std::max(-Pad, Box.left - horizontal), std::max(-Pad, Box.top - reach),
         std::min(w + Pad, Box.right + horizontal), std::min(h + Pad, Box.bottom + reach) };

      // gaussian_blur limits its radius by the stride.  A short final tile still needs the full kernel.
      const int minimum = std::min(w + Pad * 2, 2 * blur + 1);
      if (Shading and (padded.width() < minimum)) {
         padded.left = std::max(-Pad, padded.right - minimum);
         padded.right = padded.left + minimum;
      }
      const int stride = tile.stride = padded.width();
      tile.interior = (Box.top - padded.top) * stride + Box.left - padded.left;

      if (primary and (not exporting)) {
         const rect clip{ scene_x + std::max(0, padded.left), scene_y + std::max(0, padded.top),
            scene_x + std::min(w, padded.right), scene_y + std::min(h, padded.bottom) };
         auto error = primary->fill(Effect, clip, resample_work, pitch, tiles.Workers);
         if (error != ERR::Okay) return error;
      }

      // The terminal can wrap to the opposite side of the producer.  Switching the active grid to extend a
      // scaled producer must remain on the drawing thread, before the parallel reconstruction passes.
      if (exporting) {
         sample_cache cached;
         // Walk one cache column at a time.  Traversing the entire scanline would rebuild the same
         // resampled block for every row of a wide export.
         for (int start=padded.left; start < padded.right;) {
            const int local = start + (scene_x - Source.OriginX);
            const int next = (local < 0) ? -local : BLOCK_WIDTH - (local % BLOCK_WIDTH);
            const int end = primary ? std::min(padded.right, start + next) : padded.right;
            for (int y=padded.top; y < padded.bottom; ++y) {
               float *dest = raw + (y - padded.top) * stride + (start - padded.left);
               for (int x=start; x < end; ++x) {
                  int64_t sx = scene_x - Source.OriginX + x, sy = scene_y - Source.OriginY + y;
                  if (resolver) {
                     if (not resolver->resolve(sx, sy, region.left, region.top, region.right, region.bottom)) sx = -1;
                  }
                  else {
                     sx = filter_edge_index(sx, region.left, region.right, Effect.NormalEdge);
                     sy = filter_edge_index(sy, region.top, region.bottom, Effect.NormalEdge);
                  }
                  float value = 0;
                  if ((sx >= region.left) and (sx < region.right) and (sy >= region.top) and (sy < region.bottom)) {
                     const uint8_t *pixel;
                     if (primary) {
                        auto error = primary->sample(Effect, int(sx), int(sy), cached, resample_work, pixel);
                        if (error != ERR::Okay) return error;
                     }
                     else pixel = Source.row(int(sy)) + sx * 4;
                     value = scalar ? 255.0f * filter_height_sample<true>(pixel, 0, 0) : pixel[alpha];
                  }
                  *dest++ = value;
               }
            }
            start = end;
         }
      }
      else for_rows(padded.height(), [&](int Start, int End) {
         const int left = std::max(padded.left, 0), right = std::min(padded.right, w);
         for (int py=Start; py < End; ++py) {
            const int y = std::clamp(padded.top + py, 0, h - 1);
            float *dest = raw + py * stride;
            float *out = dest + (left - padded.left);
            if (scalar) load_lighting_height_row(Source, out, scene_x + left, scene_y + y, right - left);
            else {
               const int sx = primary ? scene_x - Source.OriginX : Source.Bitmap->Clip.Left;
               const int sy = primary ? scene_y - Source.OriginY : Source.Bitmap->Clip.Top;
               const auto row = Source.row(sy + y) + (sx + left) * 4 + alpha;
               for (int i=0; i < right - left; ++i) out[i] = row[i * 4];
            }
            std::fill_n(dest, left - padded.left, out[0]);
            std::fill_n(out + (right - left), padded.right - right, out[right - left - 1]);
         }
      });
      reconstruct_heights(raw, heights, stride, padded.height(), Wide, Legacy, for_rows);
      return ERR::Okay;
   };

   // Normalise every ranged light against the complete surface, independent of tile visitation order.

   for (auto &light : Lights) {
      if ((light.kind IS LS::DISTANT) or (not (light.range > 0))) continue;
      const auto &pos = light.position;
      const double range = light.range;
      const rect bounds{ int(std::clamp(std::floor(pos.x - range), 0.0, double(w))),
         int(std::clamp(std::floor(pos.y - range), 0.0, double(h))),
         int(std::clamp(std::ceil(pos.x + range) + 1, 0.0, double(w))),
         int(std::clamp(std::ceil(pos.y + range) + 1, 0.0, double(h))) };
      double nearest = std::numeric_limits<double>::infinity();
      auto result = tiles.visit(w, h, false, false, [&](rect Box) {
         Box.shrinking(bounds);
         if (not Box.valid()) return ERR::Okay;
         if (auto error = load(Box, false); error != ERR::Okay) return error;
         for (int y=Box.top; y < Box.bottom; ++y) {
            const auto row = heights + tile.interior + (y - Box.top) * tile.stride;
            const double dy = pos.y - y;
            for (int x=Box.left; x < Box.right; ++x) {
               const double dx = pos.x - x;
               const double dz = pos.z - (double(row[x - Box.left]) * (1.0 / 255.0) * Surface.spot_height);
               nearest = std::min(nearest, dx * dx + dy * dy + dz * dz);
            }
         }
         return ERR::Okay;
      });
      if (result != ERR::Okay) return result;
      light.nearest = sqrt(nearest);
      light.reaches = light.nearest < range;
      light.nearest_term = std::max(nearest, LIGHT_COINCIDENCE_SQUARED);
   }

   if (checkpoints) for (const auto &sweep : sweeps) {
      auto result = tiles.visit(w, h, sweep.ReverseX, sweep.ReverseY, [&](const rect &Box) {
         if (auto error = load(Box, false); error != ERR::Okay) return error;
         sweep.run(tile, tiles.Width, tiles.Height, volume, true, false);
         return ERR::Okay;
      });
      if (result != ERR::Okay) return result;
   }

   return tiles.visit(w, h, reverse_x, reverse_y, [&](const rect &Box) {
      if (auto error = load(Box, true); error != ERR::Okay) return error;
      for (const auto &sweep : sweeps) sweep.run(tile, tiles.Width, tiles.Height, volume, checkpoints, checkpoints);

      if (Boost) detail_layer(heights, detail, work, tile.stride, padded.height(), DetailSigma, for_rows);
      if (CurveSigma > 0) {
         gaussian_blur(heights, curve, work, tile.stride, padded.height(), CurveSigma, for_rows, [](int) { });
      }
      if (trace) {
         const int x = std::max(0, Box.left - ao_halo), y = std::max(0, Box.top - ao_halo);
         const auto base = heights + (y - padded.top) * tile.stride + (x - padded.left);
         const heightfield_ao::field field{ base, tile.stride, std::min(w, Box.right + ao_halo) - x,
            std::min(h, Box.bottom + ao_halo) - y, ao, scene_x + x, scene_y + y };
         heightfield_ao::compute_heightfield_ao_region(field, slope, Radius, Effect.AOStrength, for_rows,
            Box.left - x, Box.top - y, tile.width, tile.height);
      }

      for (auto &input : inputs) {
         if (input.Height) continue;
         const int extra = int(input.Normal and toksvig);
         const rect clip{ scene_x + std::max(0, Box.left - extra), scene_y + std::max(0, Box.top - extra),
            scene_x + std::min(w, Box.right + extra), scene_y + std::min(h, Box.bottom + extra) };
         auto error = input.fill(Effect, clip, resample_work, pitch, tiles.Workers);
         if (error != ERR::Okay) return error;
      }
      if (Albedo) {
         const int x = tile.scene_x - Albedo->OriginX, y = tile.scene_y - Albedo->OriginY;
         tile.albedo = Albedo->row(y) + x * filter_pixel_bytes(Albedo->Format);
         tile.albedo_stride = Albedo->Stride;
         tile.albedo_width = Albedo->Valid.right - x;
         tile.albedo_height = Albedo->Valid.bottom - y;
         tile.albedo_premul = Albedo->Alpha IS filter_alpha::PREMULTIPLIED;
      }

      filter_rows_limited(tile.width, 0, tiles.Workers, [&](int Start, int End) {
         for (int i=Start; i < End; ++i) {
            const int y0 = i * tile.height / tiles.Workers, y1 = (i + 1) * tile.height / tiles.Workers;
            if (y0 IS y1) continue;
            if (Effect.ExportAO) Effect.render_export_ao<true>(y0, y1, tile, tile.width);
            else shade_lighting_rows<true>(Effect, tile, first, y0, y1, tile.width, buffers + i * row_size);
         }
      }, tiles.Workers);
      return ERR::Okay;
   });
}

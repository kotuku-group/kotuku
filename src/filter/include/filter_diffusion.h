// Raster constraints and colour transfers for the shared diffusion solver.

#pragma once

#include "../../link/diffusion_blur.h"
#include "gradient_oklab.h"
#include <bit>
#include <memory_resource>

namespace filter_diffusion {

inline constexpr int MAX_AXIS = 4096;

// Only the pixel planes belong in the slab. Debug standard libraries can rebind a vector allocator
// to allocate iterator bookkeeping, which must leave the first plane at the start of the slab.

template<class T>
struct plane_allocator {
   using value_type = T;
   std::pmr::memory_resource *Storage;

   plane_allocator(std::pmr::memory_resource *Resource = std::pmr::get_default_resource()) noexcept :
      Storage(Resource) { }

   template<class U>
   plane_allocator(const plane_allocator<U> &Other) noexcept : Storage(Other.Storage) { }

   auto allocator() const {
      if constexpr (std::is_same_v<T, float> or std::is_same_v<T, uint8_t>) {
         return std::pmr::polymorphic_allocator<T>(Storage);
      }
      else return std::allocator<T>();
   }

   T * allocate(size_t Count) { return allocator().allocate(Count); }
   void deallocate(T *Data, size_t Count) noexcept { allocator().deallocate(Data, Count); }
   bool operator==(const plane_allocator &) const = default;
};

template<int Channels>
using level = diffusion::DiffusionSolverLevel<Channels, plane_allocator<float>>;

// The component queue remains live during coarsening. Only the guide and detector can reuse its storage.

inline size_t mask_bytes(size_t Count) { return (Count + 3) & ~size_t(3); }

template<int Channels>
size_t level_bytes(int Width, int Height, bool Weighted)
{
   return diffusion::diffusion_level_bytes<Channels>(Width, Height, Weighted);
}

template<int Channels>
size_t workspace_bytes(int Width, int Height, bool Weighted)
{
   const size_t count = size_t(Width) * Height;
   const size_t fine = level_bytes<Channels>(Width, Height, Weighted);
   const size_t coarse = diffusion::diffusion_coarse_bytes<Channels>(Width, Height, Weighted);
   if (not Weighted) return fine + coarse;
   return fine + mask_bytes(count) + coarse + count * sizeof(int);
}

//********************************************************************************************************************

struct colour_space {
   bool Linear, OKLab;

   void prepare(float *Out, float R, float G, float B, float Alpha) const {
      const float a = std::clamp(finite_hdr(Alpha), 0.0f, 1.0f);
      R = finite_hdr(R);
      G = finite_hdr(G);
      B = finite_hdr(B);
      if (OKLab) {
         const auto lab = oklab::from_linear_rgb(R, G, B);
         R = float(lab.l);
         G = float(lab.a);
         B = float(lab.b);
      }
      Out[0] = R * a;
      Out[1] = G * a;
      Out[2] = B * a;
      Out[3] = a;
   }

   agg::rgba straight(const float *Pixel, bool HDR) const {
      const float alpha = Pixel[3];
      if (not (alpha > 1e-6f)) return { 0, 0, 0, 0 };
      const double inv = 1.0 / alpha;
      const double a = std::min(1.0f, alpha);
      const double r = Pixel[0] * inv, g = Pixel[1] * inv, b = Pixel[2] * inv;
      if (not OKLab) return { r, g, b, a };
      if (not HDR) return map_oklab_to_linear_rgb({ r, g, b }, a);
      const auto rgb = oklab::to_linear_rgb({ r, g, b });
      return { rgb.r, rgb.g, rgb.b, a };
   }

   uint8_t encode(double Value) const {
      if (not Linear) return uint8_t(std::clamp(Value, 0.0, 1.0) * 255 + 0.5);
      if (not (Value > 0)) return 0;
      if (Value >= 1) return 255;

      // A 12-bit bucket spans at most one byte transition, even on the linear toe of the sRGB curve.
      // Compare with that transition to retain round-to-nearest without quantising the input first.
      static const auto table = [] {
         struct encoding {
            std::array<uint8_t, 4096> bytes;
            std::array<double, 256> thresholds;
         } lut;
         for (size_t i = 0; i < lut.bytes.size(); i++) lut.bytes[i] = srgb_transfer::encode_byte(i / 4096.0);
         for (size_t i = 0; i < 255; i++) lut.thresholds[i] = srgb_transfer::to_linear((i + 0.5) / 255);
         lut.thresholds[255] = 1;
         return lut;
      }();
      const auto byte = table.bytes[size_t(Value * 4096)];
      return byte + (Value >= table.thresholds[byte]);
   }
};

//********************************************************************************************************************
// Three fractional boxes match the requested variance without increasing the work per pixel with sigma.
// Each box has unit taps at [-Radius, Radius] and a fractional tap just beyond each end.

struct guide_box {
   int Radius;
   double Fraction, Scale;

   explicit guide_box(double Sigma) {
      Radius = int(std::sqrt(Sigma * Sigma + 0.25) - 0.5);
      const double variance = Sigma * Sigma / 3;
      const double r = Radius;
      Fraction = (2 * r + 1) * (variance - r * (r + 1) / 3) / (2 * ((r + 1) * (r + 1) - variance));
      Scale = 1 / (2 * r + 1 + 2 * Fraction);
   }

   double response() const {
      // At radius >= 2 the triple convolution has central tap 3r(r+1)+1 before adding the fractional
      // endpoints. One endpoint contributes 6rf, two contribute 6f² and the adjacent tap is one less.
      const double r = Radius;
      const double centre = 3 * r * (r + 1) + 1 + 6 * Fraction * (r + Fraction);
      return (2 * centre - 1) * Scale * Scale * Scale;
   }

   // Slide over one pixel per step horizontally, or a strip of adjacent columns vertically.
   template<int Lanes>
   void pass(const float *Source, float *Dest, int Length, int Stride, FEM Edge) const {
      const float zero[Lanes] = {};
      auto tap = [&](int I) {
         const int i = filter_edge_index(I, 0, Length, Edge);
         return i < 0 ? zero : Source + i * Stride;
      };

      // Seed the window with at most two periods, even on a one-pixel axis at maximum sigma.
      double sum[Lanes] = {};
      int first = -Radius, last = Radius;
      if (Radius >= Length) {
         if ((Edge IS FEM::CLAMP) or (Edge IS FEM::TRANSPARENT)) {
            first = 0;
            last = Length - 1;
            if (Edge IS FEM::CLAMP) {
               for (int c = 0; c < Lanes; c++) {
                  sum[c] = double(Radius) * Source[c] + double(Radius - last) * Source[last * Stride + c];
               }
            }
         }
         else {
            const int period = Edge IS FEM::MIRROR ? 2 * Length : Length;
            const int repeats = (2 * Radius + 1) / period;
            const double copies = repeats * (period / Length);
            first += repeats * period;
            for (int i = 0; i < Length; i++) {
               for (int c = 0; c < Lanes; c++) sum[c] += copies * Source[i * Stride + c];
            }
         }
      }
      for (int i = first; i <= last; i++) {
         const auto pixel = tap(i);
         for (int c = 0; c < Lanes; c++) sum[c] += pixel[c];
      }

      auto left = tap(-Radius - 1);
      for (int i = 0; i < Length; i++) {
         const auto right = tap(i + Radius + 1);
         const auto drop = tap(i - Radius);
         for (int c = 0; c < Lanes; c++) {
            Dest[i * Stride + c] = float((sum[c] + Fraction * (double(left[c]) + right[c])) * Scale);
            sum[c] += double(right[c]) - drop[c];
         }
         left = drop;
      }
   }

   template<int Lanes>
   void apply(const float *Source, float *Temp, float *Dest, int Length, int Stride, FEM Edge) const {
      pass<Lanes>(Source, Dest, Length, Stride, Edge);
      pass<Lanes>(Dest, Temp, Length, Stride, Edge);
      pass<Lanes>(Temp, Dest, Length, Stride, Edge);
   }
};

//********************************************************************************************************************
// Preserve the sharp input in solution. The intermediate image shares storage with the detector and coarse
// levels, which are only needed after the guide has been written to the right-hand side.

template<int Channels, class Allocator>
inline double smooth_guide(diffusion::DiffusionSolverLevel<Channels, Allocator> &Level, float *Temp, double Sigma,
   FEM Edge, BS::thread_pool<> *Pool)
{
   const int width = Level.width, height = Level.height, stride = width * Channels;
   auto result = Level.rhs.data();
   auto source_row = [&](int Y) -> const float * {
      const auto row = Level.solution.data() + Y * stride;
      if constexpr (Channels IS 4) return row;
      // Inpaint needs the original NaNs to distinguish holes from valid zero-valued seeds.
      auto clean = result + Y * stride;
      for (int x = 0; x < width; x++) clean[x] = finite_hdr(row[x]);
      return clean;
   };

   if (Sigma > 3) {
      const guide_box box(Sigma);
      diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            box.apply<Channels>(source_row(y), result + y * stride, Temp + y * stride, width, Channels, Edge);
         }
      }, Pool);
      diffusion::diffusion_parallel_rows(width, height, [&](int Start, int End) {
         int x = Start * Channels;
         for (; x + 32 <= End * Channels; x += 32) {
            box.apply<32>(Temp + x, Temp + x, result + x, height, stride, Edge);
         }
         for (; x < End * Channels; x += Channels) {
            box.apply<Channels>(Temp + x, Temp + x, result + x, height, stride, Edge);
         }
      }, Pool);
      return box.response();
   }

   diffusion::AxisPass pass(Sigma * Sigma, 1, 1);
   pass.variance = Sigma * Sigma; // Retain every sample, with no decimation.
   const auto weights = diffusion::gaussian_kernel(pass);
   const int radius = pass.radius;
   diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         const auto row = source_row(y);
         auto filter = [&](int X, bool Border) {
            float sum[Channels] = {};
            for (int k = -radius; k <= radius; k++) {
               int sx = X + k;
               if (Border) {
                  sx = filter_edge_index(sx, 0, width, Edge);
                  if (sx < 0) continue;
               }
               for (int c = 0; c < Channels; c++) sum[c] += row[sx * Channels + c] * weights[k + radius];
            }
            std::copy_n(sum, Channels, Temp + y * stride + X * Channels);
         };
         int x = 0;
         for (; x < std::min(radius, width); x++) filter(x, true);
         for (; x < width - radius; x++) filter(x, false);
         for (; x < width; x++) filter(x, true);
      }
   }, Pool);
   diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         auto out = result + y * stride;
         std::fill_n(out, stride, 0.0f);
         for (int k = -radius; k <= radius; k++) {
            const int sy = filter_edge_index(y + k, 0, height, Edge);
            if (sy < 0) continue;
            const auto row = Temp + sy * stride;
            const float weight = weights[k + radius];
            for (int i = 0; i < stride; i++) out[i] += row[i] * weight;
         }
      }
   }, Pool);

   // Response of an axis-aligned unit step to the two-sample difference after smoothing.
   return double(weights[radius]) + (radius ? weights[radius - 1] : 0);
}

//********************************************************************************************************************

struct map_reader {
   const filter_map_view &Map;
   std::array<double, 256> LUT;
   bool UseLUT;

   explicit map_reader(const filter_map_view &View) : Map(View) {
      UseLUT = Map.Source.Data and Map.prepare_colour_lut(LUT);
   }

   float operator()(int X, int Y) const {
      return Map.sample(X + 0.5, Y + 0.5, UseLUT ? LUT.data() : nullptr)[0];
   }
};

//********************************************************************************************************************

struct constraints {
   bool Inpaint;
   double Threshold, Sharpness, MaskThreshold;
   filter_map_view Mask, Barrier;
   filter_param_sampler Radius, Strength;
   int OriginX, OriginY;

   template<int Channels>
   static float conductance(const float *A, const float *B, double Amount, double InvThresholdSq, double Exponent) {
      double squared = 0;
      for (int c = 0; c < Channels; c++) {
         const double delta = double(A[c]) - B[c];
         squared += delta * delta;
      }
      const double ratio = squared * InvThresholdSq;
      const double power = Exponent IS 0.5 ? std::sqrt(ratio) : Exponent IS 1 ? ratio :
         Exponent IS 2 ? ratio * ratio : std::pow(ratio, Exponent);
      const double weight = 1.0 / (1.0 + power);
      return float(Amount IS 1 ? weight : std::lerp(1.0, weight, Amount));
   }

   template<int Channels, class Allocator>
   void build(diffusion::DiffusionSolverLevel<Channels, Allocator> &Level, bool Smoothed,
      BS::thread_pool<> *Pool = nullptr) const
   {
      const int width = Level.width, height = Level.height;
      if (Level.has_weights) {
         // Cache the barrier in the screening plane until all incident faces have read it.
         if (Barrier.Source.Data) {
            const map_reader barrier(Barrier);
            diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
               for (int y = Start; y < End; y++) {
                  for (int x = 0; x < width; x++) {
                     Level.wdir[y * width + x] = std::clamp(barrier(x + OriginX, y + OriginY), 0.0f, 1.0f);
                  }
               }
            }, Pool);
         }

         const auto guide = Smoothed ? Level.rhs.data() : Level.solution.data();
         const double threshold = std::max(Threshold, 1.0e-4);
         const double inv_threshold_sq = 1 / (threshold * threshold);
         const double exponent = Sharpness * 0.5;
         diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               for (int x = 0; x < width; x++) {
                  const int i = y * width + x;
                  const double amount = Strength.sample_pixel(x + OriginX, y + OriginY);
                  auto face = [&](int J) {
                     if (not amount) return 1.0f;
                     if (Barrier.Source.Data) return float(1.0 - amount * std::max(Level.wdir[i], Level.wdir[J]));
                     return conductance<Channels>(guide + i * Channels, guide + J * Channels, amount,
                        inv_threshold_sq, exponent);
                  };
                  if (x + 1 < width) Level.wx[i] = face(i + 1);
                  if (y + 1 < height) Level.wy[i] = face(i + width);
               }
            }
         }, Pool);
      }

      const map_reader read_mask(Mask);
      diffusion::diffusion_parallel_rows(height, width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            for (int x = 0; x < width; x++) {
               const int i = y * width + x;
               const int sx = x + OriginX, sy = y + OriginY;
               auto pixel = Level.solution.data() + i * Channels;
               const double mask = Mask.Source.Data ? std::clamp(read_mask(sx, sy), 0.0f, 1.0f) : 1.0;
               if (Inpaint) {
                  if (Level.has_weights) Level.wdir[i] = 0;
                  const bool fixed = Mask.Source.Data ? mask >= MaskThreshold :
                     Channels IS 1 ? pixel[0] != 0 : pixel[3] >= MaskThreshold;
                  Level.mask[i] = fixed ? 255 : 0;
                  if constexpr (Channels IS 1) {
                     if (not std::isfinite(pixel[0])) {
                        Level.mask[i] = 0;
                        pixel[0] = 0;
                     }
                  }
               }
               else {
                  const double radius = Radius.sample_pixel(sx, sy);
                  // A sub-resolution radius can make the screening term overflow or swamp every face in float.
                  const double lambda = (radius > 0) and (mask > 0) ? mask / (radius * radius) : 0;
                  const bool fixed = (radius <= 0) or (lambda >= 1.0e8);
                  Level.mask[i] = fixed ? 255 : 0;
                  Level.wdir[i] = fixed ? 0 : float(lambda);
                  for (int c = 0; c < Channels; c++) Level.rhs[i * Channels + c] = -Level.wdir[i] * pixel[c];
               }
            }
         }
      }, Pool);
   }
};

//********************************************************************************************************************
// The detector retains one normal and magnitude per pixel. Only the linked crest mask survives the colour solve.

struct edge_sample {
   float X, Y, Magnitude;
};

struct edge_field {
   int Width, Height;
   FEM Edge;
   std::span<edge_sample> Samples;
   std::span<uint8_t> Crests;

   int index(int X, int Y) const {
      X = filter_edge_index(X, 0, Width, Edge);
      Y = filter_edge_index(Y, 0, Height, Edge);
      return (X < 0) or (Y < 0) ? -1 : Y * Width + X;
   }

   struct bilinear {
      int TL, TR, BL, BR;
      float TX, TY;

      template<class Read>
      float sample(const Read &Value) const {
         auto tap = [&](int I) { return I < 0 ? 0.0f : Value(I); };
         return std::lerp(std::lerp(tap(TL), tap(TR), TX), std::lerp(tap(BL), tap(BR), TX), TY);
      }
   };

   bilinear taps(double X, double Y) const {
      const int x = int(std::floor(X)), y = int(std::floor(Y));
      const float tx = float(X - x), ty = float(Y - y);
      if ((x >= 0) and (x + 1 < Width) and (y >= 0) and (y + 1 < Height)) {
         const int i = y * Width + x;
         return { i, i + 1, i + Width, i + Width + 1, tx, ty };
      }
      return { index(x, y), index(x + 1, y), index(x, y + 1), index(x + 1, y + 1), tx, ty };
   }

   float magnitude(double X, double Y) const {
      return taps(X, Y).sample([&](int I) { return Samples[I].Magnitude; });
   }

   // The principal eigenvector of the Di Zenzo tensor gives the normal even at isoluminant colour steps.
   // Include premultiplied alpha so black silhouettes on transparency also have a direction.

   template<int Channels>
   void detect(const float *Guide, double Response, const filter_map_view &Map, int OriginX, int OriginY,
      BS::thread_pool<> *Pool) const
   {
      // Publish mapped magnitudes before computing normals. Flat guide pixels need their neighbours' values.
      if (Map.Source.Data) {
         const map_reader read(Map);
         diffusion::diffusion_parallel_rows(Height, Width, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               for (int x = 0; x < Width; x++) {
                  const float value = read(OriginX + x, OriginY + y);
                  Samples[y * Width + x].Magnitude = std::max(finite_hdr(value), 0.0f);
               }
            }
         }, Pool);
      }

      diffusion::diffusion_parallel_rows(Height, Width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            for (int x = 0; x < Width; x++) {
               const int i = y * Width + x;
               auto &sample = Samples[i];
               if (Map.Source.Data and not sample.Magnitude) {
                  sample.X = sample.Y = 0;
                  continue;
               }
               const int l = x ? i - 1 : index(-1, y);
               const int r = x + 1 < Width ? i + 1 : index(Width, y);
               const int t = y ? i - Width : index(x, -1);
               const int b = y + 1 < Height ? i + Width : index(x, Height);
               double xx = 0, yy = 0, xy = 0;
               for (int c = 0; c < Channels; c++) {
                  auto tap = [&](int I) { return I < 0 ? 0.0 : double(finite_hdr(Guide[I * Channels + c])); };
                  const double dx = tap(r) - tap(l), dy = tap(b) - tap(t);
                  xx += dx * dx;
                  yy += dy * dy;
                  xy += dx * dy;
               }

               if (not Map.Source.Data and (xx + yy IS 0)) {
                  sample = {};
                  continue;
               }

               // Use the longer of (eigen - yy, xy) and (xy, eigen - xx) to avoid cancellation.
               const double difference = xx - yy;
               const double root = std::sqrt(difference * difference + 4 * xy * xy);
               const double eigen = 0.5 * (xx + yy + root);
               double dx = xx >= yy ? root + difference : 2 * xy;
               double dy = xx >= yy ? 2 * xy : root - difference;
               if (not Map.Source.Data) {
                  const double limit = std::numeric_limits<float>::max();
                  sample.Magnitude = float(std::min(std::sqrt(eigen) / Response, limit));
               }
               else if (eigen < 1e-16) {
                  auto read = [&](int I) { return I < 0 ? 0.0 : double(Samples[I].Magnitude); };
                  dx = read(r) - read(l);
                  dy = read(b) - read(t);
                  // A symmetric one-pixel ridge has zero central difference at its peak.
                  if ((dx IS 0) and (dy IS 0)) {
                     dx = sample.Magnitude - read(l);
                     dy = sample.Magnitude - read(t);
                  }
               }

               const double squared = dx * dx + dy * dy;
               const double inv = squared ? 1 / std::sqrt(squared) : 0;
               float nx = squared ? float(dx * inv) : 1.0f;
               float ny = float(dy * inv);
               if (std::abs(nx) < 1e-7f) nx = 0;
               if (std::abs(ny) < 1e-7f) ny = 0;
               // Choose a consistent direction for the strict half of the plateau test.
               if ((std::abs(nx) >= std::abs(ny) ? nx : ny) < 0) {
                  nx = -nx;
                  ny = -ny;
               }
               sample.X = nx;
               sample.Y = ny;
            }
         }
      }, Pool);
   }

   // Strict on just one side, so an even-width step leaves exactly one crest. The queue holds each pixel once.

   bool link(double Threshold, double LowThreshold, std::span<int> Queue, BS::thread_pool<> *Pool = nullptr) const {
      auto neighbour = [&](double X, double Y) {
         if ((X < 0) or (Y < 0) or (X > Width - 1) or (Y > Height - 1)) return 0.0f;
         return magnitude(X, Y);
      };
      diffusion::diffusion_parallel_rows(Height, Width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            for (int x = 0; x < Width; x++) {
               const int i = y * Width + x;
               Crests[i] = 0;
               const auto [nx, ny, m] = Samples[i];
               if ((m <= 0) or (m < Threshold * LowThreshold)) continue;
               if ((m <= neighbour(x - nx, y - ny)) or (m < neighbour(x + nx, y + ny))) continue;
               Crests[i] = m >= Threshold ? 2 : 1;
            }
         }
      }, Pool);

      // Collect strong seeds in row order after all workers have finished suppression.
      size_t end = 0;
      for (int i = 0; i < Width * Height; i++) {
         if (Crests[i] IS 2) Queue[end++] = i;
      }
      for (size_t head = 0; head < end; head++) {
         const int x = Queue[head] % Width, y = Queue[head] / Width;
         for (int sy = std::max(y - 1, 0); sy <= std::min(y + 1, Height - 1); sy++) {
            for (int sx = std::max(x - 1, 0); sx <= std::min(x + 1, Width - 1); sx++) {
               const int i = sy * Width + sx;
               if (Crests[i] != 1) continue;
               Crests[i] = 2;
               Queue[end++] = i;
            }
         }
      }
      for (auto &crest : Crests) crest = crest IS 2;
      return end > 0;
   }

   double reach(int X, int Y, float NX, float NY, double Limit) const {
      double distance = 0;
      float lowest = std::numeric_limits<float>::max();
      while (distance < Limit) {
         const double next = std::min(distance + 0.5, Limit);
         const float slope = magnitude(X + NX * next, Y + NY * next);
         if (slope > 1.5 * lowest + 0.01) break;
         lowest = std::min(lowest, slope);
         distance = next;
      }
      return distance;
   }

   // During deposition the sharp solution stays immutable. The RHS holds either a winning side sample or
   // the divergence at an unpinned texel. A later Dirichlet constraint supersedes any accumulated forcing.

   template<int Channels, class Allocator>
   bool deposit(diffusion::DiffusionSolverLevel<Channels, Allocator> &Fine, double Distance, bool BorderPin,
      std::span<float> Coverage) const
   {
      std::ranges::fill(Coverage, 0.0f);
      std::ranges::fill(Fine.rhs, 0.0f);
      bool seeded = false;
      for (int y = 0; y < Height; y++) {
         for (int x = 0; x < Width; x++) {
            const int i = y * Width + x;
            if (not Crests[i]) continue;
            const auto nx = Samples[i].X, ny = Samples[i].Y;
            float delta[Channels] = {};
            for (int side : { -1, 1 }) {
               const float dx = side * nx, dy = side * ny;
               const double distance = reach(x, y, dx, dy, Distance);
               const auto side_taps = taps(x + dx * distance, y + dy * distance);
               float colour[Channels];
               for (int c = 0; c < Channels; c++) {
                  colour[c] = side_taps.sample([&](int I) { return Fine.solution[I * Channels + c]; });
                  delta[c] += side * colour[c];
               }

               // Match Vector's 1.5 pixel lanes, pulling them in for narrow features. Deposit on the
               // nearest texel with bilinear coverage. Equal weights retain the first row-major sample.
               const float offset = float(std::clamp(distance, 1.0, 1.5));
               const float ax = offset * dx, ay = offset * dy;
               const int sx = int(std::round(ax)), sy = int(std::round(ay));
               const float weight = (1 - std::abs(ax - sx)) * (1 - std::abs(ay - sy));
               const int j = std::clamp(y + sy, 0, Height - 1) * Width + std::clamp(x + sx, 0, Width - 1);
               if (weight > Coverage[j]) {
                  Coverage[j] = weight;
                  Fine.mask[j] = 255;
                  std::copy_n(colour, Channels, Fine.rhs.data() + j * Channels);
                  seeded = true;
               }
            }

            // Scatter the central difference of (C_plus - C_minus) * n, as in GradientDiffusion.
            auto add = [&](int J, float Weight) {
               if (Fine.mask[J]) return;
               for (int c = 0; c < Channels; c++) Fine.rhs[J * Channels + c] += Weight * delta[c];
            };
            if (x) add(i - 1, 0.5f * nx);
            if (x + 1 < Width) add(i + 1, -0.5f * nx);
            if (y) add(i - Width, 0.5f * ny);
            if (y + 1 < Height) add(i + Width, -0.5f * ny);
         }
      }

      double total[Channels] = {};
      for (int y = 0; y < Height; y++) {
         for (int x = 0; x < Width; x++) {
            const int i = y * Width + x;
            if (Fine.mask[i]) {
               std::copy_n(Fine.rhs.data() + i * Channels, Channels, Fine.solution.data() + i * Channels);
            }
            else if (BorderPin and (not x or not y or (x IS Width - 1) or (y IS Height - 1))) {
               Fine.mask[i] = 255;
               seeded = true;
            }
            if (Fine.mask[i]) std::fill_n(Fine.rhs.data() + i * Channels, Channels, 0.0f);
            else if (not seeded) {
               for (int c = 0; c < Channels; c++) total[c] += Fine.solution[i * Channels + c];
            }
         }
      }
      if (not seeded) {
         for (int i = 0; i < Width * Height; i++) {
            for (int c = 0; c < Channels; c++) Fine.solution[i * Channels + c] = float(total[c] / (Width * Height));
         }
      }
      return seeded;
   }
};

//********************************************************************************************************************
// The sharp solution occupies the start of the slab. In the remaining space, solve a scalar field if
// necessary, then keep only its first plane and stream between two Gaussian levels.

struct blur_field {
   filter_param_sampler Sampler;
   int OriginX, OriginY;
   bool FromEdges;

   bool active() const { return Sampler.Bound or (Sampler.Constant > 0); }

   template<int Channels>
   size_t bytes(int Width, int Height, BS::thread_pool<> *Pool) const {
      const size_t count = size_t(Width) * Height;
      const size_t radius = FromEdges ? workspace_bytes<1>(Width, Height, false) : 0;
      const size_t planes = Channels + (Sampler.Bound ? 1 : 0);
      const size_t floats = planes * count + diffusion::ring_floats<Channels>(Width, Pool);
      return Channels * count * sizeof(float) + std::max(radius, floats * sizeof(float));
   }

   template<int Channels, class Write>
   bool apply(int Width, int Height, std::span<float> Sharp, std::span<float> Temp, std::span<const uint8_t> Crests,
      const Write &Output, BS::thread_pool<> *Pool) const
   {
      const size_t count = size_t(Width) * Height;
      const double cap = std::max(Width, Height);
      std::pmr::monotonic_buffer_resource workspace(Temp.data(), Temp.size_bytes(), std::pmr::null_memory_resource());
      level<1>::floats sigma(&workspace);
      std::optional<float> uniform_blur;
      auto radius = [&](int X, int Y) {
         return std::clamp(Sampler.sample_pixel(OriginX + X, OriginY + Y), 0.0, cap);
      };

      if (FromEdges and not Crests.empty()) {
         std::vector<level<1>> pyramid;
         auto &fine = pyramid.emplace_back(&workspace);
         if (not fine.resize(Width, Height, false, MAX_AXIS)) return false;
         diffusion::diffusion_parallel_rows(Height, Width, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               for (int x = 0; x < Width; x++) {
                  const int i = y * Width + x;
                  if (not Crests[i]) continue;
                  const double value = radius(x, y);
                  diffusion::add_constraint(fine, i, 1, value, value, 0, cap);
               }
            }
         }, Pool);
         float uniform = 0;
         const bool positive = diffusion::fix_constraints(fine, &uniform);
         if (not positive or (uniform > 0)) uniform_blur = uniform;
         else {
            if (diffusion::diffusion_solve_multigrid(pyramid, Pool) < 0) return false;
            sigma = std::move(pyramid.front().solution);
            for (auto &v : sigma) v = std::clamp(v, 0.0f, 1.0f);
         }
      }
      else if (not Sampler.Bound) uniform_blur = float(std::clamp(Sampler.Constant, 0.0, cap) / cap);
      else {
         sigma.resize(count);
         diffusion::diffusion_parallel_rows(Height, Width, [&](int Start, int End) {
            for (int y = Start; y < End; y++) {
               for (int x = 0; x < Width; x++) sigma[y * Width + x] = float(radius(x, y) / cap);
            }
         }, Pool);
      }

      const diffusion::Grid grid { Width, Height, 0, 0, 1, 1, cap };
      diffusion::GaussianPlane<Channels, std::span<float>> lower { Width, Height, 1, 1, Sharp };
      const auto next = Temp.subspan(sigma.size(), Channels * count);
      return diffusion::reblur(lower, sigma, grid, Output, Pool, MAX_AXIS, next,
         Temp.subspan(sigma.size() + next.size()), uniform_blur) >= 0;
   }
};

} // namespace filter_diffusion

// Shared scalar and premultiplied colour Poisson solver.

#pragma once

#include <kotuku/config.h>
#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>
#include <bs_thread_pool.h>
#include "diffusion_grid.h"

namespace diffusion {

inline constexpr int    DIFFUSION_PRE_SMOOTH          = 2;     // Red-black Gauss-Seidel pre-sweeps per W-cycle
inline constexpr int    DIFFUSION_POST_SMOOTH         = 2;     // Red-black Gauss-Seidel post-sweeps per W-cycle
inline constexpr int    DIFFUSION_COARSE_SMOOTH       = 32;    // Coarsest level (up to 4x4) smoothing sweeps
inline constexpr float  DIFFUSION_PROLONG_OVERRELAX   = 1.5f;  // Braess over-relaxation for piecewise-constant P
inline constexpr int    DIFFUSION_MAX_CYCLES          = 24;    // Deterministic W-cycle cap after FMG initialisation
inline constexpr float  DIFFUSION_CONVERGE_UPDATE     = 1.0e-5f; // Max coarse correction threshold (< 1 LSB of rgba16)
inline constexpr float  DIFFUSION_CONVERGE_RESIDUAL   = 5.0e-5f; // Max fine-level residual threshold
inline constexpr float  DIFFUSION_MIN_DIAGONAL        = 1.0e-12f;

struct DiffusionTolerance {
   float update = DIFFUSION_CONVERGE_UPDATE;
   float residual = DIFFUSION_CONVERGE_RESIDUAL;
   float early_update = 0; // Optional wider window for checking the strict residual.

   static constexpr DiffusionTolerance image() { return { 1.0e-4f, 2.5e-4f, 3.0e-4f }; }
};

// Weak screening leaves a nearly constant error that relaxation alone cannot remove on a small grid.
// A single aggregate solves that mode directly. Keep the original coarsest grid for uniform Laplace solves.
inline constexpr int diffusion_coarse_extent(bool Weighted) { return Weighted ? 1 : 4; }

// Count float planes, aligned masks and row maxima in the bounded filter workspace.

template <int Channels>
inline size_t diffusion_level_bytes(int Width, int Height, bool Weighted)
{
   const size_t count = size_t(Width) * Height;
   return sizeof(float) * (count * (2 * Channels + (Weighted ? 4 : 0)) + Height) + ((count + 3) & ~size_t(3));
}

template <int Channels>
inline size_t diffusion_coarse_bytes(int Width, int Height, bool Weighted)
{
   size_t bytes = 0;
   const int extent = diffusion_coarse_extent(Weighted);
   while ((Width > extent) or (Height > extent)) {
      Width = (Width + 1) / 2;
      Height = (Height + 1) / 2;
      bytes += diffusion_level_bytes<Channels>(Width, Height, true);
   }
   return bytes;
}

inline bool diffusion_checked_texels(int Width, int Height, size_t &OutTexels,
   int MaxAxis = DIFFUSION_MAX_AXIS) noexcept
{
   if ((Width <= 0) or (Height <= 0) or (Width > MaxAxis) or (Height > MaxAxis)) {
      OutTexels = 0;
      return false;
   }
   const size_t w = size_t(Width);
   const size_t h = size_t(Height);
   // The Gaussian passes index up to four channels per texel with signed int offsets.
   if ((w > std::numeric_limits<size_t>::max() / (4 * sizeof(float)) / h) or
       (w > std::numeric_limits<int>::max() / 4 / h)) {
      OutTexels = 0;
      return false;
   }
   OutTexels = w * h;
   return true;
}

template <typename Func>
inline void diffusion_parallel_rows(int Height, int Width, const Func &Body, BS::thread_pool<> *Pool = nullptr)
{
   if (Pool and parallel_grid(Width, Height) and (BS::this_thread::get_pool() != Pool)) {
      Pool->submit_blocks(0, Height, Body).wait();
   }
   else Body(0, Height);
}

// Level 0 can use the uniform stencil without allocating weights, or a weighted graph Laplacian with screening.
// Coarse levels always store the Galerkin operator for the homogeneous-Dirichlet error equation.

template <int Channels, class Allocator = std::allocator<float>>
struct DiffusionSolverLevel {
   using floats = std::vector<float, Allocator>;
   using bytes = std::vector<uint8_t, typename std::allocator_traits<Allocator>::template rebind_alloc<uint8_t>>;

   int width = 0, height = 0;
   int stride = 0, offset = 0; // A domain can use a rectangular window into the original fine planes.
   bool has_weights = false;
   bool is_coarse = false;
   floats solution;    // Current solution (level 0) or error correction (coarse levels)
   floats rhs;         // Right-hand side: div(grad) on level 0, restricted residual on coarse levels
   bytes mask;         // 255 = strictly fixed Dirichlet texel, 0 = unconstrained
   floats wx;          // Face weight between (x, y) and (x + 1, y)
   floats wy;          // Face weight between (x, y) and (x, y + 1)
   floats wdir;        // Screening at level 0, plus eliminated Dirichlet faces on coarse levels
   floats inv_diag;    // Reciprocal diagonal for weighted relaxation, zero for isolated texels
   floats row_max;     // Scratch for the update and residual convergence checks
   DiffusionSolverLevel *parent = nullptr; // Source of the fine planes for a concurrent domain window

   static_assert((Channels IS 1) or (Channels IS 4));

   // Filters supply a bounded scratch allocator. Vector paint servers use the default owning buffers.
   explicit DiffusionSolverLevel(const Allocator &Storage = {}) :
      solution(Storage), rhs(Storage), mask(Storage), wx(Storage), wy(Storage), wdir(Storage),
      inv_diag(Storage), row_max(Storage) { }

   // Concurrent windows borrow the original planes, with private convergence scratch and coarse levels.
   auto & planes() { return parent ? *parent : *this; }
   const auto & planes() const { return parent ? *parent : *this; }

   size_t row(int Y) const { return size_t(offset) + size_t(Y) * stride; }

   // A monotonic allocator cannot reclaim smaller allocations between domains. Reserve once per coarse
   // level, then initialise only the active part of each plane when rebuilding the hierarchy.
   void reserve_weighted(int Width, int Height) {
      const size_t count = size_t(Width) * Height;
      solution.reserve(count * Channels);
      rhs.reserve(count * Channels);
      mask.reserve(count);
      row_max.reserve(Height);
      wx.reserve(count);
      wy.reserve(count);
      wdir.reserve(count);
      inv_diag.reserve(count);
   }

   bool resize(int Width, int Height, bool Weighted = false, int MaxAxis = DIFFUSION_MAX_AXIS) {
      size_t texels = 0;
      if (not diffusion_checked_texels(Width, Height, texels, MaxAxis)) return false;
      if (texels > (std::numeric_limits<size_t>::max() / size_t(Channels))) return false;

      width       = Width;
      height      = Height;
      stride      = Width;
      offset      = 0;
      has_weights = Weighted;
      is_coarse   = false;
      const size_t values = texels * size_t(Channels);
      solution.assign(values, 0.0f);
      rhs.assign(values, 0.0f);
      mask.assign(texels, 0);
      row_max.resize(height);
      inv_diag.clear();
      if (has_weights) {
         wx.assign(texels, 0.0f);
         wy.assign(texels, 0.0f);
         wdir.assign(texels, 0.0f);
      }
      else {
         wx.clear();
         wy.clear();
         wdir.clear();
      }
      return true;
   }
};

// The outer boundary has zero flux even if the caller initialises the entire face arrays to one.
// Fixed neighbours retain their values on level 0. Coarse operators have already eliminated their faces.

struct WeightedStencil {
   float left, right, top, bottom, diagonal;

   template <int Channels, class Allocator>
   WeightedStencil(const DiffusionSolverLevel<Channels, Allocator> &Level,
      const DiffusionSolverLevel<Channels, Allocator> &Data, int X, int Y, size_t Index, bool Interior = false)
   {
      left     = (Interior or (X > 0)) ? Data.wx[Index - 1] : 0.0f;
      right    = (Interior or (X + 1 < Level.width)) ? Data.wx[Index] : 0.0f;
      top      = (Interior or (Y > 0)) ? Data.wy[Index - Level.stride] : 0.0f;
      bottom   = (Interior or (Y + 1 < Level.height)) ? Data.wy[Index] : 0.0f;
      diagonal = left + right + top + bottom + Data.wdir[Index];
   }

   // Compute small residuals as face differences so screening survives even when it is tiny beside a face.
   float laplacian(const float *Solution, size_t Left, size_t Right, size_t Top, size_t Bottom,
      float Centre, float Screening) const
   {
      return left * (Solution[Left] - Centre) + right * (Solution[Right] - Centre) +
         top * (Solution[Top] - Centre) + bottom * (Solution[Bottom] - Centre) - Screening * Centre;
   }

   float neighbours(const float *Solution, size_t Left, size_t Right, size_t Top, size_t Bottom) const {
      return (left * Solution[Left]) + (right * Solution[Right]) +
         (top * Solution[Top]) + (bottom * Solution[Bottom]);
   }
};

// The face weights and screening are constant throughout a solve. Domain windows share these reciprocals
// because the one-texel halo includes every face incident on an active texel.

template <int Channels, class Allocator>
inline void diffusion_prepare_diagonal(DiffusionSolverLevel<Channels, Allocator> &Level, BS::thread_pool<> *Pool)
{
   Level.inv_diag.resize(Level.mask.size());
   diffusion_parallel_rows(Level.height, Level.width, [&](int Start, int End) {
      for (int y = Start; y < End; y++) {
         const size_t row = Level.row(y);
         for (int x = 0; x < Level.width; x++) {
            const size_t i = row + x;
            const WeightedStencil stencil(Level, Level, x, y, i);
            Level.inv_diag[i] = stencil.diagonal > DIFFUSION_MIN_DIAGONAL ? 1.0f / stencil.diagonal : 0.0f;
         }
      }
   }, Pool);
}

// Exact Galerkin coarsening (A_H = P^T A_h P) with a constant correction per active 2x2 block. On weighted
// grids a block spanning disconnected regions must receive no shared correction, even on deeper levels.
// The smoother still updates its children independently on the fine grid.

template <int Channels, class Allocator>
inline bool diffusion_coarsen_galerkin(const DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse, bool PreserveBarriers = true,
   BS::thread_pool<> *Pool = nullptr)
{
   const int fw = Fine.width;
   const int fh = Fine.height;
   const int cw = (fw + 1) / 2;
   const int ch = (fh + 1) / 2;
   if (not Coarse.resize(cw, ch, true, std::max(fw, fh))) return false;
   Coarse.is_coarse = true;

   const auto &data = Fine.planes();
   const uint8_t *fmask = data.mask.data();
   const bool weighted = Fine.has_weights;
   const bool check_links = weighted and PreserveBarriers;

   // Pass 1: eliminate fixed neighbours once and sum the children's screening and boundary weights.
   diffusion_parallel_rows(ch, cw, [&](int Start, int End) {
      for (int cy = Start; cy < End; cy++) {
         for (int cx = 0; cx < cw; cx++) {
            int children = 0, links = 0;
            float dir_sum = 0.0f;

            for (int dy = 0; dy < 2; dy++) {
               const int fy = (cy * 2) + dy;
               if (fy >= fh) continue;
               const size_t row = Fine.row(fy);

               for (int dx = 0; dx < 2; dx++) {
                  const int fx = (cx * 2) + dx;
                  if (fx >= fw) continue;
                  const size_t i = row + size_t(fx);
                  if (fmask[i] IS 255) continue;
                  children++;
                  if (weighted) dir_sum += data.wdir[i];

                  if (not Fine.is_coarse) {
                     if ((fx > 0) and (fmask[i - 1] IS 255)) dir_sum += weighted ? data.wx[i - 1] : 1.0f;
                     if ((fx + 1 < fw) and (fmask[i + 1] IS 255)) dir_sum += weighted ? data.wx[i] : 1.0f;
                     if ((fy > 0) and (fmask[i - Fine.stride] IS 255)) {
                        dir_sum += weighted ? data.wy[i - Fine.stride] : 1.0f;
                     }
                     if ((fy + 1 < fh) and (fmask[i + Fine.stride] IS 255)) dir_sum += weighted ? data.wy[i] : 1.0f;
                  }
                  if (check_links) {
                     if (dx and (fmask[i - 1] != 255) and (data.wx[i - 1] > 0)) links++;
                     if (dy and (fmask[i - Fine.stride] != 255) and (data.wy[i - Fine.stride] > 0)) links++;
                  }
               }
            }

            // A 2x2 four-neighbour graph can only contain a cycle if all four children are connected.
            const size_t cidx = size_t(cy) * cw + cx;
            if (not children or (check_links and (links < children - 1))) Coarse.mask[cidx] = 255;
            else Coarse.wdir[cidx] = dir_sum;
         }
      }
   }, Pool);

   // Sum the two fine edges crossing a coarse face. The last block can have only one child on this axis.
   auto face = [&](int X, int Y, bool Horizontal) {
      const size_t step = Horizontal ? 1 : Fine.stride;
      const size_t across = Horizontal ? Fine.stride : 1;
      const auto &weights = Horizontal ? data.wx : data.wy;
      const int count = Horizontal ? std::min(2, fh - Y) : std::min(2, fw - X);
      size_t i = Fine.row(Y) + X;
      float sum = 0.0f;
      for (int j = 0; j < count; j++, i += across) {
         if ((fmask[i] != 255) and (fmask[i + step] != 255)) sum += weighted ? weights[i] : 1.0f;
      }
      return sum;
   };

   // Pass 2: each cell owns its outgoing faces and its entire diagonal. Accumulate eliminated neighbours
   // in the original top, left, right, bottom order so the result is independent of row scheduling.
   diffusion_parallel_rows(ch, cw, [&](int Start, int End) {
      for (int cy = Start; cy < End; cy++) {
         for (int cx = 0; cx < cw; cx++) {
            const size_t i = size_t(cy) * cw + cx;
            if (Coarse.mask[i] IS 255) continue;
            const int x = 2 * cx, y = 2 * cy;
            float dir = Coarse.wdir[i];
            if (cy and (Coarse.mask[i - cw] IS 255)) dir += face(x, y - 1, false);
            if (cx and (Coarse.mask[i - 1] IS 255)) dir += face(x - 1, y, true);
            if (cx + 1 < cw) {
               const float weight = face(x + 1, y, true);
               if (Coarse.mask[i + 1] IS 255) dir += weight;
               else Coarse.wx[i] = weight;
            }
            if (cy + 1 < ch) {
               const float weight = face(x, y + 1, false);
               if (Coarse.mask[i + cw] IS 255) dir += weight;
               else Coarse.wy[i] = weight;
            }
            Coarse.wdir[i] = dir;
         }
      }
   }, Pool);

   return true;
}

// Specialise the inner loop for full stencils. The last one or two columns of a restricted row may
// include a boundary, as can every column of the first and last rows.

template <int Step, class Func>
inline void diffusion_stencil_row(int Start, int Width, int InteriorEnd, const Func &Body)
{
   int x = Start;
   if (not x) {
      Body(x, std::false_type {});
      x += Step;
   }
   for (; x < InteriorEnd; x += Step) Body(x, std::true_type {});
   for (; x < Width; x += Step) Body(x, std::false_type {});
}

// In-place red-black Gauss-Seidel. Each half-sweep updates independent texels, so row-parallel
// execution is bit-for-bit deterministic. Missing faces at the outer boundary have zero flux.

template <int Channels, class Allocator>
inline void diffusion_smooth_rbgs(DiffusionSolverLevel<Channels, Allocator> &Level, int Iterations,
   BS::thread_pool<> *Pool = nullptr)
{
   auto &data = Level.planes();
   const int width = Level.width, height = Level.height;
   if ((width IS 1) and (height IS 1)) {
      const int i = Level.offset;
      if (Level.has_weights and (data.mask[i] != 255) and (data.wdir[i] > DIFFUSION_MIN_DIAGONAL)) {
         for (int c = 0; c < Channels; c++) {
            data.solution[i * Channels + c] = -data.rhs[i * Channels + c] / data.wdir[i];
         }
      }
      return;
   }

   if (Level.has_weights and data.inv_diag.empty()) diffusion_prepare_diagonal(data, Pool);
   if constexpr (Channels IS 1) {
      if (not Level.has_weights and (size_t(width) * height < DIFFUSION_SCALAR_SWEEP_MIN_TEXELS)) Pool = nullptr;
   }
   float *sol = data.solution.data();
   const float *rhs = data.rhs.data();
   const uint8_t *mask = data.mask.data();
   const size_t pitch = size_t(Level.stride) * Channels;

   auto smooth = [&](auto Weighted) {
      for (int iter = 0; iter < Iterations; iter++) {
         for (int parity = 0; parity < 2; parity++) {
            diffusion_parallel_rows(height, width, [&](int Start, int End) {
               for (int y = Start; y < End; y++) {
                  const size_t row = Level.row(y);
                  const int end = (y and (y + 1 < height)) ? width - 1 : 0;
                  diffusion_stencil_row<2>((y + parity) & 1, width, end, [&](int X, auto Interior) {
                     const size_t i = row + X;
                     if (mask[i] IS 255) return;
                     const size_t out = i * Channels;
                     if constexpr (Weighted) {
                        const float inv = data.inv_diag[i];
                        if (not inv) return;
                        const WeightedStencil stencil(Level, data, X, y, i, Interior);
                        const size_t left = (Interior or X) ? out - Channels : out;
                        const size_t right = (Interior or (X + 1 < width)) ? out + Channels : out;
                        const size_t top = (Interior or y) ? out - pitch : out;
                        const size_t bottom = (Interior or (y + 1 < height)) ? out + pitch : out;
                        for (int c = 0; c < Channels; c++) {
                           const float sum = stencil.neighbours(sol + c, left, right, top, bottom);
                           sol[out + c] = (sum - rhs[out + c]) * inv;
                        }
                     }
                     else if constexpr (Interior) {
                        for (int c = 0; c < Channels; c++) {
                           const size_t k = out + c;
                           sol[k] = (sol[k - Channels] + sol[k + Channels] +
                              sol[k - pitch] + sol[k + pitch] - rhs[k]) * 0.25f;
                        }
                     }
                     else {
                        const int count = (X > 0) + (X + 1 < width) + (y > 0) + (y + 1 < height);
                        const float inv = 1.0f / count;
                        for (int c = 0; c < Channels; c++) {
                           const size_t k = out + c;
                           float sum = -rhs[k];
                           if (X) sum += sol[k - Channels];
                           if (X + 1 < width) sum += sol[k + Channels];
                           if (y) sum += sol[k - pitch];
                           if (y + 1 < height) sum += sol[k + pitch];
                           sol[k] = sum * inv;
                        }
                     }
                  });
               }
            }, Pool);
         }
      }
   };
   if (Level.has_weights) smooth(std::true_type {});
   else smooth(std::false_type {});
}

// Use face differences at every weighted level. Adding weak screening to a large diagonal before
// subtracting the neighbour sum loses the constant mode of the error on coarse grids.

template <bool Weighted, bool Interior, int Channels, class Allocator>
inline std::array<float, Channels> diffusion_residual(const DiffusionSolverLevel<Channels, Allocator> &Level,
   const DiffusionSolverLevel<Channels, Allocator> &Data, int X, int Y, size_t Index)
{
   const float *sol = Data.solution.data();
   const size_t out = Index * Channels;
   const size_t pitch = size_t(Level.stride) * Channels;
   std::array<float, Channels> result;
   if constexpr (Weighted) {
      const WeightedStencil stencil(Level, Data, X, Y, Index, Interior);
      const size_t left = (Interior or X) ? out - Channels : out;
      const size_t right = (Interior or (X + 1 < Level.width)) ? out + Channels : out;
      const size_t top = (Interior or Y) ? out - pitch : out;
      const size_t bottom = (Interior or (Y + 1 < Level.height)) ? out + pitch : out;
      for (int c = 0; c < Channels; c++) {
         const float centre = sol[out + c];
         const float lap = stencil.laplacian(sol + c, left, right, top, bottom, centre, Data.wdir[Index]);
         result[c] = Data.rhs[out + c] - lap;
      }
   }
   else if constexpr (Interior) {
      for (int c = 0; c < Channels; c++) {
         const size_t k = out + c;
         const float sum = sol[k - Channels] + sol[k + Channels] + sol[k - pitch] + sol[k + pitch];
         result[c] = Data.rhs[k] - (sum - 4.0f * sol[k]);
      }
   }
   else {
      const int count = (X > 0) + (X + 1 < Level.width) + (Y > 0) + (Y + 1 < Level.height);
      for (int c = 0; c < Channels; c++) {
         const size_t k = out + c;
         float sum = 0;
         if (X) sum += sol[k - Channels];
         if (X + 1 < Level.width) sum += sol[k + Channels];
         if (Y) sum += sol[k - pitch];
         if (Y + 1 < Level.height) sum += sol[k + pitch];
         result[c] = Data.rhs[k] - (sum - count * sol[k]);
      }
   }
   return result;
}

// Restrict the residual via R = P^T, summing each active 2x2 block in row order.

template <int Channels, class Allocator>
inline void diffusion_restrict_residual(const DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse, BS::thread_pool<> *Pool = nullptr)
{
   const auto &data = Fine.planes();
   auto restrict_rows = [&](auto Weighted) {
      diffusion_parallel_rows(Coarse.height, Coarse.width, [&](int Start, int End) {
         for (int cy = Start; cy < End; cy++) {
            const int end = (cy and (cy * 2 + 2 < Fine.height)) ? (Fine.width - 1) / 2 : 0;
            diffusion_stencil_row<1>(0, Coarse.width, end, [&](int CX, auto Interior) {
               const size_t i = size_t(cy) * Coarse.width + CX;
               float sum[Channels] = {};
               if (Coarse.mask[i] != 255) {
                  for (int dy = 0; dy < 2; dy++) {
                     const int y = cy * 2 + dy;
                     if (not Interior and (y >= Fine.height)) break;
                     const size_t row = Fine.row(y);
                     for (int dx = 0; dx < 2; dx++) {
                        const int x = CX * 2 + dx;
                        if (not Interior and (x >= Fine.width)) break;
                        if (data.mask[row + x] IS 255) continue;
                        const auto r = diffusion_residual<Weighted, Interior>(Fine, data, x, y, row + x);
                        for (int c = 0; c < Channels; c++) sum[c] += r[c];
                     }
                  }
               }
               std::copy_n(sum, Channels, Coarse.rhs.data() + i * Channels);
            });
         }
      }, Pool);
   };
   if (Fine.has_weights) restrict_rows(std::true_type {});
   else restrict_rows(std::false_type {});
}

// Restrict a level's RHS directly to the next coarser level via R = P^T (used during FMG initialisation where
// coarse solutions are still zero, so residual == rhs).

template <int Channels, class Allocator>
inline void diffusion_restrict_rhs(const DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse)
{
   const auto &data = Fine.planes();
   for (int cy = 0; cy < Coarse.height; cy++) {
      for (int cx = 0; cx < Coarse.width; cx++) {
         const size_t cidx = (size_t(cy) * size_t(Coarse.width)) + size_t(cx);
         const size_t cout = cidx * Channels;
         if (Coarse.mask[cidx] IS 255) {
            for (int c = 0; c < Channels; c++) Coarse.rhs[cout + c] = 0.0f;
            continue;
         }

         float sum[Channels] = { };
         for (int dy = 0; dy < 2; dy++) {
            const int fy = (cy * 2) + dy;
            if (fy >= Fine.height) continue;
            for (int dx = 0; dx < 2; dx++) {
               const int fx = (cx * 2) + dx;
               if (fx >= Fine.width) continue;
               const size_t fidx = Fine.row(fy) + size_t(fx);
               if (data.mask[fidx] IS 255) continue;
               for (int c = 0; c < Channels; c++) sum[c] += data.rhs[fidx * Channels + c];
            }
         }

         for (int c = 0; c < Channels; c++) Coarse.rhs[cout + c] = sum[c];
      }
   }
}

// Piecewise-constant prolongation P (exact transpose of R = P^T). FMG initialises coarse error levels by
// assignment. Only the outer W-cycle needs the L-infinity norm of the correction added to the solution.

enum class DiffusionProlongation { ASSIGN, ADD, ADD_AND_MEASURE };

template <DiffusionProlongation Mode, int Channels, class Allocator>
inline float diffusion_prolongate(const DiffusionSolverLevel<Channels, Allocator> &Coarse,
   DiffusionSolverLevel<Channels, Allocator> &Fine, BS::thread_pool<> *Pool = nullptr, float Scale = 1.0f)
{
   constexpr bool measure = Mode IS DiffusionProlongation::ADD_AND_MEASURE;
   const int cw = Coarse.width;
   const int fw = Fine.width;
   const int fh = Fine.height;
   const float *csol    = Coarse.solution.data();
   auto &data = Fine.planes();
   float *fsol          = data.solution.data();
   const uint8_t *fmask = data.mask.data();

   diffusion_parallel_rows(fh, fw, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const size_t crow = size_t(y >> 1) * size_t(cw);
         const size_t frow = Fine.row(y);
         float local_max = 0.0f;

         for (int x = 0; x < fw; x++) {
            const size_t idx = frow + size_t(x);
            const size_t out = idx * Channels;
            if (fmask[idx] IS 255) {
               if constexpr (Mode IS DiffusionProlongation::ASSIGN) {
                  for (int c = 0; c < Channels; c++) fsol[out + c] = 0.0f;
               }
               continue;
            }

            const size_t cin = (crow + size_t(x >> 1)) * Channels;
            for (int c = 0; c < Channels; c++) {
               const float delta = csol[cin + c] * Scale;
               if constexpr (Mode IS DiffusionProlongation::ASSIGN) {
                  fsol[out + c] = delta;
               }
               else {
                  fsol[out + c] += delta;
                  if constexpr (measure) local_max = std::max(local_max, std::abs(delta));
               }
            }
         }
         if constexpr (measure) Fine.row_max[size_t(y)] = local_max;
      }
   }, Pool);

   if constexpr (measure) return *std::max_element(Fine.row_max.begin(), Fine.row_max.begin() + fh);
   return 0.0f;
}

// Compute the L-infinity residual norm on unconstrained texels of the finest level.  Deterministic across thread
// counts because std::max is associative and commutative.

template <int Channels, class Allocator>
inline float diffusion_max_residual(DiffusionSolverLevel<Channels, Allocator> &Level, BS::thread_pool<> *Pool = nullptr)
{
   const auto &data = Level.planes();
   auto measure = [&](auto Weighted) {
      diffusion_parallel_rows(Level.height, Level.width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            const size_t row = Level.row(y);
            const int end = (y and (y + 1 < Level.height)) ? Level.width - 1 : 0;
            float maximum = 0;
            diffusion_stencil_row<1>(0, Level.width, end, [&](int X, auto Interior) {
               if (data.mask[row + X] IS 255) return;
               const auto r = diffusion_residual<Weighted, Interior>(Level, data, X, y, row + X);
               for (float value : r) maximum = std::max(maximum, std::abs(value));
            });
            Level.row_max[y] = maximum;
         }
      }, Pool);
   };
   if (Level.has_weights) measure(std::true_type {});
   else measure(std::false_type {});
   return *std::max_element(Level.row_max.begin(), Level.row_max.begin() + Level.height);
}

// Galerkin W-cycle with Braess over-relaxation (1.5x) on piecewise-constant prolongation, achieving mesh-independent
// convergence in 5-10 cycles even on 2048x2048 grids with thin barriers aligned to coarse block boundaries.

template <int Channels, class Allocator>
inline float diffusion_wcycle(size_t LevelIdx, std::span<DiffusionSolverLevel<Channels, Allocator>> Pyramid,
   BS::thread_pool<> *Pool = nullptr)
{
   auto &lvl = Pyramid[LevelIdx];
   if (LevelIdx + 1 >= Pyramid.size()) {
      diffusion_smooth_rbgs(lvl, DIFFUSION_COARSE_SMOOTH, Pool);
      return 0.0f;
   }

   auto &coarse = Pyramid[LevelIdx + 1];
   diffusion_smooth_rbgs(lvl, DIFFUSION_PRE_SMOOTH, Pool);

   diffusion_restrict_residual(lvl, coarse, Pool);
   std::fill(coarse.solution.begin(), coarse.solution.end(), 0.0f);

   diffusion_wcycle(LevelIdx + 1, Pyramid, Pool);
   diffusion_wcycle(LevelIdx + 1, Pyramid, Pool);

   const float max_update = (LevelIdx IS 0) ?
      diffusion_prolongate<DiffusionProlongation::ADD_AND_MEASURE>(coarse, lvl, Pool, DIFFUSION_PROLONG_OVERRELAX) :
      diffusion_prolongate<DiffusionProlongation::ADD>(coarse, lvl, Pool, DIFFUSION_PROLONG_OVERRELAX);
   diffusion_smooth_rbgs(lvl, DIFFUSION_POST_SMOOTH, Pool);
   return max_update;
}

// When screening is tiny, dividing a summed residual by it amplifies round-off. Solve the constant
// component separately. Interior faces cancel in the sum of the equations, leaving only screening
// and faces adjacent to fixed samples. A uniform shift leaves all interior differences unchanged.

template <int Channels, class Allocator>
inline void diffusion_balance_domain(DiffusionSolverLevel<Channels, Allocator> &Level)
{
   auto &data = Level.planes();
   double weight = 0, residual[Channels] = {};
   for (int y = 0; y < Level.height; y++) {
      for (int x = 0; x < Level.width; x++) {
         const size_t i = Level.row(y) + x;
         if (data.mask[i]) continue;
         const WeightedStencil stencil(Level, data, x, y, i);
         double diagonal = data.wdir[i];
         auto fixed = [&](size_t J, double Face) {
            if (not Face or not data.mask[J]) return;
            diagonal += Face;
            for (int c = 0; c < Channels; c++) residual[c] += Face * data.solution[J * Channels + c];
         };
         fixed(i - 1, stencil.left);
         fixed(i + 1, stencil.right);
         fixed(i - Level.stride, stencil.top);
         fixed(i + Level.stride, stencil.bottom);
         weight += diagonal;
         for (int c = 0; c < Channels; c++) {
            const size_t k = i * Channels + c;
            residual[c] -= data.rhs[k] + diagonal * data.solution[k];
         }
      }
   }
   if (not weight) return;
   for (auto &value : residual) value /= weight;
   for (int y = 0; y < Level.height; y++) {
      for (int x = 0; x < Level.width; x++) {
         const size_t i = Level.row(y) + x;
         if (data.mask[i]) continue;
         for (int c = 0; c < Channels; c++) data.solution[i * Channels + c] += residual[c];
      }
   }
}

// Full-multigrid (FMG) error initialisation followed by convergent Galerkin W-cycles.  Coarse levels solve only
// for the homogeneous-Dirichlet error equation so fine-level constraints are never overwritten or averaged.

template <int Channels, class Allocator>
inline int diffusion_solve_domain(std::vector<DiffusionSolverLevel<Channels, Allocator>> &Storage,
   BS::thread_pool<> *Pool, bool PreserveBarriers, DiffusionTolerance Tolerance = {})
{
   // Different domains can have different depths. Retain spare levels but exclude them from all cycles.
   const int extent = diffusion_coarse_extent(Storage.front().has_weights);
   size_t depth = 1;
   while ((Storage[depth - 1].width > extent) or (Storage[depth - 1].height > extent)) {
      if (depth IS Storage.size()) Storage.emplace_back(Storage.front().solution.get_allocator());
      if (not diffusion_coarsen_galerkin(Storage[depth - 1], Storage[depth], PreserveBarriers, Pool)) return -1;
      depth++;
   }
   const auto pyramid = std::span(Storage).first(depth);

   if (pyramid.size() IS 1) {
      // With only one pin a 4x4 grid can still be several percent off after 64 sweeps.
      for (int cycle = 0; cycle < DIFFUSION_MAX_CYCLES; cycle++) {
         diffusion_smooth_rbgs(pyramid[0], DIFFUSION_COARSE_SMOOTH, Pool);
         if (diffusion_max_residual(pyramid[0], Pool) <= 1.0e-6f) break;
      }
      return 0;
   }

   auto &fine = pyramid.front();
   auto &coarsest = pyramid.back();
   const bool balance = fine.has_weights and not PreserveBarriers and
      (coarsest.wdir[0] < std::numeric_limits<float>::epsilon() * fine.width * fine.height);
   if (balance) coarsest.mask[0] = 255;

   // Stage A: FMG initialisation of the global error field from the coarsest level up to level 0.
   diffusion_restrict_residual(pyramid[0], pyramid[1], Pool);
   for (size_t l = 1; l + 1 < pyramid.size(); l++) {
      diffusion_restrict_rhs(pyramid[l], pyramid[l + 1]);
   }

   std::fill(coarsest.solution.begin(), coarsest.solution.end(), 0.0f);
   diffusion_smooth_rbgs(coarsest, DIFFUSION_COARSE_SMOOTH, Pool);

   for (size_t l = pyramid.size() - 1; l > 1; l--) {
      diffusion_prolongate<DiffusionProlongation::ASSIGN>(pyramid[l], pyramid[l - 1], Pool);
      diffusion_wcycle(l - 1, pyramid, Pool);
   }

   diffusion_prolongate<DiffusionProlongation::ADD>(pyramid[1], pyramid[0], Pool);
   diffusion_smooth_rbgs(pyramid[0], DIFFUSION_POST_SMOOTH, Pool);

   // Strict solves require both bounds. For byte output also check the residual as the correction
   // approaches the target. A small residual alone cannot bound drift on weakly screened grids.
   int cycles = 0;
   while (cycles < DIFFUSION_MAX_CYCLES) {
      cycles++;
      const float max_update = diffusion_wcycle(0, pyramid, Pool);
      if ((max_update <= Tolerance.update) or (max_update <= Tolerance.early_update)) {
         const float limit = max_update <= Tolerance.update ? Tolerance.residual : DIFFUSION_CONVERGE_RESIDUAL;
         if (diffusion_max_residual(fine, Pool) <= limit) break;
      }
   }
   if (balance) diffusion_balance_domain(fine);
   return cycles;
}

// Keep each connected component's pixels together in the flood-fill queue. The last index in a component
// is complemented, so any number of components can share the queue without a separate table of labels.

struct DiffusionDomain {
   int left, top, right, bottom;
   std::span<const int> pixels;

   int width() const { return right - left; }
   int height() const { return bottom - top; }

   bool overlaps(const DiffusionDomain &Other) const {
      return (left < Other.right) and (right > Other.left) and (top < Other.bottom) and (bottom > Other.top);
   }
};

template <int Channels, class Allocator>
inline size_t diffusion_label_domains(DiffusionSolverLevel<Channels, Allocator> &Fine, std::span<int> Queue,
   int &Widest, int &Tallest)
{
   const int width = Fine.width, height = Fine.height;
   size_t end = 0;
   for (int y = 0; y < height; y++) {
      for (int x = 0; x < width; x++) {
         const int i = y * width + x;
         if (Fine.mask[i]) continue;
         const size_t start = end;
         int left = x, right = x, bottom = y;
         bool anchored = false;
         auto visit = [&](int Index) {
            if (Fine.mask[Index] IS 255) anchored = true;
            if (Fine.mask[Index]) return;
            Fine.mask[Index] = 1;
            Queue[end++] = Index;
         };

         visit(i);
         for (size_t j = start; j < end; j++) {
            const int k = Queue[j], sx = k % width, sy = k / width;
            left = std::min(left, sx);
            right = std::max(right, sx);
            bottom = std::max(bottom, sy);
            if (Fine.wdir[k] > 0) anchored = true;
            for (int c = 0; (c < Channels) and not anchored; c++) {
               if (Fine.rhs[k * Channels + c] != 0) anchored = true;
            }
            if (sx and (Fine.wx[k - 1] > 0)) visit(k - 1);
            if ((sx + 1 < width) and (Fine.wx[k] > 0)) visit(k + 1);
            if (sy and (Fine.wy[k - width] > 0)) visit(k - width);
            if ((sy + 1 < height) and (Fine.wy[k] > 0)) visit(k + width);
         }

         // Unanchored pockets retain their input. Each window includes a halo for fixed neighbours.
         if (not anchored) end = start;
         else if (end IS start + 1) {
            // An isolated texel has only fixed neighbours. Solve its scalar diagonal directly.
            const WeightedStencil stencil(Fine, Fine, x, y, i);
            if (stencil.diagonal > 0) {
               for (int c = 0; c < Channels; c++) {
                  const auto sol = Fine.solution.data() + c;
                  const float sum = stencil.neighbours(sol, (x ? i - 1 : i) * Channels,
                     (x + 1 < width ? i + 1 : i) * Channels, (y ? i - width : i) * Channels,
                     (y + 1 < height ? i + width : i) * Channels);
                  Fine.solution[i * Channels + c] = (sum - Fine.rhs[i * Channels + c]) / stencil.diagonal;
               }
            }
            end = start;
         }
         else {
            Queue[end - 1] = ~Queue[end - 1];
            Widest = std::max(Widest, std::min(width, right + 2) - std::max(0, left - 1));
            Tallest = std::max(Tallest, std::min(height, bottom + 2) - std::max(0, y - 1));
         }
      }
   }
   std::ranges::fill(Fine.mask, 255);
   return end;
}

// Expose only one component at a time in each window. Once a batch has finished its storage is reused,
// even if the next component is a different shape or requires a deeper hierarchy.

template <int Channels, class Allocator>
inline int diffusion_solve_domains(std::vector<DiffusionSolverLevel<Channels, Allocator>> &Pyramid,
   std::span<int> Queue, BS::thread_pool<> *Pool, DiffusionTolerance Tolerance)
{
   const int width = Pyramid.front().width, height = Pyramid.front().height;
   int widest = 0, tallest = 0;
   auto &mask = Pyramid.front().mask;
   typename DiffusionSolverLevel<Channels, Allocator>::bytes original(mask, mask.get_allocator());
   const size_t size = diffusion_label_domains(Pyramid.front(), Queue, widest, tallest);
   Queue = Queue.first(size);
   if (Queue.empty()) {
      Pyramid.front().mask = std::move(original);
      return 0;
   }

   // Reserve all planes before dispatch. The filter's monotonic allocator is shared and single-threaded.
   using Levels = std::vector<DiffusionSolverLevel<Channels, Allocator>>;
   constexpr int limit = 16;
   int workers = 1;
   if (Pool and parallel_grid(width, height) and not parallel_grid(widest, tallest) and
       (BS::this_thread::get_pool() != Pool)) {
      const size_t budget = diffusion_coarse_bytes<Channels>(width, height, true);
      const size_t per_worker = diffusion_coarse_bytes<Channels>(widest, tallest, true) + tallest * sizeof(float);
      const int available = std::max(1, int(budget / per_worker));
      workers = std::min({ limit, int(Pool->get_thread_count()), available });
   }

   std::vector<Levels> extra(workers - 1);
   auto levels = [&](int Worker) -> Levels & { return Worker ? extra[Worker - 1] : Pyramid; };
   for (int worker = 0; worker < workers; worker++) {
      auto &storage = levels(worker);
      const auto allocator = Pyramid.front().solution.get_allocator();
      if (worker) {
         auto &view = storage.emplace_back(allocator);
         view.parent = &Pyramid.front();
         view.has_weights = true;
         view.stride = width;
         view.row_max.resize(tallest);
      }
      int w = widest, h = tallest;
      for (size_t l = 1; (w > 1) or (h > 1); l++) {
         w = (w + 1) / 2;
         h = (h + 1) / 2;
         if (l IS storage.size()) storage.emplace_back(allocator);
         storage[l].reserve_weighted(w, h);
      }
   }

   int cycles = 0;
   std::array<DiffusionDomain, limit> pending;
   std::array<int, limit> batch, results;
   int remaining = 0;
   while (remaining or not Queue.empty()) {
      while ((remaining < limit) and not Queue.empty()) {
         size_t length = 0;
         const int top = Queue.front() / width;
         int left = width, right = 0, bottom = top;
         for (;;) {
            const int index = Queue[length++];
            const int i = index < 0 ? ~index : index;
            left = std::min(left, i % width);
            right = std::max(right, i % width);
            bottom = std::max(bottom, i / width);
            if (index < 0) break;
         }
         Queue[length - 1] = ~Queue[length - 1];
         pending[remaining++] = { std::max(0, left - 1), std::max(0, top - 1),
            std::min(width, right + 2), std::min(height, bottom + 2), Queue.first(length) };
         Queue = Queue.subspan(length);
      }

      // Windows with overlapping halos must run separately. Select disjoint windows in queue order.
      int count = 0;
      for (int i = 0; (i < remaining) and (count < workers); i++) {
         bool overlap = false;
         for (int j = 0; j < count; j++) {
            if (pending[i].overlaps(pending[batch[j]])) overlap = true;
         }
         if (not overlap) batch[count++] = i;
      }
      auto solve = [&](int Worker) {
         const auto &box = pending[batch[Worker]];
         auto &storage = levels(Worker);
         auto &level = storage.front();
         level.width = box.width();
         level.height = box.height();
         level.offset = box.top * width + box.left;
         auto &active = level.planes().mask;
         for (int i : box.pixels) active[i] = 0;
         results[Worker] = diffusion_solve_domain(storage, count IS 1 ? Pool : nullptr, false, Tolerance);
         for (int i : box.pixels) active[i] = 255;
      };
      if (count IS 1) solve(0);
      else Pool->submit_loop(0, count, solve).wait();
      const auto [low, high] = std::minmax_element(results.begin(), results.begin() + count);
      if (*low < 0) {
         cycles = -1;
         break;
      }
      cycles = std::max(cycles, *high);
      for (int j = 0; j < count; j++) pending[batch[j]].pixels = {};
      const auto live = std::remove_if(pending.begin(), pending.begin() + remaining,
         [](const DiffusionDomain &Box) { return Box.pixels.empty(); });
      remaining = int(live - pending.begin());
   }
   Pyramid.resize(1);
   Pyramid.front().width = width;
   Pyramid.front().height = height;
   Pyramid.front().offset = 0;
   Pyramid.front().mask = std::move(original);
   return cycles;
}

template <int Channels, class Allocator>
inline int diffusion_solve_multigrid(std::vector<DiffusionSolverLevel<Channels, Allocator>> &Pyramid,
   BS::thread_pool<> *Pool = nullptr, std::span<int> Queue = {}, DiffusionTolerance Tolerance = {})
{
   if (Pyramid.empty() or Pyramid.front().mask.empty()) return -1;
   const auto &fine = Pyramid.front();
   if (std::ranges::find(fine.mask, 0) IS fine.mask.end()) return 0;
   if (not fine.has_weights) return diffusion_solve_domain(Pyramid, Pool, false, Tolerance);

   // On a conducting grid every free component touches a pin if any exist. Pins can still form walls,
   // so only combine connected children when constructing the coarse correction.
   const int width = fine.width, height = fine.height;
   bool sealed = false;
   for (int y = 0; (y < height) and not sealed; y++) {
      for (int x = 0; x < width; x++) {
         const int i = y * width + x;
         if (((x + 1 < width) and (fine.wx[i] <= DIFFUSION_MIN_DIAGONAL)) or
             ((y + 1 < height) and (fine.wy[i] <= DIFFUSION_MIN_DIAGONAL))) {
            sealed = true;
            break;
         }
      }
   }
   if (not sealed) {
      const bool pins = std::find(fine.mask.begin(), fine.mask.end(), 255) != fine.mask.end();
      if (not pins and std::ranges::none_of(fine.wdir, [](float W) { return W > 0; }) and
          std::ranges::none_of(fine.rhs, [](float V) { return V != 0; })) return 0;
      diffusion_prepare_diagonal(Pyramid.front(), Pool);
      return diffusion_solve_domain(Pyramid, Pool, pins, Tolerance);
   }

   std::vector<int> owned;
   if (Queue.empty()) {
      owned.resize(fine.mask.size());
      Queue = owned;
   }
   if (Queue.size() < fine.mask.size()) return -1;
   diffusion_prepare_diagonal(Pyramid.front(), Pool);
   return diffusion_solve_domains(Pyramid, Queue, Pool, Tolerance);
}

} // namespace diffusion

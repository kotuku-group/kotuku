// Shared scalar and premultiplied colour Poisson solver.

#pragma once

#include <kotuku/config.h>
#include <array>
#include <bit>
#include <cstdint>
#include <latch>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>
#include <bs_thread_pool.h>
#include "diffusion_grid.h"
#include "simd.h"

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
   const size_t rows = Weighted ? 0 : ((size_t(Height) + 3) & ~size_t(3));
   return rows + sizeof(float) * (count * (2 * Channels + (Weighted ? 4 : 0)) + Height) + ((count + 3) & ~size_t(3));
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

// Submit all blocks under one pool lock. Count only non-empty blocks, as a strip of band boundaries
// can be shorter than the worker count. The latch keeps the caller's captures alive through the last write.

template <typename Func>
inline void diffusion_dispatch(BS::thread_pool<> &Pool, int Start, int End, const Func &Body)
{
   const int blocks = std::min(End - Start, int(Pool.get_thread_count()));
   std::latch done(blocks);
   Pool.detach_blocks(Start, End, [&](int First, int Last) {
      Body(First, Last);
      done.count_down();
   }, blocks);
   done.wait();
}

template <typename Func>
inline void diffusion_parallel_rows(int Height, int Width, const Func &Body, BS::thread_pool<> *Pool = nullptr)
{
   if (Pool and parallel_grid(Width, Height) and (BS::this_thread::get_pool() != Pool)) {
      diffusion_dispatch(*Pool, 0, Height, Body);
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
   float level_weight = 0; // Power-of-two face weight for aggregates of a uniform grid
   float inv_weight = 1;
   floats solution;    // Current solution (level 0) or error correction (coarse levels)
   floats rhs;         // Right-hand side: div(grad) on level 0, restricted residual on coarse levels
   bytes mask;         // 255 = fixed, 1 = general coarse stencil, 0 = free or uniform coarse stencil
   bytes row_has_rhs;  // Optional fine-grid source flags for the next solve. Empty means scan the RHS.
   floats wx;          // Face weight between (x, y) and (x + 1, y)
   floats wy;          // Face weight between (x, y) and (x, y + 1)
   floats wdir;        // Screening at level 0, plus eliminated Dirichlet faces on coarse levels
   floats inv_diag;    // Reciprocal diagonal for weighted relaxation, zero for isolated texels
   floats row_max;     // Scratch for the update and residual convergence checks
   DiffusionSolverLevel *parent = nullptr; // Source of the fine planes for a concurrent domain window

   static_assert((Channels IS 1) or (Channels IS 4));

   // Filters supply a bounded scratch allocator. Vector paint servers use the default owning buffers.
   explicit DiffusionSolverLevel(const Allocator &Storage = {}) :
      solution(Storage), rhs(Storage), mask(Storage), row_has_rhs(Storage), wx(Storage), wy(Storage), wdir(Storage),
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
      level_weight = Weighted ? 0 : 1;
      inv_weight   = 1;
      row_has_rhs.clear();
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
            if (Level.is_coarse and (Level.mask[i] IS 255)) continue;
            const float weight = Level.level_weight;
            if (Level.is_coarse and weight and ((stencil.left != weight) or (stencil.right != weight) or
                (stencil.top != weight) or (stencil.bottom != weight) or Level.wdir[i])) Level.mask[i] = 1;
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
   Coarse.level_weight = Fine.level_weight * 2;
   Coarse.inv_weight = Fine.inv_weight * 0.5f;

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

   if (Coarse.level_weight) diffusion_prepare_diagonal(Coarse, Pool);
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

#ifdef KOTUKU_SSE42
// Gather the four sites of one parity. The caller keeps the entire eight-float window inside the row.

inline __m128 diffusion_even(const float *P)
{
   return _mm_shuffle_ps(_mm_loadu_ps(P), _mm_loadu_ps(P + 4), _MM_SHUFFLE(2, 0, 2, 0));
}

inline __m128 diffusion_fixed(const uint8_t *Mask)
{
   const auto mask = _mm_cvtepu8_epi32(_mm_loadu_si32(Mask));
   return _mm_castsi128_ps(_mm_cmpeq_epi32(mask, _mm_set1_epi32(255)));
}

inline int diffusion_smooth_scalar(float *Row, const uint8_t *Mask, int X, int Width, int Pitch)
{
   for (; X + 7 < Width; X += 8) {
      float *p = Row + X;
      const __m128 a = _mm_loadu_ps(p), b = _mm_loadu_ps(p + 4);
      const __m128 right = _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1));
      __m128 sum = _mm_add_ps(diffusion_even(p - 1), right);
      sum = _mm_add_ps(sum, diffusion_even(p - Pitch));
      sum = _mm_add_ps(sum, diffusion_even(p + Pitch));
      const auto mask = _mm_cvtepu16_epi32(_mm_loadl_epi64((const __m128i *)(Mask + X)));
      const auto fixed = _mm_cmpeq_epi32(_mm_and_si128(mask, _mm_set1_epi32(255)), _mm_set1_epi32(255));
      const __m128 old = _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0));
      const __m128 next = _mm_blendv_ps(_mm_mul_ps(sum, _mm_set1_ps(0.25f)), old, _mm_castsi128_ps(fixed));
      _mm_storeu_ps(p, _mm_unpacklo_ps(next, right));
      _mm_storeu_ps(p + 4, _mm_unpackhi_ps(next, right));
   }
   return X;
}
#endif

// Each half-sweep updates one parity. On the uniform hierarchy the common coarse stencil has
// four identical power-of-two weights, so scaling the RHS is sufficient.

template <bool Weighted, bool HasRHS, int Channels, class Allocator>
inline void diffusion_smooth_row(DiffusionSolverLevel<Channels, Allocator> &Level, int Y, int Parity)
{
   auto &data = Level.planes();
   const int width = Level.width, height = Level.height;
   const size_t row = Level.row(Y);
   const size_t pitch = size_t(Level.stride) * Channels;
   float *sol = data.solution.data();
   const float *rhs = data.rhs.data();
   const int end = (Y and (Y + 1 < height)) ? width - 1 : 0;
   auto update = [&](int X, auto Interior) {
      const size_t i = row + X;
      if (data.mask[i] IS 255) return;
      const size_t out = i * Channels;
      if constexpr (Weighted) {
         if (not Level.level_weight or data.mask[i]) {
            const float inv = data.inv_diag[i];
            if (not inv) return;
            const WeightedStencil stencil(Level, data, X, Y, i, Interior);
            const size_t left = (Interior or X) ? out - Channels : out;
            const size_t right = (Interior or (X + 1 < width)) ? out + Channels : out;
            const size_t top = (Interior or Y) ? out - pitch : out;
            const size_t bottom = (Interior or (Y + 1 < height)) ? out + pitch : out;
            for (int c = 0; c < Channels; c++) {
               const float sum = stencil.neighbours(sol + c, left, right, top, bottom);
               sol[out + c] = (sum - rhs[out + c]) * inv;
            }
            return;
         }
      }
      if constexpr (Interior or Weighted) {
         for (int c = 0; c < Channels; c++) {
            const size_t k = out + c;
            const float sum = sol[k - Channels] + sol[k + Channels] + sol[k - pitch] + sol[k + pitch];
            const float source = HasRHS ? rhs[k] : 0.0f;
            sol[k] = (sum - (Weighted ? source * Level.inv_weight : source)) * 0.25f;
         }
      }
      else {
         const int count = (X > 0) + (X + 1 < width) + (Y > 0) + (Y + 1 < height);
         const float inv = 1.0f / count;
         for (int c = 0; c < Channels; c++) {
            const size_t k = out + c;
            float sum = HasRHS ? -rhs[k] : 0.0f;
            if (X) sum += sol[k - Channels];
            if (X + 1 < width) sum += sol[k + Channels];
            if (Y) sum += sol[k - pitch];
            if (Y + 1 < height) sum += sol[k + pitch];
            sol[k] = sum * inv;
         }
      }
   };

   int x = (Y + Parity) & 1;
   #ifdef KOTUKU_SSE42
   if constexpr ((Channels IS 1) and not HasRHS) {
      if (end) {
         if (not x) {
            update(0, std::false_type {});
            x += 2;
         }
         x = diffusion_smooth_scalar(sol + row, data.mask.data() + row, x, width, Level.stride);
      }
   }
   #endif
   diffusion_stencil_row<2>(x, width, end, update);
}

template <int Channels, class Allocator>
inline void diffusion_smooth_row(DiffusionSolverLevel<Channels, Allocator> &Level, int Y, int Parity)
{
   if (Level.has_weights) diffusion_smooth_row<true, true>(Level, Y, Parity);
   else if (Level.row_has_rhs.empty() or Level.row_has_rhs[Y]) diffusion_smooth_row<false, true>(Level, Y, Parity);
   else diffusion_smooth_row<false, false>(Level, Y, Parity);
}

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
   // Whole-vector stores also rewrite the opposite parity. Only the band pipeline can use them in parallel.
   if constexpr (Channels IS 1) {
      if (not Level.has_weights) Pool = nullptr;
   }
   for (int iter = 0; iter < Iterations; iter++) {
      for (int parity = 0; parity < 2; parity++) {
         diffusion_parallel_rows(height, width, [&](int Start, int End) {
            for (int y = Start; y < End; y++) diffusion_smooth_row(Level, y, parity);
         }, Pool);
      }
   }
}

// Use face differences at every weighted level. Adding weak screening to a large diagonal before
// subtracting the neighbour sum loses the constant mode of the error on coarse grids.

template <bool Weighted, bool Interior, bool HasRHS = true, int Channels, class Allocator>
inline std::array<float, Channels> diffusion_residual(const DiffusionSolverLevel<Channels, Allocator> &Level,
   const DiffusionSolverLevel<Channels, Allocator> &Data, int X, int Y, size_t Index)
{
   const float *sol = Data.solution.data();
   const size_t out = Index * Channels;
   const size_t pitch = size_t(Level.stride) * Channels;
   std::array<float, Channels> result;
   if constexpr (Weighted) {
      if (Level.level_weight and not Data.mask[Index]) {
         // Preserve the weighted operator's order of subtraction, including near convergence.
         for (int c = 0; c < Channels; c++) {
            const size_t k = out + c;
            const float centre = sol[k];
            const float lap = (sol[k - Channels] - centre) + (sol[k + Channels] - centre) +
               (sol[k - pitch] - centre) + (sol[k + pitch] - centre);
            result[c] = Data.rhs[k] - Level.level_weight * lap;
         }
         return result;
      }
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
         result[c] = (HasRHS ? Data.rhs[k] : 0.0f) - (sum - 4.0f * sol[k]);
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
         result[c] = (HasRHS ? Data.rhs[k] : 0.0f) - (sum - count * sol[k]);
      }
   }
   return result;
}

// Restrict the residual via R = P^T, summing each active 2x2 block in row order.

template <bool Weighted, bool HasRHS, int Channels, class Allocator>
inline void diffusion_restrict_row(const DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse, int CY)
{
   const auto &data = Fine.planes();
   const int end = (CY and (CY * 2 + 2 < Fine.height)) ? (Fine.width - 1) / 2 : 0;
   auto block = [&](int CX, auto Interior) {
      const size_t i = size_t(CY) * Coarse.width + CX;
      float sum[Channels] = {};
      if (Coarse.mask[i] != 255) {
         for (int dy = 0; dy < 2; dy++) {
            const int y = CY * 2 + dy;
            if (not Interior and (y >= Fine.height)) break;
            const size_t row = Fine.row(y);
            for (int dx = 0; dx < 2; dx++) {
               const int x = CX * 2 + dx;
               if (not Interior and (x >= Fine.width)) break;
               if (data.mask[row + x] IS 255) continue;
               const auto r = diffusion_residual<Weighted, Interior, HasRHS>(Fine, data, x, y, row + x);
               for (int c = 0; c < Channels; c++) sum[c] += r[c];
            }
         }
      }
      std::copy_n(sum, Channels, Coarse.rhs.data() + i * Channels);
   };
   int x = 0;
   #ifdef KOTUKU_SSE42
   if constexpr ((Channels IS 1) and not HasRHS) {
      if (end) {
         block(0, std::false_type {});
         const int pitch = Fine.stride;
         const size_t first = Fine.row(2 * CY);
         auto residual = [&](size_t I) {
            const float *p = data.solution.data() + I;
            __m128 sum = _mm_add_ps(_mm_loadu_ps(p - 1), _mm_loadu_ps(p + 1));
            sum = _mm_add_ps(sum, _mm_loadu_ps(p - pitch));
            sum = _mm_add_ps(sum, _mm_loadu_ps(p + pitch));
            const __m128 r = _mm_sub_ps(_mm_mul_ps(_mm_loadu_ps(p), _mm_set1_ps(4)), sum);
            return _mm_andnot_ps(diffusion_fixed(data.mask.data() + I), r);
         };
         for (x = 1; x + 3 < end; x += 4) {
            const size_t i = first + 2 * x;
            __m128 sum = _mm_hadd_ps(residual(i), residual(i + 4));
            const __m128 a = residual(i + pitch), b = residual(i + pitch + 4);
            sum = _mm_add_ps(sum, _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)));
            sum = _mm_add_ps(sum, _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1)));
            const size_t out = size_t(CY) * Coarse.width + x;
            _mm_storeu_ps(Coarse.rhs.data() + out, _mm_andnot_ps(diffusion_fixed(Coarse.mask.data() + out), sum));
         }
      }
   }
   #endif
   diffusion_stencil_row<1>(x, Coarse.width, end, block);
}

template <int Channels, class Allocator>
inline void diffusion_restrict_row(const DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse, int Y)
{
   if (Fine.has_weights) diffusion_restrict_row<true, true>(Fine, Coarse, Y);
   else if (Fine.row_has_rhs.empty() or Fine.row_has_rhs[2 * Y] or
            ((2 * Y + 1 < Fine.height) and Fine.row_has_rhs[2 * Y + 1])) {
      diffusion_restrict_row<false, true>(Fine, Coarse, Y);
   }
   else diffusion_restrict_row<false, false>(Fine, Coarse, Y);
}

template <int Channels, class Allocator>
inline void diffusion_restrict_residual(const DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse, BS::thread_pool<> *Pool = nullptr)
{
   diffusion_parallel_rows(Coarse.height, Coarse.width, [&](int Start, int End) {
      for (int y = Start; y < End; y++) diffusion_restrict_row(Fine, Coarse, y);
   }, Pool);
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
inline void diffusion_prolongate_row(const DiffusionSolverLevel<Channels, Allocator> &Coarse,
   DiffusionSolverLevel<Channels, Allocator> &Fine, int Y, float Scale)
{
   constexpr bool measure = Mode IS DiffusionProlongation::ADD_AND_MEASURE;
   const int cw = Coarse.width;
   const int fw = Fine.width;
   const float *csol    = Coarse.solution.data();
   auto &data = Fine.planes();
   float *fsol          = data.solution.data();
   const uint8_t *fmask = data.mask.data();

   const size_t crow = size_t(Y >> 1) * size_t(cw);
   const size_t frow = Fine.row(Y);
   float local_max = 0.0f;

   int x = 0;
   #ifdef KOTUKU_SSE42
   if constexpr (Channels IS 1) {
      __m128 maximum = _mm_setzero_ps();
      for (; x + 7 < fw; x += 8) {
         const __m128 delta = _mm_mul_ps(_mm_loadu_ps(csol + crow + x / 2), _mm_set1_ps(Scale));
         auto apply = [&](int X, __m128 Value) {
            float *out = fsol + frow + X;
            const __m128 fixed = diffusion_fixed(fmask + frow + X);
            const __m128 correction = _mm_andnot_ps(fixed, Value);
            if constexpr (Mode IS DiffusionProlongation::ASSIGN) _mm_storeu_ps(out, correction);
            else {
               const __m128 old = _mm_loadu_ps(out);
               _mm_storeu_ps(out, _mm_blendv_ps(_mm_add_ps(old, correction), old, fixed));
               if constexpr (measure) {
                  maximum = _mm_max_ps(maximum, _mm_andnot_ps(_mm_set1_ps(-0.0f), correction));
               }
            }
         };
         apply(x, _mm_unpacklo_ps(delta, delta));
         apply(x + 4, _mm_unpackhi_ps(delta, delta));
      }
      if constexpr (measure) {
         float lanes[4];
         _mm_storeu_ps(lanes, maximum);
         local_max = *std::max_element(lanes, lanes + 4);
      }
   }
   #endif
   for (; x < fw; x++) {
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
   if constexpr (measure) Fine.row_max[size_t(Y)] = local_max;
}

template <DiffusionProlongation Mode, int Channels, class Allocator>
inline float diffusion_prolongate(const DiffusionSolverLevel<Channels, Allocator> &Coarse,
   DiffusionSolverLevel<Channels, Allocator> &Fine, BS::thread_pool<> *Pool = nullptr, float Scale = 1.0f)
{
   constexpr bool measure = Mode IS DiffusionProlongation::ADD_AND_MEASURE;
   const int fh = Fine.height;
   diffusion_parallel_rows(fh, Fine.width, [&](int Start, int End) {
      for (int y = Start; y < End; y++) diffusion_prolongate_row<Mode>(Coarse, Fine, y, Scale);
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
   auto measure = [&]<bool Weighted>(std::bool_constant<Weighted>) {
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

// A half-sweep needs the preceding stage through row Y+1. Run the stages one row apart,
// restricting only after both children and the next row are complete. At each even band cut
// first finish a shrinking strip of rows, so neither worker writes its neighbour's halo.
// This includes the final black row because SIMD stores rewrite both parities.

template <bool Post, int Channels, class Allocator>
inline float diffusion_sweep_band(DiffusionSolverLevel<Channels, Allocator> &Fine,
   DiffusionSolverLevel<Channels, Allocator> &Coarse, BS::thread_pool<> *Pool)
{
   constexpr int sweeps = 2 * (Post ? DIFFUSION_POST_SMOOTH : DIFFUSION_PRE_SMOOTH);
   constexpr int stages = sweeps + int(Post);
   const int height = Fine.height;
   auto stage = [&](int Step, int Y) {
      if constexpr (Post) {
         if (not Step) {
            if (Fine.is_coarse) {
               diffusion_prolongate_row<DiffusionProlongation::ADD>(Coarse, Fine, Y, DIFFUSION_PROLONG_OVERRELAX);
            }
            else {
               diffusion_prolongate_row<DiffusionProlongation::ADD_AND_MEASURE>(Coarse, Fine, Y,
                  DIFFUSION_PROLONG_OVERRELAX);
            }
            return;
         }
      }
      diffusion_smooth_row(Fine, Y, (Step - int(Post)) & 1);
   };

   int bands = 1;
   if (Pool and parallel_grid(Fine.width, height) and (BS::this_thread::get_pool() != Pool)) {
      bands = std::min(int(Pool->get_thread_count()), height / (2 * stages + 2));
   }
   auto cut = [&](int Band) { return 2 * int(size_t(height / 2) * Band / bands); };
   auto boundary = [&](int Band) {
      const int mid = cut(Band);
      for (int step = 0; step < stages; step++) {
         const int radius = stages - step;
         for (int y = mid - radius; y < mid + radius; y++) stage(step, y);
      }
   };
   auto sweep = [&](int Band) {
      const int start = cut(Band), end = (Band + 1 IS bands) ? height : cut(Band + 1);
      for (int y = start; y < end + sweeps; y++) {
         for (int step = 0; step < stages; step++) {
            const int row = y - step;
            const int radius = stages - step;
            if ((row >= start + (start ? radius : 0)) and (row < end - (end < height ? radius : 0))) {
               stage(step, row);
            }
         }
         if constexpr (not Post) {
            const int last = y - sweeps;
            if ((last >= start) and ((last & 1) or (last + 1 IS height))) {
               diffusion_restrict_row(Fine, Coarse, last / 2);
            }
         }
      }
   };

   if (bands > 1) {
      auto run = [&](int Start, const auto &Body) {
         diffusion_dispatch(*Pool, Start, bands, [&](int First, int Last) {
            for (int i = First; i < Last; i++) Body(i);
         });
      };
      run(1, boundary);
      run(0, sweep);
   }
   else sweep(0);
   if (Post and not Fine.is_coarse) return *std::max_element(Fine.row_max.begin(), Fine.row_max.end());
   return 0;
}

// The terminal Galerkin system has at most 16 unknowns. Eliminate fixed sites, factor in double
// precision once per hierarchy, and store reciprocal pivots for repeated triangular solves.

struct DiffusionCholesky {
   static constexpr int capacity = 16;
   int count = 0;
   int index[capacity];
   float lower[capacity][capacity];

   template <int Channels, class Allocator>
   bool prepare(const DiffusionSolverLevel<Channels, Allocator> &Level) {
      const int width = Level.width;
      const int size = width * Level.height;
      if (not Level.is_coarse or (size > capacity) or Level.inv_diag.empty()) return false;
      count = 0;
      for (int i = 0; i < size; i++) {
         if (Level.mask[i] != 255) index[count++] = i;
      }

      // Only replace relaxation when half the original sweeps already reduce unit error to
      // float precision. More weakly anchored grids showed visible rounding changes after
      // prolongation. The non-negative iteration matrix attains its infinity norm on ones.
      float error[capacity] = {};
      for (int i = 0; i < count; i++) error[index[i]] = 1;
      for (int iter = 0; iter < DIFFUSION_COARSE_SMOOTH / 2; iter++) {
         for (int parity = 0; parity < 2; parity++) {
            for (int y = 0; y < Level.height; y++) {
               for (int x = (y + parity) & 1; x < width; x += 2) {
                  const int p = y * width + x;
                  if (Level.mask[p] IS 255) continue;
                  const WeightedStencil stencil(Level, Level, x, y, p);
                  const float sum = stencil.neighbours(error, x ? p - 1 : p, x + 1 < width ? p + 1 : p,
                     y ? p - width : p, y + 1 < Level.height ? p + width : p);
                  error[p] = sum * Level.inv_diag[p];
               }
            }
         }
      }
      const float bound = *std::max_element(error, error + size);
      if (bound > std::numeric_limits<float>::epsilon()) return false;

      double factor[capacity][capacity];
      for (int i = 0; i < count; i++) {
         const int p = index[i];
         const WeightedStencil stencil(Level, Level, p % width, p / width, p);
         for (int j = 0; j <= i; j++) {
            double a = 0;
            if (j IS i) a = stencil.diagonal;
            else if (index[j] IS p - width) a = -stencil.top;
            else if (index[j] IS p - 1) a = -stencil.left;
            for (int k = 0; k < j; k++) a -= factor[i][k] * factor[j][k];
            if (j IS i) {
               if (a <= DIFFUSION_MIN_DIAGONAL) return false;
               factor[i][i] = 1 / std::sqrt(a);
            }
            else factor[i][j] = a * factor[j][j];
            lower[i][j] = float(factor[i][j]);
         }
      }
      return true;
   }

   template <int Channels, class Allocator>
   void solve(DiffusionSolverLevel<Channels, Allocator> &Level) const {
      float values[capacity][Channels];
      for (int i = 0; i < count; i++) {
         auto &v = values[i];
         const float *rhs = Level.rhs.data() + index[i] * Channels;
         for (int c = 0; c < Channels; c++) v[c] = -rhs[c];
         for (int j = 0; j < i; j++) {
            for (int c = 0; c < Channels; c++) v[c] -= lower[i][j] * values[j][c];
         }
         for (float &x : v) x *= lower[i][i];
      }
      for (int i = count - 1; i >= 0; i--) {
         auto &v = values[i];
         for (int j = i + 1; j < count; j++) {
            for (int c = 0; c < Channels; c++) v[c] -= lower[j][i] * values[j][c];
         }
         for (float &x : v) x *= lower[i][i];
         std::copy_n(v, Channels, Level.solution.data() + index[i] * Channels);
      }
   }
};

// Galerkin W-cycle with Braess over-relaxation (1.5x) on piecewise-constant prolongation, achieving mesh-independent
// convergence in 5-10 cycles even on 2048x2048 grids with thin barriers aligned to coarse block boundaries.

template <int Channels, class Allocator>
inline float diffusion_wcycle(size_t LevelIdx, std::span<DiffusionSolverLevel<Channels, Allocator>> Pyramid,
   BS::thread_pool<> *Pool, const DiffusionCholesky *Direct)
{
   auto &lvl = Pyramid[LevelIdx];
   auto &coarse = Pyramid[LevelIdx + 1];
   // Deeper uniform levels still large enough for parallel work would otherwise dispatch each half-sweep.
   const bool fuse = lvl.level_weight and ((LevelIdx <= 1) or parallel_grid(lvl.width, lvl.height));
   if (fuse) diffusion_sweep_band<false>(lvl, coarse, Pool);
   else {
      diffusion_smooth_rbgs(lvl, DIFFUSION_PRE_SMOOTH, Pool);
      diffusion_restrict_residual(lvl, coarse, Pool);
   }
   std::fill(coarse.solution.begin(), coarse.solution.end(), 0.0f);

   if (LevelIdx + 2 IS Pyramid.size()) {
      if (Direct) Direct->solve(coarse);
      else diffusion_smooth_rbgs(coarse, 2 * DIFFUSION_COARSE_SMOOTH, Pool);
   }
   else {
      diffusion_wcycle(LevelIdx + 1, Pyramid, Pool, Direct);
      diffusion_wcycle(LevelIdx + 1, Pyramid, Pool, Direct);
   }

   if (fuse) return diffusion_sweep_band<true>(lvl, coarse, Pool);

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
   auto &input = Storage.front();
   if (not input.has_weights and (input.row_has_rhs.size() != size_t(input.height))) {
      input.row_has_rhs.resize(input.height);
      diffusion_parallel_rows(input.height, input.width, [&](int Start, int End) {
         for (int y = Start; y < End; y++) {
            const float *row = input.rhs.data() + input.row(y) * Channels;
            input.row_has_rhs[y] = std::any_of(row, row + input.width * Channels, [](float V) { return V != 0; });
         }
      }, Pool);
   }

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
   DiffusionCholesky factor;
   const auto direct = (not fine.has_weights and factor.prepare(coarsest)) ? &factor : nullptr;
   if (direct) direct->solve(coarsest);
   else diffusion_smooth_rbgs(coarsest, DIFFUSION_COARSE_SMOOTH, Pool);

   for (size_t l = pyramid.size() - 1; l > 1; l--) {
      diffusion_prolongate<DiffusionProlongation::ASSIGN>(pyramid[l], pyramid[l - 1], Pool);
      diffusion_wcycle(l - 1, pyramid, Pool, direct);
   }

   diffusion_prolongate<DiffusionProlongation::ADD>(pyramid[1], pyramid[0], Pool);
   diffusion_smooth_rbgs(pyramid[0], DIFFUSION_POST_SMOOTH, Pool);

   // Strict solves require both bounds. For byte output also check the residual as the correction
   // approaches the target. A small residual alone cannot bound drift on weakly screened grids.
   int cycles = 0;
   while (cycles < DIFFUSION_MAX_CYCLES) {
      cycles++;
      const float max_update = diffusion_wcycle(0, pyramid, Pool, direct);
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
   const bool fixed = std::ranges::find(fine.mask, 0) IS fine.mask.end();
   if (not fine.has_weights) {
      const int cycles = fixed ? 0 : diffusion_solve_domain(Pyramid, Pool, false, Tolerance);
      // Row flags describe this RHS only. A subsequent solve may supply different source data.
      Pyramid.front().row_has_rhs.clear();
      return cycles;
   }

   if (fixed) return 0;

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

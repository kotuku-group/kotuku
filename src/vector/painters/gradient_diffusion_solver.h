// Shared scalar and premultiplied colour Poisson solver.

#pragma once

#include <kotuku/modules/vector.h>
#include <bs_thread_pool.h>
#include "gradient_diffusion_grid.h"

BS::thread_pool<> * vector_worker_pool();

namespace diffusion {

inline constexpr size_t DIFFUSION_PARALLEL_MIN_TEXELS = 65536; // Dispatch row-parallel sweeps at >= 256x256 texels
inline constexpr int    DIFFUSION_PRE_SMOOTH          = 2;     // Red-black Gauss-Seidel pre-sweeps per W-cycle
inline constexpr int    DIFFUSION_POST_SMOOTH         = 2;     // Red-black Gauss-Seidel post-sweeps per W-cycle
inline constexpr int    DIFFUSION_COARSE_SMOOTH       = 32;    // Coarsest level (up to 4x4) smoothing sweeps
inline constexpr float  DIFFUSION_PROLONG_OVERRELAX   = 1.5f;  // Braess over-relaxation for piecewise-constant P
inline constexpr int    DIFFUSION_MAX_CYCLES          = 24;    // Deterministic W-cycle cap after FMG initialisation
inline constexpr float  DIFFUSION_CONVERGE_UPDATE     = 1.0e-5f; // Max coarse correction threshold (< 1 LSB of rgba16)
inline constexpr float  DIFFUSION_CONVERGE_RESIDUAL   = 5.0e-5f; // Max fine-level residual threshold

inline bool diffusion_checked_texels(int Width, int Height, size_t &OutTexels) noexcept
{
   if ((Width <= 0) or (Height <= 0) or (Width > DIFFUSION_MAX_AXIS) or (Height > DIFFUSION_MAX_AXIS)) {
      OutTexels = 0;
      return false;
   }
   const size_t w = size_t(Width);
   const size_t h = size_t(Height);
   // All planes have at most four float channels per texel, including row scratch and output pixels.
   if (w > (std::numeric_limits<size_t>::max() / (4 * sizeof(float)) / h)) {
      OutTexels = 0;
      return false;
   }
   OutTexels = w * h;
   return true;
}

template <typename Func>
inline void diffusion_parallel_rows(int Height, int Width, const Func &Body)
{
   const size_t texels = size_t(Width) * size_t(Height);
   if ((texels >= DIFFUSION_PARALLEL_MIN_TEXELS) and (Height >= 64)) {
      if (auto pool = vector_worker_pool(); pool and (BS::this_thread::get_pool() != pool)) {
         pool->submit_blocks(0, Height, [&](int StartY, int EndY) {
            Body(StartY, EndY);
         }).wait();
         return;
      }
   }
   Body(0, Height);
}

// Generalised multigrid level parameterised by channel count (4 for premultiplied RGBA colour, 1 for scalar blur).
// Level 0 uses the uniform 5-point discrete Laplacian; coarse levels (CoarseWeights is true) store the exact
// 5-point Galerkin operator A_H = P^T A_h P via per-face weights (wx, wy) and Dirichlet weight (wdir).  Buffers
// are allocated once per solve and reused across FMG and all cycles with zero per-cycle allocations.

template <int Channels>
struct DiffusionSolverLevel {
   int width = 0, height = 0;
   bool is_coarse = false;
   std::vector<float> solution; // Current solution (level 0) or error correction (coarse levels)
   std::vector<float> rhs;      // Right-hand side: div(grad) on level 0, restricted residual on coarse levels
   std::vector<uint8_t> mask;   // 255 = strictly fixed Dirichlet texel, 0 = unconstrained
   std::vector<float> wx;       // Coarse Galerkin face weight between (x, y) and (x + 1, y)
   std::vector<float> wy;       // Coarse Galerkin face weight between (x, y) and (x, y + 1)
   std::vector<float> wdir;     // Coarse Galerkin Dirichlet boundary weight on (x, y)
   std::vector<float> row_max;  // Finest level only, shared by the update and residual convergence checks

   static_assert((Channels IS 1) or (Channels IS 4));

   bool resize(int Width, int Height, bool CoarseWeights = false) {
      size_t texels = 0;
      if (not diffusion_checked_texels(Width, Height, texels)) return false;
      if (texels > (std::numeric_limits<size_t>::max() / size_t(Channels))) return false;

      width     = Width;
      height    = Height;
      is_coarse = CoarseWeights;
      const size_t values = texels * size_t(Channels);
      solution.assign(values, 0.0f);
      rhs.assign(values, 0.0f);
      mask.assign(texels, 0);
      if (CoarseWeights) {
         wx.assign(texels, 0.0f);
         wy.assign(texels, 0.0f);
         wdir.assign(texels, 0.0f);
      }
      else {
         wx.clear();
         wy.clear();
         wdir.clear();
         row_max.resize(height);
      }
      return true;
   }
};

// Exact 2D Galerkin coarsening (A_H = P^T A_h P) for piecewise-constant aggregation over 2x2 blocks of
// unconstrained fine cells.  Because A_h is a 5-point graph Laplacian with Dirichlet mask, A_H remains an exact
// 5-point SPD operator with per-face weights (wx, wy) and Dirichlet weight (wdir).  This guarantees unconditional
// convergence across all grid dimensions, curve positions and barrier geometries without ever averaging opposing
// Dirichlet colours.

template <int Channels>
inline bool diffusion_coarsen_galerkin(const DiffusionSolverLevel<Channels> &Fine,
   DiffusionSolverLevel<Channels> &Coarse)
{
   const int cw = std::max(1, (Fine.width + 1) / 2);
   const int ch = std::max(1, (Fine.height + 1) / 2);
   if (not Coarse.resize(cw, ch, true)) return false;

   const int fw = Fine.width;
   const int fh = Fine.height;
   const uint8_t *fmask = Fine.mask.data();
   const bool fine_coarse = Fine.is_coarse;

   // Pass 1: coarse mask (fixed iff every fine child is fixed) and Dirichlet boundary weights.
   for (int cy = 0; cy < ch; cy++) {
      for (int cx = 0; cx < cw; cx++) {
         int fixed_count = 0;
         int count = 0;
         float dir_sum = 0.0f;

         for (int dy = 0; dy < 2; dy++) {
            const int fy = (cy * 2) + dy;
            if (fy >= fh) continue;
            const size_t row = size_t(fy) * size_t(fw);

            for (int dx = 0; dx < 2; dx++) {
               const int fx = (cx * 2) + dx;
               if (fx >= fw) continue;
               const size_t fidx = row + size_t(fx);
               count++;
               if (fmask[fidx] IS 255) {
                  fixed_count++;
               }
               else if (fine_coarse) {
                  dir_sum += Fine.wdir[fidx];
               }
               else {
                  if ((fx > 0) and (fmask[fidx - 1] IS 255)) dir_sum += 1.0f;
                  if ((fx + 1 < fw) and (fmask[fidx + 1] IS 255)) dir_sum += 1.0f;
                  if ((fy > 0) and (fmask[fidx - size_t(fw)] IS 255)) dir_sum += 1.0f;
                  if ((fy + 1 < fh) and (fmask[fidx + size_t(fw)] IS 255)) dir_sum += 1.0f;
               }
            }
         }

         const size_t cidx = (size_t(cy) * size_t(cw)) + size_t(cx);
         if ((count > 0) and (fixed_count IS count)) {
            Coarse.mask[cidx] = 255;
            Coarse.wdir[cidx] = 0.0f;
         }
         else {
            Coarse.mask[cidx] = 0;
            Coarse.wdir[cidx] = dir_sum;
         }
      }
   }

   // Pass 2: exact inter-block face weights (wx to right coarse neighbour, wy to bottom coarse neighbour).
   for (int cy = 0; cy < ch; cy++) {
      for (int cx = 0; cx < cw; cx++) {
         const size_t cidx = (size_t(cy) * size_t(cw)) + size_t(cx);
         if (Coarse.mask[cidx] IS 255) continue;

         // Right face: fine edges from (2*cx + 1, fy) to (2*cx + 2, fy).
         const int fx_r = (cx * 2) + 1;
         if ((cx + 1 < cw) and (Coarse.mask[cidx + 1] != 255) and (fx_r + 1 < fw)) {
            float w = 0.0f;
            for (int dy = 0; dy < 2; dy++) {
               const int fy = (cy * 2) + dy;
               if (fy >= fh) continue;
               const size_t fidx = (size_t(fy) * size_t(fw)) + size_t(fx_r);
               if ((fmask[fidx] != 255) and (fmask[fidx + 1] != 255)) {
                  w += fine_coarse ? Fine.wx[fidx] : 1.0f;
               }
            }
            Coarse.wx[cidx] = w;
         }

         // Bottom face: fine edges from (fx, 2*cy + 1) to (fx, 2*cy + 2).
         const int fy_b = (cy * 2) + 1;
         if ((cy + 1 < ch) and (Coarse.mask[cidx + size_t(cw)] != 255) and (fy_b + 1 < fh)) {
            float w = 0.0f;
            const size_t row_b = size_t(fy_b) * size_t(fw);
            const size_t row_n = size_t(fy_b + 1) * size_t(fw);
            for (int dx = 0; dx < 2; dx++) {
               const int fx = (cx * 2) + dx;
               if (fx >= fw) continue;
               const size_t fidx = row_b + size_t(fx);
               if ((fmask[fidx] != 255) and (fmask[row_n + size_t(fx)] != 255)) {
                  w += fine_coarse ? Fine.wy[fidx] : 1.0f;
               }
            }
            Coarse.wy[cidx] = w;
         }
      }
   }

   return true;
}

// In-place red-black Gauss-Seidel smoother for (L u = Rhs) with Neumann outer boundaries and fixed Dirichlet
// constraints where Mask is 255.  Level 0 uses the uniform 5-point stencil; coarse levels use the exact Galerkin
// face/Dirichlet weights.  Each red or black pass updates only independent texels, so row-parallel execution is
// bit-for-bit deterministic.

template <int Channels>
inline void diffusion_smooth_rbgs(DiffusionSolverLevel<Channels> &Level, int Iterations)
{
   const int width  = Level.width;
   const int height = Level.height;
   if ((width < 2) and (height < 2)) return;

   float *sol = Level.solution.data();
   const float *rhs = Level.rhs.data();
   const uint8_t *mask = Level.mask.data();

   if (not Level.is_coarse) {
      for (int iter = 0; iter < Iterations; iter++) {
         for (int parity = 0; parity < 2; parity++) {
            diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
               for (int y = StartY; y < EndY; y++) {
                  const bool has_t = (y > 0);
                  const bool has_b = (y + 1 < height);
                  const size_t row  = size_t(y) * size_t(width);
                  const size_t row0 = has_t ? (row - size_t(width)) : row;
                  const size_t row1 = has_b ? (row + size_t(width)) : row;

                  for (int x = (y + parity) & 1; x < width; x += 2) {
                     const size_t idx = row + size_t(x);
                     if (mask[idx] IS 255) continue;

                     const bool has_l = (x > 0);
                     const bool has_r = (x + 1 < width);
                     const size_t out = idx * Channels;

                     if (has_l and has_r and has_t and has_b) {
                        const size_t left   = out - Channels;
                        const size_t right  = out + Channels;
                        const size_t top    = (row0 + size_t(x)) * Channels;
                        const size_t bottom = (row1 + size_t(x)) * Channels;
                        for (int c = 0; c < Channels; c++) {
                           sol[out + c] = (sol[left + c] + sol[right + c] +
                              sol[top + c] + sol[bottom + c] - rhs[out + c]) * 0.25f;
                        }
                     }
                     else {
                        const float inv_diag = 1.0f / float(int(has_l) + int(has_r) + int(has_t) + int(has_b));
                        const size_t left   = has_l ? (out - Channels) : out;
                        const size_t right  = has_r ? (out + Channels) : out;
                        const size_t top    = has_t ? ((row0 + size_t(x)) * Channels) : out;
                        const size_t bottom = has_b ? ((row1 + size_t(x)) * Channels) : out;
                        for (int c = 0; c < Channels; c++) {
                           float sum = -rhs[out + c];
                           if (has_l) sum += sol[left + c];
                           if (has_r) sum += sol[right + c];
                           if (has_t) sum += sol[top + c];
                           if (has_b) sum += sol[bottom + c];
                           sol[out + c] = sum * inv_diag;
                        }
                     }
                  }
               }
            });
         }
      }
      return;
   }

   const float *wx   = Level.wx.data();
   const float *wy   = Level.wy.data();
   const float *wdir = Level.wdir.data();

   for (int iter = 0; iter < Iterations; iter++) {
      for (int parity = 0; parity < 2; parity++) {
         diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
            for (int y = StartY; y < EndY; y++) {
               const size_t row  = size_t(y) * size_t(width);
               const size_t row0 = (y > 0) ? (row - size_t(width)) : row;
               const size_t row1 = (y + 1 < height) ? (row + size_t(width)) : row;

               for (int x = (y + parity) & 1; x < width; x += 2) {
                  const size_t idx = row + size_t(x);
                  if (mask[idx] IS 255) continue;

                  const float wl = (x > 0) ? wx[idx - 1] : 0.0f;
                  const float wr = wx[idx];
                  const float wt = (y > 0) ? wy[row0 + size_t(x)] : 0.0f;
                  const float wb = wy[idx];
                  const float diag = wl + wr + wt + wb + wdir[idx];
                  if (diag <= 0.0f) continue;

                  const float inv_diag = 1.0f / diag;
                  const size_t out    = idx * Channels;
                  const size_t left   = (x > 0) ? (out - Channels) : out;
                  const size_t right  = (x + 1 < width) ? (out + Channels) : out;
                  const size_t top    = (row0 + size_t(x)) * Channels;
                  const size_t bottom = (row1 + size_t(x)) * Channels;

                  for (int c = 0; c < Channels; c++) {
                     sol[out + c] = ((wl * sol[left + c]) + (wr * sol[right + c]) +
                        (wt * sol[top + c]) + (wb * sol[bottom + c]) - rhs[out + c]) * inv_diag;
                  }
               }
            }
         });
      }
   }
}

// Compute fine residual (Rhs - L u) on unconstrained texels and restrict it via R = P^T (sum over unconstrained
// children) directly into Coarse.rhs.  Zero heap allocations.

template <int Channels>
inline void diffusion_restrict_residual(const DiffusionSolverLevel<Channels> &Fine,
   DiffusionSolverLevel<Channels> &Coarse)
{
   const int fw = Fine.width;
   const int fh = Fine.height;
   const int cw = Coarse.width;
   const int ch = Coarse.height;
   const float *fsol    = Fine.solution.data();
   const float *frhs    = Fine.rhs.data();
   const uint8_t *fmask = Fine.mask.data();
   const uint8_t *cmask = Coarse.mask.data();
   float *crhs          = Coarse.rhs.data();
   const bool fine_coarse = Fine.is_coarse;
   const float *fwx   = fine_coarse ? Fine.wx.data() : nullptr;
   const float *fwy   = fine_coarse ? Fine.wy.data() : nullptr;
   const float *fwdir = fine_coarse ? Fine.wdir.data() : nullptr;

   diffusion_parallel_rows(ch, cw, [&](int StartY, int EndY) {
      for (int cy = StartY; cy < EndY; cy++) {
         for (int cx = 0; cx < cw; cx++) {
            const size_t cidx = (size_t(cy) * size_t(cw)) + size_t(cx);
            const size_t cout = cidx * Channels;
            if (cmask[cidx] IS 255) {
               for (int c = 0; c < Channels; c++) crhs[cout + c] = 0.0f;
               continue;
            }

            float sum[Channels] = { };
            for (int dy = 0; dy < 2; dy++) {
               const int fy = (cy * 2) + dy;
               if (fy >= fh) continue;
               const bool has_t = (fy > 0);
               const bool has_b = (fy + 1 < fh);
               const size_t row  = size_t(fy) * size_t(fw);
               const size_t row0 = has_t ? (row - size_t(fw)) : row;
               const size_t row1 = has_b ? (row + size_t(fw)) : row;

               for (int dx = 0; dx < 2; dx++) {
                  const int fx = (cx * 2) + dx;
                  if (fx >= fw) continue;
                  const size_t fidx = row + size_t(fx);
                  if (fmask[fidx] IS 255) continue;

                  const size_t cur = fidx * Channels;
                  if (not fine_coarse) {
                     const bool has_l = (fx > 0);
                     const bool has_r = (fx + 1 < fw);
                     if (has_l and has_r and has_t and has_b) {
                        const size_t left   = cur - Channels;
                        const size_t right  = cur + Channels;
                        const size_t top    = (row0 + size_t(fx)) * Channels;
                        const size_t bottom = (row1 + size_t(fx)) * Channels;
                        for (int c = 0; c < Channels; c++) {
                           const float lap = fsol[left + c] + fsol[right + c] +
                              fsol[top + c] + fsol[bottom + c] - (4.0f * fsol[cur + c]);
                           sum[c] += frhs[cur + c] - lap;
                        }
                     }
                     else {
                        const float diag = float(int(has_l) + int(has_r) + int(has_t) + int(has_b));
                        const size_t left   = has_l ? (cur - Channels) : cur;
                        const size_t right  = has_r ? (cur + Channels) : cur;
                        const size_t top    = has_t ? ((row0 + size_t(fx)) * Channels) : cur;
                        const size_t bottom = has_b ? ((row1 + size_t(fx)) * Channels) : cur;
                        for (int c = 0; c < Channels; c++) {
                           float nbrs = 0.0f;
                           if (has_l) nbrs += fsol[left + c];
                           if (has_r) nbrs += fsol[right + c];
                           if (has_t) nbrs += fsol[top + c];
                           if (has_b) nbrs += fsol[bottom + c];
                           sum[c] += frhs[cur + c] - (nbrs - (diag * fsol[cur + c]));
                        }
                     }
                  }
                  else {
                     const float wl = (fx > 0) ? fwx[fidx - 1] : 0.0f;
                     const float wr = fwx[fidx];
                     const float wt = has_t ? fwy[row0 + size_t(fx)] : 0.0f;
                     const float wb = fwy[fidx];
                     const float diag = wl + wr + wt + wb + fwdir[fidx];
                     const size_t left   = (fx > 0) ? (cur - Channels) : cur;
                     const size_t right  = (fx + 1 < fw) ? (cur + Channels) : cur;
                     const size_t top    = (row0 + size_t(fx)) * Channels;
                     const size_t bottom = (row1 + size_t(fx)) * Channels;
                     for (int c = 0; c < Channels; c++) {
                        const float lap = (wl * fsol[left + c]) + (wr * fsol[right + c]) +
                           (wt * fsol[top + c]) + (wb * fsol[bottom + c]) - (diag * fsol[cur + c]);
                        sum[c] += frhs[cur + c] - lap;
                     }
                  }
               }
            }

            for (int c = 0; c < Channels; c++) crhs[cout + c] = sum[c];
         }
      }
   });
}

// Restrict a level's RHS directly to the next coarser level via R = P^T (used during FMG initialisation where
// coarse solutions are still zero, so residual == rhs).

template <int Channels>
inline void diffusion_restrict_rhs(const DiffusionSolverLevel<Channels> &Fine,
   DiffusionSolverLevel<Channels> &Coarse)
{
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
               const size_t fidx = (size_t(fy) * size_t(Fine.width)) + size_t(fx);
               if (Fine.mask[fidx] IS 255) continue;
               for (int c = 0; c < Channels; c++) sum[c] += Fine.rhs[fidx * Channels + c];
            }
         }

         for (int c = 0; c < Channels; c++) Coarse.rhs[cout + c] = sum[c];
      }
   }
}

// Piecewise-constant prolongation P (exact transpose of R = P^T). FMG initialises coarse error levels by
// assignment. Only the outer W-cycle needs the L-infinity norm of the correction added to the solution.

enum class DiffusionProlongation { ASSIGN, ADD, ADD_AND_MEASURE };

template <DiffusionProlongation Mode, int Channels>
inline float diffusion_prolongate(const DiffusionSolverLevel<Channels> &Coarse, DiffusionSolverLevel<Channels> &Fine,
   float Scale = 1.0f)
{
   constexpr bool measure = Mode IS DiffusionProlongation::ADD_AND_MEASURE;
   const int cw = Coarse.width;
   const int fw = Fine.width;
   const int fh = Fine.height;
   const float *csol    = Coarse.solution.data();
   float *fsol          = Fine.solution.data();
   const uint8_t *fmask = Fine.mask.data();

   diffusion_parallel_rows(fh, fw, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const size_t crow = size_t(y >> 1) * size_t(cw);
         const size_t frow = size_t(y) * size_t(fw);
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
   });

   if constexpr (measure) return *std::max_element(Fine.row_max.begin(), Fine.row_max.end());
   return 0.0f;
}

// Compute the L-infinity residual norm on unconstrained texels of the finest level.  Deterministic across thread
// counts because std::max is associative and commutative.

template <int Channels>
inline float diffusion_max_residual(DiffusionSolverLevel<Channels> &Level)
{
   const int width  = Level.width;
   const int height = Level.height;
   const float *sol    = Level.solution.data();
   const float *rhs    = Level.rhs.data();
   const uint8_t *mask = Level.mask.data();

   diffusion_parallel_rows(height, width, [&](int StartY, int EndY) {
      for (int y = StartY; y < EndY; y++) {
         const bool has_t = (y > 0);
         const bool has_b = (y + 1 < height);
         const size_t row  = size_t(y) * size_t(width);
         const size_t row0 = has_t ? (row - size_t(width)) : row;
         const size_t row1 = has_b ? (row + size_t(width)) : row;
         float local_max = 0.0f;

         for (int x = 0; x < width; x++) {
            const size_t idx = row + size_t(x);
            if (mask[idx] IS 255) continue;

            const bool has_l = (x > 0);
            const bool has_r = (x + 1 < width);
            const size_t cur = idx * Channels;
            const float diag = float(int(has_l) + int(has_r) + int(has_t) + int(has_b));
            const size_t left   = has_l ? (cur - Channels) : cur;
            const size_t right  = has_r ? (cur + Channels) : cur;
            const size_t top    = has_t ? ((row0 + size_t(x)) * Channels) : cur;
            const size_t bottom = has_b ? ((row1 + size_t(x)) * Channels) : cur;

            for (int c = 0; c < Channels; c++) {
               float nbrs = 0.0f;
               if (has_l) nbrs += sol[left + c];
               if (has_r) nbrs += sol[right + c];
               if (has_t) nbrs += sol[top + c];
               if (has_b) nbrs += sol[bottom + c];
               const float lap = nbrs - (diag * sol[cur + c]);
               local_max = std::max(local_max, std::abs(rhs[cur + c] - lap));
            }
         }
         Level.row_max[size_t(y)] = local_max;
      }
   });

   return *std::max_element(Level.row_max.begin(), Level.row_max.end());
}

// Galerkin W-cycle with Braess over-relaxation (1.5x) on piecewise-constant prolongation, achieving mesh-independent
// convergence in 5-10 cycles even on 2048x2048 grids with thin barriers aligned to coarse block boundaries.

template <int Channels>
inline float diffusion_wcycle(size_t LevelIdx, std::vector<DiffusionSolverLevel<Channels>> &Pyramid)
{
   auto &lvl = Pyramid[LevelIdx];
   if (LevelIdx + 1 >= Pyramid.size()) {
      diffusion_smooth_rbgs(lvl, DIFFUSION_COARSE_SMOOTH);
      return 0.0f;
   }

   diffusion_smooth_rbgs(lvl, DIFFUSION_PRE_SMOOTH);

   auto &coarse = Pyramid[LevelIdx + 1];
   diffusion_restrict_residual(lvl, coarse);
   std::fill(coarse.solution.begin(), coarse.solution.end(), 0.0f);

   diffusion_wcycle(LevelIdx + 1, Pyramid);
   diffusion_wcycle(LevelIdx + 1, Pyramid);

   const float max_update = (LevelIdx IS 0) ?
      diffusion_prolongate<DiffusionProlongation::ADD_AND_MEASURE>(coarse, lvl, DIFFUSION_PROLONG_OVERRELAX) :
      diffusion_prolongate<DiffusionProlongation::ADD>(coarse, lvl, DIFFUSION_PROLONG_OVERRELAX);
   diffusion_smooth_rbgs(lvl, DIFFUSION_POST_SMOOTH);
   return max_update;
}

// Full-multigrid (FMG) error initialisation followed by convergent Galerkin W-cycles.  Coarse levels solve only
// for the homogeneous-Dirichlet error equation so fine-level constraints are never overwritten or averaged.

template <int Channels>
inline int diffusion_solve_multigrid(std::vector<DiffusionSolverLevel<Channels>> &Pyramid)
{
   if (Pyramid.empty()) return -1;

   while ((Pyramid.back().width > 4) or (Pyramid.back().height > 4)) {
      DiffusionSolverLevel<Channels> coarse;
      if (not diffusion_coarsen_galerkin(Pyramid.back(), coarse)) return -1;
      Pyramid.push_back(std::move(coarse));
   }

   if (Pyramid.size() IS 1) {
      diffusion_smooth_rbgs(Pyramid[0], DIFFUSION_COARSE_SMOOTH * 2);
      return 0;
   }

   // Stage A: FMG initialisation of the global error field from the coarsest level up to level 0.
   diffusion_restrict_residual(Pyramid[0], Pyramid[1]);
   for (size_t l = 1; l + 1 < Pyramid.size(); l++) {
      diffusion_restrict_rhs(Pyramid[l], Pyramid[l + 1]);
   }

   auto &coarsest = Pyramid.back();
   std::fill(coarsest.solution.begin(), coarsest.solution.end(), 0.0f);
   diffusion_smooth_rbgs(coarsest, DIFFUSION_COARSE_SMOOTH);

   for (size_t l = Pyramid.size() - 1; l > 1; l--) {
      diffusion_prolongate<DiffusionProlongation::ASSIGN>(Pyramid[l], Pyramid[l - 1]);
      diffusion_wcycle(l - 1, Pyramid);
   }

   diffusion_prolongate<DiffusionProlongation::ADD>(Pyramid[1], Pyramid[0]);
   diffusion_smooth_rbgs(Pyramid[0], DIFFUSION_POST_SMOOTH);

   // Stage B: Galerkin W-cycles on level 0 until both the coarse error correction and fine residual meet
   // tolerance, bounded by a deterministic cycle cap.
   for (int cycle = 0; cycle < DIFFUSION_MAX_CYCLES; cycle++) {
      const float max_update = diffusion_wcycle(0, Pyramid);
      if (max_update <= DIFFUSION_CONVERGE_UPDATE) {
         const float max_res = diffusion_max_residual(Pyramid[0]);
         if (max_res <= DIFFUSION_CONVERGE_RESIDUAL) return cycle + 1;
      }
   }
   return DIFFUSION_MAX_CYCLES;
}

} // namespace diffusion

# GaborFX Implementation Plan

Date: 2 December 2026.  Status: Phases 1–6 completed on 5 December 2026. The coarse-envelope experiment failed its image-quality gate.

Scope: a new `GaborFX` class in `src/filter/classes/filter_gabor.cpp`, a shared evaluator header `src/filter/gabor_noise.h`, and the `xvg:feGabor` SVG element.

Related plans: [Proposed Vector texture filter classes](vector_filter_classes.md), [Vector Filter Parameter Maps](vector_filter_parameter_maps.md), [FlowFX Performance Optimisation Plan](vector_filter_flowfx_optimisations.md).

## Purpose

`GaborFX` generates sparse-convolution Gabor noise and its phasor-noise variant.  Neither is available from the existing generators:

- **Gabor noise** (Lagae, Lefebvre, Drettakis and Dutré, *Procedural Noise using Sparse Gabor Convolution*, SIGGRAPH 2009) sums randomly placed Gabor kernels: Gaussians modulated by a cosine.  It gives precise control of the noise spectrum.  Each kernel's wavelength and orientation set a narrow frequency band, and the band can be oriented, widened, or varied across the image.  Results range from isotropic band-limited grain to strongly oriented streaks, such as brushed metal, wood figure and fabric sheen.
- **Phasor noise** (Tricard, Efremov, Zanni, Neyret, Martínez and Lefebvre, *Procedural Phasor Noise*, SIGGRAPH 2019) takes the same kernels as a complex sum, keeps only its phase, and draws the phase through a periodic profile.  The result is a field of oscillating stripes with full, uniform contrast and a chosen cross-section.  It suits sand ripples, fingerprints, wood grain, zebra and tiger stripes, labyrinths, corrugation and fabric weaves.  Plain Gabor noise is close to Gaussian and has weak contrast, so the phasor mode is likely to be the more widely used of the two.

The generators that overlap partly are:

- `TurbulenceFX` with unequal `FX`/`FY` and `Angle`, which gives stretched Perlin noise but not a controlled band.
- `FlowFX` `LIC`, which smears grain along a field.
- `FlowFX` `FOLDS`, which raises fold crests along curl streamlines.

`GaborFX` is the general spectral tool.  Its phasor mode produces stripe fields of constant contrast for any orientation field.

## Background

Each impulse `i` has a position `x_i`, a phase `φ_i`, a unit wave direction `k̂_i` and a frequency `f_i = 1 / λ_i`.  Its kernel is

```text
g_i(x) = w(|x − x_i|) · exp(i · (2π f_i k̂_i · (x − x_i) + φ_i))
```

where `w` is a truncated Gaussian window of radius `r`.  The complex sum `S(x) = Σ g_i(x)` over all impulses within `r` is the core of the effect.

- Gabor noise is `Re(S)`.
- Phasor noise is `profile(arg(S) / 2π)`.
- The amplitude `|S|` is the local envelope.  It falls to zero at isolated *singularities*, where the phase is undefined.  These points give phasor noise its characteristic forks and line endings, like the minutiae in a fingerprint.

Impulses are placed by a Poisson process with a mean of `Density` impulses per kernel disc (`π r²`).  The disc is divided into square cells of side `r`, and each cell's impulse count and attributes are derived from a hash of the seed and the cell index.  Each sample then needs only the 3 × 3 cells around it, and the result depends only on position.  Clipped, partial and full redraws are therefore identical, as for `CellularFX`.

With unit weights and uniformly random phases, the variance of `Re(S)` is `λ ∫ w² / 2`, where `λ` is the number of impulses per unit area.  For the plain Gaussian window `exp(−π a² d²)`, cut off where it reaches 5% (`r = sqrt(ln 20 / π) / a`), this simplifies to

```text
σ² = Density / (4 ln 20) ≈ Density / 11.98
```

The variance depends only on `Density`, not on wavelength, orientation or kernel size, so normalisation remains valid when those vary across the image.  The prototype below drew weights uniformly from [−1, 1], which multiplies σ² by 1/3.  Its measured RMS of 1.316 agrees with the predicted 1.32.

## Prototype measurements

A standalone C++ prototype, which is not committed, compared four evaluation methods.  Settings: single thread, `-O2 -march=native`, 512 × 512 pixels, 16 px wavelength, 19.5 px kernel radius, about 63 impulses per kernel disc, and the 3 × 3 neighbouring cells summed at each pixel.  Times are the best of five runs.

| Impulses | Gabor (`cos`) | Phasor (`sin` and `cos`, then `atan2`) | Gabor, carrier factored | Phasor, carrier factored |
| --- | --- | --- | --- | --- |
| Hashed again at every pixel | 2195 ms | 2336 ms | 1831 ms | 1807 ms |
| Generated once per cell and cached | 585 ms | 730 ms | 242 ms | 250 ms |

The conclusions are as follows:

1. **Cache impulses per cell.**  Hashing a cell's impulses again at every pixel dominates the cost.  Building them once per draw is 4–7× faster.
2. **Phasor costs the same as Gabor.**  Evaluated naively, phasor is 6–25% slower because it needs both `sin` and `cos`.  With the factored evaluator below, the two are equal.
3. **Factor out the carrier when the wave vector is constant.**  When every impulse shares one wave vector `k = f k̂`, then `g_i(x) = w(|x − x_i|) · c_i · e^{i 2π k·x}`, where `c_i = e^{i(φ_i − 2π k·x_i)}` is a per-impulse constant computed when the cell cache is built.  The inner loop becomes one `exp` and a complex multiply-add, with no trigonometry.  The carrier is applied once per pixel.  This is an exact rewrite: the prototype's factored output matched the naive output to 1.5e-11.  It is about 2.4× faster than the cached naive path.

## Proposed interface

`GaborFX` derives from `FilterEffect` and is a `GENERATOR`.  The ordinary source types default to `NONE`, and the only dependency is the optional named `Field` input.  All lengths are in primitive units.  Percentages in `Wavelength` refer to the normalised diagonal of the filter region.  Percentages in `OriginX` and `PeriodX` refer to its width, and those in `OriginY` and `PeriodY` to its height.  Angles are in degrees, clockwise.

### Fields

| Field | Type; default | Description |
| --- | --- | --- |
| `Mode` | `GBM`; `GABOR` | Selects what is derived from the complex sum: `GABOR` noise, `PHASOR` stripes, the raw `PHASE`, or the `AMPLITUDE` envelope (D2). |
| `Seed` | INT64; `0` | Seeds impulse counts, positions and phases. |
| `Wavelength` | UNIT; `4%` | Sets the distance between neighbouring crests. |
| `KernelCycles` | DOUBLE; `2` | Sets the kernel radius in wavelengths, from 0.5 to 16.  Low values give broadband, blobby noise.  High values give long, coherent stripes. |
| `Density` | DOUBLE; `32` | Sets the mean number of impulses per kernel disc, from 1 to 256.  Cost is proportional to it. |
| `Angle` | DOUBLE; `0` | Sets the direction in which the stripes run (D4). |
| `AngleJitter` | DOUBLE; `0` | Rotates each impulse randomly by up to ± this many degrees.  At `90`, the noise is isotropic. |
| `WavelengthJitter` | DOUBLE; `0` | Scales each impulse's wavelength by `2^u`, where `u` is drawn uniformly from ± this many octaves (0–2).  This widens the band radially. |
| `Phase` | DOUBLE; `0` | Offsets the phase of the whole field, in turns.  Animating it makes the stripes travel. |
| `Profile` | `FLP`; `COSINE` | Sets the stripe cross-section for `PHASOR` mode, with crests at whole turns (D9). |
| `StripeWidth` | DOUBLE; `1` | Sets the fraction of each period, in (0, 1], occupied by the raised part of the `Profile`.  The rest is zero. |
| `OriginX`, `OriginY` | UNIT; `0` | Offset the noise domain. |
| `PeriodX`, `PeriodY` | UNIT; `0` | Repeat the output after these lengths.  Zero disables repetition (D5). |
| `FieldMode` | `GBF`; `NONE` | Selects whether the `Field` input is read as a direction `VECTOR` or an `ANGLE` (D6). |
| `FieldFilter`, `FieldType` | Object, `VSF`; unset | Bind the `Field` named input, as in `FlowFX`. |
| `FieldChannel` | `MCH`; `LUMINANCE` | Selects the channel of an RGBA8 `ANGLE` field. |
| `FieldStrength` | DOUBLE; `1` | Blends the field direction with `Angle`, using `flow_blend_direction()` as in `FlowFX`. |
| `ColourMap`, `Stops` | String, GradientStop array | Colour ramp for `IMAGE` output, as in `CellularFX`. |
| `OutputMode` | `FOM`; `IMAGE` | `IMAGE` gives RGBA8 output.  `HEIGHT` gives an unclamped `SCALAR_F32` field (D10). |

Mappable controls are as follows:

- `Angle`, `Wavelength` and `WavelengthJitter` are sampled once per impulse at its position (`filter_param_cadence::POINT`).
- `Phase` is sampled at each pixel (`PIXEL`).  Applying it per pixel is free, because the complex sum is always available.
- `KernelCycles` and `Density` are not mappable.  They fix the cell lattice and the normalisation.

A mapped `Wavelength` changes each impulse's carrier frequency but not its kernel radius.  The radius stays at the base `Wavelength × KernelCycles` (D7).

### Enumerations

None of these prefixes is declared in any `.tdl` file under `src/` (checked 2 December 2026).

- `GBM` mode:
  - `GABOR`: `Re(S)` divided by 3σ, so that about 99.7% of samples lie in [−1, 1].  `IMAGE` output maps this to [0, 1] and clamps.
  - `PHASOR`: `Profile` applied to the phase of `S`, giving a value in [0, 1].
  - `PHASE`: `arg(S)` in turns, in [0, 1).  This is a sawtooth wave that can be shaped downstream with `LookupFX`, `RemapFX` or `GradientMapFX`.
  - `AMPLITUDE`: `|S|` divided by 3σ.  It marks singularities, so it can be used to mask or soften them.
- `GBF` field mode: `NONE`, `VECTOR` (a `VECTOR_F32` direction, or RG channels decoded as `2C − 1`), `ANGLE` (a `SCALAR_F32` value, or `FieldChannel`, read as an angle in turns).  These semantics match `FLD::INPUT_VECTOR` and `FLD::INPUT_ANGLE`.

## Rendering design

1. **Geometry.**  Resolve units and the sampling transform as `CELLULARFX_Draw` does, using `map_filter_pixel_centre()`.  The noise domain is translated by the origin only.  `Angle` orients the kernels, not the cell lattice, so the lattice stays axis-aligned and periods work at any angle.
2. **Cell lattice.**  The cell side is `r = Wavelength × KernelCycles` in primitive units.  When `PeriodX` is set, the cell width is reduced to `PeriodX / ceil(PeriodX / r)` so that a whole number of cells fits the period.  Cell indices are wrapped by the period before hashing, as in `cellular_wrap()`.  If the period is shorter than `r`, the search visits `ceil(r / cell)` rings in place of one.
3. **Impulse cache.**  Map the draw clip into the domain, pad it by one cell, and build each covered cell's impulses once.  Each impulse stores its position, unit direction, frequency, a phase constant and, on the factored path, `c_i`.  The impulse count is drawn from a Poisson distribution with mean `Density / π` per cell (D8), using the hashing in `cellular_noise.h` (`cellular_mix()` and `cellular_cell_key()`).  Field and `POINT` parameter maps are sampled here, once per impulse.  The cache is charged to the filter's working-memory budget.  Draws exceeding a cell or impulse limit (the `GABOR_MAX_CELLS` and `GABOR_MAX_IMPULSES` constants) log a warning and return `ERR::OutOfRange`, as `FlowFX` does.
4. **Evaluation.**  Process row bands on `BS::thread_pool`, as `CellularFX` does.  For each pixel, sum the impulses in the 3 × 3 neighbouring cells whose distance is less than `r`:
   - **Factored path.**  Used when `AngleJitter`, `WavelengthJitter`, `FieldMode` and the maps of `Angle` and `Wavelength` are all inactive.  Accumulate `w · c_i` and apply the carrier `e^{i 2π k·x}` once per pixel.
   - **General path.**  Accumulate `w · e^{i θ}` with `sincos`.

   Both paths always produce the complex sum (D2), and the `Mode` only selects the output stage.
5. **Window.**  Use `w(d) = (exp(−π a² d²) − 0.05) / 0.95` for `d < r`.  It reaches zero at the cut-off, so the 5% step of a plainly truncated Gaussian cannot leave faint circular seams at low `Density`.  σ is computed once from the closed-form integral of `w²` over the disc.
6. **Phasor profile.**  Reuse the cross-section of `flow_fold_ridge()` from `flow_field.h`, which is already periodic with crests at whole turns.  Compute `Q = 2|t − round(t)| / StripeWidth` from the phase `t` in turns.  Return zero when `Q ≥ 1`, and otherwise `flow_profile_height(Profile, Q)`.  The cut-off must be applied here, because `flow_profile_height()` returns 1 for `FLAT` at every distance and relies on the caller for the edge.  Anti-alias the profile analytically.  The phase changes by about one turn per local wavelength, so a pixel spans `pixel_size / λ` turns.  Edges, which matter most for `FLAT` and narrow stripes, are smoothed over that footprint.
7. **Output.**  Write `HEIGHT` as unclamped floats.  `IMAGE` output is greyscale or drawn through the colour ramp, and is cached in a bitmap with the `Dirty` and transform checks used by `CellularFX`.
8. **Shared code.**  Move `flow_direction_field`, which is currently in `filter_flow.cpp`, into `flow_field.h` so that both classes use the same field decoding and blending.  `filter.cpp` includes the class sources in a single translation unit, so including that header is enough.

## Decisions requiring approval

- **D1. A new class rather than a `TurbulenceFX` type.**  `TurbulenceFX` implements `feTurbulence`, and its fields (`FX`/`FY`, `Octaves`, `Stitch`, `Persistence`/`Lacunarity`, the SVG seeding order and the lattice used by `Phase`) all belong to the Perlin lattice.  A `TB::GABOR` type would make most of them meaningless.  `CellularFX` is the precedent, and Gabor noise shares its cell-lattice structure.  Both modes are built on the Gabor sum, so the class is named `GaborFX` rather than having a separate `PhasorFX`.
- **D2. One evaluator that always produces the complex sum.**  `GABOR`, `PHASOR`, `PHASE` and `AMPLITUDE` differ only in the output stage, so there is a single kernel loop.  The cost is 6–25% on the general Gabor path, which could otherwise compute only `cos` (see the prototype table).  The factored path has no penalty.  In return, `Phase` can be mapped per pixel and `AMPLITUDE` is available for every configuration.
- **D3. Authoring parameters.**  The fields are `Wavelength`, `KernelCycles` and `Density` rather than Lagae's `F0`, `a` and `λ`.  A wavelength is what authors measure, a kernel size in cycles is independent of scale, and density per kernel disc fixes the normalisation (σ depends on `Density` alone).
- **D4. Stripes run along `Angle`, so the wave vector is perpendicular to it.**  This matches `FlowFX` `FOLDS`, whose crests follow the streamlines.  A `FlowFX` `DIRECTION` field therefore gives stripes that follow the flow.
- **D5. `PeriodX` and `PeriodY` are lengths, not cell counts.**  This departs from the integer periods of `CellularFX` and `TurbulenceFX`.  The cell size is internal to `GaborFX`, so a cell count would be meaningless to authors.  A length such as `100%` gives a seamless tile of the filter region.  Repetition is exact at any `Angle` and `Wavelength`, because the kernel phase is relative to each impulse.  The built-in fields of `TurbulenceFX` and `FlowFX` have no such guarantee.
- **D6. External orientation fields only, sampled at impulse positions.**  There is no built-in `CURL` or `PERLIN_ANGLE` field.  Those are available by chaining `FlowFX` (`Content = DIRECTION`, `OutputMode = VECTOR`) or `TurbulenceFX` in `HEIGHT` output into the `Field` input, which avoids duplicating the field configuration of `FlowFX`.  Sampling at each impulse keeps every kernel undistorted.  The cost is that the field must cover one kernel radius beyond the drawn area.  Samples outside the field's valid area use its edge mode, and the documentation must say so.
- **D7. Mapped wavelengths change the carrier, not the kernel radius.**  The cell lattice, density and σ then stay constant, so no thinning or rebalancing is needed.  The trade-off is that the bandwidth relative to the frequency varies with the mapped value.
- **D8. Poisson impulse counts.**  The variance formula assumes a Poisson process.  A fixed count per cell would be slightly cheaper (the prototype used one) but acts as a stratified sampler, whose lattice-scale regularity could show at low `Density`.
- **D9. Reuse `FLP` for the phasor profile, and add `StripeWidth`.**  `COSINE` gives a sine wave, `LINEAR` a triangle wave, `CYLINDER` and `PARABOLA` rounded crests, and `FLAT` with `StripeWidth = 0.5` a square wave.  A sawtooth is `PHASE` itself.  No new profile enum is needed.
- **D10. `OutputMode` defaults to `IMAGE`**, as for `CellularFX` and `TurbulenceFX`.  `FlowFX` defaults to `HEIGHT`.  `GaborFX` is a texture generator first, and `HEIGHT` is one field away for lighting.

## Phases

### Phase 1: Evaluator and benchmark

- `src/filter/gabor_noise.h`: impulse hashing, Poisson counts, the cell cache, the window, the normalisation constant, and the general and factored evaluators, with no dependency on the class.
- C++ unit tests (suite `filter:gabor`) in `src/filter/tests/unit_filter_gabor.cpp`, run from `test_filter_unit_tests.tiri`:
  - Hashing is deterministic.
  - The Poisson mean is correct.
  - Measured σ is within 5% of the closed-form value at `Density` 8, 32 and 128.
  - Factored and general results agree within 1e-9.
  - Output is periodic to within 1e-9.
  - The window is continuous at `r`.
- A Release micro-benchmark that reproduces the prototype table against the real evaluator, built in Release and timed consistently, as described in the [FlowFX benchmarking approach](vector_filter_flowfx_optimisations.md#benchmarking--verification).  Record the results here before Phase 2 starts.  If the factored path is not at least twice as fast as the cached general path, revisit D2 before building the class.

### Phase 2: Core class

- TDL: the `GBM` and `GBF` enums and `klass('GaborFX', { base='FilterEffect', src='classes/filter_gabor.cpp', output='classes/filter_gabor_def.c', extended=true, references={ 'GBM', 'GBF', 'FLP', 'MCH', 'VSF', 'FOM' } })`.  Regenerate with `cmake --build --preset agents-headers`.
- Registration:
  - `clGaborFX` and `init_gaborfx()` in `filter.h`.
  - The include in `filter.cpp`.
  - `MODInit()` and `MODExpunge()` in `filter_module.cpp`.
  - A `CLASSID::GABORFX` case in `describe_filter_operation()` that returns a `GENERATOR` with `RGBA8` or `SCALAR_F32` format according to `OutputMode`.
- Implementation: `GABOR`, `PHASE` and `AMPLITUDE` modes with fixed `Angle`, `AngleJitter`, `WavelengthJitter`, `Phase`, `OriginX`/`OriginY`, `PeriodX`/`PeriodY`, `IMAGE` and `HEIGHT` output, colour ramps, banded threading, the output bitmap cache, and setter validation for finite values and the ranges above.
- Flute test `src/filter/tests/test_filter_gabor.tiri`, registered as `flute_test(filter_gabor ...)`:
  - Defaults and setter validation.
  - Output formats.
  - Clip invariance: a partial redraw matches the corresponding pixels of a full draw.
  - Seamless tiling at `PeriodX = PeriodY = 100%`.
  - Orientation: gradient energy across `Angle` far exceeds the energy along it at 0°, 30° and 90°.
  - `AngleJitter = 90` gives no dominant direction.

### Phase 3: Phasor mode

- `PHASOR` with `Profile`, `StripeWidth` and analytic profile anti-aliasing.
- Tests:
  - Each `FLP` profile at the crest, the trough and `StripeWidth` boundaries.
  - The mean of `COSINE` output is 0.5 ± 0.02, and its histogram spans [0, 1].
  - `FLAT` with `StripeWidth = 0.5` covers 50% ± 2% of the area.
  - Edges stay within one pixel of anti-aliasing width when `Angle` is rotated.

### Phase 4: Fields and parameter maps

- Move `flow_direction_field` into `flow_field.h`.  Add the `Field` named input, `FieldMode`, `FieldFilter`, `FieldType`, `FieldChannel` and `FieldStrength`.
- Parameter-map descriptors (`glGaborParams`): `Angle`, `Wavelength` and `WavelengthJitter` at `POINT` cadence, sampled once per impulse; `Phase` at `PIXEL` cadence.
- Tests:
  - Radial `VECTOR` directions give radial stripes. Tangential directions give concentric stripes (D4).
  - A `FlowFX` `DIRECTION` field produces stripes whose local orientation follows the field.
  - `ANGLE` input from an RGBA8 channel works.
  - Mapped `Phase` shifts stripes without moving singularities.
  - The factored path is selected only when no jitter, field or map is active.  Check this with a debug counter or by comparing timings.

### Phase 5: SVG, documentation and showcase

- Implemented `xvg:feGabor` in the Kōtuku SVG namespace. The parser accepts the planned attributes, gradient stops and `xvg:param` children. Field references resolve to earlier results or standard SVG inputs.
- The primitive writer in `filter_gabor.cpp` uses the shared XML formatters. The graph writer in `filter_class.cpp` binds the field and parameter sources. Round-trip coverage in `svg_filter_primitives` checks a signed 64-bit seed, mixed fixed and percentage lengths, invalid paired values, default omission, colour ramps, and pixel equality after saving the document.
- Added the embedded field and SVG element references and regenerated the API XML. The [class index](vector_filter_classes.md) covers GaborFX, FlowFX and WeaveFX.
- The [SVG showcase](../../src/svg/tests/filters/gabor.svg) contains six panels. A TurbulenceFX angle field steers the wood figure, LightingFX shades the sand height, and a tangential vector field shapes the fingerprint. The remaining panels demonstrate isotropic grain, brushed metal and flat-profile stripes. The `svg_output` suite checks the rendered image.
- The [Tiri example](../../examples/gabor.tiri) renders a coloured phasor texture to PNG and accepts an `output` path.

### Phase 6: Performance and filtering

GABOR convolves the Gaussian kernel with a screen-space Gaussian of standard deviation 0.5 pixel. The inverse draw transform defines the pixel covariance in primitive space. In its principal axes, the convolution broadens the window, rescales the carrier wave vector and attenuates each impulse. The finite-support renderer reapplies its shifted taper to the broadened Gaussian. This last step approximates convolution at the original truncation boundary. The lattice and field-input margins cover the broadened support. PHASOR integrates its profile across the local phase footprint, including phase-map gradients, then smoothly fades to the profile mean between three and two device pixels per cycle.

A 1,025-entry exponential table with a local cubic expansion replaces the per-impulse exponential. The SSE2 fixed-carrier path processes two impulses at once. Other architectures, variable carriers and phase-derivative evaluation use the scalar table. The following measurements isolate kernel evaluation with footprint filtering disabled. The 512 × 512 wall times are the best of five single-thread runs. The instruction counts cover the entire 96 × 96 benchmark process under Callgrind 3.24. All three checksums agree to nine decimal places at each size.

| Fixed-carrier evaluator | 512 × 512 wall time | 96 × 96 instructions |
|---|---:|---:|
| Previous scalar exponential | 98.37 ms | 37,557,095 |
| Scalar table | 86.71 ms | 23,414,724 |
| Two-lane SSE2 table | 62.41 ms | 21,273,634 |

The domain-anchored bicubic envelope experiment used a 256 × 256 image, radius 24, spacing 6, density 32 and seed 42. Direct and coarse evaluation took 14.94 ms and 3.35 ms respectively (best of three). In 8-bit levels, the Gabor error was 0.56 RMS and 2.77 peak. For the cosine phasor profile it was 2.21 RMS and 129.03 peak before pixel filtering. The peak phase error near an envelope zero exceeds the visibility criterion, so the renderer evaluates the envelope directly. The [standalone benchmark](../../src/filter/tests/bench_filter_gabor.cpp) accepts `envelope` for this experiment and `kernel 96` or `kernel 512` for kernel profiling.

The [draw benchmark](../../src/filter/tests/bench_filter_gabor.tiri) uses the normal headless VectorScene draw, a 1024 × 1024 RGBA8 surface, sRGB, the default 4% wavelength and density 32. Each number is the best of five seed changes after a warm-up draw, so the image cache cannot satisfy the benchmark. The field workload includes rendering a single-octave TurbulenceFX angle map. The measurements used the CMake Release build with GCC 14.2, `-O3 -DNDEBUG`, on an AMD EPYC 9V74 Linux host with a four-CPU quota.

| Workload | Draw time |
|---|---:|
| Default GABOR | 109.5 ms |
| Fixed-carrier PHASOR | 136.6 ms |
| Isotropic GABOR, 90° angle jitter | 377.0 ms |
| Field-driven PHASOR | 417.3 ms |

Native tests compare the Gaussian convolution to numerical quadrature under shear, verify directional attenuation, and check filtered general and fixed carriers across tile boundaries. A headless image test checks the output mean for subpixel Gabor noise and quarter-width flat phasor stripes.

## Verification

- **Determinism and clip invariance:** a partial redraw of any sub-rectangle matches a full draw exactly, in every `Mode`, with fields and maps.
- **Statistics:** the σ of `GABOR` output is within 5% of the closed form.  The mean of `PHASOR` output matches the profile's mean (`flow_fold_mean()`).
- **Periodicity:** the left and right, and top and bottom, edges of a periodic tile agree within float tolerance, including with `AngleJitter`.
- **Formats:** `HEIGHT` output feeds `LightingFX` and `GradientMapFX`.  The output is correct in both linear RGB and sRGB filters.
- **Performance:** Release timings for a 1024 × 1024 draw on four workloads are recorded in this plan:
  1. Default `GABOR`.
  2. `PHASOR` on the factored path.
  3. Isotropic (`AngleJitter = 90`).
  4. Field-driven `PHASOR`.
- **Regressions:** `ctest --preset agents -L filter`, `-R filter_unit_tests`, and the SVG suites (`svg_output`, `svg_filter_primitives`).

## Risks and limitations

- **Cost.**  Even when cached, each pixel sums about `9 × Density / π` impulses, roughly 90 at the default.  This is one to two orders of magnitude more expensive than `TurbulenceFX`.  Constant orientation allows the carrier to be factored. Lowering `Density` reduces per-pixel work across all modes. Static image results are cached.
- **Singularities.**  Phasor stripes fork and end wherever `|S|` approaches zero.  This is inherent to the method and often desirable, but users wanting perfectly continuous stripes must drive orientation from a smooth field and accept that some defects remain.  `AMPLITUDE` lets them mask the defects.
- **Small kernels.**  A short `Wavelength` combined with low `KernelCycles` over a large region produces many cells.  The cell and impulse limits fail the draw rather than silently reducing density.
- **Field margin.**  With D6, impulses near the edge of a field input read the field's edge mode, which can bend stripes near the border of a field that does not extend beyond the drawn area.

## Future work

- Gabor noise by example (Galerne, Lagae, Lefebvre and Drettakis, SIGGRAPH 2012): fit a weighted set of bands to the power spectrum of a sample image.
- Analytic phase gradients, to output the local stripe direction as `VECTOR_F32` for chaining into `FlowFX`, and analytic normals for lighting.
- Several bands in one effect, as a list of `{ Wavelength, Angle, Weight }` records, without stacking effects.

## Progress

- 2 December 2026: compared the design options with `TurbulenceFX`, `CellularFX` and `FlowFX`.  Prototyped and benchmarked naive and factored Gabor and phasor evaluation outside the module (results above).  Drafted this plan.  No module code has been written.

- 5 December 2026: implemented the cached evaluator, shared the cellular hash functions and registered the
  native `filter:gabor` suite. Periodic cells use their actual area to preserve density when shortened.
- 5 December 2026: implemented the `GaborFX` generator with Gabor, phase and amplitude outputs. The checkout
  compiles filter classes as separate sources, so the class is registered in the filter CMake source list.
  The filter-labelled regression run passed all 29 tests. Both SVG regression suites passed. The Gabor Flute
  tests cover clipped and tiled redraws, orientation and isotropy, phase rotation, image caching, resource
  limits and scalar consumers.

- 5 December 2026: implemented `PHASOR`, all five `FLP` profiles and `StripeWidth` in image and height output.
  The renderer integrates the profile over one device pixel along the local phase gradient. Differentiating
  the complex sum accounts for jitter and interference on both evaluation paths. At a zero of the complex
  sum, where phase is undefined, the renderer uses the period mean. On the fixed-seed 64 × 64 test
  image, the cosine mean was 0.4980 with pixel levels 0–255, and half-width flat stripes covered
  49.78% of pixels at the half-height threshold.

- 5 December 2026: implemented vector and angle fields and all four parameter maps. FlowFX and GaborFX share
  the runtime map decoder in `classes/flow_direction_field.h`, alongside the pipeline-independent `flow_field.h`
  mathematics. Repeated impulses sample their original tile's point controls. Phase is sampled at the output
  pixel, and its local slope contributes to phasor anti-aliasing. Draws with live inputs bypass bitmap reuse.
  The integration suite covers both orientations in D4, including a tangential FlowFX direction field, angle
  channels, changing producers, spatially varying point maps, periodicity, mapped phase and clipped redraws.
  A phase-only map preserves carrier factoring. In a Debug timing check (best of eight 192 × 192 draws,
  density 64, changing seed), fixed controls took 76 ms, a phase map 68 ms, a constant angle map 137 ms,
  an external angle field 150 ms and angle jitter 88 ms. These timings include draw and map preparation.

### Phase 1 Release measurements, 5 December 2026

Single thread on AMD EPYC 9V74 80-Core Processor, GCC 14.2.0 with `-std=c++20 -DNDEBUG -O2 -march=native`.
Best of five 512 × 512 draws including cache construction. Wavelength 16, radius 19.5, density 63, seed 42.
The phase column measures phase extraction from the complex sum. The benchmark source is
`src/filter/tests/bench_filter_gabor.cpp`.

| Impulses | Gabor | Phase | Gabor factored | Phase factored |
| --- | ---: | ---: | ---: | ---: |
| Per pixel | 1281.4 ms | 1286.5 ms | 1356.1 ms | 1393.7 ms |
| Cached | 692.2 ms | 701.0 ms | 210.7 ms | 221.2 ms |

Cached factoring accelerates the two outputs by 3.29× and 3.17× respectively, clearing the Phase 2 gate.

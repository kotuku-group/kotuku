# HalftoneFX Implementation Plan

Date: 30 November 2026.  Status: Phases 1 through 4 implemented and verified. Phase 5 remains optional.

## Purpose

`HalftoneFX` converts its input into a screen of discrete dots whose size, and optionally colour, follow the tone of the input under each lattice cell.  It covers classic amplitude-modulated (AM) print screens, pop-art dot patterns, line screens, pixelation by squares, triangles or hexagons, and decorative radial or swirled grids.  The output is either a colour image or a scalar dot-coverage field.  The coverage field can drive `LightingFX` to emboss the dots, or serve as a mask.

The feature set is modelled on the [Vector Halftone Maker](https://halftone.xoihazard.com/) (build of 14 December 2025).  Its controls were catalogued from the page and its published settings object.  That site's code may not be reproduced, so none of it is used here: the algorithms below are designed for the Filter pipeline.  The site exports SVG dots, whereas a filter effect produces raster output, so vector export of the dots is out of scope (see D2).

## Reference feature survey

The table maps each control on the reference site to the proposed treatment.

| Site control (default, range) | Behaviour on the site | Proposed treatment |
| --- | --- | --- |
| Grid type: Square, Hexagonal, Radial | Lattice of dot centres, generated in rings outwards from the canvas centre. | `Lattice`: `SQUARE`, `HEXAGONAL`, `RADIAL`, plus `TRIANGULAR` for exact triangle pixelation. |
| Space (15, 3–100 px) | Lattice pitch. | `Spacing` (UNIT). |
| Angle (0, −60–60°) | Lattice rotation. | `Angle` (unrestricted). |
| Swirl (0) | Each ring rotates by `swirl × 2π × (1 − ring / ringCount)`, which twists the grid around the centre. | `Swirl` and `SwirlRadius`, defined continuously over radius (D8). |
| Radius (1, 0–1) | Limits the number of rings, cropping the grid to a square, hexagonal or circular patch. | Not adopted: crop with the primitive subregion or a mask.  The radial lattice is unbounded. |
| Channel: None, Luminance, R, G, B, Alpha, C, M, Y, Black (Black) | Scalar tone sampled per point.  C/M/Y/Black are inverted R/G/B/luminance. | `Channel` (existing `MCH`) plus `Polarity` (D5). |
| Blur (5), Clamp min/max (0.05/0.95), Gamma (1) | Pre-processing of the source before sampling. | Area-averaged sampling replaces the blur (D6).  `InputMin`, `InputMax` and `Gamma` are included (D7). |
| Invert | Reverses the tone. | Covered by `Polarity`. |
| Clip min/max (0/1) | Omits dots whose tone is outside the range. | `ThresholdMin` and `ThresholdMax`. |
| Sawtooth, Triangle Wave, Depth | Banding and posterisation of the tone. | Not built in.  Shape the optional `ToneMap` input with `MathFX` or `RemapFX` (D7). |
| Shape: Circle, Incircle (Hex/Square), Triangle, Square, Hexagon, Hexagram | Drawn dot shape.  The incircle variants are circles sized to the cell. | `Shape`: `CIRCLE`, `SQUARE`, `DIAMOND`, `TRIANGLE`, `HEXAGON`, `HEXAGRAM`, `LINE`, `CELL`.  Incircle sizes come from `DotScale`. |
| Scale (1, 0.1–9) | Dot size multiplier.  Values above 1 overlap neighbours. | `DotScale`, limited to 0–9 so that the sampling reach stays finite. |
| Angle (0, −90–90°) | Dot rotation, added to the grid angle. | `DotAngle`. |
| Strength (1, 0–1) | `radius = (1 − (1 − tone) × strength) × space / 2 × scale`.  Zero gives uniform dots. | `Modulation`, with `ToneResponse` choosing radius or area proportionality (D4). |
| Outline, line width (0.75) | Stroke instead of fill. | `StrokeWidth`.  Zero fills the dot. |
| Foreground, Background (#000, #fff), Transparent BG | Ink and paper colours. | `InkColour` and `PaperColour`.  Paper defaults to transparent (D9). |
| Alpha (1) | Dot opacity; overlapping dots accumulate. | `Opacity`. |
| Shade (0) | Dot colour moves from foreground towards background by `shade × (1 − tone)`. | `Shade`. |
| Use original colour | Dot takes the sampled colour.  With zero strength this is pixelation. | `ColourSource = SAMPLE`. |
| Sort: None, Radius, X, Y, Type; Reverse | Draw order of overlapping dots. | `Order`: `LATTICE`, `LARGEST_FIRST`, `SMALLEST_FIRST`.  X/Y order is not adopted. |
| Decompose (3 channels and colours) | Lattice points are split into two or three interleaved classes (square parity, hexagonal `(q − r) mod 3`, radial index mod 3), each with its own channel and colour. | Deferred to Phase 5 as `Inks` (D1). |
| Noise: scale, strength, displace, offset | Simplex-noise displacement of drawn dot positions; tone is sampled before the displacement. | `DotOffsetX`/`DotOffsetY`, driven by parameter maps from `TurbulenceFX` (D10). |
| Pixelate presets (square, triangle, hexagon) | Zero strength, cell-filling shape, shade or original colour. | `Shape = CELL` with `Modulation = 0`, rendered as an exact partition (D3). |

## Proposed interface

`HalftoneFX` derives from `FilterEffect`.  It is a `SINGLE`-input effect whose ordinary `Input` supplies the image to be screened.  The default source type is the previous effect, as for other processing effects.  Tone is read from `Input` unless the optional `ToneMap` named input is bound.

All lengths are primitive units.  Percentages in `Spacing`, `StrokeWidth`, `SwirlRadius` and the dot offsets refer to the normalised diagonal of the filter region; percentages in `OriginX` and `OriginY` refer to its width and height, as in `PavingFX`.  Angles are degrees, clockwise.

### Fields

| Field | Type; default | Description |
| --- | --- | --- |
| `Lattice` | `HTL`; `SQUARE` | Selects the arrangement of dot centres: `SQUARE`, `HEXAGONAL`, `TRIANGULAR` or `RADIAL`. |
| `Spacing` | UNIT; `1.5%` | Sets the distance between neighbouring dot centres, or between rings for `RADIAL`. |
| `OriginX`, `OriginY` | UNIT; `50%` | Positions the lattice origin, which is also the centre of `RADIAL` rings and of `Swirl` (D8). |
| `Angle` | DOUBLE; `0` | Rotates the lattice about its origin. |
| `Swirl` | DOUBLE; `0` | Sets the extra rotation at the origin in turns, falling linearly to zero at `SwirlRadius`. |
| `SwirlRadius` | UNIT; `50%` | Sets the radius at which the swirl rotation reaches zero. |
| `Channel` | `MCH`; `LUMINANCE` | Selects the RGBA8 component read as tone.  Ignored for numerical tone input. |
| `Polarity` | `HTP`; `DARK` | `DARK` gives large dots in dark areas (ink on paper); `LIGHT` gives large dots in bright areas. |
| `InputMin`, `InputMax` | DOUBLE; `0`, `1` | Linearly stretch the sampled value before polarity is applied; values outside are clamped. |
| `Gamma` | DOUBLE; `1` | Raises the normalised tone to this power, which compensates for dot gain. |
| `ThresholdMin`, `ThresholdMax` | DOUBLE; `0`, `1` | Omit the dot of any cell whose final tone lies outside this range. |
| `SampleMode` | `HTA`; `AREA` | `AREA` averages the input over each cell's footprint; `POINT` samples bilinearly at the cell centre. |
| `Shape` | `HTD`; `CIRCLE` | Selects the dot shape (see below). |
| `DotScale` | DOUBLE; `1` | Scales the largest dot relative to its cell.  Range 0–9; 1 fits the shape's nominal size to the cell. |
| `DotAngle` | DOUBLE; `0` | Rotates each dot, in addition to the lattice angle and any swirl. |
| `Modulation` | DOUBLE; `1` | Sets how far tone controls dot size, from uniform dots at 0 to fully tone-driven at 1. |
| `ToneResponse` | `HTR`; `AREA` | `AREA` makes dot area proportional to tone; `RADIUS` makes the radius proportional, as on the reference site. |
| `StrokeWidth` | UNIT; `0` | Draws dot outlines of this width.  Zero fills the dots. |
| `DotOffsetX`, `DotOffsetY` | UNIT; `0` | Displace each drawn dot without moving the point where its tone was sampled. |
| `InkColour` | FRGB; black | Colours the dots when `ColourSource` is `INK`. |
| `PaperColour` | FRGB; transparent | Fills the region beneath the dots. |
| `ColourSource` | `HTC`; `INK` | `INK` uses `InkColour`; `SAMPLE` uses the cell's averaged input colour. |
| `Shade` | DOUBLE; `0` | Mixes each dot's colour towards `PaperColour` by `Shade × (1 − tone)`. |
| `Opacity` | DOUBLE; `1` | Multiplies dot opacity.  Overlapping translucent dots accumulate. |
| `Order` | `HTO`; `LATTICE` | Orders overlapping dots: lattice order, largest first, or smallest first. |
| `OutputMode` | `FOM`; `IMAGE` | `IMAGE` gives RGBA8 colour; `HEIGHT` gives dot coverage as `SCALAR_F32`. |
| `ToneMap` | Named input; unset | Optional scalar field, or an RGBA8 image read through `Channel`, that supplies tone in place of `Input`. |

Mappable controls (`filter_param_cadence::POINT`, evaluated once at each cell centre): `DotScale`, `DotAngle`, `Modulation`, `DotOffsetX`, `DotOffsetY`, `Shade` and `Opacity`.  `Spacing` and `Angle` are not mappable, so the lattice stays coherent.

### Enumerations

None of these prefixes is declared in any `.tdl` file in the repository (checked 30 November 2026).

- `HTL` lattice: `SQUARE`, `HEXAGONAL` (pointy-top axial grid), `TRIANGULAR` (alternating up and down triangles; dot centres at the triangle centroids), `RADIAL` (one dot at the origin, then `6k` dots evenly spaced on ring `k`, with odd rings offset by half a step).
- `HTD` shape: `CIRCLE`, `SQUARE`, `DIAMOND`, `TRIANGLE`, `HEXAGON`, `HEXAGRAM`, `LINE` (a bar across the cell, parallel to the lattice X axis, whose width follows tone; this is the classic line screen), and `CELL` (the lattice's own cell polygon: a square, hexagon or triangle).  `RADIAL` has no regular cell, so `CELL` falls back to `CIRCLE` there and logs a warning once.
- `HTP` polarity: `DARK`, `LIGHT`.
- `HTA` sampling: `AREA`, `POINT`.
- `HTR` tone response: `AREA`, `RADIUS`.
- `HTC` colour source: `INK`, `SAMPLE`.
- `HTO` order: `LATTICE`, `LARGEST_FIRST`, `SMALLEST_FIRST`.

### Tone and size formulas

For each cell:

1. Sample the input at the cell centre after `Swirl` but before the dot offsets.  The sample is premultiplied RGBA (or a scalar), averaged over the footprint under `AREA` sampling.
2. `v` = the `Channel` component of the straight colour, or the scalar value.  `LUMINANCE` uses the existing `MCH` definition: stored values weighted 0.2126, 0.7152 and 0.0722.
3. `v = clamp((v − InputMin) / (InputMax − InputMin), 0, 1)`.  Equal endpoints are rejected, as in `GradientMapFX`.
4. `t = (Polarity = DARK) ? 1 − v : v`.  Then `t = t^Gamma`, and `t = t × coverage`, where coverage is the averaged alpha.  Transparent input therefore produces no dots in either polarity.  A scalar `ToneMap` has coverage 1.
5. If `t < ThresholdMin` or `t > ThresholdMax`, the cell draws nothing.
6. `f = (ToneResponse = AREA) ? sqrt(t) : t`, and `size = DotScale × (1 − (1 − f) × Modulation)`.  The shape is drawn at `size` times its nominal size, where the nominal size fits the shape to its cell (a circle's diameter equals `Spacing`).

Under `AREA`, dot area is proportional to tone, not equal to it.  For example, a circle at `DotScale = 1` on a square lattice covers at most π/4 of its cell.  The documentation must say so.  Exact print-style tone reproduction needs merging dot (spot) functions and is listed under Future work.

## Rendering design

Rendering is dot-major: each dot is enumerated and rasterised in turn, rather than each output pixel searching for nearby dots.  Overlap, swirl, offsets and the radial lattice then need no inverse search.

1. **Geometry.**  Resolve units against the filter region in primitive units, as `PAVINGFX_Draw` does.  Compose lattice space → primitive units → client user space (`Render->Transform`) → local device pixels.  Swirl is a rotation of each lattice point about the origin by `Swirl × 360° × max(0, 1 − r / SwirlRadius)`.  The distance `r` is unchanged by the rotation, so the inverse is exact.
2. **Cell enumeration.**  Expand the target clip by the largest possible dot extent: the shape's circumradius at `DotScale` (or the mapped maximum), plus half the stroke width, plus the largest offset (from `param_range_bounds()`).  Map the expanded rectangle into lattice space and enumerate the lattice indices that cover it.  With swirl, inverse-map densely sampled boundary points (the inverse is exact) and pad by one cell.  `RADIAL` enumerates the rings between the minimum and maximum distance of the rectangle from the origin.
3. **Per-cell evaluation.**  Sample tone and colour, evaluate parameter maps at the cell centre, and store a compact record: device-space centre, size, rotation, colour, lattice key.  Drop cells that are culled or have zero size.  `AREA` sampling integrates the input pixels inside the device-space bounding box of the cell's inscribed disc (the ellipse's box under anisotropic transforms).  It reads `Valid` pixels only and averages premultiplied values in the effect's colour space.  The cost is about one read per input pixel per cell overlap, so no summed-area table or full-region blur is needed.
4. **Ordering.**  Sort the records by the `Order` key, breaking ties by lattice key.  The key is a property of the cell alone, so a partial redraw composites its subset in the same relative order as a full draw.  This preserves the module's clip-invariance property (see `PavingFX`).
5. **Rasterisation.**  Split the target into row bands on `BS::thread_pool`, as `PavingFX` does.  Each band walks the sorted records that intersect it and composites them with premultiplied OVER into a float band buffer.  Coverage is analytic: evaluate the shape's signed distance at the pixel centre in dot space, then `coverage = clamp(0.5 − d / w, 0, 1)`, where `w` is the pixel footprint in dot units derived from the local transform scale.  Strokes use `|d| − StrokeWidth / 2`.  Finally composite the band over `PaperColour` and encode to RGBA8, or write coverage as floats for `HEIGHT`.
6. **Exact tessellation (pixelation).**  Shapes that tile their lattice (`CELL` with `DotScale = 1`, `Modulation = 0`, no swirl, offsets or stroke) would show conflation seams under OVER: two half-covered edge pixels combine to 75%, letting the paper show through.  These are rendered as a partition instead: each pixel takes a coverage-weighted sum of the cells containing a 4×4 grid of subsamples, and the weights sum to one.
7. **Sampling contract.**  The class has a `sampling()` method returning `filter_access::BOUNDED`.  Its device-pixel reach is the largest dot extent plus the `AREA` footprint radius plus the largest offset, scaled by `uniform_scale()`.  Add a `CLASSID::HALFTONEFX` case to `describe_filter_operation()`: `SINGLE`, image primary, and an RGBA8 or SCALAR_F32 format according to `OutputMode`.  The float band buffers are charged to `MAX_FILTER_SURFACE_BYTES` through the working-surface path.

## Decisions requiring approval

- **D1. One screen per effect.**  CMYK and other multi-ink screens are built by stacking effects: four `HalftoneFX` with `RED`, `GREEN`, `BLUE` and `LUMINANCE` channels, `DARK` polarity, angles 15°, 75°, 0° and 45°, and cyan, magenta, yellow and black inks, combined with `CompositeFX` `MULTIPLY` over a white `FloodFX`.  This composes better than a built-in ink table.  The site's interleaved "decompose" mode, where inks share one lattice, cannot be built that way, so it is a separate later phase (`Inks`).
- **D2. Raster only.**  The site's SVG export of dot primitives is out of scope for a filter.  If vector dots are wanted later, the lattice and tone code can be shared with a separate vector generator.
- **D3. Partition rendering for exact tessellations** (step 6), rather than accepting seams or supersampling every case.
- **D4. `ToneResponse` defaults to `AREA`.**  This gives better tonal fidelity than the site's linear radius; `RADIUS` reproduces the site.
- **D5. `Polarity` instead of new channel names.**  This reuses `MCH` and covers all nine of the site's channels (for example, Cyan is `RED` with `DARK`, and Black is `LUMINANCE` with `DARK`).  The naive CMY (one minus RGB) matches the site.  Proper separation with under-colour removal belongs to `ChannelFX` (class 14).
- **D6. Area-averaged sampling replaces a pre-blur.**  It is the correct anti-aliasing filter for cell sampling, and needs no extra pass.  `POINT` plus an upstream `BlurFX` reproduces the site.
- **D7. Built-in `InputMin`, `InputMax` and `Gamma`.**  The [class plan](vector_filter_classes.md#implementation-boundaries-and-completion-criteria) prefers existing effects for tone curves.  The exception is justified because an upstream `RemapFX` on `Input` would also alter the colours used by `ColourSource = SAMPLE`.  Banding and posterisation remain upstream, on the `ToneMap` input.  If you prefer strict adherence, drop all three and rely on `ToneMap`.
- **D8. `OriginX`/`OriginY` default to the region centre**, departing from the shared convention that origins default to the region origin.  The centre is where `RADIAL` and `Swirl` are useful, and it matches the reference site.  Swirl is defined over continuous radius rather than per ring, so that it is well defined for every lattice.
- **D9. `PaperColour` defaults to transparent**, so that the result is a dot layer ready for compositing.  The site defaults to white.
- **D10. Displacement through parameter maps** rather than a built-in noise generator.  Bind `DotOffsetX`/`DotOffsetY` to `TurbulenceFX` or `CellularFX` outputs.  The binding range supplies the reach bound.  A built-in `Jitter` with a `Seed`, as in `CellularFX`, is the alternative if a one-step random scatter is wanted.

## Phases

### Phase 1: Core screen

- TDL: the `HTL`, `HTD`, `HTP`, `HTA`, `HTR`, `HTC` and `HTO` enums, and `klass('HalftoneFX', { base='FilterEffect', src='classes/filter_halftone.cpp', output='classes/filter_halftone_def.c', extended=true, ... })` with its struct and enum fields.  Regenerate with `cmake --build --preset agents-headers`.
- Registration: `extern` and `init_halftonefx()` in `filter.h`, the include in `filter.cpp`, `MODInit()`/`MODExpunge()` in `filter_module.cpp`, the `describe_filter_operation()` case, and a `CMakeLists.txt` entry if the class sources are listed.
- Implementation: `SQUARE` and `HEXAGONAL` lattices; `CIRCLE`, `SQUARE` and `DIAMOND` shapes; tone steps 1–6; `AREA` and `POINT` sampling; `InkColour`, `PaperColour`, `Opacity`, `Order`; `IMAGE` and `HEIGHT` output; analytic anti-aliasing; banded threading; field validation in the setters (finite values, `DotScale` from 0 to 9, positive `Spacing`).
- Tests: C++ unit tests `filter:halftone` (lattice enumeration covers a clip with no gaps or duplicates; tone formulas; coverage of a known disc; ordering) and the Flute test `src/filter/tests/test_filter_halftone.tiri`, registered as `filter_halftone`.

### Phase 2: Shapes, colour and pixelation

- `TRIANGULAR` and `RADIAL` lattices; `TRIANGLE`, `HEXAGON`, `HEXAGRAM`, `LINE` and `CELL` shapes.
- `ColourSource = SAMPLE`, `Shade`, `StrokeWidth`, `ThresholdMin`/`ThresholdMax`.
- Partition rendering for exact tessellations (D3).

### Phase 3: Distortion and inputs

- `Swirl`/`SwirlRadius` with exact inverse-mapped enumeration.
- `DotOffsetX`/`DotOffsetY` and the parameter-map descriptors (`glHalftoneParams`), with reach from `param_range_bounds()`.
- The `ToneMap` named input (`filter_named_input`, `SCALAR_MAP`, optional, `ContributesRegion = false`) sampled at cell centres.

### Phase 4: SVG, documentation and showcase

- `<xvg:feHalftone>` in `src/svg/svg.cpp` (element hashes and the `xvg:` mapping) and `src/svg/parser.cpp`, with `xvg:param` support.  Attributes: `lattice`, `spacing`, `origin`, `angle`, `swirl`, `swirlRadius`, `channel`, `polarity`, `inputMin`, `inputMax`, `gamma`, `threshold`, `sampleMode`, `shape`, `dotScale`, `dotAngle`, `modulation`, `toneResponse`, `strokeWidth`, `dotOffset`, `inkColor`, `paperColor`, `colorSource`, `shade`, `opacity`, `order`, `outputMode`, `toneMap`.
- `XMLDef`/`EffectXML` export through `filter_xml.cpp`, mirroring `paving_xml()`, with round-trip tests in `svg_filter_primitives`.
- The element reference in `src/svg/class_svg.cpp`, embedded class and field documentation, and regenerated XML docs.
- Showcase `src/svg/tests/filters/halftone.svg`, covered by `svg_output`: mono AM screen, CMYK stack (D1), line screen, hexagon pixelation, swirled radial grid, and dots embossed through `LightingFX`.  Add an example script to `examples/`.
- Add `HalftoneFX` to [vector_filter_classes.md](vector_filter_classes.md) as class 15, linking to this plan.

### Phase 5 (optional): Interleaved inks and refinements

- `Inks`: up to three `{ Channel, Polarity, Colour }` records assigned by sublattice class.  The classes are square parity, hexagonal `(q − r) mod 3`, triangular orientation, and radial index mod 3.  This reproduces the site's "decompose" mode.
- A small-cell fallback: when `Spacing` falls below about 1.5 device pixels, blend towards the cell's average colour so that zoomed-out screens do not alias into moiré.

## Verification

- **Determinism and clip invariance:** a partial redraw of a sub-rectangle matches the same pixels of a full draw exactly, including overlapping dots under every `Order`, with swirl and with mapped offsets.
- **Identity and limits:** tone 0 gives no dots, leaving only paper; `Modulation = 0` gives uniform dots; transparent input gives no dots under either polarity; `ThresholdMin > ThresholdMax` and `InputMin = InputMax` are rejected.
- **Tone response:** on flat grey fields, mean coverage is `t × k_shape` under `AREA` and follows `t²` scaling under `RADIUS`, within quantisation tolerance.  Here `k_shape` is the shape's coverage at full size (π/4 for a circle on a square lattice).
- **Geometry:** dot centres land on the expected lattice points at 0°, 15° and 45° and under a rotated or skewed client; `RADIAL` ring counts are correct; `CELL` pixelation has no seams (every pixel's alpha equals the paper-free alpha).
- **Formats:** `HEIGHT` output feeds `LightingFX`; RGBA8 and `SCALAR_F32` `ToneMap` inputs both work; linear-RGB colour space averaging is correct.
- **Regressions:** `ctest --preset agents -L filter` and the SVG suites (`svg_output`, `svg_filter_primitives`).

## Risks and limitations

- **Moiré.**  Any regular screen beats against regular detail in the source and against the device pixel grid.  `AREA` sampling removes source aliasing, but screens finer than about two device pixels per cell will still alias until the Phase 5 fallback lands.  The documentation should recommend a spacing of at least four device pixels.
- **Overdraw cost.**  Work grows with `DotScale²`, because each pixel is covered by roughly `DotScale²` dots.  The 0–9 limit bounds it; at 9 a pixel sees about 81 dots.
- **Anisotropic transforms.**  The anti-aliasing footprint and the `AREA` footprint use a uniform scale and a bounding-box approximation.  Under strong skew the edges are slightly soft or hard, and averaging is slightly wider than the cell.
- **Coverage is not tone.**  As noted above, `AREA` makes coverage proportional to tone up to the shape's touching point.  Users expecting print-accurate 0–100% coverage need spot functions (Future work).

## Future work

- PostScript-style spot functions (Euclidean, round, elliptical) evaluated as a threshold field.  These give merging dots and exact 0–100% coverage, and could be a `Method` alternative to drawn shapes.
- Frequency-modulated (stochastic) screening and error diffusion: a different algorithm family that belongs in a separate class.
- Vector dot generation for SVG export (D2).

## Progress

- 30 November 2026: Surveyed the reference site's controls and the Filter module conventions (`PavingFX`, `GradientMapFX`, `describe_filter_operation()`, parameter maps, named inputs).  Drafted this plan.  No code has been written.

- 5 December 2026: Implemented the Phase 1 square and hexagonal screens, circle, square and diamond dots, area and point sampling, tone controls, and RGBA8 and scalar coverage output. Registered HalftoneFX as a separately compiled class using the Filter module’s CMake layout. Regenerated the Filter and class registry bindings. Added the `filter:halftone` native suite and `filter_halftone` Flute suite. All 25 Filter suites and both SVG regression suites passed in the installed Debug build.

- Implemented Phase 2 on 5 December 2026. Added the triangular and radial lattices, triangle, hexagon, hexagram, line and cell shapes, sampled colour, shading, outlines and tone thresholds. Line screens hold bar length constant as tone changes the thickness. Sampled colour preserves input alpha. Aligned, unmodulated cell pixelation partitions each pixel across 16 subsamples, preserving opacity across cell boundaries. The installed Debug build passed all 25 Filter suites and both SVG regression suites.

- Implemented Phase 3 on 5 December 2026. Swirl uses the inverse rotation at each radius to enumerate cells under clipping. Added primitive-axis dot offsets and all seven per-cell parameter maps, with sampling reach from the mapped ranges. ToneMap reads scalar or RGBA8 tone at the swirled cell centre before displacement. Sampled dot colour still comes from Input. The installed Debug build passed all 25 Filter suites and both SVG regression suites, including clipped redraws with mapped offsets and dots displaced into view from off-page.

- Implemented Phase 4 on 5 December 2026. Added `xvg:feHalftone`, its SVG controls, `toneMap` and `xvg:param` bindings, and XML export through `XMLDef` and `EffectXML`. The round-trip tests cover SVG save and reload with identical graph markup and pixels. Regenerated the API reference and added the six-panel showcase, the Tiri PNG example and the class 15 entry. The installed Debug build passed all 25 Filter and nine SVG suites.

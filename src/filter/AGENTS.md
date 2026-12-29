# Filter Module - Agent Primer

This folder contains the Filter module.  It implements `VectorFilter`, the `FilterEffect` base class, `FilterCurve` and
effects such as `BlurFX`, `LightingFX` and `IsoLineFX`.  This primer tells you how the module fits
together, which files to open for a given task, and which rules the code relies on, so that you only need to read the
specific source you are changing.

Before you change anything here, load the skills that apply: `cpp-programming` for C++, `tiri-programming` and `flute-testing` for tests, and `doc-enhancer` for the embedded API documentation.

## What the module does

A `VectorFilter` is an SVG-style filter pipeline.  It is owned by a `VectorScene`, registered with `scene.mtAddDef(name,
filter)`, and applied by setting a vector's `Filter` field to `url(#name)`.  Its effects are child objects, drawn in
order.  Each effect reads standard sources (`SourceGraphic`, `SourceAlpha`, `BackgroundImage`, `BackgroundAlpha`) or
the results of earlier effects, and writes one result.  The last effect's result is composited back into the scene.

A pipeline can also run without a scene.  `VectorFilter.RenderTo()` draws into a bitmap, `Evaluate()` returns float
samples, and `ExtractPaths()` traces a scalar field into vector contours.  All three use `render_filter_offscene()`.

The module exports no functions.  It talks to the Vector module only through two function-pointer tables, described
below.

## File map

| Path | Contents |
| --- | --- |
| `filter.tdl` | Interface definition: enums, flags, structs, `klass()` field lists and method IDs for every class |
| `filter_module.cpp` | Module init/expunge, the `glEffectClasses` registration list, `MODTest` hook |
| `filter.cpp` | Draw entry points: `render_filter()`, `render_filter_pass()`, `execute_filter_step()`, `render_filter_offscene()`, composition, step-cache use, thread pool, unit-test dispatcher `filter_unit_tests()`, `glFilterInterface` |
| `filter_plan.cpp` | `prepare_filter_plan()`: validates effects, binds inputs, counts consumers, enforces resource limits, plans FeedbackFX captures |
| `filter_operations.cpp` | `describe_filter_operation()` switch (class → `filter_operation`), producer/consumer format compatibility |
| `filter_regions.cpp` | Sampling reach, processing clip (`set_clip_region()`), primitive subregions, off-page input reservation |
| `filter_geometry.cpp` | Filter region and unit resolution (`prepare_filter_geometry()`, `filter_length()`) |
| `filter_inputs.cpp` | Reading inputs and standard sources, SourceGraphic capture, colour/alpha conversion (`working_input()`), resampling between grids, parameter and curve samplers |
| `filter_surfaces.cpp` | Surface pool and byte budget, bitmap binding, numeric targets |
| `filter_cache.cpp`, `include/filter_cache.h` | Step cache: 128-bit step keys, content hashing, LRU storage |
| `filter_links.cpp` | `Input`/`Mix`/named references, `Prev`/`Next` rebuild, unlinking removed effects |
| `filter_params.cpp` | Parameter maps: `SetKey`/`GetKey` parsing and key routing |
| `filter_curve_eval.cpp`, `include/filter_curve_eval.h` | FilterCurve expression compiler and evaluator |
| `filter_xml.cpp` | Helpers for serialising effects to SVG filter XML |
| `filter_render_utils.cpp` | Shared helpers: `active_filter_step()`, `filter_view()`, `render_to_filter()`, transforms |
| `pptbf.cpp` | Point-process texture basis functions used by CellStructureFX |
| `classes/filter_<name>.cpp` | One file per class: the `ext<Name>` class, actions, field getters/setters, `FieldArray`, `init_<name>()`, `describe_<name>()`, `<name>_xml()` |
| `classes/*_def.c` | **Generated** from `filter.tdl`; do not edit |
| `include/filter.h` | The internal master header: all core types, limits, helper prototypes and per-class hook declarations |
| `include/*.h` | Mostly header-only algorithm kernels (blur sampling, derivatives, marching squares, noise, SDF, resampling, and others), which can be unit tested without the object system |
| `include/idl.h` | **Generated** `MOD_IDL` string |
| `tests/test_filter.tiri`, `tests/filter_tests.tiri` | Flute entry point and shared SVG fixture registry, renderer and hash comparisons |
| `tests/svgs/` | Visual regression sheets and their local image assets |
| `tests/test_filter_*.tiri` | Pipeline, cache, feedback, off-scene rendering, path extraction, FilterCurve expressions, effect field validation, native unit tests and opt-in lighting memory checks |
| `tests/unit_filter_*.cpp` | Native C++ unit tests (compiled only with `UNIT_TESTS=ON`) |

Class file names do not always match class names.  `filter_class.cpp` is VectorFilter, `filter_effect.cpp` is
FilterEffect, `filter_colourmatrix.cpp` is ColourFX, and `filter_morphology.cpp` is MorphologyFX.
`filter_lighting.cpp` `#include`s `filter_lighting_enhanced.cpp`.

The largest files are `filter_lighting.cpp` (about 3.5k lines, plus 1.8k in the enhanced file), `filter_flow.cpp`
(3.3k) and `filter_scatter.cpp` (2.7k).  Read them by section rather than whole.

Outside this folder:

- `src/vector/vector.h` defines `extVectorFilter`, `extFilterEffect`, `filter_param_binding`, `filter_interface`,
  `vector_render_services`, `effect_modified()` and `filter_modified()`.
- `src/vector/vector_constants.tdl` holds constants that both modules share (VCS, VSM, ARF, VUNIT, GradientStop, ...).
- `src/core/defs/registry.tdl` holds the `CLASSID` list.
- `include/kotuku/modules/filter.h` is the **generated** public header.
- `docs/xml/modules/filter.xml` and `docs/xml/modules/classes/*.xml` are **generated** API docs.
- `src/svg/` holds SVG parsing of filter primitives (see "SVG integration").
- `docs/plans/graphics/` holds design plans for filter work (`vector_filter_*`, `4-vfx.md`, and others).

## Build facts

- The precompiled headers are `src/vector/vector.h` and `include/filter.h`.  `vector.h` has no include guard, so never
  `#include` it in filter sources.  Every TU already sees both headers.
- `KOTUKU_VECTOR_CLIENT` makes the module call Vector through its jump table while keeping the private class layouts
  from `vector.h`.
- The include path covers `include/`, `src/vector` and `src/vector/agg/include`, so AGG headers are available.
- Build only this module with `cmake --build --preset agents --target filter`, then install before testing.
- After any change to `filter.tdl`, a field table or embedded docs, regenerate in this order: build and install,
  `touch src/filter/filter.tdl`, run `cmake --build --preset agents-headers`, then rebuild and install everything.
  Generated accessors read field indices from the *installed* class, so regenerating before installing gives stale
  headers.  The symptoms are segfaults in setters or `Error writing to field <unrelated name>`.

## Object model

- **VectorFilter** (`extVectorFilter`): owns its effects in `Effects` (the authoritative order), the step cache, the
  surface pool, parameter maps (`ParamMaps`) and curves.  `Render` points to the active `filter_render_context` during
  a draw and is null otherwise.  `GraphRevision` is bumped by any change to the graph's shape.  `Interface` points to
  `glFilterInterface`.
- **FilterEffect** (`extFilterEffect`): the base for all effects.  It has `Filter`, `Input`/`Mix` with
  `SourceType`/`MixType` (VSF), the X/Y/Width/Height primitive subregion, `Target` (the output bitmap, valid only while
  drawing or while the result is still needed), `ColourSpace` (INHERIT uses the filter's), `ResolutionScale`,
  `ScaleFilter`, and `EditRevision`.  `FilterExtension` optionally declares named inputs, parameter maps and curve
  slots.
  - An effect must be created as a child of a VectorFilter.  Init fails with `UnsupportedOwner` otherwise.
  - `SourceType` defaults to `PREVIOUS`.  Init resolves it once to `REFERENCE` (the preceding effect) or `GRAPHIC` (if
    the effect is first).  Generators set `SourceType = VSF::NONE` in their constructor.
  - A reference must point to an *earlier* effect.  The planner rejects forward references and reports cycles.
- **FilterCurve** (`extFilterCurve`, `classes/filter_curve.cpp`): a reusable 1D curve built from an expression, such
  as `Min(rings:Wave(frequency=0.05), falloff:Bias(bias=0.4))`.  Effects read it through curve slots (for example
  `RemapFX.Profile`).  Curve parameters can themselves be driven by parameter maps.
- **Effect classes** (`classes/filter_<name>.cpp`):

| Kind | Classes |
| --- | --- |
| Sources and generators | ImageFX, SourceFX, FloodFX, TurbulenceFX, CellularFX, CellStructureFX, GaborFX, PavingFX, WeaveFX, FlowFX, ScatterFX |
| Colour and tone | ColourFX, GradeFX, ToneMapFX, RemapFX (feComponentTransfer), GradientMapFX, ChannelFX, MathFX, HalftoneFX |
| Spatial and blur | BlurFX, MotionBlurFX, RadialBlurFX, ConvolveFX, MorphologyFX, PercentileFX, TransformFX, TileFX, SymmetryFX, DisplacementFX, RefractionFX, LookupFX |
| Fields and analysis | ContourFX (distance fields), EdgeFX (derivatives and normals), IsoLineFX (contour drawing), LightingFX |
| Combination | CompositeFX, MergeFX |
| Special | CustomFX (client callback, never cached), FeedbackFX (keeps a frame between draws) |

The `-CLASS-` doc block at the top of each class file is the best one-paragraph summary of that effect.

## How Vector and Filter connect

Both tables are declared in `src/vector/vector.h`:

- `filter_interface` exposes `render`, `finish_composition` and `has_hdr_output`.  Vector's scene renderer
  (`src/vector/scene/scene_draw.cpp`) holds the filter lock from `render` through `finish_composition`.
  Composite the bitmap, scalar data or HDR data before releasing the result.  The format query resolves the
  selected map without allocating pixel surfaces.
- `vector_render_services`: Vector functions that the filter needs (boundary calculation), passed with each request.

## The draw pipeline

1. `render_filter()` rejects recursion (`Render` or `Composing` already set) and retries a failed pass if needed.
2. `render_filter_pass()` builds a `filter_render_context` on the stack, sets `Self->Render`, and then:
   1. `prepare_filter_plan()` creates one `filter_step` per effect and resolves every binding into `Plan.Inputs`,
      including named inputs, parameter maps and curve maps.  It also counts consumers.
   2. `prepare_filter_geometry()` and `set_clip_region()` resolve units, the filter region and the processing clip.
      The processing clip is the filter region, intersected with the page plus the summed sampling reach of the
      pipeline.  Some effects use the whole region instead.
   3. `try_cached_final_step()` can skip the whole graph on a cache hit.
   4.  `execute_filter_step()` runs for each step.  It computes the cache key, tries the cache, acquires a bitmap
      or a floating-point target, clears it, runs `acDraw(effect)`, clips the result to the subregion, stores it in
      the cache, and releases inputs whose last consumer has run.
   5. `resolve_final_output()` returns the final RGBA8 surface for composition, or calls `Deliver()` for an
      off-scene draw.
3. Retries: a pass in local coordinates (the whole filter region, which can be reused when the view pans) can be
   repeated in scene coordinates.  An expanded pass that runs out of memory is repeated as a `BOUNDED` pass, limited
   to the page plus a margin.
4. Results are reference counted by consumer count and released after their last use.  Standard sources are captured
   lazily on first read and shared.  `SourceAlpha` is derived from the `SourceGraphic` capture.

Steps can run on different pixel grids when `ResolutionScale != 1`.  `step_render_frame` installs a step's geometry,
and inputs from other grids are adapted by `adapt_filter_surface()`.

## Core types (all in `include/filter.h`)

- `filter_operation`: what the planner needs from a class.  It lists the input arrangement (`GENERATOR`, `SINGLE`,
  `DUAL`, `MERGE`, `SCATTER`), a `Sampling` callback for reach, the input contract kinds (`Primary`/`Secondary`), the
  result `Format`, `InputFormat` (inherit the input's format), `Cacheable`, `ContentKeyed`, `LocalCoordinates`,
  `WritesFullTarget`, `PropagatesNormalMap`, `PointReach`, and others.  Every field has a comment in the header.
- `filter_sampling`: how far an effect reads beyond each output pixel.  `Access` is `POINTWISE`, `BOUNDED` or
  `FULL_INPUT`, X and Y give the reach in device pixels (which may be `UNBOUNDED`), and `EntireRegion` requests the
  full filter region.  If the reach is too small, output is wrong near the page edge or after panning.
- `filter_input_contract`: what a consumer requires of a binding.  `Kind` is IMAGE, SCALAR_MAP, VECTOR_MAP or ANY.  It
  also sets channel extraction from colour surfaces, transfer, fallback value, interpolation, edge mode, and the
  `Optional`, `NativeOnly` and `WholeProducer` flags.
- `filter_step`, `filter_plan`, `filter_input`: the per-draw graph.  `Step.Result` is a `filter_surface_view`.
- `filter_surface_view`: a read-only view of a result.  It holds `Data`, `Stride`, `Valid` (half-open, local
  coordinates), `OriginX`/`OriginY` (scene device position of local 0,0), `Format`, `Encoding`, `Alpha`, `NormalMap`
  and `Scale`.
- `filter_render_context`: the state of a draw, reachable through `Effect->Filter->Render`.  It includes
  `Transform`/`Inverse` (client user space to local bitmap), `ToScene`, `FilterRegion`, `ClientBounds`,
  `PrimitiveUnits`, `AspectRatio`, `VectorClip`, `PageWidth`/`PageHeight`, and `primitive_scales()`/`axis_scales()`.
- `filter_effect_extension`: optional per-effect declarations.  `Inputs` (named input slots), `Params` (parameter-map
  descriptors), `Curves` (curve slots), result `Format`, and the guards `Active`/`ParamActive`/`CurveActive`, which
  hide slots that the current settings don't read.

## Pixel formats and colour invariants

- Formats (`filter_surface_format`):
  - `RGBA8`: 32-bit bitmaps, four bytes per pixel.
  - `RGBA_F32`: four interleaved floats in straight linear R, G, B, A order, 16 bytes per pixel.  RGB can be
    negative or greater than one.  Alpha is bounded to [0, 1].  Uncovered pixels are transparent black.
  - `SCALAR_F32`: one float per pixel.
  - `VECTOR_F32`: two interleaved floats per pixel.
  - Numerical results are produced by effects with an output-mode field.  Examples: `FOM::HEIGHT`/`VECTOR` on
    TurbulenceFX, CellularFX, GaborFX, SourceFX and others; ContourFX; EdgeFX; MathFX; ChannelFX in EXTRACT mode;
    FlowFX and WeaveFX output kinds.
  - BlurFX takes a scalar input in `HEIGHT` mode and preserves its input format in `NATIVE` mode.
- **Between steps, RGBA8 results are straight alpha with sRGB-encoded bytes.**  `execute_filter_step()` fails with
  `InvalidState` if an effect leaves its target `PREMUL` or not sRGB.  To work in linear RGB or premultiplied alpha,
  convert the input with `working_input()`/`premultiplied_input()` and the effect's `effect_colour_space()`, process
  it, then encode the output back to straight sRGB.
- Invalid or unrendered numerical samples are NaN (`INVALID_FILTER_SAMPLE`).  A numerical target is pre-filled with
  `filter_operation::NumericClipValue`.  `read_numeric_sample()` returns false for non-finite samples.
- `VectorFilter.Precision` defaults to `VFP::SDR`.  `VFP::HDR` selects
  `RGBA_F32` for colour operations with `SupportsHDR`.  Mark an effect as supporting HDR only after implementing
  a float draw path.  Use `is_colour_format()` for either image representation, `is_numeric_format()` for scalar
  and vector fields, and `is_float_format()` for storage shared by all three float formats.
- `read_filter_input()` adapts colour at precision boundaries and shares conversions between consumers.
  Byte-only consumers lose out-of-range values.  Map reads and normal data have their own channel rules.
  Resample colour with alpha-weighted taps and restore straight alpha on output.  Use `write_hdr_pixel()` to
  sanitise non-finite values, bound alpha and clear invisible RGB.  Include the format and precision in cache keys.
- `resolve_final_output()` clips and encodes linear RGB for ordinary bitmap composition.  A scene request with
  `HDROutput` keeps the float result pinned.  HDR layers accumulate premultiplied colour and return straight
  linear RGBA.  The stride of `hdr_target` counts floats, while `filter_surface_view` counts bytes.
  Use `AnyFormat` for numerical final steps off-scene (`Evaluate`, `ExtractPaths`).
- For an external SVG, ImageFX sets the requested map before testing `SVF::HDR`.  A float source has no bitmap.
  Check `has_source()` and use the source dimensions for crop validation.  The source allocation has its own
  `MAX_FILTER_SURFACE_BYTES` cap and remains outside the parent draw's `PeakLiveBytes`.  Keep it independent of
  parent precision so later changes to the graph can recover the original radiance.
- In `FOM::IMAGE` an HDR source advertises `SupportsHDR`.  A byte source stays RGBA8 even under HDR precision.
  `render_hdr_to_filter()` filters linear colour with premultiplied weights and clamps taps to the ViewBox.
  `FOM::HEIGHT` reads the selected linear channel directly from float sources.
- Use `Evaluate` before ToneMapFX to measure unclipped linear radiance.  Allocate four floats per colour pixel.
  ImageFX and MathFX can request `FOM::HDR` explicitly.  ToneMapFX defaults to `FOM::IMAGE` even in HDR filters.  Its
  `FOM::HDR` output keeps mapped values in [0, 1] as linear floats.
- Normal maps are RGBA8 with signed components (`encode_normal_channel()`, centre 128).  They are flagged through
  `normal_map_result()` in `filter.cpp`.
- A colour producer can satisfy a SCALAR_MAP/VECTOR_MAP contract through channel extraction, unless the contract is
  `NativeOnly`.

## Anatomy of an effect class

Use `classes/filter_flood.cpp` as a minimal example, and `classes/filter_isoline.cpp` or `classes/filter_percentile.cpp`
as complete current examples.

```cpp
class extExampleFX : public extFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::EXAMPLEFX;
   static constexpr CSTRING CLASS_NAME = "ExampleFX";
   using create = kt::Create<extExampleFX>;

   // Exported fields: same order and types as the FieldArray, eight-byte fields before four-byte fields.
   Unit Radius;
   double Strength = 1.0;
   FEM EdgeMode = FEM::CLAMP;

   // Private state follows.
   filter_effect_extension Extension = { .Params = glExampleParams };

   extExampleFX(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extFilterEffect(ClassPtr, ObjectID) {
      FilterExtension = &Extension;   // Generators also set SourceType = VSF::NONE
   }
};
```

- **Field layout matters.**  The generated public header reads `~` TDL fields at fixed offsets
  (`CLASS_OFFSET_FILTEREFFECT + N`).  Those offsets are computed from the installed FieldArray.  Non-virtual exported
  fields must therefore come first, in FieldArray order.  `vector.h` checks
  `static_assert(sizeof(extFilterEffect) IS CLASS_OFFSET_FILTEREFFECT)`.
- `static ERR EXAMPLEFX_Draw(extExampleFX *Self, struct acDraw *)`: the render function.  It must begin by checking
  `active_filter_step(Self)`.
- Setters validate their input (`filter_check_range()`, `filter_check_unit()`, `filter_clamp_colour()`), store it, and
  then call `effect_modified(Self)`.  `update_effect(Self, Field, Value)` does both.  See "Invalidation" below.
- `ERR example_xml(const extFilterEffect &, filter_xml_element &)`: XML serialisation.  It is exposed through an
  `XMLDef` virtual field (`FILTEREFFECT_GET_XMLDef`) and dispatched from `describe_filter_xml()` in
  `classes/filter_class.cpp`.  Non-SVG effects use the `xvg:` prefix (for example `xvg:feIsoLine`) and omit fields
  that are at their default values.
- `#include "filter_example_def.c"`, then `static const FieldArray clExampleFXFields[]`, then
  `ERR init_examplefx(OBJECTPTR &Class)` (uses `objMetaClass::create::global` with
  `fl::BaseClassID(CLASSID::FILTEREFFECT)`).
- `filter_operation describe_examplefx(const extFilterEffect *)`: the planner contract.  Effects with fixed contracts
  are written inline in `describe_filter_operation()`.  The default case there (unknown class) is single input, full
  input reach, not cacheable.
- Embedded docs: `-CLASS-`, `-ACTION-`, `-FIELD-` and `-METHOD-` blocks.  Field docs carry `Range: [min,max]` and
  `Lookup: ENUM` lines, which are used to generate the XML docs.

## Writing a Draw implementation

The usual sequence is:

1. `const auto step = active_filter_step(Self)` returns the current `filter_step`.  It returns null if the graph
   changed.  Read geometry from `*Self->Filter->Render`.
2. Read inputs:
   - `get_source_view(Self, view, filter_input_role::INPUT)` (or `MIX`) for the main inputs.
   - `get_filter_map(Self, "Name", map)` for named map inputs, which handles fallback, edge mode, channel and
     interpolation.
   - `get_named_filter_bitmap()` for named image inputs.
3. Prepare per-pixel parameters:
   - `prepare_param_sampler(Self, PARAM_ID, constant, sampler, ...)` gives a `filter_param_sampler`.  Its
     `sample_pixel(x, y)` returns the constant when no map is bound.
   - `prepare_curve_sampler()` does the same for curve slots.
4. Get output storage:
   - RGBA8: write to `Self->Target` (already cleared, `Target->Clip` is the processing area).
   - HDR colour uses `get_hdr_target(Self, layout, data)`.  `Self->Target` is null.  `layout.Stride` is in bytes.
   - Numeric fields use `get_numeric_target(Self, layout, data)`.  For shared float paths use
     `get_filter_float_target(Self, step->Format, layout, data)`.
   - Scratch: call `get_filter_scratch<T>(Self, count, ptr)`.  The memory is released after the step and counts
     against `MAX_FILTER_SURFACE_BYTES`.
5. Process the rows in parallel with `filter_rows(width, top, bottom, fn, cost)`.  Each call must write only its own
   rows.  Pass `PROCEDURAL_PIXEL_COST` for heavy per-pixel work.  Allocate storage and prepare samplers *before*
   `filter_rows`, because the surface lists are not synchronised.
6. Coordinates: map pixel centres with `render.Transform` and `Inverse` (`map_filter_pixel_centre()`).  Resolve lengths
   with `resolve_unit()`, `primitive_frame`, `render.primitive_scales()` and `axis_scales()`.  Remember that
   `PrimitiveUnits` can be `BOUNDING_BOX`.
   To decide which pixels to write, compare their centres with `filter_coverage_region(render, step->Subregion)`.  It
   keeps the partial cells at the edges of a reduced grid, which the base grid samples.  Use `Subregion` itself for
   geometry such as tile periods.
7. Guard SIMD paths with `#ifdef FILTER_SSE2` and always keep a scalar fallback.

**Re-entrancy rule:** capturing SourceGraphic, draw subscribers and CustomFX can run client code mid-draw, and client
code can edit or free the graph.  After any call that can run client code, check `active_filter_step(Self)` again and
fail with `ERR::InvalidState` if it is null.  Storage acquisition never runs client code.

## Invalidation and caching

There are two counters with different purposes.  Using the wrong one causes stale output or wasted redraws.

- **`effect_modified(Effect)`**: call it from every setter that changes output.  It bumps `EditRevision`, which is
  mixed into the step-cache key, and the scene's `ShareVersion`, which makes clients redraw.  A setter that skips it
  leaves cached results stale.  `filter_modified(Filter)` is the filter-level equivalent.
- **`Filter->GraphRevision++`**: bump it when the *graph's shape* changes, for example the result format (see
  `BLURFX_SET_OutputMode`), bindings or references.  `filter_links.cpp` and `filter_params.cpp` already bump it when
  they change links or parameter maps.  An active draw that sees a different revision aborts with `InvalidState`.
- The step cache keys each step on its geometry, `EditRevision` and the keys of its inputs.  The settings in
  `filter_operation` decide how a step is cached:
  - `Cacheable = false` (CustomFX, test effects): the step gets a nonce key and its consumers always miss.
  - `ContentKeyed = true` (SourceFX): the step is redrawn every pass, but its key is a digest of its output, so its
    consumers can still hit the cache.
  - Steps with draw subscribers become volatile.
- FeedbackFX keeps state between draws.  It is captured after the pass succeeds (`plan_feedback_captures()`,
  `commit_filter_feedback()`).

## Parameter maps, named inputs, curve slots

- **Parameter maps** let an image or field drive a scalar parameter per pixel.  Declare a
  `static constexpr std::array` of `filter_param_desc { Name, XMLName, ParamID, DOUBLE|UNIT, PIXEL|POINT, Min, Max,
  DefaultEdge }` and point `Extension.Params` at it.  Clients bind them with `effect.acSetKey('Radius', 'in=#123 min=0
  max=10% channel=red')`.  The filter-level `SetKey` routes `effect.param` keys.  If a map is read away from the output
  pixel (POINT cadence), give a `PointReach`/`ParamSampling` so that the planner reserves the margin.
- **Named inputs**: `filter_named_input Slot { "VectorMap", { .Kind = VECTOR_MAP, .Optional = true, ... },
  "xvg:vectorMap", ReferenceOnly }`, placed in `Extension.Inputs`.  The effect's own field setters bind them by
  calling `set_named_filter_input()`.  Named inputs occupy the end of the step's input span.
- **Curve slots**: `make_filter_curve_slot<extFX, &extFX::ProfileCurve>("Profile", "profile", ID)` with
  `filter_curve_fields<ID>` getters and setters for the `ProfileCurve` and `Profile` (expression string) fields.

## Presentation and compliance

`VectorScene.Compliance` selects the presentation rules for standard SVG features.  For example, LightingFX uses
the SVG lighting algorithm for standard lights in SVG1 and SVG2 scenes.  Effects with their own `Compliance`
field can inherit the scene setting through `FXC::INHERIT`.

Accept valid fields and bindings at every compliance level.  Keep presentation decisions in the renderer so that
switching compliance preserves the authored filter.  The planner validates graph structure, input formats and
resource limits.  A Kōtuku extension can participate in a filter even when it has no SVG equivalent.

## Limits and threading

- `MAX_FILTER_EFFECTS` 4096, `MAX_FILTER_INPUTS` 65536, `MAX_FILTER_SURFACE_BYTES` 256 MiB live per draw,
  `MAX_RETAINED_FILTER_BYTES` 64 MiB idle between draws, `MAX_CACHED_STEP_BYTES` 32 MiB.  Exceeding a limit returns
  `ERR::AllocMemory`, which can trigger a bounded retry.
- The shared `BS::thread_pool` is created lazily (`filter_thread_pool()`) and shut down in `MODExpunge`.  A
  `filter_rows` call nested inside a worker runs inline.

## Checklist: adding a new effect class

Model the change on the IsoLineFX commit (`git show f114430a5 --stat`).  The headers have since moved to `include/`.

1. `src/core/defs/registry.tdl`: add `NAMEFX` to the CLASSID list.
2. `filter.tdl`: add the enums, then a `klass('NameFX', { base='FilterEffect', src='classes/filter_name.cpp',
   output='classes/filter_name_def.c', extended=true, references={...} }, [[ fields ]])`.
3. `classes/filter_name.cpp`: write the class, `Draw`, fields, `init_namefx`, `describe_namefx` and `name_xml`.
4. `include/filter.h`: declare `describe_namefx()`, `name_xml()`, and the unit-test function if there is one.
5. `filter_module.cpp`: declare `init_namefx` and append it to `glEffectClasses`.
6. `filter_operations.cpp`: add a case to `describe_filter_operation()`.
7. `classes/filter_class.cpp`: add a case to `describe_filter_xml()`.
8. If the effect writes normal maps, update `normal_map_result()` in `filter.cpp`.
9. Add the source to `CMakeLists.txt`.  Register visual coverage in `tests/filter_tests.tiri` for the
   `filter_visual` suite.
10. Regenerate the headers and docs as described in "Build facts".  This updates `include/kotuku/modules/filter.h`,
    `include/kotuku/system/registry.h`, `include/idl.h`, `classes/filter_name_def.c` and `docs/xml/...`.
11. SVG support (optional): see below.

## SVG integration

- `src/svg/parser_filters.cpp` has one `svgState::parse_fe_<name>()` per primitive.  The child-tag dispatch is near the
  end of the file.  `parse_fe_param_maps()` handles parameter-map attributes.
- `src/svg/svg.h` holds the `SVF_fe*` / `SVF_kotuku_fe*` hashes and the parser prototypes.  `src/svg/svg.cpp` maps
  unprefixed names to their `xvg:` forms.
- `src/svg/animation.xml` declares animatable attributes.  `anim_generated.cpp`/`.h` are regenerated from it by
  `src/svg/gen_animation.tiri` during the build; never edit them by hand.
- Filter owns the rendered sheets in `src/filter/tests/svgs/`.  Keep parser and serialisation tests in
  `src/svg/tests/`, including `test_filter_primitives.tiri`.

## Testing

After building and installing, run `ctest --preset agents -R "^filter_"` for all enabled Filter targets or
`ctest --preset agents -L "^filter_visual$"` for the SVG suite alone.  Use the test preset matching your build.
CTest distributes fixtures across numbered tests to stay within the per-test timeout.  Direct Flute runs include
all fixtures unless you select a test by name.

### SVG visual tests

1. Add a labelled sheet to `tests/svgs/` with a comment describing the expected result of each panel.  Use a
   contrasting backdrop for transparency.  Keep any relative image references local to the fixture folder.
2. Add a unique `name` and relative `path` to `glFixtures` in `tests/filter_tests.tiri`.  Set `pageWidth` and
   `pageHeight` to match the sheet when it differs from 512×512.  The renderer defaults to `flags=VPF_STABLE_RENDER`
   and `compliance=VSC_NONE`.  Both can be overridden per fixture.
3. From the repository root, run the following command with the fixture name.  Omit `test=Blur` to inspect all
   fixtures.  `save=all` writes PNGs and prints both candidate hashes.  It allows missing baselines and still
   reports mismatches against existing ones.

   ```powershell
   build/agents-install/origo --log-warning --gfx-driver=headless tools/flute.tiri `
      file=src/filter/tests/test_filter.tiri test=Blur save=all
   ```

4. Inspect `temp:filter_test_results/<name>.png` against the panel descriptions and obtain visual confirmation
   before recording or changing a baseline.  Choose one comparison per fixture.
   - `pHash=array<byte> { ... }` stores 64 bits per RGB channel.  The Hamming distance counts differing bits
     across all 192 bits.  The default `maxDistance=2` allows two bits to differ.  Swapping red and blue in
     the ChannelFilters assembly panel changes just four bits.  Check repeated renders and a deliberate
     change to one panel before overriding the limit for a fixture.
   - `hash=0x...` requires an exact CRC32 match.  Use it for deterministic renders where a small change to
     a panel can leave the perceptual hash unchanged.
5. Rerun without `save=all`.  A missing or mismatched baseline fails the test and saves the rendered PNG at the
   path printed in the failure.  Open that file and investigate the changed panel before updating any hash.

### HDR verification

Run `test_filter_hdr_benchmark.tiri` through Flute with `--log-trace` for individual effect times and
`peak_live_bytes`.  The SDR and HDR trace cases construct fresh graphs at 512×512 and 1024×768.  The 2560×1440
case exercises automatic lighting tiling with an HDR environment.  Check the trace for the tile dimensions
and compare peak live storage with `MAX_FILTER_SURFACE_BYTES`.  CTest includes this file when
`KOTUKU_LIGHTING_MEMORY_TESTS=ON`.  Use `test=HDRPanoramaTrace` for 1024×512 and 2048×1024
external SVG reflections.  Compare the source byte count with the parent filter trace separately.  The visual
fixtures are `HDRToneMap`, `HDRBloomLighting` and `HDRPanoramaLighting`.

### Programmatic and native tests

- Use Flute for behaviour that requires live objects or multiple draws.  Keep graph edits, target lifetimes and
  CustomFX callbacks in `tests/test_filter_pipeline.tiri`, cache checks in `tests/test_filter_cache.tiri` and
  frame history in `tests/test_filter_feedback.tiri`.  Lighting memory stress tests require `KOTUKU_LIGHTING_MEMORY_TESTS=ON`.
- Prefer Flute whenever the behaviour is observable through the public interface: field defaults and validation
  (`tests/test_filter_effects.tiri`), `RenderTo()` error codes, rendered pixels, and FilterCurve expressions,
  formatting and key paths (`tests/test_filter_curve.tiri`).  Reserve native tests for kernels in `include/*.h` and
  for private state such as plans, step keys, the step cache, sampling reach, draw counts and tiling globals.
- Tiri scripts need `include 'vector', 'filter'` for filter constants (VSF_, FOM_, LT_, ...).  `include 'vector'`
  alone is not enough.
- On-scene test pattern: create a `VectorScene`, a `VectorViewport`, and a `VectorFilter` with
  `units=VUNIT_USERSPACE, primitiveUnits=VUNIT_USERSPACE, colourSpace=VCS_SRGB`.  Register it with
  `scene.mtAddDef('fx', filter)` and give a shape `filter='url(#fx)'`.  Then draw into a 32-bit `BMF_ALPHA_CHANNEL`
  bitmap and probe it with `mGfx.ReadRGBPixel`.  See `tests/test_filter_pipeline.tiri`.
- See `tests/test_filter_offscene.tiri` for `mtRenderTo()` and `mtEvaluate()`, and `tests/test_filter_extract_paths.tiri`
  for `mtExtractPaths()`.
- Native unit tests are grouped into suites and run via `mod.test('filter', 'filter:<suite>')`, wrapped in
  `tests/test_filter_unit_tests.tiri`.  To add a suite:
  1. Write `void filter_<suite>_unit_tests(int &Passed, int &Total)`, using `CHECK()` from
     `include/unit_filter_check.h`.
  2. Declare it in `include/filter.h` under `#ifdef UNIT_TESTS`.
  3. Add a dispatch line in `filter_unit_tests()` in `filter.cpp`.
  4. Add a `@Test` to `test_filter_unit_tests.tiri`.
  5. Compile the file:
     - Tests of header-only kernels go in the `UNIT_TESTS` source list in `CMakeLists.txt`.
     - Tests that need a class's private `ext*` type are `#include`d at the end of that class's `.cpp`, for example
       `classes/filter_edge.cpp` → `../tests/unit_filter_edge.cpp`.  `include/unit_filter_scene.h` provides a small
       scene fixture.
- Timing diagnostics: per-step `elapsed_us` and storage peaks are logged only at log level ≥ 6.  Use `--log-trace`
  with a Debug build and grep the output for `Filter effect:` / `Filter storage:`.

### Testing pitfalls

- `Bitmap.mtSetClipRegion()` only clips the *output*; it does not limit processing.  A clipped-vs-full comparison
  cannot detect a too-small sampling reach.  To test reach, extend the filter region and content past the page and
  compare the recovered content with an on-page reference.  See the off-page source in `tests/svgs/bounds_regions.svg`.
  Mutation-test the reach function to prove that the test can fail.
- In a clipped scene draw, pixels outside the clip but inside the filter area read back as transparent (0,0,0,0), not
  as the background colour.
- `mGfx.ReadRGBPixel()` reuses its result buffer, so copy the channels before the next read.
- If a filter unexpectedly draws nothing, use `--log-warning` to check for invalid inputs and unsupported formats.

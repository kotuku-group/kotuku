---
name: xvg-authoring
description: >-
  Use when creating, editing, reviewing or debugging SVG documents that use Kotuku's XVG extensions: document
  parameters (param(), env(), xvg:let), conditional rendering (xvg:if, xvg:requiredParams), XQuery-generated
  content (xvg:query, xvg:data), extended gradients, parametric shapes (xvg:shape, xvg:spiral, xvg:wave), guide
  paths and transitions, Kotuku filter primitives (xvg:feLighting, xvg:feCellular, xvg:fePaving and others), or
  HDR filter graphs and tone mapping (xvg:precision, xvg:feToneMap, bloom).
---

# XVG Authoring

XVG is the collective name for Kōtuku's extensions to SVG.  This skill summarises what XVG offers so that you can
choose the right feature.  It is not a reference: before writing any element or attribute named here, read its
section in the **XVG Reference Manual** at `docs/wiki/XVG-Reference-Manual.md`.  The manual is large (~1,850 lines),
so locate sections with Grep (e.g. `^### xvg:fePaving`) and read only what you need.

Other sources:

- Class documentation for each feature (`docs/xml/modules/classes/*.xml`, e.g. `lightingfx.xml`, `pavingfx.xml`,
  `gradientconic.xml`).  The manual links each feature to its class; field documentation there is authoritative for
  value ranges and defaults.
- Working documents: `examples/*.svg`, `data/patterns/**/*.svg`, and test documents under `src/svg/tests/` and
  `src/filter/tests/`.  Grep them for the element you are using before inventing a construction.

## Document Setup

Declare the Kōtuku namespace on the root element.  The manual uses the `xvg` prefix throughout; follow it.

```xml
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xvg="http://www.kotuku.dev/xmlns/svg" viewBox="0 0 200 100">
  ...
</svg>
```

Declaring the namespace:

- sets scene compliance to `NONE`, which enables Kōtuku rendering behaviour.  Several features (parameter maps,
  resolution control, shared curves, `xvg:feGrade`, `xvg:feTransform`, HDR filters)
  only work under `NONE`; in Tiri this is `VSC_NONE`.  Root `xvg:compliance="svg1"|"svg2"` forces standard rendering;
- enables XVG expressions (attribute templates, `xvg:if`, `xvg:let`, `xvg:data`, `xvg:query`);
- makes the enhanced LightingFX lighting the default for `feDiffuseLighting` and `feSpecularLighting`.

Prefix rules, which are a common source of silent failures:

- Elements in the Kōtuku namespace take **unprefixed** attributes: `<xvg:feCellular seed="11"/>`.
- Extension attributes on **standard** SVG elements take the **prefix**: `<feTile xvg:repeatMode="mirror"/>`.
- The gradient types (`conicGradient`, `diamondGradient`, ...) and the vector attributes (`vertices`, `xOffset`,
  `appendPath`, ...) predate the namespace and are **unprefixed**.

## Capabilities at a Glance

| Need | Use |
|:-|:-|
| Let a client change colours, text or numbers at load time | `env()` in CSS, `param()` in attributes, `xvg:let` |
| Show or hide elements depending on input | `xvg:if`, `xvg:requiredParams`, `<switch>` |
| Compute attribute values | `{expression}` attribute templates (XQuery) |
| Generate elements from data or loops | `xvg:query`, `xvg:data`, `xvg:prolog` |
| Richer gradients | OKLab/OKLCH/pigment interpolation, `easing`, colour maps, conic, diamond, contour, distal, diffusion and mesh gradients |
| Shapes defined by formulae | `xvg:shape`, `xvg:spiral`, `xvg:wave` |
| Shapes or text that follow and morph along a path | `xvg:guidePath`, `xvg:transition` |
| Physically based lighting and materials | `xvg:feLighting`, `xvg:` lighting attributes, normal/roughness/occlusion maps |
| Procedural textures | `xvg:feCellular`, `xvg:feFractalNoise`, `xvg:feGabor`, `xvg:feFlow`, `xvg:fePaving`, `xvg:feWeave`, `xvg:feScatter`, `xvg:feCellStructure` |
| Thick, raised brush strokes | `xvg:feFlow` strands, or `xvg:feMath` grids for short dabs, lit by `xvg:feLighting` (see [Thick Brushwork](#thick-brushwork)) |
| Colour grading and tone | `xvg:feGrade`, `xvg:feGradientMap`, `xvg:feChannel`, `xvg:feHalftone`, extended `feColorMatrix` types |
| Highlights above white, bloom and display curves | `xvg:precision="hdr"`, `xvg:feToneMap`, light `xvg:intensity` (see [HDR Filters](#hdr-filters)) |
| Numerical field processing | `xvg:outputMode="height"/"vector"`, `xvg:feMath`, `xvg:feLookup`, `xvg:fePercentile` |
| Directional and stylised blurs | `xvg:feMotionBlur`, `xvg:feRadialBlur`, `xvg:feSlopeBlur`, `xvg:feSymmetry` |

## Document Parameters

Values are supplied by the client with `SVG.SetKey()` before initialisation, or in the path's query string
(`button.svg?glaze=seagreen&label=Buy%20now`).  `SVG.ParamNames` lists every parameter a document references.

- **CSS `env()`** – preferred for styling because browsers render the defaults:
  `:root { --glaze: env(--glaze, #3f533b); }` then `fill: var(--glaze)`.
- **`param()`** – `fill="param(colour) red"` replaces the whole attribute value; the text after `)` is the fallback.
  Inline forms `param(name, fallback)` work inside `points`, `values`, `transform`, `gradientTransform` and
  `patternTransform`.  `content-value="param(label)"` replaces `<text>` content.  Not understood by browsers.
- **Instance parameters** – `<param name="..." value="..."/>` (or `<xvg:param name="..." expr="..."/>`) children of
  `<use>` or `<image>` override values for that instance only.
- `id` is never substituted.  `var()`/`env()` do not work in presentation attributes such as `fill="var(--x)"`.

## Conditional Processing

- `xvg:requiredParams="name !name name=a,b name!=v"` – suppresses the element and its descendants unless every test
  passes.  No expression evaluation.
- `xvg:if="XQuery expression"` – renders the element when the expression is true, e.g.
  `xvg:if="xvg:num('dots', 0) > 0"`.
- In `<switch>` the first passing child is chosen.  Put the default branch **last**, and use
  `requiredExtensions="http://www.kotuku.dev/TR/Kotuku/1.0"` to reserve a branch for Kōtuku.
- Definitions (gradients, filters, clip paths, masks, patterns, symbols) are not gated.  To choose between filters,
  switch the element that uses the filter.
- Direct children of a `<filter>` (primitives, `xvg:maps`, `xvg:curve`) do honour both conditions.  A failed child is
  treated as absent, so two primitives with opposite conditions can share a `result`.  Children of a primitive, such as
  `feMergeNode`, are not tested.  Builds before 2026-12-30 ignore these conditions silently.

## XVG Expressions (XQuery)

- **Attribute templates** – `width="{$xvg:viewWidth - 2 * $margin}"`.  `{{`/`}}` are literal braces.  An empty or
  failed result leaves the attribute absent.  IDs and CSS declarations are never templated.
- **`<xvg:let name="..." expr="..."/>`** – derived parameter; place directly under root `<svg>` or `<defs>`.  Runs in
  document order; reading its own name gets the incoming value, so it can validate input:
  `<xvg:let name="margin" expr="xvg:clamp(xvg:num('margin', 4), 0, 10)"/>`.  Results are visible to `param()` and
  `env()` too.
- **`<xvg:prolog>`** – shared XQuery declarations (functions, variables).  Use CDATA for `<` and `&`.
- **`<xvg:data id="sales">`** – binds inline or file-based XML/JSON (`type="json"` for inline JSON) as `$sales`.
  Files are confined to the SVG's folder; 4 MiB limit; no remote loading.
- **`<xvg:query>`** – generates SVG elements or text at parse time (limit 4,096 nodes), before CSS matching, so the
  output can be styled by the document's stylesheet.
- **Reading values** – `$name` (numbers auto-convert; missing gives the empty sequence), `$xvg:viewWidth`,
  `$xvg:viewHeight`.
- **Function library** – `xvg:param`, `xvg:num`, `xvg:str`, `xvg:defined`, `xvg:clamp`, `xvg:lerp`, `xvg:deg`,
  `xvg:rad`, `xvg:fmt`.
- Expressions are sandboxed: no external documents, collections or module imports.

## Styling Extensions

- **CSS custom properties** – `--name` / `var()` follow CSS Custom Properties Level 1.  `:root` is the outermost
  `<svg>`.  Properties declared on `<use>` are inherited by the instance.  No `@property` and no pseudo-classes
  except `:root`.
- **Gradient extensions** (unprefixed) – `color-interpolation="oklab|oklch [hue method]|pigment"`, `easing`
  (`in`, `out`, `cubicInOut`, `circleIn`, ...), `resolution` (colour banding), `href="url(#cmap:viridis)"` and other
  named colour maps, `focalPoint="unbound"` on radial gradients.  `meshgradient` is supported, with independent
  patches through `xvg:x`/`xvg:y`.
- **Kōtuku gradient types** (unprefixed, used like `linearGradient`):
  - `conicGradient` – sweep around a centre point.
  - `diamondGradient` – square-shaped ramp.
  - `contourGradient` – follows the contours of the filled shape.
  - `distalGradient` – signed distance from the shape outline, for glows and insets.
  - `diffusionGradient` – diffusion curves from `<curve>` children.
- **Vector attributes** (unprefixed) – `stroke-linejoin="miter-round"`, `stroke-innerjoin`,
  `shape-rendering="best"`, `isolation-mode="isolated"`, `vertices` on `circle`/`ellipse` for regular polygons,
  `xOffset`/`yOffset` on `rect`/`svg`, `viewX`/`viewY`/`viewWidth`/`viewHeight` on `svg`,
  `appendPath`/`joinPath` to concatenate referenced paths, and `transition`.

## Shape Elements

All accept the standard presentation attributes and can be used as guide paths, `textPath` targets and `use`
references.  Lengths can be percentages of the parent viewport.

- **`xvg:shape`** – Gielis supershape (`m`, `n1`, `n2`, `n3`, `a`, `b`): polygons, stars, flowers and organic forms.
- **`xvg:spiral`** – spiral from a centre with `spacing`, `decay`, turn limits and optional `thickness` ribbon.
- **`xvg:wave`** – sine, triangle, sawtooth or square wave with amplitude envelope, chirp, noise and `close` against
  the top or bottom of the viewport.

## Paths and Animation

- **`xvg:transition`** – defined in `<defs>` with an `id`; `stop` children (`offset` + `transform`) interpolate
  transforms along a path.  Apply with the `transition` attribute or through `xvg:guidePath`.
- **`xvg:guidePath`** – child of a shape or text element that makes the parent follow another path (`xlink:href`),
  with `method="align|stretch"`.  `startOffset` is not supported.
- **SMIL** – `animate`, `set`, `animateTransform`, etc. work on Kōtuku shapes, Kōtuku filter primitive attributes,
  light sources, `feMergeNode` `xvg:opacity`/`xvg:enabled` and transition stops.

## Filter Extensions to Standard Primitives

- **Filter element** – `xvg:opacity`; `xvg:aspectRatio="none"` for even blur and offset distances in bounding box
  units.
- **Output modes** – `xvg:outputMode="height"` (float scalar), `"vector"` (float 2-component) or `"native"` keeps
  heights and vectors at full precision between primitives.  The basis of good lighting.
- **Resolution control** – `xvg:resolutionScale` (0.125–4) and `xvg:scaleFilter` run a primitive on a coarser or
  finer grid, e.g. cheap wide blurs.
- **Parameter maps** – `<xvg:param target="..." in="..." min="..." max="..."/>` inside a primitive varies a control
  per pixel from an image.
- **Shared curves** – `<xvg:curve id="..." expression="..."/>` defines a reusable FilterCurve for profiles.
- **Per-primitive additions** – `feImage` (height capture, `xvg:viewBox` atlas crops), `feTile` (tile rectangle,
  origin, mirror repeat), `feBlend`/`feComposite` (extra modes and operators, `xvg:amount`, masks),
  `feColorMatrix` (contrast, brightness, hue, colourise, colour-blindness simulation via `xvg:type`),
  `feComponentTransfer` (`invert`, `mask`, profiles), `feDisplacementMap` (normal maps, vector maps, per-axis scale,
  edge modes), `feGaussianBlur` (mirror edges, height output), `feMerge` (layer opacity and enable),
  `feMorphology` (kernel shapes), `feTurbulence` (height output, octave profiles).
- **Lighting** – `feDiffuseLighting`/`feSpecularLighting` gain `xvg:features` (shadows, cavity, detail, ...),
  `xvg:ambient`, normal, occlusion and roughness maps, and `xvg:aoStrength`.  Light sources gain `xvg:colour`,
  `xvg:intensity`, `xvg:range` and `xvg:shadows`.

## Kōtuku Filter Primitives

Attributes are unprefixed.  They accept the usual `x`, `y`, `width`, `height`, `result`, `in` and
`color-interpolation-filters` attributes.  Other renderers do not draw them.

**Lighting and surfaces**

- `xvg:feLighting` – combined diffuse, specular and ambient lighting of an albedo (`in2`) over a height (`in`), with
  PBR-style controls such as `metalness`, `fresnel`, `wrap` and `anisotropy`.  `materialModel="standard"` lights
  normalised surface maps (see [Surface Maps and Materials](#surface-maps-and-materials)).
- `xvg:feNormalMap` – writes surface normals from a height field.
- `xvg:feRefraction` – refracts the input through a height-defined transparent surface (lenses, water).
- `xvg:feEdge` – slope measurement for edges, outlines, slope masks, direction fields and normals.
- `xvg:feContour` – distance to a silhouette's outline, for outlines, glows, inset shadows and bevels.
- `xvg:feIsoLine` – traces contour lines and filled iso-bands of a scalar field as anti-aliased vectors.

**Texture generators** (no primary input)

- `xvg:feCellular` – Worley noise for stone, cracks, cells and foam.
- `xvg:feCellStructure` – point process texture basis function.
- `xvg:feFractalNoise` – `feTurbulence` with all Kōtuku noise types and controls enabled.
- `xvg:feGabor` – oriented grain and stripes.
- `xvg:feFlow` – fibres along a direction field: hair, fur, wood grain, brushed metal.  Also separate brush strokes
  (see [Thick Brushwork](#thick-brushwork)).
- `xvg:fePaving` – brickwork, paving, tiles and checkers.
- `xvg:feWeave` – woven cloth: linen, denim, satin, tartan.
- `xvg:feScatter` – scatters `xvg:particle` motifs: terrazzo, foliage, confetti, debris.

**Colour and tone**

- `xvg:feChannel` – extracts, assembles or replaces channels in RGB, HSL, HSV, HSY and CIE Lab.
- `xvg:feGrade` – levels, contrast and colour grading in one pass (compliance `NONE` only).
- `xvg:feGradientMap` – maps a scalar field or channel through a colour ramp.
  See [Adjusting a colour ramp](#adjusting-a-colour-ramp) for hue, saturation and other SDR controls.
- `xvg:feHalftone` – halftone screening.
- `xvg:feToneMap` – maps linear HDR colour to the display range with a chosen curve and exposure.

**Fields and sampling**

- `xvg:feMath` – pointwise maths for masks, field shaping, vector assembly and unclamped arithmetic.
- `xvg:feLookup` – samples the input at coordinates from earlier results (ST maps, remaps).
- `xvg:fePercentile` – neighbourhood percentile: median denoise, painterly smoothing.
- `xvg:feTransform` – move, rotate, scale and shear the input (compliance `NONE` only).
- `xvg:feFeedback` – the previous frame's output, for trails and simulations.

**Blur and symmetry**

- `xvg:feMotionBlur` – directional blur.
- `xvg:feRadialBlur` – zoom and spin blur.
- `xvg:feSlopeBlur` – blur, erode or expand along slopes of a height field: weathered edges, drips.
- `xvg:feSymmetry` – kaleidoscope folding.

### Adjusting a colour ramp

Use the unprefixed `colourMode` and `colourValues` on `xvg:feGradientMap` to recolour one layer in an SDR filter.
The adjustment acts on straight sRGB after interpolation and before banding and `alphaMode`.  It leaves the stops
and any shared gradient unchanged.  Keep masks, height fields and ramps that encode material properties untouched.

For a fixed 60° rotation, use `colourMode="hueRotate" colourValues="60"`.  For a Vuepoint control, declare a
numeric `xvg:param` and omit both attributes at the neutral value by returning the empty sequence `()` from each
template.  [Opal](../../../data/patterns/Stone/Opal.svg) uses a `fireHueShift` parameter with a default of 0°.

```xml
<xvg:feGradientMap in="fireHue" href="#opalSpectrum" result="fireColour"
  colourMode="{if ($fireHueShift = 0) then () else 'hueRotate'}"
  colourValues="{if ($fireHueShift = 0) then () else $fireHueShift}"/>
```

For `saturate`, use a multiplier of 1 as neutral and 0 for greyscale.
[Riverbed](../../../data/patterns/Stone/Riverbed.svg) applies `rockSaturation` to both rock palettes and leaves
the `traits` ramp alone because its channels control surface detail.

Invalid settings, alpha-changing matrices and adjustments in HDR filters cause a warning and leave the ramp
unadjusted.  See the [XVG reference](../../../docs/wiki/XVG-Reference-Manual.md#xvgfegradientmap) for all modes
and their value formats.  When adding a control, compare the default and explicit neutral renders with the original.

## Surface Maps and Materials

A filter's `xvg:maps` child exports its unlit albedo, height, normal, AO, roughness, metallic and reflectivity results.
Another document imports them with `feImage` and `xvg:outputMap`.  Read `Surface Maps`, `Material Map Values`
and `Standard Material Model` in the reference manual before writing either side.

**Exporting**

- Scalar maps hold 0 to 1 data from before lighting.  Keep Fresnel terms, highlight gains and exposure out of them, and
  never stretch a map to its observed range.
- Declare uniform finishes as maps, for example a `feFlood` in an SDR filter.  Scalar attributes on `xvg:feLighting`
  are not exported by inference.
- In an HDR filter a `feFlood` of 33% grey is read as 0.089.  Use `xvg:feMath` with scalar output for exact values.

**Importing**

- Use `xvg:feLighting materialModel="standard"` with `roughnessMap`, `metallicMap`, `reflectivityMap`, `occlusionMap`
  and `normalMap`.  These read stored red by default, or the channel named by `roughnessChannel` and its siblings.
- A missing map or an unpainted pixel uses the `roughness` (0.5), `metalness` (0) or `reflectivity` (0.5) attribute.
  Opaque black is a real zero.
- `reflectivity` drives both highlights and reflections, and `roughness` drives both highlight width and reflection
  blur.  Leave `specularConstant` at 1, and leave `fresnel` and `reflectionBlur` unset unless overriding the model.
- Configure a light source or matcap.  The standard model has no default light.
- Apply local caps and masks to the maps before lighting, and re-export the adjusted maps rather than lit values.
- If `xvg:param` must be used for a surface map, set `channel="red" transfer="stored"`.

The default `legacy` model is unchanged.  Do not add `materialModel="standard"` to an existing document without comparing
renders, because its highlights, reflections and ambient light on metals will all change.

## HDR Filters

Leave precision unset for ordinary SDR content.  To keep highlights above white through a filter, set
`xvg:precision="hdr"` on the `<filter>` and tone map before the result reaches the scene.  The scene must use
compliance `NONE` (see [Document Setup](#document-setup)); strict SVG 1 and SVG 2 scenes reject HDR filters.  Read
`### HDR Precision` and `### xvg:feToneMap` in the reference manual for the per-primitive behaviour.

### Keeping highlights through the filter

- Each supporting colour operation works in straight linear RGB with bounded alpha.  RGB may be negative or exceed
  one.  An HDR filter can capture child HDR filters through `SourceGraphic`.  Ordinary vector paints still
  rasterise as bytes before conversion to linear colour.
- A byte-only effect clips these values and quantises the result.  Keep such effects before lighting or after tone
  mapping when highlight detail matters.
- Use `xvg:feLighting` for combined lighting.  Its first input supplies height and its optional `in2` supplies
  albedo; a colour height source uses alpha.  Set `matcap="#env"` to read an earlier colour result named `env`.  A
  floating-point environment can carry light above one.  Use `xvg:intensity` on a child light to scale that light.
  Keep normal maps in their signed byte format.
- Name every shared result and bind inputs explicitly.
- `xvg:feMath` with `outputMode="image"` follows the filter's precision; `xvg:outputMode="hdr"` on Math requests
  linear colour explicitly.  For a scalar field, `<xvg:feChannel in="lit" channel="luminance"/>` extracts linear
  Rec. 709 luminance.

This bloom example adds the light above one back to the lit surface as a soft glow.  The visible object supplies
the albedo, and the enlarged filter region leaves space for the blur.

```xml
<filter id="bloom" x="-25%" y="-25%" width="150%" height="150%" xvg:precision="hdr">
  <feGaussianBlur in="SourceAlpha" stdDeviation="3" result="height"/>
  <xvg:feLighting in="height" in2="SourceGraphic" surfaceScale="10" diffuseConstant="0.6"
    specularConstant="2" specularExponent="32" result="lit">
    <feDistantLight azimuth="225" elevation="45" xvg:intensity="3"/>
  </xvg:feLighting>
  <xvg:feMath in="lit" operator="subtract" valueB="1" outputMode="image" result="delta"/>
  <xvg:feMath in="delta" operator="max" valueB="0" outputMode="image" result="bright"/>
  <feGaussianBlur in="bright" stdDeviation="5" result="halo"/>
  <feBlend in="halo" in2="lit" xvg:mode="plus" result="sum"/>
  <xvg:feToneMap in="sum" operator="aces" exposure="-1"/>
</filter>
```

### Loading an HDR SVG environment

Give the light sources in the panorama small HDR filters.  For example, a flood with
`flood-color="rgb(1000% 600% 250%)"` in an HDR filter emits linear RGB (10, 6, 2.5).  Leave that output
untoned.  An external `feImage` in an HDR filter preserves the active SVG output, including an HDR diffuse
map selected with `xvg:map`.  A final byte tone map in the source removes the peaks before import.

To keep just the environment in floating point inside an SDR filter, request `xvg:outputMode="hdr"` on the
external image.  The following pair uses an earlier `height` result and a panorama beside the host SVG.

```xml
<feImage href="hdr_panorama.svg" preserveAspectRatio="none" xvg:outputMode="hdr" result="env"/>
<xvg:feLighting in="height" in2="SourceGraphic" matcap="#env" matcapProjection="equirectangular"/>
```

Use HDR precision on the parent filter too when lighting must retain values above one for bloom.  Tone map
after adding the halo.  A standalone bitmap render clips untoned highlights.  An SDR image promoted to HDR
supplies decoded linear colour within its original range.  External HDR SVGs have a source size limit of
256 MiB at 16 bytes per pixel.  See `src/filter/tests/svgs/hdr_panorama_lighting.svg` for a comparison.

Fragment references such as `<feImage href="#lamp"/>` use SourceFX.  In an HDR filter the default image
mode preserves visible HDR filter output in the referenced branch.  SDR branches stay in byte colour.
Set `xvg:outputMode="hdr"` on the fragment to force linear floating-point capture in either filter precision.
All compliance modes preserve `xvg:outputMode` when parsing.  Rendering HDR colour requires compliance `NONE`.
An outer filter that ends in a byte tone map has already removed the highlights.

### Choosing a display curve

Exposure is measured in stops: 1 doubles the light and -1 halves it.  Use `xvg:feGrade` for exposure before further
processing, or the `exposure` attribute on `xvg:feToneMap` before its curve.  Using both adds the two exposures when
no other adjustment intervenes.

| `operator` | Behaviour |
|:-|:-|
| `clamp` | Clips to the display range.  Useful for checking the exposure scale. |
| `reinhard` | Preserves RGB ratios.  The default white point is 4; use `whitePoint="0"` for classic Reinhard. |
| `aces` | Narkowicz filmic fit. |
| `agx` | Compresses highlights in logarithmic exposure space. |
| `pbrNeutral` | Default.  Preserves linear response through 0.8 and desaturates bright highlights. |

Tone mapping preserves straight alpha.  The default output is sRGB bytes; `outputMode="hdr"` retains the mapped
values as linear floats between zero and one.  For raw radiance, evaluate the graph before tone mapping.  An untoned
HDR result drawn to the scene is clipped and encoded for byte composition.

### Checking HDR results

Rendering to PNG (see [Workflow](#workflow)) shows only the tone-mapped result.  To check the values themselves:

- Use `VectorFilter.Evaluate` with four floats per pixel to check the range.  In Tiri, sample red at
  `4 * (y * width + x)` and alpha three positions later.  Compare bloom energy by summing colour times alpha.
- For standalone `EffectXML` fragments, restore the filter's precision and the namespace on the wrapper.  Verify a
  full SVG save and reload when the filter itself is part of the test.
- Compare against the sheets in `src/filter/tests/svgs/hdr_tonemap.svg` and `hdr_bloom_lighting.svg`.  The
  calibration graphs in `src/svg/tests/test_filter_lighting_xml.tiri` isolate direct and reflected light.

## Thick Brushwork

Paint looks thick when each stroke is a separate object with its own colour, edges and shadow.  Dragging noise along a
direction field over the whole picture only combs the surface.  Choose a model by the length and number of the strokes:

| Strokes | Model | Method |
|:-|:-|:-|
| Long and curved, in thousands | `data/patterns/Stylise/OilPaint.svg` | `xvg:feFlow` strands |
| Short dabs, in any number | `data/patterns/Stylise/Pointillism.svg` | `xvg:feMath` grids with one dab in a cell |
| A few dozen large ones, in plaster or paste | `data/patterns/Surfaces/Stucco.svg` | `xvg:feMath` for each stroke |

### Shape of a realistic stroke

A stroke is not symmetrical.  It starts thin where the brush touches, thickens along its length, and ends in a ridge
where the brush lifts off.  Build the height from separate parts, with `along` and `across` running from -1 to 1 and
`inner` as the distance inside the outline:

- **Flat sheet.**  Keep the body level across its width and increase its thickness with `along`, from about a third or
  less at the start.  Do not round the height off towards every edge, as with `smoothstep(0, 0.35, inner)` alone.  The
  stroke then swells into a bulb at its end.
- **Narrow ridge.**  Add a lip that is highest at the outline and falls away inwards, `smoothstep(lip, 0, inner)`.
  Multiply it by a pressure that favours the far end and one side, such as
  `smoothstep(-0.5, 0.8, 0.75 * along + side * across)`, with `side` chosen at random as -0.55 or 0.55.  Feather out the
  opposite side.  Keep the lip more than a pixel wide, or it is lost on small strokes.
- **Blunt ends and straight sides.**  A start that tapers to a point looks like a leaf, and a shape that widens along
  its whole length looks like a drop.  Narrow the start to about 70% of the width and reach the full width before the
  middle.  Square off an ellipse by blending `abs(along)` towards its square before `hypot`.
- **Ragged, dry start.**  Subtract the bristle pattern from `inner` near the start only, so that the bristles touch down
  at different points.  Run faint grooves along the rest of the stroke, as a smooth sheet looks like plastic.
- **Paint beneath.**  Keep about 65% of the height below under the thin start and about 10% under the thick end.  More
  than that makes the top stroke look translucent, because the ridges of buried strokes show through it.

Judge the shape on a render with large strokes (30 pixels wide or more) and enlarge a crop of it.  At 8 pixels, a bulb
and a ridge look much the same.  Then check the default size, where the relief may need to be lower.

### Long strokes with `xvg:feFlow`

`OilPaint.svg` works as follows:

- **One stroke, many properties.**  `xvg:feFlow` in `streamlines` mode reads its parameter maps once per strand, at
  the seed.  Repeat the element with the same seed and geometry to draw each property of the same strokes: colour
  (`peakHeight` mapped from red, green and blue in turn, with `transfer="stored"`), `coverage`, cross-section,
  `direction` and `distance`.  Use `combineMode="over"` throughout.
- **Direction.**  Map `angle` from the outlines of the image, smoothed as a
  [direction field](#field-and-image-techniques).
- **Raised lips.**  Draw the cross-section with `profile="linear"` and shape it in `xvg:feMath`.  A profile that dips
  in the middle leaves ladder marks at every step of the strand.  Use the `distance` vector to thin the paint at the
  start and raise it at the end.
- **Rough outlines.**  Clean edges look like plastic ribbon and round caps like sausages.  Use `lineCap="butt"`, then
  read the colour and height through one `xvg:feLookup` map that adds noise and a slip along the stroke for each
  bristle.
- **Bristles.**  Drag fine noise along the `direction` output with `xvg:feSlopeBlur`, so that grooves follow each
  stroke.
- **Detail.**  Add a second set of smaller strokes and map `density` from the strength of the outlines.  Thin out the
  large strokes in the same places.
- **Light.**  Use a low distant light and request `shadows` in `features`, which is not on by default.

Large pages reach the strand limit of `xvg:feFlow` and the read limit of `xvg:feSlopeBlur` (see
[Hard limits](#hard-limits)), so widen the cells and reduce `samples` as the page grows.  A height-output
`feGaussianBlur` clamps to 0 to 1, so store relief as a fraction of its highest point.  The model peaks at 228 MB of
filter storage at 2560 × 1440, which leaves little room for more full-size fields.

### Short strokes on grids

`Pointillism.svg` has no limit on the number of strokes, so small dabs can cover a large page.  Each layer is a grid
at its own angle, with the rows shifted and some of the cells empty to hide the pattern.

- **One dab in a cell.**  Make the cell about 1.18 times the length of the dab.  The dab then has room to move, turn and
  have an uneven edge without reaching the next cell, so neighbouring cells need not be searched.
- **Random numbers.**  Hash the cell once with `fract(sin(...) * 43758.5453)` and derive the rest as
  `fract(dice * 57.1)`, `fract(dice * 113.3)` and so on.
- **Coverage.**  If a dab fills `share` of its cell, `n` layers cover `1 - (1 - share)^n`.  Calculate the number of
  layers from that, and confirm it by rendering black dabs on white.
- **One colour for each dab.**  Read the image at the middle of the dab with `xvg:feLookup` and `antialias="false"`.
  Place this lookup after the shape is calculated.  It splits the maths where few fields are in use, which took the
  model from over the storage limit to 240 MB at 2560 × 1440.
- **Direction.**  Read headings with `image-rendering="optimizeSpeed"`.  A blend of 0 and 180 degrees has no direction,
  and the dab fills its whole cell as a stray square.
- **Colours that mix in the eye.**  Store the image in OKLab, then vary the hue, chroma and lightness of each dab evenly
  in both directions.  Raise the chroma slightly to make up for the average of many hues, which is paler.
- **Long formulas.**  Group the steps of a layer in parentheses, or the list exceeds the
  [expression depth limit](#filter-regions-resolution-scale-and-textures).

## Field and Image Techniques

These constructions apply to any filter that works on numeric fields or on a supplied image.  The files named here are
in `data/patterns/Stylise/`.

**Blurring fields**

- **Choose the output mode.**  On `feGaussianBlur`, `xvg:outputMode="height"` clamps to 0 to 1.  Use `"native"` for
  vectors, signed values and values above 1, which it blurs per component without clamping.  The default image mode
  does not accept numeric fields.
- **Check the prefix of the edge mode.**  `feGaussianBlur` takes `edgeMode="wrap"`, `"duplicate"` or `"none"`
  unprefixed, but `xvg:edgeMode="mirror"` prefixed.  The opposite forms are ignored without a warning, and the blur
  then fades at the edge of the filter region.
- **Ignore transparent areas.**  To compare a pixel with its surroundings, blur `tone * alpha` and `alpha` separately
  and divide the first by the second.  Nothing has to be filled in behind a cut-out image (see `Clarity.svg`).
- **Smooth directions at twice their angle.**  Opposite sides of a line have opposite slopes, which cancel when they
  are averaged.  Double the angle, blur the vectors in `native` mode, and then halve it.
- **Smooth enlarged heights before lighting.**  A height field from a low `resolutionScale` leaves a mesh in glossy
  highlights.  Blur it at full size by about 0.7 of a coarse pixel.

**Lines and creases**

- **Constant line width.**  Divide the difference between a field and its nearest level by the slope from `xvg:feEdge`.
  This gives the distance to the line in pixels for any number of levels, without tracing.  Fade the lines out where
  the slope is near zero (see `Thermal.svg`).
- **Sharp creases.**  `xvg:feRefraction` and `xvg:feEdge` measure slope across neighbouring pixels, so a crease gains a
  false glint and a jagged edge.  Calculate the slope from the formula that made the height, and replace refracted
  pixels beside the crease with a blend of lookups from either side (see `Refraction.svg`).

**Warping and sampling**

- **Warp positions, not the image.**  Apply folds, rotations and displacements to a vector field of positions, then
  read the image once with `xvg:feLookup`.  `xvg:feSymmetry` and `xvg:feTransform` accept vectors, so several steps do
  not soften the image (see `Kaleidoscope.svg`).  `xvg:feSymmetry` offers only fixed rosettes.  For any other number of
  folds, fold the angle in `xvg:feMath`.
- **Keep jumps clean.**  Use `antialias="false"` where a remap jumps between strips or tiles, as antialiasing smears the
  jump.  Calculate the displacement from a whole row or cell number so that each jump falls on a pixel boundary.
- **Move colour with its coverage.**  To sample one channel separately, pack `colour * alpha` and `alpha` into a vector,
  move both with one lookup, and divide afterwards.  Transparent images otherwise gain dark fringes (see
  `ChromaticLens.svg`).

**Colour precision**

- **Grade in floating point without HDR.**  Extract red, green and blue as scalar fields, adjust them with
  `xvg:feMath` and `xvg:feGrade`, and assemble them once at the end.  The colours are rounded only once, so gradients
  stay smooth, and three scalars take less memory than one HDR surface (see `FilmStock.svg`).

**Repeating layouts**

- **Fit any page size.**  Round the layout to a whole number of repeats and derive the exact element size from it.  For
  the square lattice of `xvg:feCellStructure`, correct the proportions with `rescaleX`.  Herringbone and basket weave
  need fixed proportions, so scale the result with `xvg:feLookup` instead.
- **Distance to the joint.**  `xvg:fePaving` in `height` mode with no joint and a wide linear bevel gives a distance
  field, from which joints, bevels and wear can all be shaped (see `Grout.svg`).

**Environment light**

- **Cover the panorama.**  `feImage` output is clipped to the filter region.  Cap the panorama's size at that of the
  region, or part of the light is lost on small pages.
- **Tilt flat surfaces towards the light.**  A surface that faces the viewer reflects only the horizon of an
  equirectangular panorama.  Combine the turn and the tilt into one `matcapAxis` and `matcapRotation` (see
  `Emboss.svg`).
- **Keep the albedo's brightness.**  Light a white patch with the panorama, then divide the panorama by the result.
  Level surfaces then keep their own colours in any environment (see `styliseGroutSkyFX` in `Grout.svg`).

## Performance and Filter Design

Complex procedural documents and filter graphs are usually bottlenecked by memory traffic, broken `xvg:feMath`
fusion, antialiased `xvg:feLookup` explosions, or oversized filter surfaces rather than vector rasterisation.

### Profiling filters

Pass `--log-xapi` (log level 6) to `origo` to inspect per-step timings (`Filter effect: ... elapsed_us=...`),
how `xvg:feMath` primitives fused (`fused N steps, M live-outs`), and per-filter memory totals (`Filter storage:`).
Profile on a Release build when tuning performance; Debug builds exaggerate per-pixel scalar overhead.  In the
`Filter storage:` line, compare `peak_live_bytes` with the 256 MiB limit.  `allocated_bytes` is a running total and can
be higher.

### Hard limits

A primitive that exceeds its limit fails, and the **whole filter** then draws nothing.  The work grows with page size,
so an effect that works at 512 × 512 can vanish at 2560 × 1440.  Test the longest or densest settings at full size,
and derive caps from `$width * $height`.

| Primitive | Limit | At 2560 × 1440 |
|:-|:-|:-|
| All | 256 MiB of live surfaces in each filter | Four HDR surfaces, with little to spare |
| `xvg:feSlopeBlur` | 2^30 reads, about 8 for each sample | `samples` up to 34 |
| `xvg:feMotionBlur` | 2^30 reads, about 4 for each pixel of streak | Streaks of about 70 pixels |
| `xvg:feRadialBlur` | As for motion blur, and at most 257 samples | Streaks of about 70 pixels |
| `xvg:feFlow` | 100,000 strands, 500,000 cells and 2,000,000 segments | Widen the cells |
| `xvg:feIsoLine` | 2,000,000 vertices, which a detailed image can pass | Use the slope method for [lines](#field-and-image-techniques) |

- For longer streaks, run the blur at `resolutionScale="0.5"` and mix the original back in where the streaks are short.
- `xvg:feRadialBlur` does not fail at 257 samples, but gaps appear between them.  Close the gaps with a second blur of
  `sweep div 257`.
- Motion and radial blurs clip HDR colour.  Blur packed vectors of colour values to keep the highlights (see
  `data/patterns/Stylise/MotionBlur.svg`).

### MathFX expressions

Use a single `<xvg:feMath in="field" expression="smoothstep(0, 0.2, a) * (1 - v)^2"/>` for scalar or 2D vector maths.
Omit `operator`.  Only referenced inputs are read.  The names `a`, `b`, `c` use `in`, `in2`, `in3` or, for `none`, the
animatable constants `valueA`, `valueB`, `valueC`.  Preserved alpha is opaque without `a`.  Use `u`, `v` for normalised
pixel centres and `time` for scene seconds.  XVG templates expand first, e.g. `expression="a * {$gain}"`.

Names are case-sensitive.  Use `pi`, `tau`, `e`, floored `%` and right-associative power `^` (`-a^2` means `-(a^2)`).
Arithmetic precedes comparisons, then `and`, `or` and `cond ? t : f`.  Escape `<` and `&&` as `&lt;` and `&amp;&amp;`,
or use `lt(a,b) and ne(c,0)`.  All branches run.  Under `domainPolicy="error"`, select a safe divisor before dividing.

| Use | Functions |
|:-|:-|
| Shaping | `step(edge,x)`, `smoothstep(edge0,edge1,x)`, `mix(a,b,t)`, `lerp(a,b,t)`, `clamp(x,lo,hi)` |
| Rounding and bounds | `abs(x)`, `sign(x)`, `floor(x)`, `ceil(x)`, `round(x)`, `trunc(x)`, `fract(x)`, `mod(x,y)`, `min(x,y,...)`, `max(x,y,...)` |
| Powers | `pow(x,y)`, `sqrt(x)`, `inversesqrt(x)`, `hypot(x,y)`, `exp(x)`, `log(x)`, `exp2(x)`, `log2(x)` |
| Angles | `sin(x)`, `cos(x)`, `tan(x)`, `asin(x)`, `acos(x)`, `atan(x)`, `atan(y,x)`, `atan2(y,x)`, `radians(d)`, `degrees(r)` |
| Conditions | `lt(x,y)`, `le(x,y)`, `gt(x,y)`, `ge(x,y)`, `eq(x,y)`, `ne(x,y)`, `not(x)`, `select(cond,t,f)` |
| Vectors | `pos`, `vec2(x,y)`, `vec2(s)`, `dot(p,q)`, `length(p)`, `distance(p,q)`, `normalise(p)`, `.x`, `.y`, `.xx`, `.xy`, `.yx`, `.yy` |

Write coordinate warps and distance fields as vector expressions instead of `position`, `pack`, `vecX`, `vecY` and
`length` chains, e.g. `expression="pos + (vec2(a, b) - 0.5) * 0.2" outputMode="vector"`.  Other functions work on each
component, and scalars apply to both.

- A vector result needs `outputMode="vector"`, `image` or `hdr`.  In the default scalar mode the filter does not draw.
- A single value reads as `(s, s)` when combined with a vector (`a + pos`), but as `(s, 0)` when given directly to a
  swizzle or vector function (`a.y`, `length(a)`).  The second rule wins if both apply.
- The arguments of `vec2(x, y)` must be scalars, and an operand cannot be both kinds.  Use `vec2(a.x, a.y)`, not
  `vec2(a, a.y)`.
- `a * smoothstep(0.75, 0.3, length(pos - 0.5))` with `outputMode="image"` keeps the colour of `a`.  The mask is
  evaluated once for all channels.

### `xvg:feMath` fusion and numeric pipelines

Consecutive `xvg:feMath` steps with the same subregion, `resolutionScale` and colour space can fuse into a single
strip program (up to 192 steps, 48 virtual registers).  Fusion keeps intermediate values in cache and avoids
allocating surfaces for results used only within the program.  At default precision, `outputMode="image"` produces
`RGBA8`, which can end a numeric run but cannot start one.  In an HDR filter, `image` produces `RGBA_F32` and can
fuse with other HDR steps.  Check the profiling log to see which steps fused.

- **Group numeric and HDR steps separately.**  Fusion breaks whenever the output format switches between
  `RGBA_F32` and numeric (`scalar`/`vector`) fields.  Compute all geometry, coordinates,
  masks and blend weights in numeric steps first, then switch to `hdr` for colour blending.
- **Keep vectors in `vector` (`VECTOR_F32`) and `scalar` (`SCALAR_F32`) fields, not `hdr` colours.**  Numeric
  clusters run full SIMD without per-step HDR float-store conversion, allocate 1–2 registers per value instead of
  4, alias `vecX`/`vecY`/`pack` at zero cost inside a cluster, and support native SIMD `dot`, `length` and
  `normalise`.  For 3D math, pair a `VECTOR_F32` `(x, y)` with a `SCALAR_F32` `z` rather than storing triples in
  `RGBA_F32` with luminance-weighted dot hacks.
- **Prefer SIMD operators over scalar libm calls.**  Arithmetic, comparisons, `select`, `lerp`, `clamp`,
  `smoothstep`, `min`, `max`, `abs`, `sqrt`, `dot`, `length`, `normalise` and `position` vectorise.  Transcendental
  operators (`pow`, `exp`, `sin`, `cos`, `atan2`, `acos`) fall back to scalar libm calls—replace small integer
  powers such as Fresnel `pow(x, 5)` with repeated multiplies (`x²·x²·x`), and avoid recomputing shared dot
  products or constant expressions per pixel.
- **Keep live registers and live-outs low.**  Consume temporaries soon after producing them so registers retire
  within the 48-register budget; otherwise the cluster splits in half and spills live-outs to memory.

### `xvg:feLookup`

- **Pack coordinates into one `VECTOR_F32` `coordinates` map** instead of separate `xMap` and `yMap` scalars, and
  fold linear transforms into `scaleX`, `offsetX`, `scaleY` and `offsetY` rather than adding extra `feMath` steps.
- **Guard `antialias="true"` against unused or singular pixels.**  With antialiasing enabled, `LookupFX` estimates
  the local Jacobian from neighbouring map samples and takes up to 8×8 = 64 bilinear taps per pixel wherever
  coordinates compress or jump steeply (such as perspective horizons, `1/z` divisions or masked-out background).
  Give the lookup a tight subregion, clamp divisors away from zero, and `select` unused pixels to a constant
  coordinate (e.g. `0 0`) so discarded pixels drop to 1×1 sampling.
- **Disable `antialias` when it adds no detail.**  Use `antialias="false"` for already-blurred inputs, soft
  low-Fresnel reflections, 1:1 remaps and intermediate mask/height lookups.  Keep `antialias="true"` for crisp
  minified textures.

### Filter regions, resolution scale and textures

- **Bound supersampled (`resolutionScale > 1`) filters tightly.**  Intermediate surfaces are sized to the
  **filter region** scaled by `resolutionScale` and share a 256 MiB per-filter `FilterStorage` budget.  Give
  supersampled elements their own tight `<filter>` rather than placing them inside a full-canvas filter.
- **Use tight primitive subregions for partial bands or columns** (such as a table below a horizon, a water band
  inside a bowl, or a narrow stem).  Samples read outside a producer's subregion evaluate to zero in `xvg:feMath`.
  A subregion saves work but not storage, because each surface still covers the whole filter region.  To save storage as
  well, prepare small images in a small filter of their own and import them with `feImage href="#id"`.
- **Budget surfaces by format.**  Each pixel takes 4 bytes for an image or scalar, 8 for a vector and 16 for HDR.  At
  2560 × 1440 that is 15, 29 and 59 MB.  Build glows and other smooth HDR light at `resolutionScale="0.5"` or `"0.25"`,
  and return to full size only for the final sum.  Finish one colour or layer before starting the next so that its
  surfaces can be reused.
- **Supersample only when it fits.**  Choose `resolutionScale="2"` from a pixel count, for example
  `{if ($width * $height lt 1500000) then 2 else 1}`.
- **Skip disabled stages.**  When an optional blur or pre-pass is off, pass the name of the earlier result to the next
  primitive.  An `feOffset` that only copies its input costs a full surface.
- **Match `resolutionScale` to frequency content.**  Run wide `feGaussianBlur` passes, low-frequency procedural
  noise (`xvg:feFractalNoise`), and intermediate layers that are only ever viewed through a downstream blur at
  `0.5` or `0.25`.
- **HDR `feGaussianBlur` horizontal-pass caveat.**  In HDR filters, `feGaussianBlur` runs its horizontal pass
  across the full height of its input's subregion while choosing worker count from its own output height.
  Lowering `xvg:resolutionScale` reduces both passes; narrowing only the blur's output height without scaling may
  run fewer workers on the same horizontal work.
- **Use single-channel noise for monochrome textures.**  When only one channel of noise is needed, prefer
  `<xvg:feFractalNoise outputMode="height"/>` over 4-channel `feTurbulence` + `feColorMatrix`.
- **Size diffuse-only panoramas modestly.**  `xvg:feLighting` with `reflectivity="0"` and `matcapMode="environment"`
  integrates diffuse irradiance over the sphere, so a coarse environment image (e.g. `256×128`) matches a full
  panorama at a fraction of the image and lighting cost.
- **Keep `xvg:query` AST depth shallow.**  Long flat comma lists `(a, b, c, ...)` build deep left-associative
  trees that can hit the XQuery sandbox evaluation depth limit.  Split large generated graphs across multiple
  `<xvg:query>` elements or balance them with grouped parentheses `((a, b, ...), (c, d, ...))`.

## Workflow

1. Pick features from the tables above, then read the matching sections of `docs/wiki/XVG-Reference-Manual.md`.
   Use only attributes and values that the manual or the class documentation describes.  Do not guess at
   attribute names by analogy with other primitives.
2. Look for an existing document that uses the same elements (`grep -rl "feWeave" examples data src --include=*.svg`)
   and follow its structure.
3. Decide whether the document must also render in browsers.  If so, prefer `env()` over `param()`, put Kōtuku-only
   filters in a `<switch>` branch with a standard fallback last, and keep standard attributes alongside `xvg:`
   overrides (e.g. `type="saturate" values="0" xvg:type="deuteranopia"`).
4. Render the document and look at the result.  This requires an installed build:

   ```bash
   build/agents-install/origo .agents/skills/xvg-authoring/scripts/render_svg.tiri \
     src=path/to/doc.svg dest=/path/to/out.png --log-warning
   ```

   Supply parameters in the query string: `"src=doc.svg?petals=8&glaze=seagreen"`.  Write output into your
   scratchpad, not the repository.  Before reading large or repeated PNG renders back for visual inspection,
   downscale/convert them in scratch to compact JPEGs (~80–250 KB) so repeated iterations do not exceed the
   24 MiB inline media budget.

   Vuepoint renders from the command line too, and is the better choice for comparing settings or checking an edit:

   ```bash
   # Contact sheet of several parameter sets, labelled and limited to 512 pixels each (change with max-size=N)
   build/agents-install/origo apps/vuepoint.tiri file=doc.svg output=/path/to/sheet.jpg variant= \
     "variant=material=wood" "variant=material=metal&glass=true" --gfx-driver=headless --log-warning

   # Exit with an error and report the area that differs if doc.svg no longer matches a render or an older copy
   build/agents-install/origo apps/vuepoint.tiri file=doc.svg compare=/path/to/before.png --gfx-driver=headless \
     --log-warning
   ```

   Other options are `map=normal` (or another surface map), `background=checkerboard` (or a colour), `columns`,
   `no-labels` and `tolerance`.  Vuepoint also lists the problems recorded in the `Errors` field of the SVG object:
   invalid attributes, failed expressions, missing references and filters that could not be drawn.  Add `strict` to exit
   with an error if there are any.
5. Check stderr.  Invalid values are usually ignored with a warning and the default kept, so a document can render
   plausibly while ignoring an attribute.  Some SVG attribute warnings are only shown with `--log-api`, but Vuepoint
   lists them at any log level, as does the `Errors` field of the SVG object.
6. Test parameterised documents with and without each parameter so that the fallbacks are exercised.
7. Test large sizes up to 2560 × 1440 and no larger.  Render a copy with the root `width` and `height` changed to fit
   within that size, e.g. 1440 × 1440 for a square tile, because scaling with `<image>` can hide failures.  A filter
   that exceeds its storage limit can draw nothing or lose some of its inputs, so check both the image and the log
   (use `--log-api` if the cause is not shown).  Do not drop maps, reduce quality or split filters to support larger
   sizes such as 4K.

### Exporting an animation to MP4

Vuepoint's command-line `stream` mode pipes PNG frames directly to FFmpeg.  From the repository root, run
the following with `origo` and `ffmpeg` on your path.

```bash
origo apps/vuepoint.tiri file=src/svg/tests/animation/rotate.svg stream fps=24 duration=8 \
  --gfx-driver=headless --log-warning |
  ffmpeg -f image2pipe -framerate 24 -c:v png -i pipe:0 -c:v libx264 -pix_fmt yuv420p /tmp/rotate.mp4
```

Match FFmpeg's `-framerate` to Vuepoint's `fps` (default 60).  For indefinite loops, specify either a duration in
seconds (`duration=8`) or a frame count (`frames=192` at 24 fps).  Omit both to render a finite animation in full.

## Common Mistakes

- Missing namespace declaration: every `xvg:` element and template is then ignored.
- Prefixing attributes of Kōtuku elements (`<xvg:feCellular xvg:seed="1">`), or omitting the prefix on extension
  attributes of standard elements (`<feTile repeatMode="mirror">`).
- Using `var()` in a presentation attribute; use a `style` attribute or stylesheet instead.
- Placing the default branch of a `<switch>` first.
- Expecting `xvg:if` or `xvg:requiredParams` to gate a whole gradient, filter or other definition.
- Passing 8-bit images between primitives where heights are intended; use `xvg:outputMode="height"` throughout a
  lighting chain.
- Binding a surface map through `xvg:param` without `channel="red" transfer="stored"`, which decodes the data as sRGB.
- Carrying `specularExponent` or gain-scaling primitives from legacy lighting into `materialModel="standard"`.
- Placing a byte-only effect between HDR lighting and `xvg:feToneMap`, which clips the highlights; or drawing an
  untoned HDR result, which is clipped on composition.
- Setting `xvg:precision="hdr"` under `svg1`/`svg2` compliance, where the filter is rejected.
- Writing `xvg:edgeMode="wrap"` or an unprefixed `edgeMode="mirror"` on `feGaussianBlur`.  Both are ignored silently.
- Testing a blur, flow or contour effect only at a small size.  Exceeding a [hard limit](#hard-limits) on a larger page
  makes the whole filter disappear.
- Putting `image-rendering` on an `<image>` inside `<defs>`, where it is not supported.  Set
  `image-rendering="optimizeSpeed"` on `xvg:feLookup` for nearest-neighbour sampling.
- Setting `SVG.SetKey()` values after initialisation and expecting the existing scene to change.  They apply at the
  next parse.
- Interleaving `hdr` and `scalar`/`vector` `xvg:feMath` primitives, which breaks math fusion into tiny memory-bound
  passes.
- Placing `resolutionScale > 1` primitives inside a full-canvas `<filter>`, inflating intermediate surfaces and
  risking the 256 MiB per-filter storage cap.
- Leaving `antialias="true"` on an `xvg:feLookup` whose discarded or horizon pixels produce huge coordinate jumps
  (up to 64 taps per wasted pixel).
- Emitting dozens of filter primitives from one flat comma sequence in `<xvg:query>`, which can exceed the XQuery
  sandbox evaluation depth limit.

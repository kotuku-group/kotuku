# Effect Collection

This folder holds reusable SVG filter effects.  They are packaged as `effects.zip` and mounted under the read-only
`effects:` volume when the vector module loads.

Apply an effect by referring to it in the `Filter` field of any vector, or in a `filter` attribute in SVG:

```lua
viewport.filter = 'url(#effect:SoftGlow?radius=12)'
```

The category is optional if the name is unique, e.g. `url(#effect:Stylise/SoftGlow)`.  Names are case-insensitive and
parameters are case-sensitive.  `VectorScene.FindDef()` accepts the same references and returns the `VectorFilter`, which
can be drawn without a scene by calling `RenderTo()`.

To apply several effects to one vector, separate their references with spaces.  For example, to light the edges
of an icon and then add a glow, use

```lua
viewport.filter = 'url(#effect:Stylise/Emboss) url(#effect:Stylise/SoftGlow?radius=8)'
```

Each pass uses its own settings.  The next pass reads the previous image as `SourceGraphic` and its coverage as
`SourceAlpha`.  A pass that reads `BackgroundImage` still sees the scene behind the vector.  Local filters and
collection effects can appear in the same list.  Set `viewport.filter = 'none'` to clear it.

Exported documents embed the effects that they use.  An effect always renders with its own compliance level while it is
loaded from this collection, but an exported document has a single level.  An effect that depends on XVG features will
therefore not render if it is saved from a scene with `SVG1` or `SVG2` compliance and opened as a separate document.

For control over the outputs and animation of an effect, or to use a file from another location, create an SVG object
with its `Target` set to the vector:

```lua
svg = obj.new('svg', { target=viewport, path='effects:Stylise/SoftGlow.svg?radius=12' })
```

The effect remains in place if the SVG object is freed, unless the `ENFORCE_TRACKING` flag is set.

## GUI filter equivalents

The following effects use the parameter names and defaults of the corresponding `gui.effects` filters.  Lengths
such as `radius`, `width` and shadow offsets are fractions of the artwork's normalised diagonal.  On a 100 by 100
icon, `radius=0.06` reaches six units.  Use `%23` for the leading `#` of a hex colour in a query.

| GUI call | Effect | Parameters |
|---|---|---|
| `glow()` | `Stylise/Glow` | `colour`, `radius`, `strength` |
| `shadow()` | `Stylise/Shadow` | `colour`, `x`, `y`, `radius`, `opacity` |
| `halo()` | `Stylise/Halo` | `colour`, `radius`, `opacity` |
| `inset()` | `Stylise/Inset` | `colour`, `depth`, `x`, `y`, `opacity` |
| `border()` | `Stylise/Border` | `colour`, `width` |
| `paintPeel()` | `Stylise/PaintPeel` | `coverage`, `colour`, `shade`, `background`, `size`, `depth`, `azimuth`, `seed`, `light` |
| `cracks()` | `Stylise/Cracks` | `size`, `width`, `depth`, `colour`, `opacity`, `pattern`, `warp`, `azimuth`, `seed`, `light` |

For example, apply a mixed pattern of cracks and a gold halo to an icon with

```lua
viewport.filter = 'url(#effect:Stylise/Cracks?pattern=mixed&seed=5) url(#effect:Stylise/Halo?colour=%23ffba29)'
```

In a filter list, Halo, Inset and Border follow the alpha of the preceding pass.  In a GUI theme they always
follow the original silhouette.  Apply these effects before a shadow or glow to keep them on the artwork's edge.
Glow uses a relative blur radius, while SoftGlow takes a radius in user units.  The existing Stylise/Emboss
effect has its own lighting controls.  The `light` parameter has no `gui.effects` equivalent; see below.

## Scene lighting

Stylise/Emboss, Stylise/PaintPeel and Stylise/Cracks are lit by the scene's `VectorLighting` when it has one, so
that every lit effect in a window shares the same light.  Their `azimuth` and `elevation` parameters describe the
light that is used when the scene has no lighting, or when the scene's lighting declares no light sources.  Pass
`light=local` to always use those parameters:

```lua
viewport.filter = 'url(#effect:Stylise/Emboss?light=local&azimuth=90)'
```

Cracks keeps flat areas at their original brightness under any scene light, so only the grooves are shaded.

## Layout

| Source | Mounted as | Content |
|---|---|---|
| `data/effects/<Category>/<Name>.svg` | `effects:<Category>/<Name>.svg` | One effect |
| `data/effects/previews/<Category>/<Name>.json` | `effects:previews/<Category>/<Name>.json` | Optional preview presets for that effect |

Category and effect names are in camel-case with an initial capital, e.g. `Stylise/SoftGlow.svg`.  `previews` is
reserved and can't be used as a category.  Files in the root of this folder, such as this one, are not packaged.

To use a different collection, do one of the following before the vector module loads:

- Define `effects:`.  Vector leaves the mapping in place and doesn't mount the bundled collection.
- Define `effectsource:` as a folder containing an alternative `effects.zip`.

## Effect files

An effect file defines a filter and draws nothing itself:

```xml
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xvg="http://www.kotuku.dev/xmlns/svg">
  <title>Soft Glow</title>
  <xvg:params>
    <xvg:param name="radius" type="number" default="6" min="0" max="40" label="Radius"/>
  </xvg:params>
  <defs>
    <filter id="eidStyliseSoftGlow" x="-20%" y="-20%" width="140%" height="140%">
      <feGaussianBlur in="SourceGraphic" stdDeviation="{$radius}" result="glow"/>
      <feMerge>
        <feMergeNode in="glow"/>
        <feMergeNode in="SourceGraphic"/>
      </feMerge>
    </filter>
  </defs>
</svg>
```

- Declare `xmlns:xvg` if the effect uses any XVG feature.
- Do not include drawable elements such as `<rect>`, `<g>`, `<image>` or `<text>` outside of `<defs>`.
- The document can contain `<title>`, `<desc>`, `<defs>`, `<xvg:params>`, `<xvg:let>`, `<xvg:prolog>`, `<xvg:data>`
  and animation elements that target the filter or its primitives.
- `<defs>` contains one public `<filter>`, plus any curves, gradients, patterns or images that it needs.

### Public filter ID

Name the filter `eid<Category><Name>`, e.g. `eidStyliseSoftGlow` for `Stylise/SoftGlow.svg`.  Bundled effects must follow
this convention, because it keeps IDs unique when effects are embedded in exported documents.

The public filter is the first of these that exists:

1. The filter named `eid<Category><Name>`.
2. The filter referenced by `filter="url(#...)"` on the root `<svg>` element.
3. The only `<filter>` in the document.

A document that matches none of these is not a valid effect.

### Inputs and filter region

| The effect changes | Read from | Recommended region |
|---|---|---|
| The content it is applied to, within the area of that content | `SourceGraphic`, `SourceAlpha` | `filterUnits="objectBoundingBox"` (the default), with margins for any blur or offset |
| The whole viewport | `SourceGraphic`, `SourceAlpha` | `filterUnits="userSpaceOnUse" x="0" y="0" width="100%" height="100%"` |
| What is already painted behind the viewport | `BackgroundImage`, `BackgroundAlpha` | `filterUnits="userSpaceOnUse" x="0" y="0" width="100%" height="100%"` |

The bounding box of a viewport is measured from its child paths, not from its own dimensions.  An empty viewport
therefore has an empty box, so a background effect that uses `objectBoundingBox` would have no area to draw in.

For a blur in user units, start with the exact bounds and reserve three standard deviations on each side.
`Stylise/SoftGlow.svg` uses the following opening tag so one filter can serve several icon sizes.

```xml
<filter id="eidStyliseSoftGlow" filterUnits="objectBoundingBox" x="0" y="0" width="100%" height="100%"
        xvg:pad="{ceiling($radius * 3)}" color-interpolation-filters="sRGB">
```

`xvg:pad` adds local user units after the region is resolved.  Use one length for every side, two for vertical and
horizontal, three for top, horizontal and bottom, or four for top, right, bottom and left.  For example, a blur of 2
with an offset of 4 to the right and 8 down can use `xvg:pad="6 10 14 6"`.  Separate finite, non-negative lengths
with whitespace or commas.  Express percentages in the region attributes.  Padding requires compliance `NONE`.

When a filter is applied to a `VectorViewport` and either the host scene or the effect uses Kōtuku's default compliance
(`NONE`, including any effect that declares `xmlns:xvg`), percentages in a `userSpaceOnUse` region are relative to that
viewport's own dimensions.  A region of `x="0" y="0" width="100%" height="100%"` covers the viewport exactly, while
margins such as `x="-20%" y="-20%" width="140%" height="140%"` extend symmetrically beyond its edges into the parent for
glows and drop shadows.  Under strict SVG compliance (`SVG1` or `SVG2` on both the scene and the filter), percentages
remain relative to the parent viewport.

`BackgroundImage` and `BackgroundAlpha` are transparent unless the backdrop has an alpha channel.  If the scene
is drawn to a bitmap that has no alpha channel, create a parent of the viewport with the `ISOLATED` flag.  Only the content of that
parent is then included in the backdrop.

### Parameters

Declare every adjustable value with `<xvg:param>`, including a default, so that the effect works without any
parameters and clients can discover its controls from `SVG.ParamNames` and `SVG.ParamSchema`.

## Preview metadata

An effect can have a JSON file in `previews/` that lists presets for effect browsers:

```json
{
  "input": "source",
  "presets": [
    { "title": "Default", "params": {} },
    { "title": "Wide", "params": { "radius": "24" } }
  ]
}
```

- `input` (optional) is the way in which the sample image is supplied:
  - `"source"`: The sample is the content that the effect is applied to.  This is the default.
  - `"background"`: The sample is painted behind an empty viewport that has the effect.
  - `"none"`: The effect generates its own image and needs no sample.
- `presets` is an ordered list.  Each entry has a `title` for display and a `params` object.  Parameter names must
  match those declared by the effect, and all values are strings.

## Copyright

All SVG effects are created for distribution as part of the Kotuku Framework.  Effects are royalty free, can be modified and are freely distributable under the deed of CC0 1.0 Universal.  https://creativecommons.org/publicdomain/zero/1.0/deed.en

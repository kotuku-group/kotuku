/*********************************************************************************************************************

-CLASS-
SVG: Provides comprehensive support for parsing, rendering and animating SVG documents.

The SVG class serves as a complete solution for integrating Scalable Vector Graphics documents into applications.  It
parses SVG statements into a scene graph consisting of @Vector objects and related constructs, providing direct
programmatic access to all graphical elements.  The generated scene graph is accessible via the #Scene and #Viewport
fields, enabling real-time manipulation of individual elements.

Key capabilities include:

<list type="bullet">
<li>W3C-compliant SVG parsing with support for advanced features including gradients, filters, and patterns</li>
<li>SMIL animation support with automatic frame-based playback</li>
<li>Dynamic scene graph manipulation for real-time graphics modification</li>
<li>Flexible rendering targets via the #Target field for integration with existing UI components</li>
<li>Symbol-based graphics with macro-like functionality through #ParseSymbol()</li>
<li>Resolution-independent scaling with automatic adaptation to display characteristics</li>
<li>Export capabilities to multiple formats including PNG images</li>
</list>

The class supports both file-based loading via #Path and direct string-based parsing via #Statement.  SVG documents
can be integrated into existing scene graphs by setting the #Target field, or rendered independently through the
automatically created scene structure.

SVG content is composited in sRGB, as in web browsers.  The top-level @VectorViewport of each parsed document has its
@Vector.ColourSpace set to `SRGB`, and the `color-interpolation="linearRGB"` attribute opts an element and its
descendants into gamma-correct blending.  Symbols instantiated with #ParseSymbol() inherit the colour space of the
target viewport instead, as does a document parsed into a #Target scene that already has a viewport.

On gradients defined by stops, Kōtuku extends `color-interpolation` with `oklab`, `oklch` and `pigment`.  The `oklch` value
also accepts `shorter hue`, `longer hue`, `increasing hue` or `decreasing hue` after the colour space.
The default hue arc is `shorter hue`.  Setting one of the standard values (`sRGB`, `linearRGB`, `auto` or
`inherit`) on a gradient restores the default interpolation.  The extended values are ignored with a warning on
elements other than gradients.  See @Gradient.Interpolation and @Gradient.HueMethod.

<header>Parameters</header>

SVG documents can be parameterised, allowing a client to alter colours, text and other values without editing the
source document.  Values are supplied with #SetKey() prior to initialisation, or through the query string of the
#Path, for example `button.svg?glaze=seagreen&amp;label=Buy%20now`.  Query values are percent-decoded.  If a name is
defined by both #SetKey() and the query string, the #SetKey() value takes precedence.  A leading `--` is removed from
names supplied by either route, so `--glaze` and `glaze` refer to the same parameter.

A document can read a parameter in two ways.  The recommended way for styling is the CSS `env()` function, following
the CSSWG CSS Linked Parameters draft.  The document binds each parameter to a CSS custom property, with a default
value, and uses the property in its rules:

<pre>
&lt;style&gt;
  :root { --glaze: env(--glaze, #3f533b); --shade: env(--shade, #26331f); }
  .tile { fill: var(--glaze); stroke: var(--shade); }
&lt;/style&gt;
</pre>

Because this is standard CSS, web browsers render such a document with its default values.  `env(--name, fallback)`
reads the parameter `name`.  It can appear anywhere in a property value, including within a longer value such as
`stroke-dasharray` and within custom property values.  If the parameter is undefined, the fallback is used.  If there
is no fallback, the declaration is invalid and the property is unset.  Parameters never override custom properties
implicitly; a document opts in by binding them with `env()`.

The second way is the `param()` notation of the W3C SVG Parameters draft, which is written at the start of an
attribute value and is optionally followed by a fallback:

<pre>
&lt;rect fill="param(colour) red" stroke="param(outline) black"/&gt;
&lt;text content-value="param(label)"&gt;Default label&lt;/text&gt;
</pre>

The following rules apply to `param()`:

<list type="bullet">
<li>An attribute value that starts with `param(name)` is substituted as a whole: the entire value is replaced, and
any text following the closing parenthesis is the fallback.</li>
<li>As a Kōtuku extension, the list-valued attributes `points`, `values`, `transform`, `gradientTransform` and
`patternTransform` also accept inline expressions as individual items, e.g. `points="0,0 param(x, 10),20"`,
`values="0;param(mid, 0.5);1"` and `transform="translate(param(x, 0), param(y, 0)) scale(2)"`.  An inline expression
is written `param(name)` or `param(name, fallback)`, and its fallback ends at the matching closing parenthesis.  A
fallback may contain further inline expressions.  A value that starts with `param(name)` without a comma keeps the
whole-attribute meaning, although inline expressions within its fallback are still substituted.  Text in quotes and
names that merely end in `param`, such as `myparam(x)`, are left unchanged.  If an inline expression is undefined and
has no fallback, or is malformed (e.g. unbalanced or with an invalid name), the entire attribute is treated as absent.
Supplied values are inserted as-is and are not expanded further.</li>
<li>Names are case sensitive.  If a name is undefined, the fallback is used.  If there is no fallback, the attribute
is treated as though it were absent and its initial value applies.  A parameter that is defined with an empty value
is not replaced by the fallback.</li>
<li>`param()` is also recognised in `style` attributes and `&lt;style&gt;` sheets, and in custom property values,
provided that it forms the entire value of the property after substitution.</li>
<li>Inline expressions are also recognised in `style` declarations of the supported attributes, e.g.
`transform: translate(param(x, 0), 0)`.</li>
<li>Other viewers do not implement `param()` and treat the attribute as invalid.</li>
</list>

The following rules apply to both forms:

<list type="bullet">
<li>The `id` attribute is never substituted, so that references to the element remain stable.</li>
<li>The `content-value` attribute of a `&lt;text&gt;` element replaces its text content.  If the parameter is
undefined and there is no fallback, the element's own text is retained.</li>
<li>A `&lt;use&gt;` element may contain `&lt;param name="..." value="..."/&gt;` children that apply to that instance
only.  They override document values for `param()` and `env()` references inside the instance, and are inherited by
nested `&lt;use&gt;` instances.  These values apply before resolving `env()` bindings in the instance's copy of the
`&lt;use&gt;` element's custom properties, including inherited `:root` bindings and properties derived from them.
Elements outside the instance retain their document values.  Explicit custom property values on `&lt;use&gt;` and
declarations inside the content retain their priority.  The `&lt;param&gt;` values themselves resolve against the
enclosing scope, so `&lt;param name="glaze" value="param(glaze) red"/&gt;` forwards an enclosing value.
Gradients that reference parameters are instantiated separately for each distinct set of values.  Clip paths, masks,
filters, markers and patterns use document values.</li>
<li>An `&lt;image&gt;` element that references an SVG document may also contain `&lt;param&gt;` children.  They are
appended to the href as query parameters, overriding values of the same name in the href, and are resolved against the
active scope so that values can be forwarded, e.g. `&lt;param name="colour" value="param(colour) red"/&gt;`.
`&lt;param&gt;` children are ignored for other image formats.</li>
</list>

Values set with #SetKey() after initialisation do not alter the existing scene graph.  They are applied by the next
parse, e.g. via #DataFeed(), and to symbols instantiated with #ParseSymbol().

<header>Conditional processing</header>

Use `xvg:requiredParams` to select whole elements by SVG parameter value.  On an eligible element a failed
condition suppresses the element and its descendants, including outside a `&lt;switch&gt;`.  A `&lt;switch&gt;`
selects its first child whose conditions all pass.  `requiredExtensions` requires every URI in its list to be
supported.  A non-empty `systemLanguage` passes in any locale.

The attribute accepts white-space-separated tests, all of which must pass:

<pre>
Test             Passes when
name             The parameter is defined, including a defined empty value
!name            The parameter is undefined
name=value       The parameter is defined and equals the value
name=a,b         The parameter is defined and equals a or b
name!=value      The parameter is undefined or differs from the value
name!=a,b        The parameter is undefined or differs from every listed value
</pre>

Names and values are case sensitive.  A leading `--` is removed from a name.  Use `name=` to match a defined
empty value.  Values are percent-decoded after splitting, so `%20`, `%2C` and `%3D` represent a space, comma
and equals sign respectively.  The condition is evaluated as written, without `param()` substitution.  Empty
or malformed conditions fail and generate a warning with the source line number.

Bind the attribute prefix to `http://www.kotuku.dev/xmlns/svg` or `http://www.kotuku.dev/namespaces/kotuku`.
Declaring either namespace sets @VectorScene.Compliance to `NONE` on scenes owned by the SVG object.

Tests read instance parameters, document expressions, #SetKey() values and the query string in that order.
CSS custom properties are outside this lookup, including those declared on a `&lt;use&gt;`.  A referenced graphic
is tested in its instance scope.  #ParseSymbol() uses the current document values and creates fresh nested
instances.  For existing content, values set with #SetKey() take effect at the next parse.

Definitions such as gradients, symbols, clip paths, masks, filters and patterns are exempt from ordinary gating.
An explicit `&lt;switch&gt;` in a pattern tile uses document parameter values.  Clip paths, masks and filters also
use document values.  To select between filter effects, switch the element that uses the filter.

<pre>
&lt;switch&gt;
  &lt;rect xvg:requiredParams="lighting=off" requiredExtensions="http://www.kotuku.dev/TR/Kotuku/1.0"
    class="swatch" filter="url(#flat)"/&gt;
  &lt;rect class="swatch" filter="url(#lit)"/&gt;
&lt;/switch&gt;
</pre>

Put the default branch last.  Renderers that ignore the Kōtuku attribute may choose a guarded branch whenever
it comes first.  Use `requiredExtensions="http://www.kotuku.dev/TR/Kotuku/1.0"` to reserve a branch for Kōtuku.

<header>XVG Expressions</header>

Declaring either Kōtuku namespace enables XQuery expressions in SVG attributes.  For example, this document
uses `margin` from #SetKey() and defaults to 4:

<pre>
&lt;svg xmlns="http://www.w3.org/2000/svg" xmlns:xvg="http://www.kotuku.dev/xmlns/svg" viewBox="0 0 40 20"&gt;
  &lt;xvg:let name="margin" expr="xvg:clamp(xvg:num('margin', 4), 0, 10)"/&gt;
  &lt;rect x="{$margin}" width="{$xvg:viewWidth - 2 * $margin}" height="20" xvg:if="$margin &lt; 10"/&gt;
&lt;/svg&gt;
</pre>

Place `&lt;xvg:let&gt;` directly under the root `&lt;svg&gt;` or under `&lt;defs&gt;`.  Declarations run in document
order and read earlier declarations.  A declaration that reads its own name gets the incoming #SetKey() or query
value.  Derived values are available to `param()`, CSS `env()` and XQuery.  #ParseSymbol() recomputes declarations
using the current inputs and applies them to the new instance.

Inside `&lt;use&gt;` or `&lt;image&gt;`, a child such as `&lt;xvg:param name="width" expr="$size * 2"/&gt;`
evaluates in the enclosing scope.  The result overrides the parameter in the cloned graphic or is passed to the
referenced SVG image as a query parameter.  An empty sequence makes a derived or instance parameter undefined.
A computed empty string remains defined.

Use `&lt;xvg:prolog&gt;` under the root `&lt;svg&gt;` or `&lt;defs&gt;` to share XQuery declarations.  Multiple
blocks are read in document order.  Use CDATA for declarations that contain unescaped XML characters.  Shared
functions, namespaces and variables are available to document expressions and #ParseSymbol().

Use `&lt;xvg:data id="sales"&gt;` in the same scope to bind a dataset.  `$sales` and `xvg:data('sales')` can
access its value.  XML binds the top-level elements and supports axis navigation.  JSON binds maps, arrays and
atomic values, with null represented by an empty sequence.  Select JSON for inline data with `type="json"`.

The `href` attribute accepts XML or JSON data URIs and local files.  The default file policy confines datasets
to the SVG file's folder and its descendants.  `ALLOW_EXTERNAL_DATA` permits additional local files, including
files referenced by statement-backed SVGs.  Dataset inputs have a 4 MiB limit.  Remote loading is disabled.

Use `&lt;xvg:query&gt;` to produce SVG elements or text before CSS matching and ID lookup.  Provide the expression
in an `expr` attribute, in CDATA or as text mixed with direct element constructors.  Queries run once at document
parse time, with a limit of 4,096 generated nodes.  Generated attributes are literal and can be styled by the
document's CSS.  Use XQuery conditionals inside the generating expression.

Use `{expression}` within an attribute and double braces (`{{` or `}}`) for literal braces.  A single expression
that evaluates to the empty sequence leaves the attribute absent.  In a template containing literal text or multiple
expressions, an empty sequence contributes no characters.  A malformed template, failed evaluation or non-finite
numeric result leaves the attribute absent.  Inserted text is used verbatim.  Use `content-value` for text content
and `env()` in CSS.  Attribute templates leave IDs, CSS declarations and expression attributes unchanged.

`xvg:if` takes an XQuery expression directly.  An eligible element and its descendants are rendered when the
expression has a true effective boolean value.  A `&lt;switch&gt;` selects its first passing child.  Instance
conditions and templates use the instance's parameter overrides.

Read parameters as `$name`.  Finite decimal values, including exponents, become numbers.  Other values, including
identifiers with leading zeroes and measurements with unit suffixes, stay strings.  Missing parameters give the
empty sequence.  `$xvg:viewWidth` and `$xvg:viewHeight` are taken from the document view box or from fixed root
dimensions when autoscaling is off.

<list type="bullet">
<li>`xvg:param(name, default?)` reads a parameter with automatic numeric conversion.  `xvg:num(name, default?)`
expects a finite decimal.  `xvg:str(name, default?)` returns the original text.  The default is used when the
requested value is unavailable.  `xvg:defined(name)` also recognises empty strings.</li>
<li>`xvg:clamp(value, lower, upper)` bounds a value.  `xvg:lerp(start, end, fraction)` interpolates between two
values.  `xvg:deg(radians)` and `xvg:rad(degrees)` convert angles.</li>
<li>`xvg:fmt(value, decimals?)` formats a finite number.  Specify an integer from 0 to 12 for fixed decimal places.</li>
</list>

All expressions run with @XQuery.Evaluate() sandbox limits.  External document, collection and text access and
module imports are disabled.

<header>CSS Custom Properties</header>

CSS custom properties (`--name: value`) and `var()` are supported in `&lt;style&gt;` sheets and `style` attributes,
with the semantics of CSS Custom Properties Level 1:

<list type="bullet">
<li>Custom properties are inherited, and the cascade follows importance, specificity and source order, as for other
properties.  Names are case sensitive.  `:root` matches the outermost `&lt;svg&gt;` element.</li>
<li>`var(--name, fallback)` uses the fallback if the property is undefined.  A fallback may contain further `var()`
and `env()` references.</li>
<li>A custom property that refers to itself through a cycle of `var()` references is invalid.</li>
<li>A declaration that uses `var()` or `env()` replaces any presentation attribute of the same name.  If its value
cannot be resolved, the property is unset, as in CSS, rather than falling back to the presentation attribute.  A
declaration that is syntactically invalid is ignored and earlier values are kept.</li>
<li>Custom properties declared on a `&lt;use&gt;` element are inherited by the referenced content, and declarations
within that content override them.  Nested instances inherit from the enclosing `&lt;use&gt;`.  As in web browsers,
the content does not inherit from the ancestors of the referenced element.</li>
<li>Gradients, patterns, clip paths, masks, filters and markers resolve `var()` from their own position in the
document, not from the element that references them.</li>
</list>

Custom property values are re-serialised by the CSS parser rather than kept as raw token text, so spacing and the
spelling of some tokens may differ from the source.  `var()` and `env()` are not supported in presentation attributes
such as `fill="var(--glaze)"`, consistent with web browsers.  `@property` and pseudo-classes other than `:root` are
not supported.

<header>Images in Filters</header>

An `feImage` primitive that references an element, such as `href="#map"`, draws that element at its own size with the
origin of its user space at the top-left corner of the primitive subregion.  This matches web browsers.  If the
subregion is not set it defaults to the filter region, so the element moves with the filtered element.  It is then
offset from content drawn in user space, such as a pattern fill of the same map.

To draw the referenced element in the user space of the filtered element, give `feImage` `x="0"` and `y="0"`, and a
`width` and `height` that cover the filter region.  This applies when `primitiveUnits` is `userSpaceOnUse`, which is
the default.  The output is clipped to the filter region as usual.  Use the same attributes on every `feImage` that
supplies a texture map, so that the albedo, height and normal maps of a material align with each other and with the
document.

<pre>
&lt;filter id="material" x="0" y="0" width="1" height="1"&gt;
  &lt;feImage href="#albedoMap" x="0" y="0" width="1000" height="600" result="albedo"/&gt;
  &lt;feImage href="#normalMap" x="0" y="0" width="1000" height="600" result="normals"/&gt;
  ...
&lt;/filter&gt;
</pre>

On an `feImage` with an external file reference, `xvg:outputMode="height"` supplies a floating-point height map.
16-bit greyscale PNGs retain their full sample precision.  For other images, `xvg:heightChannel` selects the
stored channel as `R` (default), `G`, `B`, `A` or `luminance`.  The values are resampled as heights without colour
conversion.

On an `feImage` that references an element with `href="#id"`, `xvg:outputMode="height"` captures branch alpha as
a floating-point height.  Continuous gradient interpolation retains the small changes in slope used to light a
hemispherical gradient (`easing="circleIn"` on a two-stop radial gradient).  See @SourceFX for the capture
rules and 8-bit fallbacks.  This attribute is ignored in `SVG1` and `SVG2` compliance modes.

<pre>
&lt;feImage href="#clay" x="0" y="0" width="500" height="320" xvg:outputMode="height" result="height"/&gt;
</pre>

To repeat a map, limit the primitive that supplies it to a single tile with `x`, `y`, `width` and `height`, then pass
its result to `feTile`.  The tile repeats across the subregion of `feTile`, which defaults to the filter region, with
copies aligned to the tile's own position.  `feTile` keeps the data kind of its input: a normal map from
`xvg:feNormalMap` is still read as normals by `feDisplacementMap`, and a floating-point height from
`xvg:outputMode="height"` is repeated at full precision.  See @TileFX for how tiles that do not cover whole pixels
are resampled.

<pre>
&lt;feImage href="#normalMap" x="0" y="0" width="512" height="512" result="normalTile"/&gt;
&lt;feTile in="normalTile" result="normals"/&gt;
</pre>

Kōtuku extension attributes on `feTile` select the tile and arrange its copies.  They are ignored by other SVG
renderers, which repeat the input's subregion as for plain `feTile`.

<list type="bullet">
<li>`xvg:tileX`, `xvg:tileY`, `xvg:tileWidth` and `xvg:tileHeight`: the rectangle of the input that is repeated,
interpreted as for `x`, `y`, `width` and `height`.  Each one that is omitted falls back to the input's subregion, or
to the filter region for a standard source, so a patch of `SourceGraphic` can be repeated directly.  Sets
@TileFX.TileX, @TileFX.TileY, @TileFX.TileWidth and @TileFX.TileHeight.</li>
<li>`xvg:originX` and `xvg:originY`: the position at which an unshifted copy of the tile starts.  The default is the
corner of the tile.  Sets @TileFX.OriginX and @TileFX.OriginY.</li>
<li>`xvg:repeatMode`: `repeat` (the default) or `mirror`, which reflects alternate copies so that tiles with
mismatched opposite edges join continuously.  Sets @TileFX.RepeatMode.</li>
<li>`xvg:resampleMethod`: the numeric `VSM` value for tiles that do not map to whole pixels, as written by
@VectorFilter.EffectXML.  Sets @TileFX.ResampleMethod.</li>
</list>

<pre>
&lt;feTile in="SourceGraphic" xvg:tileX="40" xvg:tileY="40" xvg:tileWidth="32" xvg:tileHeight="32"
  xvg:repeatMode="mirror"/&gt;
</pre>

<header>Lighting Extensions</header>

Declaring a Kōtuku namespace enables the enhanced lighting of @LightingFX by default (see #Init()).
The attributes below configure `feDiffuseLighting` and `feSpecularLighting`.  Any prefix bound to the Kōtuku
namespace can be used.

<list type="bullet">
<li>`xvg:features`: `all`, `none`, or a space-separated list of `dequantise`, `sharpen`, `cavity`, `detail`,
`shadows`, `specular-aa`, `dequantise-wide` and `local-shadows`.  Sets @LightingFX.Features.  The default is `all`,
which enables every feature.</li>
<li>`xvg:cavity`: strength of the darkening of creases and pits, 0 or greater, default 0.25.  Sets
@LightingFX.Cavity.</li>
<li>`xvg:detail`: relief multiplier for fine detail, 1 or greater, default 1.5.  Sets @LightingFX.Detail.</li>
<li>`xvg:penumbra`: width of the soft edge of shadows in degrees, 0 or greater, default 2.  Sets
@LightingFX.Penumbra.</li>
<li>`xvg:ambient`: a colour, or `none` (the default).  Ambient light added to the diffuse light; its alpha scales
it.  Sets @LightingFX.Ambient.  It has no effect on `feSpecularLighting`.</li>
<li>`xvg:normalMap` selects the named image result of an earlier primitive for RGB surface directions.
Sets @LightingFX.NormalMap.  The primary input still supplies height.</li>
<li>`xvg:normalConvention`: `y-down` (the default) or `y-up`, the direction of Y in the green channel of the
normal map.  Most texture libraries and Blender export `y-up` (OpenGL) maps; DirectX tools export `y-down`.  A wrong
value swaps the shading of slopes that face up and down the image.  Sets @LightingFX.NormalConvention.</li>
<li>`xvg:normalStrength`: 0 or greater, default 1.  Multiplies the X and Y components of the normal map, so 0
flattens it and values above 1 exaggerate it.  Sets @LightingFX.NormalStrength.</li>
<li>`xvg:occlusionMap` selects the named result of an earlier primitive as an ambient occlusion map, in which white
is fully exposed and black fully occluded.  It darkens the ambient light and the matcap, but not the light of the light
sources.  Sets @LightingFX.OcclusionMap.  It has no effect on `feSpecularLighting`.</li>
<li>`xvg:occlusionChannel`: `R` (the default), `G`, `B`, `A` or `luminance`, the channel of the occlusion map to
read.  Packed ORM maps store occlusion in `R`.  Sets @LightingFX.OcclusionChannel.</li>
<li>`xvg:occlusionStrength`: 0 or greater, default 1.  The occlusion `ao` is applied as
`1 + strength * (ao - 1)`, so 0 disables the map.  Sets @LightingFX.OcclusionStrength.</li>
<li>`xvg:roughnessMap` selects the named result of an earlier primitive as a roughness map, in which black is
smooth and white fully rough.  Each pixel's roughness sets its own specular exponent, so smooth areas have narrow,
bright highlights and rough areas broad, dim ones.  `specularExponent` remains the exponent at which the specular
constant is calibrated, and pixels that the map does not cover use it.  Sets @LightingFX.RoughnessMap.  It has no
effect on `feDiffuseLighting`.</li>
<li>`xvg:roughnessChannel`: `R` (the default), `G`, `B`, `A` or `luminance`, the channel of the roughness map to
read.  Packed ORM maps store roughness in `G`.  Sets @LightingFX.RoughnessChannel.</li>
<li>`xvg:aoStrength`: 0 or greater, default 0.  Darkens the ambient light and the matcap in hollows of the height
map, by tracing the horizon around each pixel; 0 disables it.  Sets @LightingFX.AOStrength.  It has no effect on
`feSpecularLighting`.</li>
<li>`xvg:aoRadius`: 0 or greater, default 16.  The distance searched for occluding heights, in primitive units.
Sets @LightingFX.AORadius.</li>
</list>

The light source elements `feDistantLight`, `fePointLight` and `feSpotLight` accept these attributes, which set the
light's options with @LightingFX.SetLightOptions():

<list type="bullet">
<li>`xvg:colour`: the colour of this light, in the syntax of `lighting-color`.  If it is omitted the light takes
the primitive's `lighting-color`, which defaults to white.  On `xvg:feLighting` the channels of `rgb()` can be
negative, as in `rgb(-50% -50% -50%)`, for a fill light that removes light from the surfaces that face it.  The
standard elements limit each channel to 0 - 1.</li>
<li>`xvg:intensity`: a multiplier of the light's colour, 0 or greater, default 1.  Zero turns off the light's
direct light.</li>
<li>`xvg:range`: for point and spot lights, the distance at which the light fades to nothing, in the units of its
`z` coordinate, or `none`.  The light is at full strength at the point of the surface nearest to it and falls with the
square of the distance from there.  Omitting it, `none` and 0 leave the light unlimited.  A distant light cannot
have a range; the attribute is reported and ignored.</li>
<li>`xvg:shadows`: `true` (the default) or `false`.  With `false` the light casts no shadows.  Point and spot
lights cast shadows with the `local-shadows` feature, and distant lights with `shadows`.</li>
</list>

An invalid value is ignored and the default is kept.  Other renderers are expected to ignore attributes in an unknown
namespace and draw the standard SVG lighting.

A light source element can be animated with `animate` and `set` children, as in web browsers.  They animate the
numeric attributes of the light's own type: `azimuth` and `elevation` of `feDistantLight`, `x`, `y` and `z` of
`fePointLight`, and those plus `pointsAtX`, `pointsAtY`, `pointsAtZ`, `specularExponent` and `limitingConeAngle` of
`feSpotLight`.  The animations move the light in place with @LightingFX.SetLight(), so its `xvg:` options and its
place among the lights of `xvg:feLighting` are kept.  Other attributes and an `href` to another element are
reported and ignored, and the light's colour cannot be animated.  An exported document does not include the
animations.

<pre>
&lt;feSpotLight x="180" y="120" z="120" pointsAtX="820" pointsAtY="330" limitingConeAngle="40"&gt;
  &lt;animate attributeName="pointsAtX" values="820;580;340;580;820" dur="16s" repeatCount="indefinite"/&gt;
&lt;/feSpotLight&gt;
</pre>

<pre>
&lt;svg xmlns="http://www.w3.org/2000/svg" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="relief"&gt;
    &lt;feDiffuseLighting in="SourceAlpha" surfaceScale="8" xvg:features="shadows cavity" xvg:penumbra="4"&gt;
      &lt;feDistantLight azimuth="225" elevation="35"/&gt;
    &lt;/feDiffuseLighting&gt;
  &lt;/filter&gt;
&lt;/svg&gt;
</pre>

The `xvg:feLighting` element is the `COMBINED` type of @LightingFX.  It lights an albedo with diffuse, specular and
ambient light in one primitive.  The `in` attribute selects a floating-point height result or an image whose alpha
supplies the height.  The `in2` attribute selects the albedo, which defaults to opaque white.  It accepts
`surfaceScale`, `diffuseConstant`, `specularConstant`, `specularExponent`, `kernelUnitLength` and `lighting-color`.
Use `normalMap` to supply an RGB normal map from an earlier primitive, such as an image loaded by `feImage`,
`occlusionMap` to supply an ambient occlusion map, and `roughnessMap` to supply a roughness map.
The extension attributes above can omit their prefix because the element is already in the Kōtuku namespace.
The element also accepts these material attributes:

<list type="bullet">
<li>`metalness`: 0 for a dielectric surface (the default) to 1 for a metal, whose highlights take the albedo's colour
and which has no diffuse light.  Sets @LightingFX.Metalness.</li>
<li>`fresnel`: reflectance at normal incidence, 0 to 1.  A non-zero value enables a Fresnel term that brightens
highlights on steep slopes and edges; 0.04 suits most dielectrics.  The default is 0, which disables it.  Sets
@LightingFX.Fresnel.</li>
<li>`wrap`: 0 to 1, default 0.  Extends diffuse light past the terminator, for wax, paper and skin.  Sets
@LightingFX.Wrap.</li>
<li>`anisotropy`: 0 to 1, default 0.  Stretches highlights into streaks at right angles to the brush direction, for
brushed metal; at 1 they are ten times as long as they are wide.  Sets @LightingFX.Anisotropy.</li>
<li>`anisotropyAngle`: the direction of the brushing in degrees, measured as the `azimuth` of `feDistantLight` is.
The default is 0, which brushes along the X axis.  Sets @LightingFX.AnisotropyAngle.</li>
<li>`matcap`: the path of a matcap image, an image of a sphere that reflects an environment, which adds reflections
such as those of chrome or glass.  The path is relative to the document's folder.  Absolute paths, volume names,
parent folder components and paths that resolve outside that folder are refused.  If the image cannot be loaded, a
warning is logged and the surface is drawn without it.  Sets @LightingFX.MatcapPath.  A value of `#name` instead
refers to the primitive with `result="name"`, which must precede this element.  Its result is the matcap, framed by
its primitive subregion, so that a matcap can be built from floods, turbulence, an image or a blur in the same
filter.  Sets @LightingFX.MatcapEffect.</li>
<li>`matcapMode`: `reflect` (the default) adds the matcap to the specular light as a reflection.  `light` uses it as
the diffuse light instead, as a lit sphere for painted, toon and clay looks.  `environment` uses it for both: it
lights non-metallic surfaces from the directions that they face, alongside the light sources, and adds the
reflection.  Sets @LightingFX.MatcapMode.</li>
<li>`matcapProjection`: `sphere` (the default) reads the matcap as an image of a sphere.  `equirectangular` reads
it as a 360 by 180 degree panorama, as used for environment maps, which covers every direction.  Sets
@LightingFX.MatcapProjection.</li>
<li>`matcapBrightness`: 0 or greater, default 1.  Multiplies the matcap's light; values above 1 suit dim
environments.  Sets @LightingFX.MatcapBrightness.</li>
<li>`matcapSaturation`: 0 or greater, default 1.  0 makes the matcap grey and values above 1 strengthen its colours.
Sets @LightingFX.MatcapSaturation.</li>
<li>`matcapRotation`: an angle in degrees, default 0.  Rotates a sphere matcap around the view axis, or a panorama
around `matcapAxis`.  Sets @LightingFX.MatcapRotation.</li>
<li>`matcapAxis`: three numbers, separated by spaces or commas, that give the X, Y and Z of the axis around which a
panorama rotates.  At least one must be non-zero.  The default is `0 1 0`, which turns the panorama around the
vertical.  Sets @LightingFX.MatcapAxisX, @LightingFX.MatcapAxisY and @LightingFX.MatcapAxisZ.</li>
<li>`reflectivity`: 0 or greater, default 1.  Multiplies the matcap's reflection, but not the highlights of the
light sources; use `specularConstant` for those.  Sets @LightingFX.Reflectivity.</li>
<li>`reflectionBlur`: 0 to 1, default 0.  Blurs the matcap's reflection, from a sharp mirror at 0 to the broadest
blur at 1, for rough and satin surfaces.  Sets @LightingFX.ReflectionBlur.</li>
<li>`aoStrength` and `aoRadius`: darken the ambient light and the matcap in hollows of the height map.  They are
described with the lighting extensions above.</li>
</list>

The material settings `metalness`, `anisotropy`, `anisotropyAngle`, `specularConstant`, `reflectivity` and
`reflectionBlur` can also vary from pixel to pixel, through the `xvg:param` children that are described later in
this section.

<pre>
&lt;feImage href="studio.png" result="env"/&gt;
&lt;xvg:feLighting in="height" in2="albedo" surfaceScale="10" matcap="#env" matcapMode="environment"
    matcapProjection="equirectangular" matcapBrightness="2.5" reflectionBlur="0.25" aoStrength="0.8"&gt;
  &lt;xvg:param target="reflectivity" in="shine" min="0" max="1"/&gt;
&lt;/xvg:feLighting&gt;
</pre>

The element accepts any number of light source elements, which light the surface together in document order.
Their light is added before the result is limited to full strength, so a key light and fill lights can share one
primitive.  `desc`, `title` and `metadata` children are ignored, and without a light source the default light is
used.  The standard lighting primitives keep the SVG rule of one light source, their first child; combine separate
primitives with `feComposite` to light a standard document with several sources.  The element is drawn whatever the
document's compliance, but other renderers do not draw it.

<pre>
&lt;xvg:feLighting in="SourceAlpha" in2="paint" surfaceScale="6" specularConstant="0.6" specularExponent="24"&gt;
  &lt;feDistantLight azimuth="225" elevation="40"/&gt;
  &lt;fePointLight x="40" y="120" z="60" xvg:colour="#8af" xvg:intensity="0.6" xvg:range="200"/&gt;
&lt;/xvg:feLighting&gt;
</pre>

In documents using the Kōtuku namespace, `xvg:outputMode="height"` on `feTurbulence` or `feGaussianBlur`
produces a floating-point height result for enhanced lighting.  A height-output blur accepts both a height result
and an image's alpha.  Supply the albedo through a separate image input.

<pre>
&lt;filter id="brass" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;feTurbulence type="fractalNoise" baseFrequency="0.04" numOctaves="3" xvg:outputMode="height" result="raw"/&gt;
  &lt;feGaussianBlur in="raw" stdDeviation="1.5" xvg:outputMode="height" result="smooth"/&gt;
  &lt;xvg:feLighting in="smooth" in2="SourceGraphic" surfaceScale="6" diffuseConstant="0.9"
      specularConstant="0.6" specularExponent="40" ambient="#202830"&gt;
    &lt;feDistantLight azimuth="225" elevation="35" xvg:intensity="1.4"/&gt;
  &lt;/xvg:feLighting&gt;
&lt;/filter&gt;
</pre>

SVG2 documents support `feBlend` modes `hue`, `saturation`, `colour` and `luminosity`.  The `mode` of `feBlend` and
`operator` of `feComposite` can be animated discretely with `animate` or `set`.

Documents that permit Kōtuku extensions can select extra blend modes with `xvg:mode` on `feBlend`.  Examples
include `linear-burn`, `linear-dodge`, `vivid-light`, `linear-light`, `pin-light`, `hard-mix`, `divide`,
`darker-colour` and `lighter-colour`.  Use `xvg:operator` on `feComposite` for `clear`, `copy`, `dest`, `dest-over`,
`dest-in`, `dest-out` or `dest-atop`.  The controls below apply to both elements in the Kōtuku namespace.

<list type="bullet">
<li>`xvg:amount` sets the strength between 0 and 1.  The default is 1.</li>
<li>`xvg:amountMask` names an earlier result that scales the strength.</li>
<li>`xvg:maskChannel` selects `alpha` (the default), `red`, `green`, `blue` or `luminance` on an image mask.
A native scalar mask supplies its value directly.</li>
<li>`xvg:alphaMode` is `standard` by default.  A colour blend can select `preserveMix`, `preserveInput` or `opaque`.
Refer to @CompositeFX.AlphaMode for supported combinations.</li>
</list>

The example below cross-fades from `in2` to `in` using premultiplied colour and alpha.

<pre>
&lt;feComposite in="paint" in2="base" xvg:operator="copy" xvg:amountMask="mask" xvg:maskChannel="luminance"/&gt;
</pre>

`xvg:outputMode="height"` on `feComposite` or `feBlend` combines two heights in floating point.  Refer to
@CompositeFX.OutputMode for the operators.  A shape can then be smoothed and given sharp relief afterwards, without
quantising the smooth height to 8 bits in between.

<pre>
&lt;feGaussianBlur in="SourceAlpha" stdDeviation="2.5" xvg:outputMode="height" result="smooth"/&gt;
&lt;feTurbulence type="fractalNoise" baseFrequency="0.06" xvg:outputMode="height" result="marks"/&gt;
&lt;feComposite in="smooth" in2="marks" operator="arithmetic" k2="1" k3="0.03" xvg:outputMode="height"
    result="height"/&gt;
</pre>

The `xvg:feNormalMap` element writes the surface normals from the height selected by `in` or from the map
selected by `normalMap`.  It accepts `surfaceScale`, `kernelUnitLength`, `features` and `detail`.  Use `kernelUnitX`
or `kernelUnitY` to set a kernel unit on one axis and keep the default on the other.  See @LightingFX.UnitX for how
the default is resolved.

Use the normal map's named result as `in2` on `feDisplacementMap` with red for X and green for Y.  For example,
these primitives distort the graphic at changes in its alpha.  To refract an image behind a surface, select that
image as the displacement primitive's `in`.

<pre>
&lt;filter id="refraction" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feNormalMap in="SourceAlpha" surfaceScale="8" result="normals"/&gt;
  &lt;feDisplacementMap in="SourceGraphic" in2="normals" xChannelSelector="R" yChannelSelector="G" scale="12"/&gt;
&lt;/filter&gt;
</pre>

To refract through a normal map loaded by `feImage`, add `xvg:normalConvention` to `feDisplacementMap` with the
map's convention, `y-down` or `y-up`.  The map is then read as signed normal components in either colour space, as
lighting reads it, rather than as colour.  The default, `auto`, does this only for the result of
`xvg:feNormalMap`.  Sets @DisplacementFX.NormalConvention.

Set `xvg:vectorMap` on `feDisplacementMap` to the `result` of an earlier primitive that writes a two-component vector
field, such as `xvg:feMath` with `xvg:outputMode="vector"`.  Its signed X and Y components are multiplied by the
displacement scale, replacing `in2` and the channel selectors.  Sets @DisplacementFX.VectorMap.

The `xvg:feCellular` element generates a cellular (Worley) texture with @CellularFX, for stone, cracks, cells and
foam.  It takes no input.  Its own attributes are unprefixed:

<list type="bullet">
<li>`seed`: a 64-bit integer that selects the feature positions, heights and cell values.  Sets @CellularFX.Seed.</li>
<li>`cellSize`: the cell width and optional height.  The height defaults to the width, and a percentage refers to the
filter region.  The default is `12.5%`.  Sets @CellularFX.CellWidth and @CellularFX.CellHeight.</li>
<li>`origin`: the X and optional Y position of the lattice, relative to the filter region's top-left corner.  Y
defaults to X.  Sets @CellularFX.OriginX and @CellularFX.OriginY.</li>
<li>`angle`, `jitter`, `heightMin`, `heightMax`, `persistence` and `lacunarity`: numbers that set
@CellularFX.Angle, @CellularFX.Jitter, @CellularFX.HeightMin, @CellularFX.HeightMax, @CellularFX.Persistence and
@CellularFX.Lacunarity.</li>
<li>`smoothness` softens contours or blends cell values, depending on the mode.  `anisotropy` stretches features
along seeded axes.  Both range from 0 to 1 and default to 0.  They set @CellularFX.Smoothness and
@CellularFX.Anisotropy.</li>
<li>`numOctaves`: the number of layers, 1 to 12.  In `cell` mode, several octaves blend independently seeded cell
values.  Sets @CellularFX.Octaves.</li>
<li>`mode`: `f1` (the default), `f2`, `f2-f1`, `weighted`, `peaks`, `cell`, `cell-radius` or `edge`.
Sets @CellularFX.WorleyMode.</li>
<li>`metric`: `euclidean` (the default), `manhattan`, `chebyshev` or `octagonal`.
Sets @CellularFX.WorleyMetric.</li>
<li>`period`: whole numbers of cells after which the pattern repeats horizontally and, optionally, vertically.  The
vertical period defaults to the horizontal one.  Sets @CellularFX.PeriodX and @CellularFX.PeriodY.</li>
<li>`colormap`: a named colour map such as `cmap:viridis`.  Child `stop` elements define a custom colour ramp
instead.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  `xvg:outputMode="height"` produces a floating-point height result for enhanced lighting and
other numerical inputs.  The unprefixed `outputMode` is also accepted.  An invalid attribute value is reported and
the field keeps its default.  The `cell-radius` and `edge` modes require the Euclidean metric and a constant
anisotropy of zero.  Rotated periodic patterns snap to an integer lattice so the tile repeats along the X and Y
axes.  Periodic patterns with several octaves require integer lacunarity.  The element draws nothing if these
requirements fail.  Rendering this extension requires Kōtuku support.

<pre>
&lt;filter id="paving" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feCellular seed="11" mode="f2-f1" cellSize="18%" outputMode="height" result="height"/&gt;
  &lt;xvg:feLighting in="height" in2="SourceGraphic" surfaceScale="12" specularConstant="0.3"&gt;
    &lt;feDistantLight azimuth="225" elevation="40"/&gt;
  &lt;/xvg:feLighting&gt;
&lt;/filter&gt;
</pre>

The `xvg:feCellStructure` source element renders the 2020 point process texture basis function with
@CellStructureFX. Its attributes use the unprefixed lower-camel-case field names.

<list type="bullet">
<li>`tiling` selects a reference preset. In preset order the values are `regular`, `regular-subdivided`,
`regular-relaxed`, `regular-subdivided-relaxed`, `brick`, `staggered`, `irregular`, `irregular-subdivided`,
`irregular-x`, `irregular-x-subdivided`, `cross-2`, `cross-2-subdivided`, `cross-3`, `cross-3-subdivided`,
`bisquare`, `bisquare-subdivided`, `pavement` and `pavement-subdivided`. `jitter` moves points within the tiles.</li>
<li>`resolution`, `angle`, `rescaleX`, `shiftX` and `shiftY` transform the full filter raster.
`warpAmplitude`, `warpGain` and `warpFrequency` control its four turbulence octaves. `period` sets whole numbers of
lattice units, up to 8192, after which the pattern repeats horizontally and, optionally, vertically (defaulting to the
horizontal period), setting @CellStructureFX.PeriodX and @CellStructureFX.PeriodY.</li>
<li>`windowShape` selects `normalised-exponential`, `exponential`, `triangle` or `box`.
`cellularBlend`, `tileBlend`, `windowNorm`, `windowArity`, `smoothness` and `windowDecay` shape the window.</li>
<li>`featureMixture` selects `constant`, `signed-gabor`, `positive-gabor`, `priority`, `neighbour-max` or
`markov-placeholder` or `reserved-placeholder`. `featureMinKernels` and `featureMaxKernels` set the count range.
The other reference feature attributes are `featureNorm`, `featureCorrelation`, `featureAnisotropy`, `featureDecay`,
`featureDecayVariation`, `featureCycles`, `featureInversion`, `featureThickness`, `featureCurvature` and
`featureOrientation`. Cycles are measured along the carrier radius and orientation spread is in degrees.</li>
<li>`featureAngle`, `carrierPhase` and `carrierPhaseJitter` are optional controls for the base stripe direction
and phase. An earlier result or standard source named in `field` can steer the stripes. Use `fieldMode`
(`none`, `vector` or `angle`), `fieldChannel` and `fieldStrength` to control how it is read.</li>
<li>`mode` selects `intensity`, `structure`, `cell-distance` or `cell-id`. `threshold` and `thresholdSoftness`
control the structure preview. `colormap` or child `stop` elements supply an optional colour ramp.</li>
</list>

The default is a pure cellular window over the regular preset, with jitter 0.8, resolution 20, an exponential
window shape, arity 3, smoothness 0.5, window decay 1 and the constant feature mixture. The full filter region gives
the raster origin and size. At one device pixel per user unit, its first pixel maps to reference pixel (0, 0), with
rows increasing downwards. Set explicit user-space filter bounds to reproduce an upstream settings file.

The `xvg:param` targets are `cellularBlend`, `smoothness`, `threshold`, `featureDecay`, `featureAnisotropy` and
`featureCycles`. Common filter primitive attributes include `x`, `y`, `width`, `height`, `result` and
`color-interpolation-filters`. `xvg:outputMode="height"` passes the unclamped scalar field to numeric consumers
or to @VectorFilter.Evaluate(). The unprefixed `outputMode` is also accepted. Invalid attributes keep their default.
Reversed kernel bounds, a `period` combined with an `angle` that is not a multiple of 360, an incompatible vertical
period for `brick` or `staggered`, or samples outside the supported lattice range fail when drawn.

<pre>
&lt;filter id="cobbles" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feCellStructure tiling="irregular" resolution="24" smoothness="1" featureMixture="positive-gabor"
      featureCorrelation="1" featureDecay="0.5" xvg:outputMode="height" result="height"/&gt;
  &lt;xvg:feLighting in="height" in2="SourceGraphic" surfaceScale="10"&gt;
    &lt;feDistantLight azimuth="225" elevation="45"/&gt;
  &lt;/xvg:feLighting&gt;
&lt;/filter&gt;
</pre>

The `feTurbulence` element defaults to the SVG noise algorithm.  Its @TurbulenceFX.Compliance is set to the scene's
`SVG1` or `SVG2` compliance, or to `SVG2` in a document that permits Kōtuku features.  A valid parameter map
enables the Kōtuku extensions in a scene that permits them.  The `xvg:feFractalNoise` element explicitly enables
those extensions.  It accepts the following unprefixed attributes.

<list type="bullet">
<li>`baseFrequency`, `numOctaves`, `seed` and `stitchTiles`: as for `feTurbulence`.  The vertical frequency defaults
to the horizontal one.</li>
<li>`type`: `turbulence` (the default), `fractalNoise`, `billow` or `ridged`.  Sets @TurbulenceFX.Type.</li>
<li>`persistence`, `lacunarity`, `amplitude`, `offset` and `angle`: numbers that set @TurbulenceFX.Persistence,
@TurbulenceFX.Lacunarity, @TurbulenceFX.Amplitude, @TurbulenceFX.Offset and @TurbulenceFX.Angle.</li>
<li>`normalise`: `true` or `false` (the default).  Sets @TurbulenceFX.Normalise.</li>
<li>`origin`: the X and optional Y origin of the noise domain, measured from primitive-unit (0, 0).  Y defaults to X,
and a percentage refers to the filter region.  Sets @TurbulenceFX.OriginX and @TurbulenceFX.OriginY.</li>
<li>`period`: whole numbers of lattice cells after which the first octave repeats horizontally and, optionally,
vertically.  The vertical period defaults to the horizontal one.  Sets @TurbulenceFX.PeriodX and
@TurbulenceFX.PeriodY.</li>
<li>`phase`: a number that selects the position of the noise in its animation, in lattice cells.  Sets
@TurbulenceFX.Phase.</li>
<li>`phasePeriod`: a whole number of lattice cells after which the `phase` loops.  Sets
@TurbulenceFX.PhasePeriod.</li>
<li>`colormap`: a named colour map such as `cmap:viridis`.  Child `stop` elements define a custom colour ramp
instead.</li>
</list>

Unlike `feTurbulence`, the defaults are those of @TurbulenceFX, so `baseFrequency` is 0 and `numOctaves` is 1 when
omitted.  The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they
do to standard primitives.  `xvg:outputMode="height"` produces a floating-point height result, and the unprefixed
`outputMode` is also accepted.  An invalid value is reported and the field keeps its default.  Some combinations
can only be checked when the filter is drawn, and the element then draws nothing: `stitchTiles="stitch"` with a
`period` or an `angle` that is not a multiple of 360, and `stitchTiles="stitch"`, `period` or `phasePeriod` with
several octaves and fractional `lacunarity`.  Rotated periodic noise snaps to an integer lattice to preserve the
axis-aligned repeat distances.  Each periodic axis requires a positive frequency when rotated.  Other renderers
do not draw the element.  When a scene is saved, a
@TurbulenceFX that uses no extensions is written as `feTurbulence`; see @TurbulenceFX.XMLDef.

<pre>
&lt;filter id="ridges" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feFractalNoise type="ridged" baseFrequency="0.02" numOctaves="5" lacunarity="2.2" persistence="0.6"
      normalise="true" colourmap="cmap:magma"/&gt;
&lt;/filter&gt;
</pre>

The `xvg:fePaving` element generates structured brickwork, paving, tile and checker arrangements with @PavingFX.  It
takes no primary input, though it can sample earlier filter results as optional element or joint textures in `colour`
mode.  Its own attributes are unprefixed:

<list type="bullet">
<li>`layout`: `running` (the default), `stack`, `basketWeave`, `herringbone`, `checker`, `flemish`, `hexagon`,
`octagon`, `ashlar` or `diamond` (inclined checkerboard).  Sets @PavingFX.Layout.</li>
<li>`mode`: `colour`, `height`, `mask` or `id`.  Sets @PavingFX.Mode.</li>
<li>`seed`: a 64-bit integer that selects deterministic per-element appearance and height variation, and the stone
widths in `ashlar`.  Sets @PavingFX.Seed.</li>
<li>`elementSize`: the nominal element width and optional height before rotation.  The height defaults to the width,
and a percentage refers to the filter region.  The default is `25% 12.5%`.  Sets @PavingFX.ElementWidth and
@PavingFX.ElementHeight.</li>
<li>`origin`: the X and optional Y position of the pattern lattice, relative to the filter region's top-left corner.
Y defaults to X.  Sets @PavingFX.OriginX and @PavingFX.OriginY.</li>
<li>`jointWidth`, `bevelWidth` and `cornerRadius`: lengths for the mortar gap (default `1%`), interior edge bevel
(default `1%`) and element corner rounding (default `0`).  Sets @PavingFX.JointWidth, @PavingFX.BevelWidth and
@PavingFX.CornerRadius.</li>
<li>`edgeSoftness`: the width of the fringe over which elements blend into joints (default `0`, a one-pixel edge).
Sets @PavingFX.EdgeSoftness.</li>
<li>`bevelProfile` and `edgeProfile` shape the bevel height and element coverage, respectively.  Each accepts a
@FilterCurve expression, preset or `#name` reference to a curve in the same filter.  The default is linear.
Requires scene compliance `NONE`.  These attributes set @PavingFX.BevelProfile and @PavingFX.EdgeProfile.</li>
<li>`angle`, `rowOffset`, `elementHeight`, `jointHeight`, `hueJitter`, `chromaJitter`, `lightJitter` and
`heightJitter`: numbers that set @PavingFX.Angle, @PavingFX.RowOffset, @PavingFX.ElementHeightValue,
@PavingFX.JointHeightValue, @PavingFX.HueJitter, @PavingFX.ChromaJitter, @PavingFX.LightJitter and
@PavingFX.HeightJitter.  Existing documents can use the former `Variation` suffix for these four attributes and
parameter targets.</li>
<li>`elementColour`, `jointColour` and `alternateColour`: SVG colours (including `currentColour`) that set
@PavingFX.ElementColour, @PavingFX.JointColour and @PavingFX.AlternateColour.</li>
<li>`elementMap` and `jointMap`: names of earlier filter results sampled inside elements and joints in `colour` mode.
Sets @PavingFX.ElementMap and @PavingFX.JointMap.</li>
<li>`fillMode`: `local` (the default) or `continuous`.  Sets @PavingFX.FillMode.</li>
<li>`resampleMethod`: `bilinear` (the default) or `neighbour` (or `neighbor`).  Sets @PavingFX.ResampleMethod.</li>
<li>`period`: whole numbers of pattern lattice units after which per-element variation repeats horizontally and,
optionally, vertically.  The vertical period defaults to the horizontal one.  Sets @PavingFX.PeriodX and
@PavingFX.PeriodY.</li>
<li>`colourmap`: a named colour map such as `cmap:viridis` for scalar `IMAGE` output.  Child `stop` elements define a
custom colour ramp instead.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  `xvg:outputMode="height"` produces a floating-point scalar result for enhanced lighting and other
numerical consumers.  The unprefixed `outputMode` is also accepted.  An invalid value is reported and the field keeps
its default.  Some combinations can only be checked when the filter is drawn, and the element then draws nothing:
`mode="colour"` with `xvg:outputMode="height"`, `basketWeave` or `herringbone` with a non-integer width-to-height
ratio below 2, a `period` with an `angle` that is not a multiple of 360, `running` with a vertical `period` where
`periodY * rowOffset` is not an integer, and `checker` or `basketWeave` with an odd non-zero `period`.  Other
renderers do not draw the element.

<pre>
&lt;filter id="bricks" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:fePaving seed="7" elementSize="48 24" jointWidth="3" bevelWidth="4" elementColour="#b25a42"
      jointColour="#c8c0b4" hueJitter="8" lightJitter="0.06" result="albedo"/&gt;
  &lt;xvg:fePaving seed="7" mode="height" elementSize="48 24" jointWidth="3" bevelWidth="4" bevelProfile="CircleOut"
      heightJitter="0.15" outputMode="height" result="height"/&gt;
  &lt;xvg:feLighting in="height" in2="albedo" surfaceScale="10" specularConstant="0.2"&gt;
    &lt;feDistantLight azimuth="225" elevation="45"/&gt;
  &lt;/xvg:feLighting&gt;
&lt;/filter&gt;
</pre>

The `xvg:feHalftone` element screens its input with @HalftoneFX. It accepts the standard `in`, `result`,
`x`, `y`, `width`, `height` and `color-interpolation-filters` attributes. Its own attributes are unprefixed.

<list type="bullet">
<li>`lattice` selects `square` (default), `hexagonal`, `triangular` or `radial`. `spacing` sets the positive
pitch (default `1.5%`). `origin` sets the X and Y origin relative to the filter region (default `50% 50%`).</li>
<li>`angle` rotates the lattice clockwise in degrees. `swirl` adds clockwise turns at the origin, falling linearly
to zero at `swirlRadius` (default `50%`). A zero radius disables the twist.</li>
<li>`channel` selects `red`, `green`, `blue`, `alpha` or `luminance` (default). The abbreviations `R`, `G`,
`B` and `A` are accepted. `polarity` selects `dark` (default) or `light` input areas for larger dots.</li>
<li>`inputMin` and `inputMax` stretch the input tone (default `0` and `1`). The endpoints must differ.
`gamma` is the positive exponent applied after polarity (default `1`). `threshold` gives the inclusive range
of final tones that produce dots (default `0 1`). Both bounds must be in [0, 1] in ascending order.</li>
<li>`sampleMode` is `area` (default) or bilinear `point`. `toneMap` names an earlier scalar or RGBA8 result,
which is sampled bilinearly at the swirled cell centre. RGBA8 uses `channel`, and the main input still supplies any
sampled dot colour.</li>
<li>`shape` selects `circle` (default), `square`, `diamond`, `triangle`, `hexagon`, `hexagram`, `line` or
`cell`. With `cell`, `dotScale="1"`, `modulation="0"`, and aligned, unstroked cells, the regular lattices
produce contiguous pixelation. A radial `cell` uses circles.</li>
<li>`dotScale` sets the largest dot size relative to its cell, from 0 to 9 (default `1`). `dotAngle` adds
clockwise degrees to the dot rotation. `modulation` ranges from uniform dots at 0 to fully tone-driven at 1
(default). `toneResponse` makes dot `area` (default) or `radius` proportional to tone. A line screen holds bar
length constant and varies thickness with tone.</li>
<li>`strokeWidth` sets the dot outline width (zero fills dots). `dotOffset` gives displacement along the
primitive X and Y axes after tone and parameter sampling (default `0 0`).</li>
<li>`inkColour` and `paperColour` set the dot and background colours (default black and transparent respectively).
`colourSource` is `ink` (default) or `sample`, which uses input colour and alpha. `shade` mixes the dot colour
towards the paper by its value times one minus tone (default `0`). `opacity` multiplies dot opacity (default `1`).
The spellings `inkColour`, `paperColour` and `colourSource` are also accepted.</li>
<li>`order` sets the draw order for overlapping dots with `lattice` (default), `largestFirst` or
`smallestFirst`. `outputMode` is `image` (default) or `height`. `xvg:outputMode="height"` also selects
floating-point coverage for consumers such as `xvg:feLighting`.</li>
</list>

The `origin`, `dotOffset` and `threshold` pairs accept whitespace or a comma. A single value supplies both
components. Origin percentages use the filter region's width and height. The other length percentages use its
normalised diagonal. Spacing of at least four device pixels reduces aliasing and moiré. With the default circle
and square lattice, maximum dot area is about 79% of the cell.

Use `xvg:param` children with `dotScale`, `dotAngle`, `modulation`, `dotOffsetX`, `dotOffsetY`, `shade`
or `opacity` to vary controls at the swirled cell centre before displacement.

<pre>
&lt;filter id="halftone" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feHalftone in="SourceGraphic" lattice="hexagonal" spacing="12" angle="15"
      inkColour="#22324b" paperColour="#f5e9d1"/&gt;
&lt;/filter&gt;
</pre>

The `xvg:feScatter` element places copies of one or more motifs across its subregion with @ScatterFX, for
terrazzo, aggregate, foliage, flakes, confetti and debris.  It takes no primary input.  Each motif is declared by an
`xvg:particle` child with the following unprefixed attributes:

<list type="bullet">
<li>`in`: the source of the motif, following standard SVG filter rules (`SourceGraphic`, `SourceAlpha`,
`BackgroundImage`, `BackgroundAlpha` or an earlier `result`).  Defaults to the previous effect or `SourceGraphic`.
`none` declares a dormant entry.</li>
<li>`rect`: an optional source rectangle as `x y width height` in primitive units.  The whole subregion of the
source is used by default.</li>
<li>`weight`: a number of 0 or more that sets the relative likelihood of the motif being chosen.  The default is
1, and 0 disables the entry.</li>
</list>

The entries set @ScatterFX.Particles.  An unknown `in` result leaves the element without particles, so the filter
fails to draw.  The element's own attributes are unprefixed:

<list type="bullet">
<li>`background`: `SourceGraphic`, `SourceAlpha`, `BackgroundImage`, `BackgroundAlpha` or the name of an earlier
`result`, drawn beneath the particles.  Sets @ScatterFX.BkgdFilter or @ScatterFX.BkgdType.</li>
<li>`backgroundColour` and `tint`: SVG colours (including `currentColour`) that set @ScatterFX.BkgdColour and
@ScatterFX.Tint.  The background colour is transparent by default and the alpha of the tint is ignored.</li>
<li>`seed`: a 64-bit integer that selects placement, motif choice, variation and stacking order.  Sets
@ScatterFX.Seed.</li>
<li>`cellSize`: the cell width and optional height.  The height defaults to the width, and a percentage refers to the
filter region.  The default is `12.5%`.  Sets @ScatterFX.CellWidth and @ScatterFX.CellHeight.</li>
<li>`origin`: the X and optional Y position of the lattice, relative to the filter region's top-left corner.  Y
defaults to X.  Sets @ScatterFX.OriginX and @ScatterFX.OriginY.</li>
<li>`size`: the nominal length of the longest side of each particle.  A percentage refers to the normalised diagonal
of the filter region.  The default is `10%`.  Sets @ScatterFX.Size.</li>
<li>`density`, `jitter`, `sizeJitter`, `rotation`, `rotationJitter`, `aspectJitter`, `opacity`,
`tintAmount`, `layerScale` and `layerOpacity`: numbers that set @ScatterFX.Density, @ScatterFX.Jitter,
@ScatterFX.SizeJitter, @ScatterFX.Rotation, @ScatterFX.RotationJitter, @ScatterFX.AspectJitter,
@ScatterFX.Opacity, @ScatterFX.TintAmount, @ScatterFX.LayerScale and @ScatterFX.LayerOpacity.  Existing documents can
use the former `Variation` suffix for the size, rotation and aspect jitter attributes.</li>
<li>`spacing`: a uniform footprint multiplier from 0 to 4 that sets @ScatterFX.Spacing.  The default, 0, disables
overlap prevention.  At 1, particle rectangles within each layer may touch along their edges and have separate
interiors.  Positive values below 1 protect the inner part of each motif, and values above 1 add a proportional gap.
Overlap checks can reduce the number of particles drawn for a given `density`.</li>
<li>`hueJitter`, `chromaJitter` and `lightJitter`: numbers that vary each particle's colour in OKLCH, setting
@ScatterFX.HueJitter (degrees), @ScatterFX.ChromaJitter and @ScatterFX.LightJitter.</li>
<li>`flipX` and `flipY`: probabilities from 0 to 1 that each particle is mirrored about its own vertical or
horizontal axis.  Set @ScatterFX.FlipX and @ScatterFX.FlipY.</li>
<li>`layers`: the number of progressively smaller layers, 1 to 8.  Sets @ScatterFX.Layers.</li>
<li>`blendMode`: `normal` (or `over`, the default), `atop`, `multiply`, `screen`, `darken`, `lighten`, `overlay`,
`hard-light`, `soft-light`, `colour-dodge`, `colour-burn`, `difference`, `exclusion`, `plus`, `minus`, `linear-burn`,
`linear-dodge`, `vivid-light`, `linear-light`, `pin-light`, `hard-mix`, `divide`, `hue`, `saturation`, `colour`,
`luminosity`, `darker-colour` or `lighter-colour`.  Sets @ScatterFX.BlendMode.</li>
<li>`period`: whole numbers of cells after which the scatter repeats horizontally and, optionally, vertically.  The
vertical period defaults to the horizontal one.  Sets @ScatterFX.PeriodX and @ScatterFX.PeriodY.</li>
<li>`resampleMethod`: `bilinear` (the default), `neighbour` (or `neighbor`) or `auto`.  Sets
@ScatterFX.ResampleMethod.</li>
<li>`outputMode`: `image` (the default) or `height`, which produces a floating-point height map from the alpha of
the particles for effects such as `feDiffuseLighting`.  The `background` then supplies the base height and can name
a height result.  The unprefixed `outputMode` is also accepted.  Sets @ScatterFX.OutputMode.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  Particle controls documented as mappable in @ScatterFX accept `xvg:param` children, including
`sizeJitter`, `rotationJitter` and `aspectJitter`.  An invalid value is reported and the field keeps its default.
A `period` that does not divide evenly into every layer can only be checked when the filter is drawn, and
the element then draws nothing.  Other renderers do not draw the element.

<pre>
&lt;filter id="terrazzo" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;feFlood flood-color="#c8563c" x="0" y="0" width="12" height="9" result="chip"/&gt;
  &lt;feFlood flood-color="#3c6e8c" x="0" y="0" width="7" height="7" result="fleck"/&gt;
  &lt;xvg:feScatter seed="4" cellSize="16" size="12" sizeJitter="0.4" aspectJitter="0.3" spacing="1" layers="2"
      backgroundColour="#ece6da"&gt;
    &lt;xvg:particle in="chip" weight="2"/&gt;
    &lt;xvg:particle in="fleck"/&gt;
  &lt;/xvg:feScatter&gt;
&lt;/filter&gt;
</pre>

The `xvg:feGabor` element generates oriented grain or stripes with @GaborFX.  Set `mode` to `gabor` (default),
`phasor`, `phase` or `amplitude`.  Set the stripe spacing with `wavelength`, its direction in degrees with `angle`,
and the kernel radius in wavelengths with `kernelCycles`.  Use `seed`, `density`, `angleJitter` and
`wavelengthJitter` to vary the impulses.  In phasor mode, `profile` and `stripeWidth` control the stripe
cross-section.  The `phase` offset is in turns.  The `origin` and `period` attributes each accept one or two
lengths in X, Y order.  One value applies to both axes.

To steer the stripes, set `field` to an earlier result or standard input and choose `fieldMode="angle"` or
`fieldMode="vector"`.  Use `fieldChannel` to select the angle channel and `fieldStrength` to blend with the base
direction.  The `xvg:param` targets are `angle`, `wavelength`, `wavelengthJitter` and `phase`.  Image output
accepts a `colourMap` attribute or gradient stops.  For a scalar surface use `xvg:outputMode="height"`.

<pre>
&lt;xvg:feGabor mode="phasor" seed="7" wavelength="8" angle="15" profile="flat" stripeWidth="0.45"/&gt;
</pre>

The `xvg:feFlow` element traces fibres along a direction field with @FlowFX, for hair, fur, felt, wool, wood grain,
brushed metal and silk.  It takes no primary input.  Its own attributes are unprefixed:

<list type="bullet">
<li>`mode`: `streamlines` (the default), which draws discrete strands, `lic`, which smears a fine grain along
the field at every pixel, or `folds`, which raises cloth-like folds along the `curl` field.  Sets @FlowFX.Mode.</li>
<li>`fieldMode`: `curl` (the default), `perlinAngle`, `inputVector` or `inputAngle`.  Sets @FlowFX.FieldMode.</li>
<li>`field`: `SourceGraphic`, `SourceAlpha`, `BackgroundImage`, `BackgroundAlpha`, `none` or the name of an earlier
`result` that supplies the direction field for the `input` field modes.  Sets @FlowFX.FieldFilter or
@FlowFX.FieldType.</li>
<li>`fieldChannel`: `red`, `green`, `blue`, `alpha` or `luminance` (the default), read as an angle from an image
field.  Sets @FlowFX.FieldChannel.</li>
<li>`profile`: a curve expression, a `#name` reference or a preset such as `cylinder` (the default), `parabola`,
`cosine`, `linear` or `flat`.  Sets @FlowFX.Profile.</li>
<li>`combineMode`: `max` (the default), `over` or `add`.  Sets @FlowFX.CombineMode.</li>
<li>`content`: `height` (the default), `id`, `direction`, `coverage` or `colour`.  Sets @FlowFX.Content.</li>
<li>`colourmap`: a named colourmap such as `cmap:viridis` for `colour` content.  Sets @FlowFX.ColourMap.  Child `stop`
elements set @FlowFX.Stops instead.</li>
<li>`easing`: `linear` (the default), `in`, `out`, `inOut`, `cubicIn`, `cubicOut`, `cubicInOut`, `circleIn`,
`circleOut` or `circleInOut`, which shapes the change in width set by `taper`.  Sets @FlowFX.Easing.</li>
<li>`stacking`: `random` (the default) or `flow`.  Sets @FlowFX.Stacking.</li>
<li>`outputMode`: `height` (the default), `image` or `vector`.  `vector` is required with `direction` content.
The unprefixed `outputMode` is also accepted.  Sets @FlowFX.OutputMode.</li>
<li>`wavelengthX`, `wavelengthY`, `originX`, `originY`, `cellWidth` and `cellHeight`: lengths that set the
corresponding @FlowFX fields.  Percentages in X lengths refer to the width of the filter region and percentages in Y
lengths to its height.</li>
<li>`stepLength`, `strandWidth` and `foldLength` set @FlowFX.StepLength, @FlowFX.StrandWidth and @FlowFX.FoldLength.
Their percentages refer to the normalised diagonal of the filter region.</li>
<li>`layers` sets @FlowFX.Layers, the number of independently seeded streamline layers.  `layerScale` sets
@FlowFX.LayerScale, the ratio for cell and strand dimensions between successive layers.  The defaults are 1 and
0.5 respectively.</li>
<li>`minSeparation` sets @FlowFX.MinSeparation.  A percentage is relative to the resolved nominal `strandWidth`.
A positive value limits how close streamline centre lines in the same layer can get and requires the full filter
region.</li>
<li>`seed`: a 64-bit integer.  Sets @FlowFX.Seed.</li>
<li>`octaves`, `steps`, `periodX` and `periodY`: integers that set @FlowFX.Octaves, @FlowFX.Steps, @FlowFX.PeriodX
and @FlowFX.PeriodY.</li>
<li>`bidirectional`: `true` (the default) or `false`.  Sets @FlowFX.Bidirectional.</li>
<li>`persistence`, `lacunarity`, `angle`, `fieldStrength`, `density`, `jitter`, `stepsJitter`, `widthJitter`,
`taper`, `peakHeight` and `heightJitter`: numbers that set the corresponding @FlowFX fields.</li>
</list>

Choice values are matched without regard to case.  The shared `x`, `y`, `width`, `height`, `result` and
`color-interpolation-filters` attributes apply as they do to standard primitives.  `density`, `strandWidth`, `angle`,
`fieldStrength` and `peakHeight` accept `xvg:param` children.  In `streamlines` mode, `taper`, `widthJitter` and
`heightJitter` can also be mapped.  An invalid value is reported and the field keeps its default.  Other renderers
do not draw the element.

<pre>
&lt;filter id="hair" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feFlow seed="9" angle="70" cellWidth="3%" cellHeight="3%" steps="40" combineMode="over"
      result="height"/&gt;
  &lt;feDiffuseLighting in="height" surfaceScale="4" lighting-color="#d8a868"&gt;
    &lt;feDistantLight azimuth="225" elevation="45"/&gt;
  &lt;/feDiffuseLighting&gt;
&lt;/filter&gt;
</pre>

The `xvg:feWeave` element generates woven cloth with @WeaveFX, for linen, denim, tweed, satin and tartan.  It
takes no primary input.  Its own attributes are unprefixed:

<list type="bullet">
<li>`pattern`: `plain` (the default), `twill`, `herringbone`, `satin`, `basket` or `custom`.  Sets
@WeaveFX.Pattern.</li>
<li>`draft`: the lift matrix of a `custom` pattern, as rows of `0` and `1` separated by `/` or spaces, such as
`1100/0110/0011/1001`.  Sets @WeaveFX.Draft.</li>
<li>`floatOver`, `floatUnder`, `twillStep` and `chevronWidth`: integers that tune the pattern, where 0 selects the
pattern default.  Set the corresponding @WeaveFX fields.</li>
<li>`content`: `colour`, `height`, `mask`, `id` or `direction`.  Sets
@WeaveFX.Content.</li>
<li>`outputMode`: `image` (the default), `height` or `vector`.  `vector` is required with `direction` content.
The unprefixed `outputMode` is also accepted.  Sets @WeaveFX.OutputMode.</li>
<li>`profile`: a curve expression, a `#name` reference or a preset such as `cylinder` (the default), `parabola`,
`cosine`, `linear` or `flat`.  Sets @WeaveFX.Profile.</li>
<li>`warpSpacing`, `weftSpacing`, `originX` and `originY`: lengths that set the corresponding @WeaveFX fields.
Percentages in `warpSpacing` and `originX` refer to the width of the filter region and percentages in `weftSpacing`
and `originY` to its height.</li>
<li>`warpWidth` and `weftWidth`: yarn diameters.  Percentages refer to the resolved yarn spacing.  Set
@WeaveFX.WarpWidth and @WeaveFX.WeftWidth.</li>
<li>`wobbleScale`: the wavelength of the yarn wander.  Percentages refer to the normalised diagonal of the filter
region.  Sets @WeaveFX.WobbleScale.</li>
<li>`warpColour`, `weftColour` and `gapColour`: CSS colours, including `currentColor`.
Set @WeaveFX.WarpColour, @WeaveFX.WeftColour and @WeaveFX.GapColour.</li>
<li>`warpMap` and `weftMap`: the `result` names of earlier primitives that texture the yarns in `colour` content.
Set @WeaveFX.WarpMap and @WeaveFX.WeftMap.</li>
<li>`fillMode`: `continuous` (the default) or `local`.  Sets @WeaveFX.FillMode.</li>
<li>`resampleMethod`: `bilinear` (the default), `neighbour` (or `neighbor`) or `auto`.  Sets
@WeaveFX.ResampleMethod.</li>
<li>`colormap`: a named colourmap such as `cmap:viridis` for `height`, `mask` or `id` content in `image` output.  Sets
@WeaveFX.ColourMap.  Child `stop` elements set @WeaveFX.Stops instead.</li>
<li>`seed`: a 64-bit integer.  Sets @WeaveFX.Seed.</li>
<li>`twistPlies`, `periodX` and `periodY`: integers that set the corresponding @WeaveFX fields.</li>
<li>`angle`, `crimp`, `twist`, `twistDepth`, `fibreDepth`, `fibreScale`, `slub`, `wobble`, `peakHeight`, `gapHeight`,
`heightJitter`, `shading`, `hueJitter`, `chromaJitter` and `lightJitter`: numbers that set the corresponding @WeaveFX
fields.</li>
</list>

Choice values are matched without regard to case.  The shared `x`, `y`, `width`, `height`, `result` and
`color-interpolation-filters` attributes apply as they do to standard primitives.  `warpWidth`, `weftWidth`, `crimp`,
`twistDepth`, `fibreDepth`, `slub`, `wobble`, `peakHeight`, `gapHeight` and `shading` can be mapped with `xvg:param`
children.  An invalid value is reported and the field keeps its default.  Other renderers do not draw the element.

<pre>
&lt;filter id="denim" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feWeave pattern="twill" floatOver="3" floatUnder="1" warpSpacing="4" weftSpacing="4"
      warpColour="#2b4a7a" weftColour="#e8e2d4" twist="1.5" slub="0.2" seed="3"/&gt;
&lt;/filter&gt;
</pre>

For a fuzzy nap, repeat the weave settings with `content="direction"` and `outputMode="vector"`, and name the
result in the `field` of an `xvg:feFlow` with `fieldMode="inputVector"`.  The fibres follow each yarn of the weave:

<pre>
&lt;filter id="wool" xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;xvg:feWeave pattern="twill" warpSpacing="6" weftSpacing="6" warpColour="#6e2a2a" weftColour="#4e1c1c"
      result="cloth"/&gt;
  &lt;xvg:feWeave pattern="twill" warpSpacing="6" weftSpacing="6" content="direction" outputMode="vector"
      result="yarns"/&gt;
  &lt;xvg:feFlow fieldMode="inputVector" field="yarns" fieldStrength="1" cellWidth="2.5" cellHeight="2.5"
      steps="10" stepLength="0.8" strandWidth="0.35" taper="0.8" bidirectional="true" combineMode="over"
      content="colour" outputMode="image" result="fibres"&gt;
    &lt;stop offset="0" stop-color="#b8605a"/&gt;&lt;stop offset="1" stop-color="#f0b8a8"/&gt;
  &lt;/xvg:feFlow&gt;
  &lt;feComponentTransfer in="fibres" result="fuzz"&gt;
    &lt;feFuncA type="linear" slope="0.7"/&gt;
  &lt;/feComponentTransfer&gt;
  &lt;feMerge&gt;&lt;feMergeNode in="cloth"/&gt;&lt;feMergeNode in="fuzz"/&gt;&lt;/feMerge&gt;
&lt;/filter&gt;
</pre>

Filter primitives with mappable controls accept `xvg:param` children in
<code>http://www.kotuku.dev/xmlns/svg</code>.  The unprefixed `target` attribute names the control.  Set `in` to
the `result` of an earlier primitive or to `SourceGraphic`, `SourceAlpha`, `BackgroundImage` or
`BackgroundAlpha`.  The required `min` and `max` values correspond to a source sample of 0 and 1 respectively.
Length controls accept percentages.  The optional `channel`, `transfer` and `edge` attributes use the same
values as @FilterEffect.SetKey().  Each target can be mapped once per primitive.  Invalid declarations leave the
constant field value in effect.

On `feGaussianBlur`, use `sx` and `sy` to vary the standard deviations.  On `feConvolveMatrix`, use `unitX`
and `unitY` to vary the spacing of the matrix taps.  On `xvg:feLighting`, use `anisotropy`, `anisotropyAngle`,
`metalness`, `specularConstant`, `reflectivity` and `reflectionBlur` to vary the material in combined lighting.

The SVG parser ignores these children in `SVG1` and `SVG2` scenes.  @VectorFilter.EffectXML includes parameter
maps and the result names of their referenced producers.

Within a filter, <code>&lt;xvg:curve id="rings" expression="Wave(frequency=0.05)"/&gt;</code> defines a shared
@FilterCurve.  Effects can reference it with `#rings` or supply an inline expression or preset.  Use
`octaveProfile` for cellular noise and `profile` for gradient maps, contours, flow and weave.  Paving accepts
`bevelProfile` and `edgeProfile`.  On standard primitives use `xvg:octaveProfile` for `feTurbulence` and
`xvg:profile` for `feComponentTransfer`.  For the latter, `xvg:preserveColour` accepts
`luminance` (also `true` or `1`) for linear Rec. 709 ratio scaling, `hsy` for encoded Rec. 601 luma remapping,
or `none` (also `false` or `0`) for independent channels.

Curve definitions may include `xvg:param` children.  The target is a curve parameter path, for example
`wave.shape`.  The source must precede each effect that reads the curve.  The parser reads curve definitions
and these attributes in scenes with `NONE` compliance.  @VectorFilter.EffectXML exports shared definitions
once per filter, together with their parameter maps.

Two attributes control the pixel grid of a filter primitive.  Use unprefixed attribute names on Kōtuku primitives
such as `xvg:feContour`.  On standard SVG primitives such as `feTurbulence`, qualify the attributes with the Kōtuku
SVG namespace, for example `xvg:resolutionScale` and `xvg:scaleFilter`.

<list type="bullet">
<li>`resolutionScale` accepts a number from 0.125 to 4.0.  The default of 1.0 uses the composition's pixel grid.
Smaller values run low-frequency primitives such as wide blurs on a coarser grid at a fraction of the cost, while
larger values supersample fine detail.  Sets @FilterEffect.ResolutionScale.</li>
<li>`scaleFilter` selects the kernel that adapts inputs from other resolutions to the primitive's grid.  It accepts
`auto` (the default), `neighbour` (or `neighbor`), `bilinear` and `bicubic`.  Sets @FilterEffect.ScaleFilter.</li>
</list>

Inputs are converted between resolutions automatically, and a scaled final primitive is resolved to the composition's
pixel grid.  When a filter shares a supersampled `SourceGraphic` or `SourceAlpha` capture, lower-resolution
primitives read it with `auto` to preserve pixel coverage.  The parser ignores both attributes in `SVG1` and
`SVG2` scenes, and logs a warning for invalid values.
@VectorFilter.EffectXML writes them only when they differ from the defaults.

<pre>
&lt;filter id="glow" x="-50%" y="-50%" width="200%" height="200%"&gt;
  &lt;feGaussianBlur in="SourceAlpha" stdDeviation="32" xvg:resolutionScale="0.25" result="halo"/&gt;
  &lt;feMerge&gt;&lt;feMergeNode in="halo"/&gt;&lt;feMergeNode in="SourceGraphic"/&gt;&lt;/feMerge&gt;
&lt;/filter&gt;
</pre>

The `xvg:feGradientMap` element maps a floating-point scalar field (`SCALAR_F32`) or a selected channel or luminance
of an RGBA8 image through a colour ramp with @GradientMapFX.  Its own attributes are unprefixed:

<list type="bullet">
<li>`in`: the primary input surface, following standard SVG filter rules (`SourceGraphic`, `SourceAlpha`,
`BackgroundImage`, `BackgroundAlpha`, `FillPaint`, `StrokePaint` or an earlier `result`).  Defaults to the previous
effect or `SourceGraphic`.</li>
<li>`channel`: selects the scalar extracted from an RGBA8 input: `luminance` (the default, linear Rec. 709 luminance),
`R` (or `red`), `G` (or `green`), `B` (or `blue`) or `A` (or `alpha`).  Ignored for `SCALAR_F32` inputs.  Sets
@GradientMapFX.Channel.</li>
<li>`colourmap`: a named colour map such as `cmap:viridis`.  Sets @GradientMapFX.ColourMap.</li>
<li>`gradient`: the name of an earlier RGBA8 filter `result` in the same filter whose horizontal centre row supplies
the colour ramp.  Sets @GradientMapFX.Gradient.</li>
<li>`href` and `xlink:href`: a fragment reference (`#id`) to a named stop-based gradient element (`linearGradient`,
`radialGradient`, `conicGradient`, `diamondGradient`, `contourGradient` or `distalGradient`), or a `url(#cmap:...)`
colourmap reference.  Resolved at parse time by following gradient `href` inheritance chains and copying the resolved
stops or colourmap into @GradientMapFX.  When both are present, `href` takes precedence over `xlink:href`.</li>
<li>Child `stop` elements: standard SVG `&lt;stop offset="..." stop-color="..." stop-opacity="..."/&gt;` elements
defining explicit ramp stops.  When at least two valid stops (or a single solid-colour stop) are present, they replace
any ramp selected by `href`, `colourmap` or `gradient`.  Sets @GradientMapFX.Stops.</li>
<li>`inputMin` and `inputMax`: finite numbers defining the input scalar range mapped to ramp positions 0 and 1
(defaults `0` and `1`).  Setting `inputMin` greater than `inputMax` inverts the domain; equal values fail at draw
time.  Sets @GradientMapFX.InputMin and @GradientMapFX.InputMax.</li>
<li>`repeat` and `offset`: finite numbers scaling and shifting the normalised ramp coordinate before spreading
(defaults `1` and `0`; `repeat` must be positive).  Sets @GradientMapFX.Repeat and @GradientMapFX.Offset.</li>
<li>`reverse`: `true` or `false` (the default) to invert the final ramp position (`1 - t`).  Sets
@GradientMapFX.Reverse.</li>
<li>`spreadMethod`: `pad` (or `clamp`, the default), `repeat`, `reflect` (or `mirror`) or `clip`, which leaves values
outside the input range transparent.  Sets @GradientMapFX.SpreadMethod.</li>
<li>`alphaMode`: `multiply` (the default), `input` or `ramp`.  Sets @GradientMapFX.AlphaMode.</li>
<li>`interpolation`: `default` (the default, following `color-interpolation-filters`), `oklab`, `oklch` or
`pigment`.  Applies to stop-based ramps; ignored for `colourmap` and `gradient` strips.  Sets
@GradientMapFX.Interpolation.</li>
<li>`hueMethod`: `shorter` (the default), `longer`, `increasing` or `decreasing`.  Selects the hue arc when
`interpolation="oklch"`.  Sets @GradientMapFX.HueMethod.</li>
<li>`easing`: `linear` (the default), `in`, `out`, `inOut`, `cubicIn`, `cubicOut`, `cubicInOut`, `circleIn`,
`circleOut` or `circleInOut`.  Shapes the transition between stops, or the whole ramp when it has no stops.  Sets
@GradientMapFX.Easing.</li>
<li>`gamma`: a positive number applied as a power to the ramp position (default `1`).  Sets
@GradientMapFX.Gamma.</li>
<li>`resolution`: a number from `0` to `1` (the default) that reduces the ramp to bands of averaged colour.  Sets
@GradientMapFX.Resolution.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  When no ramp source is specified, a default black-to-white ramp is used.  An invalid attribute
value or unresolved `href` logs a warning and leaves the field unchanged without dropping the filter.  Other renderers
do not draw the element.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;linearGradient id="terrain_ramp"&gt;
    &lt;stop offset="0" stop-color="#143252"/&gt;
    &lt;stop offset="0.35" stop-color="#2e6f56"/&gt;
    &lt;stop offset="0.72" stop-color="#8c7a62"/&gt;
    &lt;stop offset="1" stop-color="#f4f6f8"/&gt;
  &lt;/linearGradient&gt;
  &lt;filter id="terrain"&gt;
    &lt;xvg:feFractalNoise type="fractalNoise" baseFrequency="0.015" numOctaves="5" normalise="true"
        outputMode="height" result="height"/&gt;
    &lt;xvg:feGradientMap in="height" href="#terrain_ramp" result="albedo"/&gt;
    &lt;xvg:feLighting in="height" in2="albedo" surfaceScale="14" specularConstant="0.2"&gt;
      &lt;feDistantLight azimuth="225" elevation="38"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feMath` element evaluates a pointwise mathematical operator with @MathFX, to shape scalar fields, build
masks, assemble vector fields and perform unclamped colour arithmetic.  Its own attributes are unprefixed:

<list type="bullet">
<li>`in`, `in2` and `in3` specify operands A, B and C.  Each accepts `SourceGraphic`, `SourceAlpha`,
`BackgroundImage`, `BackgroundAlpha`, an earlier `result`, or `none` to use the operand's constant.
`in` defaults to the previous effect or `SourceGraphic`.  `in2` and `in3` default to `none`.
`FillPaint` and `StrokePaint` log a warning and leave the default binding in place.  An unresolved result name
prevents the filter from rendering if the operator uses that operand.  Sets @FilterEffect.Input, @FilterEffect.Mix
and @MathFX.Third.</li>
<li>`operator`: a case-insensitive operator name: `add` (the default), `subtract`, `multiply`, `divide`, `modulo`,
`min`, `max`, `pow`, `hypot`, `sqrt`, `exp`, `log`, `negate`, `abs`, `sign`, `floor`, `ceil`, `round`, `fract`,
`sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `less`, `lessEqual`, `greater`, `greaterEqual`, `equal`,
`notEqual`, `lerp`, `clamp`, `smoothstep`, `select`, `pack`, `vecX`, `vecY`, `length`, `dot`, `normalise` (or
`normalize`) or `position`.  Angles are in radians.  `position` reads no operands and generates the position of each
pixel, normalised to the primitive subregion, as a vector, so it requires `xvg:outputMode="vector"` or `image`.  Sets
@MathFX.Operator.</li>
<li>`valueA`, `valueB` and `valueC`: one to four finite numbers separated by whitespace or commas, used when the
matching operand is `none` (defaults `0`, `1` and `0.5`).  Sets @MathFX.ValueA, @MathFX.ValueB and
@MathFX.ValueC.</li>
<li>`xvg:outputMode`: `scalar` (or `height`, the default), `vector`, or `image` (or `colour`).  An unprefixed
`outputMode` is also accepted.  Sets @MathFX.OutputMode.</li>
<li>`channel`: the scalar read from an RGBA8 operand when a scalar is needed: `luminance` (the default), `R`, `G`,
`B` or `A`.  Sets @MathFX.Channel.</li>
<li>`alphaMode`: `preserve` (the default), `component` or `opaque`, for `image` output.  Sets @MathFX.AlphaMode.</li>
<li>`domainPolicy`: `zero` (the default) writes zero for an undefined result such as division by zero; `error` fails
the filter instead.  Sets @MathFX.DomainPolicy.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  Invalid settings such as an unknown operator or a malformed constant log a warning and retain
their defaults.  Other renderers do not draw the element.

The first filter below shapes a cellular distance field into concentric rings.  The second packs two noise fields
into a vector field that drives a displacement.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="rings"&gt;
    &lt;xvg:feCellular seed="3" cellSize="22%" mode="f1" outputMode="height" result="dist"/&gt;
    &lt;xvg:feMath in="dist" operator="multiply" valueB="18.85" result="phase"/&gt;
    &lt;xvg:feMath in="phase" operator="sin" result="wave"/&gt;
    &lt;xvg:feMath in="wave" operator="multiply" valueB="0.5" result="half"/&gt;
    &lt;xvg:feMath in="half" operator="add" valueB="0.5" result="bands"/&gt;
    &lt;xvg:feGradientMap in="bands" colormap="cmap:viridis"/&gt;
  &lt;/filter&gt;
  &lt;filter id="swirl"&gt;
    &lt;feTurbulence baseFrequency="0.02" seed="1" xvg:outputMode="height" result="nx"/&gt;
    &lt;feTurbulence baseFrequency="0.02" seed="2" xvg:outputMode="height" result="ny"/&gt;
    &lt;xvg:feMath in="nx" in2="ny" operator="pack" xvg:outputMode="vector" result="flow"/&gt;
    &lt;xvg:feMath in="flow" operator="subtract" valueB="0.5" xvg:outputMode="vector" result="offsets"/&gt;
    &lt;feDisplacementMap in="SourceGraphic" scale="24" xvg:vectorMap="offsets"/&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feLookup` element samples its input at coordinates supplied by earlier results, with @LookupFX.  Where
`feDisplacementMap` offsets each output position, `xvg:feLookup` replaces it, which suits coordinate remaps, ST map
images and nonlinear repetition.  An axis without a map uses the output position, so the element also scales, flips
and repeats its input on its own.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the input to sample, as for standard primitives.  A scalar or vector field keeps its data kind.  Sets
@FilterEffect.Input.</li>
<li>`xMap` and `yMap`: earlier `result` names that supply the X and Y coordinates as scalar fields or as a channel of
a colour image.  Sets @LookupFX.XMap and @LookupFX.YMap.</li>
<li>`coordinates`: an earlier `result` that supplies both coordinates, as a vector field or as two channels of a
colour image.  It cannot be combined with `xMap` or `yMap`; whichever appears later on the element is ignored with
a warning.  Sets @LookupFX.Coordinates.</li>
<li>`xChannelSelector` and `yChannelSelector`: the colour image channel for each coordinate: `R`, `G`, `B`, `A` or
`luminance`.  The defaults are `R` and `G`, the layout of ST and UV map images.  Channel values are read as stored,
without colour space conversion.  Sets @LookupFX.XChannel and @LookupFX.YChannel.</li>
<li>`coordinateMode`: `normalised` (or `normalized`, the default), where (0, 0) and (1, 1) are the corners of the
input's subregion, or `primitive` for the filter's primitive units.  Sets @LookupFX.CoordinateMode.</li>
<li>`scaleX`, `scaleY`, `offsetX` and `offsetY`: finite numbers that scale each coordinate and then offset it, in the
units of `coordinateMode`.  The defaults are `1`, `1`, `0` and `0`.  Sets the same-named @LookupFX fields.</li>
<li>`edgeMode`: `transparent` (the default), `clamp`, `repeat` or `mirror`, for coordinates beyond the input's
subregion.  The `feConvolveMatrix` keywords `none`, `duplicate` and `wrap` are accepted as aliases of
`transparent`, `clamp` and `repeat`.  Sets @LookupFX.EdgeMode.</li>
<li>`image-rendering`: `optimizeSpeed` selects nearest-neighbour sampling; the default is bilinear.  The numeric
`xvg:resampleMethod` attribute is also accepted, as written by @VectorFilter.EffectXML.  Sets
@LookupFX.ResampleMethod.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  The default subregion follows the coordinate maps rather than the input, so a small texture
looked up through a full-size map fills the map's area.  Map samples that are invalid, outside the map's subregion
or fully transparent give transparent output pixels.  Invalid attribute values log a warning and retain their
defaults.  Other renderers do not draw the element.

Prefer numerical coordinate maps for smooth warps, especially when the source spans more than about 256 pixels.
Use `xvg:outputMode="height"` on a numerical producer for `xMap` or `yMap`, or `xvg:outputMode="vector"` with
`xvg:feMath` for `coordinates`.  An 8-bit ST map has 256 values in each of its red and green channels, so adjacent
values can select positions more than a source pixel apart.  See @LookupFX for the effect of coordinate scale.

The first filter below mirrors its source horizontally.  The second wraps its source around the centre of the filter
region: `xvg:feMath` with the `position` operator generates the position of each pixel, which is converted to an
angle and a radius that become the X and Y lookup coordinates.  The third repeats a texture tile at a rate that
follows a cellular distance field.  The fourth applies an ST map image, whose red and green channels give the source
position of each pixel.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="mirror"&gt;
    &lt;xvg:feLookup in="SourceGraphic" scaleX="-1" offsetX="1"/&gt;
  &lt;/filter&gt;
  &lt;filter id="polar"&gt;
    &lt;xvg:feMath operator="position" outputMode="vector" result="pos"/&gt;
    &lt;xvg:feMath in="pos" operator="subtract" valueB="0.5" outputMode="vector" result="d"/&gt;
    &lt;xvg:feMath in="d" operator="vecX" result="dx"/&gt;
    &lt;xvg:feMath in="d" operator="vecY" result="dy"/&gt;
    &lt;xvg:feMath in="dy" in2="dx" operator="atan2" result="angle"/&gt;
    &lt;xvg:feMath in="d" operator="length" result="radius"/&gt;
    &lt;xvg:feLookup in="SourceGraphic" xMap="angle" yMap="radius" scaleX="0.1591549" offsetX="0.5" scaleY="2"/&gt;
  &lt;/filter&gt;
  &lt;filter id="cells"&gt;
    &lt;feImage href="tile.png" width="20%" height="20%" result="tile"/&gt;
    &lt;xvg:feCellular seed="5" cellSize="25%" mode="f1" outputMode="height" result="dist"/&gt;
    &lt;xvg:feLookup in="tile" xMap="dist" yMap="dist" scaleX="6" scaleY="3" edgeMode="repeat"/&gt;
  &lt;/filter&gt;
  &lt;filter id="stmap"&gt;
    &lt;feImage href="lens_stmap.png" result="st"/&gt;
    &lt;xvg:feLookup in="SourceGraphic" coordinates="st" edgeMode="clamp"/&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feFeedback` element outputs the frame that its filter retained at the end of the previous draw, with
@FeedbackFX.  This creates effects that evolve from one draw to the next, such as motion trails, ink diffusion and
ripple simulations.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the seed, which is output until a frame has been retained and again after a reset.  It defaults to the
previous result, or `SourceGraphic` for the first primitive.  `none` seeds a transparent image or a field of zeros.
Sets @FilterEffect.Input.</li>
<li>`source`: the `result` name of the primitive whose output is retained at the end of each draw.  Unlike `in`,
it can name a later primitive, because the frame is captured once the draw has completed.  If a name is reused,
the last primitive that declares it is retained.  Without `source`, or if the name is unknown, the final result of
the filter is retained.  The source must produce the same format as the element.  Sets
@FeedbackFX.FeedbackSource.</li>
<li>`outputMode`: `native` (the default) uses the format of `in`, or an image if `in` is a standard source.  `image`,
`scalar` (or `height`) and `vector` retain a colour image, a scalar field or a vector field.  Sets
@FeedbackFX.OutputMode.</li>
<li>`decay`: a number from `0` to `1` that scales the retained frame each time it is output.  The default of `1`
outputs the frame unaltered.  Images fade towards transparency without darkening their colours, and fields are
multiplied by the value.  Sets @FeedbackFX.Decay.</li>
<li>`paused`: `true` outputs the retained frame on every draw without retaining a new one.  The default is
`false`.  Sets @FeedbackFX.Paused.</li>
<li>`resizeMode`: `reset` (the default) reseeds the frame when the size, scale or rotation of the draw changes.
`preserve` keeps the overlapping pixels and seeds newly exposed ones, and `resample` stretches the retained frame
to the new size.  Sets @FeedbackFX.ResizeMode.</li>
<li>`coordinateSpace`: `local` (the default) anchors the frame to the filter region, so that it moves with the
element.  `scene` anchors it to the page, so that a moving element leaves a trail in place.  Sets
@FeedbackFX.CoordinateSpace.</li>
</list>

The class attributes also accept the `xvg:` prefix.  The shared `x`, `y`, `width`, `height`, `result` and
`color-interpolation-filters` attributes apply as they do to standard primitives.  The default subregion is the
filter region rather than the subregion of `in`, so a small seed does not confine the simulation.  Invalid
attribute values log a warning and retain their defaults.  In SVG1 and SVG2 compliance modes, a filter that
contains the element is not drawn.  Other renderers do not draw the element.

Each draw advances the effect by one frame, so the rate of change follows the rate at which the document is
redrawn.  Each element with an animated filter should use its own filter, because the filter retains a single frame
regardless of how many elements refer to it.  The retained frame is not saved with the document.

The first filter below leaves a fading trail behind a moving element.  Its filter region covers the page, because
the trail is only drawn within the region and a region relative to the element moves with it.  The second advances
a ripple simulation by one step per draw, starting from a small drop at the centre.  It keeps the two previous
height fields, with `prev2` retaining `prev1` and `prev1` retaining the next state of the wave, and lights the
result.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="trail" filterUnits="userSpaceOnUse" x="0" y="0" width="100%" height="100%"&gt;
    &lt;xvg:feFeedback in="none" decay="0.9" coordinateSpace="scene" result="history"/&gt;
    &lt;feMerge&gt;
      &lt;feMergeNode in="history"/&gt;
      &lt;feMergeNode in="SourceGraphic"/&gt;
    &lt;/feMerge&gt;
  &lt;/filter&gt;
  &lt;filter id="ripples"&gt;
    &lt;xvg:feMath in="none" valueA="1" valueB="0" x="48%" y="48%" width="4%" height="4%" result="drop"/&gt;
    &lt;xvg:feFeedback in="none" outputMode="scalar" source="prev1" result="prev2"/&gt;
    &lt;xvg:feFeedback in="drop" outputMode="scalar" source="wave" result="prev1"/&gt;
    &lt;feConvolveMatrix in="prev1" order="3" kernelMatrix="0 1 0 1 -4 1 0 1 0" divisor="1" edgeMode="none"
      result="laplacian"/&gt;
    &lt;xvg:feMath in="prev1" valueB="2" operator="multiply" result="twice"/&gt;
    &lt;xvg:feMath in="twice" in2="prev2" operator="subtract" result="step"/&gt;
    &lt;xvg:feMath in="laplacian" valueB="0.25" operator="multiply" result="spread"/&gt;
    &lt;xvg:feMath in="step" in2="spread" operator="add" result="sum"/&gt;
    &lt;xvg:feMath in="sum" valueB="0.99" operator="multiply" result="wave"/&gt;
    &lt;feDiffuseLighting in="wave" surfaceScale="4"&gt;
      &lt;feDistantLight azimuth="225" elevation="45"/&gt;
    &lt;/feDiffuseLighting&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feRefraction` element refracts its input through a transparent surface defined by a height field, with
@RefractionFX.  The slope of the surface bends each viewing ray by Snell's law, so a raised dome magnifies like a
convex lens and ripples distort like the surface of water.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the colour image beneath the surface, as for standard primitives.  Sets @FilterEffect.Input.</li>
<li>`heightMap`: the source of the height field, as an earlier `result` name or one of `SourceGraphic`,
`SourceAlpha`, `BackgroundImage` and `BackgroundAlpha`.  A height map is required; the filter is not drawn without
one.  Floating-point heights, such as those from `xvg:outputMode="height"`, are read directly.  Sets
@RefractionFX.HeightMap or @RefractionFX.HeightMapType.</li>
<li>`heightChannel`: the channel read from a colour height map: `R`, `G`, `B`, `A` or `luminance` (the default).
Sets @RefractionFX.HeightChannel.</li>
<li>`heightScale`: the physical height of a height value of 1, as a non-negative length.  A percentage refers to
the normalised diagonal of the filter region.  The default is `10%`.  Sets @RefractionFX.HeightScale.</li>
<li>`thickness`: a non-negative base thickness beneath the surface, measured as for `heightScale`.  The default is
`0`.  Sets @RefractionFX.Thickness.</li>
<li>`outsideIOR` and `insideIOR`: positive refractive indices of the surrounding medium and of the surface layer.
The defaults are `1` (air) and `1.5` (glass).  Equal indices reproduce the input unchanged.  The filter is not drawn
if `insideIOR` is less than `outsideIOR`.  Sets @RefractionFX.OutsideIOR and @RefractionFX.InsideIOR.</li>
<li>`kernelUnitLength`: one or two positive lengths giving the horizontal and vertical spacing of the height samples
that measure the slope.  The vertical spacing defaults to the horizontal one.  A percentage refers to the width or
height of the filter region.  `unitX` and `unitY` set one axis each.  Without these, neighbouring device pixels are
sampled.  Sets @RefractionFX.UnitX and @RefractionFX.UnitY.</li>
<li>`edgeMode` and `heightEdgeMode`: `transparent`, `clamp`, `repeat` or `mirror`, for rays that leave the input's
subregion and for height samples beyond the height map's subregion respectively.  The defaults are `transparent`
and `clamp`.  The `feConvolveMatrix` keywords `none`, `duplicate` and `wrap` are accepted as aliases.  Sets
@RefractionFX.EdgeMode and @RefractionFX.HeightEdgeMode.</li>
<li>`image-rendering`: `optimizeSpeed` selects nearest-neighbour sampling of the input; the default is bilinear.  The
numeric `xvg:resampleMethod` attribute is also accepted, as written by @VectorFilter.EffectXML.  Sets
@RefractionFX.ResampleMethod.</li>
</list>

`heightScale`, `thickness` and `insideIOR` accept `xvg:param` children.  Both endpoints of an `insideIOR` map
and the constant fallback must be at least `outsideIOR`.  The shared `x`, `y`, `width`,
`height`, `result` and `color-interpolation-filters` attributes apply as they do to standard primitives.  Invalid
attribute values log a warning and retain their defaults.  Other renderers do not draw the element.

The first filter below refracts its source through rippled water and lights the ripples from the same height
field, using the refracted image as the surface colour of `xvg:feLighting`.  The second builds a spherical cap with
`xvg:feMath` and magnifies the source through it.  The third fades fluted glass in from left to right by mapping
`heightScale` from the horizontal position.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="water"&gt;
    &lt;feTurbulence type="fractalNoise" baseFrequency="0.025 0.05" numOctaves="3" xvg:outputMode="height"
      result="height"/&gt;
    &lt;xvg:feRefraction in="SourceGraphic" heightMap="height" heightScale="40" thickness="4" insideIOR="1.33"
      edgeMode="mirror" result="refracted"/&gt;
    &lt;xvg:feLighting in="height" in2="refracted" surfaceScale="10" specularConstant="0.6" specularExponent="40"&gt;
      &lt;feDistantLight azimuth="225" elevation="50"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
  &lt;filter id="lens" filterUnits="userSpaceOnUse" x="0" y="0" width="220" height="220"&gt;
    &lt;xvg:feMath operator="position" xvg:outputMode="vector" result="pos"/&gt;
    &lt;xvg:feMath in="pos" operator="subtract" valueB="0.5" xvg:outputMode="vector" result="d"/&gt;
    &lt;xvg:feMath in="d" operator="length" result="r"/&gt;
    &lt;xvg:feMath in="r" in2="r" operator="multiply" result="r2"/&gt;
    &lt;xvg:feMath in="none" valueA="0.16" in2="r2" operator="subtract" result="cap"/&gt;
    &lt;xvg:feMath in="cap" operator="max" valueB="0" result="inside"/&gt;
    &lt;xvg:feMath in="inside" operator="sqrt" result="dome"/&gt;
    &lt;xvg:feRefraction in="SourceGraphic" heightMap="dome" heightScale="220"/&gt;
  &lt;/filter&gt;
  &lt;filter id="fluted"&gt;
    &lt;xvg:feMath operator="position" xvg:outputMode="vector" result="pos"/&gt;
    &lt;xvg:feMath in="pos" operator="vecX" result="u"/&gt;
    &lt;xvg:feMath in="u" operator="multiply" valueB="37.699112" result="phase"/&gt;
    &lt;xvg:feMath in="phase" operator="sin" result="wave"/&gt;
    &lt;xvg:feMath in="wave" operator="abs" result="ridges"/&gt;
    &lt;xvg:feRefraction in="SourceGraphic" heightMap="ridges" heightScale="0" thickness="20" edgeMode="clamp"&gt;
      &lt;xvg:param target="heightScale" in="u" min="0" max="30"/&gt;
    &lt;/xvg:feRefraction&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feSymmetry` element folds a fragment of its input into a kaleidoscope with @SymmetryFX.  The output is
reflected across a lattice of mirrors, so the pattern is continuous across every mirror line whatever the content of
the input.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the input to fold, as for standard primitives.  A scalar or vector field keeps its data kind, and vector
components are repeated without being rotated.  Sets @FilterEffect.Input.</li>
<li>`shape`: `triangle` (the default) for 6-fold rosettes, `square` for 8-fold rosettes, `rhombus` for diamonds
mirrored along both diagonals, or `hexagon` for 12-fold rosettes.  Sets @SymmetryFX.Shape.</li>
<li>`cellWidth`: the horizontal spacing of the lattice, as a positive length.  A percentage refers to the width of the
filter region.  The default is `25%`.  Sets @SymmetryFX.CellWidth.</li>
<li>`cellHeight`: normally omitted, in which case the shape's own height is used: the cell width for `square` and
`rhombus`, and `sqrt(3)/2` times the cell width for `triangle` and `hexagon`.  A value that differs from that height
by more than 0.1% prevents the filter from being drawn.  A percentage refers to the height of the filter region, so
omit `cellHeight` when the region is not square.  Sets @SymmetryFX.CellHeight.</li>
<li>`originX` and `originY`: the position of a lattice vertex, relative to the top-left corner of the filter region.
The defaults are `0`.  Sets @SymmetryFX.OriginX and @SymmetryFX.OriginY.</li>
<li>`sourceCX` and `sourceCY`: the point of the input that appears at the centre of each mirror chamber.  A
percentage refers to the input's subregion, which is also the default position of its centre.  Sets
@SymmetryFX.SourceCX and @SymmetryFX.SourceCY.</li>
<li>`sourceScale`: a positive magnification of the input fragment.  `2` doubles the size of the motif and `0.5` shows
twice as much of the input in each chamber.  The default is `1`.  Sets @SymmetryFX.SourceScale.</li>
<li>`angle`: a clockwise rotation of the input fragment within each chamber, in degrees.  The default is `0`.  Sets
@SymmetryFX.Angle.</li>
<li>`edgeMode`: `clamp` (the default), `transparent`, `repeat` or `mirror`, for fragments that extend beyond the
input's subregion.  The `feConvolveMatrix` keywords `none`, `duplicate` and `wrap` are accepted as aliases of
`transparent`, `clamp` and `repeat`.  Sets @SymmetryFX.EdgeMode.</li>
<li>`image-rendering` and `resampleMethod`: `image-rendering="optimizeSpeed"` or `resampleMethod="neighbour"`
selects nearest-neighbour sampling.  `resampleMethod` also accepts `neighbor`, `bilinear` (the default) and `auto`.
The numeric `xvg:resampleMethod` attribute written by @VectorFilter.EffectXML is accepted as well.  Sets
@SymmetryFX.ResampleMethod.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  The default subregion is the filter region, even when the input is smaller.  With
`primitiveUnits="objectBoundingBox"`, plain numbers in the length attributes are fractions of the bounding box.
Invalid attribute values log a warning and retain their defaults.  Other renderers do not draw the element.

Each shape repeats over an axis-aligned rectangle that can be cropped and repeated seamlessly with `feTile`: `W` by
`W` for `square`, `2W` by `2W` for `rhombus`, `3W` by `sqrt(3)W` for `triangle` and `W` by `sqrt(3)W` for `hexagon`,
where `W` is the cell width.  Only the `square` and `rhombus` tiles have whole-pixel heights when `W` is a whole
number of pixels.

The first filter below turns an image into hexagonal rosettes, magnifying and turning the fragment taken from the
upper left of the image.  The second folds a noise height field into square tiles before lighting the element's
own paint with it, so that the embossed relief is mirrored with the pattern.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="rosette"&gt;
    &lt;xvg:feSymmetry in="SourceGraphic" shape="hexagon" cellWidth="20%" sourceCX="30%" sourceCY="25%"
      sourceScale="1.5" angle="15"/&gt;
  &lt;/filter&gt;
  &lt;filter id="tiles" filterUnits="userSpaceOnUse" x="0" y="0" width="256" height="256"&gt;
    &lt;xvg:feFractalNoise baseFrequency="0.05" outputMode="height" result="noise"/&gt;
    &lt;xvg:feSymmetry in="noise" shape="square" cellWidth="64" edgeMode="mirror" result="height"/&gt;
    &lt;xvg:feLighting in="height" in2="SourceGraphic" surfaceScale="12" specularConstant="0.3"&gt;
      &lt;feDistantLight azimuth="225" elevation="40"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feContour` element measures the distance from each pixel to the outline of a silhouette with @ContourFX.
A single distance field can draw outlines, glows, inset shadows, concentric contour bands and bevels through other
primitives, without re-rasterising the geometry.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the silhouette, as for standard primitives.  Floating-point scalar inputs, such as those from
`xvg:outputMode="height"`, are read directly.  Sets @FilterEffect.Input.</li>
<li>`range`: the greatest distance measured, as a positive length.  Distances beyond it are clamped.  A percentage
refers to the normalised diagonal of the filter region.  The default is `32`.  Sets @ContourFX.Range.</li>
<li>`threshold`: the mask value that separates the inside of the silhouette from the outside.  The default is
`0.5`.  Sets @ContourFX.Threshold.</li>
<li>`mode`: `signed` (the default) is negative inside the silhouette and positive outside it.  `inside` and `outside`
measure one side only and are zero on the other, and `unsigned` is non-negative on both sides.  Sets
@ContourFX.Mode.</li>
<li>`precision`: `antiAliased` (the default) locates the boundary to sub-pixel accuracy from anti-aliased coverage.
`binary` classifies pixels by the threshold alone.  Sets @ContourFX.Precision.</li>
<li>`units`: `pixels` (the default) outputs distances in render pixels.  `normalised` divides them by the range.
`normalized` is also accepted.  Sets @ContourFX.Units.</li>
<li>`channel`: the channel of a colour input that supplies the mask: `R`, `G`, `B`, `A` (the default) or
`luminance`.  The long names `red`, `green`, `blue` and `alpha` are also accepted.  Sets @ContourFX.Channel.</li>
<li>`edgeMode`: `transparent` (the default) treats everything beyond the input as outside the silhouette, and
`clamp` extends the edge of the input.  The `feConvolveMatrix` keywords `none` and `duplicate` are accepted as
aliases.  `repeat` and `mirror` are not supported.  Sets @ContourFX.EdgeMode.</li>
<li>`outputMode`: `scalar` (the default) produces the distance as a floating-point scalar map, and `vector` produces
the unit direction away from the nearest boundary as a floating-point vector map.  Neither can be the last primitive
of a filter.  `image` produces a colour preview with the boundary at mid-grey in `signed` mode.  `height` is accepted
as an alias of `scalar`, and `xvg:outputMode` is also accepted.  Sets @ContourFX.OutputMode.</li>
<li>`colormap`: a named colour ramp for `image` output, such as `cmap:viridis`.  `colourmap`, `colorMap` and
`colourMap` are also accepted.  Child `stop` elements define a custom ramp instead.  Sets @ContourFX.ColourMap and
@ContourFX.Stops.</li>
</list>

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  Invalid attribute values log a warning and retain their defaults.  Other renderers do not draw
the element.

The scalar output is usually shaped by `xvg:feGradientMap`, which draws bands, outlines and glows from ranges of
distance, and by `xvg:feMath`, whose `smoothstep` operator turns the inner distances into a bevel height for
`xvg:feLighting`.  Because `xvg:feMath` produces a floating-point map, use `xvg:feGradientMap` to produce masks for
`feComposite`.

Distances in `pixels` are measured in render pixels, so they change with the scale of the client.  Use `normalised`
units for thresholds that must meet the clamped end of the range, such as a fade at the edge of the bands: a
normalised distance is the same at any uniform scale.

The first filter below draws concentric contour bands around a wordmark and a lit bevel inside it, from one field.
Its distances are normalised, so the bands repeat every 12 units of the 48 unit range and the bevel is 14 units wide.
The second draws a white outline 3 pixels wide and a glow fading over 16 pixels.  The third steers `xvg:feFlow`
strands around the silhouette by turning the vector output through 90 degrees.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="chisel"&gt;
    &lt;xvg:feContour in="SourceAlpha" range="48" units="normalised" result="sdf"/&gt;
    &lt;xvg:feGradientMap in="sdf" inputMin="0" inputMax="1" repeat="4" spreadMethod="repeat"
      colormap="cmap:mako" result="bands"/&gt;
    &lt;xvg:feGradientMap in="sdf" inputMin="0.8" inputMax="1" result="fade"&gt;
      &lt;stop offset="0" stop-color="white"/&gt;
      &lt;stop offset="1" stop-color="white" stop-opacity="0"/&gt;
    &lt;/xvg:feGradientMap&gt;
    &lt;feComposite in="bands" in2="fade" operator="in" result="contours"/&gt;
    &lt;xvg:feMath in="sdf" operator="smoothstep" valueB="0" valueC="-0.29" result="bevel"/&gt;
    &lt;xvg:feLighting in="bevel" in2="SourceGraphic" surfaceScale="18" specularConstant="0.6"&gt;
      &lt;feDistantLight azimuth="225" elevation="38"/&gt;
    &lt;/xvg:feLighting&gt;
    &lt;feComposite in2="SourceAlpha" operator="in" result="letters"/&gt;
    &lt;feMerge&gt;&lt;feMergeNode in="contours"/&gt;&lt;feMergeNode in="letters"/&gt;&lt;/feMerge&gt;
  &lt;/filter&gt;
  &lt;filter id="halo"&gt;
    &lt;xvg:feContour in="SourceAlpha" range="16" mode="outside" result="sdf"/&gt;
    &lt;xvg:feGradientMap in="sdf" inputMin="0" inputMax="16" result="glow"&gt;
      &lt;stop offset="0" stop-color="#8ecae6"/&gt;
      &lt;stop offset="1" stop-color="#8ecae6" stop-opacity="0"/&gt;
    &lt;/xvg:feGradientMap&gt;
    &lt;xvg:feGradientMap in="sdf" inputMin="0.01" inputMax="3" spreadMethod="clip" result="outline"&gt;
      &lt;stop offset="0" stop-color="white"/&gt;
      &lt;stop offset="1" stop-color="white"/&gt;
    &lt;/xvg:feGradientMap&gt;
    &lt;feMerge&gt;
      &lt;feMergeNode in="glow"/&gt;&lt;feMergeNode in="SourceGraphic"/&gt;&lt;feMergeNode in="outline"/&gt;
    &lt;/feMerge&gt;
  &lt;/filter&gt;
  &lt;filter id="stream"&gt;
    &lt;xvg:feContour in="SourceAlpha" range="120" mode="outside" outputMode="vector" result="normal"/&gt;
    &lt;xvg:feMath in="normal" operator="vecX" result="gx"/&gt;
    &lt;xvg:feMath in="normal" operator="vecY" result="gy"/&gt;
    &lt;xvg:feMath in="gy" operator="negate" result="ngy"/&gt;
    &lt;xvg:feMath in="ngy" in2="gx" operator="pack" xvg:outputMode="vector" result="tangent"/&gt;
    &lt;xvg:feFlow fieldMode="inputVector" field="tangent" fieldStrength="1" cellWidth="4%" cellHeight="4%"
      steps="40" combineMode="over" content="colour" outputMode="image" result="strands"/&gt;
    &lt;feMerge&gt;&lt;feMergeNode in="strands"/&gt;&lt;feMergeNode in="SourceGraphic"/&gt;&lt;/feMerge&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feEdge` element measures the slope of a height field with @EdgeFX, for edge detection, outlines, slope
masks, direction fields and normal maps.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the height field, as for standard primitives.  Floating-point heights, such as those from
`xvg:outputMode="height"`, are read directly.  Floating-point vector inputs are not supported.  Sets
@FilterEffect.Input.</li>
<li>`channel`: the channel read from a colour input: `R`, `G`, `B`, `A` or `luminance` (the default).  The long names
`red`, `green`, `blue` and `alpha` are also accepted.  Use `A` to detect the outline of a shape on a transparent
background.  Sets @EdgeFX.Channel.</li>
<li>`method`: the kernel that measures the slope: `sobel` (the default), `scharr` or `central`.  Sets
@EdgeFX.Method.</li>
<li>`outputMode`: `magnitude` (the default), `directional`, `gradient` or `normal`.  The first two produce
floating-point scalar maps and `gradient` produces a floating-point vector map, none of which can be the last
primitive of a filter.  `normal` produces a colour normal map.  `xvg:outputMode` is also accepted.  Sets
@EdgeFX.OutputMode.</li>
<li>`strength`: a non-negative multiplier of the slope.  The default is `1`.  Sets @EdgeFX.Strength.</li>
<li>`angle`: the direction in degrees of the slope measured by `directional` output, clockwise from the positive X
axis: `0` points right, `90` down, `180` left and `270` up.  The default is `0`.  Sets @EdgeFX.Angle.</li>
<li>`heightScale`: the physical height of a height value of 1 in `normal` output, as a non-negative length.  A
percentage refers to the normalised diagonal of the filter region.  The default is `1`.  Sets
@EdgeFX.HeightScale.</li>
<li>`kernelUnitLength`: one or two positive lengths giving the horizontal and vertical spacing of the height samples
that measure the slope.  The vertical spacing defaults to the horizontal one.  A percentage refers to the width or
height of the filter region.  `unitX` and `unitY` set one axis each.  Without these, neighbouring device pixels are
sampled.  Sets @EdgeFX.UnitX and @EdgeFX.UnitY.</li>
<li>`edgeMode`: `transparent`, `clamp` (the default), `repeat` or `mirror`, for height samples beyond the input's
subregion.  `clamp` gives a constant height no slope at the boundary, whereas `transparent` reads zero outside the
input and so detects its boundary as an edge.  The `feConvolveMatrix` keywords `none`, `duplicate` and `wrap` are
accepted as aliases.  Sets @EdgeFX.EdgeMode.</li>
</list>

`strength`, `angle`, `heightScale`, `unitX` and `unitY` accept `xvg:param` children.  The maps can scale or orient
the local slope and change the derivative spacing.  The shared `x`, `y`, `width`, `height`, `result` and
`color-interpolation-filters` attributes apply as they do to standard primitives.  Invalid attribute values log a
warning and retain their defaults.  Other renderers do not draw the element.

Floating-point outputs are usually visualised with `xvg:feGradientMap`.  The `normal` output is flagged as a normal
map, so `xvg:feLighting` can read it through `normalMap`, and `feDisplacementMap` reads it as signed surface
directions without `xvg:normalConvention`.

The first filter below colours the edges of the source graphic.  The second lights cellular domes from a normal map.
The third settles snow on the slopes of a terrain that face the top of the filter region: at an angle of 270 the
slope is negative where the height falls towards the top, so the gradient map's domain is inverted.  The fourth turns
the gradient of a noise field through 90 degrees to trace its contours with `xvg:feFlow`.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="edges"&gt;
    &lt;xvg:feEdge in="SourceGraphic" strength="4" result="edges"/&gt;
    &lt;xvg:feGradientMap in="edges" colormap="cmap:magma"/&gt;
  &lt;/filter&gt;
  &lt;filter id="domes"&gt;
    &lt;xvg:feCellular seed="3" cellSize="18%" mode="f1" outputMode="height" result="height"/&gt;
    &lt;xvg:feEdge in="height" outputMode="normal" heightScale="25" result="normals"/&gt;
    &lt;xvg:feLighting in="height" normalMap="normals" specularConstant="0.5" specularExponent="30"&gt;
      &lt;feDistantLight azimuth="225" elevation="45"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
  &lt;filter id="snow" color-interpolation-filters="sRGB"&gt;
    &lt;feTurbulence type="fractalNoise" baseFrequency="0.012" numOctaves="5" xvg:outputMode="height"
      result="height"/&gt;
    &lt;xvg:feGradientMap in="height" inputMin="0.25" inputMax="0.75" result="rock"&gt;
      &lt;stop offset="0" stop-color="#3b4a2f"/&gt;
      &lt;stop offset="1" stop-color="#a89f91"/&gt;
    &lt;/xvg:feGradientMap&gt;
    &lt;xvg:feEdge in="height" outputMode="directional" angle="270" kernelUnitLength="2" result="facing"/&gt;
    &lt;xvg:feGradientMap in="facing" inputMin="0" inputMax="-0.012" result="snow"&gt;
      &lt;stop offset="0.3" stop-color="white" stop-opacity="0"/&gt;
      &lt;stop offset="0.6" stop-color="white"/&gt;
    &lt;/xvg:feGradientMap&gt;
    &lt;feMerge result="albedo"&gt;&lt;feMergeNode in="rock"/&gt;&lt;feMergeNode in="snow"/&gt;&lt;/feMerge&gt;
    &lt;xvg:feLighting in="height" in2="albedo" surfaceScale="60" specularConstant="0.15" ambient="#606060"&gt;
      &lt;feDistantLight azimuth="225" elevation="40"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
  &lt;filter id="contours"&gt;
    &lt;feTurbulence type="fractalNoise" baseFrequency="0.01" numOctaves="2" xvg:outputMode="height"
      result="height"/&gt;
    &lt;xvg:feEdge in="height" outputMode="gradient" strength="100" result="gradient"/&gt;
    &lt;xvg:feMath in="gradient" operator="vecX" result="gx"/&gt;
    &lt;xvg:feMath in="gradient" operator="vecY" result="gy"/&gt;
    &lt;xvg:feMath in="gy" operator="negate" result="ngy"/&gt;
    &lt;xvg:feMath in="ngy" in2="gx" operator="pack" xvg:outputMode="vector" result="tangent"/&gt;
    &lt;xvg:feFlow fieldMode="inputVector" field="tangent" fieldStrength="1" cellWidth="4%" cellHeight="4%"
      steps="40" strandWidth="1.2%" combineMode="over" content="colour" outputMode="image"/&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:fePercentile` element replaces each pixel with a percentile of its neighbourhood with @PercentileFX, for
median denoising, painterly smoothing, colour-safe erosion and dilation, and smoothing of floating-point height
fields.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the colour image or floating-point scalar field to rank, as for standard primitives.  The output has the
same format.  Floating-point vector inputs are not supported.  Sets @FilterEffect.Input.</li>
<li>`radius`: one or two non-negative lengths giving the horizontal and vertical radii of the neighbourhood.  The
vertical radius defaults to the horizontal one.  A percentage refers to the width or height of the filter region.
`radiusX` and `radiusY` set one axis each.  Without these, the radius is one device pixel.  Radii are rounded to whole
device pixels, a radius of zero disables ranking on that axis, and radii above 127 device pixels prevent the filter
from drawing.  Sets @PercentileFX.RadiusX and @PercentileFX.RadiusY.</li>
<li>`percentile`: the rank to select, from `0` (the minimum) through `50` (the median, and the default) to `100` (the
maximum).  Sets @PercentileFX.Percentile.</li>
<li>`kernelShape`: `rectangle` (the default), `ellipse` or `cross`.  Sets @PercentileFX.KernelShape.</li>
<li>`rankMode`: how colour pixels are ordered: `luminance` (the default) or `alpha` select whole pixels, whereas
`components` ranks each channel independently.  Sets @PercentileFX.RankMode.</li>
<li>`alphaMode`: `preserve` (the default) keeps the alpha of the centre pixel, whereas `ranked` takes the alpha of the
selected pixel, or ranks it independently under `components`.  Sets @PercentileFX.AlphaMode.</li>
<li>`edgeMode`: `transparent`, `clamp` (the default), `repeat` or `mirror`, for samples beyond the input's subregion.
`transparent` ranks transparent black, or 0 for floating-point inputs, beyond the input.  The `feConvolveMatrix`
keywords `none`, `duplicate` and `wrap` are accepted as aliases.  Sets @PercentileFX.EdgeMode.</li>
</list>

`percentile`, `radiusX` and `radiusY` accept `xvg:param` children.  Use the radii to vary the size of the neighbourhood
and the percentile to vary its rank.  The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters`
attributes apply
as they do to standard primitives.  Invalid attribute values log a warning and retain their defaults.  Other renderers
do not draw the element.

The first filter below removes speckle noise from the source graphic with a median that keeps its corners.  The
second wears away the outline of a shape, eroding it at the left and dilating it at the right.  The third smooths a
noise height field before lighting it.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="despeckle"&gt;
    &lt;xvg:fePercentile in="SourceGraphic" radius="2" kernelShape="cross"/&gt;
  &lt;/filter&gt;
  &lt;filter id="wear" filterUnits="userSpaceOnUse" x="0" y="0" width="200" height="100"&gt;
    &lt;feTurbulence type="fractalNoise" baseFrequency="0.05" result="noise"/&gt;
    &lt;xvg:fePercentile in="SourceGraphic" radius="3" kernelShape="ellipse" alphaMode="ranked"&gt;
      &lt;xvg:param target="percentile" in="noise" channel="red" min="0" max="100"/&gt;
    &lt;/xvg:fePercentile&gt;
  &lt;/filter&gt;
  &lt;filter id="terrain"&gt;
    &lt;feTurbulence type="fractalNoise" baseFrequency="0.02" numOctaves="5" xvg:outputMode="height"
      result="height"/&gt;
    &lt;xvg:fePercentile in="height" radius="3" kernelShape="ellipse" result="smooth"/&gt;
    &lt;xvg:feLighting in="smooth" surfaceScale="40"&gt;
      &lt;feDistantLight azimuth="225" elevation="45"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feMotionBlur` element blurs its input along a direction with @MotionBlurFX, for brushed metal, fibres, rain,
streaks and motion trails, and for smoothing floating-point fields along one direction.  Its attributes are
unprefixed:

<list type="bullet">
<li>`in`: the colour image, floating-point scalar field or floating-point vector field to blur, as for standard
primitives.  The output has the same format.  Sets @FilterEffect.Input.</li>
<li>`length`: the full length of the blur along its direction, as a non-negative length in primitive units.  A
percentage refers to the normalised diagonal of the filter region, and the default is `5%`.  A length of zero copies
the input unchanged.  Sets @MotionBlurFX.Length.</li>
<li>`angle`: the direction of the blur in degrees, clockwise from the positive X axis of the user coordinate system.
The default of `0` blurs horizontally.  Sets @MotionBlurFX.Angle.</li>
<li>`spread`: the length of the blur across its direction relative to `length`, from `0` (a line, and the default)
to `1` (equal lengths in both directions).  Sets @MotionBlurFX.Spread.</li>
<li>`kernel`: `gaussian` (the default) fades the blur towards the ends of its support, while `box` weights the support
evenly and gives hard-ended streaks.  With a `spread` of `1`, `box` averages an oriented square rather than a disc.
Sets @MotionBlurFX.Kernel.</li>
<li>`edgeMode`: `transparent` (the default), `clamp`, `repeat` or `mirror`, for samples beyond the input's subregion.
`transparent` reads transparent black, or 0 for floating-point inputs, beyond the input.  The `feConvolveMatrix`
keywords `none`, `duplicate` and `wrap` are accepted as aliases.  Sets @MotionBlurFX.EdgeMode.</li>
</list>

The blur follows the transform of the filtered element, so it rotates, scales and skews with it.  The shared `x`,
`y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to standard
primitives.  Invalid attribute values log a warning and retain their defaults.  Drawing fails if half of the blur
length exceeds 512 device pixels.  Other renderers do not draw the element.

Use `xvg:param` children with targets `length`, `angle` and `spread` to vary the blur across the image.  Each
output pixel uses the local map values for its entire kernel.  Length endpoints accept both percentages and
unscaled lengths.  Angle endpoints are in degrees.  Missing map samples use the corresponding attribute value.
Strict SVG compliance ignores the parameter-map children.

The first filter below streaks a graphic at an angle with hard ends.  The second gives a soft directional blur that
is three times longer than it is wide.  The third brushes a noise height field horizontally before lighting it, for a
brushed metal finish.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="streak" x="-25%" y="-25%" width="150%" height="150%"&gt;
    &lt;xvg:feMotionBlur in="SourceGraphic" length="40" angle="70" kernel="box"/&gt;
  &lt;/filter&gt;
  &lt;filter id="smear" x="-25%" y="-25%" width="150%" height="150%"&gt;
    &lt;xvg:feMotionBlur in="SourceGraphic" length="45" angle="-30" spread="0.33"/&gt;
  &lt;/filter&gt;
  &lt;filter id="brushed"&gt;
    &lt;feTurbulence type="fractalNoise" baseFrequency="0.012 0.15" numOctaves="4" xvg:outputMode="height"
      result="noise"/&gt;
    &lt;xvg:feMotionBlur in="noise" length="30%" edgeMode="mirror" result="height"/&gt;
    &lt;feFlood flood-color="#b4bac2" result="albedo"/&gt;
    &lt;xvg:feLighting in="height" in2="albedo" surfaceScale="0.8" specularConstant="1.2" specularExponent="30"&gt;
      &lt;feDistantLight azimuth="270" elevation="60"/&gt;
    &lt;/xvg:feLighting&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feRadialBlur` element blurs its input along paths defined relative to a centre point with @RadialBlurFX, for
zoom bursts, spinning wheels and rotational motion.  The path grows with the distance from the centre, so content near
the centre stays sharp while content further away is blurred more strongly.  Its attributes are unprefixed:

<list type="bullet">
<li>`in`: the colour image, floating-point scalar field or floating-point vector field to blur, as for standard
primitives.  The output has the same format.  Sets @FilterEffect.Input.</li>
<li>`mode`: `zoom` (the default) streaks along rays from the centre, while `spin` streaks along arcs around it.  Sets
@RadialBlurFX.Mode.</li>
<li>`cx`, `cy`: the centre of the blur in primitive units.  A percentage is measured from the left or top edge of the
filter region across its width or height, and the default of `50%` is the centre of the filter region.  The centre
can lie outside the filter region.  Sets @RadialBlurFX.CX and @RadialBlurFX.CY.</li>
<li>`zoom`: the full sweep of scale factors in `zoom` mode, as a unitless value from `0` to `1`.  A value of `0.4`
samples scale factors from 0.8 to 1.2 about the centre.  The default of `0` copies the input unchanged.  Sets
@RadialBlurFX.Zoom.</li>
<li>`angle`: the full angular sweep in `spin` mode, in degrees from `0` to `360`.  A value of `90` samples from 45
degrees before to 45 degrees after each pixel, and `360` averages a full revolution.  The default of `0` copies the
input unchanged.  Sets @RadialBlurFX.Angle.</li>
<li>`edgeMode`: `transparent` (the default), `clamp`, `repeat` or `mirror`, for samples beyond the input's subregion.
`transparent` reads transparent black, or 0 for floating-point inputs, beyond the input.  The `feConvolveMatrix`
keywords `none`, `duplicate` and `wrap` are accepted as aliases.  Sets @RadialBlurFX.EdgeMode.</li>
</list>

Both `zoom` and `angle` accept `xvg:param` children.  The active mode selects the sweep control, and both
values are retained and exported.  The blur follows the
transform of the filtered element, so a `spin` blur follows elliptical arcs on a scaled or skewed element.  Every
sample has the same weight, so the streaks have hard ends.  The shared `x`, `y`, `width`, `height`, `result` and
`color-interpolation-filters` attributes apply as they do to standard primitives.  Invalid attribute values log a
warning and retain their defaults.  Drawing fails if the blur would read more than 1 Gi samples.  Other renderers do
not draw the element.

The first filter below gives a zoom burst centred on a point to the upper left of the element.  The second spins the
element by 30 degrees about the centre of its filter region.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="burst"&gt;
    &lt;xvg:feRadialBlur in="SourceGraphic" cx="30%" cy="35%" zoom="0.3"/&gt;
  &lt;/filter&gt;
  &lt;filter id="wheel"&gt;
    &lt;xvg:feRadialBlur in="SourceGraphic" mode="spin" angle="30" edgeMode="clamp"/&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

The `xvg:feGrade` element uses @GradeFX to adjust an image or scalar field in one pass.  It requires scene
compliance `NONE`.  The ten numeric attributes also accept `xvg:param` maps.

<list type="bullet">
<li>`blackPoint` and `whitePoint` set the input range (default 0 to 1).  `gamma` raises normalised values to the
reciprocal of its value (default 1).  `outputBlack` and `outputWhite` set the output range (default 0 to 1).</li>
<li>`contrast` adds to the slope about 0.5, then `brightness` adds an offset.  Both default to zero.</li>
<li>`preserveColour` (or `preserveColor`) applies these steps per channel in the filter colour space (`none`,
the default), to linear luminance (`luminance`) or to encoded sRGB luma (`hsy`).</li>
<li>`hue` rotates in degrees, `saturation` adjusts saturation proportionally and `lightness` blends towards black
or white.  All default to zero.  `colourModel` (or `colorModel`) selects `hsl` (default) or `hsy` in encoded sRGB.
Scalar fields ignore these adjustments.  Alpha is unchanged.</li>
</list>

The `xvg:feChannel` element extracts, assembles or replaces the channels of the RGB, HSL, HSV, HSY and CIE Lab colour
models with @ChannelFX.  Extracted channels are floating-point fields in the native units of the model, so they can
be shaped with `xvg:feMath`, `xvg:fePercentile`, `xvg:feGradientMap` and similar primitives before they are recombined.
Its attributes are unprefixed:

<list type="bullet">
<li>`operation`: `extract` (the default) writes one channel of `in` to a floating-point field.  `assemble` builds a
colour image from `first`, `second`, `third` and `alpha`, and does not read `in`.  `replace` copies `in` and replaces
one of its channels with `first`.  Sets @ChannelFX.Operation.</li>
<li>`colourModel` (or `colorModel`): `rgb` (the default) for red, green and blue from 0 to 1 in the primitive's colour
space.  The models `hsl`, `hsv` and `hsy` use hue in degrees followed by saturation and lightness, value or
Rec. 601 luma from 0 to 1.  For `hsy`, use `h` or `hue`, `s` or `saturation` and `y`, `luma` or `lightness`.
Use `lab` for CIE L* from 0 to 100 followed by the signed a* and b*, referenced to D65.
The `hsl`, `hsv`, `hsy` and `lab` models use encoded sRGB.  Sets @ChannelFX.ColourModel.</li>
<li>`channel`: the channel extracted or replaced: `first` (the default), `second`, `third` or `alpha`.  The names of
the model's components are also accepted, case-insensitively: `r`, `g` and `b` (or `red`, `green` and `blue`) for
`rgb`; `h`, `s` and `l` (or `hue`, `saturation` and `lightness`) for `hsl`; `h`, `s` and `v` (or `hue`, `saturation`
and `value`) for `hsv`; and `l`, `a` and `b` (or `l*`, `a*`, `b*` and `lightness`) for `lab`.  In the `lab` model `a`
means a*, whereas `alpha` always means the alpha channel.  The name is resolved against `colourModel` regardless of
attribute order.  Sets @ChannelFX.Channel.</li>
<li>`first`, `second`, `third` and `alpha`: the sources of the components and alpha.  Each accepts `SourceGraphic`,
`SourceAlpha`, `BackgroundImage`, `BackgroundAlpha`, an earlier `result`, or `none` (the default) to use the matching
constant.  A floating-point result is read in the native units of the model.  A colour image is read through the
matching `firstChannel`, `secondChannel`, `thirdChannel` or `alphaChannel`, in the range 0 to 1.  `replace` reads
`first` as the replacement value and `alpha`, when bound, as an alpha override.  Sets @ChannelFX.First,
@ChannelFX.Second, @ChannelFX.Third and @ChannelFX.Alpha.</li>
<li>`firstValue`, `secondValue` and `thirdValue`: finite constants in the native units of the model, used when the
matching source is `none` (default `0`).  `alphaValue` is the alpha from 0 to 1 used by `assemble` when `alpha` is
`none` (default `1`).  Sets @ChannelFX.FirstValue, @ChannelFX.SecondValue, @ChannelFX.ThirdValue and
@ChannelFX.AlphaValue.</li>
<li>`firstChannel`, `secondChannel` and `thirdChannel`: the channel read from a colour image: `luminance` (the
default), `R`, `G`, `B` or `A`.  `alphaChannel` takes the same values and defaults to `A`.  Sets
@ChannelFX.FirstChannel, @ChannelFX.SecondChannel, @ChannelFX.ThirdChannel and @ChannelFX.AlphaChannel.</li>
<li>`gamutMode`: `clip` (the default) clamps colours to the sRGB gamut, whereas `error` prevents the filter from
drawing if a visible pixel is out of gamut.  Sets @ChannelFX.GamutMode.</li>
</list>

An extracted channel is a floating-point field, so the last primitive of a filter cannot be an `extract`.  Hue values
wrap, so a hue rotation can be written as an addition.  A colour image read by `first`, `second` or `third` is not
rescaled into degrees or Lab units, so scale it with `xvg:feMath` first when it drives a hue or Lab channel.

The shared `x`, `y`, `width`, `height`, `result` and `color-interpolation-filters` attributes apply as they do to
standard primitives.  `in` defaults to the previous effect or `SourceGraphic` for `extract` and `replace`.  Invalid
attribute values log a warning and retain their defaults, and an unresolved result name prevents the filter from
rendering only if the operation reads that input.  Other renderers do not draw the element.

The first filter below rotates the hue of the source graphic by 120 degrees.  The second sharpens the lightness of
an image in CIE Lab without changing its colours.  The third builds a colour image from two noise fields, with the
alpha of the source graphic.

<pre>
&lt;defs xmlns:xvg="http://www.kotuku.dev/xmlns/svg"&gt;
  &lt;filter id="hue"&gt;
    &lt;xvg:feChannel in="SourceGraphic" colourModel="hsl" channel="hue" result="h"/&gt;
    &lt;xvg:feMath in="h" operator="add" valueB="120" result="rotated"/&gt;
    &lt;xvg:feChannel in="SourceGraphic" operation="replace" colourModel="hsl" channel="hue" first="rotated"/&gt;
  &lt;/filter&gt;
  &lt;filter id="sharpen"&gt;
    &lt;xvg:feChannel in="SourceGraphic" colourModel="lab" channel="l" result="l"/&gt;
    &lt;xvg:fePercentile in="l" radius="2" result="soft"/&gt;
    &lt;xvg:feMath in="l" in2="soft" operator="lerp" valueC="-0.8" result="sharp"/&gt;
    &lt;xvg:feChannel in="SourceGraphic" operation="replace" colourModel="lab" channel="l" first="sharp"/&gt;
  &lt;/filter&gt;
  &lt;filter id="assemble"&gt;
    &lt;feTurbulence baseFrequency="0.03" seed="1" xvg:outputMode="height" result="r"/&gt;
    &lt;feTurbulence baseFrequency="0.03" seed="2" xvg:outputMode="height" result="b"/&gt;
    &lt;xvg:feChannel operation="assemble" first="r" secondValue="0.3" third="b" alpha="SourceAlpha"/&gt;
  &lt;/filter&gt;
&lt;/defs&gt;
</pre>

Animation timing is controlled through the #FrameRate field, with callback support via #FrameCallback for custom
rendering workflows.  The implementation maintains compatibility with the complete SVG specification while providing
enhanced programmatic access unique to Kotuku.

Please refer to the W3C's online documentation for exhaustive information on the SVG standard.

*********************************************************************************************************************/

static void notify_free_scene(OBJECTPTR Object, ACTIONID ActionID, ERR Result, APTR Args)
{
   auto Self = (extSVG *)CurrentContext();
   if (Self->AnimationTimer) { UpdateTimer(Self->AnimationTimer, 0); Self->AnimationTimer = nullptr; }
}

/*********************************************************************************************************************
-ACTION-
Activate: Initiates playback of SVG animations.

SVG documents containing SMIL animation features will remain static until activated through this action.  Upon
activation, the animation system begins processing animation sequences in the background according to the configured
#FrameRate.  The #Scene will be automatically redrawn as each frame is computed, ensuring smooth visual transitions.

To integrate custom rendering logic with the animation cycle, configure the #FrameCallback field with an appropriate
function.  This callback will be triggered after each frame preparation, enabling applications to implement custom
rendering workflows or capture animation frames.

<b>Note:</b> If the SVG document contains no animation elements, this action completes successfully but has no visual
effect.

-END-
*********************************************************************************************************************/

static ERR SVG_Activate(extSVG *Self)
{
   if (!Self->Animations.empty()) {
      if (Self->PauseStart) { // Resume from a paused state; the paused interval is excluded from the animation clock
         Self->PausedTime += (double(PreciseTime()) / 1000000.0) - Self->PauseStart;
         Self->PauseStart = 0;
      }

      if (!Self->AnimationTimer) {
         SubscribeTimer(1.0 / (double)Self->FrameRate, C_FUNCTION(animation_timer), &Self->AnimationTimer);
         SubscribeAction(Self->Scene, AC::Free, C_FUNCTION(notify_free_scene));
      }
      else UpdateTimer(Self->AnimationTimer, 1.0 / (double)Self->FrameRate);
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Deactivate: Pauses automatic SVG animation playback.

This action stops the animation timer and freezes the document clock.  #Seek() and user input can still update
the displayed frame.  Call #Activate() to resume playback from the paused position.

-END-
*********************************************************************************************************************/

static ERR SVG_Deactivate(extSVG *Self)
{
   if (Self->AnimationTimer) {
      UpdateTimer(Self->AnimationTimer, 0);
      Self->AnimationTimer = nullptr;
      if (Self->Scene) UnsubscribeAction(Self->Scene, AC::Free); // Activate() will resubscribe
      Self->PauseStart = double(PreciseTime()) / 1000000.0;
   }
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
Seek: Moves SVG animation playback to a document time in seconds.

Seek updates the scene immediately and invokes #FrameCallback, including while playback is paused or before the first
#Activate().  It preserves the playing or paused state.  Seeking before activation leaves playback paused at the new
position until #Activate() is called.

`SEEK::START` uses `Offset` as the document time.  `SEEK::CURRENT` adds `Offset` to the current document time.
`SEEK::END` subtracts `Offset` from the document duration, and `SEEK::RELATIVE` multiplies that duration by `Offset`
(e.g. `0.5` selects the midpoint).  Negative results are clamped to zero; positions beyond the end are allowed.

The document duration is the latest resolved animation end, as reported by #Duration.  If any animation has an
unresolved or indefinite end, `SEEK::END` and `SEEK::RELATIVE` return `ERR::NoSupport`.  Start and current positions
remain available.  Seeking backwards discards event-triggered begin and end instances whose input occurred after
the new position.  Documents without animations return success without rendering or invoking the callback.
Read #Position to obtain the selected time.

-ERRORS-
Okay
NullArgs
Args: The position is invalid, the offset is not finite, or the resulting time is not finite.
NoSupport: The document duration is indefinite and the position requires a finite duration.
-TAGS-
mutates-object, callback-inlines
-END-
*********************************************************************************************************************/

static ERR SVG_Seek(extSVG *Self, struct acSeek *Args)
{
   if (!Args) return ERR::NullArgs;
   if (!std::isfinite(Args->Offset)) return ERR::Args;
   if ((Args->Position != SEEK::START) and (Args->Position != SEEK::CURRENT) and
       (Args->Position != SEEK::END) and (Args->Position != SEEK::RELATIVE)) return ERR::Args;
   if (Self->Animations.empty()) return ERR::Okay;

   const double now = Self->PauseStart ? Self->PauseStart : double(PreciseTime()) / 1000000.0;
   const double clock = now - Self->PausedTime;
   double time = Args->Offset;
   if (Args->Position IS SEEK::CURRENT) {
      time += Self->AnimEpoch ? std::max(0.0, clock - Self->AnimEpoch) : 0;
   }
   else if ((Args->Position IS SEEK::END) or (Args->Position IS SEEK::RELATIVE)) {
      resolve_animations(Self);
      if (!std::isfinite(Self->AnimationDuration)) return ERR::NoSupport;
      time = (Args->Position IS SEEK::END) ? Self->AnimationDuration - time : Self->AnimationDuration * time;
   }
   if (!std::isfinite(time)) return ERR::Args;
   time = std::max(0.0, time);

   if (!Self->AnimEpoch) Self->AnimEpoch = clock;
   Self->PausedTime = now - Self->AnimEpoch - time;
   if (!Self->AnimationTimer) Self->PauseStart = now;
   render_frame(Self, time);
   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
DataFeed: Processes SVG data streams for incremental document parsing.

The DataFeed action enables real-time processing of SVG data streams, allowing documents to be parsed incrementally
as data becomes available.  This is particularly useful for network-based loading scenarios or when processing large
SVG documents that may arrive in segments.

The action accepts XML data streams and integrates them into the existing document structure.  Multiple DataFeed
calls can be made to build up complex SVG documents progressively.

<b>Supported data types:</b> `DATA::XML` for SVG content streams.

This mechanism provides an alternative to the static #Statement field for scenarios requiring dynamic content
loading or streaming workflows.

-END-
*********************************************************************************************************************/

static ERR SVG_DataFeed(extSVG *Self, struct acDataFeed *Args)
{
   if (!Args) return ERR::NullArgs;

   if (Args->Datatype IS DATA::XML) {
      return parse_svg(Self, std::string_view{},
         std::string_view((const char *)Args->Buffer.data(), Args->Buffer.size()));
   }

   return ERR::Okay;
}

/*********************************************************************************************************************
-ACTION-
GetKey: Retrieves the value of a document parameter.

GetKey() returns the document-level value of a parameter that was defined with #SetKey() or the query string of
the #Path.  A value defined by #SetKey() takes precedence.  A leading `--` is removed from the key.  Values declared
by `&lt;param&gt;` elements are scoped to their `&lt;use&gt;` instance and cannot be retrieved.

-ERRORS-
Okay
Args
UnsupportedField: The parameter is not defined.
-END-
*********************************************************************************************************************/

static ERR SVG_GetKey(extSVG *Self, struct acGetKey *Args)
{
   if ((not Args) or (not Args->Value)) return ERR::Args;

   if (auto value = find_param(Self, nullptr, param_key(Args->Key))) {
      Args->Value->assign(*value);
      return ERR::Okay;
   }

   Args->Value->clear();
   return ERR::UnsupportedField;
}

/*********************************************************************************************************************
-ACTION-
Init: Initialises the SVG object and processes source content.

The initialisation process establishes the scene graph structure and processes any specified SVG source content.  If
a #Path has been configured, the referenced SVG file will be loaded and parsed immediately.  Alternatively, if
#Statement contains SVG data, that content will be processed instead.

The default behaviour creates a local @VectorScene object to contain the generated scene graph.  Its
@VectorScene.Compliance is set to `SVG2` so that the document is rendered to the SVG standard.  If the document
declares a Kōtuku namespace, for instance `xmlns:xvg="http://www.kotuku.dev/xmlns/svg"`, it is asking for
features beyond the standard and Compliance defaults to `NONE`.  The namespace declaration alone enables this
behaviour.  Set the root `xvg:compliance` attribute to `svg1` or `svg2` to select standard rendering in a
document that uses Kōtuku markup.

The local scene can be overridden by setting the #Target field to redirect content into an existing scene graph
structure, enabling integration with existing UI components.  The @VectorScene.Compliance of a target's scene is not
modified.

The initialisation sequence includes:

<list type="ordered">
<li>Scene graph structure creation or validation of the specified #Target</li>
<li>SVG document parsing and scene graph population</li>
<li>Resolution of SVG references, definitions, and symbol libraries</li>
<li>Animation sequence preparation for documents containing SMIL features</li>
</list>

Successfully initialised SVG objects provide immediate access to the generated scene graph via the #Scene and
#Viewport fields, enabling programmatic manipulation of individual graphic elements.

-END-
*********************************************************************************************************************/

static ERR SVG_Init(extSVG *Self)
{
   if (!Self->Target) {
      if ((Self->Target = objVectorScene::create::local())) {
         Self->Scene = (objVectorScene *)Self->Target;
         Self->Scene->setCompliance(VSC::SVG2);
      }
      else return ERR::NewObject;
   }

   if (not Self->Path.empty()) return parse_svg(Self, Self->Path, std::string_view{});
   else if (not Self->Statement.empty()) return parse_svg(Self, std::string_view{}, Self->Statement);

   return ERR::Okay;
}

/*********************************************************************************************************************

-METHOD-
ParseSymbol: Instantiates an SVG symbol definition within a target viewport.

ParseSymbol() enables dynamic instantiation of SVG symbol definitions that were declared within the loaded document.
This method provides macro-like functionality, allowing complex graphical elements to be replicated and positioned as
needed throughout the application.  This approach promotes efficient memory usage and consistent visual design while
enabling dynamic scene graph construction.

The specified `ID` must correspond to a symbol element that exists within the current document's definition library.
The generated content will be structured within the provided @VectorViewport, which must be part of an established
scene graph.

-INPUT-
strview ID: Name of the symbol to parse.
obj(VectorViewport) Viewport: The target viewport.

-RESULT-
Okay: Symbol successfully parsed and instantiated.
NullArgs: Required parameters were not provided.
NotFound: The specified symbol ID does not exist in the document.

-TAGS-
mutates-input
-END-

*********************************************************************************************************************/

static ERR SVG_ParseSymbol(extSVG *Self, struct svg::ParseSymbol *Args)
{
   kt::Log log;

   if ((!Args) or (Args->ID.empty()) or (!Args->Viewport)) return log.warning(ERR::NullArgs);

   if (auto tagref = find_href_tag(Self, Args->ID)) {
      if (not Self->LetDecls.empty()) eval_document_lets(Self);
      ParamScope scope;
      scope.ScopeID = ++Self->NextParamScopeID;
      TagInstance symbol(Self, *tagref, &scope);
      svgState state(Self);
      state.m_param_scope = &scope;
      if (not passes_xvg_condition(Self, *symbol.tag, &scope)) return ERR::Okay;
      state.process_children(*symbol.tag, Args->Viewport);
      Self->AnimTimingDirty = true;
      prepare_value_animations(Self);
      prepare_animation_input(Self);
      resolve_animations(Self);
      return ERR::Okay;
   }
   else {
      log.warning("Symbol '%.*s' not found.", int(Args->ID.size()), Args->ID.data());
      return ERR::NotFound;
   }
}

//********************************************************************************************************************
// An SVG with a Target shares the client's scene, so drawing that scene would draw the client's content as well.
// Render() and SaveImage() use a private copy of the document instead, parsed from the same source with the same
// parameters and colour.  Documents that were only supplied through DataFeed() cannot be copied.

static ERR create_private_copy(extSVG *Self, extSVG **Result)
{
   kt::Log log(__FUNCTION__);

   if ((Self->Path.empty()) and (Self->Statement.empty())) return log.warning(ERR::NoSupport);

   extSVG *copy;
   if (NewLocalObject(CLASSID::SVG, &copy) != ERR::Okay) return log.warning(ERR::NewObject);

   copy->Path      = Self->Path;
   copy->Statement = Self->Statement;
   copy->Colour    = Self->Colour;
   copy->Params    = Self->Params;
   copy->Flags     = Self->Flags & ~(SVF::AUTOSCALE|SVF::ENFORCE_TRACKING);

   if (InitObject(copy) != ERR::Okay) {
      FreeResource(copy);
      return log.warning(ERR::Init);
   }

   *Result = copy;
   return ERR::Okay;
}

//********************************************************************************************************************
// Returns true if the SVG draws into a client's scene (#Target) rather than one that it owns.

static bool is_targeted(extSVG *Self)
{
   return Self->Scene->ownerID() != Self->UID;
}

//********************************************************************************************************************
// The native size of a document is the width and height of its root viewport, else its view box, else 1920x1080.

static void document_size(extSVG *Self, double &Width, double &Height)
{
   Width  = 0;
   Height = 0;

   if (auto view = Self->Viewport) {
      Unit width(0), height(0);
      if (Self->AutoscaleWidth.defined()) Width = Self->AutoscaleWidth;
      else if (view->getWidth(width) IS ERR::Okay) Width = width;
      if (Self->AutoscaleHeight.defined()) Height = Self->AutoscaleHeight;
      else if (view->getHeight(height) IS ERR::Okay) Height = height;
      if (Width <= 0)  view->getViewWidth(Width);
      if (Height <= 0) view->getViewHeight(Height);
   }

   if (Width <= 0)  Width  = 1920;
   if (Height <= 0) Height = 1080;
}

//********************************************************************************************************************
// Draws a document that owns its scene into the (X, Y, Width, Height) area of Bitmap.  The scene's bitmap and page
// size, the root viewport's size and the bitmap's clip region are restored before returning.

static ERR render_document(extSVG *Self, objBitmap *Bitmap, int X, int Y, int Width, int Height)
{
   kt::Log log(__FUNCTION__);

   auto scene = Self->Scene;
   auto view  = Self->Viewport;
   if (not view) return log.warning(ERR::NoData);

   auto clip = Bitmap->Clip;
   ClipRectangle area = { std::max(clip.Left, X), std::max(clip.Top, Y),
      std::min(clip.Right, X + Width), std::min(clip.Bottom, Y + Height) };
   if ((area.Right <= area.Left) or (area.Bottom <= area.Top)) return ERR::Okay;

   double doc_width, doc_height;
   document_size(Self, doc_width, doc_height);

   Unit saved_width(0, FD_PURE), saved_height(0, FD_PURE);
   view->getWidth(saved_width);
   view->getHeight(saved_height);
   saved_width.Type  &= ~FD_PURE;
   saved_height.Type &= ~FD_PURE;

   auto saved_bitmap      = scene->Bitmap;
   auto saved_page_width  = scene->PageWidth;
   auto saved_page_height = scene->PageHeight;

   // Fix the root viewport at the document's native size, then scale it uniformly into the target area and centre
   // it.  Without a fixed size, a percentage-sized root would follow the temporary page size.

   view->setWidth(Unit(doc_width));
   view->setHeight(Unit(doc_height));

   VectorMatrix *matrix = nullptr;
   if (auto error = view->newMatrix(&matrix, true); error != ERR::Okay) {
      view->setWidth(saved_width);
      view->setHeight(saved_height);
      return log.warning(error);
   }

   auto scale = std::min(double(Width) / doc_width, double(Height) / doc_height);
   vec::Scale(matrix, scale, scale);
   vec::Translate(matrix, X + ((Width - (doc_width * scale)) * 0.5), Y + ((Height - (doc_height * scale)) * 0.5));
   vec::FlushMatrix(matrix);

   scene->setBitmap(Bitmap);
   scene->setPageWidth(Bitmap->Width);
   scene->setPageHeight(Bitmap->Height);
   Bitmap->Clip = area;

   auto error = Action(AC::Draw, scene, nullptr);

   Bitmap->Clip = clip;
   scene->setBitmap(saved_bitmap);
   scene->PageWidth  = saved_page_width; // Direct assignment because the setters do not accept zero
   scene->PageHeight = saved_page_height;
   view->freeMatrix(matrix);
   view->setWidth(saved_width);
   view->setHeight(saved_height);
   acRefresh(view);
   return error;
}

/*********************************************************************************************************************

-METHOD-
Render: Performs high-quality rasterisation of the SVG document to a target bitmap.

This method rasterises the SVG document into the `(X, Y, Width, Height)` area of the target bitmap.  The rendering
process handles all vector elements, gradients, filters, and effects with full anti-aliasing and precision.

The document is scaled uniformly from its native size to fit the area, preserving its aspect ratio, and is centred
within it.  The native size is the width and height of the root viewport, else its view box, else 1920x1080.  Output
is clipped to the area and to the bitmap's clip region.  The document is drawn over the existing content of the
bitmap, which is not cleared first.

The SVG object's scene is restored after drawing, so rendering does not affect the scene graph or a later draw.  If
the SVG has a #Target, it shares the client's scene; a private copy of the document is parsed from the #Path or
#Statement and drawn instead, so the client's content is not included.  The copy uses the same parameters and #Colour
and starts at the beginning of any animation.

<b>Performance considerations:</b> Rendering complex SVG documents with multiple effects and high resolutions may
require significant processing time.  Consider using appropriate dimensions that balance quality requirements with
performance constraints.

-INPUT-
obj(Bitmap) Bitmap: The target bitmap object to receive the rendered content.
int X: Horizontal position within the target bitmap.
int Y: Vertical position within the target bitmap.
int Width: Desired width of the rendered output in pixels.
int Height: Desired height of the rendered output in pixels.

-RESULT-
Okay: Rendering completed successfully.
NullArgs: Required bitmap parameter was not provided.
Args: The width or height is less than 1.
NoData: The document has no root viewport.
NoSupport: The SVG has a #Target, and its document was not supplied through #Path or #Statement.

-TAGS-
blocking, mutates-input
-END-

*********************************************************************************************************************/

static ERR SVG_Render(extSVG *Self, struct svg::Render *Args)
{
   kt::Log log;

   if ((not Args) or (not Args->Bitmap)) return log.warning(ERR::NullArgs);
   if ((Args->Width < 1) or (Args->Height < 1)) return log.warning(ERR::Args);

   if (is_targeted(Self)) {
      extSVG *copy;
      if (auto error = create_private_copy(Self, &copy); error != ERR::Okay) return error;
      auto error = render_document(copy, Args->Bitmap, Args->X, Args->Y, Args->Width, Args->Height);
      FreeResource(copy);
      return error;
   }

   return render_document(Self, Args->Bitmap, Args->X, Args->Y, Args->Width, Args->Height);
}

/*********************************************************************************************************************
-ACTION-
SaveImage: Saves the SVG document as a PNG image.

This action renders the SVG document at its native size and saves the result.  The native size is the width and
height of the root viewport, else its view box, else 1920x1080.  Fractional sizes are rounded up.  Areas that the
document does not paint are transparent.  If the SVG has a #Target, a private copy of the document is rendered, as
described for #Render().

The image will be saved in PNG format by default, but can be changed by specifying an alternate `ClassID`.  PNG
is recommended in particular because it supports an alpha channel.

-ERRORS-
Okay
NullArgs
CreateObject
NoData: The document has no root viewport.
NoSupport: The SVG has a #Target, and its document was not supplied through #Path or #Statement.
-END-
*********************************************************************************************************************/

static ERR SVG_SaveImage(extSVG *Self, struct acSaveImage *Args)
{
   kt::Log log;

   if (not Args) return log.warning(ERR::NullArgs);

   if (is_targeted(Self)) {
      extSVG *copy;
      if (auto error = create_private_copy(Self, &copy); error != ERR::Okay) return error;
      auto error = SVG_SaveImage(copy, Args);
      FreeResource(copy);
      return error;
   }

   if (not Self->Viewport) return log.warning(ERR::NoData);

   double doc_width, doc_height;
   document_size(Self, doc_width, doc_height);
   auto width  = int(std::ceil(doc_width));
   auto height = int(std::ceil(doc_height));

   auto pic = objImage::create { fl::Width(width), fl::Height(height), fl::Flags(PCF::NEW|PCF::FORCE_ALPHA_32) };
   if (not pic.ok()) return log.warning(ERR::CreateObject);

   gfx::DrawRectangle(pic->Bitmap, 0, 0, width, height, 0, BAF::FILL); // Unblended, so the image is transparent

   if (auto error = render_document(Self, pic->Bitmap, 0, 0, width, height); error != ERR::Okay) return error;
   return acSaveImage(*pic, Args->Dest, Args->ClassID);
}

/*********************************************************************************************************************
-ACTION-
SaveToObject: Saves the SVG document to a data object.

Filters are saved with their input graph, primitive settings and Kōtuku extensions.  File-backed filter resources
use references relative to the document folder.  Keep those resources available at the same relative paths when
moving the document.  If a filter cannot be serialised, the action returns an error before writing to the destination.
-END-
*********************************************************************************************************************/

static ERR SVG_SaveToObject(extSVG *Self, struct acSaveToObject *Args)
{
   kt::Log log;
   std::span<struct ActionEntry> actions;

   if (!Self->Viewport) return log.warning(ERR::NoData);

   if ((Args->ClassID != CLASSID::NIL) and (Args->ClassID != CLASSID::SVG)) {
      auto mc = (objMetaClass *)FindClass(Args->ClassID);
      if ((!mc->getActionTable(actions)) and (not actions.empty())) {
         if ((actions[int(AC::SaveToObject)].PerformAction) and (actions[int(AC::SaveToObject)].PerformAction != (APTR)SVG_SaveToObject)) {
            return actions[int(AC::SaveToObject)].PerformAction(Self, Args);
         }
         else if ((actions[int(AC::SaveImage)].PerformAction) and (actions[int(AC::SaveImage)].PerformAction != (APTR)SVG_SaveImage)) {
            struct acSaveImage saveimage = { .Dest = Args->Dest };
            return actions[int(AC::SaveImage)].PerformAction(Self, &saveimage);
         }
         else return log.warning(ERR::NoSupport);
      }
      else return log.warning(ERR::GetField);
   }
   else {
      // Seed the document with the XML header and root <svg> element in a single statement.  The XML API requires
      // an existing anchor tag for InsertXML(), so an empty document cannot be populated incrementally - the initial
      // tree must be supplied via the Statement field at creation time.

      static const std::string root_doc =
         "<?xml version=\"1.0\" standalone=\"no\"?>\n"
         "<svg version=\"1.2\" xmlns=\"http://www.w3.org/2000/svg\" "
         "xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:xvg=\"http://www.kotuku.dev/xmlns/svg\"/>";

      auto xml = objXML::create { fl::Flags(XMF::NEW|XMF::READABLE), fl::Statement(root_doc) };

      if (xml.ok()) {
         Self->XML = *xml;

         ERR error = ERR::Okay;

         // Locate the root <svg> tag; child content and definitions are attached beneath it.

         XTag *tag = nullptr;
         for (auto &scan : xml->Tags) {
            if ((scan.isTag()) and (kt::iequals(scan.name(), "svg"))) { tag = &scan; break; }
         }
         if (not tag) error = ERR::Search;

         int index = (tag) ? tag->ID : 0;

         if (!error) {
            bool multiple_viewports = (Self->Scene->Viewport->Next) ? true : false;
            if (multiple_viewports) {
               if (!(error = save_svg_defs(Self, *xml, Self->Scene, index))) {
                  for (auto scan=Self->Scene->Viewport; scan; scan=(objVectorViewport *)scan->Next) {
                     if (!scan->Child) continue; // Ignore dummy viewports with no content
                     save_svg_scan(Self, *xml, scan, index);
                  }

                  error = save_svg_document(Self, *xml, index, Args->Dest);
               }
            }
            else {
               double x, y, width, height;

               if (!error) error = Self->Viewport->getViewX(x);
               if (!error) error = Self->Viewport->getViewY(y);
               if (!error) error = Self->Viewport->getViewWidth(width);
               if (!error) error = Self->Viewport->getViewHeight(height);

               if (!error) {
                  char buffer[80];
                  snprintf(buffer, sizeof(buffer), "%g %g %g %g", x, y, width, height);
                  xml::NewAttrib(tag, "viewBox", buffer);
               }

               if (!error) {
                  Unit unit(0, FD_PURE); // Request original client setting

                  if ((!error) and (!Self->Viewport->getX(unit))) set_dimension(tag, "x", unit);
                  if ((!error) and (!Self->Viewport->getY(unit))) set_dimension(tag, "y", unit);
                  if ((!error) and (!Self->Viewport->getWidth(unit))) set_dimension(tag, "width", unit);
                  if ((!error) and (!Self->Viewport->getHeight(unit))) set_dimension(tag, "height", unit);
               }

               // The root composites in sRGB by default when the document is parsed, so only linearRGB is written.

               VCS colour_space;
               if ((!error) and (!Self->Viewport->getColourSpace(colour_space)) and
                   (colour_space IS VCS::LINEAR_RGB)) {
                  xml::NewAttrib(tag, "color-interpolation", "linearRGB");
               }

               if (!error) {
                  if (!(error = save_svg_defs(Self, *xml, Self->Scene, index))) {
                     for (auto scan=((objVector *)Self->Viewport)->Child; scan; scan=scan->Next) {
                        save_svg_scan(Self, *xml, scan, index);
                     }

                     error = save_svg_document(Self, *xml, index, Args->Dest);
                  }
               }
            }

            Self->XML = nullptr;
         }

         return error;
      }
      else return ERR::CreateObject;
   }
}

/*********************************************************************************************************************
-ACTION-
SetKey: Defines a document parameter.

SetKey() defines a parameter value for substitution into `env()` and `param()` references in the SVG document.
Please refer to the Parameters section of the class documentation for the syntax and rules.  A leading `--` is removed
from the key, so `--glaze` and `glaze` define the same parameter.  An existing value of the same name is replaced, and
zero-length values are permitted.

Parameters should be set prior to initialisation.  Setting a value afterwards does not alter the existing scene graph;
the value is applied by the next parse and by #ParseSymbol().

-ERRORS-
Okay
NullArgs: The key is empty.
InvalidValue: The key is `--` alone, or contains white-space or parentheses, so cannot be referenced.
-END-
*********************************************************************************************************************/

static ERR SVG_SetKey(extSVG *Self, struct acSetKey *Args)
{
   if ((not Args) or (Args->Key.empty())) return ERR::NullArgs;

   const auto key = param_key(Args->Key);
   if (key.empty()) return ERR::InvalidValue;

   for (auto ch : key) {
      if ((unsigned(ch) <= 0x20) or (ch IS '(') or (ch IS ')')) return ERR::InvalidValue;
   }

   if (auto it = Self->Params.find(key); it != Self->Params.end()) it->second.assign(Args->Value);
   else Self->Params.emplace(std::string(key), std::string(Args->Value));
   Self->ParamsModified = true;
   Self->ParamEpoch++;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Colour: Defines the default fill to use for `currentColor` references.

Set the Colour value to alter the default fill that is used for `currentColor` references.  Typically a standard RGB
painter fill reference should be used for this purpose, e.g. `rgb(255,255,255)`.  It is however, also acceptable to use
URL references to named definitions such as gradients and images.  This will work as long as the named definition is
registered in the top-level @VectorScene object.

<b>Supported formats:</b>
<list type="bullet">
<li>RGB values: `rgb(red, green, blue)`</li>
<li>Hexadecimal notation: six-digit triplets or three-digit shorthand triplets</li>
<li>Named colours: Standard SVG colour names</li>
<li>URL references: `url(#gradientId)` for complex paint definitions</li>
</list>

-FIELD-
Duration: The resolved length of the document's animations, measured in seconds.

Duration reports the latest resolved end of all animations in the document.  It is the same duration that #Seek()
uses for `SEEK::END` and `SEEK::RELATIVE`, accounting for begin offsets, multiple begin instances, repeat counts,
`repeatDur`, `min` and `max` bounds, restart interruptions and syncbase chains.  Documents without animations, and
documents whose animations all end at or before zero, report `0`.

A value of `-1` indicates that at least one animation has an indefinite or unresolved end, for instance an indefinite
repeat without a finite bound, an interval that waits on user input, a missing syncbase reference or a timing cycle.  In
this state `SEEK::END` and `SEEK::RELATIVE` are unavailable, while absolute and current seeking remain supported.
Clients should only enable a proportional scrubber when the duration is greater than zero.

The value is a snapshot of the resolved timing and does not count down during playback.  It can change when a symbol
is instantiated through #ParseSymbol(), when user input records a begin or end instance, when a seek backwards
discards a recorded event instance, and when a new document is parsed.  Future event instances are not predicted.

Reading this field does not start playback, render a frame or alter the #Position.

*********************************************************************************************************************/

static ERR GET_Duration(extSVG *Self, double *Value)
{
   resolve_animations(Self);
   if (std::isfinite(Self->AnimationDuration)) *Value = std::max(0.0, Self->AnimationDuration);
   else *Value = -1;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Flags: Configuration flags that modify SVG processing behaviour.
Lookup: SVF

-FIELD-
Frame: Constrains rendering to a specific frame number for frame-based display systems.

This field enables frame-synchronised rendering by restricting graphics display to specific frame numbers within
frame-based container systems.  When set to a non-zero value, the SVG content will only be rendered when the
container's current frame matches this field's value.

The default value of 0 disables frame-based filtering, allowing the SVG content to be rendered continuously regardless
of the container's frame state.

-FIELD-
FrameCallback: Function callback executed after each animation frame preparation.

This field enables integration of custom logic into the animation processing pipeline by specifying a callback
function that executes after each animation frame is computed.  The callback mechanism provides precise timing for
implementing custom rendering workflows, frame capture systems, or animation synchronisation logic.

The callback function receives a pointer to the SVG object, enabling access to the current scene state and rendering
control.  This is commonly used for rendering the animated SVG content to target bitmaps, implementing video capture,
or synchronising with external animation systems.

<b>Timing behaviour:</b> The callback executes immediately after frame preparation but before automatic scene
redrawing, ensuring that custom logic can modify or capture the scene state at the optimal moment.

<b>Animation dependency:</b> Callbacks are only triggered for SVG documents containing SMIL animation features.
Static documents will not invoke the callback function.

<b>Playback position:</b> Read #Position for the current document time and #Duration for the resolved length of the
animation.  #Position follows the animation clock and can be marginally ahead of the frame being delivered.

<b>Function prototype:</b> `void Function(*SVG)`

*********************************************************************************************************************/

static ERR GET_FrameCallback(extSVG *Self, FUNCTION **Value)
{
   if (Self->FrameCallback.defined()) {
      *Value = &Self->FrameCallback;
      return ERR::Okay;
   }
   else return ERR::FieldNotSet;
}

static ERR SET_FrameCallback(extSVG *Self, FUNCTION *Value)
{
   if (Self->FrameCallback.defined()) Self->FrameCallback.unpin();
   if (Value) {
      Self->FrameCallback = *Value;
      if (Self->FrameCallback.defined()) Self->FrameCallback.pin();
   }
   else Self->FrameCallback.clear();
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
FrameRate: Controls the maximum frame rate for SVG animation playback.

This field establishes the upper limit for animation frame processing, measured in frames per second.  The frame rate
directly impacts animation smoothness and system resource consumption, requiring careful balance between visual
quality and performance efficiency.

<b>Recommended ranges:</b>
<list type="bullet">
<li><b>Standard displays:</b> 60 FPS matches most modern display refresh rates</li>
<li><b>Balanced performance:</b> 30-50 FPS provides smooth animation with moderate resource usage</li>
<li><b>Low-power devices:</b> 20-30 FPS conserves battery while maintaining acceptable quality</li>
</list>

<b>Performance considerations:</b> Higher frame rates increase CPU usage proportionately.  A frame rate of 100 FPS
consumes approximately twice the processing power of 50 FPS, with corresponding impact on power consumption and
thermal characteristics.

<b>Valid range:</b> 20-1000 FPS, though values above 120 FPS rarely provide perceptible improvements on standard
displays.

The frame rate only affects animated SVG documents containing SMIL features.  Static documents are unaffected by
this setting.

*********************************************************************************************************************/

static ERR SET_FrameRate(extSVG *Self, int Value)
{
   if ((Value >= 20) and (Value <= 1000)) {
      Self->FrameRate = Value;
      return ERR::Okay;
   }
   else return ERR::OutOfRange;
}

/*********************************************************************************************************************

-FIELD-
ParamNames: Lists the names of the parameters that the document references.

This field returns sorted, unique names referenced by `param()`, `env()`, valid `xvg:requiredParams` tests and
XVG expressions.  It includes parameters without supplied values.  XVG expressions contribute parameter variables and
literal names passed to parameter helper functions.  The name of an `&lt;xvg:let&gt;` declaration is reported only if
one of its declarations reads that name, as in `xvg:num('margin', 4)`, because #SetKey() cannot change the value of
any other derived name.  Names are reported without
a leading `--`.  An `env()` binding in a custom property is reported when it reaches an element.  The array is
empty before parsing or when the document references no parameters.
-END-

*********************************************************************************************************************/

static ERR GET_ParamNames(extSVG *Self, std::span<std::string> &Value)
{
   Value = std::span<std::string>(Self->ParamNames.data(), Self->ParamNames.size());
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Path: File system path to the source SVG document.

This field specifies the location of the SVG file to be loaded and processed during object initialisation.  The path
supports both absolute and relative file references, with relative paths resolved according to the current working
directory context.

The loading process occurs automatically during initialisation when a valid path is specified.  The referenced file
must contain well-formed SVG content that conforms to W3C SVG standards for successful parsing.

<b>Supported file types:</b> Standard SVG files (*.svg) and compressed SVG files (*.svgz) are both supported, with
automatic decompression handling for compressed formats.

<b>Path resolution:</b> The file system path is resolved through the standard Kotuku file access mechanisms,
supporting virtual file systems, archives, and network-accessible resources where configured.

When both #Path and #Statement are specified, the Path field takes precedence and the Statement content is ignored
during initialisation.

*********************************************************************************************************************/

static ERR SET_Path(extSVG *Self, const std::string_view &Value)
{
   Self->Folder.clear();
   Self->Path = Value;
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Position: The current animation time of the document, measured in seconds.

Position reports the document time of the animation clock.  It is `0` for documents without animations, and for an
animated document until the first playback frame or a successful #Seek() establishes the clock.  The value is never
negative.

The Position advances while playback is active and remains constant while playback is paused through #Deactivate().
Time spent paused is excluded, so #Activate() continues from the paused position.  A successful #Seek() sets the
Position to the selected time, which is not clamped to the #Duration.  Parsing a new document returns the Position to
`0`, while instantiating a symbol with #ParseSymbol() leaves it unchanged.

The value describes the document clock rather than the most recently rendered frame.  During playback it advances
between frames and can be slightly ahead of the scene state observed by #FrameCallback.

Reading this field does not start playback, render a frame or alter the animation state.

*********************************************************************************************************************/

static ERR GET_Position(extSVG *Self, double *Value)
{
   if ((Self->Animations.empty()) or (!Self->AnimEpoch)) *Value = 0;
   else *Value = std::max(0.0, Self->anim_clock() - Self->AnimEpoch);
   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Scene: Reference to the @VectorScene object containing the SVG scene graph.

This read-only field provides direct access to the @VectorScene object that manages the complete SVG scene graph structure.  The scene object serves as the root container for all generated vector elements and provides essential rendering coordination.

The scene reference remains valid throughout the SVG object's lifetime and enables direct manipulation of scene-wide properties including page dimensions, rendering settings, and global definitions.  This field simplifies access to the scene graph for applications requiring programmatic control over the complete document structure.

<b>Scene relationship:</b> When a #Target is specified, the Scene field references the @VectorScene that owns the target object.  For automatically generated scenes, this field references the internally created scene object.

-FIELD-
Statement: String containing complete SVG document markup.

SVG data can be loaded from a string by specifying it here prior to initialisation.  If the #Path field has been
defined, it will take precedent and the Statement is ignored.

For incremental data parsing after initialisation, consider using the #DataFeed() action instead, which supports
progressive document construction from data streams.

-FIELD-
Target: Destination container for the generated SVG scene graph elements.

This field redirects the generated SVG scene graph to an existing container object instead of creating an independent
scene structure.  The target approach enables seamless integration of SVG content into established UI hierarchies and
composite scene graphs.

<b>Default behaviour:</b> When no target is specified, the SVG object creates and manages a dedicated @VectorViewport
to contain the generated content.  This viewport and its children remain under direct SVG object ownership.

<b>Target requirements:</b> The target object must be part of an existing scene graph owned by a @VectorScene object.
While any vector object can serve as a target, @VectorViewport objects are recommended for optimal compatibility and
performance.

<b>Standards compliance:</b> The @VectorScene.Compliance of the target's scene is not modified, because it applies to
all content in that scene.  Set it to `SVG2` before parsing if the document must be rendered to the SVG standard.
For the same reason, if the target is a @VectorScene with an existing viewport, the document reuses that viewport
and its @Vector.ColourSpace is not reset to `SRGB`, so the document composites in the host's colour space.  Attributes
declared on the root `svg` tag, including `color-interpolation`, are still applied to the reused viewport.

<b>Ownership implications:</b> Specifying a target makes the generated scene graph independent of the SVG object
lifecycle.  The SVG object can be terminated without affecting the created vector elements, enabling flexible
resource management patterns.

<b>Resource tracking:</b> When independent operation is not desired, enable the `ENFORCE_TRACKING` flag to maintain
resource tracking relationships between the SVG object and generated definitions, ensuring proper cleanup on object
destruction.

*********************************************************************************************************************/

static ERR SET_Target(extSVG *Self, OBJECTPTR Value)
{
   if (Value->classID() IS CLASSID::VECTORSCENE) {
      Self->Target = Value;
      Self->Scene = (objVectorScene *)Value;
      if (Self->Scene->Viewport) Self->Viewport = Self->Scene->Viewport;
   }
   else {
      auto owner = Value->Owner;
      while ((owner) and (owner->classID() != CLASSID::VECTORSCENE)) {
         owner = owner->Owner;
      }

      if (owner) {
         Self->Scene = (objVectorScene *)owner;
         Self->Target = Value;
      }
      else return ERR::UnsupportedOwner;
   }

   return ERR::Okay;
}

/*********************************************************************************************************************

-FIELD-
Title: The title of the SVG document.

The title of an SVG document is declared with a title element that can embedded anywhere in the document.  In cases
where a title has been specified, it will be possible to read it from this field.

-FIELD-
Viewport: Reference to the primary @VectorViewport containing the SVG document content.

This read-only field provides direct access to the main @VectorViewport object that contains the root-level SVG
content.

-END-

*********************************************************************************************************************/

#include "anim_metrics.cpp"
#include "anim_parsing.cpp"
#include "anim_motion.cpp"
#include "anim_transform.cpp"

#include "gradients.cpp"
#include "parser_css.cpp"
#include "parser.cpp"
#include "parser_filters.cpp"
#include "anim_value.cpp"
#include "anim_generated.cpp"
#include "anim_dispatch.cpp"
#include "anim_style.cpp"
#include "anim_timing.cpp"
#include "anim_input.cpp"

//********************************************************************************************************************

extSVG::~extSVG()
{
   clear_animation_input(this);
   XQuery.reset();

   if (AnimationTimer) {
      UpdateTimer(AnimationTimer, 0);
      if (Scene) UnsubscribeAction(Scene, AC::Free);
   }

   if (FrameCallback.defined()) {
      FrameCallback.unpin();
      FrameCallback.clear();
   }

   if ((Target) and (Target IS Scene) and (Scene->Owner IS this)) FreeResource(Target);

   if (XML) FreeResource(XML);

   if (!Resources.empty()) {
      for (auto id : Resources) FreeResource(id);
   }
}

//********************************************************************************************************************

#include "class_svg_def.c"

static const FieldArray clSVGFields[] = {
   { "Target",    FDF_OBJECT|FDF_RI, nullptr, SET_Target },
   { "Path",      FDF_CPPSTRING|FDF_RW, nullptr, SET_Path },
   { "Src",       FDF_SYNONYM },
   { "Title",     FDF_CPPSTRING|FDF_RW },
   { "Statement", FDF_CPPSTRING|FDF_RW },
   { "Colour",    FDF_CPPSTRING|FDF_RW },
   { "Viewport",  FDF_OBJECT|FDF_R },
   { "Scene",     FDF_OBJECT|FDF_R },
   { "Frame",     FDF_INT|FDF_RW, nullptr, nullptr },
   { "Flags",     FDF_INTFLAGS|FDF_RW, nullptr, nullptr, &clSVGFlags },
   { "FrameRate", FDF_INT|FDF_RW, nullptr, SET_FrameRate },
   // Virtual Fields
   { "FrameCallback", FDF_VIRTUAL|FDF_FUNCTION|FDF_RW|FDF_PURE, GET_FrameCallback, SET_FrameCallback },
   { "ParamNames",    FDF_VIRTUAL|FDF_VECTOR|FDF_CPPSTRING|FDF_R, GET_ParamNames },
   { "Position",      FDF_VIRTUAL|FDF_DOUBLE|FDF_R, GET_Position },
   { "Duration",      FDF_VIRTUAL|FDF_DOUBLE|FDF_R, GET_Duration },
   END_FIELD
};

//********************************************************************************************************************

static ERR init_svg(void)
{
   clSVG = objMetaClass::create::global(
      fl::ClassVersion(VER_SVG),
      fl::Name("SVG"),
      fl::FileExtension("svg"),
      fl::FileDescription("Scalable Vector Graphics (SVG)"),
      fl::Icon("filetypes/vectorgfx"),
      fl::Category(CCF::GUI),
      fl::Actions(clSVGActions),
      fl::Methods(clSVGMethods),
      fl::Fields(clSVGFields),
      fl::Flags(CLF::INHERIT_LOCAL),
      fl::Size(sizeof(extSVG)),
      fl::Path(MOD_PATH));

   return clSVG ? ERR::Okay : ERR::AddClass;
}

---
name: xvg-authoring
description: Author and verify Kōtuku SVG filters using native xvg lighting, linear HDR colour, bloom and tone mapping.
---

# Authoring HDR filters in Kōtuku SVG

Declare `xmlns:xvg="http://www.kotuku.dev/xmlns/svg"` on the SVG root.  Use a native Kōtuku scene
(`VSC_NONE` in Tiri).  Strict SVG 1 and SVG 2 scenes reject HDR filters.  Leave the precision attribute
unset for ordinary SDR content.

## Keep highlights through the filter

Set `xvg:precision="hdr"` on the filter.  Each supporting colour operation works in straight linear RGB with
bounded alpha.  RGB may be negative or exceed one.  A byte-only effect will clip these values and quantise
the result.  Keep such effects before lighting or after tone mapping when highlight detail matters.
Ordinary SVG source graphics still enter the graph as byte images.

Use `xvg:feLighting` for combined lighting.  Its first input supplies height and its optional `in2` supplies
albedo.  A colour height source uses alpha.  Set `matcap="#env"` to read an earlier colour result named
`env`.  A floating-point environment can carry light above one.  Use `xvg:intensity` on a child light to
scale that light.  Keep normal maps in their signed byte format.

This example adds the light above one back to the lit surface as a soft glow.  The visible object supplies
the albedo.  The enlarged filter region leaves space for the blur.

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

Name every shared result and bind inputs explicitly.  Math uses `outputMode="image"` to follow filter
precision.  Use `xvg:outputMode="hdr"` on Math to request linear colour explicitly.  For a scalar field,
`<xvg:feChannel in="lit" channel="luminance"/>` extracts linear Rec. 709 luminance.

## Choose a display curve

Exposure is measured in stops.  A value of 1 doubles the light and -1 halves it.  Use `xvg:feGrade` for
exposure before further processing, or the exposure attribute on `xvg:feToneMap` before its curve.
Using both adds the two exposures when no other adjustment intervenes.

| Operator | Behaviour |
| --- | --- |
| `clamp` | Clips to the display range.  Useful for checking the exposure scale. |
| `reinhard` | Preserves RGB ratios.  The default white point is 4.  Use `whitePoint="0"` for classic Reinhard. |
| `aces` | Uses the Narkowicz filmic fit. |
| `agx` | Compresses highlights in logarithmic exposure space. |
| `pbrNeutral` | Default.  Preserves linear response through 0.8 and desaturates bright highlights. |

Tone mapping preserves straight alpha.  The default output is sRGB bytes.  `outputMode="hdr"` retains
the mapped values in linear floats between zero and one.  For raw radiance, evaluate the graph before
tone mapping.  An untoned HDR result drawn to the scene is clipped and encoded for byte composition.

## Check the result

- Use `VectorFilter.Evaluate` with four floats per pixel to check the range.  In Tiri, sample red at
  `4 * (y * width + x)` and alpha three positions later.  Compare bloom energy by summing colour times alpha.
- For standalone `EffectXML` fragments, restore the filter's precision and the namespace on the wrapper.
  Verify a full SVG save and reload when the filter itself is part of the test.
- Compare the sheets in `src/filter/tests/svgs/hdr_tonemap.svg` and `hdr_bloom_lighting.svg`.  The
  calibration graphs in `src/svg/tests/test_filter_lighting_xml.tiri` isolate direct and reflected light.

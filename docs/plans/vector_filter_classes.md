# Vector filter classes

## 15. HalftoneFX

Screens an image as tone-driven dots on square, hexagonal, triangular or radial lattices. It can render fixed ink
or sampled colour and can output scalar coverage for lighting. The SVG primitive is `xvg:feHalftone`.

[Implementation plan](halftonefx.md) · [API reference](../xml/modules/classes/halftonefx.xml) ·
[SVG showcase](../../src/svg/tests/filters/halftone.svg) · [Tiri example](../../examples/halftone.tiri)

## Implementation boundaries and completion criteria

Use upstream tone effects when the same adjustment should apply to the whole colour input. HalftoneFX keeps
range and gamma controls for screening tone so that those adjustments can leave sampled dot colours intact.

The HalftoneFX plan covers rendering and clip invariance, parameter and tone map inputs, and SVG export and
reload. The showcase exercises both image output and scalar coverage. The plan also records optional
interleaved inks and a fallback for very fine screens.

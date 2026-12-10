# Vector Filter Forge roadmap

## Track 3 · Composite blending

**Implementation complete on 10 December 2026.** CompositeFX supports the 19 Blend5 modes, additional separable and non-separable blends, and the complete Porter–Duff operator set. The float engine works in sRGB and linear RGB and supports amount masks, silhouette-preserving alpha policies and translucent cross-fades. ScatterFX uses the same colour blend kernels.

SVG2 imports and exports the standard modes and supports discrete mode animation. Kōtuku SVG extensions cover the additional operators and controls. Native and Flute coverage checks the equations, filter execution and SVG round-trips. The Blend5 checks use representative input graphs for modes 8, 14, 17 and 18. The original Filter Forge corpus is required to validate complete translated textures.

See the [FFXML translation guide](../wiki/FFXML-Translation.md) for mode mapping and a cross-fade example.

Track 5 covers HDR surface blending for BlendHDR. Track 6 covers HSY channel operations and map-driven colour grading.

// Private header for the Filters module.  The module implements VectorFilter, FilterEffect and the effect classes on
// top of the Vector module's private structures (../vector/vector.h, supplied as the precompiled header).

#pragma once

extern OBJECTPTR clVectorFilter, clFilterEffect, clImageFX, clSourceFX, clBlurFX, clColourFX, clCompositeFX;
extern OBJECTPTR clConvolveFX, clFloodFX, clMergeFX, clMorphologyFX, clOffsetFX, clTileFX, clTurbulenceFX;
extern OBJECTPTR clRemapFX, clLightingFX, clDisplacementFX, clWaveFunctionFX, clCellularFX, clPavingFX;
extern OBJECTPTR clGradientMapFX, clMathFX;

extern ERR init_blurfx(void);
extern ERR init_cellularfx(void);
extern ERR init_colourfx(void);
extern ERR init_compositefx(void);
extern ERR init_convolvefx(void);
extern ERR init_displacementfx(void);
extern ERR init_filter(void);
extern ERR init_filtereffect(void);
extern ERR init_floodfx(void);
extern ERR init_gradientmapfx(void);
extern ERR init_imagefx(void);
extern ERR init_lightingfx(void);
extern ERR init_mathfx(void);
extern ERR init_mergefx(void);
extern ERR init_morphfx(void);
extern ERR init_offsetfx(void);
extern ERR init_pavingfx(void);
extern ERR init_remapfx(void);
extern ERR init_sourcefx(void);
extern ERR init_tilefx(void);
extern ERR init_turbulencefx(void);
extern ERR init_wavefunctionfx(void);

#ifdef UNIT_TESTS
extern void vector_filter_unit_tests(std::string_view, int &, int &);
#endif

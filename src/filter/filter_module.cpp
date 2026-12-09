/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

-MODULE-
Filter: Filter effects for vector graphics.

The Filter module provides the @VectorFilter class and the effect classes that build its pipelines, such as
@BlurFX, @CompositeFX and @LightingFX.  It exports no functions.  Filters are used by setting the Filter field of a
@Vector to the name of a @VectorFilter that is registered with the @VectorScene.

-END-

*********************************************************************************************************************/

#include "idl.h"

JUMPTABLE_CORE
JUMPTABLE_DISPLAY
JUMPTABLE_VECTOR

OBJECTPTR clVectorFilter = nullptr, clFilterEffect = nullptr, clImageFX = nullptr, clSourceFX = nullptr;
OBJECTPTR clBlurFX = nullptr, clColourFX = nullptr, clCompositeFX = nullptr, clConvolveFX = nullptr;
OBJECTPTR clFloodFX = nullptr, clMergeFX = nullptr, clMorphologyFX = nullptr, clOffsetFX = nullptr;
OBJECTPTR clTileFX = nullptr, clTurbulenceFX = nullptr, clRemapFX = nullptr, clLightingFX = nullptr;
OBJECTPTR clGaborFX = nullptr, clCellStructureFX = nullptr, clContourFX = nullptr;
OBJECTPTR clDisplacementFX = nullptr, clCellularFX = nullptr, clPavingFX = nullptr;
OBJECTPTR clGradientMapFX = nullptr, clMathFX = nullptr, clLookupFX = nullptr, clScatterFX = nullptr;
OBJECTPTR clFlowFX = nullptr, clWeaveFX = nullptr;
OBJECTPTR clRefractionFX = nullptr, clEdgeFX = nullptr, clPercentileFX = nullptr, clChannelFX = nullptr;
OBJECTPTR clSymmetryFX = nullptr, clMotionBlurFX = nullptr, clRadialBlurFX = nullptr;
OBJECTPTR clHalftoneFX = nullptr, clFilterCurve = nullptr;
static OBJECTPTR glCustomFX = nullptr;

ERR init_customfx(OBJECTPTR &);

static OBJECTPTR modDisplay = nullptr;
static OBJECTPTR glModVector = nullptr;

//********************************************************************************************************************

static ERR MODInit(OBJECTPTR argModule, struct CoreBase *argCoreBase)
{
   CoreBase = argCoreBase;

   if (objModule::load("display", &modDisplay, &DisplayBase) != ERR::Okay) return ERR::InitModule;
   if (objModule::load("vector", &glModVector, &VectorBase) != ERR::Okay) return ERR::InitModule;

   ERR error;
   if ((error = init_filter()) != ERR::Okay) return error;
   if ((error = init_filtereffect()) != ERR::Okay) return error; // Base class of the effects
   if ((error = init_filtercurve()) != ERR::Okay) return error;
   if ((error = init_imagefx()) != ERR::Okay) return error;
   if ((error = init_sourcefx()) != ERR::Okay) return error;
   if ((error = init_blurfx()) != ERR::Okay) return error;
   if ((error = init_colourfx()) != ERR::Okay) return error;
   if ((error = init_compositefx()) != ERR::Okay) return error;
   if ((error = init_convolvefx()) != ERR::Okay) return error;
   if ((error = init_customfx(glCustomFX)) != ERR::Okay) return error;
   if ((error = init_floodfx()) != ERR::Okay) return error;
   if ((error = init_mergefx()) != ERR::Okay) return error;
   if ((error = init_morphfx()) != ERR::Okay) return error;
   if ((error = init_offsetfx()) != ERR::Okay) return error;
   if ((error = init_tilefx()) != ERR::Okay) return error;
   if ((error = init_turbulencefx()) != ERR::Okay) return error;
   if ((error = init_remapfx()) != ERR::Okay) return error;
   if ((error = init_lightingfx()) != ERR::Okay) return error;
   if ((error = init_displacementfx()) != ERR::Okay) return error;
   if ((error = init_gaborfx()) != ERR::Okay) return error;
   if ((error = init_cellularfx()) != ERR::Okay) return error;
   if ((error = init_cellstructurefx()) != ERR::Okay) return error;
   if ((error = init_contourfx()) != ERR::Okay) return error;
   if ((error = init_channelfx()) != ERR::Okay) return error;
   if ((error = init_pavingfx()) != ERR::Okay) return error;
   if ((error = init_percentilefx()) != ERR::Okay) return error;
   if ((error = init_motionblurfx()) != ERR::Okay) return error;
   if ((error = init_radialblurfx()) != ERR::Okay) return error;
   if ((error = init_gradientmapfx()) != ERR::Okay) return error;
   if ((error = init_halftonefx()) != ERR::Okay) return error;
   if ((error = init_mathfx()) != ERR::Okay) return error;
   if ((error = init_lookupfx()) != ERR::Okay) return error;
   if ((error = init_refractionfx()) != ERR::Okay) return error;
   if ((error = init_scatterfx()) != ERR::Okay) return error;
   if ((error = init_flowfx()) != ERR::Okay) return error;
   if ((error = init_weavefx()) != ERR::Okay) return error;
   if ((error = init_edgefx()) != ERR::Okay) return error;
   if ((error = init_symmetryfx()) != ERR::Okay) return error;
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR MODExpunge(void)
{
   shutdown_filter_thread_pool();

   // Sub-classes

   if (clImageFX)          { FreeResource(clImageFX);          clImageFX = nullptr; }
   if (clSourceFX)         { FreeResource(clSourceFX);         clSourceFX = nullptr; }
   if (clBlurFX)           { FreeResource(clBlurFX);           clBlurFX = nullptr; }
   if (clColourFX)         { FreeResource(clColourFX);         clColourFX = nullptr; }
   if (clCompositeFX)      { FreeResource(clCompositeFX);      clCompositeFX = nullptr; }
   if (clConvolveFX)       { FreeResource(clConvolveFX);       clConvolveFX = nullptr; }
   if (glCustomFX)         { FreeResource(glCustomFX);         glCustomFX = nullptr; }
   if (clFloodFX)          { FreeResource(clFloodFX);          clFloodFX = nullptr; }
   if (clMergeFX)          { FreeResource(clMergeFX);          clMergeFX = nullptr; }
   if (clMorphologyFX)     { FreeResource(clMorphologyFX);     clMorphologyFX = nullptr; }
   if (clOffsetFX)         { FreeResource(clOffsetFX);         clOffsetFX = nullptr; }
   if (clTileFX)           { FreeResource(clTileFX);           clTileFX = nullptr; }
   if (clTurbulenceFX)     { FreeResource(clTurbulenceFX);     clTurbulenceFX = nullptr; }
   if (clRemapFX)          { FreeResource(clRemapFX);          clRemapFX = nullptr; }
   if (clLightingFX)       { FreeResource(clLightingFX);       clLightingFX = nullptr; }
   if (clDisplacementFX)   { FreeResource(clDisplacementFX);   clDisplacementFX = nullptr; }
   if (clGaborFX)          { FreeResource(clGaborFX);          clGaborFX = nullptr; }
   if (clCellularFX)       { FreeResource(clCellularFX);       clCellularFX = nullptr; }
   if (clCellStructureFX)  { FreeResource(clCellStructureFX);  clCellStructureFX = nullptr; }
   if (clContourFX)        { FreeResource(clContourFX);        clContourFX = nullptr; }
   if (clChannelFX)        { FreeResource(clChannelFX);        clChannelFX = nullptr; }
   if (clPavingFX)         { FreeResource(clPavingFX);         clPavingFX = nullptr; }
   if (clPercentileFX)     { FreeResource(clPercentileFX);     clPercentileFX = nullptr; }
   if (clMotionBlurFX)     { FreeResource(clMotionBlurFX);     clMotionBlurFX = nullptr; }
   if (clRadialBlurFX)     { FreeResource(clRadialBlurFX);     clRadialBlurFX = nullptr; }
   if (clGradientMapFX)    { FreeResource(clGradientMapFX);    clGradientMapFX = nullptr; }
   if (clHalftoneFX)       { FreeResource(clHalftoneFX);       clHalftoneFX = nullptr; }
   if (clMathFX)           { FreeResource(clMathFX);           clMathFX = nullptr; }
   if (clLookupFX)         { FreeResource(clLookupFX);         clLookupFX = nullptr; }
   if (clRefractionFX)     { FreeResource(clRefractionFX);     clRefractionFX = nullptr; }
   if (clScatterFX)        { FreeResource(clScatterFX);        clScatterFX = nullptr; }
   if (clFlowFX)           { FreeResource(clFlowFX);           clFlowFX = nullptr; }
   if (clWeaveFX)          { FreeResource(clWeaveFX);          clWeaveFX = nullptr; }
   if (clEdgeFX)           { FreeResource(clEdgeFX);           clEdgeFX = nullptr; }
   if (clSymmetryFX)       { FreeResource(clSymmetryFX);       clSymmetryFX = nullptr; }
   if (clVectorFilter)     { FreeResource(clVectorFilter);     clVectorFilter = nullptr; }

   // Base-classes

   if (clFilterEffect)     { FreeResource(clFilterEffect);     clFilterEffect = nullptr; }
   if (clFilterCurve)      { FreeResource(clFilterCurve);      clFilterCurve = nullptr; }

   if (glModVector) { FreeResource(glModVector); glModVector = nullptr; }
   if (modDisplay)  { FreeResource(modDisplay); modDisplay = nullptr; }
   return ERR::Okay;
}

//********************************************************************************************************************

static void MODTest(std::string_view Options, int *Passed, int *Total)
{
#ifdef UNIT_TESTS
   filter_unit_tests(Options, *Passed, *Total);
#endif
}

//********************************************************************************************************************

static ModHeader::STRUCTS glStructures = {
   { "MergeSource", { sizeof(MergeSource), alignof(MergeSource) } },
   { "ScatterParticle", { sizeof(ScatterParticle), alignof(ScatterParticle) } }
};

KOTUKU_MOD(MODInit, nullptr, nullptr, MODExpunge, MODTest, MOD_IDL, &glStructures)
extern "C" struct ModHeader * register_filter_module() { return &ModHeader; }

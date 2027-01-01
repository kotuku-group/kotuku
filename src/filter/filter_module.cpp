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

ERR init_blurfx(OBJECTPTR &);
ERR init_cellstructurefx(OBJECTPTR &);
ERR init_cellularfx(OBJECTPTR &);
ERR init_channelfx(OBJECTPTR &);
ERR init_gradefx(OBJECTPTR &);
ERR init_tonemapfx(OBJECTPTR &);
ERR init_colourfx(OBJECTPTR &);
ERR init_compositefx(OBJECTPTR &);
ERR init_contourfx(OBJECTPTR &);
ERR init_diffusionfx(OBJECTPTR &);
ERR init_convolvefx(OBJECTPTR &);
ERR init_customfx(OBJECTPTR &);
ERR init_displacementfx(OBJECTPTR &);
ERR init_edgefx(OBJECTPTR &);
ERR init_feedbackfx(OBJECTPTR &);
ERR init_filter(OBJECTPTR &);
ERR init_filtercurve(OBJECTPTR &);
ERR init_filtereffect(OBJECTPTR &);
ERR init_floodfx(OBJECTPTR &);
ERR init_flowfx(OBJECTPTR &);
ERR init_gaborfx(OBJECTPTR &);
ERR init_gradientmapfx(OBJECTPTR &);
ERR init_halftonefx(OBJECTPTR &);
ERR init_imagefx(OBJECTPTR &);
ERR init_isolinefx(OBJECTPTR &);
ERR init_lightingfx(OBJECTPTR &);
ERR init_lookupfx(OBJECTPTR &);
ERR init_mathfx(OBJECTPTR &);
ERR init_mergefx(OBJECTPTR &);
ERR init_morphfx(OBJECTPTR &);
ERR init_motionblurfx(OBJECTPTR &);
ERR init_slopeblurfx(OBJECTPTR &);
ERR init_transformfx(OBJECTPTR &);
ERR init_pavingfx(OBJECTPTR &);
ERR init_percentilefx(OBJECTPTR &);
ERR init_radialblurfx(OBJECTPTR &);
ERR init_refractionfx(OBJECTPTR &);
ERR init_remapfx(OBJECTPTR &);
ERR init_scatterfx(OBJECTPTR &);
ERR init_sourcefx(OBJECTPTR &);
ERR init_symmetryfx(OBJECTPTR &);
ERR init_tilefx(OBJECTPTR &);
ERR init_turbulencefx(OBJECTPTR &);
ERR init_weavefx(OBJECTPTR &);

static OBJECTPTR glFilterClass = nullptr;
static OBJECTPTR glEffectClass = nullptr;
static OBJECTPTR glCurveClass = nullptr;

static struct filter_class_registration {
   ERR (*Init)(OBJECTPTR &);
   OBJECTPTR Class = nullptr;
} glEffectClasses[] = {
   { init_imagefx },
   { init_sourcefx },
   { init_blurfx },
   { init_colourfx },
   { init_compositefx },
   { init_convolvefx },
   { init_customfx },
   { init_floodfx },
   { init_mergefx },
   { init_morphfx },
   { init_transformfx },
   { init_tilefx },
   { init_turbulencefx },
   { init_remapfx },
   { init_lightingfx },
   { init_displacementfx },
   { init_gaborfx },
   { init_cellularfx },
   { init_cellstructurefx },
   { init_contourfx },
   { init_diffusionfx },
   { init_channelfx },
   { init_gradefx },
   { init_tonemapfx },
   { init_pavingfx },
   { init_percentilefx },
   { init_motionblurfx },
   { init_slopeblurfx },
   { init_radialblurfx },
   { init_gradientmapfx },
   { init_halftonefx },
   { init_mathfx },
   { init_lookupfx },
   { init_refractionfx },
   { init_scatterfx },
   { init_flowfx },
   { init_weavefx },
   { init_edgefx },
   { init_symmetryfx },
   { init_feedbackfx },
   { init_isolinefx }
};

static OBJECTPTR modDisplay = nullptr;
static OBJECTPTR glModVector = nullptr;

//********************************************************************************************************************

static ERR MODInit(OBJECTPTR argModule, struct CoreBase *argCoreBase)
{
   CoreBase = argCoreBase;

   if (objModule::load("display", &modDisplay, &DisplayBase) != ERR::Okay) return ERR::InitModule;
   if (objModule::load("vector", &glModVector, &VectorBase) != ERR::Okay) return ERR::InitModule;

   if (auto error = init_filter(glFilterClass); error != ERR::Okay) return error;
   if (auto error = init_filtereffect(glEffectClass); error != ERR::Okay) return error;
   if (auto error = init_filtercurve(glCurveClass); error != ERR::Okay) return error;
   for (auto &entry : glEffectClasses) {
      if (auto error = entry.Init(entry.Class); error != ERR::Okay) return error;
   }
   return ERR::Okay;
}

//********************************************************************************************************************

static ERR MODExpunge(void)
{
   shutdown_filter_thread_pool();

   for (auto &entry : glEffectClasses) {
      if (entry.Class) FreeResource(std::exchange(entry.Class, nullptr));
   }

   if (glFilterClass) FreeResource(std::exchange(glFilterClass, nullptr));
   if (glEffectClass) FreeResource(std::exchange(glEffectClass, nullptr));
   if (glCurveClass) FreeResource(std::exchange(glCurveClass, nullptr));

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

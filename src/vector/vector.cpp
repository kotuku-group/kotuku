/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

This code utilises the work of the FreeType Project under the FreeType License.  For more information please refer to
the FreeType home page at www.freetype.org.

*********************************************************************************************************************/

//#include "vector.h"
//#include "font.h"
#include "idl.h"
#include "text_coverage_cache.h"
#include <kotuku/modules/compression.h>

JUMPTABLE_DISPLAY
JUMPTABLE_CORE
JUMPTABLE_FONT

OBJECTPTR clVectorScene = nullptr, clVectorViewport = nullptr, clVectorGroup = nullptr, clVectorColour = nullptr;
OBJECTPTR clVectorEllipse = nullptr, clVectorRectangle = nullptr, clVectorPath = nullptr, clVectorWave = nullptr;
OBJECTPTR clVectorPolygon = nullptr, clVectorText = nullptr, clVectorClip = nullptr;
OBJECTPTR clGradient = nullptr, clGradientLinear = nullptr, clGradientRadial = nullptr, clGradientConic = nullptr;
OBJECTPTR clGradientDiamond = nullptr, clGradientContour = nullptr, clGradientGouraud = nullptr, clGradientMesh = nullptr;
OBJECTPTR clGradientDiffusion = nullptr, clGradientDistal = nullptr;
OBJECTPTR clVectorImage = nullptr, clVectorPattern = nullptr, clVector = nullptr;
OBJECTPTR clVectorSpiral = nullptr, clVectorShape = nullptr, clVectorTransition = nullptr;
OBJECTPTR clVectorLighting = nullptr;

static OBJECTPTR modDisplay = nullptr;
static OBJECTPTR modFont = nullptr;
static objCompression *glPatternArchive = nullptr;
static objCompression *glEffectArchive = nullptr;
OBJECTPTR glVectorModule = nullptr;
FT_Library glFTLibrary = nullptr;

std::recursive_mutex glVectorFocusLock;
std::vector<extVector *> glVectorFocusList; // The first reference is the most foreground object with the focus

std::recursive_mutex glFontMutex;
text_coverage_cache glTextCoverageCache;
ankerl::unordered_dense::map<uint32_t, std::unique_ptr<bmp_font>> glBitmapFonts;
ankerl::unordered_dense::map<uint32_t, std::unique_ptr<freetype_font>> glFreetypeFonts;
ankerl::unordered_dense::map<uint32_t, HINT> glHintOverrides;

void shutdown_gouraud_pool();

static ERR init_clip(void);
static ERR init_ellipse(void);
static ERR init_group(void);
static ERR init_path(void);
static ERR init_polygon(void);
static ERR init_rectangle(void);
static ERR init_spiral(void);
static ERR init_supershape(void);
static ERR init_text(void);
static ERR init_vector(void);
static ERR init_viewport(void);
static ERR init_wave(void);

#include "utility.cpp"

//********************************************************************************************************************
// Mount a bundled asset collection, e.g. "patterns", from a ZIP archive of the same name.  The archive is sourced from
// the Source volume if the client has defined it, otherwise from styles:.  Caller-owned mappings are preserved, even
// when their destination is currently unavailable.  Collections are optional, so failure is limited to a warning.
//
// Returns the archive if it was mounted, in which case it must be released with unmount_collection().

static objCompression * mount_collection(const std::string &Name, const std::string &Source)
{
   kt::Log log(__FUNCTION__);

   std::string path;
   if (ResolvePath(Name + ":", RSF::NO_FILE_CHECK, &path) IS ERR::Okay) return nullptr;

   if (ResolvePath(Source + ":", RSF::NO_FILE_CHECK, &path) != ERR::Okay) path = "styles:";

   if ((not path.ends_with('/')) and (not path.ends_with('\\')) and (not path.ends_with(':'))) path += '/';
   path += Name + ".zip";

   auto archive = objCompression::create::local(fl::Path(path), fl::ArchiveName(Name), fl::Flags(CMF::READ_ONLY));
   if (not archive) {
      log.warning("Optional %s: collection could not be opened: %s", Name.c_str(), path.c_str());
      return nullptr;
   }

   auto error = SetVolume(Name, "archive:" + Name + "/", "misc/picture", "", "", VOLUME::HIDDEN);
   if (error != ERR::Okay) {
      log.warning("Optional %s: collection is unavailable: %s", Name.c_str(), GetErrorMsg(error));
      FreeResource(archive);
      return nullptr;
   }

   return archive;
}

//********************************************************************************************************************
// Reverses mount_collection().  The volume is retained if the client has since redirected it.

static void unmount_collection(const std::string &Name, objCompression *&Archive)
{
   if (not Archive) return;

   std::string path;
   if ((ResolvePath(Name + ":", RSF::NO_FILE_CHECK, &path) IS ERR::Okay) and (path IS "archive:" + Name + "/")) {
      DeleteVolume(Name);
   }

   FreeResource(Archive);
   Archive = nullptr;
}

//********************************************************************************************************************

static ERR MODInit(OBJECTPTR argModule, struct CoreBase *argCoreBase)
{
   kt::Log log;

   CoreBase = argCoreBase;

   glVectorModule = (OBJECTPTR)((objModule *)argModule)->Root;

   if (FT_Init_FreeType(&glFTLibrary)) {
      log.warning("Failed to initialise the FreeType font library.");
      return ERR::LoadModule;
   }

   if (objModule::load("display", &modDisplay, &DisplayBase) != ERR::Okay) return ERR::InitModule;
   if (objModule::load("font", &modFont, &FontBase) != ERR::Okay) return ERR::InitModule;

   ERR error;
   if ((error = init_vectorscene()) != ERR::Okay) return error; // Base class
   if ((error = init_vector()) != ERR::Okay) return error;
   if ((error = init_colour()) != ERR::Okay) return error;
   if ((error = init_clip()) != ERR::Okay) return error;
   if ((error = init_gradient()) != ERR::Okay) return error;
   if ((error = init_group()) != ERR::Okay) return error;
   if ((error = init_image()) != ERR::Okay) return error;
   if ((error = init_lighting()) != ERR::Okay) return error;
   // Shapes
   if ((error = init_path()) != ERR::Okay) return error;
   if ((error = init_ellipse()) != ERR::Okay) return error;
   if ((error = init_spiral()) != ERR::Okay) return error;
   if ((error = init_supershape()) != ERR::Okay) return error;
   if ((error = init_pattern()) != ERR::Okay) return error;
   if ((error = init_polygon()) != ERR::Okay) return error;
   if ((error = init_text()) != ERR::Okay) return error;
   if ((error = init_rectangle()) != ERR::Okay) return error;
   if ((error = init_transition()) != ERR::Okay) return error;
   if ((error = init_viewport()) != ERR::Okay) return error;
   if ((error = init_wave()) != ERR::Okay) return error;

   // Mount the bundled collections.  Patterns are used by url(#pattern:Name) paint references.

   glPatternArchive = mount_collection("patterns", "patternsource");
   glEffectArchive  = mount_collection("effects", "effectsource");

   return error;
}

static ERR MODExpunge(void)
{
   shutdown_gouraud_pool();

   {
      const std::lock_guard lock(glFontMutex);
      glTextCoverageCache.clear();
      glBitmapFonts.clear();
      glFreetypeFonts.clear();
      glHintOverrides.clear();
   }

   unmount_collection("effects", glEffectArchive);
   unmount_collection("patterns", glPatternArchive);

   if (glFTLibrary) { FT_Done_FreeType(glFTLibrary); glFTLibrary = nullptr; }

   if (modDisplay) { FreeResource(modDisplay); modDisplay = nullptr; }
   if (modFont)    { FreeResource(modFont); modFont = nullptr; }

   // Sub-classes

   if (clVectorShape)      { FreeResource(clVectorShape);      clVectorShape = nullptr; }
   if (clVectorSpiral)     { FreeResource(clVectorSpiral);     clVectorSpiral = nullptr; }
   if (clVectorScene)      { FreeResource(clVectorScene);      clVectorScene = nullptr; }
   if (clVectorClip)       { FreeResource(clVectorClip);       clVectorClip = nullptr; }
   if (clVectorColour)     { FreeResource(clVectorColour);     clVectorColour = nullptr; }
   if (clVectorRectangle)  { FreeResource(clVectorRectangle);  clVectorRectangle = nullptr; }
   if (clVectorEllipse)    { FreeResource(clVectorEllipse);    clVectorEllipse = nullptr; }
   if (clVectorPath)       { FreeResource(clVectorPath);       clVectorPath = nullptr; }
   if (clVectorPolygon)    { FreeResource(clVectorPolygon);    clVectorPolygon = nullptr; }
   if (clVectorText)       { FreeResource(clVectorText);       clVectorText = nullptr; }
   if (clGradientDistal)   { FreeResource(clGradientDistal);   clGradientDistal = nullptr; }
   if (clGradientMesh)     { FreeResource(clGradientMesh);     clGradientMesh = nullptr; }
   if (clGradientDiffusion) { FreeResource(clGradientDiffusion); clGradientDiffusion = nullptr; }
   if (clGradientGouraud)  { FreeResource(clGradientGouraud);  clGradientGouraud = nullptr; }
   if (clGradientContour)  { FreeResource(clGradientContour);  clGradientContour = nullptr; }
   if (clGradientDiamond)  { FreeResource(clGradientDiamond);  clGradientDiamond = nullptr; }
   if (clGradientConic)    { FreeResource(clGradientConic);    clGradientConic = nullptr; }
   if (clGradientRadial)   { FreeResource(clGradientRadial);   clGradientRadial = nullptr; }
   if (clGradientLinear)   { FreeResource(clGradientLinear);   clGradientLinear = nullptr; }
   if (clGradient)         { FreeResource(clGradient);         clGradient = nullptr; }
   if (clVectorGroup)      { FreeResource(clVectorGroup);      clVectorGroup = nullptr; }
   if (clVectorViewport)   { FreeResource(clVectorViewport);   clVectorViewport = nullptr; }
   if (clVectorPattern)    { FreeResource(clVectorPattern);    clVectorPattern = nullptr; }
   if (clVectorImage)      { FreeResource(clVectorImage);      clVectorImage = nullptr; }
   if (clVectorWave)       { FreeResource(clVectorWave);       clVectorWave = nullptr; }
   if (clVectorTransition) { FreeResource(clVectorTransition); clVectorTransition = nullptr; }
   if (clVectorLighting)   { FreeResource(clVectorLighting);   clVectorLighting = nullptr; }

   // Base-classes

   if (clVector)           { FreeResource(clVector);           clVector = nullptr; }

   return ERR::Okay;
}

//********************************************************************************************************************

#include "paths.cpp"

#include "vectors/vector.cpp"
#include "vectors/viewport.cpp"
#include "vectors/clip.cpp"
#include "vectors/path.cpp"
#include "vectors/text.cpp"
#include "vectors/group.cpp"
#include "vectors/ellipse.cpp"
#include "vectors/polygon.cpp"
#include "vectors/rectangle.cpp"
#include "vectors/spiral.cpp"
#include "vectors/supershape.cpp"
#include "vectors/wave.cpp"

//********************************************************************************************************************

extern ERR MODOpen(OBJECTPTR Module);

static ModHeader::STRUCTS glStructures = {
   { "GradientStop", { sizeof(GradientStop), alignof(GradientStop) } },
   { "PathCommand",  { sizeof(PathCommand),  alignof(PathCommand)  } },
   { "Transition",   { sizeof(Transition),   alignof(Transition)   } },
   { "VectorMatrix", { sizeof(VectorMatrix), alignof(VectorMatrix) } },
   { "VectorPoint",  { sizeof(VectorPoint),  alignof(VectorPoint)  } }
};

#ifdef UNIT_TESTS
#include "tests/unit_geometry.cpp"
#endif

static void MODTest(std::string_view Options, int *Passed, int *Total)
{
#ifdef UNIT_TESTS
   extern void diffusion_output_unit_tests(int &, int &);
   extern void diffusion_span_unit_tests(int &, int &);
   extern void vector_input_unit_tests(std::string_view, int &, int &);
   if (Options IS "path-sequence") path_sequence_unit_tests(*Passed, *Total);
   else if (Options IS "polygon-endpoints") polygon_endpoint_unit_tests(*Passed, *Total);
   else if (Options IS "gradient-fields") gradient_field_unit_tests(*Passed, *Total);
   else if (Options IS "diffusion-output") diffusion_output_unit_tests(*Passed, *Total);
   else if (Options IS "diffusion-span") diffusion_span_unit_tests(*Passed, *Total);
   else vector_input_unit_tests(Options, *Passed, *Total);
#endif
}

KOTUKU_MOD(MODInit, nullptr, MODOpen, MODExpunge, MODTest, MOD_IDL, &glStructures)
extern "C" struct ModHeader * register_vector_module() { return &ModHeader; }

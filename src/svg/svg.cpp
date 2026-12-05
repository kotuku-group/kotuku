/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

**********************************************************************************************************************

Relevant SVG reference manuals:

https://www.w3.org/TR/SVGColor12/
https://www.w3.org/TR/SVG11/
https://www.w3.org/Graphics/SVG/Test/Overview.html

*********************************************************************************************************************/

//#define DEBUG
#define PRV_SVG
#include "svg.h"

#include <format>
#include <sstream>
#include <map>
#include <cfloat>
#include <cmath>
#include <charconv>
#include <kotuku/modules/compression.h>
#include <kotuku/modules/filesystem.h>
#include <kotuku/modules/processes.h>
#include <kotuku/modules/script.h>
#include <kotuku/modules/module.h>
#include <kotuku/font_traits.hpp>
#include "svg_def.c"
#include <katana.h>
#include "../link/base64.h"
#include "../link/filter_resource.h"
#include "../xml/uri_utils.h"

using namespace kt;

JUMPTABLE_CORE
JUMPTABLE_DISPLAY
JUMPTABLE_VECTOR

static OBJECTPTR clSVG = nullptr, clRSVG = nullptr, modDisplay = nullptr, modVector = nullptr, modImage = nullptr;

//********************************************************************************************************************

extSVG::extSVG(objMetaClass *ClassPtr, OBJECTID ObjectID) : objSVG(ClassPtr, ObjectID)
{
   #ifdef __ANDROID__
      FrameRate = 30; // Choose a lower frame rate for Android devices, so as to minimise power consumption.
   #else
      FrameRate = 60;
   #endif
   Colour = "rgb(0,0,0)"; // Default colour, used for 'currentColor' references
}

double extSVG::anim_clock() const
{
   const double now = PauseStart ? PauseStart : double(PreciseTime()) / 1000000.0;
   return now - PausedTime;
}

svgState::svgState(extSVG *SVG) :
   m_colour(SVG->Colour), m_fill("rgb(0,0,0)"), m_font_size("12pt"), m_font_family("Noto Sans"),
   m_font_size_px(16), m_stroke_width(0), m_fill_opacity(-1), m_stop_opacity(-1), m_font_weight(0),
   m_path_quality(RQ::AUTO), m_line_join(VLJ::NIL), m_line_cap(VLC::NIL), m_inner_join(VIJ::NIL),
   Self(SVG), Scene(SVG->Scene)
{
}

//********************************************************************************************************************

static ERR  animation_timer(extSVG *, int64_t, int64_t);
static void prepare_value_animations(extSVG *);
static void resolve_animations(extSVG *);
static void reset_animation_matrices(extSVG *);
static void render_frame(extSVG *, double);
static double read_unit(std::string_view &);

static ERR  init_svg(void);
static ERR  init_rsvg(void);

static void prepare_styles(extSVG *, objXML::TAGS &);
static bool split_svg_query(std::string_view, std::string_view &, std::string_view &) noexcept;

static ERR  save_svg_scan(extSVG *, objXML *, objVector *, int);
static ERR  save_svg_defs(extSVG *, objXML *, objVectorScene *, int, int * = nullptr);
static ERR  embed_collection_paints(extSVG *, objXML *, int);
static ERR  save_svg_scan_std(extSVG *, objXML *, objVector *, int);
static ERR  save_svg_transform(VectorMatrix *, std::stringstream &);
static ERR  save_svg_scan_def(extSVG *, objXML *, objVector *, int, std::string_view);

//********************************************************************************************************************

static std::string_view svg_local_name(const XTag &Tag) noexcept
{
   std::string_view name(Tag.name());

   if (auto colon = name.find(':'); colon != std::string_view::npos) return name.substr(colon + 1);
   else return name;
}

//********************************************************************************************************************

static uint32_t svg_tag_hash(const XTag &Tag) noexcept
{
   if ((Tag.NamespaceID) and (Tag.NamespaceID != glSVGNamespace) and (Tag.NamespaceID != glKotukuNamespace) and
       (Tag.NamespaceID != glKotukuSVGNamespace)) return 0;

   if ((Tag.NamespaceID IS glKotukuNamespace) or (Tag.NamespaceID IS glKotukuSVGNamespace)) {
      switch (strhash(svg_local_name(Tag))) {
         case SVF_feLighting:     return SVF_kotuku_feLighting;
         case SVF_feNormalMap:    return SVF_kotuku_feNormalMap;
         case SVF_feCellular:     return SVF_kotuku_feCellular;
         case SVF_feChannel:      return SVF_kotuku_feChannel;
         case SVF_feEdge:         return SVF_kotuku_feEdge;
         case SVF_feFlow:         return SVF_kotuku_feFlow;
         case SVF_feGabor:        return SVF_kotuku_feGabor;
         case SVF_feFractalNoise: return SVF_kotuku_feFractalNoise;
         case SVF_feGradientMap:  return SVF_kotuku_feGradientMap;
         case SVF_feHalftone:     return SVF_kotuku_feHalftone;
         case SVF_feMath:         return SVF_kotuku_feMath;
         case SVF_feLookup:       return SVF_kotuku_feLookup;
         case SVF_feMotionBlur:   return SVF_kotuku_feMotionBlur;
         case SVF_fePaving:       return SVF_kotuku_fePaving;
         case SVF_fePercentile:   return SVF_kotuku_fePercentile;
         case SVF_feRadialBlur:   return SVF_kotuku_feRadialBlur;
         case SVF_feRefraction:   return SVF_kotuku_feRefraction;
         case SVF_feScatter:      return SVF_kotuku_feScatter;
         case SVF_feSymmetry:     return SVF_kotuku_feSymmetry;
         case SVF_feWeave:        return SVF_kotuku_feWeave;
         case SVF_guidePath:      return SVF_kotuku_guidePath;
         case SVF_param:          return SVF_kotuku_param;
         case SVF_particle:       return SVF_kotuku_particle;
         case SVF_pathTransition: return SVF_kotuku_pathTransition;
         case SVF_shape:          return SVF_kotuku_shape;
         case SVF_spiral:         return SVF_kotuku_spiral;
         case SVF_transition:     return SVF_kotuku_transition;
         case SVF_wave:           return SVF_kotuku_wave;
         default:                 return 0;
      }
   }

   if (!Tag.NamespaceID) return strhash(Tag.name());
   else return strhash(svg_local_name(Tag));
}

//********************************************************************************************************************

inline bool svg_tag_is(const XTag &Tag, uint32_t Hash) noexcept
{
   return svg_tag_hash(Tag) IS Hash;
}

//********************************************************************************************************************

#include "utility.cpp"
#include "save_svg.cpp"

//********************************************************************************************************************

static ERR MODInit(OBJECTPTR argModule, struct CoreBase *argCoreBase)
{
   CoreBase = argCoreBase;

   if (objModule::load("display", &modDisplay, &DisplayBase) != ERR::Okay) return ERR::InitModule;
   if (objModule::load("vector", &modVector, &VectorBase) != ERR::Okay) return ERR::InitModule;

   if (init_svg() != ERR::Okay) return ERR::AddClass;

   if (!objModule::load("image", &modImage)) { // RSVG has a Image class dependency
      if (init_rsvg() != ERR::Okay) return ERR::AddClass;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR MODExpunge(void)
{
   if (modDisplay) { FreeResource(modDisplay); modDisplay = nullptr; }
   if (modVector)  { FreeResource(modVector);  modVector = nullptr; }
   if (modImage)   { FreeResource(modImage); modImage = nullptr; }

   if (clSVG)  { FreeResource(clSVG);  clSVG = nullptr; }
   if (clRSVG) { FreeResource(clRSVG); clRSVG = nullptr; }
   return ERR::Okay;
}

//********************************************************************************************************************

#include "class_svg.cpp"
#include "class_rsvg.cpp"

//********************************************************************************************************************

KOTUKU_MOD(MODInit, nullptr, nullptr, MODExpunge, nullptr, MOD_IDL, nullptr)
extern "C" struct ModHeader * register_svg_module() { return &ModHeader; }

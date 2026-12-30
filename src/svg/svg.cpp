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

#include <bit>
#include <filesystem>
#include <format>
#include <sstream>
#include <set>
#include <cfloat>
#include <cmath>
#include <charconv>
#include <numbers>
#include <kotuku/modules/compression.h>
#include <kotuku/modules/filesystem.h>
#include <kotuku/modules/processes.h>
#include <kotuku/modules/script.h>
#include <kotuku/modules/module.h>
#include <kotuku/modules/xquery.h>
#include <kotuku/font_traits.hpp>
#include "svg_def.c"
#include <katana.h>
#include "../link/base64.h"
#include "../link/composite_modes.h"
#include "../link/unicode.h"
#include "../link/filter_resource.h"
#include "../link/asset_id.h"
#include "../xml/uri_utils.h"

using namespace kt;

JUMPTABLE_CORE
JUMPTABLE_DISPLAY
JUMPTABLE_VECTOR
JUMPTABLE_XML

static OBJECTPTR clSVG = nullptr, clRSVG = nullptr;
static OBJECTPTR modDisplay = nullptr, modVector = nullptr, modImage = nullptr, modXML = nullptr;
static objCompression *glEnvironmentArchive = nullptr;

//********************************************************************************************************************
// Error recording for the document being parsed on this thread.  Parsing is re-entrant because images can load other
// documents, so each scope restores the previous document.

constexpr size_t MAX_SVG_ERRORS = 256;

static thread_local extSVG *glErrorDocument = nullptr;

struct svg_error_scope {
   extSVG *Previous;

   svg_error_scope(extSVG *Self) : Previous(std::exchange(glErrorDocument, Self)) { }
   ~svg_error_scope() { glErrorDocument = Previous; }
   svg_error_scope(const svg_error_scope &) = delete;
   svg_error_scope & operator=(const svg_error_scope &) = delete;
};

// Names the element that messages refer to when they do not state a line.

struct svg_error_tag {
   extSVG *SVG;
   const XTag *Previous;

   svg_error_tag(extSVG *Self, const XTag &Tag) : SVG(Self), Previous(std::exchange(Self->ErrorTag, &Tag)) { }
   ~svg_error_tag() { SVG->ErrorTag = Previous; }
   svg_error_tag(const svg_error_tag &) = delete;
   svg_error_tag & operator=(const svg_error_tag &) = delete;
};

static void add_parse_error(extSVG *Self, std::string Message)
{
   auto &errors = Self->ParseErrors;
   if ((errors.size() < MAX_SVG_ERRORS) and (std::ranges::find(errors, Message) IS errors.end())) {
      errors.push_back(std::move(Message));
   }
}

void record_svg_error(std::string Message)
{
   auto self = glErrorDocument;
   if (not self) return;

   if (self->ErrorTag and (Message.find(" line ") IS std::string::npos)) {
      while (Message.ends_with('.')) Message.pop_back();
      Message += std::format(" (<{}> at line {})", self->ErrorTag->name(), self->ErrorTag->LineNo);
   }
   add_parse_error(self, std::move(Message));
}

void svg_log::warning(CSTRING Message, ...)
{
   va_list args;
   va_start(args, Message);
   if (glErrorDocument) {
      va_list copy;
      va_copy(copy, args);
      char buffer[512];
      vsnprintf(buffer, sizeof(buffer), Message, copy);
      va_end(copy);
      record_svg_error(buffer);
   }
   VLogF(VLF::WARNING, label, Message, args);
   va_end(args);
}

//********************************************************************************************************************

#include "xvg_xquery.cpp"

//********************************************************************************************************************

static ERR svg_render_hdr(objSVG *, hdr_target &, int, int);

extSVG::extSVG(objMetaClass *ClassPtr, OBJECTID ObjectID) : svg_render_source(ClassPtr, ObjectID)
{
   RenderHDR = svg_render_hdr;
   #ifdef __ANDROID__
      FrameRate = 30; // Choose a lower frame rate for Android devices, so as to minimise power consumption.
   #else
      FrameRate = 60;
   #endif
   Colour = "rgb(0,0,0)"; // Default colour, used for 'currentColor' references
}

// Keep document seconds separate from system uptime so a paused seek never loses precision.

double extSVG::anim_position(int64_t Now) const
{
   if (not AnimationTimer or not AnimEpoch or Now <= AnimEpoch) return AnimPosition;
   return AnimPosition + double(Now - AnimEpoch) / 1000000.0;
}

svgState::svgState(extSVG *SVG) :
   m_colour(SVG->Colour), m_fill("rgb(0,0,0)"), m_font_size("12pt"), m_font_family("Noto Sans"),
   m_font_size_px(16), m_fill_opacity(-1), m_stop_opacity(-1), m_font_weight(0),
   m_path_quality(RQ::AUTO), m_line_cap(VLC::NIL), m_inner_join(VIJ::NIL),
   Self(SVG), Scene(SVG->Scene)
{
}

//********************************************************************************************************************

static void notify_free_scene(OBJECTPTR, ACTIONID, ERR, APTR);
static void notify_free_target(OBJECTPTR, ACTIONID, ERR, APTR);
static ERR  animation_timer(extSVG *, int64_t, int64_t);
static void collect_external_animations(extSVG *, XTag &);
static std::optional<std::set<std::string>> href_choices(extSVG *, const XTag &);
static bool is_value_animation(uint32_t);
static void prepare_value_animations(extSVG *);
static void clear_animation_input(extSVG *);
static void prepare_animation_input(extSVG *);
static std::optional<VPE> parse_pointer_events(std::string_view);
static void resolve_animations(extSVG *);
static void reset_animation_matrices(extSVG *);
static void render_frame(extSVG *, double);
static void refresh_animated_paints(extSVG *);
static double read_unit(std::string_view &);

static ERR  init_svg(void);
static ERR  init_rsvg(void);

static void prepare_styles(extSVG *, objXML::TAGS &);
static bool split_svg_query(std::string_view, std::string_view &, std::string_view &) noexcept;

static ERR  save_svg_scan(extSVG *, objXML *, objVector *, int);
static ERR  save_svg_defs(extSVG *, objXML *, objVectorScene *, int, int * = nullptr);
static ERR  embed_collection_assets(extSVG *, objXML *, int);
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

static uint32_t svg_tag_hash(const XTag &Tag, uint32_t NamespaceID) noexcept
{
   if (NamespaceID and (NamespaceID != glSVGNamespace) and (NamespaceID != glKotukuNamespace) and
       (NamespaceID != glKotukuSVGNamespace)) return 0;

   if ((NamespaceID IS glKotukuNamespace) or (NamespaceID IS glKotukuSVGNamespace)) {
      switch (strhash(svg_local_name(Tag))) {
         case strhash("curve"):   return SVF_kotuku_curve;
         case strhash("maps"):    return SVF_kotuku_maps;
         case SVF_feLighting:     return SVF_kotuku_feLighting;
         case strhash("lighting"): return SVF_kotuku_lighting;
         case SVF_feNormalMap:    return SVF_kotuku_feNormalMap;
         case SVF_feCellStructure: return SVF_kotuku_feCellStructure;
         case SVF_feCellular:     return SVF_kotuku_feCellular;
         case SVF_feGrade:        return SVF_kotuku_feGrade;
         case SVF_feToneMap:      return SVF_kotuku_feToneMap;
         case SVF_feChannel:      return SVF_kotuku_feChannel;
         case SVF_feContour:      return SVF_kotuku_feContour;
         case SVF_feEdge:         return SVF_kotuku_feEdge;
         case SVF_feFeedback:     return SVF_kotuku_feFeedback;
         case SVF_feFlow:         return SVF_kotuku_feFlow;
         case SVF_feGabor:        return SVF_kotuku_feGabor;
         case SVF_feFractalNoise: return SVF_kotuku_feFractalNoise;
         case SVF_feGradientMap:  return SVF_kotuku_feGradientMap;
         case SVF_feHalftone:     return SVF_kotuku_feHalftone;
         case SVF_feIsoLine:      return SVF_kotuku_feIsoLine;
         case SVF_feMath:         return SVF_kotuku_feMath;
         case SVF_feLookup:       return SVF_kotuku_feLookup;
         case SVF_feMotionBlur:   return SVF_kotuku_feMotionBlur;
         case SVF_fePaving:       return SVF_kotuku_fePaving;
         case SVF_fePercentile:   return SVF_kotuku_fePercentile;
         case SVF_feRadialBlur:   return SVF_kotuku_feRadialBlur;
         case SVF_feRefraction:   return SVF_kotuku_feRefraction;
         case SVF_feSlopeBlur:    return SVF_kotuku_feSlopeBlur;
         case SVF_feScatter:      return SVF_kotuku_feScatter;
         case SVF_feSymmetry:     return SVF_kotuku_feSymmetry;
         case SVF_feTransform:    return SVF_kotuku_feTransform;
         case SVF_feWeave:        return SVF_kotuku_feWeave;
         case SVF_guidePath:      return SVF_kotuku_guidePath;
         case strhash("data"):    return SVF_kotuku_data;
         case strhash("prolog"):  return SVF_kotuku_prolog;
         case strhash("query"):   return SVF_kotuku_query;
         case strhash("let"):     return SVF_kotuku_let;
         case SVF_param:          return SVF_kotuku_param;
         case strhash("params"):  return SVF_kotuku_params;
         case strhash("group"):   return SVF_kotuku_group;
         case strhash("option"):  return SVF_kotuku_option;
         case SVF_particle:       return SVF_kotuku_particle;
         case SVF_pathTransition: return SVF_kotuku_pathTransition;
         case SVF_shape:          return SVF_kotuku_shape;
         case SVF_spiral:         return SVF_kotuku_spiral;
         case SVF_transition:     return SVF_kotuku_transition;
         case SVF_wave:           return SVF_kotuku_wave;
         default:                 return 0;
      }
   }

   if (not NamespaceID) return strhash(Tag.name());
   else return strhash(svg_local_name(Tag));
}

//********************************************************************************************************************

static uint32_t svg_tag_hash(const XTag &Tag) noexcept
{
   return svg_tag_hash(Tag, Tag.NamespaceID);
}

//********************************************************************************************************************

inline bool svg_tag_is(const XTag &Tag, uint32_t Hash) noexcept
{
   return svg_tag_hash(Tag) IS Hash;
}

//********************************************************************************************************************

static void set_svg_display(objVector &Vector, std::string_view Value)
{
   const auto flags = iequals(Value, "none") ? Vector.Flags | VF::DISPLAY_NONE : Vector.Flags & ~VF::DISPLAY_NONE;
   if (flags != Vector.Flags) {
      Vector.Flags = flags;
      if (Vector.initialised()) Vector.refresh();
   }
}

static uint32_t paint_property(uint32_t Hash)
{
   switch (Hash) {
      case SVF_colour: return SVF_color;
      case SVF_stop_colour: return SVF_stop_color;
      case SVF_fill: case SVF_stroke: case SVF_color: case SVF_stop_color: case SVF_stop_opacity: return Hash;
      default: return 0;
   }
}

static OBJECTID register_style(extSVG *SVG, OBJECTID ID, OBJECTID Parent, const XTag &Tag, const ParamScope *Scope,
   bool Gradient = false)
{
   if (not SVG->TrackStyles) return ID;

   // An animated <use> and its generated group or viewport share one set of paint declarations.
   if (auto parent = SVG->LiveStyles.find(Parent); parent != SVG->LiveStyles.end()) {
      if ((parent->second.tag.ID IS Tag.ID) and svg_tag_is(parent->second.tag, SVF_use)) return Parent;
   }

   svgLiveStyle style { Parent, XTag(Tag.ID, Tag.LineNo, Tag.Attribs) };
   style.gradient = Gradient;
   if (Scope and not SVG->StyleSource.empty()) style.scope = *Scope;
   style.tag.NamespaceID = Tag.NamespaceID;
   style.tag.ParentID = Tag.ParentID;
   if (Gradient) style.tag.Children = Tag.Children;
   for (const auto &attr : Tag.Attribs) {
      if (auto key = paint_property(strhash(attr.Name))) style.declarations[key] = attr.Value;
   }
   SVG->PaintsDirty = true;
   SVG->LiveStyles.insert_or_assign(ID, std::move(style));
   return ID;
}

static bool is_current_colour(std::string_view Value)
{
   return iequals(Value, "currentColor") or iequals(Value, "currentColour");
}

static std::string style_value(extSVG *SVG, OBJECTID ID, uint32_t Property)
{
   while (ID) {
      auto it = SVG->LiveStyles.find(ID);
      if (it IS SVG->LiveStyles.end()) break;
      const auto &style = it->second;
      const std::string *value = nullptr;
      if (auto sample = style.animated.find(Property); sample != style.animated.end()) value = &sample->second;
      else if (auto decl = style.declarations.find(Property); decl != style.declarations.end()) value = &decl->second;
      if (value and (*value != "inherit") and ((Property != SVF_color) or (not is_current_colour(*value)))) {
         return *value;
      }
      ID = style.parent;
   }
   if (Property IS SVF_color) return SVG->Colour;
   if (Property IS SVF_stroke) return "none";
   if (Property IS SVF_stop_opacity) return "1";
   return "black";
}

static std::string resolved_paint(extSVG *SVG, OBJECTID ID, uint32_t Property)
{
   auto value = style_value(SVG, ID, Property);
   if (is_current_colour(value)) return style_value(SVG, ID, SVF_color);
   return value;
}

#include "utility.cpp"
#include "save_svg.cpp"

//********************************************************************************************************************

static ERR MODInit(OBJECTPTR argModule, struct CoreBase *argCoreBase)
{
   CoreBase = argCoreBase;

   if (objModule::load("display", &modDisplay, &DisplayBase) != ERR::Okay) return ERR::InitModule;
   if (objModule::load("vector", &modVector, &VectorBase) != ERR::Okay) return ERR::InitModule;
   if (objModule::load("xml", &modXML, &XMLBase) != ERR::Okay) return ERR::InitModule;

   if (init_svg() != ERR::Okay) return ERR::AddClass;

   if (!objModule::load("image", &modImage)) { // RSVG has a Image class dependency
      if (init_rsvg() != ERR::Okay) return ERR::AddClass;
   }

   // Preserve caller-defined lighting environments, even if their destination is unavailable.

   std::string path;
   if (ResolvePath("environments:", RSF::NO_FILE_CHECK, &path) != ERR::Okay) {
      kt::Log log;
      auto archive = objCompression::create::local(fl::Path("styles:environments.zip"),
         fl::ArchiveName("environments"), fl::Flags(CMF::READ_ONLY));

      if (archive) {
         auto error = SetVolume("environments", "archive:environments/", "misc/picture", "", "", VOLUME::HIDDEN);
         if (error IS ERR::Okay) glEnvironmentArchive = archive;
         else {
            log.warning("Could not mount lighting environments: %s", GetErrorMsg(error));
            FreeResource(archive);
         }
      }
      else log.warning("Could not open styles:environments.zip");
   }

   return ERR::Okay;
}

//********************************************************************************************************************

static ERR MODExpunge(void)
{
   if (glEnvironmentArchive) {
      std::string path;
      if (ResolvePath("environments:", RSF::NO_FILE_CHECK, &path) IS ERR::Okay and path IS "archive:environments/") {
         DeleteVolume("environments");
      }
      FreeResource(glEnvironmentArchive);
      glEnvironmentArchive = nullptr;
   }

   if (modDisplay) { FreeResource(modDisplay); modDisplay = nullptr; }
   if (modVector)  { FreeResource(modVector);  modVector = nullptr; }
   if (modImage)   { FreeResource(modImage); modImage = nullptr; }
   if (modXML)     { FreeResource(modXML);  modXML = nullptr; }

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

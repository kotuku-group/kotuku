/*********************************************************************************************************************

The source code of the Kotuku project is made publicly available under the terms described in the LICENSE.TXT file
that is distributed with this package.  Please refer to it for further information on licensing.

*********************************************************************************************************************/

#pragma once

#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include <kotuku/modules/filter.h>
#include <kotuku/modules/vector.h>
#include <kotuku/modules/xml.h>
#include <kotuku/strings.hpp>
#include "../link/svg_render.h"

class extSVG;
struct svgState;
struct image_output;

bool svg_filter_hdr(objVectorFilter *);
bool svg_effect_uses_time(objVectorFilter *, const objFilterEffect *);
ERR filter_draw_error(OBJECTID);
std::vector<std::pair<size_t, double>> & text_relative_offsets(objVectorText &, bool);
bool svg_uses_dynamic_filter(objVector *, const std::set<OBJECTID> &);
ERR draw_svg_scene_hdr(objVectorScene *, hdr_target &);

//********************************************************************************************************************
// The parser's warnings are also recorded in the Errors field of the document that is being parsed on this thread.

void record_svg_error(std::string);

class svg_log : public kt::Log {
   private:
      CSTRING label;

   public:
      svg_log(CSTRING Label = nullptr) : kt::Log(Label), label(Label) { }

      void warning(CSTRING Message, ...) cmp_fmt((format(printf, 2, 3)));

      ERR warning(ERR Code) {
         record_svg_error(GetErrorMsg(Code));
         return kt::Log::warning(Code);
      }
};

#include "anim.h"

// Byte offsets refer to the collected UTF-8 string; one source entry is retained per Unicode character.
// Discarded whitespace has no output offset.  Path ranges remain distinct until shared run layout is available.

struct svgTextContent {
   struct Source { int Element; int Node; size_t Byte; size_t Output; };
   struct Path { int Element; size_t Begin; size_t End; };
   std::string Text;
   std::vector<Source> Sources;
   std::vector<Path> Paths;
};

struct svgTextCascade {
   int parent_weight = 400;
   unsigned overrides = 0; // Explicitly specified animated text properties on this element
};

struct svgInherit {
   OBJECTPTR Object;
   std::string ID;
};

struct svgInputNode {
   std::string id;
   int source_tag = 0; // Shared by the render instances of a definition expanded by <use>.
};

struct svgEventBinding {
   anim_timeline *timeline;
   ANIM_EVENT kind;
   double offset;
   bool begin;
};

struct svgHref {
   std::string current;
   std::function<void(objVector &, const std::string &)> apply;
   std::vector<OBJECTID> viewports = {}; // Symbol viewports belonging to a <use> with animated href

   void select(objVector &Target, const std::string &Ref) {
      if (Ref IS current) return;
      apply(Target, Ref);
      current = Ref;
   }
};

struct svgID { // All elements using the 'id' attribute will be registered with one of these structures.
   int TagIndex;

   svgID(const int Tag) {
      TagIndex = Tag;
   }

   svgID() { TagIndex = -1; }
};

struct SVGStringHash {
   using is_avalanching = void;
   using is_transparent = void;

   [[nodiscard]] size_t operator()(std::string_view Value) const noexcept {
      return ankerl::unordered_dense::hash<std::string_view>{}(Value);
   }

   [[nodiscard]] size_t operator()(const std::string &Value) const noexcept {
      return (*this)(std::string_view(Value));
   }

   [[nodiscard]] size_t operator()(CSTRING Value) const noexcept {
      return (*this)(std::string_view(Value));
   }
};

template<typename Value> using SVGStringLookupMap =
   ankerl::unordered_dense::map<std::string, Value, SVGStringHash, std::equal_to<>>;

enum class XvgValueKind : uint8_t { AUTO, STRING, BOOLEAN, INTEGER };

// Text consumers share the serialised value. XQuery also distinguishes booleans, integers and explicit strings from
// untyped numbers.
struct SVGParamValue {
   std::string Text;
   XvgValueKind Kind = XvgValueKind::AUTO;
};

using SVGDerivedParams = SVGStringLookupMap<std::optional<SVGParamValue>>;

struct svgXQueryContext;

struct XvgLetDecl {
   std::string Name, Expr;
   int LineNo;
};

struct SVGParamDependencies {
   kt::vector<std::string> Names;
   bool ReadsDynamicParams = false;
};

// A <use> parameter scope holds inherited values and those declared by the element's own <param> children.
struct ParamScope {
   SVGStringLookupMap<std::optional<std::string>> Values;
   // CSS custom properties of a <use> instance, resolved and keyed by their pre-pass name ('-kt-cp-x').  They apply
   // to references whose declaring tag lies outside the referenced content, identified by InstanceIDs.
   SVGStringLookupMap<std::string> CustomProps;
   ankerl::unordered_dense::set<int> InstanceIDs;
   uint64_t ScopeID = 0;
   bool Instance = false;
};

// The computed custom properties of a <use> element, which seed the scope of its instance.  Value may contain
// deferred references.  DeclID is the XTag.ID of the declaring tag.  Valid is false for the guaranteed-invalid value.

struct UseCustomProp {
   std::string Name, Value;
   int DeclID;
   bool Valid;
};

// Deferred parameter references, produced by the CSS cascade for env() and resolved by the parameter pass.  The
// encoding is PARAM_REF_OPEN name [PARAM_REF_FALLBACK fallback] PARAM_REF_CLOSE, and fallbacks may nest further
// references.  XML 1.0 forbids these C0 characters in attribute values, so authored content cannot collide with them.

inline constexpr char PARAM_REF_OPEN     = '\x01';
inline constexpr char PARAM_REF_FALLBACK = '\x02';
inline constexpr char PARAM_REF_CLOSE    = '\x03';

// Deferred custom property references, produced by the CSS cascade for var() of an inherited or undefined property,
// and resolved by the parameter pass against <use> instance scopes.  The encoding is CP_REF_OPEN name CP_REF_ID
// declaring-tag-id [CP_REF_VALUE document-value] [CP_REF_FALLBACK fallback] CP_REF_CLOSE.  The value and fallback may
// nest further references of either kind.  Tab, LF, CR and FF are avoided because they are white-space.

inline constexpr char CP_REF_OPEN     = '\x04';
inline constexpr char CP_REF_ID       = '\x05';
inline constexpr char CP_REF_VALUE    = '\x06';
inline constexpr char CP_REF_FALLBACK = '\x07';
inline constexpr char CP_REF_CLOSE    = '\x08';

struct svgAnimState {
   VectorMatrix *matrix = nullptr;
   VectorMatrix *motion_matrix = nullptr;
   std::vector<anim_transform *> transforms;
   std::vector<anim_motion *> motions;
};

// One animated attribute of one target.  Aliases that write the same field share an entry, keyed by the
// descriptor's key_hash.  Tag is the target's own element, which can differ from the animation's parent when a
// container animation applies to its children.

struct svgValueAnimation {
   OBJECTID target;
   uint32_t field;
   std::string attribute;
   std::string original;
   std::vector<anim_value *> animations;
   const AnimAttrDesc *desc = nullptr;
   XTag *tag = nullptr;
   bool applied = false;
   AnimTarget location;
};

//********************************************************************************************************************
// Retain the authored keyword separately from its sampled value.  A child can inherit a
// currentColor paint and resolve it against its own colour.

struct svgLiveStyle {
   OBJECTID parent;
   XTag tag;
   std::map<uint32_t, std::string> declarations, animated;
   std::string fill, stroke;
   std::string stop_colour, stop_opacity, colour;
   std::optional<std::string> sampled_class;
   std::optional<ParamScope> scope;
   bool gradient = false;
   bool paint_initialised = false;
};

struct svgGradientStop {
   GradientStop stop;
   double opacity;
};

struct XvgParamOption {
   std::string Value, Label;
};

struct XvgParamDecl {
   std::string Name, Type = "string", Label, Desc, Group, Pattern;
   std::optional<std::string> Default, Expr;
   std::optional<double> Min, Max, Step;
   std::vector<XvgParamOption> Options;
   int LineNo = 0;
   bool Declared = false, Strict = true, Alpha = true, Hidden = false, Clamp = false;
};

class extSVG : public svg_render_source {
   public:
   FUNCTION FrameCallback;
   SVGStringLookupMap<XTag *> IDs;
   SVGStringLookupMap<AnimTarget> AnimationTargets;
   std::map<OBJECTID, SVGStringLookupMap<OBJECTID>> FilterResults;
   struct SurfaceFilter {
      bool Explicit;
      bool Combined;
      bool Dynamic = false; // An unpaused primitive needs a frame even without SMIL.
      bool Active = false;
      bool Direct = false; // A visible use contributes directly to the document, outside any parent filter.
      bool Selected = false;
   };
   std::map<OBJECTID, SurfaceFilter> SurfaceFilters;
   std::set<OBJECTID> FeedViewports; // Additional root viewports created by DataFeed on a vector target.
   bool HasFeedback = false; // A second render may read the first render's retained frame.
   bool HasDynamicFilters = false; // A dynamic filter is bound to the document's artwork.
   bool IsEffect = false; // The document is an effect on Target.  Scene is private and Target can be freed before it.
   SVGM AvailableMaps = SVGM::NIL;
   SVGM OutputMode = SVGM::FINAL;
   std::optional<double> BumpDepth;
   std::map<std::string, objSVG *, std::less<>> MaterialDocs; // Parse-time cache shared by xvg:bumpDepth() and feImage
   bool CacheMaterialDocs = false;
   std::map<OBJECTID, SVGStringLookupMap<OBJECTID>> EffectInputs;
   std::map<std::pair<OBJECTID, int>, LightOptions> LightSettings;
   struct AnimatedTransition {
      std::vector<Transition> stops;
      bool dirty = false; // Animated values are waiting for apply_transition_stops()
      AnimatedTransition(std::vector<Transition> &&pStops) : stops(std::move(pStops)) { }
   };
   std::map<OBJECTID, AnimatedTransition> TransitionStops;
   bool TransitionStopsDirty = false;
   std::map<OBJECTID, std::vector<svgGradientStop>> AnimatedStops;
   struct DropShadowEffects { OBJECTID offset, flood, output; };
   std::map<OBJECTID, DropShadowEffects> DropShadows;
   std::map<OBJECTID, std::vector<OBJECTID>> ImageOutputs; // Additional targets of an animated feImage
   // Results visible while parsing a single filter.
   ankerl::unordered_dense::map<std::string, objFilterEffect *> Effects;
   SVGStringLookupMap<OBJECTID> CurveIDs; // Authored IDs of curve definitions in the filter being parsed
   double SVGVersion;
   int64_t AnimEpoch = 0; // Monotonic microseconds at the first frame, last seek or resume. Zero until started.
   double AnimPosition = 0; // Document seconds at AnimEpoch, or the exact frozen position while paused.
   objXML *XML;
   std::string Folder;
   // NB: Pointer stability is a container requirement
   std::list<std::variant<anim_transform, anim_motion, anim_value>> Animations;
   // For animated transforms, a vector may have one matrix only.
   ankerl::unordered_dense::map<OBJECTID, svgAnimState> Animatrix;
   std::map<OBJECTID, std::string> Links;
   std::unordered_map<OBJECTID, svgInputNode> InputNodes;
   std::unordered_multimap<OBJECTID, svgEventBinding> PointerEvents;
   std::unordered_multimap<uint32_t, svgEventBinding> AccessKeys;
   std::vector<OBJECTID> InputSubscriptions;
   std::vector<OBJECTID> PressedInputPath, HoveredInputPath;
   int AccessKeyHandle = 0;
   bool InFrameCallback = false;
   std::map<int, std::set<std::string>> HrefChoices; // Source tag ID to externally declared animation endpoints
   std::set<int> AnimatedUses; // Instance groups targeted by animations outside the <use> element
   std::map<OBJECTID, svgHref> LiveHrefs;
   std::vector<svgInherit> Inherit;
   std::vector<OBJECTID> Resources; // Resources to terminate if ENFORCE_TRACKING was enabled.
   OBJECTID SourceGroup = 0; // Hidden parent of the definitions created for feImage fragment references
   std::vector<svgValueAnimation> ValueAnimations;
   std::map<OBJECTID, svgLiveStyle> LiveStyles;
   std::map<int, OBJECTID> GradientParents;
   objXML::TAGS StyleSource;
   std::map<int, const XTag *> StyleSources;
   bool TrackStyles = false;
   bool PaintsDirty = false;
   double LastAnimTime = 0;
   double AnimationDuration = 0; // Latest resolved end, or infinity if an end is unresolved or indefinite.
   double AnimResolvedUntil = 0;
   bool AnimTimingDirty = true;
   SVGStringLookupMap<std::string> Params;      // Client values from SetKey(); highest document-level priority
   SVGStringLookupMap<std::string> QueryParams; // Parsed from the Path query string; rebuilt on each parse
   SVGStringLookupMap<SVGParamValue> ParsedParams; // Document values used by the original paint definitions
   SVGDerivedParams DerivedParams;
   std::unique_ptr<svgXQueryContext> XQuery;
   std::vector<XvgLetDecl> LetDecls;
   std::optional<double> RootViewWidth, RootViewHeight;
   std::list<XTag> TagInstances; // Instance trees retained when animations reference them
   std::vector<const XTag *> UseReferences; // Source tags on the active <use> expansion chain
   ankerl::unordered_dense::map<int, kt::vector<XMLAttrib>> ParamAttribs; // Raw attribs of param() tags, by XTag.ID
   ankerl::unordered_dense::set<int> GeneratedTags;
   ankerl::unordered_dense::map<int, size_t> XvgCssStart; // First CSS-generated attribute, if it needs AVT exclusion
   SVGStringLookupMap<SVGParamDependencies> ParamDeps; // Parameter dependencies of a definition's subtree
   SVGStringLookupMap<std::string> ScopedPaintCache;   // Per-scope memoised scoped_paint_id() results
   uint64_t NextParamScopeID = 0;
   uint64_t ScopedPaintCacheScopeID = 0;
   uint32_t ParamEpoch = 0;
   uint32_t ScopedPaintCacheEpoch = 0;
   bool ParamsModified = false; // True if Params or DerivedParams changed since ParsedParams was snapshotted
   bool DerivedParamsDirty = false; // SetKey() changed an input since the last evaluation
   std::vector<std::string> ConditionParamNames; // Names read by valid requiredParams attributes
   std::vector<std::string> ParamNames; // Backing store for the ParamNames field
   std::vector<XvgParamDecl> ParamDecls;
   struct FilterSource { std::string ID; int Line; };
   std::map<OBJECTID, FilterSource> FilterSources; // Origin of each filter, for reporting those that cannot be drawn
   std::vector<std::string> ParseErrors; // Problems found by the parser, including those in nested documents
   std::vector<std::string> CopyErrors;  // Filters that failed in the last private copy, see create_private_copy()
   std::vector<std::string> Errors;      // Backing store for the Errors field
   const XTag *ErrorTag = nullptr;       // Element being parsed, for errors that do not state their location
   SVGStringLookupMap<size_t> ParamIndex;
   std::string ParamSchemaJSON;
   ankerl::unordered_dense::map<int, std::vector<UseCustomProp>> UseCustomProps; // By the XTag.ID of each <use>
   bool HasXvgNamespace = false;
   bool HasXvgConditions = false;
   bool HasCustomProps = false; // True if the document declares a CSS custom property
   TIMER AnimationTimer;
   int16_t  Cloning;  // Incremented when inside a duplicated tag space, e.g. due to a <use> tag
   std::unordered_map<OBJECTID, svgTextContent> TextContent;
   std::unordered_map<OBJECTID, svgTextCascade> TextCascade;
   Unit AutoscaleWidth;  // Resolved root dimensions before AUTOSCALE replaces them with percentages
   Unit AutoscaleHeight;

   extSVG(objMetaClass *, OBJECTID);
   ~extSVG();

   double anim_position(int64_t Now) const;
   bool has_playback() const { return HasDynamicFilters or (not Animations.empty()); }
};

// Each xvg:feFeedback with a 'source' attribute, resolved once the filter's results are known.

using feedback_sources = std::vector<std::pair<objFeedbackFX *, std::string>>;

struct svgState {
   std::string m_colour;       // currentColor value, initialised to SVG.Colour
   OBJECTID m_style_parent = 0;
   std::string m_stop_colour;
   std::string m_fill;        // Defaults to rgb(0,0,0)
   std::string m_stroke;      // Empty by default
   std::string m_font_size;
   std::string m_font_family;
   std::string m_font_style;  // VectorText FontStyle descriptors from font-stretch, font-style etc; empty if undefined
   std::string m_xml_space = "default";
   std::unordered_map<uint32_t, std::string> m_text_properties; // Computed values, distinct from XML declarations
   double  m_root_font_size = 16;
   double  m_viewport_width = 0;
   bool    m_has_root_font_size = false;
   double  m_font_size_px;    // Converted from m_font_size
   Unit    m_stroke_width;    // Undefined if not specified; zero is a valid width that disables the stroke
   double  m_fill_opacity;    // -1 if undefined
   double  m_stop_opacity;    // -1 if undefined
   int     m_font_weight;     // 0 if undefined
   int     m_font_kerning = -1; // 1 if kerning is enabled, 0 if disabled, -1 if undefined
   RQ      m_path_quality;    // RQ::AUTO default
   std::optional<VLJ> m_line_join; // VLJ::NIL is not usable as an undefined state because it equals VLJ::MITER
   VLC     m_line_cap;
   VIJ     m_inner_join;
   VFR     m_fill_rule = VFR::NIL; // VFR::NIL if undefined
   std::optional<double> m_stroke_opacity, m_miter_limit, m_dash_offset;
   std::optional<std::vector<double>> m_dash_array; // Empty if declared as 'none'
   VPO     m_paint_order = VPO::END; // VPO::END if undefined
   uint8_t m_rect_sizes = 0;  // RECT_* flags for the valid <rect> dimensions applied by set_property()
   bool m_processing_definition = false;
   const ParamScope *m_param_scope = nullptr; // Active <use> parameter scope, if any
   std::vector<const XTag *> m_gradient_refs; // Active href chain, used to stop cyclic gradient references

private:
   extSVG *Self;
   objVectorScene *Scene;
   struct PendingFilter { std::string Value; int Line; };
   std::map<OBJECTID, PendingFilter> *m_pending_filters = nullptr; // Shared by descendants of the outermost <svg>

   // Physical units convert at the fixed CSS reference density (1in = 96px = 72pt), never the display density.  This
   // keeps all units coherent with each other and with VectorText, and makes rendering independent of the display.

   inline Unit SVGUnit(std::string_view Value) const { return Unit(Value, m_font_size_px, Unit::DefaultDPI); }

   static constexpr uint8_t RECT_WIDTH = 0x01, RECT_HEIGHT = 0x02, RECT_XOFFSET = 0x04, RECT_YOFFSET = 0x08;

   // Apply a <rect> dimension and record it in m_rect_sizes.  An invalid (undefined or infinite) value is ignored.

   inline void set_rect_size(objVectorRectangle *Rect, uint8_t Size, Unit Value) noexcept {
      if (not std::isfinite(Value.Value)) return;
      switch (Size) {
         case RECT_WIDTH:   Rect->setWidth(Value); break;
         case RECT_HEIGHT:  Rect->setHeight(Value); break;
         case RECT_XOFFSET: Rect->setXOffset(Value); break;
         case RECT_YOFFSET: Rect->setYOffset(Value); break;
      }
      m_rect_sizes |= Size;
   }

public:
   svgState(extSVG *);
   std::string resolve_paint_server(const std::string &) noexcept;
   void applyTag(const XTag &, OBJECTID Target = 0) noexcept;
   ERR apply_text_properties(objVectorText *) const noexcept;
   std::vector<svgGradientStop> parse_gradient_stops(const XTag &) noexcept;
   const kt::vector<GradientStop> process_gradient_stops(const XTag &) noexcept;
   ERR get_source_group(objVector * &) noexcept;
   ERR resolve_filter_source(XTag &, std::string_view) noexcept;

   void process_children(XTag &, OBJECTPTR) noexcept;
   ERR  process_tag(XTag &, XTag &, OBJECTPTR, objVector * &, bool ConditionsChecked = false) noexcept;
   ERR  set_property(objVector *, uint32_t, XTag &, const std::string) noexcept;

private:
   std::string resolve_paint_id(std::string_view) noexcept;
   ERR resolve_text_property(uint32_t, std::string_view, const svgState &) noexcept;
   ERR collect_text(XTag &, objVectorText *) noexcept;
   void applyStateToVector(objVector *) const noexcept;
   FRGB resolve_stop_colour(const XTag &, double * = nullptr) noexcept;
   bool scan_stop_animations(XTag &, Object *, int) noexcept;
   void proc_svg(XTag &, OBJECTPTR, objVector *&) noexcept;

   ERR  proc_defs(XTag &, OBJECTPTR) noexcept;
   ERR  proc_set(XTag &, XTag &, OBJECTPTR) noexcept;
   ERR  proc_animate(XTag &, XTag &, OBJECTPTR) noexcept;
   void scan_definition_animations(XTag &, Object *, int = -1, std::string_view = {}, uint32_t = 0) noexcept;
   void scan_gradient_animations(XTag &, objGradient *) noexcept;
   void scan_effect_animations(XTag &, objFilterEffect *) noexcept;
   ERR  proc_animate_colour(XTag &, XTag &, OBJECTPTR) noexcept;
   ERR  proc_animate_motion(XTag &, OBJECTPTR) noexcept;
   ERR  proc_animate_transform(XTag &, OBJECTPTR) noexcept;
   void proc_def_image(XTag &) noexcept;
   void proc_filter(XTag &) noexcept;
   void proc_group(XTag &, OBJECTPTR, objVector * &) noexcept;
   ERR  proc_image(XTag &, OBJECTPTR, objVector * &) noexcept;
   void proc_link(XTag &, OBJECTPTR, objVector * &Vector) noexcept;
   void proc_mask(XTag &) noexcept;
   void proc_pathtransition(XTag &) noexcept;
   void proc_lighting(XTag &) noexcept;
   void proc_pattern(XTag &) noexcept;
   ERR  proc_shape(CLASSID, XTag &, OBJECTPTR, objVector * &) noexcept;
   bool conditions_pass(const XTag &, bool CheckSVG = true) const noexcept;
   bool element_conditions_pass(const XTag &, uint32_t) const noexcept;
   void proc_switch(XTag &, OBJECTPTR, objVector * &) noexcept;
   void proc_animated_use(XTag &, OBJECTPTR, objVector * &, std::set<std::string> &) noexcept;
   void proc_use(XTag &, OBJECTPTR, OBJECTID * = nullptr) noexcept;
   void proc_clippath(XTag &) noexcept;
   void proc_guide_path(XTag &Tag, OBJECTPTR Parent) noexcept;
   ERR  proc_style(XTag &);
   void proc_symbol(XTag &Tag) noexcept;
   ERR  proc_conicgradient(XTag &) noexcept;
   ERR  proc_contourgradient(XTag &) noexcept;
   ERR  proc_diamondgradient(XTag &) noexcept;
   ERR  proc_diffusiongradient(XTag &) noexcept;
   ERR  proc_distalgradient(XTag &) noexcept;
   ERR  proc_lineargradient(XTag &) noexcept;
   ERR  proc_meshgradient(XTag &) noexcept;
   ERR  proc_radialgradient(XTag &) noexcept;

   void process_attrib(XTag &, objVector *) noexcept;
   void process_inherit_refs(XTag &) noexcept;
   void process_shape_children(XTag &, OBJECTPTR) noexcept;
   std::string scoped_paint_id(const XTag &, std::string_view) noexcept;
   void proc_paint_server(XTag &) noexcept;
   bool current_colour(objVector *, FRGB &) noexcept;

   void parse_contourgradient(const XTag &, objGradientContour *, std::string &) noexcept;
   void parse_conicgradient(const XTag &, objGradientConic *, std::string &) noexcept;
   void parse_diamondgradient(const XTag &, objGradientDiamond *, std::string &) noexcept;
   ERR  parse_diffusiongradient(const XTag &, objGradientDiffusion *, std::string &) noexcept;
   bool parse_diffusion_curve(const XTag &, objGradientDiffusion *, std::vector<DiffusionCurveRecord> &,
      struct SVGDiffusionScratch &) noexcept;
   void parse_distalgradient(const XTag &, objGradientDistal *, std::string &) noexcept;
   void parse_lineargradient(const XTag &, objGradientLinear *, std::string &) noexcept;
   void parse_meshgradient(const XTag &, objGradientMesh *, std::string &) noexcept;
   void parse_radialgradient(const XTag &, objGradientRadial *, std::string &) noexcept;
   ERR  parse_gradient_href(const std::string &, objGradient *, bool &) noexcept;
   ERR  parse_gradient_hrefs(const XTag &, objGradient *, bool &) noexcept;
   void parse_gradient_defaults(svg_log &, const XTag &, objGradient *, uint32_t, const std::string &,
      const std::string &, std::string &) noexcept;
   void set_gradient_stops(const XTag &, objGradient *, bool) noexcept;

   ERR  parse_fe_blur(objVectorFilter *, XTag &) noexcept;
   template<class FX> ERR parse_fe_cellular(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_grade(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_tonemap(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_channel(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_fractal_noise(objVectorFilter *, XTag &, bool &) noexcept;
   ERR  parse_fe_colour_matrix(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_component_xfer(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_composite(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_convolve_matrix(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_drop_shadow(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_displacement_map(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_contour(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_isoline(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_edge(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_feedback(objVectorFilter *, XTag &, feedback_sources &, bool &) noexcept;
   ERR  parse_fe_flood(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_flow(objVectorFilter *, XTag &) noexcept;
   void bind_direction_field(objFilterEffect *, XTag &, std::string_view) noexcept;
   ERR  parse_fe_gabor(objVectorFilter *, XTag &, bool &) noexcept;
   ERR  parse_fe_gradient_map(objVectorFilter *, XTag &) noexcept;
   bool resolve_gradient_map_href(const std::string &, objGradientMapFX *, svg_log &) noexcept;
   ERR  parse_fe_image(objVectorFilter *, XTag &) noexcept;
   ERR  configure_filter_image(const XTag &, image_output &, std::string_view, std::string_view, bool) noexcept;
   ERR  parse_fe_lighting(objVectorFilter *, XTag &, LT) noexcept;
   ERR  parse_fe_lookup(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_math(objVectorFilter *, XTag &, bool &) noexcept;
   ERR  parse_fe_merge(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_morphology(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_motion_blur(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_offset(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_paving(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_halftone(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_percentile(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_radial_blur(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_refraction(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_slopeblur(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_scatter(objVectorFilter *, XTag &) noexcept;
   bool parse_fe_param_maps(objVectorFilter *, Object *, const XTag &) noexcept;
   ERR  parse_fe_source(objVectorFilter *, XTag &, std::string_view) noexcept;
   ERR  parse_fe_symmetry(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_tile(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_transform(objVectorFilter *, XTag &) noexcept;
   ERR  parse_fe_turbulence(objVectorFilter *, XTag &, bool &) noexcept;
   ERR  parse_fe_weave(objVectorFilter *, XTag &) noexcept;
};

//********************************************************************************************************************

inline constexpr auto SVF_a                   = kt::strhash("a");
inline constexpr auto SVF_accumulate          = kt::strhash("accumulate");
inline constexpr auto SVF_achromatomaly       = kt::strhash("achromatomaly");
inline constexpr auto SVF_achromatopsia       = kt::strhash("achromatopsia");
inline constexpr auto SVF_additive            = kt::strhash("additive");
inline constexpr auto SVF_align               = kt::strhash("align");
inline constexpr auto SVF_alpha               = kt::strhash("alpha");
inline constexpr auto SVF_alphaChannel        = kt::strhash("alphaChannel");
inline constexpr auto SVF_alphaMode           = kt::strhash("alphaMode");
inline constexpr auto SVF_alphaValue          = kt::strhash("alphaValue");
inline constexpr auto SVF_alternateColor      = kt::strhash("alternateColor");
inline constexpr auto SVF_alternateColour     = kt::strhash("alternateColour");
inline constexpr auto SVF_amplitude           = kt::strhash("amplitude");
inline constexpr auto SVF_angle               = kt::strhash("angle");
inline constexpr auto SVF_animate             = kt::strhash("animate");
inline constexpr auto SVF_animateColor        = kt::strhash("animateColor");
inline constexpr auto SVF_animateColour       = kt::strhash("animateColour");
inline constexpr auto SVF_animateMotion       = kt::strhash("animateMotion");
inline constexpr auto SVF_animateTransform    = kt::strhash("animateTransform");
inline constexpr auto SVF_anisotropy          = kt::strhash("anisotropy");
inline constexpr auto SVF_append_path         = kt::strhash("append-path");
inline constexpr auto SVF_appendPath          = kt::strhash("appendPath");
inline constexpr auto SVF_arithmetic          = kt::strhash("arithmetic");
inline constexpr auto SVF_atop                = kt::strhash("atop");
inline constexpr auto SVF_attributeName       = kt::strhash("attributeName");
inline constexpr auto SVF_attributeType       = kt::strhash("attributeType");
inline constexpr auto SVF_azimuth             = kt::strhash("azimuth");
inline constexpr auto SVF_b                   = kt::strhash("b");
inline constexpr auto SVF_BackgroundAlpha     = kt::strhash("BackgroundAlpha");
inline constexpr auto SVF_BackgroundImage     = kt::strhash("BackgroundImage");
inline constexpr auto SVF_baseFrequency       = kt::strhash("baseFrequency");
inline constexpr auto SVF_baseProfile         = kt::strhash("baseProfile");
inline constexpr auto SVF_begin               = kt::strhash("begin");
inline constexpr auto SVF_bevel               = kt::strhash("bevel");
inline constexpr auto SVF_bevelWidth          = kt::strhash("bevelWidth");
inline constexpr auto SVF_bias                = kt::strhash("bias");
inline constexpr auto SVF_blackPoint          = kt::strhash("blackPoint");
inline constexpr auto SVF_blink               = kt::strhash("blink");
inline constexpr auto SVF_blur_stop           = kt::strhash("blur-stop");
inline constexpr auto SVF_bold                = kt::strhash("bold");
inline constexpr auto SVF_bolder              = kt::strhash("bolder");
inline constexpr auto SVF_bottom              = kt::strhash("bottom");
inline constexpr auto SVF_brightness          = kt::strhash("brightness");
inline constexpr auto SVF_burn                = kt::strhash("burn");
inline constexpr auto SVF_butt                = kt::strhash("butt");
inline constexpr auto SVF_by                  = kt::strhash("by");
inline constexpr auto SVF_calcMode            = kt::strhash("calcMode");
inline constexpr auto SVF_cellSize            = kt::strhash("cellSize");
inline constexpr auto SVF_channel             = kt::strhash("channel");
inline constexpr auto SVF_chromaJitter        = kt::strhash("chromaJitter");
inline constexpr auto SVF_circle              = kt::strhash("circle");
inline constexpr auto SVF_class               = kt::strhash("class");
inline constexpr auto SVF_clip                = kt::strhash("clip");
inline constexpr auto SVF_clip_path           = kt::strhash("clip-path");
inline constexpr auto SVF_clip_rule           = kt::strhash("clip-rule");
inline constexpr auto SVF_clipPath            = kt::strhash("clipPath");
inline constexpr auto SVF_clipPathUnits       = kt::strhash("clipPathUnits");
inline constexpr auto SVF_clockwise           = kt::strhash("clockwise");
inline constexpr auto SVF_close               = kt::strhash("close");
inline constexpr auto SVF_collapse            = kt::strhash("collapse");
inline constexpr auto SVF_color               = kt::strhash("color");
inline constexpr auto SVF_color_interpolation = kt::strhash("color-interpolation");
inline constexpr auto SVF_color_interpolation_filters = kt::strhash("color-interpolation-filters");
inline constexpr auto SVF_colorModel           = kt::strhash("colorModel");
inline constexpr auto SVF_colormap             = kt::strhash("colormap");
inline constexpr auto SVF_colour               = kt::strhash("colour");
inline constexpr auto SVF_colour_interpolation = kt::strhash("colour-interpolation");
inline constexpr auto SVF_colour_interpolation_filters = kt::strhash("colour-interpolation-filters");
inline constexpr auto SVF_colourModel         = kt::strhash("colourModel");
inline constexpr auto SVF_colourmap           = kt::strhash("colourmap");
inline constexpr auto SVF_colourise           = kt::strhash("colourise");
inline constexpr auto SVF_coordinateMode      = kt::strhash("coordinateMode");
inline constexpr auto SVF_coordinates         = kt::strhash("coordinates");
inline constexpr auto SVF_condensed           = kt::strhash("condensed");
inline constexpr auto SVF_conicGradient       = kt::strhash("conicGradient");
inline constexpr auto SVF_content_value       = kt::strhash("content-value");
inline constexpr auto SVF_contourGradient     = kt::strhash("contourGradient");
inline constexpr auto SVF_cornerRadius        = kt::strhash("cornerRadius");
inline constexpr auto SVF_diffusionGradient   = kt::strhash("diffusionGradient");
inline constexpr auto SVF_contrast            = kt::strhash("contrast");
inline constexpr auto SVF_crossOrigin         = kt::strhash("crossOrigin");
inline constexpr auto SVF_curve               = kt::strhash("curve");
inline constexpr auto SVF_cx                  = kt::strhash("cx");
inline constexpr auto SVF_cy                  = kt::strhash("cy");
inline constexpr auto SVF_d                   = kt::strhash("d");
inline constexpr auto SVF_darken              = kt::strhash("darken");
inline constexpr auto SVF_decay               = kt::strhash("decay");
inline constexpr auto SVF_decoding            = kt::strhash("decoding");
inline constexpr auto SVF_defs                = kt::strhash("defs");
inline constexpr auto SVF_desaturate          = kt::strhash("desaturate");
inline constexpr auto SVF_desc                = kt::strhash("desc");
inline constexpr auto SVF_deuteranomaly       = kt::strhash("deuteranomaly");
inline constexpr auto SVF_deuteranopia        = kt::strhash("deuteranopia");
inline constexpr auto SVF_diamondGradient     = kt::strhash("diamondGradient");
inline constexpr auto SVF_difference          = kt::strhash("difference");
inline constexpr auto SVF_diffuseConstant     = kt::strhash("diffuseConstant");
inline constexpr auto SVF_dilate              = kt::strhash("dilate");
inline constexpr auto SVF_discrete            = kt::strhash("discrete");
inline constexpr auto SVF_display             = kt::strhash("display");
inline constexpr auto SVF_divisor             = kt::strhash("divisor");
inline constexpr auto SVF_dodge               = kt::strhash("dodge");
inline constexpr auto SVF_domainPolicy        = kt::strhash("domainPolicy");
inline constexpr auto SVF_dur                 = kt::strhash("dur");
inline constexpr auto SVF_dx                  = kt::strhash("dx");
inline constexpr auto SVF_dy                  = kt::strhash("dy");
inline constexpr auto SVF_edgeMode            = kt::strhash("edgeMode");
inline constexpr auto SVF_edgeSoftness        = kt::strhash("edgeSoftness");
inline constexpr auto SVF_elementColor        = kt::strhash("elementColor");
inline constexpr auto SVF_elementColour       = kt::strhash("elementColour");
inline constexpr auto SVF_elementHeight       = kt::strhash("elementHeight");
inline constexpr auto SVF_elementMap          = kt::strhash("elementMap");
inline constexpr auto SVF_elementSize         = kt::strhash("elementSize");
inline constexpr auto SVF_elevation           = kt::strhash("elevation");
inline constexpr auto SVF_ellipse             = kt::strhash("ellipse");
inline constexpr auto SVF_enable_background   = kt::strhash("enable-background");
inline constexpr auto SVF_end                 = kt::strhash("end");
inline constexpr auto SVF_endAngle            = kt::strhash("endAngle");
inline constexpr auto SVF_endTurn             = kt::strhash("endTurn");
inline constexpr auto SVF_envelope            = kt::strhash("envelope");
inline constexpr auto SVF_erode               = kt::strhash("erode");
inline constexpr auto SVF_exclusion           = kt::strhash("exclusion");
inline constexpr auto SVF_expanded            = kt::strhash("expanded");
inline constexpr auto SVF_exponent            = kt::strhash("exponent");
inline constexpr auto SVF_externalResourcesRequired = kt::strhash("externalResourcesRequired");
inline constexpr auto SVF_extra_condensed     = kt::strhash("extra-condensed");
inline constexpr auto SVF_extra_expanded      = kt::strhash("extra-expanded");
inline constexpr auto SVF_feBlend             = kt::strhash("feBlend");
inline constexpr auto SVF_feBlur              = kt::strhash("feBlur");
inline constexpr auto SVF_feCellular          = kt::strhash("feCellular");
inline constexpr auto SVF_feCellStructure     = kt::strhash("feCellStructure");
inline constexpr auto SVF_feChannel           = kt::strhash("feChannel");
inline constexpr auto SVF_feFractalNoise      = kt::strhash("feFractalNoise");
inline constexpr auto SVF_feColorMatrix       = kt::strhash("feColorMatrix");
inline constexpr auto SVF_feColourMatrix      = kt::strhash("feColourMatrix");
inline constexpr auto SVF_feComponentTransfer = kt::strhash("feComponentTransfer");
inline constexpr auto SVF_feComposite         = kt::strhash("feComposite");
inline constexpr auto SVF_feContour           = kt::strhash("feContour");
inline constexpr auto SVF_feConvolveMatrix    = kt::strhash("feConvolveMatrix");
inline constexpr auto SVF_feDiffuseLighting   = kt::strhash("feDiffuseLighting");
inline constexpr auto SVF_feDisplacementMap   = kt::strhash("feDisplacementMap");
inline constexpr auto SVF_feDistantLight      = kt::strhash("feDistantLight");
inline constexpr auto SVF_feDropShadow        = kt::strhash("feDropShadow");
inline constexpr auto SVF_feEdge              = kt::strhash("feEdge");
inline constexpr auto SVF_feFlood             = kt::strhash("feFlood");
inline constexpr auto SVF_feFlow              = kt::strhash("feFlow");
inline constexpr auto SVF_feFeedback          = kt::strhash("feFeedback");
inline constexpr auto SVF_feGabor             = kt::strhash("feGabor");
inline constexpr auto SVF_feGaussianBlur      = kt::strhash("feGaussianBlur");
inline constexpr auto SVF_feGrade             = kt::strhash("feGrade");
inline constexpr auto SVF_feToneMap           = kt::strhash("feToneMap");
inline constexpr auto SVF_feGradientMap       = kt::strhash("feGradientMap");
inline constexpr auto SVF_feImage             = kt::strhash("feImage");
inline constexpr auto SVF_feLookup            = kt::strhash("feLookup");
inline constexpr auto SVF_expression          = kt::strhash("expression");
inline constexpr auto SVF_feMath              = kt::strhash("feMath");
inline constexpr auto SVF_feMerge             = kt::strhash("feMerge");
inline constexpr auto SVF_feMergeNode         = kt::strhash("feMergeNode");
inline constexpr auto SVF_feMorphology        = kt::strhash("feMorphology");
inline constexpr auto SVF_feMotionBlur        = kt::strhash("feMotionBlur");
inline constexpr auto SVF_feOffset            = kt::strhash("feOffset");
inline constexpr auto SVF_fePaving            = kt::strhash("fePaving");
inline constexpr auto SVF_feHalftone          = kt::strhash("feHalftone");
inline constexpr auto SVF_feIsoLine           = kt::strhash("feIsoLine");
inline constexpr auto SVF_fePercentile        = kt::strhash("fePercentile");
inline constexpr auto SVF_feRadialBlur        = kt::strhash("feRadialBlur");
inline constexpr auto SVF_feRefraction        = kt::strhash("feRefraction");
inline constexpr auto SVF_feSlopeBlur         = kt::strhash("feSlopeBlur");
inline constexpr auto SVF_feScatter           = kt::strhash("feScatter");
inline constexpr auto SVF_fePointLight        = kt::strhash("fePointLight");
inline constexpr auto SVF_feSpecularLighting  = kt::strhash("feSpecularLighting");
inline constexpr auto SVF_feSpotLight         = kt::strhash("feSpotLight");
inline constexpr auto SVF_feSymmetry          = kt::strhash("feSymmetry");
inline constexpr auto SVF_feTile              = kt::strhash("feTile");
inline constexpr auto SVF_feTransform         = kt::strhash("feTransform");
inline constexpr auto SVF_feTurbulence        = kt::strhash("feTurbulence");
inline constexpr auto SVF_feWeave             = kt::strhash("feWeave");
inline constexpr auto SVF_fill                = kt::strhash("fill");
inline constexpr auto SVF_fill_opacity        = kt::strhash("fill-opacity");
inline constexpr auto SVF_fill_rule           = kt::strhash("fill-rule");
inline constexpr auto SVF_fillMode            = kt::strhash("fillMode");
inline constexpr auto SVF_FillPaint           = kt::strhash("FillPaint");
inline constexpr auto SVF_filter              = kt::strhash("filter");
inline constexpr auto SVF_filterRes           = kt::strhash("filterRes");
inline constexpr auto SVF_filterUnits         = kt::strhash("filterUnits");
inline constexpr auto SVF_first               = kt::strhash("first");
inline constexpr auto SVF_firstChannel        = kt::strhash("firstChannel");
inline constexpr auto SVF_firstValue          = kt::strhash("firstValue");
inline constexpr auto SVF_flood_color         = kt::strhash("flood-color");
inline constexpr auto SVF_flood_colour        = kt::strhash("flood-colour");
inline constexpr auto SVF_flood_opacity       = kt::strhash("flood-opacity");
inline constexpr auto SVF_focalPoint          = kt::strhash("focalPoint");
inline constexpr auto SVF_font                = kt::strhash("font");
inline constexpr auto SVF_font_family         = kt::strhash("font-family");
inline constexpr auto SVF_font_feature_settings   = kt::strhash("font-feature-settings");
inline constexpr auto SVF_font_optical_sizing     = kt::strhash("font-optical-sizing");
inline constexpr auto SVF_font_variation_settings = kt::strhash("font-variation-settings");
inline constexpr auto SVF_font_width          = kt::strhash("font-width");
inline constexpr auto SVF_font_kerning        = kt::strhash("font-kerning");
inline constexpr auto SVF_font_size           = kt::strhash("font-size");
inline constexpr auto SVF_font_size_adjust    = kt::strhash("font-size-adjust");
inline constexpr auto SVF_font_stretch        = kt::strhash("font-stretch");
inline constexpr auto SVF_font_style          = kt::strhash("font-style");
inline constexpr auto SVF_font_variant        = kt::strhash("font-variant");
inline constexpr auto SVF_font_weight         = kt::strhash("font-weight");
inline constexpr auto SVF_frequency           = kt::strhash("frequency");
inline constexpr auto SVF_frequency_end       = kt::strhash("frequency-end");
inline constexpr auto SVF_frequencyEnd        = kt::strhash("frequencyEnd");
inline constexpr auto SVF_floor               = kt::strhash("floor");
inline constexpr auto SVF_from                = kt::strhash("from");
inline constexpr auto SVF_fx                  = kt::strhash("fx");
inline constexpr auto SVF_fy                  = kt::strhash("fy");
inline constexpr auto SVF_g                   = kt::strhash("g");
inline constexpr auto SVF_gamma               = kt::strhash("gamma");
inline constexpr auto SVF_gamutMode           = kt::strhash("gamutMode");
inline constexpr auto SVF_gradient            = kt::strhash("gradient");
inline constexpr auto SVF_gradientTransform   = kt::strhash("gradientTransform");
inline constexpr auto SVF_gradientUnits       = kt::strhash("gradientUnits");
inline constexpr auto SVF_hardLight           = kt::strhash("hardLight");
inline constexpr auto SVF_height              = kt::strhash("height");
inline constexpr auto SVF_heightMax           = kt::strhash("heightMax");
inline constexpr auto SVF_heightJitter        = kt::strhash("heightJitter");
inline constexpr auto SVF_heightMin           = kt::strhash("heightMin");
inline constexpr auto SVF_hidden              = kt::strhash("hidden");
inline constexpr auto SVF_href                = kt::strhash("href");
inline constexpr auto SVF_hue                 = kt::strhash("hue");
inline constexpr auto SVF_hueMethod           = kt::strhash("hueMethod");
inline constexpr auto SVF_hueJitter           = kt::strhash("hueJitter");
inline constexpr auto SVF_hueRotate           = kt::strhash("hueRotate");
inline constexpr auto SVF_id                  = kt::strhash("id");
inline constexpr auto SVF_identity            = kt::strhash("identity");
inline constexpr auto SVF_image               = kt::strhash("image");
inline constexpr auto SVF_image_rendering     = kt::strhash("image-rendering");
inline constexpr auto SVF_in                  = kt::strhash("in");
inline constexpr auto SVF_in2                 = kt::strhash("in2");
inline constexpr auto SVF_in3                 = kt::strhash("in3");
inline constexpr auto SVF_inherit             = kt::strhash("inherit");
inline constexpr auto SVF_inline_size         = kt::strhash("inline-size");
inline constexpr auto SVF_inputMax            = kt::strhash("inputMax");
inline constexpr auto SVF_inputMin            = kt::strhash("inputMin");
inline constexpr auto SVF_auto                = kt::strhash("auto");
inline constexpr auto SVF_intercept           = kt::strhash("intercept");
inline constexpr auto SVF_interpolation       = kt::strhash("interpolation");
inline constexpr auto SVF_invert              = kt::strhash("invert");
inline constexpr auto SVF_invertRGB           = kt::strhash("invertRGB");
inline constexpr auto SVF_invertXAxis         = kt::strhash("invertXAxis");
inline constexpr auto SVF_invertYAxis         = kt::strhash("invertYAxis");
inline constexpr auto SVF_isolation_mode      = kt::strhash("isolation-mode");
inline constexpr auto SVF_jag                 = kt::strhash("jag");
inline constexpr auto SVF_jitter              = kt::strhash("jitter");
inline constexpr auto SVF_join_path           = kt::strhash("join-path");
inline constexpr auto SVF_joinPath            = kt::strhash("joinPath");
inline constexpr auto SVF_jointColor          = kt::strhash("jointColor");
inline constexpr auto SVF_jointHeight         = kt::strhash("jointHeight");
inline constexpr auto SVF_jointMap            = kt::strhash("jointMap");
inline constexpr auto SVF_jointWidth          = kt::strhash("jointWidth");
inline constexpr auto SVF_k1                  = kt::strhash("k1");
inline constexpr auto SVF_k2                  = kt::strhash("k2");
inline constexpr auto SVF_k3                  = kt::strhash("k3");
inline constexpr auto SVF_k4                  = kt::strhash("k4");
inline constexpr auto SVF_kernelMatrix        = kt::strhash("kernelMatrix");
inline constexpr auto SVF_kernelUnitLength    = kt::strhash("kernelUnitLength");
inline constexpr auto SVF_kerning             = kt::strhash("kerning");
inline constexpr auto SVF_keyPoints           = kt::strhash("keyPoints");
inline constexpr auto SVF_keySplines          = kt::strhash("keySplines");
inline constexpr auto SVF_keyTimes            = kt::strhash("keyTimes");
inline constexpr auto SVF_kotuku_feCellular   = kt::strhash("xvg:feCellular");
inline constexpr auto SVF_kotuku_feCellStructure = kt::strhash("xvg:feCellStructure");
inline constexpr auto SVF_kotuku_feChannel    = kt::strhash("xvg:feChannel");
inline constexpr auto SVF_kotuku_feContour    = kt::strhash("xvg:feContour");
inline constexpr auto SVF_kotuku_feEdge       = kt::strhash("xvg:feEdge");
inline constexpr auto SVF_kotuku_feFeedback   = kt::strhash("xvg:feFeedback");
inline constexpr auto SVF_kotuku_feFlow       = kt::strhash("xvg:feFlow");
inline constexpr auto SVF_kotuku_feFractalNoise = kt::strhash("xvg:feFractalNoise");
inline constexpr auto SVF_kotuku_feGabor        = kt::strhash("xvg:feGabor");
inline constexpr auto SVF_kotuku_feGrade        = kt::strhash("xvg:feGrade");
inline constexpr auto SVF_kotuku_feToneMap      = kt::strhash("xvg:feToneMap");
inline constexpr auto SVF_kotuku_feGradientMap  = kt::strhash("xvg:feGradientMap");
inline constexpr auto SVF_kotuku_feMath       = kt::strhash("xvg:feMath");
inline constexpr auto SVF_kotuku_feMotionBlur = kt::strhash("xvg:feMotionBlur");
inline constexpr auto SVF_kotuku_feLookup     = kt::strhash("xvg:feLookup");
inline constexpr auto SVF_kotuku_feLighting   = kt::strhash("xvg:feLighting");
inline constexpr auto SVF_kotuku_lighting     = kt::strhash("xvg:lighting");
inline constexpr auto SVF_kotuku_feNormalMap  = kt::strhash("xvg:feNormalMap");
inline constexpr auto SVF_kotuku_fePaving     = kt::strhash("xvg:fePaving");
inline constexpr auto SVF_kotuku_feHalftone   = kt::strhash("xvg:feHalftone");
inline constexpr auto SVF_kotuku_feIsoLine    = kt::strhash("xvg:feIsoLine");
inline constexpr auto SVF_kotuku_fePercentile = kt::strhash("xvg:fePercentile");
inline constexpr auto SVF_kotuku_feRadialBlur = kt::strhash("xvg:feRadialBlur");
inline constexpr auto SVF_kotuku_feRefraction = kt::strhash("xvg:feRefraction");
inline constexpr auto SVF_kotuku_feSlopeBlur  = kt::strhash("xvg:feSlopeBlur");
inline constexpr auto SVF_kotuku_feScatter    = kt::strhash("xvg:feScatter");
inline constexpr auto SVF_kotuku_feSymmetry   = kt::strhash("xvg:feSymmetry");
inline constexpr auto SVF_kotuku_feTransform  = kt::strhash("xvg:feTransform");
inline constexpr auto SVF_kotuku_feWeave      = kt::strhash("xvg:feWeave");
inline constexpr auto SVF_kotuku_particle     = kt::strhash("xvg:particle");
inline constexpr auto SVF_kotuku_guidePath    = kt::strhash("xvg:guidePath");
inline constexpr auto SVF_kotuku_prolog       = kt::strhash("xvg:prolog");
inline constexpr auto SVF_kotuku_data         = kt::strhash("xvg:data");
inline constexpr auto SVF_kotuku_query        = kt::strhash("xvg:query");
inline constexpr auto SVF_kotuku_let          = kt::strhash("xvg:let");
inline constexpr auto SVF_kotuku_param        = kt::strhash("xvg:param");
inline constexpr auto SVF_kotuku_params       = kt::strhash("xvg:params");
inline constexpr auto SVF_kotuku_group        = kt::strhash("xvg:group");
inline constexpr auto SVF_kotuku_option       = kt::strhash("xvg:option");
inline constexpr auto SVF_kotuku_curve        = kt::strhash("xvg:curve");
inline constexpr auto SVF_kotuku_maps         = kt::strhash("xvg:maps");
inline constexpr auto SVF_kotuku_pathTransition = kt::strhash("xvg:pathTransition");
inline constexpr auto SVF_kotuku_shape        = kt::strhash("xvg:shape");
inline constexpr auto SVF_kotuku_spiral       = kt::strhash("xvg:spiral");
inline constexpr auto SVF_kotuku_transition   = kt::strhash("xvg:transition");
inline constexpr auto SVF_kotuku_wave         = kt::strhash("xvg:wave");
inline constexpr auto SVF_l                   = kt::strhash("l");
inline constexpr auto SVF_lacunarity          = kt::strhash("lacunarity");
inline constexpr auto SVF_layout              = kt::strhash("layout");
inline constexpr auto SVF_left_stop           = kt::strhash("left-stop");
inline constexpr auto SVF_length              = kt::strhash("length");
inline constexpr auto SVF_lengthAdjust        = kt::strhash("lengthAdjust");
inline constexpr auto SVF_line_height         = kt::strhash("line-height");
inline constexpr auto SVF_letter_spacing      = kt::strhash("letter-spacing");
inline constexpr auto SVF_lightJitter         = kt::strhash("lightJitter");
inline constexpr auto SVF_lighten             = kt::strhash("lighten");
inline constexpr auto SVF_lighter             = kt::strhash("lighter");
inline constexpr auto SVF_lightness           = kt::strhash("lightness");
inline constexpr auto SVF_lighting_color      = kt::strhash("lighting-color");
inline constexpr auto SVF_lighting_colour     = kt::strhash("lighting-colour");
inline constexpr auto SVF_limitingConeAngle   = kt::strhash("limitingConeAngle");
inline constexpr auto SVF_line                = kt::strhash("line");
inline constexpr auto SVF_line_through        = kt::strhash("line-through");
inline constexpr auto SVF_linear              = kt::strhash("linear");
inline constexpr auto SVF_linearGradient      = kt::strhash("linearGradient");
inline constexpr auto SVF_loop_limit          = kt::strhash("loop-limit");
inline constexpr auto SVF_loopLimit           = kt::strhash("loopLimit");
inline constexpr auto SVF_luminanceToAlpha    = kt::strhash("luminanceToAlpha");
inline constexpr auto SVF_m                   = kt::strhash("m");
inline constexpr auto SVF_marker              = kt::strhash("marker");
inline constexpr auto SVF_marker_end          = kt::strhash("marker-end");
inline constexpr auto SVF_marker_mid          = kt::strhash("marker-mid");
inline constexpr auto SVF_marker_start        = kt::strhash("marker-start");
inline constexpr auto SVF_mask                = kt::strhash("mask");
inline constexpr auto SVF_maskContentUnits    = kt::strhash("maskContentUnits");
inline constexpr auto SVF_maskUnits           = kt::strhash("maskUnits");
inline constexpr auto SVF_matrix              = kt::strhash("matrix");
inline constexpr auto SVF_max                 = kt::strhash("max");
inline constexpr auto SVF_meshgradient        = kt::strhash("meshgradient");
inline constexpr auto SVF_meshpatch           = kt::strhash("meshpatch");
inline constexpr auto SVF_meshrow             = kt::strhash("meshrow");
inline constexpr auto SVF_method              = kt::strhash("method");
inline constexpr auto SVF_metric              = kt::strhash("metric");
inline constexpr auto SVF_middle              = kt::strhash("middle");
inline constexpr auto SVF_min                 = kt::strhash("min");
inline constexpr auto SVF_minus               = kt::strhash("minus");
inline constexpr auto SVF_miter               = kt::strhash("miter");
inline constexpr auto SVF_miter_clip          = kt::strhash("miter-clip");
inline constexpr auto SVF_miter_round         = kt::strhash("miter-round");
inline constexpr auto SVF_mod                 = kt::strhash("mod");
inline constexpr auto SVF_mode                = kt::strhash("mode");
inline constexpr auto SVF_multiplier          = kt::strhash("multiplier");
inline constexpr auto SVF_multiply            = kt::strhash("multiply");
inline constexpr auto SVF_n                   = kt::strhash("n");
inline constexpr auto SVF_n1                  = kt::strhash("n1");
inline constexpr auto SVF_n2                  = kt::strhash("n2");
inline constexpr auto SVF_n3                  = kt::strhash("n3");
inline constexpr auto SVF_name                = kt::strhash("name");
inline constexpr auto SVF_narrower            = kt::strhash("narrower");
inline constexpr auto SVF_none                = kt::strhash("none");
inline constexpr auto SVF_noise               = kt::strhash("noise");
inline constexpr auto SVF_normal              = kt::strhash("normal");
inline constexpr auto SVF_normalise           = kt::strhash("normalise");
inline constexpr auto SVF_numeric_id          = kt::strhash("numeric-id");
inline constexpr auto SVF_numOctaves          = kt::strhash("numOctaves");
inline constexpr auto SVF_offset              = kt::strhash("offset");
inline constexpr auto SVF_offsetX             = kt::strhash("offsetX");
inline constexpr auto SVF_offsetY             = kt::strhash("offsetY");
inline constexpr auto SVF_opacity             = kt::strhash("opacity");
inline constexpr auto SVF_operation           = kt::strhash("operation");
inline constexpr auto SVF_operator            = kt::strhash("operator");
inline constexpr auto SVF_order               = kt::strhash("order");
inline constexpr auto SVF_origin              = kt::strhash("origin");
inline constexpr auto SVF_outputBlack         = kt::strhash("outputBlack");
inline constexpr auto SVF_outputWhite         = kt::strhash("outputWhite");
inline constexpr auto SVF_out                 = kt::strhash("out");
inline constexpr auto SVF_over                = kt::strhash("over");
inline constexpr auto SVF_overflow            = kt::strhash("overflow");
inline constexpr auto SVF_overflow_wrap       = kt::strhash("overflow-wrap");
inline constexpr auto SVF_overlay             = kt::strhash("overlay");
inline constexpr auto SVF_overline            = kt::strhash("overline");
inline constexpr auto SVF_pointer_events      = kt::strhash("pointer-events");
inline constexpr auto SVF_paint_order         = kt::strhash("paint-order");
inline constexpr auto SVF_param               = kt::strhash("param");
inline constexpr auto SVF_particle            = kt::strhash("particle");
inline constexpr auto SVF_path                = kt::strhash("path");
inline constexpr auto SVF_pathLength          = kt::strhash("pathLength");
inline constexpr auto SVF_pattern             = kt::strhash("pattern");
inline constexpr auto SVF_patternContentUnits = kt::strhash("patternContentUnits");
inline constexpr auto SVF_patternTransform    = kt::strhash("patternTransform");
inline constexpr auto SVF_patternUnits        = kt::strhash("patternUnits");
inline constexpr auto SVF_period              = kt::strhash("period");
inline constexpr auto SVF_persistence         = kt::strhash("persistence");
inline constexpr auto SVF_phase               = kt::strhash("phase");
inline constexpr auto SVF_phasePeriod         = kt::strhash("phasePeriod");
inline constexpr auto SVF_phi                 = kt::strhash("phi");
inline constexpr auto SVF_plus                = kt::strhash("plus");
inline constexpr auto SVF_points              = kt::strhash("points");
inline constexpr auto SVF_pointsAtX           = kt::strhash("pointsAtX");
inline constexpr auto SVF_pointsAtY           = kt::strhash("pointsAtY");
inline constexpr auto SVF_pointsAtZ           = kt::strhash("pointsAtZ");
inline constexpr auto SVF_polygon             = kt::strhash("polygon");
inline constexpr auto SVF_polyline            = kt::strhash("polyline");
inline constexpr auto SVF_preserveAlpha       = kt::strhash("preserveAlpha");
inline constexpr auto SVF_preserveColor       = kt::strhash("preserveColor");
inline constexpr auto SVF_preserveColour      = kt::strhash("preserveColour");
inline constexpr auto SVF_preserveAspectRatio = kt::strhash("preserveAspectRatio");
inline constexpr auto SVF_primitiveUnits      = kt::strhash("primitiveUnits");
inline constexpr auto SVF_protanomaly         = kt::strhash("protanomaly");
inline constexpr auto SVF_protanopia          = kt::strhash("protanopia");
inline constexpr auto SVF_r                   = kt::strhash("r");
inline constexpr auto SVF_radialGradient      = kt::strhash("radialGradient");
inline constexpr auto SVF_radius              = kt::strhash("radius");
inline constexpr auto SVF_rect                = kt::strhash("rect");
inline constexpr auto SVF_repeat              = kt::strhash("repeat");
inline constexpr auto SVF_repeatCount         = kt::strhash("repeatCount");
inline constexpr auto SVF_repeatDur           = kt::strhash("repeatDur");
inline constexpr auto SVF_requiredExtensions  = kt::strhash("requiredExtensions");
inline constexpr auto SVF_requiredFeatures    = kt::strhash("requiredFeatures");
inline constexpr auto SVF_resampleMethod      = kt::strhash("resampleMethod");
inline constexpr auto SVF_resolution          = kt::strhash("resolution");
inline constexpr auto SVF_restart             = kt::strhash("restart");
inline constexpr auto SVF_result              = kt::strhash("result");
inline constexpr auto SVF_reverse             = kt::strhash("reverse");
inline constexpr auto SVF_right_stop          = kt::strhash("right-stop");
inline constexpr auto SVF_rotate              = kt::strhash("rotate");
inline constexpr auto SVF_round               = kt::strhash("round");
inline constexpr auto SVF_rowOffset           = kt::strhash("rowOffset");
inline constexpr auto SVF_rx                  = kt::strhash("rx");
inline constexpr auto SVF_ry                  = kt::strhash("ry");
inline constexpr auto SVF_saturation          = kt::strhash("saturation");
inline constexpr auto SVF_saturate            = kt::strhash("saturate");
inline constexpr auto SVF_scale               = kt::strhash("scale");
inline constexpr auto SVF_scaleX              = kt::strhash("scaleX");
inline constexpr auto SVF_scaleY              = kt::strhash("scaleY");
inline constexpr auto SVF_screen              = kt::strhash("screen");
inline constexpr auto SVF_distalGradient      = kt::strhash("distalGradient");
inline constexpr auto SVF_padding             = kt::strhash("padding");
inline constexpr auto SVF_scroll              = kt::strhash("scroll");
inline constexpr auto SVF_seed                = kt::strhash("seed");
inline constexpr auto SVF_second              = kt::strhash("second");
inline constexpr auto SVF_secondChannel       = kt::strhash("secondChannel");
inline constexpr auto SVF_secondValue         = kt::strhash("secondValue");
inline constexpr auto SVF_semi_condensed      = kt::strhash("semi_condensed");
inline constexpr auto SVF_semi_expanded       = kt::strhash("semi_expanded");
inline constexpr auto SVF_set                 = kt::strhash("set");
inline constexpr auto SVF_shape_rendering     = kt::strhash("shape-rendering");
inline constexpr auto SVF_slope               = kt::strhash("slope");
inline constexpr auto SVF_smoothness          = kt::strhash("smoothness");
inline constexpr auto SVF_softLight           = kt::strhash("softLight");
inline constexpr auto SVF_SourceAlpha         = kt::strhash("SourceAlpha");
inline constexpr auto SVF_SourceGraphic       = kt::strhash("SourceGraphic");
inline constexpr auto SVF_spacing             = kt::strhash("spacing");
inline constexpr auto SVF_specularConstant    = kt::strhash("specularConstant");
inline constexpr auto SVF_specularExponent    = kt::strhash("specularExponent");
inline constexpr auto SVF_span                = kt::strhash("span");
inline constexpr auto SVF_spiral              = kt::strhash("spiral");
inline constexpr auto SVF_spreadMethod        = kt::strhash("spreadMethod");
inline constexpr auto SVF_square              = kt::strhash("square");
inline constexpr auto SVF_start               = kt::strhash("start");
inline constexpr auto SVF_startAngle          = kt::strhash("startAngle");
inline constexpr auto SVF_startOffset         = kt::strhash("startOffset");
inline constexpr auto SVF_startTurn           = kt::strhash("startTurn");
inline constexpr auto SVF_stdDeviation        = kt::strhash("stdDeviation");
inline constexpr auto SVF_step                = kt::strhash("step");
inline constexpr auto SVF_stitchTiles         = kt::strhash("stitchTiles");
inline constexpr auto SVF_stop_color          = kt::strhash("stop-color");
inline constexpr auto SVF_stop_colour         = kt::strhash("stop-colour");
inline constexpr auto SVF_stop_opacity        = kt::strhash("stop-opacity");
inline constexpr auto SVF_string              = kt::strhash("string");
inline constexpr auto SVF_stroke              = kt::strhash("stroke");
inline constexpr auto SVF_stroke_dasharray        = kt::strhash("stroke-dasharray");
inline constexpr auto SVF_stroke_dashoffset       = kt::strhash("stroke-dashoffset");
inline constexpr auto SVF_stroke_inner_miterlimit = kt::strhash("stroke-inner-miterlimit");
inline constexpr auto SVF_stroke_innerjoin        = kt::strhash("stroke-innerjoin");
inline constexpr auto SVF_stroke_linecap          = kt::strhash("stroke-linecap");
inline constexpr auto SVF_stroke_linejoin         = kt::strhash("stroke-linejoin");
inline constexpr auto SVF_stroke_miterlimit       = kt::strhash("stroke-miterlimit");
inline constexpr auto SVF_stroke_miterlimit_theta = kt::strhash("stroke-miterlimit-theta");
inline constexpr auto SVF_stroke_opacity   = kt::strhash("stroke-opacity");
inline constexpr auto SVF_stroke_width     = kt::strhash("stroke-width");
inline constexpr auto SVF_StrokePaint      = kt::strhash("StrokePaint");
inline constexpr auto SVF_style            = kt::strhash("style");
inline constexpr auto SVF_surfaceScale     = kt::strhash("surfaceScale");
inline constexpr auto SVF_svg              = kt::strhash("svg");
inline constexpr auto SVF_switch           = kt::strhash("switch");
inline constexpr auto SVF_symbol           = kt::strhash("symbol");
inline constexpr auto SVF_systemLanguage   = kt::strhash("systemLanguage");
inline constexpr auto SVF_table            = kt::strhash("table");
inline constexpr auto SVF_tableValues      = kt::strhash("tableValues");
inline constexpr auto SVF_targetX          = kt::strhash("targetX");
inline constexpr auto SVF_targetY          = kt::strhash("targetY");
inline constexpr auto SVF_text             = kt::strhash("text");
inline constexpr auto SVF_text_align       = kt::strhash("text-align");
inline constexpr auto SVF_text_anchor      = kt::strhash("text-anchor");
inline constexpr auto SVF_text_decoration  = kt::strhash("text-decoration");
inline constexpr auto SVF_textLength       = kt::strhash("textLength");
inline constexpr auto SVF_textPath         = kt::strhash("textPath");
inline constexpr auto SVF_thickness        = kt::strhash("thickness");
inline constexpr auto SVF_third            = kt::strhash("third");
inline constexpr auto SVF_thirdChannel     = kt::strhash("thirdChannel");
inline constexpr auto SVF_thirdValue       = kt::strhash("thirdValue");
inline constexpr auto SVF_title            = kt::strhash("title");
inline constexpr auto SVF_to               = kt::strhash("to");
inline constexpr auto SVF_tolerance        = kt::strhash("tolerance");
inline constexpr auto SVF_top              = kt::strhash("top");
inline constexpr auto SVF_transform        = kt::strhash("transform");
inline constexpr auto SVF_transition       = kt::strhash("transition");
inline constexpr auto SVF_tritanomaly      = kt::strhash("tritanomaly");
inline constexpr auto SVF_tritanopia       = kt::strhash("tritanopia");
inline constexpr auto SVF_tspan            = kt::strhash("tspan");
inline constexpr auto SVF_type             = kt::strhash("type");
inline constexpr auto SVF_ultra_condensed  = kt::strhash("ultra_condensed");
inline constexpr auto SVF_ultra_expanded   = kt::strhash("ultra_expanded");
inline constexpr auto SVF_underline        = kt::strhash("underline");
inline constexpr auto SVF_units            = kt::strhash("units");
inline constexpr auto SVF_use              = kt::strhash("use");
inline constexpr auto SVF_value            = kt::strhash("value");
inline constexpr auto SVF_values           = kt::strhash("values");
inline constexpr auto SVF_valueA           = kt::strhash("valueA");
inline constexpr auto SVF_valueB           = kt::strhash("valueB");
inline constexpr auto SVF_valueC           = kt::strhash("valueC");
inline constexpr auto SVF_version          = kt::strhash("version");
inline constexpr auto SVF_vertices         = kt::strhash("vertices");
inline constexpr auto SVF_viewHeight       = kt::strhash("view-height");
inline constexpr auto SVF_viewWidth        = kt::strhash("view-width");
inline constexpr auto SVF_viewX            = kt::strhash("view-x");
inline constexpr auto SVF_viewY            = kt::strhash("view-y");
inline constexpr auto SVF_viewBox          = kt::strhash("viewBox");
inline constexpr auto SVF_visible          = kt::strhash("visible");
inline constexpr auto SVF_visibility       = kt::strhash("visibility");
inline constexpr auto SVF_whitePoint       = kt::strhash("whitePoint");
inline constexpr auto SVF_white_space      = kt::strhash("white-space");
inline constexpr auto SVF_wider            = kt::strhash("wider");
inline constexpr auto SVF_width            = kt::strhash("width");
inline constexpr auto SVF_word_break       = kt::strhash("word-break");
inline constexpr auto SVF_word_spacing     = kt::strhash("word-spacing");
inline constexpr auto SVF_x                = kt::strhash("x");
inline constexpr auto SVF_x1               = kt::strhash("x1");
inline constexpr auto SVF_x2               = kt::strhash("x2");
inline constexpr auto SVF_xChannelSelector = kt::strhash("xChannelSelector");
inline constexpr auto SVF_xMap             = kt::strhash("xMap");
inline constexpr auto SVF_xlink_href       = kt::strhash("xlink:href");
inline constexpr auto SVF_xml_space        = kt::strhash("xml:space");
inline constexpr auto SVF_xmlns            = kt::strhash("xmlns");
inline constexpr auto SVF_xOffset          = kt::strhash("xOffset");
inline constexpr auto SVF_xor              = kt::strhash("xor");
inline constexpr auto SVF_y                = kt::strhash("y");
inline constexpr auto SVF_y1               = kt::strhash("y1");
inline constexpr auto SVF_y2               = kt::strhash("y2");
inline constexpr auto SVF_yChannelSelector = kt::strhash("yChannelSelector");
inline constexpr auto SVF_yMap             = kt::strhash("yMap");
inline constexpr auto SVF_yOffset          = kt::strhash("yOffset");
inline constexpr auto SVF_z                = kt::strhash("z");
inline constexpr auto SVF_zoomAndPan       = kt::strhash("zoomAndPan");
inline constexpr auto SVF_feLighting       = kt::strhash("feLighting");
inline constexpr auto SVF_feNormalMap      = kt::strhash("feNormalMap");
inline constexpr auto SVF_guidePath        = kt::strhash("guidePath");
inline constexpr auto SVF_pathTransition   = kt::strhash("pathTransition");
inline constexpr auto SVF_shape            = kt::strhash("shape");
inline constexpr auto SVF_wave             = kt::strhash("wave");
inline constexpr auto SVF_inOut            = kt::strhash("inOut");
inline constexpr auto SVF_cubicIn          = kt::strhash("cubicIn");
inline constexpr auto SVF_cubicOut         = kt::strhash("cubicOut");
inline constexpr auto SVF_cubicInOut       = kt::strhash("cubicInOut");
inline constexpr auto SVF_circleIn         = kt::strhash("circleIn");
inline constexpr auto SVF_circleOut        = kt::strhash("circleOut");
inline constexpr auto SVF_circleInOut      = kt::strhash("circleInOut");
inline constexpr auto SVF_easing           = kt::strhash("easing");
inline constexpr auto SVF_quadratic        = kt::strhash("quadratic");
inline constexpr auto SVF_smoothstep       = kt::strhash("smoothstep");
inline constexpr auto SVF_exponential      = kt::strhash("exponential");
inline constexpr auto glSVGNamespace       = kt::strhash("http://www.w3.org/2000/svg");
inline constexpr auto glKotukuNamespace    = kt::strhash("http://www.kotuku.dev/namespaces/kotuku");
inline constexpr auto glKotukuSVGNamespace = kt::strhash("http://www.kotuku.dev/xmlns/svg");

//********************************************************************************************************************

// Tracking for resources like patterns, gradients, filters, etc.  If ENFORCE_TRACKING is enabled, these resources
// will be automatically terminated when the SVG is terminated.  Otherwise, they will persist until the client
// terminates them or the process ends.

inline void track_object(extSVG *SVG, OBJECTPTR Object)
{
   if ((SVG->Flags & SVF::ENFORCE_TRACKING) != SVF::NIL) {
      SVG->Resources.emplace_back(Object->UID);
   }
}

#pragma once

#ifndef KOTUKU_VECTOR_CLIENT
 #define PRV_VECTOR_MODULE
#endif
#define PRV_GRADIENT
#define PRV_VECTORPATTERN
#define PRV_VECTORIMAGE
#define PRV_VECTORCOLOUR

template<class... Args> void DBG_TRANSFORM(Args...) {
   //log.trace(Args)
}

#include <array>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <vector>
#include <unordered_set>
#include <sstream>
#include <set>
#include <string_view>
#include <unordered_map>
#include <mutex>
#include <stack>
#include <algorithm>
#include <bit>

#include <kotuku/main.h>
#include <kotuku/modules/xml.h>
#include <kotuku/modules/image.h>
#include <kotuku/modules/display.h>
#include <kotuku/modules/font.h>
#include <kotuku/modules/script.h>
#include <kotuku/modules/module.h>
#include <kotuku/strings.hpp>

using namespace kt;

#include "agg_alpha_mask_u8.h"
#include "agg_basics.h"
#include "agg_bounding_rect.h"
#include "agg_conv_dash.h"
#include "agg_conv_stroke.h"
#include "agg_conv_transform.h"
#include "agg_curves.h"
#include "agg_gamma_lut.h"
#include "agg_path_storage.h"
#include "agg_pattern_filters_rgba.h"
#include "agg_pixfmt_gray.h"
#include "agg_pixfmt_rgba.h"
#include "agg_rasterizer_scanline_aa.h"
#include "agg_renderer_scanline.h"
#include "agg_rendering_buffer.h"
#include "agg_scanline_p.h"
#include "agg_scanline_u.h"
#include "agg_stroke_resolve.h"
#include "agg_span_allocator.h"
#include "agg_span_converter.h"
#include "agg_span_image_filter_rgba.h"
#include "agg_trans_affine.h"

#include "../link/linear_rgb.h"
#include "../link/unicode.h"
#include "easing.h"
#include "painters/gradient_diffusion_grid.h"

#include <math.h>
#define __STDC_FORMAT_MACROS
#include <inttypes.h>
#include <float.h>

static const double DISPLAY_DPI = 96.0;          // Fixed unit conversion DPI (CSS px); FreeType runs at 72
static const double DEG2RAD     = 0.01745329251994329576923690768489;  // Multiple any angle by this value to convert to radians
static const double RAD2DEG     = 57.295779513082320876798154814105;
static const double SQRT2       = 1.414213562373095; // sqrt(2)
static const double INV_SQRT2   = 1.0 / SQRT2;

extern OBJECTPTR clVectorScene, clVectorViewport, clVectorGroup, clVectorColour;
extern OBJECTPTR clVectorEllipse, clVectorRectangle, clVectorPath, clVectorWave;
extern OBJECTPTR clVectorPolygon, clVectorText, clVectorClip;
extern OBJECTPTR clGradient, clGradientLinear, clGradientRadial, clGradientConic, clGradientDiamond, clGradientContour;
extern OBJECTPTR clGradientGouraud, clGradientMesh, clGradientDiffusion, clGradientDistal;
extern OBJECTPTR clVectorImage, clVectorPattern, clVector;
extern OBJECTPTR clVectorSpiral, clVectorShape, clVectorTransition, clVectorLighting;
extern OBJECTPTR glVectorModule;

struct GRADIENT_TABLE : agg::pod_auto_array<agg::rgba8, 256> {
   agg::rgba8 before_start; // Pad colour below zero, independent of coincident stops at zero.
};
namespace agg { class gradient_contour; }
namespace agg { class gradient_sdf; }
class objVectorTransition;
class extVectorText;
extern const int * small_text_gamma();
class extVector;
class extVectorScene;
class extFilterEffect;
class extFilterCurve;
class extVectorFilter;
struct filter_effect_extension;
struct filter_param_desc;
struct filter_render_context;
struct filter_surface;
class filter_step_cache;
struct filter_image_sources;
struct filter_cache_entry;
class extVectorViewport;
class extVectorClip;
extern const int * text_fill_gamma(extVector *);

struct ColourMapHash {
   using is_avalanching = void;
   using is_transparent = void;

   [[nodiscard]] uint64_t operator()(std::string_view Value) const noexcept {
      return ankerl::unordered_dense::hash<std::string_view>{}(Value);
   }

   [[nodiscard]] uint64_t operator()(const std::string &Value) const noexcept {
      return (*this)(std::string_view(Value));
   }

   [[nodiscard]] uint64_t operator()(CSTRING Value) const noexcept {
      return (*this)(std::string_view(Value));
   }
};

using ColourMapTable = ankerl::unordered_dense::map<std::string, std::array<FRGB, 256>, ColourMapHash, std::equal_to<>>;

extern ColourMapTable glColourMaps;
extern objConfig *glFontConfig;

class PIXEL_ORDER {
public:
   PIXEL_ORDER() = default;
   PIXEL_ORDER(uint8_t r, uint8_t g, uint8_t b, uint8_t a) : Red(r), Green(g), Blue(b), Alpha(a) {}
   uint8_t Red, Green, Blue, Alpha;
};

class PIXEL_DATA : public PIXEL_ORDER {
public:
   const uint8_t *Data;
   PIXEL_DATA(uint8_t *pData) : Data(pData) { }
   PIXEL_DATA(uint8_t *pData, const PIXEL_ORDER pPX) : PIXEL_ORDER(pPX), Data(pData) {}

   agg::rgba8 getRGB() const {
      return agg::rgba8(Data[Red], Data[Green], Data[Blue], Data[Alpha]);
   }
};

//********************************************************************************************************************

template<class T = double> struct TClipRectangle {
   T left, top, right, bottom;

   TClipRectangle() { }
   TClipRectangle(T Value) : left(Value), top(Value), right(Value), bottom(Value) { }
   TClipRectangle(T pLeft, T pTop, T pRight, T pBottom) : left(pLeft), top(pTop), right(pRight), bottom(pBottom) { }
   TClipRectangle(const class extVector *pVector);
   TClipRectangle(const class extVectorViewport *pVector);

   inline void expanding(const TClipRectangle<T> &Other) {
      if (Other.left   < left)   left   = Other.left;
      if (Other.top    < top)    top    = Other.top;
      if (Other.right  > right)  right  = Other.right;
      if (Other.bottom > bottom) bottom = Other.bottom;
   }

   inline void shrinking(const TClipRectangle<T> &Other) {
      if (Other.left   > left)   left   = Other.left;
      if (Other.top    > top)    top    = Other.top;
      if (Other.right  < right)  right  = Other.right;
      if (Other.bottom < bottom) bottom = Other.bottom;
   }

   inline bool hit_test(const T X, const T Y) const {
      return (X >= left) and (Y >= top) and (X < right) and (Y < bottom);
   }

   inline std::array<T, 4> as_array() const {
      return std::array<T, 4> { left, top, right, bottom };
   }

   inline agg::path_storage as_path() const {
      agg::path_storage path;
      path.move_to(left, top);
      path.line_to(right, top);
      path.line_to(right, bottom);
      path.line_to(left, bottom);
      path.close_polygon();
      return std::move(path);
   }

   // Return the boundary as a path, with a transform already applied.

   inline agg::path_storage as_path(const agg::trans_affine &Transform) const {
      agg::path_storage path;
      path.move_to(Transform.transform({ left, top }));
      path.line_to(Transform.transform({ right, top }));
      path.line_to(Transform.transform({ right, bottom }));
      path.line_to(Transform.transform({ left, bottom }));
      path.close_polygon();
      return std::move(path);
   }

   inline bool valid() const { return (left < right) and (top < bottom); }
   inline T width() const { return right - left; }
   inline T height() const { return bottom - top; }

   TClipRectangle<T> & operator+=(const TClipRectangle<T> &Other) {
      expanding(Other);
      return *this;
   }

   TClipRectangle<T> & operator-=(const TClipRectangle<T> &Other) {
      shrinking(Other);
      return *this;
   }

   TClipRectangle<T> & operator+=(const agg::point_base<T> &Delta) {
      left   += Delta.x;
      top    += Delta.y;
      right  += Delta.x;
      bottom += Delta.y;
      return *this;
   }

   TClipRectangle<T> & operator-=(const agg::point_base<T> &Delta) {
      left   -= Delta.x;
      top    -= Delta.y;
      right  -= Delta.x;
      bottom -= Delta.y;
      return *this;
   }
};

static const TClipRectangle<double> TCR_EXPANDING(DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX);
static const TClipRectangle<double> TCR_SHRINKING(-DBL_MAX, -DBL_MAX, DBL_MAX, DBL_MAX);

class InputBoundary {
public:
   OBJECTID vector_id;
   PTC cursor; // This value buffers the Vector.Cursor field for optimisation purposes.
   TClipRectangle<double> bounds; // Collision boundary
   double x, y; // Absolute X,Y without collision
   bool pass_through; // True if input events should drop through (the cursor will still apply, if defined)
   bool svg_mode;
   int path_timestamp = 0;
   TClipRectangle<double> routing_clip = { 0, 0, 0, 0 };

   InputBoundary(OBJECTID VectorID, PTC Cursor, const TClipRectangle<double> &Bounds, double X, double Y,
      bool PassThrough = false, bool SVGMode = false) :
      vector_id(VectorID), cursor(Cursor), bounds(Bounds), x(X), y(Y), pass_through(PassThrough), svg_mode(SVGMode) {};
};

//********************************************************************************************************************

class InputSubscription {
public:
   FUNCTION Callback;
   JTYPE Mask;
   InputSubscription(FUNCTION pCallback, JTYPE pMask) : Callback(pCallback), Mask(pMask) { }
};

//********************************************************************************************************************
// Clears a pinned callback subscription.  The script procedure is only dereferenced if the context is still alive;
// terminated contexts are zombies whereby only the header flags and pin count remain valid.

inline void release_callback(FUNCTION &Function)
{
   if (Function.defined()) {
      if (Function.isScript() and (not Function.Context->terminating())) {
         ((objScript *)Function.Context)->derefProcedure(Function);
      }
      Function.unpin();
      Function.disable();
   }
}

//********************************************************************************************************************
// Lazily invalidates a weak-pinned object dependency (e.g. GuidePath, Transition) whose target has been terminated.
// Only the zombie header remains valid at that point, so the link must be dropped before any dereference.

template <class T> inline void validate_object_link(T *&Link)
{
   if ((Link) and (Link->terminating())) {
      Link->unpinWeak();
      Link = nullptr;
   }
}

//********************************************************************************************************************

class DashedStroke {
public:
   agg::conv_dash<agg::path_storage> path;
   agg::conv_stroke<agg::conv_dash<agg::path_storage>> stroke;
   std::vector<double> values;

   DashedStroke(agg::path_storage &pPath, int Elements=2) : path(pPath), stroke(path), values(Elements) { }

   // A negative start tells AGG to continue from the previous traversal.  SVG restarts each subpath at
   // the same offset, including when the renderer measures the outline before painting it.
   void set_offset(double Offset) {
      const double length = path.dash_length();
      const double phase = std::fmod(Offset, length);
      path.dash_start(phase < 0 ? phase + length : phase);
   }
};

class filter_bitmap {
public:
   objBitmap *Bitmap;
   std::vector<uint8_t> Data;

   filter_bitmap() : Bitmap(nullptr) { };

   ~filter_bitmap() {
      if (Bitmap) { FreeResource(Bitmap); Bitmap = nullptr; }
   };

   objBitmap * get_bitmap(int Width, int Height, TClipRectangle<int> &Clip, bool Debug, OBJECTID Owner = 0,
      CSTRING Name = "dummy_fx_bitmap") {
      kt::Log log;

      if (Width < Clip.right) Width = Clip.right;
      if (Height < Clip.bottom) Height = Clip.bottom;

      if ((Clip.bottom <= Clip.top) or (Clip.right <= Clip.left)) {
         log.warning("Invalid clip region %d %d %d %d", Clip.left, Clip.top, Clip.right, Clip.bottom);
         return nullptr;
      }

      if ((Width < 1) or (Height < 1) or (Width > 0xffff) or (Height > 0xffff)) {
         log.warning("Invalid bitmap size of %dx%d", Width, Height);
         return nullptr;
      }

      if (Bitmap) {
         Bitmap->Width = Width;
         Bitmap->Height = Height;
      }
      else {
         // NB: The clip region defines the true size and no data is allocated by the bitmap itself unless in debug mode.
         if (Owner) {
            Bitmap = objBitmap::create::local(
               fl::Name(Name),
               fl::Owner(Owner),
               fl::Width(Width), fl::Height(Height), fl::BitsPerPixel(32),
               fl::Flags(Debug ? BMF::ALPHA_CHANNEL : (BMF::ALPHA_CHANNEL|BMF::NO_DATA)));
         }
         else {
            Bitmap = objBitmap::create::local(
               fl::Name(Name),
               fl::Width(Width), fl::Height(Height), fl::BitsPerPixel(32),
               fl::Flags(Debug ? BMF::ALPHA_CHANNEL : (BMF::ALPHA_CHANNEL|BMF::NO_DATA)));
         }
         if (!Bitmap) return nullptr;
      }

      Bitmap->Clip = { Clip.left, Clip.top, Clip.right, Clip.bottom };
      if (Bitmap->Clip.Left < 0) Bitmap->Clip.Left = 0;
      if (Bitmap->Clip.Top < 0) Bitmap->Clip.Top = 0;

      if (!Debug) {
         Bitmap->LineWidth = Clip.width() * Bitmap->BytesPerPixel;

         const auto required_bytes = std::size_t(Bitmap->LineWidth) * Clip.height();
         if (Data.size() < required_bytes) {
            #ifndef NDEBUG
               const auto old_capacity = Data.capacity();
            #endif
            Data.resize(required_bytes);
            #ifndef NDEBUG
               if (Data.capacity() > old_capacity) {
                  log.detail("Surface storage: name=%s allocated_bytes=%zu", Name, Data.capacity());
               }
            #endif
         }

         Bitmap->Data = Data.data() - (Clip.left * Bitmap->BytesPerPixel) - (Clip.top * Bitmap->LineWidth);
         Bitmap->CreatorMeta = Data.data();
      }

      return Bitmap;
   }

};

constexpr int TB_NOISE = 1;

#include <kotuku/modules/vector.h>
#include <kotuku/modules/filter.h>

//********************************************************************************************************************
// Gouraud gradient mesh.  A set of coloured vertices (GouraudVertex, declared in the generated header above)
// connected as triangles; colour is interpolated barycentrically across each triangle by agg::span_gouraud_rgba.
// Indexed connectivity is preferred so that shared vertices (and therefore shared colours/positions) are expressed
// once, guaranteeing crack-free seams between adjacent triangles.  An empty Indices list treats the vertices as a
// flat triangle list, where every three consecutive vertices form one triangle.

struct GouraudMesh {
   std::vector<GouraudVertex> Vertices;
   std::vector<int> Indices; // 3 indices per triangle (CCW); empty => flat triangle list
};

struct MeshPatchEdge {
   agg::point_d p0, c0, c1, p1; // Cubic Bezier edge.
};

struct MeshPatch {
   MeshPatchEdge edge[4]; // Top, right, bottom, left.
   FRGB corner[4]; // Top-left, top-right, bottom-right, bottom-left.
};

struct MeshGradient {
   int rows = 0;
   int cols = 0;
   std::vector<MeshPatch> patches;
   GMT mode = GMT::LINEAR;
};

// One diffusion curve: a cubic Bezier carrying independent start/end colours on each side of the curve.  "Left" is
// the side pointed to by the normal (-dy, dx) when travelling from p0 to p1.  Internal mirror of the public
// DiffusionCurveRecord structure.

struct DiffusionCurve {
   agg::point_d p0, c0, c1, p1;
   FRGB left_start, left_end, right_start, right_end;
   double blur_start = 0.0;
   double blur_end = 0.0;
};

constexpr double DIFFUSION_SOURCE_DISTANCE = 1.5;  // Solve-texel offset from centre line to left/right lanes
constexpr double DIFFUSION_LANE_RADIUS     = 0.75; // Half-width of each lane (> 0.5 prevents 4-connected leaks)

struct DiffusionVertex {
   agg::point_d pos;          // Position in solve-grid coordinates (texel centres at ix + 0.5, iy + 0.5)
   agg::point_d tangent;      // Unit tangent at this vertex
   agg::point_d normal;       // Unit left normal (-tangent.y, tangent.x)
   double arc_fraction = 0.0; // Normalised arc-length position in [0, 1] along the source cubic
};

struct DiffusionFlattenedCurve {
   size_t source_index = 0; // Index into extGradientDiffusion::Curves
   std::vector<DiffusionVertex> vertices;
};

struct DiffusionField {
   uint64_t hash; // Geometry, solve rectangle, grid dimensions, palette, colour space, blur and output format
   int width, height;
   std::vector<agg::rgba16> pixels; // Premultiplied until the renderer converts the filtered span
};

// One mesh triangle after coordinate transformation and colour conversion, ready to hand to a Gouraud span.

struct GouraudTriangle {
   double x[3], y[3];      // Device-space vertex positions
   agg::rgba16 colour[3];   // Vertex colours, fill opacity folded into alpha.  Encoding follows the cache's
                           // ColourSpace: sRGB-encoded for VCS::SRGB, linear-decoded for VCS::LINEAR_RGB.
};

// Cache of the transformed/coloured triangle list for a Gouraud gradient.  Rebuilding involves a matrix multiply
// per vertex plus colour conversion, so the result is retained on the gradient and reused while the inputs are
// unchanged.  The inputs are the mesh data (captured as a fingerprint), the final placement transform, the opacity
// multiplier and the colour space; any change to these invalidates the cache.  Degenerate (zero-area) triangles are
// dropped during the build so the render loop has no per-frame filtering to do.

struct GouraudCache {
   std::vector<GouraudTriangle> Triangles;
   agg::trans_affine Transform; // Final transform the triangles were built with
   uint64_t MeshHash = 0;       // Fingerprint of the source mesh (positions, colours, indices)
   double Opacity = -1.0;       // Fill opacity the colours were built with (-1 => never built)
   VCS ColourSpace = VCS::INHERIT; // Colour space the vertex colours were encoded for
   bool Translucent = false;    // Any vertex alpha below full opacity; may select the seamless compound render path
   bool Overlapping = false;    // Triangle interiors overlap; requires ordered source-over compositing
   bool Valid = false;

   bool matches(uint64_t pMeshHash, const agg::trans_affine &pTransform, double pOpacity, VCS pColourSpace) const {
      return Valid and (MeshHash IS pMeshHash) and (Opacity IS pOpacity) and (ColourSpace IS pColourSpace) and
         (Transform IS pTransform);
   }
};

class FeedbackSubscription {
public:
   FUNCTION Callback;
   FM Mask;
   FeedbackSubscription(FUNCTION pCallback, FM pMask) : Callback(pCallback), Mask(pMask) { }
};

//********************************************************************************************************************
// All scene definitions inherit this class

class SceneDef {
   public:
   extVectorScene *HostScene;

   inline void modified();
};

//********************************************************************************************************************

struct ClipMaskCache {
   std::vector<uint8_t> Bitmap;
   TClipRectangle<double> Bounds;
   agg::trans_affine Transform;
   extVectorClip *Clip;
   uint64_t ContentVersion;
   int PathTimestamp;
   int Width, Height;
   int OriginX = 0, OriginY = 0;
   double ParentWidth, ParentHeight;
   VUNIT Units;
   VCLF Flags;
   bool Valid;

   ClipMaskCache() : Clip(nullptr), ContentVersion(0), PathTimestamp(0), Width(0), Height(0),
      ParentWidth(0), ParentHeight(0), Units(VUNIT::UNDEFINED), Flags(VCLF::NIL), Valid(false) { }

   void clear() {
      Bitmap.clear();
      Bounds = {};
      Transform.reset();
      Clip = nullptr;
      ContentVersion = 0;
      PathTimestamp = 0;
      Width = Height = 0;
      OriginX = OriginY = 0;
      ParentWidth = ParentHeight = 0;
      Units = VUNIT::UNDEFINED;
      Flags = VCLF::NIL;
      Valid = false;
   }
};

//********************************************************************************************************************

struct TransitionStop { // Passed to the Stops field.
   double Offset = 0;
   struct VectorMatrix Matrix = {};
   std::unique_ptr<agg::trans_affine> AGGTransform;
};

class extVectorTransition : public objVectorTransition, public SceneDef {
   public:
   std::vector<TransitionStop> Stops;
   bool Dirty:1 = true;

   extVectorTransition(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept :
      objVectorTransition(ClassPtr, ObjectID) { }
};

class extGradient : public objGradient, public SceneDef {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENT;
   static constexpr CSTRING CLASS_NAME = "Gradient";
   using create = kt::Create<extGradient>;

   extGradient(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : objGradient(ClassPtr, ObjectID) { }
   ~extGradient();
};

#if defined(_WIN32) or (defined(__linux__) and not defined(__ANDROID__))
   static_assert(sizeof(extGradient) IS CLASS_OFFSET_GRADIENT);
#endif

class extGradientLinear : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTLINEAR;
   static constexpr CSTRING CLASS_NAME = "GradientLinear";
   using create = kt::Create<extGradientLinear>;

   Unit X1, Y1, X2, Y2;
   double Angle;
   double Length;
   bool CalcAngle; // True if the Angle/Length values require recalculation.

   extGradientLinear(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) {
      Angle = 0;
      Length = 0;
      CalcAngle = true;
   }
};

class extGradientRadial : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTRADIAL;
   static constexpr CSTRING CLASS_NAME = "GradientRadial";
   using create = kt::Create<extGradientRadial>;

   Unit CX, CY, FX, FY, Radius, FocalRadius;
   int ContainFocal;

   extGradientRadial(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) {
      CX = Unit(0.5, FD_SCALED);
      CY = Unit(0.5, FD_SCALED);
      Radius = Unit(0.5, FD_SCALED);
      FocalRadius = Unit(0);
      ContainFocal = false;
   }
};

class extGradientConic : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTCONIC;
   static constexpr CSTRING CLASS_NAME = "GradientConic";
   using create = kt::Create<extGradientConic>;

   Unit CX, CY, Radius;
   double Span;

   extGradientConic(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) {
      CX = Unit(0.5, FD_SCALED);
      CY = Unit(0.5, FD_SCALED);
      Radius = Unit(0.5, FD_SCALED);
      Span = 1.0;
   }
};

class extGradientDiamond : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTDIAMOND;
   static constexpr CSTRING CLASS_NAME = "GradientDiamond";
   using create = kt::Create<extGradientDiamond>;

   Unit CX, CY, Radius;

   extGradientDiamond(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) {
      CX = Unit(0.5, FD_SCALED);
      CY = Unit(0.5, FD_SCALED);
      Radius = Unit(0.5, FD_SCALED);
   }
};

class extGradientContour : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTCONTOUR;
   static constexpr CSTRING CLASS_NAME = "GradientContour";
   using create = kt::Create<extGradientContour>;

   double Floor = 0;
   double Multiplier = 1;

   std::unique_ptr<agg::gradient_contour> ContourCache; // Cached contour gradient; rebuilt when ContourHash changes
   uint64_t ContourHash = 0; // Fingerprint of the path and resolution that ContourCache was built from

   extGradientContour(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept;
   ~extGradientContour();
};

class extGradientGouraud : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTGOURAUD;
   static constexpr CSTRING CLASS_NAME = "GradientGouraud";
   using create = kt::Create<extGradientGouraud>;

   std::unique_ptr<GouraudMesh> Gouraud; // Mesh data for GradientGouraud.
   GouraudCache GouraudTriangles; // Cached transformed/coloured triangle list, rebuilt on a mesh/transform change

   extGradientGouraud(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) { }
};

class extGradientMesh : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTMESH;
   static constexpr CSTRING CLASS_NAME = "GradientMesh";
   using create = kt::Create<extGradientMesh>;

   GMT Mode = GMT::LINEAR; // Gradient mesh mode: linear or bicubic.
   std::unique_ptr<MeshGradient> Mesh; // Coons patch data for GradientMesh.
   GouraudCache MeshTriangles; // Cached tessellated/coloured triangle list.

   extGradientMesh(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) { }
};

class extGradientDiffusion : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTDIFFUSION;
   static constexpr CSTRING CLASS_NAME = "GradientDiffusion";
   using create = kt::Create<extGradientDiffusion>;

   std::vector<DiffusionCurve> Curves;
   double MaximumBlur = 0;

   // Cached flattened geometry in solve-grid space.  Invalidated only when control points, units, solve rectangle
   // or grid dimensions change; palette-only edits reuse this stage.
   std::vector<DiffusionFlattenedCurve> FlattenedCurves;
   uint64_t GeometryHash = 0;

   std::list<DiffusionField> Fields; // Most recently sampled field first, bounded by entry count and total texels

   extGradientDiffusion(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : extGradient(ClassPtr, ObjectID) { }

   // Borrow the solved field for the duration of a fill.
   std::span<agg::rgba16> get_field(const diffusion::Grid &Grid, const TClipRectangle<double> &SolveRect);
};

class extGradientDistal : public extGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTDISTAL;
   static constexpr CSTRING CLASS_NAME = "GradientDistal";
   using create = kt::Create<extGradientDistal>;

   double Floor = 0;
   double Multiplier = 1;
   Unit Radius = Unit(0);
   Unit InnerRadius = Unit(0);
   GFALL InnerFall = GFALL::SMOOTHSTEP; // Alpha fall-off curve for the interior fade
   GFALL OuterFall = GFALL::SMOOTHSTEP; // Alpha fall-off curve for the exterior fade

   std::unique_ptr<agg::gradient_sdf> SDFCache; // Cached SDF gradient; rebuilt when SDFHash changes
   uint64_t SDFHash = 0; // Fingerprint of the path and resolution that SDFCache was built from
   double SDFResolution = -1; // Resolution baked into SDFCache; a mismatch forces a rebuild
   double SDFExtent = -1; // Exterior fill extent baked into SDFCache (repeat/reflect); a mismatch forces a rebuild
   int SDFSpread = -1; // Spread mode baked into SDFCache; a mismatch forces a rebuild

   extGradientDistal(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept;
   ~extGradientDistal();
};

class extVectorImage : public objVectorImage, public SceneDef {
   public:
   using create = kt::Create<extVectorImage>;

   extVectorImage(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : objVectorImage(ClassPtr, ObjectID) { }
};

// Nested scenes, filter captures and pattern tiles share one draw.  Repeated consumers of a feedback tile
// must see the same frame even if the next draw will use exactly the same logical time.

extern thread_local uint64_t glTimeSamples;
extern thread_local uint64_t glFeedbackSamples;
extern thread_local uint64_t glDrawID;

inline auto begin_vector_draw()
{
   static std::atomic_uint64_t glNextDrawID = 1;
   const auto previous = glDrawID;
   if (not previous) glDrawID = glNextDrawID.fetch_add(1, std::memory_order_relaxed);
   return kt::Defer([previous] { glDrawID = previous; });
}

//********************************************************************************************************************

class extVectorPattern : public objVectorPattern, public SceneDef {
   public:
   using create = kt::Create<extVectorPattern>;

   objBitmap *Bitmap;
   std::optional<double> TileTime; // Empty for a tile that does not depend on the clock.
   uint64_t FeedbackDraw = 0; // Feedback tiles can only be shared within the draw that produced them.
   bool Configuring = false; // Consumer-specific layout changes only invalidate the local tile.
   bool RefreshTile = false; // A live viewport draw consumed changes without updating the bitmap.

   auto begin_layout() {
      const bool previous = std::exchange(Configuring, true);
      return kt::Defer([this, previous] { Configuring = previous; });
   }

   double scene_time() const {
      return Scene->HostScene ? Scene->HostScene->Time : Scene->Time;
   }

   extVectorPattern(objMetaClass *ClassPtr, OBJECTID ObjectID) : objVectorPattern(ClassPtr, ObjectID) {
      if (!NewLocalObject(CLASSID::VECTORSCENE, &Scene)) {
         if (!NewObject(CLASSID::VECTORVIEWPORT, &Viewport)) {
            SetOwner(Viewport, Scene);
         }
         else kt::Log().fatal(ERR::NewObject);
      }
      else kt::Log().fatal(ERR::NewObject);
   }

   ~extVectorPattern();
};

//********************************************************************************************************************
// Interfaces between the Vector and Filter modules.  Neither module exports functions to the other, so calls in each
// direction go through a table of function pointers.
//
// vector_render_services: Vector functions that a filter needs while it renders.  Vector passes its table with every
// render request, and each scene also references it (VectorScene::Services) for code that runs outside of a request.
//
// filter_interface: The filter rendering entry points, assigned to each VectorFilter by the module that implements the
// class.  A filter object only exists while its class is registered, so the table is always valid for a live filter.

inline uint16_t quantise_grey16(float Value)
{
   if (not std::isfinite(Value)) return 0;
   return uint16_t(std::clamp(Value, 0.0f, 1.0f) * 65535.0f + 0.5f);
}

struct filter_render_result {
   const float *ScalarData = nullptr; // Read-only until finish_composition()
   int ScalarStride = 0;              // Floats per row
   TClipRectangle<int> ScalarValid = { 0 };
   std::vector<std::pair<int, int>> ScalarRows; // Half-open spans for rotated or skewed subregions
   const float *HDRData = nullptr; // Straight linear RGBA, pinned until finish_composition()
   int HDRStride = 0;              // Floats per row
   TClipRectangle<int> HDRValid = { 0 };
   std::vector<std::pair<int, int>> HDRRows;
   objBitmap *Bitmap = nullptr;
   int OriginX = 0, OriginY = 0;
   double Opacity = 0;
   bool UsesTime = false;
   bool CapturesFeedback = false;
};

// Isolated groups and buffered viewports need coverage as well as luminance until they are composited.

struct grey_layer {
   struct pixel {
      float Grey, Alpha; // Premultiplied luminance and coverage
   };
   agg::rect_i Clip;
   std::vector<pixel> Pixels;

   const pixel & at(int X, int Y) const {
      return Pixels[size_t(Y - Clip.y1) * (Clip.x2 - Clip.x1 + 1) + (X - Clip.x1)];
   }

   void blend(int X, int Y, float Grey, float Alpha) {
      auto &dst = Pixels[size_t(Y - Clip.y1) * (Clip.x2 - Clip.x1 + 1) + (X - Clip.x1)];
      dst.Grey = Grey * Alpha + dst.Grey * (1.0f - Alpha);
      dst.Alpha = Alpha + dst.Alpha * (1.0f - Alpha);
   }
};

// Premultiplied linear RGBA view of the active destination.  Data starts at the inclusive clip origin.

struct hdr_layer {
   agg::rect_i Clip;
   float *Data;
   int Stride;

   float * at(int X, int Y) const {
      return Data + std::ptrdiff_t(Y - Clip.y1) * Stride + (X - Clip.x1) * 4;
   }
};

struct vector_render_services {
   void (*calc_local_boundary)(extVector *, TClipRectangle<double> &);
   void (*calc_full_boundary)(extVector *, TClipRectangle<double> &, bool IncludeSiblings, bool IncludeTransforms,
      bool IncludeStrokes);
   bool (*resolve_vector_point)(extVector *, Unit, Unit, agg::point_d &);
};

// The renderer owns the previous pass until render() returns.  Both formats use straight alpha, as in the
// filter pipeline.  Bounds are half-open device coordinates, including the previous pass's padding.  Empty
// bounds supply transparent black.  Only a null ChainSource requests a capture of the original vector.

struct filter_chain_source {
   const objBitmap *Bitmap = nullptr;
   const float *HDRData = nullptr;
   TClipRectangle<int> Bounds = { 0 };
};

// One client subtree per chain.  Only bounding-box filters with an aspect ratio need the scene bounds.

struct filter_chain_bounds {
   std::optional<TClipRectangle<double>> Client;
   std::optional<TClipRectangle<double>> Scene;
};

struct filter_render_request {
   extVectorViewport *Viewport = nullptr; // The client's nearest viewport
   extVector *Vector = nullptr;           // The vector that the filter is applied to
   objBitmap *BkgdBitmap = nullptr;       // Destination bitmap, for SourceGraphic and background sources
   VCS ColourSpace = VCS::SRGB;           // The client's resolved colour space
   int BkgdOriginX = 0, BkgdOriginY = 0;  // Scene device-pixel position of BkgdBitmap (0,0)
   const vector_render_services *Services = nullptr;
   bool *NeedsBackdrop = nullptr;        // Allows a height capture to retry with a colour backdrop.
   agg::trans_affine SceneToDevice;       // Maps scene coordinates to the capture grid for nested filters.
   bool ScalarOutput = false;             // Preserve scalar map samples for greyscale composition.
   const grey_layer *GreyBackdrop = nullptr;
   bool HDROutput = false;
   const hdr_layer *HDRBackdrop = nullptr;
   const filter_chain_source *ChainSource = nullptr;
   bool Intermediate = false;
   const struct filter_capture *Capture = nullptr; // The capture that requested this draw, if any.
   const TClipRectangle<double> *OutputBounds = nullptr; // Required output in scene device pixels; null uses the page.
   filter_chain_bounds *ChainBounds = nullptr;
   std::shared_ptr<struct filter_chain_plan> *ChainPlan = nullptr; // Per pass, consumed by render().
   double Time = std::numeric_limits<double>::quiet_NaN(); // Logical scene time in seconds
};

struct filter_chain_metrics {
   TClipRectangle<double> Region = { 0.0 };       // Filter region in scene device pixels
   TClipRectangle<double> SourceDemand = { 0.0 }; // Required SourceGraphic area in scene device pixels
   bool ReadsSource = false;                      // True if the filter reads SourceGraphic or SourceAlpha
};

// Dependencies of the selected output, excluding disconnected effects that still run during a draw.

struct filter_dependencies {
   std::vector<OBJECTID> Sources; // Fragment references reached through SourceFX
   bool ReadsSource = false;     // SourceGraphic or SourceAlpha
   bool Dynamic = false;         // A clock or feedback contributes to the result
};

// The caller holds the filter lock through rendering and composition, and must call finish_composition() after a
// successful render.

struct filter_interface {
   ERR (*render)(extVectorFilter *, const filter_render_request &, filter_render_result &);
   void (*finish_composition)(extVectorFilter *);
   bool (*has_hdr_output)(extVectorFilter *);
   ERR (*measure_chain)(extVectorFilter *, const filter_render_request &, bool Demand, filter_chain_metrics &);
   ERR (*dependencies)(extVectorFilter *, filter_dependencies &);
   bool (*effect_uses_time)(const extFilterEffect *);
};

enum class filter_map_transfer { STORED, LINEAR };

struct filter_param_binding {
   extFilterEffect *Consumer = nullptr;
   const filter_param_desc *Desc = nullptr;
   VSF Source = VSF::NONE;
   objFilterEffect *Reference = nullptr;
   MCH Channel = MCH::LUMINANCE;
   filter_map_transfer Transfer = filter_map_transfer::LINEAR;
   FEM Edge = FEM::TRANSPARENT;
   Unit Min = Unit(0.0);
   Unit Max = Unit(1.0);
};

struct filter_map_binding {
   objFilterEffect *Effect = nullptr;
   MCH Channel = MCH::RED;
   bool Derived = false; // Synthesise normals or occlusion from the height field
};

struct filter_map_bindings {
   static constexpr std::array Modes { VFM::DIFFUSE, VFM::BUMP, VFM::NORMAL, VFM::AO, VFM::ROUGHNESS,
      VFM::METALLIC, VFM::REFLECTIVITY };
   std::array<filter_map_binding, Modes.size()> Maps = {};
   double NormalScale = 1.0;
   std::optional<double> BumpScale;
   FEM NormalEdge = FEM::CLAMP;
   NMC NormalConvention = NMC::Y_DOWN;
   bool Explicit = false;

   filter_map_binding & operator[](VFM Mode) {
      return Maps[std::countr_zero(uint32_t(Mode))];
   }

   static bool valid(VFM Mode) {
      return std::has_single_bit(uint32_t(Mode)) and (Mode <= VFM::REFLECTIVITY);
   }
};

struct filter_final_frame {
   uint64_t GraphRevision = 0;
   bool ClientVector = false;
   bool LocalCoordinates = false;
   agg::trans_affine BaseToScene;     // ToScene before LocalCoordinates translation
   TClipRectangle<double> Region = { 0.0 }; // FilterClip before LocalCoordinates translation
   TClipRectangle<double> Page = { 0.0 };   // Page bounds of the draw
   TClipRectangle<double> Clip = { 0.0 };   // Scene-space clip before LocalCoordinates translation
   bool Valid = false;
};

class extVectorFilter : public objVectorFilter {
   public:
   using create = kt::Create<extVectorFilter>;

   extVectorScene *SourceScene = nullptr; // Internal scene for rendering SourceGraphic.
   extVectorScene *Scene;                 // Scene that owns the filter.
   filter_render_context *Render = nullptr;
   std::atomic_uint64_t GraphRevision = 0;
   std::vector<extFilterEffect *> Effects; // Authoritative order of owned effects.
   std::vector<filter_param_binding> ParamMaps; // Grouped by consumer UID.
   std::vector<extFilterCurve *> Curves;        // FilterCurve children, in creation order.
   std::vector<extFilterCurve *> MappedCurves;  // Curves with maps from this filter, including effect-owned curves.
   filter_surface *FreeSurfaces = nullptr;
   filter_surface *LastOutput = nullptr;
   filter_cache_entry *ComposingCacheEntry = nullptr; // Pins a scalar result during scene composition
   std::unique_ptr<filter_step_cache> StepCache; // Intermediate results retained between draws; created on demand
   std::unique_ptr<filter_image_sources> ImageSources; // Only during SVG filter construction
   filter_map_bindings SurfaceMaps;
   std::map<OBJECTID, ERR> DrawErrors; // Clients whose last draw of this filter failed, for error reports
   filter_final_frame LastFinalFrame; // Geometry of the last completed FINAL draw, for cache reuse by map exports
   double PadTop = 0;
   double PadRight = 0;
   double PadBottom = 0;
   double PadLeft = 0;
   VFM OutputMode = VFM::FINAL;
   VFP Precision = VFP::SDR;
   uint64_t CacheNonce = 0; // Source of unique keys for volatile steps
   size_t SurfaceBytes = 0; // All owned storage: live, idle (FreeSurfaces), cached, LastOutput and feedback frames
   size_t FeedbackBytes = 0; // Frames retained by FeedbackFX effects, also counted by SurfaceBytes
   bool Composing = false;

   const filter_interface *Interface = nullptr; // Assigned by the module that implements the class

   extVectorFilter(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept; // Defined by the implementing module
   ~extVectorFilter();
};

class extFilterEffect : public objFilterEffect {
   public:
   using create = kt::Create<extFilterEffect>;

   extVectorFilter *Filter = nullptr; // Direct reference to the parent filter
   const filter_effect_extension *FilterExtension = nullptr; // Optional, owned by the derived effect.
   // Preserve the base size and the starting offset of derived fields.
   alignas(TClipRectangle<double>) VCS ColourSpace = VCS::INHERIT; // INHERIT uses the parent filter's ColourSpace
   VSM ScaleFilter = VSM::AUTO;
   uint64_t EditRevision = 1; // Monotonic edit counter for DAG step cache invalidation
   int64_t TestDrawCount = 0; // Used by filter tests built with UNIT_TESTS
   double ResolutionScale = 1.0;

   extFilterEffect(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : objFilterEffect(ClassPtr, ObjectID) {
      SourceType = VSF::PREVIOUS; // Use previous effect as input, or SourceGraphic if no previous effect.
   }

   ~extFilterEffect();
};

#if defined(_WIN32) or (defined(__linux__) and not defined(__ANDROID__))
   static_assert(sizeof(extFilterEffect) IS CLASS_OFFSET_FILTEREFFECT);
#endif

class extPainter : public VectorPainter {
public:
   std::unique_ptr<GRADIENT_TABLE> GradientTable;
   double GradientAlpha = 0;

   void reset_cache() {
      GradientTable.reset();
      GradientAlpha = 0;
   }

   void reset() {
      VectorPainter::reset();
      reset_cache();
   }
};

ERR read_fill_painters(objVectorScene *, std::string_view, extPainter &,
   std::unique_ptr<std::vector<extPainter>> &, bool &, bool Strict = false);

// Decodes a VPO value to the order in which its painting stages are drawn.

enum class PAINT_STAGE : uint8_t { FILL, STROKE, MARKERS };

constexpr std::array<std::array<PAINT_STAGE, 3>, int(VPO::END)> glPaintStages = {{
   { PAINT_STAGE::FILL,    PAINT_STAGE::STROKE,  PAINT_STAGE::MARKERS }, // NORMAL
   { PAINT_STAGE::FILL,    PAINT_STAGE::MARKERS, PAINT_STAGE::STROKE  }, // FILL_MARKERS_STROKE
   { PAINT_STAGE::STROKE,  PAINT_STAGE::FILL,    PAINT_STAGE::MARKERS }, // STROKE_FILL_MARKERS
   { PAINT_STAGE::STROKE,  PAINT_STAGE::MARKERS, PAINT_STAGE::FILL    }, // STROKE_MARKERS_FILL
   { PAINT_STAGE::MARKERS, PAINT_STAGE::FILL,    PAINT_STAGE::STROKE  }, // MARKERS_FILL_STROKE
   { PAINT_STAGE::MARKERS, PAINT_STAGE::STROKE,  PAINT_STAGE::FILL    }  // MARKERS_STROKE_FILL
}};

static_assert(int(VPO::END) <= 8);
static_assert(glPaintStages.size() IS size_t(VPO::END), "glPaintStages must have an entry for every VPO value");

// Share optional layer and filter state to keep the field offsets of derived Vector classes unchanged.

struct vector_composition {
   std::unique_ptr<filter_bitmap> IsolatedBuffer;
   std::vector<extVectorFilter *> ExtFilters;
   std::optional<TClipRectangle<double>> StrokeBounds; // Scene pixels measured before the first stroke raster.
   ERR FilterError = ERR::Okay;
};

class extVector : public objVector {
   public:
   using create = kt::Create<extVector>;

   std::string StrokeString;
   std::string FillString;
   std::string FilterString;
   std::string SID;
   extVector           *GuidePath;
   extVectorTransition *Transition;
   extVectorClip       *ClipMask;
   extVector           *AppendPath;
   VFR FillRule;
   VFR ClipRule;
   VLJ LineJoin;
   VLC LineCap;
   VIJ InnerJoin;
   VMF GuideFlags;

   extPainter Fill, Stroke;       // Fill is the bottom-most fill painter
   double FinalX, FinalY;         // Used by Viewport to define the target X,Y; also VectorText to position the text' final position.
   TClipRectangle<double> Bounds; // Must be calculated by GeneratePath() and called from calc_full_boundary()
   Unit StrokeWidth;
   std::list<VectorMatrix> Matrices;
   agg::path_storage BasePath;
   agg::trans_affine Transform;   // Final transform.  Accumulated from the Matrix list during path generation.

   void   (*GeneratePath)(extVector *, agg::path_storage &);
   std::unique_ptr<agg::rasterizer_scanline_aa<>> StrokeRaster;
   std::unique_ptr<agg::rasterizer_scanline_aa<>> FillRaster;
   std::unique_ptr<std::vector<extPainter>> ExtFill; // Painters drawn over Fill, in drawing order.  Null if unused.
   std::unique_ptr<std::vector<FeedbackSubscription>> FeedbackSubscriptions;
   std::unique_ptr<std::vector<InputSubscription>> InputSubscriptions;
   std::unique_ptr<std::vector<FUNCTION>> KeyboardSubscriptions;
   std::unique_ptr<std::unordered_map<int, FUNCTION>> KeyboardOwners; // Key codes owned by a handler.  Null if unused.
   std::unique_ptr<DashedStroke> DashArray;
   std::unique_ptr<ClipMaskCache> ClipCache;
   std::unique_ptr<vector_composition> Composition;
   extVectorFilter     *Filter;
   extVectorViewport   *ParentView;
   JTYPE InputMask;
   int   KeyboardHandle = 0;
   int   PathLength;
   uint32_t FilterSourceRefs = 0;  // SourceFX instances using this branch.
   uint16_t  TabOrder;
   uint16_t  InputDispatchDepth = 0; // Active send_input_events() calls on this vector, including nested calls
   uint16_t  Isolated:1;
   uint16_t  DisableFillColour:1;  // Bitmap fonts set this to true in order to disable colour fills
   uint16_t  ButtonLock:1;
   uint16_t  DisableHitTesting:1;
   uint16_t  ResizeSubscription:1;
   uint16_t  Stroked:1;
   uint16_t  ValidState:1;         // Can be set to false during path generation if the shape is invalid
   uint16_t  RequiresRedraw:1;
   uint16_t  InputSubscriptionsDirty:1 = 0; // InputSubscriptions holds cleared entries awaiting compaction
   uint16_t  InputPointerEvents:4 = uint16_t(VPE::AUTO);
   uint16_t  FillPainted:1 = false;
   uint16_t  StrokePainted:1 = false;
   RC    Dirty;
   // Preserve the base size and the registered field offsets of derived vector classes.
   uint8_t   PaintOrder:3 = 0;
   uint8_t   FillReady:1 = false;  // Storage can outlive the geometry it covers.
   uint8_t   StrokeReady:1 = false;
   uint8_t   TileFill:1 = false;   // Compact rasters charged to the pattern scene.
   uint8_t   TileStroke:1 = false;
   uint8_t   StrokeBounded:1 = false; // The conservative geometry bounds contain the exact stroked outline.

   extVector(objMetaClass *ClassPtr, OBJECTID ObjectID) : objVector(ClassPtr, ObjectID) {
      StrokeOpacity = 1.0;
      FillOpacity   = 1.0;
      Opacity       = 1.0;              // Overall opacity multiplier
      MiterLimit    = 4;                // SVG default is 4;
      LineJoin      = VLJ::MITER; // SVG default is miter
      LineCap       = VLC::BUTT;  // SVG default is butt
      InnerJoin     = VIJ::MITER; // AGG only
      StrokeWidth   = Unit(1); // SVG default is 1, note that an actual stroke colour needs to be defined for this value to actually matter.
      Visibility    = VIS::VISIBLE;
      FillRule      = VFR::NON_ZERO;
      ClipRule      = VFR::NON_ZERO;
      Dirty         = RC::DIRTY;
      TabOrder      = 255;
      ColourSpace   = VCS::INHERIT;
      ValidState    = true;
   }

   ~extVector();

   size_t filter_count() const {
      return Filter ? (Composition ? 1 + Composition->ExtFilters.size() : 1) : 0;
   }

   extVectorFilter * filter_at(size_t Index) const {
      return Index ? Composition->ExtFilters[Index - 1] : Filter;
   }

   ERR filter_error() const {
      return Composition ? Composition->FilterError : ERR::Okay;
   }

   void reset_fill() {
      Fill.reset();
      ExtFill.reset();
      FillPainted = false;
   }

   // Methods

   double fixed_stroke_width();
   void release_tile_rasters();

   inline bool dirty() { return (Dirty & RC::DIRTY) != RC::NIL; }

   inline VPE pointer_events() const { return VPE(InputPointerEvents); }

   // Descendants can restore visibility inside hidden groups and inheriting or SVG viewports.
   bool traverse_when_hidden() {
      return (classID() IS CLASSID::VECTORGROUP) or ((classID() IS CLASSID::VECTORVIEWPORT) and
         ((Visibility IS VIS::INHERIT) or (pointer_events() != VPE::AUTO)));
   }

   inline VectorMatrix * matrices() { return Matrices.empty() ? nullptr : &Matrices.front(); }

   inline const std::array<PAINT_STAGE, 3> & paint_stages() const { return glPaintStages[PaintOrder]; }

   bool has_fill() const {
      return (Fill.Colour.Alpha > 0) or Fill.Gradient or Fill.Image or Fill.Pattern or ExtFill;
   }

   inline bool is_stroked() {
      return (StrokeWidth > 0) and
         ((Stroke.Pattern) or (Stroke.Gradient) or (Stroke.Image) or
          (Stroke.Colour.Alpha * StrokeOpacity * Opacity > 0.001));
   }
};

struct TabOrderedVector {
   bool operator()(const extVector *a, const extVector *b) const;
};

inline bool TabOrderedVector::operator()(const extVector *a, const extVector *b) const {
   if (a->TabOrder == b->TabOrder) return a->UID < b->UID;
   else return a->TabOrder < b->TabOrder;
}

template<int Components> struct float_target {
   float *Data = nullptr; // Float buffer addressed at (0, 0) = (OriginX, OriginY) in scene coordinates.
   int Width = 0;         // Width of the float buffer in pixels.
   int Height = 0;        // Height of the float buffer in pixels.
   int Stride = 0;        // Row stride in floats.
   int OriginX = 0;       // Scene X coordinate of Data[0].
   int OriginY = 0;       // Scene Y coordinate of Data[0].
   TClipRectangle<int> Clip { 0, 0, 0, 0 }; // Local clip rectangle within [0, Width) x [0, Height).
   bool NeedsBackdrop = false;
};

using height_target = float_target<1>;
using hdr_target = float_target<4>; // Straight linear RGBA on return from draw().

struct filter_capture {
   const extVectorFilter *SuppressedFilter;
   extVector *Root; // Draw only this branch under the private viewport.
   ERR Error = ERR::Okay;
   height_target *HeightTarget = nullptr; // Non-null when capturing directly into a SCALAR_F32 float target.
   agg::trans_affine SceneToDevice;       // Uniform scale and translation applied during rasterisation.
   hdr_target *HDRTarget = nullptr;
   bool DeferRootComposition = false;     // Apply the client's opacity and mask to the completed filter instead.
};

// Scene cache for a collection of SVG assets.  See vector_collection.cpp

struct asset_collection {
   std::unordered_map<std::string, OBJECTID> Assets;        // Public definitions, keyed by path and parameters
   std::unordered_multimap<std::string, std::string> Paths; // All available assets, keyed by lower-case basename
   bool Indexed = false;                                    // True if Paths has been populated
};

class extVectorScene : public objVectorScene {
   public:
   using create = kt::Create<extVectorScene>;

   double ActiveVectorX, ActiveVectorY; // X,Y location of the active vector.
   int KeyHandle;                       // Keyboard focus adapter
   int KeyDefaultHandle = 0;
   ankerl::unordered_dense::map<std::string, OBJECTPTR> Defs;
   asset_collection Patterns, Effects;  // Assets loaded from the patterns: and effects: volumes
   std::unordered_set<extVectorViewport *> PendingResizeMsgs;
   std::set<extVector *, TabOrderedVector> KeyboardSubscriptions;
   std::deque<InputEvent> PendingInput; // Input received by scene_input_events() and not yet processed, oldest first
   uint32_t InputGeneration = 0;        // Incremented when input changes pointer state; detects nested dispatch
   std::vector<class InputBoundary> InputBoundaries; // Defined on the fly each time that the scene is rendered.  Used to manage input events and cursor changes.
   ankerl::unordered_dense::map<extVectorViewport *, ankerl::unordered_dense::map<extVector *, FUNCTION>> ResizeSubscriptions;
   OBJECTID ButtonLock;      // The vector currently holding a button lock
   OBJECTID ActiveVector;    // The most recent vector to have received an input movement event.
   OBJECTID LastFocusID;     // The foreground vector that held the focus when the scene last lost it.
   OBJECTID DropTargetID;    // The viewport receiving the drop that is currently being delivered.
   OBJECTID DragHoverID = 0; // Hover target, independently of normal pointer capture.
   double DropX, DropY;      // Drop coordinates relative to DropTargetID, captured before delivery.
   int InputHandle;
   PTC Cursor; // Current cursor image
   // Definitions and effects are permitted to access ShareVersion without a prior object lock.
   std::atomic_uint64_t ShareVersion; // Version of the shared content used by buffered viewports.
   std::atomic_uint64_t FilterSourceRevision { 1 }; // Vector branches and paint definitions captured by SourceFX.
   bool RefreshCursor;
   bool SubtreeDirty; // True if any vector in this scene's tree has been marked dirty since the last completed draw.
   bool ProcessingMessages;
   bool BorderlessSurface;
   bool DropRouting;    // True if the scene is the drop router for its surface.
   uint8_t BufferCount; // Active tally of viewports that are buffered.
   bool InternalNormalMap = false; // Render normal maps in image axes for use by another filter.
   bool RenderingTile = false; // True only while drawing into a pattern bitmap.
   size_t TileRasterBytes = 0; // Allocated sweep tables retained by this pattern's shapes.
   filter_capture *FilterCapture = nullptr; // Set only while drawing the raw content for a filter.
   std::vector<std::shared_ptr<struct filter_chain_buffer>> ChainBuffers; // Idle staging buffers for nested draws
   std::vector<std::unique_ptr<filter_bitmap>> GroupLayers; // Idle layers for translucent groups
   int RenderOriginX = 0, RenderOriginY = 0; // Scene coordinates that map to (0,0) of the target bitmap.

   extVectorScene(objMetaClass *ClassPtr, OBJECTID ObjectID) :
      objVectorScene(ClassPtr, ObjectID), ShareVersion(1), SubtreeDirty(true) {
      Gamma = 1;
      Time = std::numeric_limits<double>::quiet_NaN();
      SampleMethod = VSM::AUTO;
   }

   ~extVectorScene();

   // Returns the rasteriser gamma table for the scene's current Gamma value; one shared LUT serves
   // every rasteriser in the scene.  Returns nullptr for identity gamma, which restores the
   // rasteriser's default shared identity table.

   const int * gamma_table() {
      if (Gamma IS 1.0) return nullptr;
      if (GammaLUTValue != Gamma) {
         agg::rasterizer_scanline_aa<>::build_gamma(GammaLUT, agg::gamma_power(Gamma));
         GammaLUTValue = Gamma;
      }
      return GammaLUT.data();
   }

   private:
   std::array<int, 256> GammaLUT; // Lazily built; valid only when GammaLUTValue matches Gamma
   double GammaLUTValue = 1.0;
};

//********************************************************************************************************************
// NB: Considered a shape (can be transformed).
// Routed through extVector rather than objVectorViewport so that we have visibility of extVector fields.

// The source area (viewbox) of a viewport and the aspect ratio that fits it to the target area.

struct ViewSource {
   double X, Y, Width, Height;
   ARF AspectRatio;
};

class extVectorViewport : public extVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORVIEWPORT;
   static constexpr CSTRING CLASS_NAME = "VectorViewport";
   using create = kt::Create<extVectorViewport>;

   // Exported fields with concrete (direct-access) offsets must remain contiguous at the front in field-array order.
   objBitmap *vpBuffer;
   double vpViewX, vpViewY, vpViewWidth, vpViewHeight;     // Viewbox values determine the area of the SVG content that is being sourced.  These values are always fixed pixel units.
   ARF   vpAspectRatio;
   VOF   vpOverflowX, vpOverflowY;

   FUNCTION vpDragCallback;
   FUNCTION vpDropPrepare;
   Unit vpTargetX, vpTargetY;
   Unit vpTargetWidth, vpTargetHeight;
   Unit vpTargetXO, vpTargetYO; // Target dimensions
   double vpXScale, vpYScale; // Internal scaling for ViewN -to-> TargetN; takes the AspectRatio into consideration.
   double vpFixedWidth, vpFixedHeight; // Fixed pixel position values, relative to parent viewport
   TClipRectangle<double> vpBounds; // Bounding box coordinates relative to (0,0), used for clipping
   double vpAlignX, vpAlignY;
   uint8_t *vpBufferData;
   int vpBufferSize; // Size of the vpBufferData in bytes
   uint64_t vpSeenShareVersion; // Scene ShareVersion that was current when vpBuffer was last rendered.
   double vpBufferPhaseX, vpBufferPhaseY; // Sub-pixel offset of vpBounds when vpBuffer was last rendered.
   VCS vpBufferColourSpace = VCS::INHERIT; // Colour space inherited by the buffer's content when last rendered.
   std::unique_ptr<std::vector<class InputBoundary>> vpInputBounds; // Cached boundaries for buffered viewports; allocated on first use only.
   std::unique_ptr<ClipMaskCache> vpBoundaryClipCache;
   extVectorClip *vpClipOwner;
   bool  vpClip; // Viewport requires non-rectangular clipping, e.g. because it is rotated or sheared.
   uint8_t vpClipConfiguring:1;
   uint8_t vpDragging:1;
   uint8_t vpDropTarget:1; // True if the viewport is registered to receive drag and drop operations.
   uint8_t vpBuffered:1; // True if the client requested that the viewport is buffered.
   uint8_t vpRefreshBuffer:1;
   // Render-time content scale (target units per content unit) derived by a VectorPattern when its client has not
   // configured a viewbox.  It replaces the viewbox and aspect ratio during path generation, but is never reported as
   // the viewport's configuration.
   std::optional<std::array<double, 2>> vpDerivedScale;

   extVectorViewport(objMetaClass *ClassPtr, OBJECTID ObjectID) : extVector(ClassPtr, ObjectID) {
      vpClipOwner = nullptr;
      vpClipConfiguring = false;
      vpSeenShareVersion = 0;
      vpAspectRatio = ARF::MEET|ARF::X_MID|ARF::Y_MID;
      vpOverflowX   = VOF::VISIBLE;
      vpOverflowY   = VOF::VISIBLE;

      // NB: vpTargetWidth and vpTargetHeight are not set to a default because we need to know if the client has
      // intentionally avoided setting the viewport and/or viewbox dimensions (which typically means that the viewport
      // will expand to fit the parent).
   }

   ~extVectorViewport();
};

inline static double unit_to_fixed(const Unit &Value, double ParentSize)
{
   return Value.scaled() ? (double(Value) * ParentSize) : double(Value);
}

// NB: If XOffset is defined without X then layout routines will presume X to be zero, effectively meaning XOffset is
// always treatable as a width value.

inline static bool viewport_has_target_width(const extVectorViewport *View)
{
   return View->vpTargetWidth.defined() or View->vpTargetXO.defined();
}

inline static bool viewport_has_target_height(const extVectorViewport *View)
{
   return View->vpTargetHeight.defined() or View->vpTargetYO.defined();
}

// Returns the source area that is in effect for rendering.  A derived pattern scale takes precedence over the
// configured viewbox and is expressed as a source area that is stretched to the viewport's fixed size.

inline static ViewSource viewport_source(const extVectorViewport *View)
{
   if (View->vpDerivedScale) {
      auto &scale = *View->vpDerivedScale;
      return { 0, 0, View->vpFixedWidth / scale[0], View->vpFixedHeight / scale[1], ARF::NONE };
   }
   return { View->vpViewX, View->vpViewY, View->vpViewWidth, View->vpViewHeight, View->vpAspectRatio };
}

inline static double viewport_coordinate_width(const extVectorViewport *View)
{
   if (auto width = viewport_source(View).Width; width > 0) return width;
   else return View->vpFixedWidth;
}

inline static double viewport_coordinate_height(const extVectorViewport *View)
{
   if (auto height = viewport_source(View).Height; height > 0) return height;
   else return View->vpFixedHeight;
}

//********************************************************************************************************************

// SVG retains the fractional entries of mixed displacement lists across viewport changes.  Keep this shared
// prefix separate from VectorText's private font, shaping and editing state.

class extVectorTextBase : public extVector {
   public:
   using extVector::extVector;

   std::vector<std::pair<size_t, double>> txRelativeDX, txRelativeDY;
};

//********************************************************************************************************************

class extVectorPolygon : public extVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORPOLYGON;
   static constexpr CSTRING CLASS_NAME = "VectorPolygon";
   using create = kt::Create<extVectorPolygon>;

   std::vector<VectorPoint> Points;
   bool Closed:1;      // Polygons are closed (TRUE) and Polylines are open (FALSE)

   extVectorPolygon(objMetaClass *ClassPtr, OBJECTID ObjectID);
};

// Subpath boundaries within the resampled PathMorph point arrays.

struct MorphSubpath {
   size_t Offset;
   size_t Count;
   bool   Closed;
};

// Morph state for a VectorPath, allocated on demand by LoadTargetPath().

struct PathMorph {
   agg::path_storage TargetPath;         // Raw snapshot of the loaded target path
   std::vector<agg::point_d> Source;     // Flattened, arc-length-resampled source vertices
   std::vector<agg::point_d> Target;     // Flattened, arc-length-resampled target vertices (same size as Source)
   std::vector<MorphSubpath> Subpaths;   // Subpath boundaries and open/closed flags
   TClipRectangle<double> TargetBounds;  // Exact bounds of TargetPath, for the Position == 1.0 fast path
   std::array<double, 4> Placement = {}; // Source placement (sx, sy, tx, ty) at which Source was generated
   uint32_t SourceRevision = 0;          // UnplacedRevision at which Source was generated
   double Scale = 0.0;                   // Transform.scale() at which Source/Target were generated
   MORPH  Flags = MORPH::NIL;            // Options passed to LoadTargetPath()
   bool   CacheDirty = true;             // Invalidated on source/placement/target/scale changes; not on Position
   bool   Valid = false;                 // False if the last cache build failed compatibility checks
};

class extVectorPath : public extVector, public SceneDef {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORPATH;
   static constexpr CSTRING CLASS_NAME = "VectorPath";
   using create = kt::Create<extVectorPath>;

   std::vector<PathCommand> Commands;
   agg::path_storage UnplacedPath; // Cached conversion of Commands, prior to (X,Y) placement
   TClipRectangle<double> UnplacedBounds;
   Unit pX, pY;
   Unit pXOffset, pYOffset; // Optional right/bottom placement, measured inward from the parent's edges
   Unit pWidth, pHeight; // Optional size constraint applied to the generated path, prior to (X,Y) placement
   PCO CoordinateDependencies = PCO::NIL; // Combined PCO bits; refreshed whenever CommandsChanged is set
   double ReferenceWidth = 0, ReferenceHeight = 0;
   bool CommandsChanged = true; // Invalidates UnplacedPath whenever Commands is modified
   uint32_t UnplacedRevision = 0; // Incremented whenever UnplacedPath is regenerated
   std::unique_ptr<PathMorph> Morph; // Null unless a target path has been loaded with LoadTargetPath()
   double MorphPosition = 0.0; // Interpolation factor between the source (0.0) and target (1.0) paths

   extVectorPath(objMetaClass *ClassPtr, OBJECTID ObjectID);
};

class extVectorRectangle : public extVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORRECTANGLE;
   static constexpr CSTRING CLASS_NAME = "VectorRectangle";
   using create = kt::Create<extVectorRectangle>;

   struct coord { Unit x, y; };
   Unit rX, rY, rWidth, rHeight, rXOffset, rYOffset;
   std::array<coord, 4> rRound = {};
   bool   rFullControl = false; // Full control of rounding values enabled

   extVectorRectangle(objMetaClass *ClassPtr, OBJECTID ObjectID);
};

//********************************************************************************************************************

class GradientColours {
   public:
      GradientColours(const kt::vector<GradientStop> &, VCS, GCI, GHM, double, double, double = 1.0, GEZ = GEZ::LINEAR);
      GradientColours(const std::array<FRGB, 256> &, double, double = 1.0, GEZ = GEZ::LINEAR);
      GRADIENT_TABLE table;

      static double ease(GEZ Easing, double Value) { return gez_ease(Easing, Value); }
};

//********************************************************************************************************************

class extVectorClip : public objVectorClip, public SceneDef {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORCLIP;
   static constexpr CSTRING CLASS_NAME = "VectorClip";
   using create = kt::Create<extVectorClip>;

   extVectorClip(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : objVectorClip(ClassPtr, ObjectID) {
      Units  = VUNIT::USERSPACE; // SVG default is userSpaceOnUse
      ContentVersion = 1;
   }

   ~extVectorClip();

   TClipRectangle<double> Bounds;
   OBJECTID ViewportID;
   uint64_t ContentVersion;
};

//********************************************************************************************************************
// ClipMask requires its own lazy invalidation because the cached mask must be discarded with the link.

inline void validate_clip_mask(extVector *Vector)
{
   if ((Vector->ClipMask) and (Vector->ClipMask->terminating())) {
      Vector->ClipMask->unpinWeak();
      Vector->ClipMask = nullptr;
      Vector->ClipCache.reset();
   }
}

//********************************************************************************************************************

template <class T> void next_value(T &Value)
{
   while ((*Value) and ((*Value <= 0x20) or (*Value IS ',') or (*Value IS '(') or (*Value IS ')'))) Value++;
}

//********************************************************************************************************************

extern CSTRING get_name(OBJECTPTR);
extern ERR read_numseq(CSTRING &, std::initializer_list<double *>);
extern ERR read_numseq(std::string_view &, std::initializer_list<double *>);
extern double read_unit(CSTRING &, bool &);
extern void next_value(std::string_view &);
extern bool read_transform_unit(std::string_view &, double &);
extern ERR init_colour(void);
extern ERR init_gradient(void);
extern ERR init_image(void);
extern ERR init_lighting(void);
extern ERR init_pattern(void);
extern ERR init_transition(void);
extern ERR init_vectorscene(void);

extern void apply_parent_transforms(extVector *, agg::trans_affine &);
extern void apply_transition(extVectorTransition *, double, agg::trans_affine &);
extern void apply_transition_xy(extVectorTransition *, double, double *, double *);
extern void calc_aspectratio(CSTRING, ARF, double, double, double, double, double &X, double &Y, double &, double &);
extern void prepare_pattern(extVectorPattern *, double, double, double);
extern ERR render_pattern(extVectorPattern *, BLM = BLM::AUTO);
extern void calc_full_boundary(extVector *, TClipRectangle<double> &, bool IncludeSiblings = true, bool IncludeTransforms = true, bool IncludeStrokes = false);
extern void calc_local_boundary(extVector *, TClipRectangle<double> &);
extern ERR convert_to_aggpath(extVectorPath *, std::vector<PathCommand> &, agg::path_storage &);
extern void debug_tree(extVector *, int &);
extern void gen_vector_path(extVector *);
extern void build_raster(extVector &, PAINT_STAGE, agg::rasterizer_scanline_aa<> &, const agg::trans_affine &);
extern agg::rasterizer_scanline_aa<> * cache_raster(extVector &, PAINT_STAGE);
extern void gen_vector_tree(extVector *);
extern GRADIENT_TABLE * get_gradient_table(extPainter &, double);
extern ERR read_path(std::vector<PathCommand> &, std::string_view, bool EdgeOffsets);
extern ERR resolve_database_effect(extVectorScene *, std::string_view, OBJECTPTR &);
extern ERR resolve_database_paint(extVectorScene *, std::string_view, OBJECTPTR &, std::string &);
extern bool valid_path_commands(std::span<const PathCommand>);
extern ERR scene_input_events(const InputEvent *, int);
extern void send_feedback(extVector *, FM, OBJECTPTR = nullptr);
extern void apply_focus(extVectorScene *, extVector *);

extern void render_scene_from_viewport(extVectorScene *, objBitmap *, objVectorViewport *);

extern const FieldDef clAspectRatio[];
extern std::recursive_mutex glVectorFocusLock;
extern std::vector<extVector *> glVectorFocusList; // The first reference is the most foreground object with the focus
ERR route_vector_key(const evKey *, APTR);

//********************************************************************************************************************
// Generic function for setting the clip region of an AGG rasterizer

template<class T = int> void set_raster_rect_path(agg::rasterizer_scanline_aa<> &Raster, T X, T Y, T Width, T Height)
{
   if (Width < 0) Width = 0;
   if (Height < 0) Height = 0;

   agg::path_storage clip;
   clip.move_to(X, Y);
   clip.line_to(X+Width, Y);
   clip.line_to(X+Width, Y+Height);
   clip.line_to(X, Y+Height);
   clip.close_polygon();

   Raster.reset();
   Raster.add_path(clip);
}

//********************************************************************************************************************

template<class VertexSource, class T = double>
TClipRectangle<T> get_bounds(VertexSource &vs, const unsigned path_id = 0)
{
   TClipRectangle<T> rect;
   bounding_rect_single(vs, path_id, &rect.left, &rect.top, &rect.right, &rect.bottom);
   return rect;
}

//********************************************************************************************************************
// Reports a change to the shared content of a scene.  Effects and other collection assets are defined in a private
// scene that belongs to the scene of their clients, so the change is also reported to each scene that encloses it.

inline static void share_modified(extVectorScene *Scene, bool SourceContent = false)
{
   while (Scene) {
      if (Scene->HostScene) {
         if (SourceContent) Scene->FilterSourceRevision++;
         Scene = (extVectorScene *)Scene->HostScene;
      }
      if (SourceContent) Scene->FilterSourceRevision++;
      Scene->ShareVersion++;

      if (Scene->collecting()) break;
      auto owner = Scene->Owner;
      Scene = (owner and (owner->classID() IS CLASSID::VECTORSCENE)) ? (extVectorScene *)owner : nullptr;
   }
}

//********************************************************************************************************************
// If a scene contains buffered viewports, they must be marked for refresh when the state of one or more of their
// children is changed.

inline static void invalidate_filter_source_clients(extVectorScene *Scene)
{
   share_modified(Scene, true);
}

static void mark_buffers_for_refresh(extVector *Vector, bool NotifyFilterSources = true)
{
   auto scene = (extVectorScene *)Vector->Scene;

   // A pattern can itself be a definition of another pattern scene.  Propagate the first edit
   // through enclosing tiles and invalidate buffered consumers once, even for a colour-only change.
   for (auto current = scene; current and (not current->SubtreeDirty); ) {
      current->SubtreeDirty = true;
      auto owner = current->Owner;
      if ((not owner) or (owner->classID() != CLASSID::VECTORPATTERN) or owner->collecting()) break;
      auto pattern = (extVectorPattern *)owner;
      if ((pattern->Scene != current) or pattern->Configuring) break;
      pattern->modified();
      current = pattern->HostScene;
   }

   bool source_changed = false;
   for (auto node=Vector; node; ) {
      node->ClipCache.reset();
      source_changed |= node->FilterSourceRefs != 0;

      if ((!node->Parent) or (node->Parent->Class->BaseClassID != CLASSID::VECTOR)) break;
      node = (extVector *)node->Parent;
   }

   if (NotifyFilterSources and scene and source_changed) invalidate_filter_source_clients(scene);

   if (extVectorViewport *parent_view = (Vector->classID() IS CLASSID::VECTORVIEWPORT) ?
      (extVectorViewport *)Vector : Vector->ParentView) {

      while (parent_view) {
         if ((parent_view->vpClipOwner) and
             ((Vector->classID() != CLASSID::VECTORVIEWPORT) or (!parent_view->vpClipConfiguring))) {
            parent_view->vpClipOwner->ContentVersion++;
            parent_view->vpClipOwner->modified();
            break;
         }

         parent_view = parent_view->ParentView;
      }
   }

   if ((Vector->Scene) and (!((extVectorScene *)Vector->Scene)->BufferCount)) return;

   extVectorViewport *parent_view;

   if (Vector->classID() IS CLASSID::VECTORVIEWPORT) parent_view = (extVectorViewport *)Vector;
   else parent_view = ((extVector *)Vector)->ParentView;

   while (parent_view) {
      if (parent_view->vpBuffered) {
         parent_view->vpRefreshBuffer = true;
      }

      parent_view = parent_view->ParentView;
   }
}

//********************************************************************************************************************
// Input boundaries are generated during scene drawing.  If their source state changes without a visual path change,
// buffered parent viewports still need to redraw once so that their cached input-boundary list stays current.

inline static bool has_input_subscriptions(const extVector *Vector)
{
   if (not Vector->InputSubscriptions) return false;
   return std::ranges::any_of(*Vector->InputSubscriptions, [](const InputSubscription &Sub) {
      return Sub.Callback.defined();
   });
}

inline static bool has_input_boundary(const extVector *Vector)
{
   // PTC::DEFAULT is an explicit choice that overrides the cursor of a vector behind this one.
   return has_input_subscriptions(Vector) or (Vector->Cursor != PTC::NIL);
}

inline static bool needs_text_pointer_cells(const extVector *Vector)
{
   return (Vector->Class->ClassID IS CLASSID::VECTORTEXT) and
      (Vector->pointer_events() != VPE::AUTO) and has_input_boundary(Vector);
}

inline static void update_input_subscription_state(extVector *Vector)
{
   JTYPE mask = JTYPE::NIL;
   if (Vector->InputSubscriptions) {
      for (auto &sub : *Vector->InputSubscriptions) mask |= sub.Mask;
   }

   Vector->InputMask = mask;
}

inline static void mark_input_boundary_dirty(extVector *Vector)
{
   mark_buffers_for_refresh(Vector);
   if (Vector->Scene) ((extVectorScene *)Vector->Scene)->RefreshCursor = true;
}

//********************************************************************************************************************
// Remove an input subscription.  While send_input_events() is traversing the list, the entry is cleared rather than
// erased so that the positions of the remaining entries stay fixed.  The dispatcher compacts the list once the
// outermost traversal has finished.  Call update_input_subscription_state() and mark_input_boundary_dirty() after
// all removals are complete.

inline static void remove_input_subscription(extVector *Vector, size_t Index)
{
   auto &subscriptions = *Vector->InputSubscriptions;
   release_callback(subscriptions[Index].Callback); // Leaves the callback undefined
   if (Vector->InputDispatchDepth) {
      subscriptions[Index].Mask = JTYPE::NIL;
      Vector->InputSubscriptionsDirty = true;
   }
   else subscriptions.erase(subscriptions.begin() + Index);
}

inline static void compact_input_subscriptions(extVector *Vector)
{
   if ((Vector->InputDispatchDepth) or (not Vector->InputSubscriptionsDirty)) return;
   Vector->InputSubscriptionsDirty = false;
   std::erase_if(*Vector->InputSubscriptions, [](const InputSubscription &Sub) { return not Sub.Callback.defined(); });
}

//********************************************************************************************************************
// Mark a vector and all its children as needing some form of recomputation.

inline static void mark_children(extVector *Vector, const RC Flags)
{
   ((extVector *)Vector)->Dirty |= Flags;
   for (auto node=(extVector *)Vector->Child; node; node=(extVector *)node->Next) {
      if ((node->Dirty & Flags) != Flags) mark_children(node, Flags);
   }
}

inline static void mark_dirty(objVector *Vector, RC Flags)
{
   mark_buffers_for_refresh((extVector *)Vector);

   mark_children((extVector *)Vector, Flags);
}

inline static void filter_modified(extVectorFilter *Filter)
{
   if (Filter->initialised()) share_modified(Filter->Scene);
}

//********************************************************************************************************************
// Reports a change to an initialised filter or effect that its clients cannot observe, such as a light moved by
// LightingFX.SetLight().  Filters are shared definitions, so the share version of the scene that hosts them is bumped
// and buffered viewports redraw the filter's clients.  Field setters call these; writes made by the renderer during a
// draw do not.

inline static void effect_modified(extFilterEffect *Effect)
{
   Effect->EditRevision++;
   if (Effect->initialised()) share_modified(Effect->Filter->Scene);
}

//********************************************************************************************************************

// Accepts agg::path_storage or agg::rasterizer_scanline_aa as the first argument.

template <class T> void basic_path(T &Target, double X1, double Y1, double X2, double Y2)
{
   Target.move_to(X1, Y1);
   Target.line_to(X2, Y1);
   Target.line_to(X2, Y2);
   Target.line_to(X1, Y2);
   Target.close_polygon();
}

//********************************************************************************************************************
// A morphing VectorPath is tessellated at its display scale.  Transform changes do not normally regenerate the base
// path, so this returns true if the scale has drifted enough from the morph cache to warrant regeneration.  The
// threshold matches the check in the VectorPath generate_path().

inline static bool morph_needs_rescale(const extVectorPath *Vector)
{
   if ((not Vector->Morph) or (Vector->MorphPosition IS 0.0) or (Vector->MorphPosition IS 1.0)) return false;
   const double cache_scale = Vector->Morph->Scale;
   if (cache_scale <= 0.0) return false; // The cache has not been built yet
   const double scale = std::max(Vector->Transform.scale(), 0.01);
   return std::abs(scale - cache_scale) > cache_scale * 0.1;
}

//********************************************************************************************************************
// Call reset_path() when the shape of the vector requires recalculation.

inline static void reset_path(objVector *Vector)
{
   ((extVector *)Vector)->Dirty |= RC::BASE_PATH;
   mark_dirty(Vector, RC::FINAL_PATH);
}

//********************************************************************************************************************
// Call reset_final_path() when the base path is still valid and the vector is affected by a transform or coordinate
// translation.

inline static void reset_final_path(objVector *Vector)
{
   mark_dirty(Vector, RC::FINAL_PATH);
}

//********************************************************************************************************************

template <class T>
inline static void apply_transforms(const T &Vector, agg::trans_affine &AGGTransform)
{
   // extVector-derived shapes store their transforms in a std::list (Matrices); gradients and patterns use a
   // contiguous kt::vector (Matrices).  Both are range-iterable, so the storage is selected at compile time.

   auto &store = [&]() -> auto & {
      if constexpr (requires { Vector.Matrices; }) return Vector.Matrices;
      else return Vector.Matrices;
   }();

   for (auto &t : store) {
      AGGTransform.multiply(t.ScaleX, t.ShearY, t.ShearX, t.ScaleY, t.TranslateX, t.TranslateY);
   }
}

//********************************************************************************************************************

#include "pixfmt.h"

namespace agg {

// A replacement for agg::render_scanlines_aa() that clips each span to the clip box of the renderer before the span
// generator is called.  AGG generates colours for the full length of each span and leaves clipping to
// blend_color_hspan(), which is expensive for interpolated image fills: a path that extends far beyond the visible
// area (e.g. a zoomed image) would otherwise be sampled in full.

template <class Scanline, class SpanAllocator, class SpanGenerator>
static void render_scanlines_clipped(agg::rasterizer_scanline_aa<> &Raster, Scanline &Input,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase, SpanAllocator &Allocator, SpanGenerator &Generator)
{
   if (not Raster.rewind_scanlines()) return;

   const auto &clip = RenderBase.clip_box();
   if ((clip.x2 < clip.x1) or (clip.y2 < clip.y1)) return;

   Input.reset(Raster.min_x(), Raster.max_x());
   Generator.prepare();

   while (Raster.sweep_scanline(Input)) {
      const int y = Input.y();
      if ((y < clip.y1) or (y > clip.y2)) continue;

      auto span = Input.begin();
      for (unsigned num_spans = Input.num_spans(); num_spans > 0; num_spans--, ++span) {
         const bool solid = span->len < 0; // A solid span has a single cover value
         int x = span->x;
         int len = solid ? -span->len : span->len;
         auto covers = span->covers;

         if (x < clip.x1) {
            const int skip = clip.x1 - x;
            if (skip >= len) continue;
            x = clip.x1;
            len -= skip;
            if (not solid) covers += skip;
         }

         if (x + len - 1 > clip.x2) len = clip.x2 - x + 1;
         if (len <= 0) continue;

         auto colours = Allocator.allocate(len);
         Generator.generate(colours, x, y, len);
         RenderBase.blend_color_hspan(x, y, len, colours, solid ? nullptr : covers, *covers);
      }
   }
}

// This template function is a customised caller into AGG's drawing process.
//
// U: Must be a scanline class or derivative; e.g. agg::scanline_u8
// RenderBase: The target bitmap.  Use the clip_box() method to limit the drawing region.
// Raster: Chooses the algorithm used to rasterise the vector path (affects AA, outlining etc).  Also configures the
//   filling rule, gamma and related drawing options.

template <class T, class U> static void drawBitmapRender(U &Input,
   agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::rasterizer_scanline_aa<> &Raster,
   T &spangen, double Opacity = 1.0)
{
   class spanconv_image {
      public:
         spanconv_image(double Alpha) : alpha(Alpha) { }

         void prepare() { }

         void generate(agg::rgba8 *span, int x, int y, unsigned len) const {
            do {
               span->a = span->a * alpha;
               ++span;
            } while(--len);
         }

      private:
         double alpha;
   };

   agg::span_allocator<agg::rgba8> spanalloc;

   // Refer to pixfmt_psl::blend_color_hspan() if you're looking for the code that does the actual drawing.

   if (Opacity < 1.0) {
      spanconv_image sci(Opacity);
      agg::span_converter<T, spanconv_image> sc(spangen, sci);
      render_scanlines_clipped(Raster, Input, RenderBase, spanalloc, sc);
   }
   else render_scanlines_clipped(Raster, Input, RenderBase, spanalloc, spangen);
};

//********************************************************************************************************************

template <class T> static void renderSolidBitmap(agg::renderer_base<agg::pixfmt_psl> &RenderBase,
   agg::rasterizer_scanline_aa<> &Raster, T &spangen, double Opacity = 1.0)
{
   class spanconv_image { // Only used if Opacity < 1.0
      public:
         spanconv_image(double Alpha) : alpha(Alpha) { }

         void prepare() { }

         void generate(agg::rgba8 *span, int x, int y, unsigned len) const {
            do {
               span->a = span->a * alpha;
               ++span;
            } while(--len);
         }

      private:
         double alpha;
   };

   agg::span_allocator<agg::rgba8> spanalloc;
   agg::scanline_u8 scanline;

   if (Opacity < 1.0) {
      spanconv_image sci(Opacity);
      agg::span_converter<T, spanconv_image> sc(spangen, sci);
      agg::render_scanlines_aa_noblend(Raster, scanline, RenderBase, spanalloc, sc);
   }
   else agg::render_scanlines_aa_noblend(Raster, scanline, RenderBase, spanalloc, spangen);
};

//********************************************************************************************************************
// This class is used for clipped images (no tiling)

template<class Source> class span_once // Based on span_pattern_rgba
{
private:
   span_once() {}
public:
   typedef typename agg::rgba8::value_type value_type;
   typedef agg::rgba8 color_type;

   span_once(Source & src, int offset_x, int offset_y) :
       m_src(&src), m_offset_x(offset_x), m_offset_y(offset_y)
   {
      m_bk_buf[0] = m_bk_buf[1] = m_bk_buf[2] = m_bk_buf[3] = 0;
   }

   void prepare() {}

   void generate(agg::rgba8 *s, int x, int y, unsigned len) {
      x += m_offset_x;
      y += m_offset_y;
      const value_type* p = (const value_type*)span(x, y, len);
      do {
         s->r = p[m_src->mPixelOrder.Red];
         s->g = p[m_src->mPixelOrder.Green];
         s->b = p[m_src->mPixelOrder.Blue];
         s->a = p[m_src->mPixelOrder.Alpha];
         p = (const value_type*)next_x();
         ++s;
      } while(--len);
   }

   int8u * span(int x, int y, unsigned len) {
      m_x = m_x0 = x;
      m_y = y;
      if ((y >= 0) and (y < m_src->mHeight) and (x >= 0) and (x+(int)len <= m_src->mWidth)) {
         return m_pix_ptr = m_src->row_ptr(y) + (x * m_src->mBytesPerPixel);
      }
      m_pix_ptr = 0;
      if ((m_y >= 0) and (m_y < m_src->mHeight) and (m_x >= 0) and (m_x < m_src->mWidth)) {
         return m_src->row_ptr(m_y) + (m_x * m_src->mBytesPerPixel);
      }
      return m_bk_buf;
   }

   int8u * next_x() {
      if (m_pix_ptr) return m_pix_ptr += m_src->mBytesPerPixel;
      ++m_x;
      if ((m_y >= 0) and (m_y < m_src->mHeight) and (m_x >= 0) and (m_x < m_src->mWidth)) {
         return m_src->row_ptr(m_y) + (m_x * m_src->mBytesPerPixel);
      }
      return m_bk_buf;
  }

   int8u * next_y() {
      ++m_y;
      m_x = m_x0;
      if (m_pix_ptr and m_y >= 0 and m_y < int(m_src->height())) {
         return m_pix_ptr = m_src->row_ptr(m_y) + (m_x * m_src->mBytesPerPixel);
      }
      m_pix_ptr = 0;
      if ((m_y >= 0) and (m_y < m_src->mHeight) and (m_x >= 0) and (m_x < m_src->mWidth)) {
         return m_src->row_ptr(m_y) + (m_x * m_src->mBytesPerPixel);
      }
      return m_bk_buf;
   }

   Source *m_src;

private:
   int m_offset_x;
   int m_offset_y;
   uint8_t m_bk_buf[4];
   int m_x, m_x0, m_y;
   uint8_t *m_pix_ptr;
};

//********************************************************************************************************************
// Reads the source with its edge pixels extended indefinitely, so that filter taps beyond the image repeat the
// nearest edge pixel instead of mixing in transparent black.  The extent of the image must be defined by the caller's
// geometry.

template<class Source> class span_clamp
{
private:
   span_clamp() {}
public:
   typedef typename agg::rgba8::value_type value_type;
   typedef agg::rgba8 color_type;

   span_clamp(Source &Src) : m_src(&Src) { }

   void prepare() {}

   int8u * span(int X, int Y, unsigned Len) {
      m_x = m_x0 = X;
      m_y = Y;
      return pixel();
   }

   int8u * next_x() {
      ++m_x;
      return pixel();
   }

   int8u * next_y() {
      ++m_y;
      m_x = m_x0;
      return pixel();
   }

   Source *m_src;

private:
   int m_x, m_x0, m_y;

   int8u * pixel() const {
      const int x = std::clamp(m_x, 0, int(m_src->mWidth) - 1);
      const int y = std::clamp(m_y, 0, int(m_src->mHeight) - 1);
      return m_src->row_ptr(y) + (x * m_src->mBytesPerPixel);
   }
};

} // namespace

class SimpleVector {
public:
   agg::path_storage mPath;
   agg::renderer_base<agg::pixfmt_psl> mRenderer;
   agg::rasterizer_scanline_aa<> mRaster; // For rendering the scene.  Stores a copy of the path, and other values.

   SimpleVector() { }

   // Refer to scene_draw.cpp for DrawPath()
   void DrawPath(objBitmap *, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle);
};

//********************************************************************************************************************
// Retrieve the width/height of a vector's nearest viewport or scene object, taking account of scaled dimensions
// and offsets.
//
// These functions expect to be called during path generation via gen_vector_path().  If this is not the case, ensure
// that Dirty field markers are cleared beforehand.

inline static double get_parent_width(const objVector *Vector)
{
   auto eVector = (const extVector *)Vector;
   if (auto view = (extVectorViewport *)eVector->ParentView) {
      return viewport_coordinate_width(view);
   }
   else if (eVector->Scene) return eVector->Scene->PageWidth;
   else return 0;
}

inline static double get_parent_height(const objVector *Vector)
{
   auto eVector = (const extVector *)Vector;
   if (auto view = (extVectorViewport *)eVector->ParentView) {
      return viewport_coordinate_height(view);
   }
   else if (eVector->Scene) return eVector->Scene->PageHeight;
   else return 0;
}

template <class T> inline static double get_parent_diagonal(T *Vector)
{
   double a = std::abs(get_parent_width(Vector));
   double b = std::abs(get_parent_height(Vector));
   if (a > b) std::swap(a, b);
   return b + 0.428 * a * a / b; // Error level of ~1.04%
   //return std::sqrt((a * a) + (b * b)); // Full accuracy
}

inline static double dist(double X1, double Y1, double X2, double Y2)
{
   double a = std::abs(X2 - X1);
   double b = std::abs(Y2 - Y1);
   if (a > b) std::swap(a, b);
   return b + 0.428 * a * a / b; // Error level of ~1.04%
   //return std::sqrt((a * a) + (b * b)); // Full accuracy
}

// This SVG formula returns the multiplier that is used for computing relative length values within a viewport.
// Typically needed when computing things like radius values.

inline static double svg_diag(double Width, double Height)
{
   return sqrt((Width * Width) + (Height * Height)) / SQRT2;
}

//********************************************************************************************************************

static constexpr double int26p6_to_dbl(int p) { return double(p) * (1.0 / 64.0); }
static constexpr int dbl_to_int26p6(double p) { return int(p * 64.0); }

//********************************************************************************************************************

inline double fast_inv_sqrt(double x) {
    auto y = std::bit_cast<double>(0x5fe6eb50c7b537a9ULL - (std::bit_cast<uint64_t>(x) >> 1)); // Magic number
    y *= 1.5 - (x * 0.5 * y * y);    // One Newton-Raphson iteration
    y *= 1.5 - (x * 0.5 * y * y);    // Second iteration for better accuracy
    return y;
}

//********************************************************************************************************************
// Scene-wide lighting, implemented in scene/lighting.cpp.  The Filter module reads the configuration directly for the
// LightingFX effects that opt into it.

#include "../link/lighting_record.h"

class extVectorLighting : public objVectorLighting {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORLIGHTING;
   static constexpr CSTRING CLASS_NAME = "VectorLighting";
   using create = kt::Create<extVectorLighting>;

   extVectorScene *Scene = nullptr;   // The owning scene, permanently bound on initialisation
   std::vector<light_record> Lights;  // Configured lights in order; empty if there are none
   FRGB   Colour = { 1, 1, 1, 1 };       // Default colour of lights that do not set LOF::COLOUR
   FRGB   LinearColour = { 1, 1, 1, 1 }; // Colour in linear RGB
   FRGB   Ambient = { 0, 0, 0, 0 };      // Ambient light, scaled by its alpha
   double Intensity = 1.0;               // Intensity of the first light, given to the next light to be configured
   VUNIT  Units = VUNIT::USERSPACE;      // Coordinate space of point and spot lights
   bool   Configured = false;            // True once a light method has been called, including ClearLights()
   bool   AmbientConfigured = false;     // True if Ambient overrides the ambient light of effects

   // Environment.  At most one source is active: a client bitmap (MatcapPinned), a bitmap owned by MatcapSource, or
   // the HDR pixels of an SVG document in MatcapHDR.

   objBitmap *Matcap = nullptr;          // Matcap image, from MatcapSource or the client
   OBJECTPTR MatcapSource = nullptr;     // Owns Matcap if it was loaded from MatcapPath
   std::unique_ptr<float[]> MatcapHDR;   // Straight linear RGBA of an HDR environment
   int    MatcapWidth = 0, MatcapHeight = 0; // Dimensions of MatcapHDR
   std::string MatcapPath;
   std::string MatcapRef;                // Document-relative reference to MatcapPath, supplied by the SVG parser
   bool   MatcapPinned = false;          // True if Matcap is a client bitmap that holds our strong pin
   std::atomic_bool MatcapExposed = false; // Reading the loaded bitmap gives the client access to change it
   MTC    MatcapMode = MTC::REFLECT;
   MTP    MatcapProjection = MTP::SPHERE;
   double MatcapAxisX = 0, MatcapAxisY = 1, MatcapAxisZ = 0;
   double MatcapBrightness = 1.0, MatcapSaturation = 1.0, MatcapRotation = 0;

   std::atomic_uint64_t EditRevision { 1 }; // Incremented by every change to the lighting
   uint64_t EnvDataRevision = 1;            // Incremented only when the pixels of the environment change

   // Data prepared from the environment by the Filter module, such as a prefiltered pyramid.  It is shared by every
   // effect in the scene and released by EnvCacheFree() when the environment changes.

   std::mutex EnvCacheMutex; // Serialises cache creation and use across concurrent filter draws
   void *EnvCache = nullptr;
   void (*EnvCacheFree)(void *) = nullptr;

   extVectorLighting(objMetaClass *ClassPtr, OBJECTID ObjectID) noexcept : objVectorLighting(ClassPtr, ObjectID) { }
   ~extVectorLighting();

   void release_env_cache();
   void release_matcap();
};

//********************************************************************************************************************

inline static void save_bitmap(objBitmap *Bitmap, const std::string Name)
{
   std::string path = "temp:bmp_" + Name + ".png";

   auto pic = objImage::create {
      fl::Width(Bitmap->Clip.Right - Bitmap->Clip.Left),
      fl::Height(Bitmap->Clip.Bottom - Bitmap->Clip.Top),
      fl::BitsPerPixel(32),
      fl::Flags(PCF::FORCE_ALPHA_32|PCF::NEW),
      fl::Path(path),
      fl::ColourSpace(Bitmap->ColourSpace) };

   if (pic.ok()) {
      gfx::CopyArea(Bitmap, pic->Bitmap, BAF::NIL, Bitmap->Clip.Left, Bitmap->Clip.Top, pic->Bitmap->Width, pic->Bitmap->Height, 0, 0);
      pic->saveImage(nullptr);
   }
}

// Raw-copy version of save_bitmap()

inline static void save_bitmap(std::string Name, uint8_t *Data, int Width, int Height, int BPP = 32)
{
   std::string path = "temp:raw_" + Name + ".png";

   auto pic = objImage::create {
      fl::Width(Width),
      fl::Height(Height),
      fl::BitsPerPixel(BPP),
      fl::Flags((BPP IS 32 ? PCF::FORCE_ALPHA_32 : PCF::NIL)|PCF::NEW),
      fl::Path(path)
   };

   if (pic.ok()) {
      auto &bmp = pic->Bitmap;
      if (BPP IS 8) {
         for (int i=0; i < bmp->Palette->AmtColours; i++) {
            bmp->Palette->Col[i] = { uint8_t(i), uint8_t(i), uint8_t(i), 255 };
         }
      }

      const int byte_width = Width * bmp->BytesPerPixel;
      uint8_t *out = bmp->Data;
      for (int y=0; y < Height; y++) {
         copymem(Data, out, byte_width);
         out  += bmp->LineWidth;
         Data += Width * bmp->BytesPerPixel;
      }
      pic->saveImage(nullptr);
   }
}

//********************************************************************************************************************
// Find the first parent of the targeted vector.  Returns nullptr if no valid parent is found.

inline static extVector * get_parent(const extVector *Vector)
{
   if (Vector->Class->BaseClassID != CLASSID::VECTOR) return nullptr;
   while (Vector) {
      if (!Vector->Parent) Vector = (extVector *)Vector->Prev; // Scan back to the first sibling to find the parent
      else if (Vector->Parent->Class->BaseClassID IS CLASSID::VECTOR) return (extVector *)(Vector->Parent);
      else return nullptr;
   }

   return nullptr;
}

//********************************************************************************************************************
// Test if a point is within a rectangle (four points, must be convex)
// This routine assumes clockwise points; for counter-clockwise you'd use < 0.

inline bool point_in_rectangle(const agg::vertex_d &X, const agg::vertex_d &Y, const agg::vertex_d &Z, const agg::vertex_d &W, const agg::vertex_d &P)
{
   auto is_left = [](agg::vertex_d A, agg::vertex_d B, agg::vertex_d C) -> double {
      return ((B.x - A.x) * (C.y - A.y) - (C.x - A.x) * (B.y - A.y));
   };

   return (is_left(X, Y, P) > 0) and (is_left(Y, Z, P) > 0) and (is_left(Z, W, P) > 0) and (is_left(W, X, P) > 0);
}

//********************************************************************************************************************

inline double fastPow(double a, double b) {
   const auto high = int(std::bit_cast<uint64_t>(a) >> 32); // High word of the IEEE 754 representation
   const auto result_high = uint32_t(int(b * (high - 1072632447) + 1072632447));
   return std::bit_cast<double>(uint64_t(result_high) << 32);
}

//********************************************************************************************************************

inline int isPow2(uint32_t x)
{
   return ((x != 0) and !(x & (x - 1)));
}

//********************************************************************************************************************

inline void reset_matrix(VectorMatrix &Matrix)
{
   Matrix.ScaleX = 1.0;
   Matrix.ScaleY = 1.0;
   Matrix.ShearX = 0;
   Matrix.ShearY = 0;
   Matrix.TranslateX = 0;
   Matrix.TranslateY = 0;
}

//********************************************************************************************************************

template <class T>
void configure_stroke(extVector &Vector, T &Stroke)
{
   Stroke.width(Vector.fixed_stroke_width());

   if (Vector.LineJoin != VLJ::INHERIT)  Stroke.line_join(Vector.LineJoin); // miter, round, bevel
   if (Vector.LineCap != VLC::INHERIT)   Stroke.line_cap(Vector.LineCap); // butt, square, round
   if (Vector.InnerJoin != VIJ::INHERIT) Stroke.inner_join(Vector.InnerJoin); // miter, round, bevel, jag

   // It has been noted that there may be issues between miter_join, miter_join_revert and line-caps that
   // need further investigation.  This section experiments with adjusting the line-cap according to the selected
   // line-join.

   /*
   if (Vector.LineJoin != VLJ::INHERIT) {
      if (Vector.classID() IS CLASSID::VECTORPOLYGON) {
         if (((extVectorPoly &)Vector).Closed) {
            switch(Vector.LineJoin) {
               case VLJ::MITER_SMART: Stroke.line_cap(VLC::SQUARE); break;
               case VLJ::BEVEL:       Stroke.line_cap(VLC::SQUARE); break;
               case VLJ::MITER:       Stroke.line_cap(VLC::SQUARE); break;
               case VLJ::ROUND:       Stroke.line_cap(VLC::ROUND); break;
               case VLJ::MITER_ROUND: Stroke.line_cap(VLC::ROUND); break;
               case VLJ::INHERIT:     break;
            }
         }
      }
   }
   */
   if (Vector.MiterLimit > 0) Stroke.miter_limit(Vector.MiterLimit);
   if (Vector.InnerMiterLimit > 0) Stroke.inner_miter_limit(Vector.InnerMiterLimit);
}

//********************************************************************************************************************

template <class Function>
auto with_stroke_outline(extVector &Vector, const agg::trans_affine &Transform, Function Inspect)
{
   const auto inspect_stroke = [&](auto &Stroke) {
      configure_stroke(Vector, Stroke);

      // SVG requires round and square caps to be drawn for zero-length dashes and subpaths.  Dashes are orientated to
      // the path and empty subpaths to the X axis.  The extent is relative to the stroke width so that it is
      // imperceptible at any scale.  Empty subpaths are limited to authored paths because SVG does not render basic
      // shapes that have no size, and fonts can include single-point contours.

      const double extent = (Stroke.line_cap() IS VLC::BUTT) ? 0.0 : Stroke.width() * 1.0e-7;
      const bool authored = (Vector.classID() IS CLASSID::VECTORPATH) or (Vector.classID() IS CLASSID::VECTORPOLYGON);

      if (Vector.DashArray) {
         Vector.DashArray->path.zero_dash_extent(extent);
         Vector.DashArray->path.empty_path_extent(authored ? extent : 0.0);
      }
      else Stroke.empty_path_extent(authored ? extent : 0.0);

      Stroke.approximation_scale(Transform.max_scale());
      agg::conv_transform<std::remove_reference_t<decltype(Stroke)>, agg::trans_affine> outline(
         Stroke, Transform);
      return Inspect(outline);
   };

   Vector.BasePath.approximation_scale(Transform.scale());
   if (Vector.DashArray) {
      Vector.DashArray->path.attach(Vector.BasePath);
      return inspect_stroke(Vector.DashArray->stroke);
   }
   agg::conv_stroke<agg::path_storage> stroke(Vector.BasePath);
   return inspect_stroke(stroke);
}

template <class Function>
auto with_stroke_outline(extVector &Vector, Function Inspect)
{
   return with_stroke_outline(Vector, Vector.Transform, Inspect);
}

//********************************************************************************************************************

inline static int get_utf8(const std::string_view &Value, uint32_t &Unicode, std::size_t Index = 0)
{
   int len, code;

   if (Index >= Value.size()) {
      Unicode = 0;
      return 1;
   }

   if ((Value[Index] & 0x80) != 0x80) {
      Unicode = Value[Index];
      return 1;
   }
   else if ((Value[Index] & 0xe0) IS 0xc0) {
      len  = 2;
      code = Value[Index] & 0x1f;
   }
   else if ((Value[Index] & 0xf0) IS 0xe0) {
      len  = 3;
      code = Value[Index] & 0x0f;
   }
   else if ((Value[Index] & 0xf8) IS 0xf0) {
      len  = 4;
      code = Value[Index] & 0x07;
   }
   else if ((Value[Index] & 0xfc) IS 0xf8) {
      len  = 5;
      code = Value[Index] & 0x03;
   }
   else if ((Value[Index] & 0xfc) IS 0xfc) {
      len  = 6;
      code = Value[Index] & 0x01;
   }
   else { // Unprintable character
      Unicode = 0;
      return 1;
   }

   if (Value.size() - Index < std::size_t(len)) {
      Unicode = 0;
      return 1;
   }

   for (int i=1; i < len; ++i) {
      if ((Value[Index + i] & 0xc0) != 0x80) {
         Unicode = 0;
         return 1;
      }
      code <<= 6;
      code |= Value[Index + i] & 0x3f;
   }

   Unicode = code;
   return len;
}

//********************************************************************************************************************

extern double glDisplayVDPI, glDisplayHDPI, glDisplayDPI;

extern void set_text_final_xy(extVectorText *);
extern void align_raster_text(extVectorText *);
extern void sync_text_pointer_cells(extVector *, bool);
extern TClipRectangle<double> text_cell_bounds(extVectorText *);
extern bool text_cell_hit(const extVectorText *, double, double);
extern void update_text_paint_bounds(extVectorText *);
extern const TClipRectangle<double> & text_paint_bounds(const extVectorText *);

// The area that a vector's path can paint, excluding its stroke, in the coordinates of its Bounds.

inline const TClipRectangle<double> & paint_bounds(extVector &Vector)
{
   if (Vector.classID() IS CLASSID::VECTORTEXT) return text_paint_bounds((const extVectorText *)&Vector);
   else return Vector.Bounds;
}

namespace vec {
ERR read_checked_painter(objVectorScene *, std::string_view, VectorPainter &, std::string_view &);
extern ERR DrawPath(objBitmap * Bitmap, APTR Path, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle);
extern ERR GenerateEllipse(double CX, double CY, double RX, double RY, int Vertices, APTR *Path);
extern ERR GeneratePath(const std::string_view &Sequence, APTR *Path);
extern ERR GenerateRectangle(double X, double Y, double Width, double Height, APTR *Path);
extern ERR ReadPainter(objVectorScene * Scene, const std::string_view &IRI, struct VectorPainter * Painter, std::string_view * Result);
extern void TranslatePath(APTR Path, double X, double Y);
extern void MoveTo(APTR Path, double X, double Y);
extern void LineTo(APTR Path, double X, double Y);
extern void ArcTo(APTR Path, double RX, double RY, double Angle, double X, double Y, ARC Flags);
extern void Curve3(APTR Path, double CtrlX, double CtrlY, double X, double Y);
extern void Smooth3(APTR Path, double X, double Y);
extern void Curve4(APTR Path, double CtrlX1, double CtrlY1, double CtrlX2, double CtrlY2, double X, double Y);
extern void Smooth4(APTR Path, double CtrlX, double CtrlY, double X, double Y);
extern void ClosePath(APTR Path);
extern void RewindPath(APTR Path);
extern int GetVertex(APTR Path, double * X, double * Y);
extern ERR ApplyPath(APTR Path, objVectorPath * VectorPath);
extern ERR Rotate(struct VectorMatrix * Matrix, double Angle, double CX, double CY);
extern ERR Translate(struct VectorMatrix * Matrix, double X, double Y);
extern ERR Skew(struct VectorMatrix * Matrix, double X, double Y);
extern ERR Multiply(struct VectorMatrix * Matrix, double ScaleX, double ShearY, double ShearX, double ScaleY, double TranslateX, double TranslateY);
extern ERR MultiplyMatrix(struct VectorMatrix * Target, struct VectorMatrix * Source);
extern ERR Scale(struct VectorMatrix * Matrix, double X, double Y);
extern ERR ParseTransform(struct VectorMatrix * Matrix, const std::string_view &Transform);
extern ERR ResetMatrix(struct VectorMatrix * Matrix);
extern ERR GetFontHandle(const std::string_view &Family, const std::string_view &Style, int Weight, int Size, APTR *Handle);
extern ERR GetFontMetrics(APTR Handle, struct FontMetrics * Info);
extern double CharWidth(APTR FontHandle, uint32_t Char, uint32_t KChar, double * Kerning);
extern double StringWidth(APTR FontHandle, const std::string_view &String, int Chars);
extern ERR FlushMatrix(struct VectorMatrix * Matrix);
extern ERR TracePath(APTR Path, FUNCTION *Callback, double Scale);
}

template <class T> TClipRectangle<T>::TClipRectangle(const extVector *pVector) {
   *this = pVector->Bounds;
}

template <class T> TClipRectangle<T>::TClipRectangle(const class extVectorViewport *pVector) {
   *this = pVector->vpBounds;
}

inline void SceneDef::modified() {
   if (HostScene) share_modified(HostScene, true);
}

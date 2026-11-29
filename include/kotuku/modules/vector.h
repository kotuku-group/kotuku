#pragma once

// Name:      vector.h
// Copyright: Paul Manias © 2010-2026
// Generator: idl-c

#include <kotuku/main.h>

#define MODVERSION_VECTOR (1)

#include <kotuku/modules/display.h>
#include <kotuku/modules/image.h>
#include <kotuku/modules/config.h>

class objVectorColour;
class objVectorTransition;
class objGradient;
class objGradientLinear;
class objGradientRadial;
class objGradientConic;
class objGradientDiamond;
class objGradientContour;
class objGradientGouraud;
class objGradientMesh;
class objGradientDiffusion;
class objGradientDistal;
class objGradientVoronoi;
class objVectorScene;
class objVectorImage;
class objVectorPattern;
class objFilterEffect;
class objImageFX;
class objSourceFX;
class objBlurFX;
class objCellularFX;
class objColourFX;
class objCompositeFX;
class objConvolveFX;
class objDisplacementFX;
class objFloodFX;
class objGradientMapFX;
class objLightingFX;
class objMathFX;
class objMergeFX;
class objMorphologyFX;
class objOffsetFX;
class objPavingFX;
class objRemapFX;
class objTileFX;
class objTurbulenceFX;
class objWaveFunctionFX;
class objVectorFilter;
class objVectorClip;
class objVector;
class objVectorPath;
class objVectorText;
class objVectorGroup;
class objVectorWave;
class objVectorRectangle;
class objVectorPolygon;
class objVectorShape;
class objVectorSpiral;
class objVectorEllipse;
class objVectorViewport;

// Options for drawing arcs.

enum class ARC : uint32_t {
   NIL = 0,
   LARGE = 0x00000001,
   SWEEP = 0x00000002,
};

DEFINE_ENUM_FLAG_OPERATORS(ARC)

// Options for VectorClip.

enum class VCLF : uint32_t {
   NIL = 0,
   APPLY_FILLS = 0x00000001,
   APPLY_STROKES = 0x00000002,
   VIEWPORT_RELATIVE = 0x00000004,
};

DEFINE_ENUM_FLAG_OPERATORS(VCLF)

// Optional flags and indicators for the Vector class.

enum class VF : uint32_t {
   NIL = 0,
   DISABLED = 0x00000001,
   HAS_FOCUS = 0x00000002,
   JOIN_PATHS = 0x00000004,
   ISOLATED = 0x00000008,
   STICK_TO_BACK = 0x00000010,
};

DEFINE_ENUM_FLAG_OPERATORS(VF)

// Light source identifiers.

enum class LS : int {
   NIL = 0,
   DISTANT = 0,
   SPOT = 1,
   POINT = 2,
};

// Lighting algorithm for the LightingFX class.

enum class LT : int {
   NIL = 0,
   DIFFUSE = 0,
   SPECULAR = 1,
   COMBINED = 2,
   NORMAL = 3,
};

// Axis conventions for normal maps read by LightingFX and DisplacementFX.

enum class NMC : int {
   NIL = 0,
   AUTO = 0,
   Y_DOWN = 1,
   Y_UP = 2,
};

// Channel selection for scalar maps, such as height, ambient occlusion and roughness maps.

enum class MCH : int {
   NIL = 0,
   RED = 0,
   GREEN = 1,
   BLUE = 2,
   ALPHA = 3,
   LUMINANCE = 4,
};

// Uses of the matcap of LightingFX's COMBINED type; refer to LightingFX.MatcapMode.

enum class MTC : int {
   NIL = 0,
   REFLECT = 0,
   LIGHT = 1,
};

// Enhanced lighting features for the LightingFX class.  These apply only when the enhanced pipeline is in use; refer to LightingFX.Features.

enum class LFX : uint32_t {
   NIL = 0,
   DEQUANTISE = 0x00000001,
   SHARPEN = 0x00000002,
   CAVITY = 0x00000004,
   DETAIL = 0x00000008,
   SHADOWS = 0x00000010,
   SPECULAR_AA = 0x00000020,
   DEQUANTISE_WIDE = 0x00000040,
   LOCAL_SHADOWS = 0x00000080,
   ALL = 0x000000ff,
};

DEFINE_ENUM_FLAG_OPERATORS(LFX)

// Options for a light of the LightingFX class; refer to LightOptions.

enum class LOF : uint32_t {
   NIL = 0,
   COLOUR = 0x00000001,
   NO_SHADOWS = 0x00000002,
};

DEFINE_ENUM_FLAG_OPERATORS(LOF)

enum class VUNIT : int {
   NIL = 0,
   UNDEFINED = 0,
   BOUNDING_BOX = 1,
   USERSPACE = 2,
   END = 3,
};

// Spread method options define the method to use for tiling filled graphics.

enum class VSPREAD : int {
   NIL = 0,
   UNDEFINED = 0,
   PAD = 1,
   REFLECT = 2,
   REPEAT = 3,
   REFLECT_X = 4,
   REFLECT_Y = 5,
   CLIP = 6,
   END = 7,
};

enum class EM : int {
   NIL = 0,
   DUPLICATE = 1,
   WRAP = 2,
   NONE = 3,
};

enum class PE : int {
   NIL = 0,
   Move = 1,
   MoveRel = 2,
   Line = 3,
   LineRel = 4,
   HLine = 5,
   HLineRel = 6,
   VLine = 7,
   VLineRel = 8,
   Curve = 9,
   CurveRel = 10,
   Smooth = 11,
   SmoothRel = 12,
   QuadCurve = 13,
   QuadCurveRel = 14,
   QuadSmooth = 15,
   QuadSmoothRel = 16,
   Arc = 17,
   ArcRel = 18,
   ClosePath = 19,
};

// Vector fill rules for the FillRule field in the Vector class.

enum class VFR : int {
   NIL = 0,
   NON_ZERO = 1,
   EVEN_ODD = 2,
   INHERIT = 3,
   END = 4,
};

// Painting order options for the PaintOrder field in the Vector class.

enum class VPO : int {
   NIL = 0,
   NORMAL = 0,
   FILL_MARKERS_STROKE = 1,
   STROKE_FILL_MARKERS = 2,
   STROKE_MARKERS_FILL = 3,
   MARKERS_FILL_STROKE = 4,
   MARKERS_STROKE_FILL = 5,
   END = 6,
};

// Options for the Vector class' Visibility field.

enum class VIS : int {
   NIL = 0,
   HIDDEN = 0,
   VISIBLE = 1,
   COLLAPSE = 2,
   INHERIT = 3,
};

// Viewport overflow options.

enum class VOF : int {
   NIL = 0,
   VISIBLE = 0,
   HIDDEN = 1,
   SCROLL = 2,
   INHERIT = 3,
};

// Component selection for RemapFX methods.

enum class CMP : int {
   NIL = 0,
   ALL = -1,
   RED = 0,
   GREEN = 1,
   BLUE = 2,
   ALPHA = 3,
};

// Options for the look of line joins.

enum class VLJ : int {
   NIL = 0,
   MITER = 0,
   MITER_SMART = 1,
   ROUND = 2,
   BEVEL = 3,
   MITER_ROUND = 4,
   INHERIT = 5,
};

// Line-cap options.

enum class VLC : int {
   NIL = 0,
   BUTT = 1,
   SQUARE = 2,
   ROUND = 3,
   INHERIT = 4,
};

// Inner join options for angled lines.

enum class VIJ : int {
   NIL = 0,
   BEVEL = 1,
   MITER = 2,
   JAG = 3,
   ROUND = 4,
   INHERIT = 5,
};

// Options for stretching text in VectorText.

enum class VTS : int {
   NIL = 0,
   INHERIT = 0,
   NORMAL = 1,
   WIDER = 2,
   NARROWER = 3,
   ULTRA_CONDENSED = 4,
   EXTRA_CONDENSED = 5,
   CONDENSED = 6,
   SEMI_CONDENSED = 7,
   EXPANDED = 8,
   SEMI_EXPANDED = 9,
   ULTRA_EXPANDED = 10,
   EXTRA_EXPANDED = 11,
};

// VectorText wrapping modes, used when InlineSize is set.

enum class VTW : int {
   NIL = 0,
   WORD = 0,
   SYMBOL = 1,
   ANYWHERE = 2,
};

// VectorText flags.

enum class VTXF : uint32_t {
   NIL = 0,
   UNDERLINE = 0x00000001,
   OVERLINE = 0x00000002,
   LINE_THROUGH = 0x00000004,
   BLINK = 0x00000008,
   EDITABLE = 0x00000010,
   EDIT = 0x00000010,
   AREA_SELECTED = 0x00000020,
   NO_SYS_KEYS = 0x00000040,
   OVERWRITE = 0x00000080,
   SECRET = 0x00000100,
   RASTER = 0x00000200,
   SELECTABLE = 0x00000400,
   NO_AUTO_OFFSET = 0x00000800,
   NO_KERNING = 0x00001000,
   JUSTIFY = 0x00002000,
};

DEFINE_ENUM_FLAG_OPERATORS(VTXF)

// Guide path flags

enum class VMF : uint32_t {
   NIL = 0,
   STRETCH = 0x00000001,
   AUTO_SPACING = 0x00000002,
   X_MIN = 0x00000004,
   X_MID = 0x00000008,
   X_MAX = 0x00000010,
   Y_MIN = 0x00000020,
   Y_MID = 0x00000040,
   Y_MAX = 0x00000080,
};

DEFINE_ENUM_FLAG_OPERATORS(VMF)

// Colour space options.

enum class VCS : int {
   NIL = 0,
   INHERIT = 0,
   SRGB = 1,
   LINEAR_RGB = 2,
};

// Wave options.

enum class WVC : int {
   NIL = 0,
   TOP = 1,
   BOTTOM = 2,
};

// Wave style options.

enum class WVT : int {
   NIL = 0,
   SINE = 1,
   TRIANGLE = 2,
   SAWTOOTH = 3,
   SQUARE = 4,
};

// Wave envelope options.

enum class WVE : int {
   NIL = 0,
   LINEAR = 1,
   QUADRATIC = 2,
   SMOOTHSTEP = 3,
   EXPONENTIAL = 4,
};

// Colour modes for ColourFX.

enum class CM : int {
   NIL = 0,
   NONE = 0,
   MATRIX = 1,
   SATURATE = 2,
   HUE_ROTATE = 3,
   LUMINANCE_ALPHA = 4,
   CONTRAST = 5,
   BRIGHTNESS = 6,
   HUE = 7,
   DESATURATE = 8,
   COLOURISE = 9,
};

// Optional flags for the VectorScene object.

enum class VPF : uint32_t {
   NIL = 0,
   BITMAP_SIZED = 0x00000001,
   RENDER_TIME = 0x00000002,
   RESIZE = 0x00000004,
   OUTLINE_VIEWPORTS = 0x00000008,
   STABLE_RENDER = 0x00000010,
   IGNORE_TAB = 0x00000020,
   MANUAL_RENDER = 0x00000040,
   DROP_TARGETS = 0x00000080,
};

DEFINE_ENUM_FLAG_OPERATORS(VPF)

// Output modes for numerical filter effects.

enum class FOM : int {
   NIL = 0,
   IMAGE = 0,
   HEIGHT = 1,
   SCALAR = 1,
   NATIVE = 2,
   VECTOR = 3,
};

// WaveFunctionFX normalisation.

enum class WFN : int {
   NIL = 0,
   MAXIMUM = 0,
   RAW = 1,
};

enum class TB : int {
   NIL = 0,
   TURBULENCE = 0,
   NOISE = 1,
   BILLOW = 2,
   RIDGED = 3,
};

enum class VSM : int {
   NIL = 0,
   AUTO = 0,
   NEIGHBOUR = 1,
   BILINEAR = 2,
   BICUBIC = 3,
   SPLINE16 = 4,
   KAISER = 5,
   QUADRIC = 6,
   GAUSSIAN = 7,
   BESSEL = 8,
   MITCHELL = 9,
   SINC = 10,
   LANCZOS = 11,
   BLACKMAN = 12,
};

enum class VSC : int {
   NIL = 0,
   NONE = 0,
   SVG1 = 1,
   SVG2 = 2,
};

enum class FXC : int {
   NIL = 0,
   INHERIT = 0,
   NONE = 1,
   SVG1 = 2,
   SVG2 = 3,
};

enum class RQ : int {
   NIL = 0,
   AUTO = 0,
   FAST = 1,
   CRISP = 2,
   PRECISE = 3,
   BEST = 4,
};

enum class RC : uint8_t {
   NIL = 0,
   FINAL_PATH = 0x00000001,
   BASE_PATH = 0x00000002,
   TRANSFORM = 0x00000004,
   ALL = 0x00000007,
   DIRTY = 0x00000007,
};

DEFINE_ENUM_FLAG_OPERATORS(RC)

// Aspect ratios control alignment, scaling and clipping.

enum class ARF : uint32_t {
   NIL = 0,
   X_MIN = 0x00000001,
   X_MID = 0x00000002,
   X_MAX = 0x00000004,
   Y_MIN = 0x00000008,
   Y_MID = 0x00000010,
   Y_MAX = 0x00000020,
   MEET = 0x00000040,
   SLICE = 0x00000080,
   NONE = 0x00000100,
};

DEFINE_ENUM_FLAG_OPERATORS(ARF)

// Options for vecGetBoundary().

enum class VBF : uint32_t {
   NIL = 0,
   INCLUSIVE = 0x00000001,
   NO_TRANSFORM = 0x00000002,
};

DEFINE_ENUM_FLAG_OPERATORS(VBF)

// Mask for controlling feedback events that are received.

enum class FM : uint32_t {
   NIL = 0,
   PATH_CHANGED = 0x00000001,
   HAS_FOCUS = 0x00000002,
   CHILD_HAS_FOCUS = 0x00000004,
   LOST_FOCUS = 0x00000008,
   TAB_FOCUS = 0x00000010,
};

DEFINE_ENUM_FLAG_OPERATORS(FM)

// PathCommand options.

enum class PCO : uint8_t {
   NIL = 0,
   LARGE_ARC = 0x00000001,
   SWEEP = 0x00000002,
   X_OFFSET = 0x00000004,
   Y_OFFSET = 0x00000008,
   X2_OFFSET = 0x00000010,
   Y2_OFFSET = 0x00000020,
   X3_OFFSET = 0x00000040,
   Y3_OFFSET = 0x00000080,
};

DEFINE_ENUM_FLAG_OPERATORS(PCO)

// Available modes for the GradientMesh class.

enum class GMT : int {
   NIL = 0,
   UNDEFINED = 0,
   LINEAR = 1,
   BICUBIC = 2,
};

// Gradient fall-off options.

enum class GFALL : int {
   NIL = 0,
   OPAQUE = 1,
   LINEAR = 2,
   QUADRATIC = 3,
   CUBIC = 4,
   SMOOTHSTEP = 5,
   CLEAR = 6,
};

// Gradient easing functions.

enum class GEZ : int {
   NIL = 0,
   LINEAR = 0,
   IN = 1,
   OUT = 2,
   IN_OUT = 3,
   CUBIC_IN = 4,
   CUBIC_OUT = 5,
   CUBIC_IN_OUT = 6,
   CIRCLE_IN = 7,
   CIRCLE_OUT = 8,
   CIRCLE_IN_OUT = 9,
};

// Colour interpolation for gradient stops.

enum class GCI : int {
   NIL = 0,
   DEFAULT = 0,
   OKLAB = 1,
   OKLCH = 2,
};

// Hue interpolation for OKLCH gradients.

enum class GHM : int {
   NIL = 0,
   SHORTER = 0,
   LONGER = 1,
   INCREASING = 2,
   DECREASING = 3,
};

// Worley field modes.

enum class WLF : int {
   NIL = 0,
   F1 = 0,
   F2_F1 = 1,
   F2 = 2,
   WEIGHTED = 3,
   PEAKS = 4,
   CELL = 5,
};

// Worley distance metrics.

enum class WLM : int {
   NIL = 0,
   EUCLIDEAN = 0,
   MANHATTAN = 1,
   CHEBYSHEV = 2,
};

// Gradient flags

enum class VGF : uint32_t {
   NIL = 0,
   SCALED_X1 = 0x00000001,
   SCALED_Y1 = 0x00000002,
   SCALED_X2 = 0x00000004,
   SCALED_Y2 = 0x00000008,
   SCALED_CX = 0x00000010,
   SCALED_CY = 0x00000020,
   SCALED_FX = 0x00000040,
   SCALED_FY = 0x00000080,
   SCALED_RADIUS = 0x00000100,
   SCALED_FOCAL_RADIUS = 0x00000200,
   FIXED_X1 = 0x00000400,
   FIXED_Y1 = 0x00000800,
   FIXED_X2 = 0x00001000,
   FIXED_Y2 = 0x00002000,
   FIXED_CX = 0x00004000,
   FIXED_CY = 0x00008000,
   FIXED_FX = 0x00010000,
   FIXED_FY = 0x00020000,
   FIXED_RADIUS = 0x00040000,
   FIXED_FOCAL_RADIUS = 0x00080000,
};

DEFINE_ENUM_FLAG_OPERATORS(VGF)

// Define the aspect ratio for VectorFilter unit scaling.

enum class VFA : int {
   NIL = 0,
   MEET = 0,
   NONE = 1,
};

// Filter source types.

enum class VSF : int {
   NIL = 0,
   IGNORE = 0,
   NONE = 0,
   GRAPHIC = 1,
   ALPHA = 2,
   BKGD = 3,
   BKGD_ALPHA = 4,
   FILL = 5,
   STROKE = 6,
   REFERENCE = 7,
   PREVIOUS = 8,
};

// MorphologyFX options.

enum class MOP : int {
   NIL = 0,
   ERODE = 0,
   DILATE = 1,
};

// MorphologyFX kernel shapes.

enum class MKS : int {
   NIL = 0,
   RECTANGLE = 0,
   ELLIPSE = 1,
   CROSS = 2,
};

// MorphologyFX channel modes for bitmap input.

enum class MCM : int {
   NIL = 0,
   COMPONENTS = 0,
   ALPHA = 1,
};

// Filter input edge addressing modes.

enum class FEM : int {
   NIL = 0,
   TRANSPARENT = 0,
   CLAMP = 1,
   REPEAT = 2,
   MIRROR = 3,
};

// Operators for CompositionFX.

enum class OP : int {
   NIL = 0,
   OVER = 0,
   IN = 1,
   OUT = 2,
   ATOP = 3,
   XOR = 4,
   ARITHMETIC = 5,
   SCREEN = 6,
   MULTIPLY = 7,
   LIGHTEN = 8,
   DARKEN = 9,
   INVERT_RGB = 10,
   INVERT = 11,
   CONTRAST = 12,
   DODGE = 13,
   BURN = 14,
   HARD_LIGHT = 15,
   SOFT_LIGHT = 16,
   DIFFERENCE = 17,
   EXCLUSION = 18,
   PLUS = 19,
   MINUS = 20,
   SUBTRACT = 20,
   OVERLAY = 21,
};

// Remap transfer function.

enum class RFT : int {
   NIL = 0,
   IDENTITY = 0,
   DISCRETE = 1,
   LINEAR = 2,
   GAMMA = 3,
   TABLE = 4,
   INVERT = 5,
   MASK = 6,
};

// Convolution divisor policy.

enum class CDM : int {
   NIL = 0,
   AUTO = 0,
   MANUAL = 1,
};

// Alpha combination modes for GradientMapFX.

enum class GMA : int {
   NIL = 0,
   MULTIPLY = 0,
   INPUT = 1,
   RAMP = 2,
};

// Mathematical operators for MathFX.

enum class MTH : int {
   NIL = 0,
   ADD = 0,
   SUBTRACT = 1,
   MULTIPLY = 2,
   DIVIDE = 3,
   MODULO = 4,
   MIN = 5,
   MAX = 6,
   POW = 7,
   HYPOT = 8,
   SQRT = 9,
   EXP = 10,
   LOG = 11,
   NEGATE = 12,
   ABS = 13,
   SIGN = 14,
   FLOOR = 15,
   CEIL = 16,
   ROUND = 17,
   FRACT = 18,
   SIN = 19,
   COS = 20,
   TAN = 21,
   ASIN = 22,
   ACOS = 23,
   ATAN = 24,
   ATAN2 = 25,
   LESS = 26,
   LESS_EQUAL = 27,
   GREATER = 28,
   GREATER_EQUAL = 29,
   EQUAL = 30,
   NOT_EQUAL = 31,
   LERP = 32,
   CLAMP = 33,
   SMOOTHSTEP = 34,
   SELECT = 35,
   PACK = 36,
   VEC_X = 37,
   VEC_Y = 38,
   LENGTH = 39,
   DOT = 40,
   NORMALISE = 41,
};

// Alpha handling modes for MathFX image output.

enum class MAM : int {
   NIL = 0,
   PRESERVE = 0,
   COMPONENT = 1,
   OPAQUE = 2,
};

// Domain error policy for MathFX.

enum class MDP : int {
   NIL = 0,
   ZERO = 0,
   ERROR = 1,
};

// Arrangement styles for PavingFX.

enum class LAY : int {
   NIL = 0,
   RUNNING = 0,
   STACK = 1,
   BASKET_WEAVE = 2,
   HERRINGBONE = 3,
   CHECKER = 4,
   FLEMISH = 5,
   HEXAGON = 6,
   OCTAGON = 7,
   ASHLAR = 8,
};

// Content modes for PavingFX.

enum class LMD : int {
   NIL = 0,
   COLOUR = 0,
   HEIGHT = 1,
   MASK = 2,
   ID = 3,
};

// Texture coordinate modes for PavingFX.ElementMap.

enum class LFM : int {
   NIL = 0,
   LOCAL = 0,
   CONTINUOUS = 1,
};

struct KeyValue;

struct Transition {
   double Offset;            // An offset from 0.0 to 1.0 at which to apply the transform.
   std::string Transform;    // A transform string, as per SVG guidelines.
};

struct VectorPoint {
   double  X;            // The X coordinate of this point.
   double  Y;            // The Y coordinate of this point.
   uint8_t XScaled:1;    // TRUE if the X value is scaled to its viewport (between 0 and 1.0).
   uint8_t YScaled:1;    // TRUE if the Y value is scaled to its viewport (between 0 and 1.0).
};

struct VectorPainter {
   objVectorPattern * Pattern;    // A VectorPattern object, suitable for pattern based fills.
   objVectorImage * Image;        // A VectorImage object, suitable for image fills.
   objGradient * Gradient;        // A Gradient object, suitable for gradient fills.
   struct FRGB Colour;            // A single RGB colour definition, suitable for block colour fills.  Colour values are unclamped to support all possible colour spaces.
   void reset() {
      Colour.Alpha = 0;
      Gradient = nullptr;
      Image    = nullptr;
      Pattern  = nullptr;
   }
};

struct PathCommand {
   PE     Type;    // The command type
   PCO    Options; // Special behavioural options.
   double X;       // The targeted X coordinate (absolute or scaled) for the command
   double Y;       // The targeted Y coordinate (absolute or scaled) for the command
   double AbsX;    // Private
   double AbsY;    // Private
   double X2;      // The X2 coordinate for curve commands, or RX for arcs
   double Y2;      // The Y2 coordinate for curve commands, or RY for arcs
   double X3;      // The X3 coordinate for curve-to or smooth-curve-to
   double Y3;      // The Y3 coordinate for curve-to or smooth-curve-to
   double Angle;   // Arc angle
};

struct VectorMatrix {
   struct VectorMatrix * Next;    // The next transform in the list.
   objVector * Vector;            // The vector associated with the transform.
   double ScaleX;                 // Matrix value A
   double ShearY;                 // Matrix value B
   double ShearX;                 // Matrix value C
   double ScaleY;                 // Matrix value D
   double TranslateX;             // Matrix value E
   double TranslateY;             // Matrix value F
   int    Tag;                    // An optional tag value defined by the client for matrix identification.
   void reset() {
      Next = nullptr;
      Vector = nullptr;
      ScaleX = 1.0;
      ShearY = 0.0;
      ShearX = 0.0;
      ScaleY = 1.0;
      TranslateX = 0.0;
      TranslateY = 0.0;
      Tag = 0;
   }

   VectorMatrix() : Next(nullptr), Vector(nullptr), ScaleX(1), ShearY(0), ShearX(0), ScaleY(1), TranslateX(0), TranslateY(0), Tag(0) {}

   VectorMatrix(const VectorMatrix &Other) {
      Next = nullptr;
      Vector = nullptr;
      ScaleX = Other.ScaleX;
      ShearY = Other.ShearY;
      ShearX = Other.ShearX;
      ScaleY = Other.ScaleY;
      TranslateX = Other.TranslateX;
      TranslateY = Other.TranslateY;
      Tag = Other.Tag;
   }
};

#define MTAG_ANIMATE_MOTION 0x1da6b394
#define MTAG_ANIMATE_TRANSFORM 0x3e521882
#define MTAG_SCENE_GRAPH 0x4445102d
#define MTAG_USE_TRANSFORM 0xa04f6c85
#define MTAG_SVG_TRANSFORM 0xdd1ae058

struct FontMetrics {
   int Height;         // Full font height equivalent to Ascent (cap-height) + Descent (gutter).  Does NOT include accents.
   int LineSpacing;    // Vertical advance from one line to the next.  Includes coverage for accents and additional whitespace.
   int Ascent;         // Height from the baseline to the top (cap-height) of the font.  Does NOT include accents.
   int Descent;        // Height from the baseline to the bottom of the font (gutter)
};

// VectorColour class definition

#define VER_VECTORCOLOUR (1.000000)

class objVectorColour : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORCOLOUR;
   static constexpr CSTRING CLASS_NAME = "VectorColour";

   using create = kt::Create<objVectorColour>;

   double Red;    // The red component value.
   double Green;  // The green component value.
   double Blue;   // The blue component value.
   double Alpha;  // The alpha component value.

#ifdef PRV_VECTORCOLOUR
   objVectorColour(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID), Alpha(1.0) {}
#endif

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getRed(double &Value) noexcept {
      Value = this->Red;
      return ERR::Okay;
   }

   inline ERR getGreen(double &Value) noexcept {
      Value = this->Green;
      return ERR::Okay;
   }

   inline ERR getBlue(double &Value) noexcept {
      Value = this->Blue;
      return ERR::Okay;
   }

   inline ERR getAlpha(double &Value) noexcept {
      Value = this->Alpha;
      return ERR::Okay;
   }


   // Customised field setting

   inline ERR setRed(const double Value) noexcept {
      this->Red = Value;
      return ERR::Okay;
   }

   inline ERR setGreen(const double Value) noexcept {
      this->Green = Value;
      return ERR::Okay;
   }

   inline ERR setBlue(const double Value) noexcept {
      this->Blue = Value;
      return ERR::Okay;
   }

   inline ERR setAlpha(const double Value) noexcept {
      this->Alpha = Value;
      return ERR::Okay;
   }

};

// VectorTransition class definition

#define VER_VECTORTRANSITION (1.000000)

class objVectorTransition : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORTRANSITION;
   static constexpr CSTRING CLASS_NAME = "VectorTransition";

   using create = kt::Create<objVectorTransition>;
   objVectorTransition(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[2];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const Transition> Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, 0x00001218, &Value);
   }

};

struct GradientStop {
   double Offset;    // An offset in the range of 0 - 1.0
   struct FRGB RGB;  // A floating point RGB value.
};

struct GouraudVertex {
   double X;              // The X coordinate of the vertex.
   double Y;              // The Y coordinate of the vertex.
   struct FRGB Colour;    // The floating point RGB colour assigned to this vertex.
};

struct MeshControl {
   double StartX;    // Starting X coordinate.
   double StartY;    // Starting Y coordinate.
   double EndX;      // Ending X coordinate.
   double EndY;      // Ending Y coordinate.
   double X1;        // First control point X coordinate.
   double Y1;        // First control point Y coordinate.
   double X2;        // Second control point X coordinate.
   double Y2;        // Second control point Y coordinate.
};

struct MeshPatchRecord {
   struct MeshControl Top;       // Top edge
   struct MeshControl Right;     // Right edge
   struct MeshControl Bottom;    // Bottom edge
   struct MeshControl Left;      // Left edge
   struct FRGB TopLeft;          // Colour assigned to the top-left patch corner.
   struct FRGB TopRight;         // Colour assigned to the top-right patch corner.
   struct FRGB BottomRight;      // Colour assigned to the bottom-right patch corner.
   struct FRGB BottomLeft;       // Colour assigned to the bottom-left patch corner.
};

struct DiffusionCurveRecord {
   struct MeshControl Curve;    // Cubic Bezier geometry for this curve segment.
   struct FRGB LeftStart;       // Colour on the left side at the start of the curve.
   struct FRGB LeftEnd;         // Colour on the left side at the end of the curve.
   struct FRGB RightStart;      // Colour on the right side at the start of the curve.
   struct FRGB RightEnd;        // Colour on the right side at the end of the curve.
};

struct VoronoiPoint {
   double X;         // The X coordinate of the feature point.
   double Y;         // The Y coordinate of the feature point.
   double Height;    // The per-point height used by WEIGHTED and PEAKS modes.
};

// Gradient class definition

#define VER_GRADIENT (1.000000)

class objGradient : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENT;
   static constexpr CSTRING CLASS_NAME = "Gradient";

   using create = kt::Create<objGradient>;

   kt::vector<VectorMatrix> Matrices;    // Applies one or more transforms to a gradient.
   kt::vector<GradientStop> Stops;       // Defines the colours to use for the gradient.
   std::string SID;                      // String identifier for a gradient.
   std::string ColourMap;                // Assigns a pre-defined colourmap to the gradient.
   struct FRGB Colour;                   // The default background colour to use when clipping is enabled.
   double  Resolution;                   // Affects the rate of change for colours in the gradient.
   double  Gamma;                        // Applies a gamma curve to the gradient ramp.
   VSPREAD SpreadMethod;                 // Determines the rendering behaviour to use when gradient colours are cycled.
   VUNIT   Units;                        // Defines the coordinate system for gradient coordinates.
   VCS     ColourSpace;                  // Defines the colour space to use when interpolating gradient colours.
   GEZ     Easing;                       // Selects the easing function for interpolation between gradient stops.
   GCI     Interpolation;                // Selects the colour space for interpolation between gradient stops.
   GHM     HueMethod;                    // Selects the hue arc for OKLCH stop interpolation.
   int     NumericID;                    // Numeric identifier for a vector.

#ifdef PRV_GRADIENT
   class GradientColours *Colours;
   RGB8   ColourRGB; // A cached conversion of the FRGB value
#endif
   public:
   objGradient(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {
      Gamma        = 1.0;
      Easing       = GEZ::LINEAR;
      Interpolation = GCI::DEFAULT;
      HueMethod    = GHM::SHORTER;
      SpreadMethod = VSPREAD::PAD;
      Units        = VUNIT::BOUNDING_BOX;
      Resolution   = 1;
   }

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getMatrices(std::span<VectorMatrix> &Value) noexcept {
      auto ktv = (kt::vector<VectorMatrix> *)(((int8_t *)this) + CLASS_OFFSET + 0);
      Value = std::span<VectorMatrix>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET + 24);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getSID(std::string_view &Value) noexcept {
      Value = this->SID;
      return ERR::Okay;
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = this->ColourMap;
      return ERR::Okay;
   }

   inline ERR getColour(struct FRGB * &Value) noexcept {
      Value = &this->Colour;
      return ERR::Okay;
   }

   inline ERR getResolution(double &Value) noexcept {
      Value = this->Resolution;
      return ERR::Okay;
   }

   inline ERR getGamma(double &Value) noexcept {
      Value = this->Gamma;
      return ERR::Okay;
   }

   inline ERR getSpreadMethod(VSPREAD &Value) noexcept {
      Value = this->SpreadMethod;
      return ERR::Okay;
   }

   inline ERR getUnits(VUNIT &Value) noexcept {
      Value = this->Units;
      return ERR::Okay;
   }

   inline ERR getColourSpace(VCS &Value) noexcept {
      Value = this->ColourSpace;
      return ERR::Okay;
   }

   inline ERR getEasing(GEZ &Value) noexcept {
      Value = this->Easing;
      return ERR::Okay;
   }

   inline ERR getInterpolation(GCI &Value) noexcept {
      Value = this->Interpolation;
      return ERR::Okay;
   }

   inline ERR getHueMethod(GHM &Value) noexcept {
      Value = this->HueMethod;
      return ERR::Okay;
   }

   inline ERR getNumeric(int &Value) noexcept {
      Value = this->NumericID;
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setMatrices(const std::span<const VectorMatrix> Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setSID(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[2];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setResolution(const double Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGamma(const double Value) noexcept {
      auto field = &this->Class->Dictionary[12];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSpreadMethod(const VSPREAD Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setUnits(const VUNIT Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->Units = Value;
      return ERR::Okay;
   }

   inline ERR setColourSpace(const VCS Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->ColourSpace = Value;
      return ERR::Okay;
   }

   inline ERR setEasing(const GEZ Value) noexcept {
      auto field = &this->Class->Dictionary[1];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setInterpolation(const GCI Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHueMethod(const GHM Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setNumeric(const int Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTransform(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x00804208, &Value);
   }

};

// GradientLinear class definition

#define VER_GRADIENTLINEAR (1.000000)

class objGradientLinear : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTLINEAR;
   static constexpr CSTRING CLASS_NAME = "GradientLinear";

   using create = kt::Create<objGradientLinear>;
   objGradientLinear(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getX1(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getY1(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 16));
      return ERR::Okay;
   }

   inline ERR getX2(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 32));
      return ERR::Okay;
   }

   inline ERR getY2(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 48));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setX1(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY1(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setX2(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY2(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// GradientRadial class definition

#define VER_GRADIENTRADIAL (1.000000)

class objGradientRadial : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTRADIAL;
   static constexpr CSTRING CLASS_NAME = "GradientRadial";

   using create = kt::Create<objGradientRadial>;
   objGradientRadial(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 16));
      return ERR::Okay;
   }

   inline ERR getFX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 32));
      return ERR::Okay;
   }

   inline ERR getFY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 48));
      return ERR::Okay;
   }

   inline ERR getRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 64));
      return ERR::Okay;
   }

   inline ERR getFocalRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 80));
      return ERR::Okay;
   }

   inline ERR getContainFocal(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 96));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setFX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setFY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setFocalRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setContainFocal(const int Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// GradientConic class definition

#define VER_GRADIENTCONIC (1.000000)

class objGradientConic : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTCONIC;
   static constexpr CSTRING CLASS_NAME = "GradientConic";

   using create = kt::Create<objGradientConic>;
   objGradientConic(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 16));
      return ERR::Okay;
   }

   inline ERR getRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 32));
      return ERR::Okay;
   }

   inline ERR getSpan(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 48));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSpan(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// GradientDiamond class definition

#define VER_GRADIENTDIAMOND (1.000000)

class objGradientDiamond : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTDIAMOND;
   static constexpr CSTRING CLASS_NAME = "GradientDiamond";

   using create = kt::Create<objGradientDiamond>;
   objGradientDiamond(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 16));
      return ERR::Okay;
   }

   inline ERR getRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 32));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// GradientContour class definition

#define VER_GRADIENTCONTOUR (1.000000)

class objGradientContour : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTCONTOUR;
   static constexpr CSTRING CLASS_NAME = "GradientContour";

   using create = kt::Create<objGradientContour>;
   objGradientContour(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getFloor(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getMultiplier(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 8));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setFloor(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMultiplier(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// GradientGouraud class definition

#define VER_GRADIENTGOURAUD (1.000000)

class objGradientGouraud : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTGOURAUD;
   static constexpr CSTRING CLASS_NAME = "GradientGouraud";

   using create = kt::Create<objGradientGouraud>;
   objGradientGouraud(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getVertices(std::span<GouraudVertex> &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }

   inline ERR getIndices(std::span<int> &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setVertices(const std::span<const GouraudVertex> Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

   inline ERR setIndices(const std::span<const int> Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x40101308, &Value);
   }

};

// GradientMesh class definition

#define VER_GRADIENTMESH (1.000000)

class objGradientMesh : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTMESH;
   static constexpr CSTRING CLASS_NAME = "GradientMesh";

   using create = kt::Create<objGradientMesh>;
   objGradientMesh(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getRows(int &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getColumns(int &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getMode(GMT &Value) noexcept {
      Value = *((GMT *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getPatches(std::span<MeshPatchRecord> &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setRows(const int Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColumns(const int Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const GMT Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPatches(const std::span<const MeshPatchRecord> Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

};

// GradientDiffusion class definition

#define VER_GRADIENTDIFFUSION (1.000000)

class objGradientDiffusion : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTDIFFUSION;
   static constexpr CSTRING CLASS_NAME = "GradientDiffusion";

   using create = kt::Create<objGradientDiffusion>;
   objGradientDiffusion(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCurves(std::span<DiffusionCurveRecord> &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCurves(const std::span<const DiffusionCurveRecord> Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

};

// GradientDistal class definition

#define VER_GRADIENTDISTAL (1.000000)

class objGradientDistal : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTDISTAL;
   static constexpr CSTRING CLASS_NAME = "GradientDistal";

   using create = kt::Create<objGradientDistal>;
   objGradientDistal(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getFloor(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getMultiplier(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 8));
      return ERR::Okay;
   }

   inline ERR getRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 16));
      return ERR::Okay;
   }

   inline ERR getInnerRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 32));
      return ERR::Okay;
   }

   inline ERR getInnerFall(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 48));
      return ERR::Okay;
   }

   inline ERR getOuterFall(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 52));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setFloor(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMultiplier(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setInnerRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setInnerFall(const int Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOuterFall(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// GradientVoronoi class definition

#define VER_GRADIENTVORONOI (1.000000)

class objGradientVoronoi : public objGradient {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTVORONOI;
   static constexpr CSTRING CLASS_NAME = "GradientVoronoi";

   using create = kt::Create<objGradientVoronoi>;
   objGradientVoronoi(objMetaClass *pClass, OBJECTID pUID) noexcept : objGradient(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getPoints(std::span<VoronoiPoint> &Value) noexcept {
      auto ktv = (kt::vector<VoronoiPoint> *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 16);
      Value = std::span<VoronoiPoint>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getWorleyMode(WLF &Value) noexcept {
      Value = *((WLF *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 76));
      return ERR::Okay;
   }

   inline ERR getWorleyMetric(WLM &Value) noexcept {
      Value = *((WLM *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 80));
      return ERR::Okay;
   }

   inline ERR getFloor(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 0));
      return ERR::Okay;
   }

   inline ERR getMultiplier(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 8));
      return ERR::Okay;
   }

   inline ERR getHeightMin(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 40));
      return ERR::Okay;
   }

   inline ERR getHeightMax(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 48));
      return ERR::Okay;
   }

   inline ERR getJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 56));
      return ERR::Okay;
   }

   inline ERR getSeed(int64_t &Value) noexcept {
      Value = *((int64_t *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 64));
      return ERR::Okay;
   }

   inline ERR getPointCount(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_GRADIENT + 72));
      return ERR::Okay;
   }


   // Customised field setting

   inline ERR setPoints(const std::span<const VoronoiPoint> Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setWorleyMode(const WLF Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWorleyMetric(const WLM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFloor(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMultiplier(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setPointCount(const int Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// VectorScene class definition

#define VER_VECTORSCENE (1.000000)

// VectorScene methods

namespace sc {
struct AddDef { std::string_view Name; OBJECTPTR Def; static const AC id = AC(-1); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct FindDef { std::string_view Name; OBJECTPTR Def; static const AC id = AC(-2); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct Debug { static const AC id = AC(-3); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objVectorScene : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORSCENE;
   static constexpr CSTRING CLASS_NAME = "VectorScene";

   using create = kt::Create<objVectorScene>;
   objVectorScene(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   int64_t  RenderTime;           // Returns the rendering time of the last scene.
   double   Gamma;                // Private. Not currently implemented.
   objVectorScene * HostScene;    // Refers to a top-level VectorScene object, if applicable.
   objVectorViewport * Viewport;  // References the first object in the scene, which must be a VectorViewport object.
   objBitmap * Bitmap;            // Target bitmap for drawing vectors.
   OBJECTID SurfaceID;            // May refer to a Surface object for enabling automatic rendering.
   VPF      Flags;                // Optional flags.
   int      PageWidth;            // The width of the page that contains the vector.
   int      PageHeight;           // The height of the page that contains the vector.
   VSM      SampleMethod;         // The sampling method to use when interpolating images and patterns.
   VSC      Compliance;           // Selects the standard that the scene complies with, where it differs from the default behaviour.

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR flush() noexcept { return Action(AC::Flush, this, nullptr); }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR next() noexcept { return Action(AC::Next, this, nullptr); }
   inline ERR prev() noexcept { return Action(AC::Prev, this, nullptr); }
   inline ERR redimension(double X, double Y, double Z, double Width, double Height, double Depth) noexcept {
      struct acRedimension args = { X, Y, Z, Width, Height, Depth };
      return Action(AC::Redimension, this, &args);
   }
   inline ERR redimension(double X, double Y, double Width, double Height) noexcept {
      struct acRedimension args = { X, Y, 0, Width, Height, 0 };
      return Action(AC::Redimension, this, &args);
   }
   inline ERR reset() noexcept { return Action(AC::Reset, this, nullptr); }
   inline ERR resize(double Width, double Height, double Depth = 0) noexcept {
      struct acResize args = { Width, Height, Depth };
      return Action(AC::Resize, this, &args);
   }
   inline ERR addDef(const std::string_view &Name, OBJECTPTR Def) noexcept {
      struct sc::AddDef args = { Name, Def };
      return Action(AC(-1), this, &args);
   }
   inline ERR findDef(const std::string_view &Name, OBJECTPTR * Def) noexcept {
      struct sc::FindDef args = { Name, (OBJECTPTR)0 };
      ERR error = Action(AC(-2), this, &args);
      if (Def) *Def = args.Def;
      return error;
   }
   inline ERR debug() noexcept {
      return Action(AC(-3), this, nullptr);
   }

   // Customised field getting

   inline ERR getRenderTime(int64_t &Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      return field->GetValue(this, &Value);
   }

   inline ERR getHostScene(objVectorScene * &Value) noexcept {
      Value = this->HostScene;
      return ERR::Okay;
   }

   inline ERR getViewport(objVectorViewport * &Value) noexcept {
      Value = this->Viewport;
      return ERR::Okay;
   }

   inline ERR getBitmap(objBitmap * &Value) noexcept {
      Value = this->Bitmap;
      return ERR::Okay;
   }

   inline ERR getSurface(OBJECTID &Value) noexcept {
      Value = this->SurfaceID;
      return ERR::Okay;
   }

   inline ERR getFlags(VPF &Value) noexcept {
      Value = this->Flags;
      return ERR::Okay;
   }

   inline ERR getPageWidth(int &Value) noexcept {
      Value = this->PageWidth;
      return ERR::Okay;
   }

   inline ERR getPageHeight(int &Value) noexcept {
      Value = this->PageHeight;
      return ERR::Okay;
   }

   inline ERR getSampleMethod(VSM &Value) noexcept {
      Value = this->SampleMethod;
      return ERR::Okay;
   }

   inline ERR getCompliance(VSC &Value) noexcept {
      Value = this->Compliance;
      return ERR::Okay;
   }

   inline ERR getRootScene(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDropTarget(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->GetValue(this, &Value);
   }

   inline ERR getDropX(double &Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->GetValue(this, &Value);
   }

   inline ERR getDropY(double &Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setHostScene(objVectorScene * Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->HostScene = Value;
      return ERR::Okay;
   }

   inline ERR setBitmap(objBitmap * Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setSurface(OBJECTID Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->SurfaceID = Value;
      return ERR::Okay;
   }

   inline ERR setFlags(const VPF Value) noexcept {
      this->Flags = Value;
      return ERR::Okay;
   }

   inline ERR setPageWidth(const int Value) noexcept {
      auto field = &this->Class->Dictionary[15];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPageHeight(const int Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCompliance(const VSC Value) noexcept {
      this->Compliance = Value;
      return ERR::Okay;
   }

};

// VectorImage class definition

#define VER_VECTORIMAGE (1.000000)

class objVectorImage : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORIMAGE;
   static constexpr CSTRING CLASS_NAME = "VectorImage";

   using create = kt::Create<objVectorImage>;

   Unit    X;               // Apply a horizontal offset to the image, the origin of which is determined by the Units value.
   Unit    Y;               // Apply a vertical offset to the image, the origin of which is determined by the Units value.
   objImage * Image;        // Refers to a Image from which the source Bitmap is acquired.
   objBitmap * Bitmap;      // Reference to a source bitmap for the rendering algorithm.
   VUNIT   Units;           // Declares the coordinate system to use for the X and Y values.
   VSPREAD SpreadMethod;    // Defines image tiling behaviour, if desired.
   ARF     AspectRatio;     // Flags that affect the aspect ratio of the image within its target vector.

#ifdef PRV_VECTORIMAGE
   objVectorImage(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {
      X            = Unit(0);
      Y            = Unit(0);
      Units        = VUNIT::BOUNDING_BOX;
      SpreadMethod = VSPREAD::CLIP;
      AspectRatio  = ARF::X_MID|ARF::Y_MID|ARF::MEET; // SVG defaults
   }
#endif

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 0));
      return ERR::Okay;
   }

   inline ERR getY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 16));
      return ERR::Okay;
   }

   inline ERR getImage(objImage * &Value) noexcept {
      Value = this->Image;
      return ERR::Okay;
   }

   inline ERR getBitmap(objBitmap * &Value) noexcept {
      Value = this->Bitmap;
      return ERR::Okay;
   }

   inline ERR getUnits(VUNIT &Value) noexcept {
      Value = this->Units;
      return ERR::Okay;
   }

   inline ERR getSpreadMethod(VSPREAD &Value) noexcept {
      Value = this->SpreadMethod;
      return ERR::Okay;
   }

   inline ERR getAspectRatio(ARF &Value) noexcept {
      Value = this->AspectRatio;
      return ERR::Okay;
   }


   // Customised field setting

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setImage(objImage * Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setBitmap(objBitmap * Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setUnits(const VUNIT Value) noexcept {
      this->Units = Value;
      return ERR::Okay;
   }

   inline ERR setSpreadMethod(const VSPREAD Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// VectorPattern class definition

#define VER_VECTORPATTERN (1.000000)

class objVectorPattern : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORPATTERN;
   static constexpr CSTRING CLASS_NAME = "VectorPattern";

   using create = kt::Create<objVectorPattern>;

   Unit    X;                            // X coordinate for the pattern.
   Unit    Y;                            // Y coordinate for the pattern.
   Unit    Width;                        // Width of the pattern tile.
   Unit    Height;                       // Height of the pattern tile.
   kt::vector<VectorMatrix> Matrices;    // Applies one or more transforms to a pattern.
   double  Opacity;                      // The opacity of the pattern.
   objVectorScene * Scene;               // Refers to the internal VectorScene that will contain the rendered pattern.
   objVectorViewport * Viewport;         // Refers to the viewport that contains the pattern.
   objVectorPattern * Inherit;           // Inherit attributes from a VectorPattern referenced here.
   VSPREAD SpreadMethod;                 // The behaviour to use when the pattern bounds do not match the vector path.
   VUNIT   Units;                        // Defines the coordinate system for fields X, Y, Width and Height.
   VUNIT   ContentUnits;                 // Defines the coordinate system for the content of the pattern.

#ifdef PRV_VECTORPATTERN
   objVectorPattern(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {
      SpreadMethod = VSPREAD::REPEAT;
      Units        = VUNIT::BOUNDING_BOX;
      ContentUnits = VUNIT::USERSPACE;
      Opacity      = 1.0;
      X            = Unit(0);
      Y            = Unit(0);
   }
#endif

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 0));
      return ERR::Okay;
   }

   inline ERR getY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 16));
      return ERR::Okay;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 32));
      return ERR::Okay;
   }

   inline ERR getHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 48));
      return ERR::Okay;
   }

   inline ERR getMatrices(std::span<VectorMatrix> &Value) noexcept {
      auto ktv = (kt::vector<VectorMatrix> *)(((int8_t *)this) + CLASS_OFFSET + 64);
      Value = std::span<VectorMatrix>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getOpacity(double &Value) noexcept {
      Value = this->Opacity;
      return ERR::Okay;
   }

   inline ERR getScene(objVectorScene * &Value) noexcept {
      Value = this->Scene;
      return ERR::Okay;
   }

   inline ERR getViewport(objVectorViewport * &Value) noexcept {
      Value = this->Viewport;
      return ERR::Okay;
   }

   inline ERR getInherit(objVectorPattern * &Value) noexcept {
      Value = this->Inherit;
      return ERR::Okay;
   }

   inline ERR getSpreadMethod(VSPREAD &Value) noexcept {
      Value = this->SpreadMethod;
      return ERR::Okay;
   }

   inline ERR getUnits(VUNIT &Value) noexcept {
      Value = this->Units;
      return ERR::Okay;
   }

   inline ERR getContentUnits(VUNIT &Value) noexcept {
      Value = this->ContentUnits;
      return ERR::Okay;
   }

   inline ERR getAspectRatio(ARF &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[13];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setMatrices(const std::span<const VectorMatrix> Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInherit(objVectorPattern * Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setSpreadMethod(const VSPREAD Value) noexcept {
      auto field = &this->Class->Dictionary[15];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setUnits(const VUNIT Value) noexcept {
      this->Units = Value;
      return ERR::Okay;
   }

   inline ERR setContentUnits(const VUNIT Value) noexcept {
      this->ContentUnits = Value;
      return ERR::Okay;
   }

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTransform(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, 0x00804208, &Value);
   }

};

// FilterEffect class definition

#define VER_FILTEREFFECT (1.000000)

class objFilterEffect : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FILTEREFFECT;
   static constexpr CSTRING CLASS_NAME = "FilterEffect";

   using create = kt::Create<objFilterEffect>;
   objFilterEffect(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   objFilterEffect * Next;    // Next filter in the chain.
   objFilterEffect * Prev;    // Previous filter in the chain.
   objBitmap * Target;        // Target bitmap for rendering the effect.
   objFilterEffect * Input;   // Reference to another effect to be used as an input source.
   objFilterEffect * Mix;     // Reference to another effect to be used as a mixer with Input.
   Unit X;                    // Primitive X coordinate for the effect.
   Unit Y;                    // Primitive Y coordinate for the effect.
   Unit Width;                // Primitive width of the effect area.
   Unit Height;               // Primitive height of the effect area.
   VSF  SourceType;           // Specifies an input source for the effect algorithm, if required.
   VSF  MixType;              // If a secondary mix input is required for the effect, specify it here.

   // Action stubs

   inline ERR getKey(std::string_view Key, std::string &Value) noexcept {
      struct acGetKey args = { Key, &Value };
      auto error = Action(AC::GetKey, this, &args);
      if (error != ERR::Okay) Value.clear();
      return error;
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR moveToBack() noexcept { return Action(AC::MoveToBack, this, nullptr); }
   inline ERR moveToFront() noexcept { return Action(AC::MoveToFront, this, nullptr); }
   inline ERR acSetKey(std::string_view FieldName, std::string_view Value) noexcept {
      struct acSetKey args = { FieldName, Value };
      return Action(AC::SetKey, this, &args);
   }

   // Customised field getting

   inline ERR getNext(objFilterEffect * &Value) noexcept {
      Value = this->Next;
      return ERR::Okay;
   }

   inline ERR getPrev(objFilterEffect * &Value) noexcept {
      Value = this->Prev;
      return ERR::Okay;
   }

   inline ERR getTarget(objBitmap * &Value) noexcept {
      Value = this->Target;
      return ERR::Okay;
   }

   inline ERR getInput(objFilterEffect * &Value) noexcept {
      Value = this->Input;
      return ERR::Okay;
   }

   inline ERR getMix(objFilterEffect * &Value) noexcept {
      Value = this->Mix;
      return ERR::Okay;
   }

   inline ERR getX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 40));
      return ERR::Okay;
   }

   inline ERR getY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 56));
      return ERR::Okay;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 72));
      return ERR::Okay;
   }

   inline ERR getHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 88));
      return ERR::Okay;
   }

   inline ERR getSourceType(VSF &Value) noexcept {
      Value = this->SourceType;
      return ERR::Okay;
   }

   inline ERR getMixType(VSF &Value) noexcept {
      Value = this->MixType;
      return ERR::Okay;
   }

   inline ERR getColourSpace(VCS &Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setNext(objFilterEffect * Value) noexcept {
      this->Next = Value;
      return ERR::Okay;
   }

   inline ERR setPrev(objFilterEffect * Value) noexcept {
      this->Prev = Value;
      return ERR::Okay;
   }

   inline ERR setTarget(objBitmap * Value) noexcept {
      this->Target = Value;
      return ERR::Okay;
   }

   inline ERR setInput(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[15];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setMix(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[14];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSourceType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMixType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[0];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourSpace(const VCS Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

struct MergeSource {
   VSF SourceType;              // The type of the required source.
   objFilterEffect * Effect;    // Effect pointer if the SourceType is REFERENCE.
  MergeSource(VSF pType, objFilterEffect *pEffect = nullptr) : SourceType(pType), Effect(pEffect) { };
};

struct MergeLayer {
   VSF    SourceType; // Input source type.
   int    EffectID;   // Object ID of the producer for REFERENCE.
   double Opacity;    // Normalised layer opacity.
   int    Enabled;    // Set to TRUE to render the layer.
};

struct RemapTransfer {
   double Values[1024];    // Samples for TABLE and DISCRETE.
   int    Count;           // Number of active samples.
   RFT    Type;            // Transfer function.
   double Slope;           // LINEAR coefficient.
   double Intercept;       // LINEAR offset.
   double Amplitude;       // GAMMA amplitude.
   double Exponent;        // GAMMA exponent.
   double Offset;          // GAMMA offset.
   int    Mask;            // MASK bit mask in [0, 255].
};

struct LightOptions {
   struct FRGB Colour;    // Colour of the light if Flags includes COLOUR, in the colour space of LightingFX.Colour.  Alpha is ignored.
   double Intensity;      // Multiplies the colour of the light.  Zero or greater; 1 leaves the light unchanged.
   double Range;          // Distance at which a point or spot light reaches zero, in the units of its z coordinate, or 0 for an unlimited light.
   LOF    Flags;          // Optional settings.
};

struct LightGeometry {
   LS     Type;       // The kind of light.  SetLight() requires the light's current type.
   double Azimuth;    // Distant lights: direction angle on the XY plane (clockwise), in degrees from the X axis.
   double Elevation;  // Distant lights: direction angle from the XY plane towards the Z axis, in degrees.
   double X;          // Point and spot lights: X location of the light source.
   double Y;          // Point and spot lights: Y location of the light source.
   double Z;          // Point and spot lights: Z location of the light source.
   double PX;         // Spot lights: X location of the light source's target.
   double PY;         // Spot lights: Y location of the light source's target.
   double PZ;         // Spot lights: Z location of the light source's target.
   double Exponent;   // Spot lights: exponent controlling the focus of the light.
   double ConeAngle;  // Spot lights: limiting cone angle in degrees, or 0 for no cone.
};

// ImageFX class definition

#define VER_IMAGEFX (1.000000)

// ImageFX methods

namespace ifx {
struct Reload { static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objImageFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::IMAGEFX;
   static constexpr CSTRING CLASS_NAME = "ImageFX";

   using create = kt::Create<objImageFX>;
   objImageFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR refresh() noexcept { return Action(AC::Refresh, this, nullptr); }
   inline ERR reload() noexcept {
      return Action(AC(-10), this, nullptr);
   }

   // Customised field getting

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 4));
      return ERR::Okay;
   }

   inline ERR getAspectRatio(ARF &Value) noexcept {
      Value = *((ARF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getHeightChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 20));
      return ERR::Okay;
   }

   inline ERR getBitmap(OBJECTPTR &Value) noexcept {
      Value = *((OBJECTPTR *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getPath(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getViewBox(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHeightChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBitmap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setPath(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setViewBox(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

};

// SourceFX class definition

#define VER_SOURCEFX (1.000000)

class objSourceFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SOURCEFX;
   static constexpr CSTRING CLASS_NAME = "SourceFX";

   using create = kt::Create<objSourceFX>;
   objSourceFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR refresh() noexcept { return Action(AC::Refresh, this, nullptr); }

   // Customised field getting

   inline ERR getAspectRatio(ARF &Value) noexcept {
      Value = *((ARF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSource(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->GetValue(this, &Value);
   }

   inline ERR getViewBox(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSourceName(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x00804208, &Value);
   }

   inline ERR setSource(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setViewBox(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

};

// BlurFX class definition

#define VER_BLURFX (1.000000)

class objBlurFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::BLURFX;
   static constexpr CSTRING CLASS_NAME = "BlurFX";

   using create = kt::Create<objBlurFX>;
   objBlurFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 20));
      return ERR::Okay;
   }

   inline ERR getSX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// CellularFX class definition

#define VER_CELLULARFX (1.000000)

class objCellularFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CELLULARFX;
   static constexpr CSTRING CLASS_NAME = "CellularFX";

   using create = kt::Create<objCellularFX>;
   objCellularFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getWorleyMode(WLF &Value) noexcept {
      Value = *((WLF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getWorleyMetric(WLM &Value) noexcept {
      Value = *((WLM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 180));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 196));
      return ERR::Okay;
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSeed(int64_t &Value) noexcept {
      Value = *((int64_t *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getCellWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getCellHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 136));
      return ERR::Okay;
   }

   inline ERR getHeightMin(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getHeightMax(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 152));
      return ERR::Okay;
   }

   inline ERR getPersistence(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getLacunarity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 168));
      return ERR::Okay;
   }

   inline ERR getOctaves(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 188));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setWorleyMode(const WLF Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWorleyMetric(const WLM Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setCellWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCellHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPersistence(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLacunarity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOctaves(const int Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// ColourFX class definition

#define VER_COLOURFX (1.000000)

// ColourFX methods

namespace cfx {
struct SetAdjustment { CM Mode; kt::vector<double> *Values; static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objColourFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::COLOURFX;
   static constexpr CSTRING CLASS_NAME = "ColourFX";

   using create = kt::Create<objColourFX>;
   objColourFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR setAdjustment(CM Mode, kt::vector<double> &Values) noexcept {
      struct cfx::SetAdjustment args = { Mode, &Values };
      ERR error = Action(AC(-10), this, &args);
      return error;
   }

   // Customised field getting

   inline ERR getMode(CM &Value) noexcept {
      Value = *((CM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getValues(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setMode(const CM Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setValues(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

};

// CompositeFX class definition

#define VER_COMPOSITEFX (1.000000)

class objCompositeFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::COMPOSITEFX;
   static constexpr CSTRING CLASS_NAME = "CompositeFX";

   using create = kt::Create<objCompositeFX>;
   objCompositeFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getOperator(OP &Value) noexcept {
      Value = *((OP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getAmount(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getAmountMask(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getK1(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getK2(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getK3(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getK4(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOperator(const OP Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAmount(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAmountMask(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setK1(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setK2(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setK3(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setK4(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// ConvolveFX class definition

#define VER_CONVOLVEFX (1.000000)

// ConvolveFX methods

namespace cvx {
struct SetKernel { int Columns; int Rows; kt::vector<double> *Matrix; double Divisor; int TargetX; int TargetY; static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objConvolveFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CONVOLVEFX;
   static constexpr CSTRING CLASS_NAME = "ConvolveFX";

   using create = kt::Create<objConvolveFX>;
   objConvolveFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR setKernel(int Columns, int Rows, kt::vector<double> &Matrix, double Divisor, int TargetX, int TargetY) noexcept {
      struct cvx::SetKernel args = { Columns, Rows, &Matrix, Divisor, TargetX, TargetY };
      ERR error = Action(AC(-10), this, &args);
      return error;
   }

   // Customised field getting

   inline ERR getEdgeMode(EM &Value) noexcept {
      Value = *((EM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getDivisorMode(CDM &Value) noexcept {
      Value = *((CDM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getBias(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getDivisor(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getMatrixRows(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 20));
      return ERR::Okay;
   }

   inline ERR getMatrixColumns(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getPreserveAlpha(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 28));
      return ERR::Okay;
   }

   inline ERR getTargetX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getTargetY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 36));
      return ERR::Okay;
   }

   inline ERR getUnitX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getUnitY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getMatrix(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setEdgeMode(const EM Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setDivisorMode(const CDM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBias(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDivisor(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatrixRows(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMatrixColumns(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPreserveAlpha(const int Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTargetX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTargetY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setUnitX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setUnitY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatrix(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

};

// DisplacementFX class definition

#define VER_DISPLACEMENTFX (1.000000)

class objDisplacementFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::DISPLACEMENTFX;
   static constexpr CSTRING CLASS_NAME = "DisplacementFX";

   using create = kt::Create<objDisplacementFX>;
   objDisplacementFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getXChannel(CMP &Value) noexcept {
      Value = *((CMP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 44));
      return ERR::Okay;
   }

   inline ERR getYChannel(CMP &Value) noexcept {
      Value = *((CMP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getNormalConvention(NMC &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->GetValue(this, &Value);
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 52));
      return ERR::Okay;
   }

   inline ERR getScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getScaleX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getScaleY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getNeutralX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getNeutralY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getVectorMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setXChannel(const CMP Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setYChannel(const CMP Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setNormalConvention(const NMC Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setNeutralX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setNeutralY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setVectorMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

};

// FloodFX class definition

#define VER_FLOODFX (1.000000)

class objFloodFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FLOODFX;
   static constexpr CSTRING CLASS_NAME = "FloodFX";

   using create = kt::Create<objFloodFX>;
   objFloodFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getOpacity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// GradientMapFX class definition

#define VER_GRADIENTMAPFX (1.000000)

class objGradientMapFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADIENTMAPFX;
   static constexpr CSTRING CLASS_NAME = "GradientMapFX";

   using create = kt::Create<objGradientMapFX>;
   objGradientMapFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getSpreadMethod(VSPREAD &Value) noexcept {
      Value = *((VSPREAD *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 92));
      return ERR::Okay;
   }

   inline ERR getAlphaMode(GMA &Value) noexcept {
      Value = *((GMA *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getInterpolation(GCI &Value) noexcept {
      Value = *((GCI *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 100));
      return ERR::Okay;
   }

   inline ERR getHueMethod(GHM &Value) noexcept {
      Value = *((GHM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getGradient(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getInputMin(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getInputMax(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getRepeat(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getReverse(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 108));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSpreadMethod(const VSPREAD Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaMode(const GMA Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setInterpolation(const GCI Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHueMethod(const GHM Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setGradient(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setInputMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInputMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRepeat(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setReverse(const int Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// LightingFX class definition

#define VER_LIGHTINGFX (1.000000)

// LightingFX methods

namespace lt {
struct SetDistantLight { double Azimuth; double Elevation; static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SetPointLight { double X; double Y; double Z; static const AC id = AC(-12); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SetSpotLight { double X; double Y; double Z; double PX; double PY; double PZ; double Exponent; double ConeAngle; static const AC id = AC(-11); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct AddDistantLight { double Azimuth; double Elevation; static const AC id = AC(-13); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct AddPointLight { double X; double Y; double Z; static const AC id = AC(-14); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct AddSpotLight { double X; double Y; double Z; double PX; double PY; double PZ; double Exponent; double ConeAngle; static const AC id = AC(-15); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SetLightOptions { int Index; struct LightOptions *Options; static const AC id = AC(-16); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct GetLight { int Index; struct LightGeometry *Light; static const AC id = AC(-17); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SetLight { int Index; struct LightGeometry *Light; static const AC id = AC(-18); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objLightingFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::LIGHTINGFX;
   static constexpr CSTRING CLASS_NAME = "LightingFX";

   using create = kt::Create<objLightingFX>;
   objLightingFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR setDistantLight(double Azimuth, double Elevation) noexcept {
      struct lt::SetDistantLight args = { Azimuth, Elevation };
      return Action(AC(-10), this, &args);
   }
   inline ERR setPointLight(double X, double Y, double Z) noexcept {
      struct lt::SetPointLight args = { X, Y, Z };
      return Action(AC(-12), this, &args);
   }
   inline ERR setSpotLight(double X, double Y, double Z, double PX, double PY, double PZ, double Exponent, double ConeAngle) noexcept {
      struct lt::SetSpotLight args = { X, Y, Z, PX, PY, PZ, Exponent, ConeAngle };
      return Action(AC(-11), this, &args);
   }
   inline ERR addDistantLight(double Azimuth, double Elevation) noexcept {
      struct lt::AddDistantLight args = { Azimuth, Elevation };
      return Action(AC(-13), this, &args);
   }
   inline ERR addPointLight(double X, double Y, double Z) noexcept {
      struct lt::AddPointLight args = { X, Y, Z };
      return Action(AC(-14), this, &args);
   }
   inline ERR addSpotLight(double X, double Y, double Z, double PX, double PY, double PZ, double Exponent, double ConeAngle) noexcept {
      struct lt::AddSpotLight args = { X, Y, Z, PX, PY, PZ, Exponent, ConeAngle };
      return Action(AC(-15), this, &args);
   }
   inline ERR setLightOptions(int Index, struct LightOptions * Options) noexcept {
      struct lt::SetLightOptions args = { Index, Options };
      return Action(AC(-16), this, &args);
   }
   inline ERR getLight(int Index, struct LightGeometry * Light) noexcept {
      struct lt::GetLight args = { Index, Light };
      return Action(AC(-17), this, &args);
   }
   inline ERR setLight(int Index, struct LightGeometry * Light) noexcept {
      struct lt::SetLight args = { Index, Light };
      return Action(AC(-18), this, &args);
   }

   // Customised field getting

   inline ERR getColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getType(LT &Value) noexcept {
      Value = *((LT *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getFeatures(LFX &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAmbient(struct FRGB * &Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalConvention(NMC &Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->GetValue(this, &Value);
   }

   inline ERR getOcclusionChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->GetValue(this, &Value);
   }

   inline ERR getRoughnessChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapMode(MTC &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }

   inline ERR getConstant(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getExponent(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getCavity(double &Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->GetValue(this, &Value);
   }

   inline ERR getDetail(double &Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->GetValue(this, &Value);
   }

   inline ERR getPenumbra(double &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getIntensity(double &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getSpecularConstant(double &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->GetValue(this, &Value);
   }

   inline ERR getMetalness(double &Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->GetValue(this, &Value);
   }

   inline ERR getFresnel(double &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getWrap(double &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getAnisotropy(double &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getAnisotropyAngle(double &Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapEffect(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapPath(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalStrength(double &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->GetValue(this, &Value);
   }

   inline ERR getOcclusionMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->GetValue(this, &Value);
   }

   inline ERR getOcclusionStrength(double &Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->GetValue(this, &Value);
   }

   inline ERR getRoughnessMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->GetValue(this, &Value);
   }

   inline ERR getScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getUnitX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getUnitY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setType(const LT Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFeatures(const LFX Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAmbient(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setNormalConvention(const NMC Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOcclusionChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRoughnessChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMatcapMode(const MTC Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setConstant(const double Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setExponent(const double Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCavity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDetail(const double Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPenumbra(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setIntensity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSpecularConstant(const double Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMetalness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFresnel(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWrap(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAnisotropy(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAnisotropyAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setMatcapEffect(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setMatcapPath(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, 0x00904308, &Value);
   }

   inline ERR setNormalMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setNormalStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOcclusionMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOcclusionStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRoughnessMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setUnitX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setUnitY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// MathFX class definition

#define VER_MATHFX (1.000000)

class objMathFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MATHFX;
   static constexpr CSTRING CLASS_NAME = "MathFX";

   using create = kt::Create<objMathFX>;
   objMathFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getOperator(MTH &Value) noexcept {
      Value = *((MTH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 4));
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getAlphaMode(MAM &Value) noexcept {
      Value = *((MAM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 12));
      return ERR::Okay;
   }

   inline ERR getDomainPolicy(MDP &Value) noexcept {
      Value = *((MDP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getThird(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->GetValue(this, &Value);
   }

   inline ERR getThirdType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getValueA(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->GetValue(this, &Value);
   }

   inline ERR getValueB(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getValueC(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOperator(const MTH Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaMode(const MAM Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setDomainPolicy(const MDP Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setThird(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setThirdType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setValueA(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setValueB(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setValueC(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

};

// MergeFX class definition

#define VER_MERGEFX (1.000000)

class objMergeFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MERGEFX;
   static constexpr CSTRING CLASS_NAME = "MergeFX";

   using create = kt::Create<objMergeFX>;
   objMergeFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getSourceList(std::span<struct MergeSource> &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->GetValue(this, &Value);
   }

   inline ERR getLayers(std::span<struct MergeLayer> &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setSourceList(std::span<const struct MergeSource> Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

   inline ERR setLayers(std::span<const struct MergeLayer> Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

};

// MorphologyFX class definition

#define VER_MORPHOLOGYFX (1.000000)

class objMorphologyFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MORPHOLOGYFX;
   static constexpr CSTRING CLASS_NAME = "MorphologyFX";

   using create = kt::Create<objMorphologyFX>;
   objMorphologyFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getOperator(MOP &Value) noexcept {
      Value = *((MOP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getKernelShape(MKS &Value) noexcept {
      Value = *((MKS *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 20));
      return ERR::Okay;
   }

   inline ERR getChannelMode(MCM &Value) noexcept {
      Value = *((MCM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getRadiusX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getRadiusY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOperator(const MOP Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setKernelShape(const MKS Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannelMode(const MCM Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRadiusX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRadiusY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// OffsetFX class definition

#define VER_OFFSETFX (1.000000)

class objOffsetFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::OFFSETFX;
   static constexpr CSTRING CLASS_NAME = "OffsetFX";

   using create = kt::Create<objOffsetFX>;
   objOffsetFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getXOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getYOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setXOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setYOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// PavingFX class definition

#define VER_PAVINGFX (1.000000)

class objPavingFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::PAVINGFX;
   static constexpr CSTRING CLASS_NAME = "PavingFX";

   using create = kt::Create<objPavingFX>;
   objPavingFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getElementColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 256));
      return ERR::Okay;
   }

   inline ERR getJointColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 272));
      return ERR::Okay;
   }

   inline ERR getAlternateColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 288));
      return ERR::Okay;
   }

   inline ERR getLayout(LAY &Value) noexcept {
      Value = *((LAY *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 304));
      return ERR::Okay;
   }

   inline ERR getMode(LMD &Value) noexcept {
      Value = *((LMD *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 308));
      return ERR::Okay;
   }

   inline ERR getFillMode(LFM &Value) noexcept {
      Value = *((LFM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 312));
      return ERR::Okay;
   }

   inline ERR getBevelProfile(GEZ &Value) noexcept {
      Value = *((GEZ *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 316));
      return ERR::Okay;
   }

   inline ERR getEdgeProfile(GEZ &Value) noexcept {
      Value = *((GEZ *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 320));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 324));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 328));
      return ERR::Okay;
   }

   inline ERR getElementMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->GetValue(this, &Value);
   }

   inline ERR getJointMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSeed(int64_t &Value) noexcept {
      Value = *((int64_t *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getElementWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getElementHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getJointWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getBevelWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getCornerRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getEdgeSoftness(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getRowOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

   inline ERR getElementHeightValue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getJointHeightValue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 216));
      return ERR::Okay;
   }

   inline ERR getHueVariation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getChromaVariation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 232));
      return ERR::Okay;
   }

   inline ERR getLightVariation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 240));
      return ERR::Okay;
   }

   inline ERR getHeightVariation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 332));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 336));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setElementColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setJointColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setAlternateColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setLayout(const LAY Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const LMD Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFillMode(const LFM Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBevelProfile(const GEZ Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeProfile(const GEZ Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setElementMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setJointMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setElementWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setElementHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setJointWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setBevelWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCornerRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setEdgeSoftness(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRowOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setElementHeightValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJointHeightValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHueVariation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setChromaVariation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLightVariation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightVariation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// RemapFX class definition

#define VER_REMAPFX (1.000000)

// RemapFX methods

namespace rf {
struct SelectGamma { CMP Component; double Amplitude; double Offset; double Exponent; static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectTable { CMP Component; kt::vector<double> *Values; static const AC id = AC(-11); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectLinear { CMP Component; double Slope; double Intercept; static const AC id = AC(-12); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectIdentity { CMP Component; static const AC id = AC(-13); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectDiscrete { CMP Component; kt::vector<double> *Values; static const AC id = AC(-14); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectInvert { CMP Component; static const AC id = AC(-15); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectMask { CMP Component; int Mask; static const AC id = AC(-16); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objRemapFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::REMAPFX;
   static constexpr CSTRING CLASS_NAME = "RemapFX";

   using create = kt::Create<objRemapFX>;
   objRemapFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR selectGamma(CMP Component, double Amplitude, double Offset, double Exponent) noexcept {
      struct rf::SelectGamma args = { Component, Amplitude, Offset, Exponent };
      return Action(AC(-10), this, &args);
   }
   inline ERR selectTable(CMP Component, kt::vector<double> &Values) noexcept {
      struct rf::SelectTable args = { Component, &Values };
      ERR error = Action(AC(-11), this, &args);
      return error;
   }
   inline ERR selectLinear(CMP Component, double Slope, double Intercept) noexcept {
      struct rf::SelectLinear args = { Component, Slope, Intercept };
      return Action(AC(-12), this, &args);
   }
   inline ERR selectIdentity(CMP Component) noexcept {
      struct rf::SelectIdentity args = { Component };
      return Action(AC(-13), this, &args);
   }
   inline ERR selectDiscrete(CMP Component, kt::vector<double> &Values) noexcept {
      struct rf::SelectDiscrete args = { Component, &Values };
      ERR error = Action(AC(-14), this, &args);
      return error;
   }
   inline ERR selectInvert(CMP Component) noexcept {
      struct rf::SelectInvert args = { Component };
      return Action(AC(-15), this, &args);
   }
   inline ERR selectMask(CMP Component, int Mask) noexcept {
      struct rf::SelectMask args = { Component, Mask };
      return Action(AC(-16), this, &args);
   }

   // Customised field getting

   inline ERR getRedTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getGreenTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getBlueTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAlphaTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setRedTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setGreenTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setBlueTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setAlphaTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

};

// TileFX class definition

#define VER_TILEFX (1.000000)

class objTileFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TILEFX;
   static constexpr CSTRING CLASS_NAME = "TileFX";

   using create = kt::Create<objTileFX>;
   objTileFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

};

// TurbulenceFX class definition

#define VER_TURBULENCEFX (1.000000)

class objTurbulenceFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TURBULENCEFX;
   static constexpr CSTRING CLASS_NAME = "TurbulenceFX";

   using create = kt::Create<objTurbulenceFX>;
   objTurbulenceFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getType(TB &Value) noexcept {
      Value = *((TB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 28));
      return ERR::Okay;
   }

   inline ERR getCompliance(FXC &Value) noexcept {
      Value = *((FXC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 36));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getFX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getFY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getOctaves(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getSeed(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 20));
      return ERR::Okay;
   }

   inline ERR getStitch(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getPersistence(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getLacunarity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getAmplitude(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getNormalise(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 168));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 172));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getPhasePeriod(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 180));
      return ERR::Okay;
   }

   inline ERR getPhase(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setType(const TB Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCompliance(const FXC Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOctaves(const int Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSeed(const int Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setStitch(const int Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPersistence(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLacunarity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAmplitude(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setNormalise(const int Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPhasePeriod(const int Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPhase(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// WaveFunctionFX class definition

#define VER_WAVEFUNCTIONFX (1.000000)

class objWaveFunctionFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::WAVEFUNCTIONFX;
   static constexpr CSTRING CLASS_NAME = "WaveFunctionFX";

   using create = kt::Create<objWaveFunctionFX>;
   objWaveFunctionFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getAspectRatio(ARF &Value) noexcept {
      Value = *((ARF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 84));
      return ERR::Okay;
   }

   inline ERR getNormalisation(WFN &Value) noexcept {
      Value = *((WFN *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 92));
      return ERR::Okay;
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getN(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 68));
      return ERR::Okay;
   }

   inline ERR getL(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getM(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 76));
      return ERR::Okay;
   }

   inline ERR getResolution(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getCentreX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getCentreY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setNormalisation(const WFN Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setN(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setL(const int Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setM(const int Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResolution(const int Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCentreX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCentreY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// VectorFilter class definition

#define VER_VECTORFILTER (1.000000)

class objVectorFilter : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORFILTER;
   static constexpr CSTRING CLASS_NAME = "VectorFilter";

   using create = kt::Create<objVectorFilter>;
   objVectorFilter(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   Unit   X;                     // X coordinate for the filter.
   Unit   Y;                     // Y coordinate for the filter.
   Unit   Width;                 // The width of the filter area.  Can be expressed as a fixed or scaled coordinate.
   Unit   Height;                // The height of the filter area.  Can be expressed as a fixed or scaled coordinate.
   double Opacity;               // The opacity of the filter.
   objVectorFilter * Inherit;    // Inherit attributes from a VectorFilter referenced here.
   int    ResX;                  // Stores the requested horizontal filter resolution for compatibility.
   int    ResY;                  // Stores the requested vertical filter resolution for compatibility.
   VUNIT  Units;                 // Defines the coordinate system for X, Y, Width and Height.
   VUNIT  PrimitiveUnits;        // Alters the behaviour of some effects that support alternative position calculations.
   VCS    ColourSpace;           // The colour space of the filter graphics (SRGB or linear RGB).
   VFA    AspectRatio;           // Selects per-axis or diagonal scaling for bounding box units.

   // Action stubs

   inline ERR clear() noexcept { return Action(AC::Clear, this, nullptr); }
   inline ERR getKey(std::string_view Key, std::string &Value) noexcept {
      struct acGetKey args = { Key, &Value };
      auto error = Action(AC::GetKey, this, &args);
      if (error != ERR::Okay) Value.clear();
      return error;
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR acSetKey(std::string_view FieldName, std::string_view Value) noexcept {
      struct acSetKey args = { FieldName, Value };
      return Action(AC::SetKey, this, &args);
   }

   // Customised field getting

   inline ERR getX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 0));
      return ERR::Okay;
   }

   inline ERR getY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 16));
      return ERR::Okay;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 32));
      return ERR::Okay;
   }

   inline ERR getHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET + 48));
      return ERR::Okay;
   }

   inline ERR getOpacity(double &Value) noexcept {
      Value = this->Opacity;
      return ERR::Okay;
   }

   inline ERR getInherit(objVectorFilter * &Value) noexcept {
      Value = this->Inherit;
      return ERR::Okay;
   }

   inline ERR getResX(int &Value) noexcept {
      Value = this->ResX;
      return ERR::Okay;
   }

   inline ERR getResY(int &Value) noexcept {
      Value = this->ResY;
      return ERR::Okay;
   }

   inline ERR getUnits(VUNIT &Value) noexcept {
      Value = this->Units;
      return ERR::Okay;
   }

   inline ERR getPrimitiveUnits(VUNIT &Value) noexcept {
      Value = this->PrimitiveUnits;
      return ERR::Okay;
   }

   inline ERR getColourSpace(VCS &Value) noexcept {
      Value = this->ColourSpace;
      return ERR::Okay;
   }

   inline ERR getAspectRatio(VFA &Value) noexcept {
      Value = this->AspectRatio;
      return ERR::Okay;
   }

   inline ERR getEffectXML(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[15];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[13];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInherit(objVectorFilter * Value) noexcept {
      auto field = &this->Class->Dictionary[14];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setResX(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->ResX = Value;
      return ERR::Okay;
   }

   inline ERR setResY(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->ResY = Value;
      return ERR::Okay;
   }

   inline ERR setUnits(const VUNIT Value) noexcept {
      auto field = &this->Class->Dictionary[2];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPrimitiveUnits(const VUNIT Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourSpace(const VCS Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAspectRatio(const VFA Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// VectorClip class definition

#define VER_VECTORCLIP (1.000000)

class objVectorClip : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORCLIP;
   static constexpr CSTRING CLASS_NAME = "VectorClip";

   using create = kt::Create<objVectorClip>;
   objVectorClip(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   objVectorViewport * Viewport;    // This viewport hosts the Vector objects that will contribute to the clip path.
   std::string SID;                 // String identifier for a vector.
   VUNIT Units;                     // Defines the coordinate system for fields X, Y, Width and Height.
   VCLF  Flags;                     // Optional flags.

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getViewport(objVectorViewport * &Value) noexcept {
      Value = this->Viewport;
      return ERR::Okay;
   }

   inline ERR getSID(std::string_view &Value) noexcept {
      Value = this->SID;
      return ERR::Okay;
   }

   inline ERR getUnits(VUNIT &Value) noexcept {
      Value = this->Units;
      return ERR::Okay;
   }

   inline ERR getFlags(VCLF &Value) noexcept {
      Value = this->Flags;
      return ERR::Okay;
   }


   // Customised field setting

   inline ERR setSID(const std::string_view &Value) noexcept {
      this->SID = Value;
      return ERR::Okay;
   }

   inline ERR setUnits(const VUNIT Value) noexcept {
      auto field = &this->Class->Dictionary[2];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFlags(const VCLF Value) noexcept {
      auto field = &this->Class->Dictionary[1];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// Vector class definition

#define VER_VECTOR (1.000000)

// Vector methods

namespace vec {
struct Push { int Position; static const AC id = AC(-1); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct Trace { FUNCTION Callback; double Scale; int Transform; static const AC id = AC(-2); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct GetBoundary { VBF Flags; double X; double Y; double Width; double Height; static const AC id = AC(-3); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct PointInPath { double X; double Y; static const AC id = AC(-4); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SubscribeInput { JTYPE Mask; FUNCTION Callback; static const AC id = AC(-5); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SubscribeKeyboard { FUNCTION Callback; static const AC id = AC(-6); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SubscribeFeedback { FM Mask; FUNCTION Callback; static const AC id = AC(-7); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct Debug { static const AC id = AC(-8); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct NewMatrix { struct VectorMatrix *Transform; int End; static const AC id = AC(-9); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct FreeMatrix { struct VectorMatrix *Matrix; static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objVector : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTOR;
   static constexpr CSTRING CLASS_NAME = "Vector";

   using create = kt::Create<objVector>;
   objVector(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

   objVector * Child;         // The first child vector, or NULL.
   objVectorScene * Scene;    // Short-cut to the top-level VectorScene.
   objVector * Next;          // The next vector in the branch, or NULL.
   objVector * Prev;          // The previous vector in the branch, or NULL.
   OBJECTPTR Parent;          // The parent of the vector, or NULL if this is the top-most vector.
   double    StrokeOpacity;   // Defines the opacity of the path stroke.
   double    FillOpacity;     // The opacity to use when filling the vector.
   double    Opacity;         // Defines an overall opacity for the vector's graphics.
   double    MiterLimit;      // Imposes a limit on the ratio of the miter length to the StrokeWidth.
   double    InnerMiterLimit; // Controls how far an inner stroke miter can extend at concave joins.
   double    DashOffset;      // The distance into the dash pattern to start the dash.  Can be a negative number.
   VIS       Visibility;      // Controls the visibility of a vector and its children.
   VF        Flags;           // Optional flags.
   PTC       Cursor;          // The mouse cursor to display when the pointer is within the vector's boundary.
   RQ        PathQuality;     // Defines the quality of a path when it is rendered.
   VCS       ColourSpace;     // Defines the colour space to use when blending the vector with a target bitmap's content.
   int       PathTimestamp;   // This counter is modified each time the path is regenerated.

   // Action stubs

   inline ERR disable() noexcept { return Action(AC::Disable, this, nullptr); }
   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR enable() noexcept { return Action(AC::Enable, this, nullptr); }
   inline ERR focus() noexcept { return Action(AC::Focus, this, nullptr); }
   inline ERR hide() noexcept { return Action(AC::Hide, this, nullptr); }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR moveToBack() noexcept { return Action(AC::MoveToBack, this, nullptr); }
   inline ERR moveToFront() noexcept { return Action(AC::MoveToFront, this, nullptr); }
   inline ERR refresh() noexcept { return Action(AC::Refresh, this, nullptr); }
   inline ERR show() noexcept { return Action(AC::Show, this, nullptr); }
   inline ERR push(int Position) noexcept {
      struct vec::Push args = { Position };
      return Action(AC(-1), this, &args);
   }
   inline ERR trace(FUNCTION Callback, double Scale, int Transform) noexcept {
      struct vec::Trace args = { Callback, Scale, Transform };
      return Action(AC(-2), this, &args);
   }
   inline ERR getBoundary(VBF Flags, double * X, double * Y, double * Width, double * Height) noexcept {
      struct vec::GetBoundary args = { Flags, (double)0, (double)0, (double)0, (double)0 };
      ERR error = Action(AC(-3), this, &args);
      if (X) *X = args.X;
      if (Y) *Y = args.Y;
      if (Width) *Width = args.Width;
      if (Height) *Height = args.Height;
      return error;
   }
   inline ERR pointInPath(double X, double Y) noexcept {
      struct vec::PointInPath args = { X, Y };
      return Action(AC(-4), this, &args);
   }
   inline ERR subscribeInput(JTYPE Mask, FUNCTION Callback) noexcept {
      struct vec::SubscribeInput args = { Mask, Callback };
      return Action(AC(-5), this, &args);
   }
   inline ERR subscribeKeyboard(FUNCTION Callback) noexcept {
      struct vec::SubscribeKeyboard args = { Callback };
      return Action(AC(-6), this, &args);
   }
   inline ERR subscribeFeedback(FM Mask, FUNCTION Callback) noexcept {
      struct vec::SubscribeFeedback args = { Mask, Callback };
      return Action(AC(-7), this, &args);
   }
   inline ERR debug() noexcept {
      return Action(AC(-8), this, nullptr);
   }
   inline ERR newMatrix(struct VectorMatrix ** Transform, int End) noexcept {
      struct vec::NewMatrix args = { (struct VectorMatrix *)0, End };
      ERR error = Action(AC(-9), this, &args);
      if (Transform) *Transform = args.Transform;
      return error;
   }
   inline ERR freeMatrix(struct VectorMatrix * Matrix) noexcept {
      struct vec::FreeMatrix args = { Matrix };
      return Action(AC(-10), this, &args);
   }

   // Customised field getting

   inline ERR getChild(objVector * &Value) noexcept {
      Value = this->Child;
      return ERR::Okay;
   }

   inline ERR getScene(objVectorScene * &Value) noexcept {
      Value = this->Scene;
      return ERR::Okay;
   }

   inline ERR getNext(objVector * &Value) noexcept {
      Value = this->Next;
      return ERR::Okay;
   }

   inline ERR getPrev(objVector * &Value) noexcept {
      Value = this->Prev;
      return ERR::Okay;
   }

   inline ERR getParent(OBJECTPTR &Value) noexcept {
      Value = this->Parent;
      return ERR::Okay;
   }

   inline ERR getStrokeOpacity(double &Value) noexcept {
      Value = this->StrokeOpacity;
      return ERR::Okay;
   }

   inline ERR getFillOpacity(double &Value) noexcept {
      Value = this->FillOpacity;
      return ERR::Okay;
   }

   inline ERR getOpacity(double &Value) noexcept {
      Value = this->Opacity;
      return ERR::Okay;
   }

   inline ERR getMiterLimit(double &Value) noexcept {
      Value = this->MiterLimit;
      return ERR::Okay;
   }

   inline ERR getInnerMiterLimit(double &Value) noexcept {
      Value = this->InnerMiterLimit;
      return ERR::Okay;
   }

   inline ERR getDashOffset(double &Value) noexcept {
      Value = this->DashOffset;
      return ERR::Okay;
   }

   inline ERR getVisibility(VIS &Value) noexcept {
      Value = this->Visibility;
      return ERR::Okay;
   }

   inline ERR getFlags(VF &Value) noexcept {
      Value = this->Flags;
      return ERR::Okay;
   }

   inline ERR getCursor(PTC &Value) noexcept {
      Value = this->Cursor;
      return ERR::Okay;
   }

   inline ERR getPathQuality(RQ &Value) noexcept {
      Value = this->PathQuality;
      return ERR::Okay;
   }

   inline ERR getColourSpace(VCS &Value) noexcept {
      Value = this->ColourSpace;
      return ERR::Okay;
   }

   inline ERR getPathTimestamp(int &Value) noexcept {
      Value = this->PathTimestamp;
      return ERR::Okay;
   }

   inline ERR getMatrices(struct VectorMatrix * &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->GetValue(this, &Value);
   }

   inline ERR getStrokeColour(struct FRGB * &Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->GetValue(this, &Value);
   }

   inline ERR getFillColour(struct FRGB * &Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->GetValue(this, &Value);
   }

   inline ERR getFillRule(VFR &Value) noexcept {
      Value = *((VFR *)(((int8_t *)this) + CLASS_OFFSET + 272));
      return ERR::Okay;
   }

   inline ERR getClipRule(VFR &Value) noexcept {
      Value = *((VFR *)(((int8_t *)this) + CLASS_OFFSET + 276));
      return ERR::Okay;
   }

   inline ERR getGuideFlags(VMF &Value) noexcept {
      Value = *((VMF *)(((int8_t *)this) + CLASS_OFFSET + 292));
      return ERR::Okay;
   }

   inline ERR getLineJoin(VLJ &Value) noexcept {
      Value = *((VLJ *)(((int8_t *)this) + CLASS_OFFSET + 280));
      return ERR::Okay;
   }

   inline ERR getLineCap(VLC &Value) noexcept {
      Value = *((VLC *)(((int8_t *)this) + CLASS_OFFSET + 284));
      return ERR::Okay;
   }

   inline ERR getInnerJoin(VIJ &Value) noexcept {
      Value = *((VIJ *)(((int8_t *)this) + CLASS_OFFSET + 288));
      return ERR::Okay;
   }

   inline ERR getPaintOrder(VPO &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->GetValue(this, &Value);
   }

   inline ERR getStroke(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET + 112));
      return ERR::Okay;
   }

   inline ERR getFill(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET + 144));
      return ERR::Okay;
   }

   inline ERR getFilter(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET + 176));
      return ERR::Okay;
   }

   inline ERR getSID(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET + 208));
      return ERR::Okay;
   }

   inline ERR getGuidePath(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getTransition(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getMask(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAppendPath(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDashArray(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->GetValue(this, &Value);
   }

   inline ERR getDisplayScale(double &Value) noexcept {
      auto field = &this->Class->Dictionary[1];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getSequence(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getStrokeWidth(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getTabOrder(int &Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setNext(objVector * Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setPrev(objVector * Value) noexcept {
      auto field = &this->Class->Dictionary[12];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setStrokeOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[0];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFillOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMiterLimit(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInnerMiterLimit(const double Value) noexcept {
      auto field = &this->Class->Dictionary[10];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDashOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[13];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setVisibility(const VIS Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFlags(const VF Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      this->Flags = Value;
      return ERR::Okay;
   }

   inline ERR setCursor(const PTC Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPathQuality(const RQ Value) noexcept {
      this->PathQuality = Value;
      return ERR::Okay;
   }

   inline ERR setColourSpace(const VCS Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setStrokeColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setFillColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setFillRule(const VFR Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setClipRule(const VFR Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setGuideFlags(const VMF Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLineJoin(const VLJ Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLineCap(const VLC Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setInnerJoin(const VIJ Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPaintOrder(const VPO Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setStroke(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[14];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setFill(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setFilter(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSID(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setGuidePath(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setTransition(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setMask(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setAppendPath(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setDashArray(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[8];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setResizeEvent(const FUNCTION Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

   inline ERR setStrokeWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setTabOrder(const int Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// VectorPath class definition

#define VER_VECTORPATH (1.000000)

// VectorPath methods

namespace vp {
struct AddCommand { std::span<const struct PathCommand> Commands; static const AC id = AC(-30); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct RemoveCommand { int Index; int Total; static const AC id = AC(-31); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SetCommand { int Index; std::span<const struct PathCommand> Command; static const AC id = AC(-32); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct GetCommand { int Index; struct PathCommand *Command; static const AC id = AC(-33); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SetCommandList { std::span<const struct PathCommand> Commands; static const AC id = AC(-34); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objVectorPath : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORPATH;
   static constexpr CSTRING CLASS_NAME = "VectorPath";

   using create = kt::Create<objVectorPath>;
   objVectorPath(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR clear() noexcept { return Action(AC::Clear, this, nullptr); }
   inline ERR flush() noexcept { return Action(AC::Flush, this, nullptr); }
   inline ERR move(double X, double Y, double Z) noexcept {
      struct acMove args = { X, Y, Z };
      return Action(AC::Move, this, &args);
   }
   inline ERR moveToPoint(double X, double Y, double Z, MTF Flags) noexcept {
      struct acMoveToPoint moveto = { X, Y, Z, Flags };
      return Action(AC::MoveToPoint, this, &moveto);
   }
   inline ERR resize(double Width, double Height, double Depth = 0) noexcept {
      struct acResize args = { Width, Height, Depth };
      return Action(AC::Resize, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR addCommand(std::span<const struct PathCommand> Commands) noexcept {
      struct vp::AddCommand args = { Commands };
      return Action(AC(-30), this, &args);
   }
   inline ERR removeCommand(int Index, int Total) noexcept {
      struct vp::RemoveCommand args = { Index, Total };
      return Action(AC(-31), this, &args);
   }
   inline ERR setCommand(int Index, std::span<const struct PathCommand> Command) noexcept {
      struct vp::SetCommand args = { Index, Command };
      return Action(AC(-32), this, &args);
   }
   inline ERR getCommand(int Index, struct PathCommand ** Command) noexcept {
      struct vp::GetCommand args = { Index, (struct PathCommand *)0 };
      ERR error = Action(AC(-33), this, &args);
      if (Command) *Command = args.Command;
      return error;
   }
   inline ERR setCommandList(std::span<const struct PathCommand> Commands) noexcept {
      struct vp::SetCommandList args = { Commands };
      return Action(AC(-34), this, &args);
   }

   // Customised field getting

   inline ERR getCommands(std::span<struct PathCommand> &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->GetValue(this, &Value);
   }

   inline ERR getSequence(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getX(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getY(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getXOffset(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getYOffset(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->GetValue(this, &Value);
   }

   inline ERR getHeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->GetValue(this, &Value);
   }

   inline ERR getTotalCommands(int &Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->GetValue(this, &Value);
   }

   inline ERR getPathLength(int &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCommands(std::span<const struct PathCommand> Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

   inline ERR setSequence(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      return field->WriteValue(this, field, 0x00804328, &Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setXOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setYOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setTotalCommands(const int Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPathLength(const int Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// VectorText class definition

#define VER_VECTORTEXT (1.000000)

// VectorText methods

namespace vt {
struct DeleteLine { int Line; static const AC id = AC(-30); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct SelectArea { int Row; int Column; int EndRow; int EndColumn; static const AC id = AC(-31); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct GetCaretBounds { int Row; int Column; double X; double Y; double Height; static const AC id = AC(-32); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objVectorText : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORTEXT;
   static constexpr CSTRING CLASS_NAME = "VectorText";

   using create = kt::Create<objVectorText>;
   objVectorText(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR clipboard(CLIPMODE Mode) noexcept {
      struct acClipboard args = { Mode };
      return Action(AC::Clipboard, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR deleteLine(int Line) noexcept {
      struct vt::DeleteLine args = { Line };
      return Action(AC(-30), this, &args);
   }
   inline ERR selectArea(int Row, int Column, int EndRow, int EndColumn) noexcept {
      struct vt::SelectArea args = { Row, Column, EndRow, EndColumn };
      return Action(AC(-31), this, &args);
   }
   inline ERR getCaretBounds(int Row, int Column, double * X, double * Y, double * Height) noexcept {
      struct vt::GetCaretBounds args = { Row, Column, (double)0, (double)0, (double)0 };
      ERR error = Action(AC(-32), this, &args);
      if (X) *X = args.X;
      if (Y) *Y = args.Y;
      if (Height) *Height = args.Height;
      return error;
   }

   // Customised field getting

   inline ERR getAlign(ALIGN &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->GetValue(this, &Value);
   }

   inline ERR getTextFlags(VTXF &Value) noexcept {
      auto field = &this->Class->Dictionary[68];
      return field->GetValue(this, &Value);
   }

   inline ERR getX(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[75];
      return field->GetValue(this, &Value);
   }

   inline ERR getY(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->GetValue(this, &Value);
   }

   inline ERR getWeight(int &Value) noexcept {
      auto field = &this->Class->Dictionary[81];
      return field->GetValue(this, &Value);
   }

   inline ERR getString(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->GetValue(this, &Value);
   }

   inline ERR getFill(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->GetValue(this, &Value);
   }

   inline ERR getFace(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[72];
      return field->GetValue(this, &Value);
   }

   inline ERR getFontSize(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getFontStyle(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getMergeStyle(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getCaretFill(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[89];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDescent(int &Value) noexcept {
      auto field = &this->Class->Dictionary[74];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDisplayHeight(int &Value) noexcept {
      auto field = &this->Class->Dictionary[83];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDisplaySize(int &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDX(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[82];
      return field->GetValue(this, &Value);
   }

   inline ERR getDY(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->GetValue(this, &Value);
   }

   inline ERR getInlineSize(double &Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->GetValue(this, &Value);
   }

   inline ERR getWrapMode(int &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->GetValue(this, &Value);
   }

   inline ERR getLetterSpacing(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->GetValue(this, &Value);
   }

   inline ERR getLineWeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[77];
      return field->GetValue(this, &Value);
   }

   inline ERR getWordSpacing(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->GetValue(this, &Value);
   }

   inline ERR getLineHeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[71];
      return field->GetValue(this, &Value);
   }

   inline ERR getParagraphSpacing(double &Value) noexcept {
      auto field = &this->Class->Dictionary[84];
      return field->GetValue(this, &Value);
   }

   inline ERR getPoint(int &Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->GetValue(this, &Value);
   }

   inline ERR getLineSpacing(int &Value) noexcept {
      auto field = &this->Class->Dictionary[73];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getRotate(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->GetValue(this, &Value);
   }

   inline ERR getShapeInside(OBJECTID &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->GetValue(this, &Value);
   }

   inline ERR getShapeSubtract(OBJECTID &Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->GetValue(this, &Value);
   }

   inline ERR getTextLength(double &Value) noexcept {
      auto field = &this->Class->Dictionary[90];
      return field->GetValue(this, &Value);
   }

   inline ERR getTextWidth(double &Value) noexcept {
      auto field = &this->Class->Dictionary[86];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getOnChange(FUNCTION * &Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->GetValue(this, &Value);
   }

   inline ERR getOnCursorMove(FUNCTION * &Value) noexcept {
      auto field = &this->Class->Dictionary[80];
      return field->GetValue(this, &Value);
   }

   inline ERR getFocus(OBJECTID &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getCursorColumn(int &Value) noexcept {
      auto field = &this->Class->Dictionary[87];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getCursorRow(int &Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getTotalLines(int &Value) noexcept {
      auto field = &this->Class->Dictionary[85];
      return field->GetValue(this, &Value);
   }

   inline ERR getWrappedLines(int &Value) noexcept {
      auto field = &this->Class->Dictionary[91];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getSelectRow(int &Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->GetValue(this, &Value);
   }

   inline ERR getSelectColumn(int &Value) noexcept {
      auto field = &this->Class->Dictionary[79];
      return field->GetValue(this, &Value);
   }

   inline ERR getLineLimit(int &Value) noexcept {
      auto field = &this->Class->Dictionary[70];
      return field->GetValue(this, &Value);
   }

   inline ERR getCharLimit(int &Value) noexcept {
      auto field = &this->Class->Dictionary[76];
      return field->GetValue(this, &Value);
   }

   inline ERR getSelectedText(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[67];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getSelectFill(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[78];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setAlign(const ALIGN Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTextFlags(const VTXF Value) noexcept {
      auto field = &this->Class->Dictionary[68];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[75];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWeight(const int Value) noexcept {
      auto field = &this->Class->Dictionary[81];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setString(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, 0x00904328, &Value);
   }

   inline ERR setFill(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, 0x00904308, &Value);
   }

   inline ERR setFace(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[72];
      return field->WriteValue(this, field, 0x00904308, &Value);
   }

   inline ERR setFontSize(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setFontStyle(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setMergeStyle(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setCaretFill(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[89];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setDX(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[82];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setDY(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setInlineSize(const double Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWrapMode(const int Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLetterSpacing(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setLineWeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[77];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWordSpacing(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setLineHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[71];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setParagraphSpacing(const double Value) noexcept {
      auto field = &this->Class->Dictionary[84];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRotate(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setShapeInside(OBJECTID Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setShapeSubtract(OBJECTID Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTextLength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[90];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFont(OBJECTPTR Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, 0x08000409, Value);
   }

   inline ERR setOnChange(const FUNCTION Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

   inline ERR setOnCursorMove(const FUNCTION Value) noexcept {
      auto field = &this->Class->Dictionary[80];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

   inline ERR setFocus(OBJECTID Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCursorColumn(const int Value) noexcept {
      auto field = &this->Class->Dictionary[87];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCursorRow(const int Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLineLimit(const int Value) noexcept {
      auto field = &this->Class->Dictionary[70];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCharLimit(const int Value) noexcept {
      auto field = &this->Class->Dictionary[76];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSelectFill(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[78];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

};

// VectorGroup class definition

#define VER_VECTORGROUP (1.000000)

class objVectorGroup : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORGROUP;
   static constexpr CSTRING CLASS_NAME = "VectorGroup";

   using create = kt::Create<objVectorGroup>;
   objVectorGroup(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting


   // Customised field setting

};

// VectorWave class definition

#define VER_VECTORWAVE (1.000000)

class objVectorWave : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORWAVE;
   static constexpr CSTRING CLASS_NAME = "VectorWave";

   using create = kt::Create<objVectorWave>;
   objVectorWave(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR move(double X, double Y, double Z) noexcept {
      struct acMove args = { X, Y, Z };
      return Action(AC::Move, this, &args);
   }
   inline ERR moveToPoint(double X, double Y, double Z, MTF Flags) noexcept {
      struct acMoveToPoint moveto = { X, Y, Z, Flags };
      return Action(AC::MoveToPoint, this, &moveto);
   }
   inline ERR resize(double Width, double Height, double Depth = 0) noexcept {
      struct acResize args = { Width, Height, Depth };
      return Action(AC::Resize, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getFrequencyEnd(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 88));
      return ERR::Okay;
   }

   inline ERR getNoise(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 104));
      return ERR::Okay;
   }

   inline ERR getEnvelope(WVE &Value) noexcept {
      Value = *((WVE *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 120));
      return ERR::Okay;
   }

   inline ERR getClose(WVC &Value) noexcept {
      Value = *((WVC *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 124));
      return ERR::Okay;
   }

   inline ERR getType(WVT &Value) noexcept {
      Value = *((WVT *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 128));
      return ERR::Okay;
   }

   inline ERR getX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 0));
      return ERR::Okay;
   }

   inline ERR getY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 16));
      return ERR::Okay;
   }

   inline ERR getLength(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 32));
      return ERR::Okay;
   }

   inline ERR getAmplitude(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 48));
      return ERR::Okay;
   }

   inline ERR getThickness(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 64));
      return ERR::Okay;
   }

   inline ERR getFrequency(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 80));
      return ERR::Okay;
   }

   inline ERR getDecay(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 96));
      return ERR::Okay;
   }

   inline ERR getPhase(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 112));
      return ERR::Okay;
   }


   // Customised field setting

   inline ERR setFrequencyEnd(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setNoise(const double Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setEnvelope(const WVE Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setClose(const WVC Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setType(const WVT Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setLength(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAmplitude(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setThickness(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setFrequency(const double Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDecay(const double Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPhase(const double Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// VectorRectangle class definition

#define VER_VECTORRECTANGLE (1.000000)

class objVectorRectangle : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORRECTANGLE;
   static constexpr CSTRING CLASS_NAME = "VectorRectangle";

   using create = kt::Create<objVectorRectangle>;
   objVectorRectangle(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR move(double X, double Y, double Z) noexcept {
      struct acMove args = { X, Y, Z };
      return Action(AC::Move, this, &args);
   }
   inline ERR moveToPoint(double X, double Y, double Z, MTF Flags) noexcept {
      struct acMoveToPoint moveto = { X, Y, Z, Flags };
      return Action(AC::MoveToPoint, this, &moveto);
   }
   inline ERR resize(double Width, double Height, double Depth = 0) noexcept {
      struct acResize args = { Width, Height, Depth };
      return Action(AC::Resize, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCorners(std::span<Unit> &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->GetValue(this, &Value);
   }

   inline ERR getCornerX(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->GetValue(this, &Value);
   }

   inline ERR getCornerY(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->GetValue(this, &Value);
   }

   inline ERR getX(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getY(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getXOffset(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getYOffset(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->GetValue(this, &Value);
   }

   inline ERR getHeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCorners(std::span<const Unit> Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCornerX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCornerY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setXOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setYOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// VectorPolygon class definition

#define VER_VECTORPOLYGON (1.000000)

class objVectorPolygon : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORPOLYGON;
   static constexpr CSTRING CLASS_NAME = "VectorPolygon";

   using create = kt::Create<objVectorPolygon>;
   objVectorPolygon(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR move(double X, double Y, double Z) noexcept {
      struct acMove args = { X, Y, Z };
      return Action(AC::Move, this, &args);
   }
   inline ERR moveToPoint(double X, double Y, double Z, MTF Flags) noexcept {
      struct acMoveToPoint moveto = { X, Y, Z, Flags };
      return Action(AC::MoveToPoint, this, &moveto);
   }
   inline ERR resize(double Width, double Height, double Depth = 0) noexcept {
      struct acResize args = { Width, Height, Depth };
      return Action(AC::Resize, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getPointsArray(std::span<struct VectorPoint> &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->GetValue(this, &Value);
   }

   inline ERR getClosed(int &Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->GetValue(this, &Value);
   }

   inline ERR getPathLength(int &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getX1(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getY1(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->GetValue(this, &Value);
   }

   inline ERR getX2(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->GetValue(this, &Value);
   }

   inline ERR getY2(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setPointsArray(std::span<const struct VectorPoint> Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

   inline ERR setClosed(const int Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPathLength(const int Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPoints(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, 0x00804208, &Value);
   }

   inline ERR setX1(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY1(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setX2(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY2(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// VectorShape class definition

#define VER_VECTORSHAPE (1.000000)

class objVectorShape : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORSHAPE;
   static constexpr CSTRING CLASS_NAME = "VectorShape";

   using create = kt::Create<objVectorShape>;
   objVectorShape(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getM(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 0));
      return ERR::Okay;
   }

   inline ERR getN1(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 8));
      return ERR::Okay;
   }

   inline ERR getN2(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 16));
      return ERR::Okay;
   }

   inline ERR getN3(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 24));
      return ERR::Okay;
   }

   inline ERR getA(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 32));
      return ERR::Okay;
   }

   inline ERR getB(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 40));
      return ERR::Okay;
   }

   inline ERR getPhi(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 48));
      return ERR::Okay;
   }

   inline ERR getTolerance(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 56));
      return ERR::Okay;
   }

   inline ERR getStartAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 64));
      return ERR::Okay;
   }

   inline ERR getEndAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 72));
      return ERR::Okay;
   }

   inline ERR getOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 80));
      return ERR::Okay;
   }

   inline ERR getVertices(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 88));
      return ERR::Okay;
   }

   inline ERR getSpiral(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 92));
      return ERR::Okay;
   }

   inline ERR getRepeat(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 96));
      return ERR::Okay;
   }

   inline ERR getClose(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 100));
      return ERR::Okay;
   }

   inline ERR getMod(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 104));
      return ERR::Okay;
   }

   inline ERR getNormalise(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 108));
      return ERR::Okay;
   }

   inline ERR getCX(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->GetValue(this, &Value);
   }

   inline ERR getCY(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getRadius(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setM(const double Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setN1(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setN2(const double Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setN3(const double Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setA(const double Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setB(const double Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPhi(const double Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTolerance(const double Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStartAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setEndAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setVertices(const int Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSpiral(const int Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRepeat(const int Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setClose(const int Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMod(const int Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setNormalise(const int Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// VectorSpiral class definition

#define VER_VECTORSPIRAL (1.000000)

class objVectorSpiral : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORSPIRAL;
   static constexpr CSTRING CLASS_NAME = "VectorSpiral";

   using create = kt::Create<objVectorSpiral>;
   objVectorSpiral(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getSpacing(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 0));
      return ERR::Okay;
   }

   inline ERR getDecay(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 8));
      return ERR::Okay;
   }

   inline ERR getOffset(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 16));
      return ERR::Okay;
   }

   inline ERR getStep(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 24));
      return ERR::Okay;
   }

   inline ERR getLoopLimit(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 32));
      return ERR::Okay;
   }

   inline ERR getStartTurn(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 40));
      return ERR::Okay;
   }

   inline ERR getEndTurn(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 48));
      return ERR::Okay;
   }

   inline ERR getTolerance(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 56));
      return ERR::Okay;
   }

   inline ERR getRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 64));
      return ERR::Okay;
   }

   inline ERR getCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 80));
      return ERR::Okay;
   }

   inline ERR getCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 96));
      return ERR::Okay;
   }

   inline ERR getClockwise(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 112));
      return ERR::Okay;
   }

   inline ERR getReverse(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 116));
      return ERR::Okay;
   }

   inline ERR getThickness(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 120));
      return ERR::Okay;
   }

   inline ERR getPathLength(int &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->GetValue(this, &Value);
   }

   inline ERR getWidth(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->GetValue(this, &Value);
   }

   inline ERR getHeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setSpacing(const double Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDecay(const double Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStep(const double Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLoopLimit(const double Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStartTurn(const double Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setEndTurn(const double Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTolerance(const double Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setClockwise(const int Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setReverse(const int Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setThickness(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setPathLength(const int Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// VectorEllipse class definition

#define VER_VECTORELLIPSE (1.000000)

class objVectorEllipse : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORELLIPSE;
   static constexpr CSTRING CLASS_NAME = "VectorEllipse";

   using create = kt::Create<objVectorEllipse>;
   objVectorEllipse(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR move(double X, double Y, double Z) noexcept {
      struct acMove args = { X, Y, Z };
      return Action(AC::Move, this, &args);
   }
   inline ERR moveToPoint(double X, double Y, double Z, MTF Flags) noexcept {
      struct acMoveToPoint moveto = { X, Y, Z, Flags };
      return Action(AC::MoveToPoint, this, &moveto);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 0));
      return ERR::Okay;
   }

   inline ERR getCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 16));
      return ERR::Okay;
   }

   inline ERR getRadiusX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 32));
      return ERR::Okay;
   }

   inline ERR getRadiusY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 48));
      return ERR::Okay;
   }

   inline ERR getVertices(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 64));
      return ERR::Okay;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getHeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->GetValue(this, &Value);
   }

   inline ERR getRadius(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadiusX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadiusY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setVertices(const int Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// VectorViewport class definition

#define VER_VECTORVIEWPORT (1.000000)

class objVectorViewport : public objVector {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::VECTORVIEWPORT;
   static constexpr CSTRING CLASS_NAME = "VectorViewport";

   using create = kt::Create<objVectorViewport>;
   objVectorViewport(objMetaClass *pClass, OBJECTID pUID) noexcept : objVector(pClass, pUID) {}

   // Action stubs

   inline ERR clear() noexcept { return Action(AC::Clear, this, nullptr); }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR move(double X, double Y, double Z) noexcept {
      struct acMove args = { X, Y, Z };
      return Action(AC::Move, this, &args);
   }
   inline ERR moveToPoint(double X, double Y, double Z, MTF Flags) noexcept {
      struct acMoveToPoint moveto = { X, Y, Z, Flags };
      return Action(AC::MoveToPoint, this, &moveto);
   }
   inline ERR redimension(double X, double Y, double Z, double Width, double Height, double Depth) noexcept {
      struct acRedimension args = { X, Y, Z, Width, Height, Depth };
      return Action(AC::Redimension, this, &args);
   }
   inline ERR redimension(double X, double Y, double Width, double Height) noexcept {
      struct acRedimension args = { X, Y, 0, Width, Height, 0 };
      return Action(AC::Redimension, this, &args);
   }
   inline ERR resize(double Width, double Height, double Depth = 0) noexcept {
      struct acResize args = { Width, Height, Depth };
      return Action(AC::Resize, this, &args);
   }

   // Customised field getting

   inline ERR getDropPrepare(FUNCTION * &Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->GetValue(this, &Value);
   }

   inline ERR getAspectRatio(ARF &Value) noexcept {
      Value = *((ARF *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 40));
      return ERR::Okay;
   }

   inline ERR getOverflow(VOF &Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->GetValue(this, &Value);
   }

   inline ERR getOverflowX(VOF &Value) noexcept {
      Value = *((VOF *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 44));
      return ERR::Okay;
   }

   inline ERR getOverflowY(VOF &Value) noexcept {
      Value = *((VOF *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 48));
      return ERR::Okay;
   }

   inline ERR getBuffer(OBJECTPTR &Value) noexcept {
      Value = *((OBJECTPTR *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 0));
      return ERR::Okay;
   }

   inline ERR getViewX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 8));
      return ERR::Okay;
   }

   inline ERR getViewY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 16));
      return ERR::Okay;
   }

   inline ERR getViewWidth(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 24));
      return ERR::Okay;
   }

   inline ERR getViewHeight(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_VECTOR + 32));
      return ERR::Okay;
   }

   inline ERR getAbsX(int &Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAbsY(int &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getBuffered(int &Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->GetValue(this, &Value);
   }

   inline ERR getDragCallback(FUNCTION * &Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->GetValue(this, &Value);
   }

   inline ERR getDropTarget(int &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getX(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getY(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getXOffset(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getYOffset(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getWidth(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getHeight(Unit &Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setDropPrepare(const FUNCTION Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOverflow(const VOF Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOverflowX(const VOF Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOverflowY(const VOF Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setViewX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setViewY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setViewWidth(const double Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setViewHeight(const double Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setBuffered(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[65];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setDragCallback(const FUNCTION Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

   inline ERR setDropTarget(const int Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setXOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setYOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

#ifdef KOTUKU_STATIC
#define JUMPTABLE_VECTOR [[maybe_unused]] static struct VectorBase *VectorBase = nullptr;
#else
#define JUMPTABLE_VECTOR struct VectorBase *VectorBase = nullptr;
#endif

struct VectorBase {
#ifndef KOTUKU_STATIC
   ERR (*_DrawPath)(objBitmap *Bitmap, APTR Path, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle);
   ERR (*_DrawText)(objBitmap *Bitmap, APTR FontHandle, double X, double Y, const std::string_view &String, OBJECTPTR FillStyle, double *Advance);
   ERR (*_GenerateEllipse)(double CX, double CY, double RX, double RY, int Vertices, APTR *Path);
   ERR (*_GeneratePath)(const std::string_view &Sequence, APTR *Path);
   ERR (*_GenerateRectangle)(double X, double Y, double Width, double Height, APTR *Path);
   ERR (*_ReadPainter)(objVectorScene *Scene, const std::string_view &IRI, struct VectorPainter *Painter, std::string_view *Result);
   void (*_TranslatePath)(APTR Path, double X, double Y);
   void (*_MoveTo)(APTR Path, double X, double Y);
   void (*_LineTo)(APTR Path, double X, double Y);
   void (*_ArcTo)(APTR Path, double RX, double RY, double Angle, double X, double Y, ARC Flags);
   void (*_Curve3)(APTR Path, double CtrlX, double CtrlY, double X, double Y);
   void (*_Smooth3)(APTR Path, double X, double Y);
   void (*_Curve4)(APTR Path, double CtrlX1, double CtrlY1, double CtrlX2, double CtrlY2, double X, double Y);
   void (*_Smooth4)(APTR Path, double CtrlX, double CtrlY, double X, double Y);
   void (*_ClosePath)(APTR Path);
   void (*_RewindPath)(APTR Path);
   int (*_GetVertex)(APTR Path, double *X, double *Y);
   ERR (*_ApplyPath)(APTR Path, objVectorPath *VectorPath);
   ERR (*_Rotate)(struct VectorMatrix *Matrix, double Angle, double CenterX, double CenterY);
   ERR (*_Translate)(struct VectorMatrix *Matrix, double X, double Y);
   ERR (*_Skew)(struct VectorMatrix *Matrix, double X, double Y);
   ERR (*_Multiply)(struct VectorMatrix *Matrix, double ScaleX, double ShearY, double ShearX, double ScaleY, double TranslateX, double TranslateY);
   ERR (*_MultiplyMatrix)(struct VectorMatrix *Target, struct VectorMatrix *Source);
   ERR (*_Scale)(struct VectorMatrix *Matrix, double X, double Y);
   ERR (*_ParseTransform)(struct VectorMatrix *Matrix, const std::string_view &Transform);
   ERR (*_ResetMatrix)(struct VectorMatrix *Matrix);
   ERR (*_GetFontHandle)(const std::string_view &Family, const std::string_view &Style, int Weight, int Size, APTR *Handle);
   ERR (*_GetFontMetrics)(APTR Handle, struct FontMetrics *Info);
   ERR (*_NormaliseTextStyle)(const std::string_view &String, std::string *Result);
   ERR (*_ReadTextStyle)(const std::string_view &String, struct KeyValue **Result);
   double (*_CharWidth)(APTR FontHandle, uint32_t Char, uint32_t KChar, double *Kerning);
   double (*_StringWidth)(APTR FontHandle, const std::string_view &String, int Chars);
   ERR (*_FlushMatrix)(struct VectorMatrix *Matrix);
   ERR (*_TracePath)(APTR Path, FUNCTION *Callback, double Scale);
   ERR (*_SetFontHinting)(const std::string_view &Family, int Hint);
   ERR (*_GetFontFeatures)(APTR Handle, std::string *Result);
#endif // KOTUKU_STATIC
};

#if !defined(KOTUKU_STATIC) and !defined(PRV_VECTOR_MODULE)
extern struct VectorBase *VectorBase;
namespace vec {
inline ERR DrawPath(objBitmap *Bitmap, APTR Path, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle) { return VectorBase->_DrawPath(Bitmap,Path,StrokeWidth,StrokeStyle,FillStyle); }
inline ERR DrawText(objBitmap *Bitmap, APTR FontHandle, double X, double Y, const std::string_view &String, OBJECTPTR FillStyle, double *Advance) { return VectorBase->_DrawText(Bitmap,FontHandle,X,Y,String,FillStyle,Advance); }
inline ERR GenerateEllipse(double CX, double CY, double RX, double RY, int Vertices, APTR *Path) { return VectorBase->_GenerateEllipse(CX,CY,RX,RY,Vertices,Path); }
inline ERR GeneratePath(const std::string_view &Sequence, APTR *Path) { return VectorBase->_GeneratePath(Sequence,Path); }
inline ERR GenerateRectangle(double X, double Y, double Width, double Height, APTR *Path) { return VectorBase->_GenerateRectangle(X,Y,Width,Height,Path); }
inline ERR ReadPainter(objVectorScene *Scene, const std::string_view &IRI, struct VectorPainter *Painter, std::string_view *Result) { return VectorBase->_ReadPainter(Scene,IRI,Painter,Result); }
inline void TranslatePath(APTR Path, double X, double Y) { return VectorBase->_TranslatePath(Path,X,Y); }
inline void MoveTo(APTR Path, double X, double Y) { return VectorBase->_MoveTo(Path,X,Y); }
inline void LineTo(APTR Path, double X, double Y) { return VectorBase->_LineTo(Path,X,Y); }
inline void ArcTo(APTR Path, double RX, double RY, double Angle, double X, double Y, ARC Flags) { return VectorBase->_ArcTo(Path,RX,RY,Angle,X,Y,Flags); }
inline void Curve3(APTR Path, double CtrlX, double CtrlY, double X, double Y) { return VectorBase->_Curve3(Path,CtrlX,CtrlY,X,Y); }
inline void Smooth3(APTR Path, double X, double Y) { return VectorBase->_Smooth3(Path,X,Y); }
inline void Curve4(APTR Path, double CtrlX1, double CtrlY1, double CtrlX2, double CtrlY2, double X, double Y) { return VectorBase->_Curve4(Path,CtrlX1,CtrlY1,CtrlX2,CtrlY2,X,Y); }
inline void Smooth4(APTR Path, double CtrlX, double CtrlY, double X, double Y) { return VectorBase->_Smooth4(Path,CtrlX,CtrlY,X,Y); }
inline void ClosePath(APTR Path) { return VectorBase->_ClosePath(Path); }
inline void RewindPath(APTR Path) { return VectorBase->_RewindPath(Path); }
inline int GetVertex(APTR Path, double *X, double *Y) { return VectorBase->_GetVertex(Path,X,Y); }
inline ERR ApplyPath(APTR Path, objVectorPath *VectorPath) { return VectorBase->_ApplyPath(Path,VectorPath); }
inline ERR Rotate(struct VectorMatrix *Matrix, double Angle, double CenterX, double CenterY) { return VectorBase->_Rotate(Matrix,Angle,CenterX,CenterY); }
inline ERR Translate(struct VectorMatrix *Matrix, double X, double Y) { return VectorBase->_Translate(Matrix,X,Y); }
inline ERR Skew(struct VectorMatrix *Matrix, double X, double Y) { return VectorBase->_Skew(Matrix,X,Y); }
inline ERR Multiply(struct VectorMatrix *Matrix, double ScaleX, double ShearY, double ShearX, double ScaleY, double TranslateX, double TranslateY) { return VectorBase->_Multiply(Matrix,ScaleX,ShearY,ShearX,ScaleY,TranslateX,TranslateY); }
inline ERR MultiplyMatrix(struct VectorMatrix *Target, struct VectorMatrix *Source) { return VectorBase->_MultiplyMatrix(Target,Source); }
inline ERR Scale(struct VectorMatrix *Matrix, double X, double Y) { return VectorBase->_Scale(Matrix,X,Y); }
inline ERR ParseTransform(struct VectorMatrix *Matrix, const std::string_view &Transform) { return VectorBase->_ParseTransform(Matrix,Transform); }
inline ERR ResetMatrix(struct VectorMatrix *Matrix) { return VectorBase->_ResetMatrix(Matrix); }
inline ERR GetFontHandle(const std::string_view &Family, const std::string_view &Style, int Weight, int Size, APTR *Handle) { return VectorBase->_GetFontHandle(Family,Style,Weight,Size,Handle); }
inline ERR GetFontMetrics(APTR Handle, struct FontMetrics *Info) { return VectorBase->_GetFontMetrics(Handle,Info); }
inline ERR NormaliseTextStyle(const std::string_view &String, std::string *Result) { return VectorBase->_NormaliseTextStyle(String,Result); }
inline ERR ReadTextStyle(const std::string_view &String, struct KeyValue **Result) { return VectorBase->_ReadTextStyle(String,Result); }
inline double CharWidth(APTR FontHandle, uint32_t Char, uint32_t KChar, double *Kerning) { return VectorBase->_CharWidth(FontHandle,Char,KChar,Kerning); }
inline double StringWidth(APTR FontHandle, const std::string_view &String, int Chars) { return VectorBase->_StringWidth(FontHandle,String,Chars); }
inline ERR FlushMatrix(struct VectorMatrix *Matrix) { return VectorBase->_FlushMatrix(Matrix); }
inline ERR TracePath(APTR Path, FUNCTION *Callback, double Scale) { return VectorBase->_TracePath(Path,Callback,Scale); }
inline ERR SetFontHinting(const std::string_view &Family, int Hint) { return VectorBase->_SetFontHinting(Family,Hint); }
inline ERR GetFontFeatures(APTR Handle, std::string *Result) { return VectorBase->_GetFontFeatures(Handle,Result); }
} // namespace
#else
namespace vec {
extern ERR DrawPath(objBitmap *Bitmap, APTR Path, double StrokeWidth, OBJECTPTR StrokeStyle, OBJECTPTR FillStyle);
extern ERR DrawText(objBitmap *Bitmap, APTR FontHandle, double X, double Y, const std::string_view &String, OBJECTPTR FillStyle, double *Advance);
extern ERR GenerateEllipse(double CX, double CY, double RX, double RY, int Vertices, APTR *Path);
extern ERR GeneratePath(const std::string_view &Sequence, APTR *Path);
extern ERR GenerateRectangle(double X, double Y, double Width, double Height, APTR *Path);
extern ERR ReadPainter(objVectorScene *Scene, const std::string_view &IRI, struct VectorPainter *Painter, std::string_view *Result);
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
extern int GetVertex(APTR Path, double *X, double *Y);
extern ERR ApplyPath(APTR Path, objVectorPath *VectorPath);
extern ERR Rotate(struct VectorMatrix *Matrix, double Angle, double CenterX, double CenterY);
extern ERR Translate(struct VectorMatrix *Matrix, double X, double Y);
extern ERR Skew(struct VectorMatrix *Matrix, double X, double Y);
extern ERR Multiply(struct VectorMatrix *Matrix, double ScaleX, double ShearY, double ShearX, double ScaleY, double TranslateX, double TranslateY);
extern ERR MultiplyMatrix(struct VectorMatrix *Target, struct VectorMatrix *Source);
extern ERR Scale(struct VectorMatrix *Matrix, double X, double Y);
extern ERR ParseTransform(struct VectorMatrix *Matrix, const std::string_view &Transform);
extern ERR ResetMatrix(struct VectorMatrix *Matrix);
extern ERR GetFontHandle(const std::string_view &Family, const std::string_view &Style, int Weight, int Size, APTR *Handle);
extern ERR GetFontMetrics(APTR Handle, struct FontMetrics *Info);
extern ERR NormaliseTextStyle(const std::string_view &String, std::string *Result);
extern ERR ReadTextStyle(const std::string_view &String, struct KeyValue **Result);
extern double CharWidth(APTR FontHandle, uint32_t Char, uint32_t KChar, double *Kerning);
extern double StringWidth(APTR FontHandle, const std::string_view &String, int Chars);
extern ERR FlushMatrix(struct VectorMatrix *Matrix);
extern ERR TracePath(APTR Path, FUNCTION *Callback, double Scale);
extern ERR SetFontHinting(const std::string_view &Family, int Hint);
extern ERR GetFontFeatures(APTR Handle, std::string *Result);
} // namespace
#endif // KOTUKU_STATIC


//********************************************************************************************************************

inline void operator*=(VectorMatrix &This, const VectorMatrix &Other)
{
   double t0 = This.ScaleX * Other.ScaleX + This.ShearY * Other.ShearX;
   double t2 = This.ShearX * Other.ScaleX + This.ScaleY * Other.ShearX;
   double t4 = This.TranslateX * Other.ScaleX + This.TranslateY * Other.ShearX + Other.TranslateX;
   This.ShearY     = This.ScaleX * Other.ShearY + This.ShearY * Other.ScaleY;
   This.ScaleY     = This.ShearX * Other.ShearY + This.ScaleY * Other.ScaleY;
   This.TranslateY = This.TranslateX  * Other.ShearY + This.TranslateY * Other.ScaleY + Other.TranslateY;
   This.ScaleX     = t0;
   This.ShearX     = t2;
   This.TranslateX = t4;
}
namespace vec {
inline ERR SubscribeInput(APTR Ob, JTYPE Mask, FUNCTION Callback) {
   struct SubscribeInput args = { Mask, Callback };
   return(Action(vec::SubscribeInput::id, (OBJECTPTR)Ob, &args));
}

inline ERR SubscribeKeyboard(APTR Ob, FUNCTION Callback) {
   struct SubscribeKeyboard args = { Callback };
   return(Action(vec::SubscribeKeyboard::id, (OBJECTPTR)Ob, &args));
}

inline ERR SubscribeFeedback(APTR Ob, FM Mask, FUNCTION Callback) {
   struct SubscribeFeedback args = { Mask, Callback };
   return(Action(vec::SubscribeFeedback::id, (OBJECTPTR)Ob, &args));
}
} // namespace

namespace fl {
   using namespace kt;

constexpr FieldValue Flags(VCLF Value) { return FieldValue(strhash("flags"), int(Value)); }

constexpr FieldValue AppendPath(OBJECTPTR Value) { return FieldValue(strhash("appendPath"), Value); }

constexpr FieldValue DragCallback(const FUNCTION &Value) { return FieldValue(strhash("dragCallback"), &Value); }
constexpr FieldValue DragCallback(const FUNCTION *Value) { return FieldValue(strhash("dragCallback"), Value); }

constexpr FieldValue OnChange(const FUNCTION &Value) { return FieldValue(strhash("onChange"), &Value); }
constexpr FieldValue OnChange(const FUNCTION *Value) { return FieldValue(strhash("onChange"), Value); }

constexpr FieldValue TextFlags(VTXF Value) { return FieldValue(strhash("textFlags"), int(Value)); }
constexpr FieldValue Overflow(VOF Value) { return FieldValue(strhash("overflow"), int(Value)); }

[[nodiscard]] inline FieldValue Sequence(std::string_view Value) { return FieldValue(strhash("sequence"), Value); }
[[nodiscard]] constexpr FieldValue Sequence(CSTRING Value) { return FieldValue(strhash("sequence"), Value ? std::string_view(Value) : std::string_view{}); }

[[nodiscard]] inline FieldValue FontStyle(std::string_view Value) { return FieldValue(strhash("fontStyle"), Value); }
[[nodiscard]] constexpr FieldValue FontStyle(CSTRING Value) { return FieldValue(strhash("fontStyle"), Value ? std::string_view(Value) : std::string_view{}); }

template <kt::NumericOrScale T> FieldValue CornerX(T Value) { return FieldValue(strhash("cornerX"), Value); }
template <kt::NumericOrScale T> FieldValue CornerY(T Value) { return FieldValue(strhash("cornerY"), Value); }

}
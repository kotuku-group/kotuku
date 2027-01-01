#pragma once

// Name:      filter.h
// Copyright: Paul Manias © 2010-2027
// Generator: idl-c

#include <kotuku/main.h>

#define MODVERSION_FILTER (1)

#include <kotuku/modules/vector.h>

class objFilterEffect;
class objImageFX;
class objSourceFX;
class objBlurFX;
class objGaborFX;
class objCellularFX;
class objCellStructureFX;
class objToneMapFX;
class objGradeFX;
class objChannelFX;
class objColourFX;
class objCompositeFX;
class objConvolveFX;
class objDisplacementFX;
class objCustomFX;
class objContourFX;
class objEdgeFX;
class objFeedbackFX;
class objIsoLineFX;
class objFloodFX;
class objFlowFX;
class objGradientMapFX;
class objLightingFX;
class objLookupFX;
class objMathFX;
class objMergeFX;
class objMorphologyFX;
class objDiffusionFX;
class objSlopeBlurFX;
class objMotionBlurFX;
class objTransformFX;
class objHalftoneFX;
class objPavingFX;
class objPercentileFX;
class objRadialBlurFX;
class objRefractionFX;
class objRemapFX;
class objScatterFX;
class objSymmetryFX;
class objTileFX;
class objTurbulenceFX;
class objWeaveFX;
class objFilterCurve;
class objVectorFilter;

// Colour precision for VectorFilter effects.

enum class VFP : int {
   NIL = 0,
   SDR = 0,
   HDR = 1,
};

// Surface maps available from a VectorFilter.

enum class VFM : uint32_t {
   NIL = 0,
   FINAL = 0x00000000,
   DIFFUSE = 0x00000001,
   BUMP = 0x00000002,
   NORMAL = 0x00000004,
   AO = 0x00000008,
   ROUGHNESS = 0x00000010,
   METALLIC = 0x00000020,
   REFLECTIVITY = 0x00000040,
};

DEFINE_ENUM_FLAG_OPERATORS(VFM)

// Material model for combined lighting.

enum class LMM : int {
   NIL = 0,
   LEGACY = 0,
   STANDARD = 1,
};

// Sources of the light configuration of a LightingFX effect.

enum class LLS : int {
   NIL = 0,
   LOCAL = 0,
   SCENE = 1,
};

// Lighting algorithm for the LightingFX class.

enum class LT : int {
   NIL = 0,
   DIFFUSE = 0,
   SPECULAR = 1,
   COMBINED = 2,
   NORMAL = 3,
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

enum class EM : int {
   NIL = 0,
   DUPLICATE = 1,
   WRAP = 2,
   NONE = 3,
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

// Output modes for filter effects.

enum class FOM : int {
   NIL = 0,
   IMAGE = 0,
   HEIGHT = 1,
   SCALAR = 1,
   NATIVE = 2,
   VECTOR = 3,
   HDR = 4,
};

// Tone mapping operators for ToneMapFX.

enum class TMO : int {
   NIL = 0,
   CLAMP = 0,
   REINHARD = 1,
   ACES = 2,
   AGX = 3,
   PBR_NEUTRAL = 4,
};

// Timing modes for FeedbackFX.

enum class FBT : int {
   NIL = 0,
   FRAME = 0,
   DELTA_TIME = 1,
};

// Geometry change policies for FeedbackFX.

enum class FBR : int {
   NIL = 0,
   RESET = 0,
   PRESERVE = 1,
   RESAMPLE = 2,
};

// Coordinate anchoring of the frame retained by FeedbackFX.

enum class FBC : int {
   NIL = 0,
   LOCAL = 0,
   SCENE = 1,
};

enum class TB : int {
   NIL = 0,
   TURBULENCE = 0,
   NOISE = 1,
   BILLOW = 2,
   RIDGED = 3,
};

// Optional rendering flags for TurbulenceFX.

enum class TBF : uint32_t {
   NIL = 0,
   BLEND = 0x00000001,
};

DEFINE_ENUM_FLAG_OPERATORS(TBF)

enum class FXC : int {
   NIL = 0,
   INHERIT = 0,
   NONE = 1,
   SVG1 = 2,
   SVG2 = 3,
};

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

// Kernel shapes for MorphologyFX and PercentileFX.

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

// Diffusion equations for DiffusionFX.

enum class DFM : int {
   NIL = 0,
   EDGES = 0,
   INPAINT = 1,
   BARRIER = 2,
   GRADIENT = 3,
};

// Blur interpretation for DiffusionFX.

enum class DFB : int {
   NIL = 0,
   EDGES = 0,
   FIELD = 1,
};

// Sample combination modes for SlopeBlurFX.

enum class SBM : int {
   NIL = 0,
   BLUR = 0,
   MIN = 1,
   MAX = 2,
};

// PercentileFX and SlopeBlurFX ranking modes for colour input.

enum class PRM : int {
   NIL = 0,
   LUMINANCE = 0,
   ALPHA = 1,
   COMPONENTS = 2,
};

// Ranking scope for PercentileFX.

enum class PRS : int {
   NIL = 0,
   NEIGHBOURHOOD = 0,
   IMAGE = 1,
};

// PercentileFX alpha modes for colour input.

enum class PAM : int {
   NIL = 0,
   PRESERVE = 0,
   RANKED = 1,
   OPAQUE = 2,
};

// Weighting kernels for MotionBlurFX.

enum class MBK : int {
   NIL = 0,
   GAUSSIAN = 0,
   BOX = 1,
};

// Sampling paths for RadialBlurFX.

enum class RBM : int {
   NIL = 0,
   ZOOM = 0,
   SPIN = 1,
};

// Reflection lattice shapes for SymmetryFX.

enum class SYM : int {
   NIL = 0,
   TRIANGLE = 0,
   SQUARE = 1,
   RHOMBUS = 2,
   HEXAGON = 3,
};

// Filter input edge addressing modes.

enum class FEM : int {
   NIL = 0,
   TRANSPARENT = 0,
   CLAMP = 1,
   REPEAT = 2,
   MIRROR = 3,
};

// Filter derivative kernels.

enum class FDM : int {
   NIL = 0,
   SOBEL = 0,
   SCHARR = 1,
   CENTRAL = 2,
};

// Output modes for EdgeFX.

enum class EOM : int {
   NIL = 0,
   MAGNITUDE = 0,
   DIRECTIONAL = 1,
   GRADIENT = 2,
   NORMAL = 3,
};

// Operators for CompositeFX.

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
   LINEAR_BURN = 22,
   LINEAR_DODGE = 23,
   VIVID_LIGHT = 24,
   LINEAR_LIGHT = 25,
   PIN_LIGHT = 26,
   HUE = 27,
   SATURATION = 28,
   COLOUR = 29,
   LUMINOSITY = 30,
   HARD_MIX = 31,
   DIVIDE = 32,
   DARKER_COLOUR = 33,
   LIGHTER_COLOUR = 34,
   CLEAR = 35,
   COPY = 36,
   DEST = 37,
   DEST_OVER = 38,
   DEST_IN = 39,
   DEST_OUT = 40,
   DEST_ATOP = 41,
};

// Alpha handling for CompositeFX image blends.

enum class CAM : int {
   NIL = 0,
   STANDARD = 0,
   PRESERVE_MIX = 1,
   PRESERVE_INPUT = 2,
   OPAQUE = 3,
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

// Coordinate interpretation for LookupFX maps.

enum class LCM : int {
   NIL = 0,
   NORMALISED = 0,
   PRIMITIVE = 1,
};

// Operations for ChannelFX.

enum class CHO : int {
   NIL = 0,
   EXTRACT = 0,
   ASSEMBLE = 1,
   REPLACE = 2,
};

// Colour models for ChannelFX.

enum class CHM : int {
   NIL = 0,
   RGB = 0,
   HSL = 1,
   HSV = 2,
   LAB = 3,
   HSY = 4,
   NORMAL = 5,
};

// Tonal colour preservation in GradeFX and RemapFX.

enum class PCM : int {
   NIL = 0,
   NONE = 0,
   LUMINANCE = 1,
   HSY = 2,
};

// Chromatic colour models for GradeFX hue, saturation and lightness.

enum class GCM : int {
   NIL = 0,
   HSL = 0,
   HSY = 1,
};

// Ordinal channel selector for ChannelFX.

enum class CHC : int {
   NIL = 0,
   FIRST = 0,
   SECOND = 1,
   THIRD = 2,
   ALPHA = 3,
   LUMINANCE = 4,
};

// Out-of-gamut colour handling for ChannelFX.

enum class CGM : int {
   NIL = 0,
   CLIP = 0,
   ERROR = 1,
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
   POSITION = 42,
   TIME = 43,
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

// Lattice geometry for HalftoneFX.

enum class HTL : int {
   NIL = 0,
   SQUARE = 0,
   HEXAGONAL = 1,
   TRIANGULAR = 2,
   RADIAL = 3,
};

// Dot shape for HalftoneFX.

enum class HTD : int {
   NIL = 0,
   CIRCLE = 0,
   SQUARE = 1,
   DIAMOND = 2,
   TRIANGLE = 3,
   HEXAGON = 4,
   HEXAGRAM = 5,
   LINE = 6,
   CELL = 7,
};

// Tone polarity for HalftoneFX.

enum class HTP : int {
   NIL = 0,
   DARK = 0,
   LIGHT = 1,
};

// Input sampling for HalftoneFX.

enum class HTA : int {
   NIL = 0,
   AREA = 0,
   POINT = 1,
};

// Dot size response to tone for HalftoneFX.

enum class HTR : int {
   NIL = 0,
   AREA = 0,
   RADIUS = 1,
};

// Dot colour source for HalftoneFX.

enum class HTC : int {
   NIL = 0,
   INK = 0,
   SAMPLE = 1,
};

// Compositing order for HalftoneFX.

enum class HTO : int {
   NIL = 0,
   LATTICE = 0,
   LARGEST_FIRST = 1,
   SMALLEST_FIRST = 2,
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
   DIAMOND = 9,
   FRENCH = 10,
};

// Content modes for PavingFX.

enum class LMD : int {
   NIL = 0,
   COLOUR = 0,
   HEIGHT = 1,
   MASK = 2,
   ID = 3,
};

// Texture coordinate modes for paving and weave maps.

enum class LFM : int {
   NIL = 0,
   LOCAL = 0,
   CONTINUOUS = 1,
};

// Rendering modes for FlowFX.

enum class FLM : int {
   NIL = 0,
   STREAMLINES = 0,
   LIC = 1,
   FOLDS = 2,
};

// Direction-field sources for FlowFX.

enum class FLD : int {
   NIL = 0,
   CURL = 0,
   PERLIN_ANGLE = 1,
   INPUT_VECTOR = 2,
   INPUT_ANGLE = 3,
};

// Analytic cross-section height profiles.

enum class FLP : int {
   NIL = 0,
   CYLINDER = 0,
   PARABOLA = 1,
   COSINE = 2,
   LINEAR = 3,
   FLAT = 4,
};

// Overlap compositing modes for FlowFX streamlines.

enum class FLC : int {
   NIL = 0,
   MAX = 0,
   OVER = 1,
   ADD = 2,
};

// Strand stacking orders for FlowFX.

enum class FLS : int {
   NIL = 0,
   RANDOM = 0,
   FLOW = 1,
};

// Output content types for FlowFX.

enum class FLK : int {
   NIL = 0,
   HEIGHT = 0,
   ID = 1,
   DIRECTION = 2,
   COVERAGE = 3,
   COLOUR = 4,
   DISTANCE = 5,
};

// Optional rendering flags for FlowFX.

enum class FLF : uint32_t {
   NIL = 0,
   SSAA = 0x00000001,
   BOUNDED = 0x00000002,
};

DEFINE_ENUM_FLAG_OPERATORS(FLF)

// Interlacing weave patterns for WeaveFX.

enum class WVP : int {
   NIL = 0,
   PLAIN = 0,
   TWILL = 1,
   HERRINGBONE = 2,
   SATIN = 3,
   BASKET = 4,
   CUSTOM = 5,
};

// Output content types for WeaveFX.

enum class WVK : int {
   NIL = 0,
   COLOUR = 0,
   HEIGHT = 1,
   MASK = 2,
   ID = 3,
   DIRECTION = 4,
};

// Output derived from the complex Gabor sum.

enum class GBM : int {
   NIL = 0,
   GABOR = 0,
   PHASOR = 1,
   PHASE = 2,
   AMPLITUDE = 3,
};

// Orientation field for GaborFX and CellStructureFX kernels.

enum class GBF : int {
   NIL = 0,
   NONE = 0,
   VECTOR = 1,
   ANGLE = 2,
};

// Reference point-process tiling presets.

enum class CST : int {
   NIL = 0,
   REGULAR = 0,
   REGULAR_SUBDIVIDED = 1,
   REGULAR_RELAXED = 2,
   REGULAR_SUBDIVIDED_RELAXED = 3,
   BRICK = 4,
   STAGGERED = 5,
   IRREGULAR = 6,
   IRREGULAR_SUBDIVIDED = 7,
   IRREGULAR_X = 8,
   IRREGULAR_X_SUBDIVIDED = 9,
   CROSS_2 = 10,
   CROSS_2_SUBDIVIDED = 11,
   CROSS_3 = 12,
   CROSS_3_SUBDIVIDED = 13,
   BISQUARE = 14,
   BISQUARE_SUBDIVIDED = 15,
   PAVEMENT = 16,
   PAVEMENT_SUBDIVIDED = 17,
};

// Regular window and footprint.

enum class CSW : int {
   NIL = 0,
   NORMALISED_EXPONENTIAL = 0,
   EXPONENTIAL = 1,
   TRIANGLE = 2,
   BOX = 3,
};

// Reference feature mixtures.

enum class CSF : int {
   NIL = 0,
   CONSTANT = 0,
   SIGNED_GABOR = 1,
   POSITIVE_GABOR = 2,
   PRIORITY = 3,
   NEIGHBOUR_MAX = 4,
   MARKOV_PLACEHOLDER = 5,
   RESERVED_PLACEHOLDER = 6,
};

// Output derived by CellStructureFX.

enum class CSM : int {
   NIL = 0,
   INTENSITY = 0,
   STRUCTURE = 1,
   CELL_DISTANCE = 2,
   CELL_ID = 3,
};

// Distance modes for ContourFX.

enum class CNM : int {
   NIL = 0,
   SIGNED = 0,
   INSIDE = 1,
   OUTSIDE = 2,
   UNSIGNED = 3,
};

// Boundary precision for ContourFX.

enum class CNE : int {
   NIL = 0,
   ANTI_ALIASED = 0,
   BINARY = 1,
};

// Units of the distances output by ContourFX.

enum class CNU : int {
   NIL = 0,
   PIXELS = 0,
   NORMALISED = 1,
};

// Rendering modes for IsoLineFX.

enum class ILM : int {
   NIL = 0,
   STROKE = 0,
   FILL = 1,
   BOTH = 2,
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
      auto field = &this->Class->Dictionary[13];
      return field->GetValue(this, &Value);
   }

   inline ERR getResolutionScale(double &Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->GetValue(this, &Value);
   }

   inline ERR getScaleFilter(VSM &Value) noexcept {
      auto field = &this->Class->Dictionary[2];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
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
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setMix(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[12];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSourceType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMixType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[0];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourSpace(const VCS Value) noexcept {
      auto field = &this->Class->Dictionary[13];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResolutionScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[6];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleFilter(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[2];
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

struct ScatterParticle {
   VSF    SourceType; // Input source type (REFERENCE, GRAPHIC, ALPHA, BKGD, BKGD_ALPHA, or NONE).
   int    EffectID;   // Object ID of an earlier FilterEffect when SourceType is REFERENCE.
   double X;          // Optional source rectangle left in primitive units.
   double Y;          // Optional source rectangle top in primitive units.
   double Width;      // Optional source rectangle width in primitive units; 0 selects the full source subregion.
   double Height;     // Optional source rectangle height in primitive units; 0 selects the full source subregion.
   double Weight;     // Non-negative selection weight.  Zero disables the entry without removing it.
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

   inline ERR getSurfaceMap(VFM &Value) noexcept {
      Value = *((VFM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getBitmap(OBJECTPTR &Value) noexcept {
      Value = *((OBJECTPTR *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getPath(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getViewBox(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHeightChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSurfaceMap(const VFM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBitmap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x08000301, Value);
   }

   inline ERR setPath(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setViewBox(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[23];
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

   inline ERR getOutputMode(FOM &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getSource(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getViewBox(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setAspectRatio(const ARF Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSourceName(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x00804208, &Value);
   }

   inline ERR setSource(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setViewBox(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[20];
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
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// GaborFX class definition

#define VER_GABORFX (1.000000)

class objGaborFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GABORFX;
   static constexpr CSTRING CLASS_NAME = "GaborFX";

   using create = kt::Create<objGaborFX>;
   objGaborFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getPhaseRate(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getFieldMode(GBF &Value) noexcept {
      Value = *((GBF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 216));
      return ERR::Okay;
   }

   inline ERR getFieldChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 220));
      return ERR::Okay;
   }

   inline ERR getFieldFilter(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->GetValue(this, &Value);
   }

   inline ERR getFieldType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->GetValue(this, &Value);
   }

   inline ERR getMode(GBM &Value) noexcept {
      Value = *((GBM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 228));
      return ERR::Okay;
   }

   inline ERR getProfile(FLP &Value) noexcept {
      Value = *((FLP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 232));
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

   inline ERR getWavelength(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getPeriodX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getPeriodY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getKernelCycles(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getDensity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 152));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getAngleJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 168));
      return ERR::Okay;
   }

   inline ERR getWavelengthJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getPhase(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getStripeWidth(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

   inline ERR getFieldStrength(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setPhaseRate(const double Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setFieldMode(const GBF Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldFilter(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setFieldType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const GBM Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setProfile(const FLP Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setWavelength(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setPeriodX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setPeriodY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setKernelCycles(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDensity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAngleJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWavelengthJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPhase(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStripeWidth(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFieldStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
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
      Value = *((WLF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getWorleyMetric(WLM &Value) noexcept {
      Value = *((WLM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 196));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 212));
      return ERR::Okay;
   }

   inline ERR getOctaveProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getOctaveCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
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

   inline ERR getSmoothness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getAnisotropy(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getOctaves(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 204));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setWorleyMode(const WLF Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWorleyMetric(const WLM Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOctaveProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setOctaveCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setCellWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCellHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPersistence(const double Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLacunarity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSmoothness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAnisotropy(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOctaves(const int Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// CellStructureFX class definition

#define VER_CELLSTRUCTUREFX (1.000000)

class objCellStructureFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CELLSTRUCTUREFX;
   static constexpr CSTRING CLASS_NAME = "CellStructureFX";

   using create = kt::Create<objCellStructureFX>;
   objCellStructureFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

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

   inline ERR getTiling(CST &Value) noexcept {
      Value = *((CST *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 332));
      return ERR::Okay;
   }

   inline ERR getWindowShape(CSW &Value) noexcept {
      Value = *((CSW *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 336));
      return ERR::Okay;
   }

   inline ERR getFeatureMixture(CSF &Value) noexcept {
      Value = *((CSF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 340));
      return ERR::Okay;
   }

   inline ERR getMode(CSM &Value) noexcept {
      Value = *((CSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 344));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 348));
      return ERR::Okay;
   }

   inline ERR getFieldMode(GBF &Value) noexcept {
      Value = *((GBF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 352));
      return ERR::Okay;
   }

   inline ERR getFieldChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 356));
      return ERR::Okay;
   }

   inline ERR getFieldFilter(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->GetValue(this, &Value);
   }

   inline ERR getFieldType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->GetValue(this, &Value);
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getCellSize(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getShiftX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getShiftY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getRescaleX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getCellularBlend(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getTileBlend(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getSmoothness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getWindowArity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 136));
      return ERR::Okay;
   }

   inline ERR getWindowNorm(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getWindowDecay(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 152));
      return ERR::Okay;
   }

   inline ERR getFeatureNorm(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getFeatureCorrelation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 168));
      return ERR::Okay;
   }

   inline ERR getFeatureAnisotropy(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getFeatureDecay(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getFeatureDecayVariation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getFeatureCycles(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

   inline ERR getFeatureInversion(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getFeatureThickness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 216));
      return ERR::Okay;
   }

   inline ERR getFeatureCurvature(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getFeatureAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 232));
      return ERR::Okay;
   }

   inline ERR getFeatureOrientation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 240));
      return ERR::Okay;
   }

   inline ERR getCarrierPhase(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getCarrierPhaseJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 256));
      return ERR::Okay;
   }

   inline ERR getWarpAmplitude(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 264));
      return ERR::Okay;
   }

   inline ERR getWarpGain(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 272));
      return ERR::Okay;
   }

   inline ERR getWarpFrequency(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 280));
      return ERR::Okay;
   }

   inline ERR getThreshold(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 288));
      return ERR::Okay;
   }

   inline ERR getThresholdSoftness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 296));
      return ERR::Okay;
   }

   inline ERR getFieldStrength(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 304));
      return ERR::Okay;
   }

   inline ERR getResolution(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 312));
      return ERR::Okay;
   }

   inline ERR getFeatureMinKernels(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 316));
      return ERR::Okay;
   }

   inline ERR getFeatureMaxKernels(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 320));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 324));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 328));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setTiling(const CST Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWindowShape(const CSW Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFeatureMixture(const CSF Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const CSM Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldMode(const GBF Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldFilter(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setFieldType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setCellSize(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setShiftX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setShiftY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRescaleX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCellularBlend(const double Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTileBlend(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSmoothness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWindowArity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWindowNorm(const double Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWindowDecay(const double Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureNorm(const double Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureCorrelation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureAnisotropy(const double Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureDecay(const double Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureDecayVariation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureCycles(const double Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureInversion(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureThickness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureCurvature(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFeatureOrientation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCarrierPhase(const double Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCarrierPhaseJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWarpAmplitude(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWarpGain(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWarpFrequency(const double Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setThreshold(const double Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setThresholdSoftness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFieldStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setResolution(const int Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFeatureMinKernels(const int Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFeatureMaxKernels(const int Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// ToneMapFX class definition

#define VER_TONEMAPFX (1.000000)

class objToneMapFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TONEMAPFX;
   static constexpr CSTRING CLASS_NAME = "ToneMapFX";

   using create = kt::Create<objToneMapFX>;
   objToneMapFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getExposure(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getWhitePoint(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getOperator(TMO &Value) noexcept {
      Value = *((TMO *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 20));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setExposure(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWhitePoint(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOperator(const TMO Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// GradeFX class definition

#define VER_GRADEFX (1.000000)

class objGradeFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::GRADEFX;
   static constexpr CSTRING CLASS_NAME = "GradeFX";

   using create = kt::Create<objGradeFX>;
   objGradeFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getHue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSaturation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getLightness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getBrightness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getContrast(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getGamma(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getBlackPoint(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getWhitePoint(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getOutputBlack(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getOutputWhite(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getPreserveColour(PCM &Value) noexcept {
      Value = *((PCM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getColourModel(GCM &Value) noexcept {
      Value = *((GCM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 84));
      return ERR::Okay;
   }

   inline ERR getExposure(double &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setHue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSaturation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLightness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setBrightness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setContrast(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGamma(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setBlackPoint(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWhitePoint(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOutputBlack(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOutputWhite(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPreserveColour(const PCM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourModel(const GCM Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setExposure(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// ChannelFX class definition

#define VER_CHANNELFX (1.000000)

class objChannelFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CHANNELFX;
   static constexpr CSTRING CLASS_NAME = "ChannelFX";

   using create = kt::Create<objChannelFX>;
   objChannelFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getFirstValue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSecondValue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getThirdValue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getAlphaValue(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getOperation(CHO &Value) noexcept {
      Value = *((CHO *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getColourModel(CHM &Value) noexcept {
      Value = *((CHM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 36));
      return ERR::Okay;
   }

   inline ERR getChannel(CHC &Value) noexcept {
      Value = *((CHC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getGamutMode(CGM &Value) noexcept {
      Value = *((CGM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 44));
      return ERR::Okay;
   }

   inline ERR getFirstChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getSecondChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 52));
      return ERR::Okay;
   }

   inline ERR getThirdChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getAlphaChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 60));
      return ERR::Okay;
   }

   inline ERR getFirst(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->GetValue(this, &Value);
   }

   inline ERR getFirstType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->GetValue(this, &Value);
   }

   inline ERR getSecond(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->GetValue(this, &Value);
   }

   inline ERR getSecondType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->GetValue(this, &Value);
   }

   inline ERR getThird(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getThirdType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->GetValue(this, &Value);
   }

   inline ERR getAlpha(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getAlphaType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setFirstValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSecondValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setThirdValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAlphaValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOperation(const CHO Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourModel(const CHM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const CHC Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setGamutMode(const CGM Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFirstChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSecondChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setThirdChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFirst(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setFirstType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSecond(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setSecondType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setThird(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setThirdType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlpha(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setAlphaType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[23];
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
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setMode(const CM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setValues(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[20];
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
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->GetValue(this, &Value);
   }

   inline ERR getMaskChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->GetValue(this, &Value);
   }

   inline ERR getAlphaMode(CAM &Value) noexcept {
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
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOperator(const OP Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAmount(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAmountMask(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMaskChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaMode(const CAM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setK1(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setK2(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setK3(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setK4(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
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
      auto field = &this->Class->Dictionary[31];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setEdgeMode(const EM Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setDivisorMode(const CDM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBias(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDivisor(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatrixRows(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMatrixColumns(const int Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPreserveAlpha(const int Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTargetX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTargetY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setUnitX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setUnitY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatrix(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[31];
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
      auto field = &this->Class->Dictionary[28];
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
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setXChannel(const CMP Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setYChannel(const CMP Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setNormalConvention(const NMC Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setNeutralX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setNeutralY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setVectorMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

};

// CustomFX class definition

#define VER_CUSTOMFX (1.000000)

class objCustomFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CUSTOMFX;
   static constexpr CSTRING CLASS_NAME = "CustomFX";

   using create = kt::Create<objCustomFX>;
   objCustomFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR getKey(std::string_view Key, std::string &Value) noexcept {
      struct acGetKey args = { Key, &Value };
      auto error = Action(AC::GetKey, this, &args);
      if (error != ERR::Okay) Value.clear();
      return error;
   }
   inline ERR init() noexcept { return InitObject(this); }
   inline ERR refresh() noexcept { return Action(AC::Refresh, this, nullptr); }
   inline ERR acSetKey(std::string_view FieldName, std::string_view Value) noexcept {
      struct acSetKey args = { FieldName, Value };
      return Action(AC::SetKey, this, &args);
   }

   // Customised field getting

   inline ERR getDrawCallback(FUNCTION * &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getParameterDef(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setDrawCallback(const FUNCTION Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_FUNCTION, &Value);
   }

   inline ERR setParameterDef(const std::string_view &Value) noexcept {
      if (this->initialised()) return ERR::ImmutableField;
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x00804508, &Value);
   }

};

// ContourFX class definition

#define VER_CONTOURFX (1.000000)

class objContourFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::CONTOURFX;
   static constexpr CSTRING CLASS_NAME = "ContourFX";

   using create = kt::Create<objContourFX>;
   objContourFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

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

   inline ERR getThreshold(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getMode(CNM &Value) noexcept {
      Value = *((CNM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getPrecision(CNE &Value) noexcept {
      Value = *((CNE *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 84));
      return ERR::Okay;
   }

   inline ERR getUnits(CNU &Value) noexcept {
      Value = *((CNU *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 92));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 100));
      return ERR::Okay;
   }

   inline ERR getProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getProfileCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getRange(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setThreshold(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMode(const CNM Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPrecision(const CNE Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setUnits(const CNU Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setProfileCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setRange(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// EdgeFX class definition

#define VER_EDGEFX (1.000000)

class objEdgeFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::EDGEFX;
   static constexpr CSTRING CLASS_NAME = "EdgeFX";

   using create = kt::Create<objEdgeFX>;
   objEdgeFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStrength(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getMethod(FDM &Value) noexcept {
      Value = *((FDM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 68));
      return ERR::Okay;
   }

   inline ERR getOutputMode(EOM &Value) noexcept {
      Value = *((EOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 76));
      return ERR::Okay;
   }

   inline ERR getUnitX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getUnitY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getHeightScale(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMethod(const FDM Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const EOM Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setUnitX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setUnitY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeightScale(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

};

// FeedbackFX class definition

#define VER_FEEDBACKFX (1.000000)

class objFeedbackFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FEEDBACKFX;
   static constexpr CSTRING CLASS_NAME = "FeedbackFX";

   using create = kt::Create<objFeedbackFX>;
   objFeedbackFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR reset() noexcept { return Action(AC::Reset, this, nullptr); }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getResizeMode(FBR &Value) noexcept {
      Value = *((FBR *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 124));
      return ERR::Okay;
   }

   inline ERR getCoordinateSpace(FBC &Value) noexcept {
      Value = *((FBC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getTimeMode(FBT &Value) noexcept {
      Value = *((FBT *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 136));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 140));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getXOffset(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getYOffset(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getFeedbackSource(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->GetValue(this, &Value);
   }

   inline ERR getOriginRef(objVector * &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getOriginRefName(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getDecay(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getReferenceRate(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getMaxDeltaTime(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getDeltaTime(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getRotate(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getScaleX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getScaleY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getPaused(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 132));
      return ERR::Okay;
   }

   inline ERR getFrameCount(int64_t &Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getHasState(int &Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResizeMode(const FBR Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCoordinateSpace(const FBC Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTimeMode(const FBT Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setXOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setYOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setFeedbackSource(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOriginRef(objVector * Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOriginRefName(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setDecay(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setReferenceRate(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMaxDeltaTime(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDeltaTime(const double Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRotate(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPaused(const int Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// IsoLineFX class definition

#define VER_ISOLINEFX (1.000000)

class objIsoLineFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::ISOLINEFX;
   static constexpr CSTRING CLASS_NAME = "IsoLineFX";

   using create = kt::Create<objIsoLineFX>;
   objIsoLineFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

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

   inline ERR getStrokeWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getDashOffset(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getLevelMin(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getLevelMax(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getMiterLimit(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getTolerance(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getSmoothness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getStrokeColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getFillColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getBackgroundColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getCount(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getMode(ILM &Value) noexcept {
      Value = *((ILM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 180));
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getLineCap(VLC &Value) noexcept {
      Value = *((VLC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 188));
      return ERR::Okay;
   }

   inline ERR getLineJoin(VLJ &Value) noexcept {
      Value = *((VLJ *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getLevels(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getDashArray(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setStrokeWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setDashOffset(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setLevelMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLevelMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMiterLimit(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTolerance(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSmoothness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStrokeColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setFillColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setBackgroundColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setCount(const int Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const ILM Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLineCap(const VLC Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLineJoin(const VLJ Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setLevels(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setDashArray(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x80101308, &Value);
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
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// FlowFX class definition

#define VER_FLOWFX (1.000000)

class objFlowFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FLOWFX;
   static constexpr CSTRING CLASS_NAME = "FlowFX";

   using create = kt::Create<objFlowFX>;
   objFlowFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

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

   inline ERR getMode(FLM &Value) noexcept {
      Value = *((FLM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 336));
      return ERR::Okay;
   }

   inline ERR getFieldMode(FLD &Value) noexcept {
      Value = *((FLD *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 340));
      return ERR::Okay;
   }

   inline ERR getFieldFilter(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->GetValue(this, &Value);
   }

   inline ERR getFieldType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getFieldChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 344));
      return ERR::Okay;
   }

   inline ERR getCombineMode(FLC &Value) noexcept {
      Value = *((FLC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 348));
      return ERR::Okay;
   }

   inline ERR getContent(FLK &Value) noexcept {
      Value = *((FLK *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 352));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 356));
      return ERR::Okay;
   }

   inline ERR getEasing(GEZ &Value) noexcept {
      Value = *((GEZ *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 360));
      return ERR::Okay;
   }

   inline ERR getStacking(FLS &Value) noexcept {
      Value = *((FLS *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 364));
      return ERR::Okay;
   }

   inline ERR getLineCap(VLC &Value) noexcept {
      Value = *((VLC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 368));
      return ERR::Okay;
   }

   inline ERR getFlags(FLF &Value) noexcept {
      Value = *((FLF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 396));
      return ERR::Okay;
   }

   inline ERR getProfileCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->GetValue(this, &Value);
   }

   inline ERR getProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getSeed(int64_t &Value) noexcept {
      Value = *((int64_t *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getWavelengthX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getWavelengthY(Unit &Value) noexcept {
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

   inline ERR getCellWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getCellHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getStepLength(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getStrandWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getMinSeparation(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getMinGap(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getFoldLength(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getPersistence(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 240));
      return ERR::Okay;
   }

   inline ERR getLacunarity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 256));
      return ERR::Okay;
   }

   inline ERR getFieldStrength(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 264));
      return ERR::Okay;
   }

   inline ERR getDensity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 272));
      return ERR::Okay;
   }

   inline ERR getJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 280));
      return ERR::Okay;
   }

   inline ERR getStepsJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 288));
      return ERR::Okay;
   }

   inline ERR getWidthJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 296));
      return ERR::Okay;
   }

   inline ERR getTaper(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 304));
      return ERR::Okay;
   }

   inline ERR getPeakHeight(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 312));
      return ERR::Okay;
   }

   inline ERR getHeightJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 320));
      return ERR::Okay;
   }

   inline ERR getLayerScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 328));
      return ERR::Okay;
   }

   inline ERR getOctaves(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 372));
      return ERR::Okay;
   }

   inline ERR getSteps(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 376));
      return ERR::Okay;
   }

   inline ERR getBidirectional(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 380));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 384));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 388));
      return ERR::Okay;
   }

   inline ERR getLayers(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 392));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setMode(const FLM Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldMode(const FLD Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldFilter(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setFieldType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFieldChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCombineMode(const FLC Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setContent(const FLK Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEasing(const GEZ Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setStacking(const FLS Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLineCap(const VLC Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFlags(const FLF Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setProfileCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setWavelengthX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWavelengthY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCellWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCellHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setStepLength(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setStrandWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setMinSeparation(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setMinGap(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setFoldLength(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setPersistence(const double Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLacunarity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFieldStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDensity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStepsJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWidthJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTaper(const double Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPeakHeight(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLayerScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOctaves(const int Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSteps(const int Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBidirectional(const int Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLayers(const int Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// GradientMapFX class definition

#define VER_GRADIENTMAPFX (1.000000)

// GradientMapFX methods

namespace gmfx {
struct SetAdjustment { CM Mode; kt::vector<double> *Values; static const AC id = AC(-10); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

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
   inline ERR setAdjustment(CM Mode, kt::vector<double> &Values) noexcept {
      struct gmfx::SetAdjustment args = { Mode, &Values };
      ERR error = Action(AC(-10), this, &args);
      return error;
   }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getSpreadMethod(VSPREAD &Value) noexcept {
      Value = *((VSPREAD *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 108));
      return ERR::Okay;
   }

   inline ERR getColourMode(CM &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAlphaMode(GMA &Value) noexcept {
      Value = *((GMA *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getInterpolation(GCI &Value) noexcept {
      Value = *((GCI *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 116));
      return ERR::Okay;
   }

   inline ERR getHueMethod(GHM &Value) noexcept {
      Value = *((GHM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getEasing(GEZ &Value) noexcept {
      Value = *((GEZ *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 124));
      return ERR::Okay;
   }

   inline ERR getGradient(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getProfileCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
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

   inline ERR getGamma(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getResolution(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getReverse(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getColourValues(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSpreadMethod(const VSPREAD Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourMode(const CM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaMode(const GMA Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setInterpolation(const GCI Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHueMethod(const GHM Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEasing(const GEZ Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setGradient(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setProfileCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setInputMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInputMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRepeat(const double Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGamma(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setResolution(const double Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setReverse(const int Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourValues(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, 0x80101308, &Value);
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

   inline ERR getLightSource(LLS &Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->GetValue(this, &Value);
   }

   inline ERR getMaterialModel(LMM &Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->GetValue(this, &Value);
   }

   inline ERR getRoughness(double &Value) noexcept {
      auto field = &this->Class->Dictionary[69];
      return field->GetValue(this, &Value);
   }

   inline ERR getMetallicChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getReflectivityChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->GetValue(this, &Value);
   }

   inline ERR getMetallicMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->GetValue(this, &Value);
   }

   inline ERR getReflectivityMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->GetValue(this, &Value);
   }

   inline ERR getFeatures(LFX &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAmbient(struct FRGB * &Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalConvention(NMC &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->GetValue(this, &Value);
   }

   inline ERR getOcclusionChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getRoughnessChannel(MCH &Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapMode(MTC &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapProjection(MTP &Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapAxisX(double &Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapAxisY(double &Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapAxisZ(double &Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapBrightness(double &Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapRotation(double &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapSaturation(double &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getReflectionBlur(double &Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->GetValue(this, &Value);
   }

   inline ERR getReflectivity(double &Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->GetValue(this, &Value);
   }

   inline ERR getAORadius(double &Value) noexcept {
      auto field = &this->Class->Dictionary[67];
      return field->GetValue(this, &Value);
   }

   inline ERR getAOStrength(double &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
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

   inline ERR getCavity(double &Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->GetValue(this, &Value);
   }

   inline ERR getDetail(double &Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->GetValue(this, &Value);
   }

   inline ERR getPenumbra(double &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->GetValue(this, &Value);
   }

   inline ERR getIntensity(double &Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->GetValue(this, &Value);
   }

   inline ERR getSpecularConstant(double &Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->GetValue(this, &Value);
   }

   inline ERR getMetalness(double &Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->GetValue(this, &Value);
   }

   inline ERR getFresnel(double &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getWrap(double &Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->GetValue(this, &Value);
   }

   inline ERR getAnisotropy(double &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->GetValue(this, &Value);
   }

   inline ERR getAnisotropyAngle(double &Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapEffect(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->GetValue(this, &Value);
   }

   inline ERR getMatcapPath(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalStrength(double &Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->GetValue(this, &Value);
   }

   inline ERR getOcclusionMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->GetValue(this, &Value);
   }

   inline ERR getOcclusionStrength(double &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->GetValue(this, &Value);
   }

   inline ERR getRoughnessMap(OBJECTPTR &Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setType(const LT Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setLightSource(const LLS Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMaterialModel(const LMM Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRoughness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[69];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMetallicChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setReflectivityChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMetallicMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setReflectivityMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setFeatures(const LFX Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAmbient(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[65];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setNormalConvention(const NMC Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOcclusionChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRoughnessChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMatcapMode(const MTC Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMatcapProjection(const MTP Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMatcapAxisX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcapAxisY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcapAxisZ(const double Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcapBrightness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcapRotation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcapSaturation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setReflectionBlur(const double Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setReflectivity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAORadius(const double Value) noexcept {
      auto field = &this->Class->Dictionary[67];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAOStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setConstant(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setExponent(const double Value) noexcept {
      auto field = &this->Class->Dictionary[68];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setUnitX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setUnitY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCavity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDetail(const double Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPenumbra(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setIntensity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSpecularConstant(const double Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMetalness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFresnel(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWrap(const double Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAnisotropy(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAnisotropyAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMatcap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setMatcapEffect(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setMatcapPath(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->WriteValue(this, field, 0x00904308, &Value);
   }

   inline ERR setNormalMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setNormalStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOcclusionMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOcclusionStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRoughnessMap(OBJECTPTR Value) noexcept {
      auto field = &this->Class->Dictionary[66];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

};

// LookupFX class definition

#define VER_LOOKUPFX (1.000000)

class objLookupFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::LOOKUPFX;
   static constexpr CSTRING CLASS_NAME = "LookupFX";

   using create = kt::Create<objLookupFX>;
   objLookupFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getScaleX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getScaleY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getOffsetX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getOffsetY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getCoordinateMode(LCM &Value) noexcept {
      Value = *((LCM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getXChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 36));
      return ERR::Okay;
   }

   inline ERR getYChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 44));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getAntialias(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 52));
      return ERR::Okay;
   }

   inline ERR getXMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getYMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->GetValue(this, &Value);
   }

   inline ERR getCoordinates(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setScaleX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setScaleY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffsetX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffsetY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCoordinateMode(const LCM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setXChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setYChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAntialias(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setXMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setYMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setCoordinates(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, 0x08100309, Value);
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

   inline ERR getExpression(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getExpressionError(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getThird(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getThirdType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }

   inline ERR getValueA(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->GetValue(this, &Value);
   }

   inline ERR getValueB(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->GetValue(this, &Value);
   }

   inline ERR getValueC(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOperator(const MTH Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaMode(const MAM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setDomainPolicy(const MDP Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setExpression(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setThird(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setThirdType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setValueA(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setValueB(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setValueC(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[25];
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
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getLayers(std::span<struct MergeLayer> &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setSourceList(std::span<const struct MergeSource> Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

   inline ERR setLayers(std::span<const struct MergeLayer> Value) noexcept {
      auto field = &this->Class->Dictionary[20];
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
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOperator(const MOP Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setKernelShape(const MKS Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannelMode(const MCM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRadiusX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRadiusY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// DiffusionFX class definition

#define VER_DIFFUSIONFX (1.000000)

class objDiffusionFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::DIFFUSIONFX;
   static constexpr CSTRING CLASS_NAME = "DiffusionFX";

   using create = kt::Create<objDiffusionFX>;
   objDiffusionFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getBlur(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getEdgeScale(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getSampleDistance(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getThreshold(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getLowThreshold(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getMaskThreshold(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getBarrierStrength(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getBarrierSharpness(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getGradientPower(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getGradientGain(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getMode(DFM &Value) noexcept {
      Value = *((DFM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getBlurMode(DFB &Value) noexcept {
      Value = *((DFB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 124));
      return ERR::Okay;
   }

   inline ERR getInterpolation(GCI &Value) noexcept {
      Value = *((GCI *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 132));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 136));
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 140));
      return ERR::Okay;
   }

   inline ERR getBorderPin(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getEdgeMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->GetValue(this, &Value);
   }

   inline ERR getEdgeMapType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getMaskMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->GetValue(this, &Value);
   }

   inline ERR getMaskMapType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getBarrierMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->GetValue(this, &Value);
   }

   inline ERR getBarrierMapType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setBlur(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setEdgeScale(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSampleDistance(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setThreshold(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLowThreshold(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMaskThreshold(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setBarrierStrength(const double Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setBarrierSharpness(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGradientPower(const double Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGradientGain(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMode(const DFM Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBlurMode(const DFB Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setInterpolation(const GCI Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBorderPin(const int Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setEdgeMapType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMaskMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setMaskMapType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBarrierMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setBarrierMapType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// SlopeBlurFX class definition

#define VER_SLOPEBLURFX (1.000000)

class objSlopeBlurFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SLOPEBLURFX;
   static constexpr CSTRING CLASS_NAME = "SlopeBlurFX";

   using create = kt::Create<objSlopeBlurFX>;
   objSlopeBlurFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getIntensity(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getHeightScale(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getUnitX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getUnitY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getSamples(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getMode(SBM &Value) noexcept {
      Value = *((SBM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 76));
      return ERR::Okay;
   }

   inline ERR getRankMode(PRM &Value) noexcept {
      Value = *((PRM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getMethod(FDM &Value) noexcept {
      Value = *((FDM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 84));
      return ERR::Okay;
   }

   inline ERR getSlopeChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getSlopeEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 92));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 100));
      return ERR::Okay;
   }

   inline ERR getSlopeMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getSlopeMapType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setIntensity(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeightScale(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setUnitX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setUnitY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSamples(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const SBM Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRankMode(const PRM Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMethod(const FDM Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSlopeChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSlopeEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSlopeMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setSlopeMapType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// MotionBlurFX class definition

#define VER_MOTIONBLURFX (1.000000)

class objMotionBlurFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::MOTIONBLURFX;
   static constexpr CSTRING CLASS_NAME = "MotionBlurFX";

   using create = kt::Create<objMotionBlurFX>;
   objMotionBlurFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getLength(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getSpread(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getKernel(MBK &Value) noexcept {
      Value = *((MBK *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 36));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setLength(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSpread(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setKernel(const MBK Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// TransformFX class definition

#define VER_TRANSFORMFX (1.000000)

class objTransformFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::TRANSFORMFX;
   static constexpr CSTRING CLASS_NAME = "TransformFX";

   using create = kt::Create<objTransformFX>;
   objTransformFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 36));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }

   inline ERR getOriginRef(objVector * &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getOriginRefName(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getMatrix(std::span<double> &Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->GetValue(this, &Value);
   }

   inline ERR getXOffset(double &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getYOffset(double &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOriginRef(objVector * Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOriginRefName(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setMatrix(std::span<const double> Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, 0x80101308, &Value);
   }

   inline ERR setTransform(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, 0x00804208, &Value);
   }

   inline ERR setXOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setYOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// HalftoneFX class definition

#define VER_HALFTONEFX (1.000000)

class objHalftoneFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::HALFTONEFX;
   static constexpr CSTRING CLASS_NAME = "HalftoneFX";

   using create = kt::Create<objHalftoneFX>;
   objHalftoneFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getSpacing(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getStrokeWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getSwirlRadius(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getDotOffsetX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getDotOffsetY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getSwirl(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getDotAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getInputMin(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 136));
      return ERR::Okay;
   }

   inline ERR getInputMax(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getGamma(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 152));
      return ERR::Okay;
   }

   inline ERR getDotScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getModulation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 168));
      return ERR::Okay;
   }

   inline ERR getOpacity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getShade(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getThresholdMin(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getThresholdMax(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

   inline ERR getInkColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getPaperColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getLattice(HTL &Value) noexcept {
      Value = *((HTL *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 240));
      return ERR::Okay;
   }

   inline ERR getShape(HTD &Value) noexcept {
      Value = *((HTD *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 244));
      return ERR::Okay;
   }

   inline ERR getChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getPolarity(HTP &Value) noexcept {
      Value = *((HTP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 252));
      return ERR::Okay;
   }

   inline ERR getSampleMode(HTA &Value) noexcept {
      Value = *((HTA *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 256));
      return ERR::Okay;
   }

   inline ERR getToneResponse(HTR &Value) noexcept {
      Value = *((HTR *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 260));
      return ERR::Okay;
   }

   inline ERR getColourSource(HTC &Value) noexcept {
      Value = *((HTC *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 264));
      return ERR::Okay;
   }

   inline ERR getOrder(HTO &Value) noexcept {
      Value = *((HTO *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 268));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 272));
      return ERR::Okay;
   }

   inline ERR getToneMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setSpacing(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setStrokeWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSwirlRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setDotOffsetX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setDotOffsetY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSwirl(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDotAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInputMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInputMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGamma(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setDotScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setModulation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setShade(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setThresholdMin(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setThresholdMax(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInkColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setPaperColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setLattice(const HTL Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setShape(const HTD Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPolarity(const HTP Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSampleMode(const HTA Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setToneResponse(const HTR Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourSource(const HTC Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOrder(const HTO Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setToneMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x08100309, Value);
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

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 316));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 320));
      return ERR::Okay;
   }

   inline ERR getElementMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->GetValue(this, &Value);
   }

   inline ERR getJointMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->GetValue(this, &Value);
   }

   inline ERR getBevelProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getBevelCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->GetValue(this, &Value);
   }

   inline ERR getEdgeProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getEdgeCurve(objFilterCurve * &Value) noexcept {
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

   inline ERR getHueJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getChromaJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 232));
      return ERR::Okay;
   }

   inline ERR getLightJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 240));
      return ERR::Okay;
   }

   inline ERR getHeightJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 324));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 328));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setElementColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setJointColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setAlternateColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setLayout(const LAY Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setMode(const LMD Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFillMode(const LFM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setElementMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setJointMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setBevelProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setBevelCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setEdgeProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setEdgeCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setElementWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setElementHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setJointWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setBevelWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCornerRadius(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setEdgeSoftness(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRowOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setElementHeightValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJointHeightValue(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHueJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setChromaJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLightJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// PercentileFX class definition

#define VER_PERCENTILEFX (1.000000)

class objPercentileFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::PERCENTILEFX;
   static constexpr CSTRING CLASS_NAME = "PercentileFX";

   using create = kt::Create<objPercentileFX>;
   objPercentileFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getRadiusX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getRadiusY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getPercentile(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getKernelShape(MKS &Value) noexcept {
      Value = *((MKS *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getRankMode(PRM &Value) noexcept {
      Value = *((PRM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 44));
      return ERR::Okay;
   }

   inline ERR getAlphaMode(PAM &Value) noexcept {
      Value = *((PAM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 52));
      return ERR::Okay;
   }

   inline ERR getScope(PRS &Value) noexcept {
      Value = *((PRS *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setRadiusX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setRadiusY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setPercentile(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setKernelShape(const MKS Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setRankMode(const PRM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAlphaMode(const PAM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setScope(const PRS Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// RadialBlurFX class definition

#define VER_RADIALBLURFX (1.000000)

class objRadialBlurFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::RADIALBLURFX;
   static constexpr CSTRING CLASS_NAME = "RadialBlurFX";

   using create = kt::Create<objRadialBlurFX>;
   objRadialBlurFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getZoom(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getMode(RBM &Value) noexcept {
      Value = *((RBM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 52));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }

   inline ERR getOriginRef(objVector * &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->GetValue(this, &Value);
   }

   inline ERR getOriginRefName(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setZoom(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setMode(const RBM Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOriginRef(objVector * Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setOriginRefName(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

};

// RefractionFX class definition

#define VER_REFRACTIONFX (1.000000)

class objRefractionFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::REFRACTIONFX;
   static constexpr CSTRING CLASS_NAME = "RefractionFX";

   using create = kt::Create<objRefractionFX>;
   objRefractionFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getOutsideIOR(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getInsideIOR(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getHeightChannel(MCH &Value) noexcept {
      Value = *((MCH *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getHeightEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 84));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 92));
      return ERR::Okay;
   }

   inline ERR getHeightMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->GetValue(this, &Value);
   }

   inline ERR getHeightMapType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->GetValue(this, &Value);
   }

   inline ERR getHeightScale(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getThickness(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getUnitX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getUnitY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setOutsideIOR(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInsideIOR(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightChannel(const MCH Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHeightEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHeightMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setHeightMapType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setHeightScale(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setThickness(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setUnitX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setUnitY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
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
      auto field = &this->Class->Dictionary[27];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getGreenTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getBlueTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getAlphaTransfer(struct RemapTransfer * &Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getCompliance(FXC &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getPreserveColour(PCM &Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getProfileCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->GetValue(this, &Value);
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setRedTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setGreenTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setBlueTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setAlphaTransfer(const struct RemapTransfer & Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setCompliance(const FXC Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPreserveColour(const PCM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setProfileCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

};

// ScatterFX class definition

#define VER_SCATTERFX (1.000000)

class objScatterFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SCATTERFX;
   static constexpr CSTRING CLASS_NAME = "ScatterFX";

   using create = kt::Create<objScatterFX>;
   objScatterFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getBkgdColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 216));
      return ERR::Okay;
   }

   inline ERR getTint(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 232));
      return ERR::Okay;
   }

   inline ERR getBlendMode(OP &Value) noexcept {
      Value = *((OP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 252));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 268));
      return ERR::Okay;
   }

   inline ERR getParticles(std::span<struct ScatterParticle> &Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->GetValue(this, &Value);
   }

   inline ERR getBkgdFilter(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->GetValue(this, &Value);
   }

   inline ERR getBkgdType(VSF &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getSeed(int64_t &Value) noexcept {
      Value = *((int64_t *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getCellWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 8));
      return ERR::Okay;
   }

   inline ERR getCellHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 24));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 40));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 56));
      return ERR::Okay;
   }

   inline ERR getSize(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 72));
      return ERR::Okay;
   }

   inline ERR getDensity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getSizeJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getRotation(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getRotationJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getAspectJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getOpacity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 136));
      return ERR::Okay;
   }

   inline ERR getTintAmount(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getHueJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 152));
      return ERR::Okay;
   }

   inline ERR getChromaJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getLightJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 168));
      return ERR::Okay;
   }

   inline ERR getFlipX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getFlipY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getLayerScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getLayerOpacity(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

   inline ERR getSpacing(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getLayers(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 256));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 260));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 264));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setBkgdColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setTint(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setBlendMode(const OP Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setParticles(std::span<const struct ScatterParticle> Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, 0x00101318, &Value);
   }

   inline ERR setBkgdFilter(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setBkgdType(const VSF Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setCellWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCellHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSize(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setDensity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSizeJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRotation(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setRotationJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAspectJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTintAmount(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHueJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setChromaJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLightJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFlipX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFlipY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLayerScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLayerOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSpacing(const double Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLayers(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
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

// SymmetryFX class definition

#define VER_SYMMETRYFX (1.000000)

class objSymmetryFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::SYMMETRYFX;
   static constexpr CSTRING CLASS_NAME = "SymmetryFX";

   using create = kt::Create<objSymmetryFX>;
   objSymmetryFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getCellWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getCellHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getSourceCX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getSourceCY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getSourceScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 104));
      return ERR::Okay;
   }

   inline ERR getShape(SYM &Value) noexcept {
      Value = *((SYM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getEdgeMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 116));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 120));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setCellWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setCellHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSourceCX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSourceCY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setSourceScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setShape(const SYM Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setEdgeMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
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

   inline ERR getRepeatMode(FEM &Value) noexcept {
      Value = *((FEM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 100));
      return ERR::Okay;
   }

   inline ERR getTileX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getTileY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 16));
      return ERR::Okay;
   }

   inline ERR getTileWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getTileHeight(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 48));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 80));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setRepeatMode(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTileX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setTileY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setTileWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setTileHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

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

   inline ERR getPhaseRate(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 200));
      return ERR::Okay;
   }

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

   inline ERR getFlags(TBF &Value) noexcept {
      Value = *((TBF *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getOctaveProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getOctaveCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->GetValue(this, &Value);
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

   inline ERR getPhasePeriod(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 172));
      return ERR::Okay;
   }

   inline ERR getPeriodX(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getPeriodY(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 184));
      return ERR::Okay;
   }

   inline ERR getPhase(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setPhaseRate(const double Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setType(const TB Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setCompliance(const FXC Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFlags(const TBF Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOctaveProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setOctaveCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setFX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOctaves(const int Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setSeed(const int Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setStitch(const int Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPersistence(const double Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLacunarity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setAmplitude(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOffset(const double Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setNormalise(const int Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPhasePeriod(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const double Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPeriodY(const double Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPhase(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

};

// WeaveFX class definition

#define VER_WEAVEFX (1.000000)

class objWeaveFX : public objFilterEffect {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::WEAVEFX;
   static constexpr CSTRING CLASS_NAME = "WeaveFX";

   using create = kt::Create<objWeaveFX>;
   objWeaveFX(objMetaClass *pClass, OBJECTID pUID) noexcept : objFilterEffect(pClass, pUID) {}

   // Action stubs

   inline ERR draw() noexcept { return Action(AC::Draw, this, nullptr); }
   inline ERR drawArea(int X, int Y, int Width, int Height) noexcept {
      struct acDraw args = { X, Y, Width, Height };
      return Action(AC::Draw, this, &args);
   }
   inline ERR init() noexcept { return InitObject(this); }

   // Customised field getting

   inline ERR getStops(std::span<GradientStop> &Value) noexcept {
      auto ktv = (kt::vector<GradientStop> *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 64);
      Value = std::span<GradientStop>(ktv->data(), ktv->size());
      return ERR::Okay;
   }

   inline ERR getWarpColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 328));
      return ERR::Okay;
   }

   inline ERR getWeftColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 344));
      return ERR::Okay;
   }

   inline ERR getGapColour(struct FRGB * &Value) noexcept {
      Value = ((struct FRGB *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 360));
      return ERR::Okay;
   }

   inline ERR getPattern(WVP &Value) noexcept {
      Value = *((WVP *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 376));
      return ERR::Okay;
   }

   inline ERR getContent(WVK &Value) noexcept {
      Value = *((WVK *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 380));
      return ERR::Okay;
   }

   inline ERR getOutputMode(FOM &Value) noexcept {
      Value = *((FOM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 384));
      return ERR::Okay;
   }

   inline ERR getFillMode(LFM &Value) noexcept {
      Value = *((LFM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 388));
      return ERR::Okay;
   }

   inline ERR getResampleMethod(VSM &Value) noexcept {
      Value = *((VSM *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 392));
      return ERR::Okay;
   }

   inline ERR getWarpMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->GetValue(this, &Value);
   }

   inline ERR getWeftMap(objFilterEffect * &Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->GetValue(this, &Value);
   }

   inline ERR getProfileCurve(objFilterCurve * &Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->GetValue(this, &Value);
   }

   inline ERR getProfile(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }

   inline ERR getColourMap(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 0));
      return ERR::Okay;
   }

   inline ERR getDraft(std::string_view &Value) noexcept {
      Value = *((std::string *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 32));
      return ERR::Okay;
   }

   inline ERR getSeed(int64_t &Value) noexcept {
      Value = *((int64_t *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 88));
      return ERR::Okay;
   }

   inline ERR getWarpSpacing(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 96));
      return ERR::Okay;
   }

   inline ERR getWeftSpacing(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 112));
      return ERR::Okay;
   }

   inline ERR getWarpWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 128));
      return ERR::Okay;
   }

   inline ERR getWeftWidth(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 144));
      return ERR::Okay;
   }

   inline ERR getOriginX(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 160));
      return ERR::Okay;
   }

   inline ERR getOriginY(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 176));
      return ERR::Okay;
   }

   inline ERR getWobbleScale(Unit &Value) noexcept {
      Value = *((Unit *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 192));
      return ERR::Okay;
   }

   inline ERR getAngle(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 208));
      return ERR::Okay;
   }

   inline ERR getCrimp(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 216));
      return ERR::Okay;
   }

   inline ERR getPeakHeight(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 224));
      return ERR::Okay;
   }

   inline ERR getGapHeight(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 232));
      return ERR::Okay;
   }

   inline ERR getHeightJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 240));
      return ERR::Okay;
   }

   inline ERR getShading(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 248));
      return ERR::Okay;
   }

   inline ERR getHueJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 256));
      return ERR::Okay;
   }

   inline ERR getChromaJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 264));
      return ERR::Okay;
   }

   inline ERR getLightJitter(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 272));
      return ERR::Okay;
   }

   inline ERR getTwist(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 280));
      return ERR::Okay;
   }

   inline ERR getTwistDepth(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 288));
      return ERR::Okay;
   }

   inline ERR getFibreDepth(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 296));
      return ERR::Okay;
   }

   inline ERR getFibreScale(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 304));
      return ERR::Okay;
   }

   inline ERR getSlub(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 312));
      return ERR::Okay;
   }

   inline ERR getWobble(double &Value) noexcept {
      Value = *((double *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 320));
      return ERR::Okay;
   }

   inline ERR getFloatOver(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 396));
      return ERR::Okay;
   }

   inline ERR getFloatUnder(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 400));
      return ERR::Okay;
   }

   inline ERR getTwillStep(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 404));
      return ERR::Okay;
   }

   inline ERR getChevronWidth(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 408));
      return ERR::Okay;
   }

   inline ERR getTwistPlies(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 412));
      return ERR::Okay;
   }

   inline ERR getPeriodX(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 416));
      return ERR::Okay;
   }

   inline ERR getPeriodY(int &Value) noexcept {
      Value = *((int *)(((int8_t *)this) + CLASS_OFFSET_FILTEREFFECT + 420));
      return ERR::Okay;
   }

   inline ERR getXMLDef(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[7];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setStops(const std::span<const GradientStop> Value) noexcept {
      auto field = &this->Class->Dictionary[64];
      return field->WriteValue(this, field, 0x00001310, &Value);
   }

   inline ERR setWarpColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[54];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setWeftColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[39];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setGapColour(const struct FRGB & Value) noexcept {
      auto field = &this->Class->Dictionary[32];
      return field->WriteValue(this, field, FD_STRUCT, &Value);
   }

   inline ERR setPattern(const WVP Value) noexcept {
      auto field = &this->Class->Dictionary[61];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setContent(const WVK Value) noexcept {
      auto field = &this->Class->Dictionary[35];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setOutputMode(const FOM Value) noexcept {
      auto field = &this->Class->Dictionary[53];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFillMode(const LFM Value) noexcept {
      auto field = &this->Class->Dictionary[21];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setResampleMethod(const VSM Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setWarpMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[41];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setWeftMap(objFilterEffect * Value) noexcept {
      auto field = &this->Class->Dictionary[60];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setProfileCurve(objFilterCurve * Value) noexcept {
      auto field = &this->Class->Dictionary[43];
      return field->WriteValue(this, field, 0x08100309, Value);
   }

   inline ERR setProfile(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[55];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

   inline ERR setColourMap(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[45];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setDraft(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[44];
      return field->WriteValue(this, field, 0x00804300, &Value);
   }

   inline ERR setSeed(const int64_t Value) noexcept {
      auto field = &this->Class->Dictionary[59];
      return field->WriteValue(this, field, FD_INT64, &Value);
   }

   inline ERR setWarpSpacing(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[37];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWeftSpacing(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[57];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWarpWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[58];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWeftWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[36];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[52];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOriginY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[38];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWobbleScale(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[48];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setAngle(const double Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setCrimp(const double Value) noexcept {
      auto field = &this->Class->Dictionary[46];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPeakHeight(const double Value) noexcept {
      auto field = &this->Class->Dictionary[47];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setGapHeight(const double Value) noexcept {
      auto field = &this->Class->Dictionary[63];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHeightJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[49];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setShading(const double Value) noexcept {
      auto field = &this->Class->Dictionary[33];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setHueJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setChromaJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[26];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setLightJitter(const double Value) noexcept {
      auto field = &this->Class->Dictionary[62];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTwist(const double Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setTwistDepth(const double Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFibreDepth(const double Value) noexcept {
      auto field = &this->Class->Dictionary[23];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFibreScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setSlub(const double Value) noexcept {
      auto field = &this->Class->Dictionary[34];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setWobble(const double Value) noexcept {
      auto field = &this->Class->Dictionary[40];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setFloatOver(const int Value) noexcept {
      auto field = &this->Class->Dictionary[42];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setFloatUnder(const int Value) noexcept {
      auto field = &this->Class->Dictionary[51];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTwillStep(const int Value) noexcept {
      auto field = &this->Class->Dictionary[28];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setChevronWidth(const int Value) noexcept {
      auto field = &this->Class->Dictionary[50];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setTwistPlies(const int Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodX(const int Value) noexcept {
      auto field = &this->Class->Dictionary[31];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPeriodY(const int Value) noexcept {
      auto field = &this->Class->Dictionary[56];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};

// FilterCurve class definition

#define VER_FILTERCURVE (1.000000)

// FilterCurve methods

namespace fc {
struct Evaluate { double X; double Result; static const AC id = AC(-1); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct Sample { std::span<double> Values; double Min; double Max; static const AC id = AC(-2); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct ResolveKey { std::string_view Key; std::string *Result; static const AC id = AC(-3); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

class objFilterCurve : public Object {
   public:
   static constexpr CLASSID CLASS_ID = CLASSID::FILTERCURVE;
   static constexpr CSTRING CLASS_NAME = "FilterCurve";

   using create = kt::Create<objFilterCurve>;
   objFilterCurve(objMetaClass *pClass, OBJECTID pUID) noexcept : Object(pClass, pUID) {}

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
   inline ERR evaluate(double X, double * Result) noexcept {
      struct fc::Evaluate args = { X, (double)0 };
      ERR error = Action(AC(-1), this, &args);
      if (Result) *Result = args.Result;
      return error;
   }
   inline ERR sample(std::span<double> Values, double Min, double Max) noexcept {
      struct fc::Sample args = { Values, Min, Max };
      return Action(AC(-2), this, &args);
   }
   inline ERR resolveKey(const std::string_view &Key, std::string &Result) noexcept {
      struct fc::ResolveKey args = { Key, &Result };
      ERR error = Action(AC(-3), this, &args);
      return error;
   }

   // Customised field getting

   inline ERR getExpression(std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      SetObjectContext(this, field, AC::NIL);
      auto error = field->GetValue(this, &Value);
      RestoreObjectContext();
      return error;
   }


   // Customised field setting

   inline ERR setExpression(const std::string_view &Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->WriteValue(this, field, 0x00804308, &Value);
   }

};

// VectorFilter class definition

#define VER_VECTORFILTER (1.000000)

// VectorFilter methods

namespace vf {
struct RenderTo { objBitmap *Target; objBitmap *Source; static const AC id = AC(-1); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct Evaluate { int Width; int Height; objBitmap *Source; std::span<float> Samples; static const AC id = AC(-2); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct ExtractPaths { int Width; int Height; objBitmap *Source; objVector *Target; std::span<const double> Levels; double Tolerance; double Smoothness; static const AC id = AC(-3); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };
struct BindMap { VFM Map; objFilterEffect *Effect; MCH Channel; static const AC id = AC(-4); ERR call(OBJECTPTR Object) { return Action(id, Object, this); } };

} // namespace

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
   objVectorFilter * Inherit;    // Reference to another VectorFilter for attribute inheritance.
   int    ResX;                  // Stores the requested horizontal filter resolution for compatibility.
   int    ResY;                  // Stores the requested vertical filter resolution for compatibility.
   VUNIT  Units;                 // Defines the coordinate system for X, Y, Width and Height.
   VUNIT  PrimitiveUnits;        // Alters the behaviour of some effects that support alternative position calculations.
   VCS    ColourSpace;           // The colour space of the filter graphics (SRGB or linear RGB).
   VFA    AspectRatio;           // Selects per-axis or diagonal scaling for bounding box units.

   // Action stubs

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
   inline ERR renderTo(objBitmap * Target, objBitmap * Source) noexcept {
      struct vf::RenderTo args = { Target, Source };
      return Action(AC(-1), this, &args);
   }
   inline ERR evaluate(int Width, int Height, objBitmap * Source, std::span<float> Samples) noexcept {
      struct vf::Evaluate args = { Width, Height, Source, Samples };
      return Action(AC(-2), this, &args);
   }
   inline ERR extractPaths(int Width, int Height, objBitmap * Source, objVector * Target, std::span<const double> Levels, double Tolerance, double Smoothness) noexcept {
      struct vf::ExtractPaths args = { Width, Height, Source, Target, Levels, Tolerance, Smoothness };
      return Action(AC(-3), this, &args);
   }
   inline ERR bindMap(VFM Map, objFilterEffect * Effect, MCH Channel) noexcept {
      struct vf::BindMap args = { Map, Effect, Channel };
      return Action(AC(-4), this, &args);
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

   inline ERR getAvailableMaps(VFM &Value) noexcept {
      auto field = &this->Class->Dictionary[0];
      return field->GetValue(this, &Value);
   }

   inline ERR getBumpScale(double &Value) noexcept {
      auto field = &this->Class->Dictionary[12];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalEdge(FEM &Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->GetValue(this, &Value);
   }

   inline ERR getNormalScale(double &Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->GetValue(this, &Value);
   }

   inline ERR getOutputMode(VFM &Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->GetValue(this, &Value);
   }

   inline ERR getPadBottom(double &Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->GetValue(this, &Value);
   }

   inline ERR getPadLeft(double &Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->GetValue(this, &Value);
   }

   inline ERR getPadRight(double &Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->GetValue(this, &Value);
   }

   inline ERR getPadTop(double &Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      return field->GetValue(this, &Value);
   }

   inline ERR getPrecision(VFP &Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->GetValue(this, &Value);
   }

   inline ERR getEffectXML(std::string &Value) noexcept {
      auto field = &this->Class->Dictionary[27];
      return field->GetValue(this, &Value);
   }


   // Customised field setting

   inline ERR setX(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[16];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setY(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[9];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setWidth(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[24];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setHeight(const Unit Value) noexcept {
      auto field = &this->Class->Dictionary[29];
      return field->WriteValue(this, field, FD_UNIT, &Value);
   }

   inline ERR setOpacity(const double Value) noexcept {
      auto field = &this->Class->Dictionary[18];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setInherit(objVectorFilter * Value) noexcept {
      auto field = &this->Class->Dictionary[26];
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
      auto field = &this->Class->Dictionary[7];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPrimitiveUnits(const VUNIT Value) noexcept {
      auto field = &this->Class->Dictionary[22];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setColourSpace(const VCS Value) noexcept {
      auto field = &this->Class->Dictionary[20];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setAspectRatio(const VFA Value) noexcept {
      auto field = &this->Class->Dictionary[15];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setBumpScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[12];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setNormalEdge(const FEM Value) noexcept {
      auto field = &this->Class->Dictionary[25];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setNormalScale(const double Value) noexcept {
      auto field = &this->Class->Dictionary[3];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setOutputMode(const VFM Value) noexcept {
      auto field = &this->Class->Dictionary[19];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

   inline ERR setPadBottom(const double Value) noexcept {
      auto field = &this->Class->Dictionary[5];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPadLeft(const double Value) noexcept {
      auto field = &this->Class->Dictionary[17];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPadRight(const double Value) noexcept {
      auto field = &this->Class->Dictionary[11];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPadTop(const double Value) noexcept {
      auto field = &this->Class->Dictionary[4];
      return field->WriteValue(this, field, FD_DOUBLE, &Value);
   }

   inline ERR setPrecision(const VFP Value) noexcept {
      auto field = &this->Class->Dictionary[30];
      return field->WriteValue(this, field, FD_INT, &Value);
   }

};
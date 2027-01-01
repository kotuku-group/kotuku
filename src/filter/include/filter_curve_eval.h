// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later
//
// Composable 1D curve profiles for FilterCurve.  This header is independent of the scene graph: it parses the curve
// expression language, formats it canonically, resolves parameter key paths, and evaluates curves either directly or
// through a 1024-interval lookup table.
//
// A program is a flat array of nodes.  Nodes are created in pre-order, so the root is always at index zero and every
// parent precedes its children.  Generators map t in [0, 1] to y in [0, 1]; operations combine or reshape the output
// of their child curves.  Every evaluation is clamped to [0, 1] and never returns NaN.
//
// FilterForge slider units are mapped as follows.  These mappings are provisional until visual parity with the
// bundled FFXML library has been confirmed:
//
//   Wave.frequency  Cycles across [0, 1] = 100 * frequency, so 0.01 is one cycle and 0.05 is five cycles.
//   Gamma.gamma     Exponent = 2^(-4 * gamma); 0 is linear, positive values bow upwards.
//   Noise.scale     Lattice cells across [0, 1] for the first octave = max(1, round(4 * scale)).
//   Noise.details   Octave count = 1 + round(7 * details).
//   Gaussian.width  Standard deviation = width / 6, so +/- 3 sigma spans the width.

#pragma once


#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace filter_curve {

constexpr size_t MAX_EXPRESSION_BYTES = 16384; // Longest authored expression
constexpr size_t MAX_CANONICAL_EXPRESSION_BYTES = 32 * MAX_EXPRESSION_BYTES; // Expanded or edited expressions
constexpr size_t MAX_NODES = 256;              // Most nodes in one program, including implicit Linear() children
constexpr size_t MAX_DEPTH = 32;               // Deepest nesting of calls and presets
constexpr size_t MAX_CHILDREN = 12;            // Most children of a single node (Switch)
constexpr size_t MAX_PARAMS = 12;              // Most parameters of a single node
constexpr size_t MAX_TABLE = 1024;             // Most values in one Table()
constexpr size_t MAX_MAPS = 32;                // Most parameter map bindings in one program
constexpr size_t LUT_INTERVALS = 1024;         // Intervals of the static lookup table
constexpr double LUT_TOLERANCE = 2e-4;         // Largest interpolation error accepted at interval midpoints
constexpr double LUT_MAX_CYCLES = 32;          // Periodic content above this cycle count bypasses the table
constexpr uint16_t NO_NODE = 0xffff;

enum class curve_op : uint8_t {
   LINEAR, BIAS, GAIN, GAMMA, STEP, STAIRS, IMPULSE, GAUSSIAN, CIRCULAR_ARC, WAVE, NOISE, TABLE, EASE,
   INVERT, PHASE, REPEAT, FADE, BLEND, MATH, REMAP_AMPLITUDE, SWITCH, BEZIER, THREE_POINT, END
};

enum class param_kind : uint8_t { NUMBER, INTEGER, BOOL, ENUM };

struct param_spec {
   const char *Name;
   param_kind Kind;
   double Default;
   double Min;
   double Max;
   std::span<const char * const> Tokens = {}; // ENUM values in order; '|' separates aliases from the canonical name
   const char *Alias = nullptr;
};

struct slot_spec {
   const char *Name;
   const char *Alias = nullptr;
};

struct node_spec {
   curve_op Op;
   const char *Name;                     // Canonical function name
   std::span<const char * const> Aliases; // Accepted function names, compared without case or separators
   std::span<const param_spec> Params;   // In positional order
   std::span<const slot_spec> Slots;     // Child slots in positional order
   uint8_t MinChildren = 0;              // Children of a variadic node that are always present
   bool Variadic = false;                // Children are numbered and only those used are present (Switch)
};

//********************************************************************************************************************
// Parameter indices.  Windowed generators share the layout SHAPE, START, END, MINIMUM, MAXIMUM, INVERT.

namespace idx {
   enum { W_SHAPE = 0, W_START, W_END, W_MINIMUM, W_MAXIMUM, W_INVERT };
   enum { LIN_START = 0, LIN_END, LIN_MINIMUM, LIN_MAXIMUM, LIN_INVERT };
   enum { STEP_THRESHOLD = 0, STEP_SMOOTH, STEP_SHAPE, STEP_LINEAR, STEP_INVERT };
   enum { STAIRS_STEPS = 0, STAIRS_THRESHOLD, STAIRS_SMOOTH, STAIRS_START, STAIRS_END, STAIRS_MINIMUM,
      STAIRS_MAXIMUM, STAIRS_LINEAR, STAIRS_INVERT };
   enum { IMP_POSITION = 0, IMP_WIDTH, IMP_PLATEAU, IMP_BALANCE, IMP_SHAPE1, IMP_SHAPE2, IMP_SMOOTH, IMP_MINIMUM,
      IMP_MAXIMUM, IMP_INVERT };
   enum { GAUSS_WIDTH = 0, GAUSS_MINIMUM, GAUSS_MAXIMUM, GAUSS_INVERT };
   enum { WAVE_WAVE = 0, WAVE_FREQUENCY, WAVE_PHASE, WAVE_SHAPE, WAVE_AVARIANCE, WAVE_FVARIANCE, WAVE_VARIATION,
      WAVE_MINIMUM, WAVE_MAXIMUM, WAVE_INVERT };
   enum { NOISE_SCALE = 0, NOISE_ROUGHNESS, NOISE_DETAILS, NOISE_AMPLITUDE, NOISE_PERIODIC, NOISE_VARIATION,
      NOISE_MINIMUM, NOISE_MAXIMUM };
   enum { TABLE_DISCRETE = 0 };
   enum { INVERT_INVERT = 0 };
   enum { PHASE_PHASE = 0, PHASE_PHASEMAX };
   enum { REPEAT_REPEAT = 0, REPEAT_MIRROR };
   enum { FADE_FROM = 0, FADE_TO, FADE_PERCENTAGE };
   enum { BLEND_PERCENTAGE = 0 };
   enum { MATH_OPERATION = 0 };
   enum { SWITCH_SELECTOR = 0 };
   enum { THREE_X = 0, THREE_Y, THREE_START, THREE_END };
}

enum class wave_form : uint8_t { SINE, TRIANGLE, SAW, SQUARE };
enum class math_op : uint8_t { MIN, MAX, ADD, SUBTRACT, MULTIPLY, DIVIDE, DIFFERENCE, AVERAGE };
enum class bezier_continuation : uint8_t { HOLD, LINEAR, REPEAT, MIRROR };
constexpr int EASE_COSINE = 10; // Ease types 0 - 9 follow the GEZ enumeration


const node_spec & node_info(curve_op Op);

inline double clamp01(double Value)
{
   if (not (Value > 0.0)) return 0.0;
   return (Value < 1.0) ? Value : 1.0;
}

//********************************************************************************************************************

struct node {
   curve_op Op = curve_op::LINEAR;
   uint8_t ChildCount = 0;
   std::array<uint16_t, MAX_CHILDREN> Children;
   std::array<double, MAX_PARAMS> Params = {};
   std::array<int16_t, MAX_PARAMS> MapSlots;  // Index into the evaluator's mapped values, or -1
   uint32_t TableOffset = 0, TableCount = 0; // Values of a Table node in program::Table

   node() {
      Children.fill(NO_NODE);
      MapSlots.fill(-1);
   }
};

struct node_meta {
   std::string Label;              // Optional label, unique within the program
   uint16_t Parent = NO_NODE;
   uint8_t ParentSlot = 0;         // The parent's child slot that holds this node
};

struct param_ref {
   uint16_t Node = NO_NODE;
   uint8_t Param = 0;
   int32_t TableIndex = -1; // A Table value v<N> when not negative; Param is then unused

   bool operator==(const param_ref &) const = default;
};

class program {
public:
   std::vector<node> Nodes;     // Pre-order; Nodes[0] is the root
   std::vector<node_meta> Meta; // Parallel to Nodes
   std::vector<double> Table;   // Values of all Table nodes
   uint16_t MapCount = 0;       // Number of mapped values that evaluate() reads
   bool LUTEligible = false;    // LUT is valid and accurate to within LUT_TOLERANCE
   std::array<float, LUT_INTERVALS + 1> LUT = {};

   program() { reset(); }


   void reset();
   static node make_node(curve_op Op);

   const node_spec & spec(uint16_t Index) const { return node_info(Nodes[Index].Op); }

   // Evaluates the curve at T.  Mapped supplies a value for each mapped parameter slot; if null, every parameter
   // uses its scalar value.

   double evaluate(double T, const double *Mapped = nullptr) const {
      const double result = node_value(0, clamp01(T), Mapped);
      return clamp01(result);
   }

   // Evaluates scalar parameters through the lookup table when it is accurate enough, or directly otherwise.

   double evaluate_static(double T) const {
      if (not LUTEligible) return evaluate(T);
      const double x = clamp01(T) * double(LUT_INTERVALS);
      const size_t i = std::min(size_t(x), LUT_INTERVALS - 1);
      const double f = x - double(i);
      return double(LUT[i]) + ((double(LUT[i + 1]) - double(LUT[i])) * f);
   }

   static double param(const node &N, size_t Index, const double *Mapped) {
      const auto slot = N.MapSlots[Index];
      return ((slot >= 0) and Mapped) ? Mapped[slot] : N.Params[Index];
   }

   void bake();
   bool requires_direct_evaluation(uint16_t Index, double Scale = 1.0) const;
   double node_value(uint16_t Index, double T, const double *Mapped) const;
   static double wave_value(const node &N, double T, const double *Mapped);
   static double noise_value(const node &N, double T, const double *Mapped);
   static const char * math_shorthand_name(const node &N);
   const char * function_name(uint16_t Index) const;
   void format_node(std::string &Output, uint16_t Index) const;
   std::string format() const;
   std::string type_name(uint16_t Index) const;
   bool type_matches(uint16_t Index, std::string_view Name) const;
   uint16_t find_label(std::string_view Label) const;
   static ERR split_index(std::string_view Segment, std::string_view &Name, int &Index);
   ERR find_child(uint16_t Parent, std::string_view Segment, uint16_t &Result) const;
   ERR resolve(std::string_view Key, param_ref &Result) const;
   std::string node_path(uint16_t Index) const;
   std::string param_path(const param_ref &Ref) const;
   std::string list_paths() const;
   const param_spec * ref_spec(const param_ref &Ref) const;
   double get_value(const param_ref &Ref) const;
   std::string format_value(const param_ref &Ref) const;
   ERR set_value(const param_ref &Ref, std::string_view Text);
};

// Parses an expression into Output, which is left unchanged on failure.  An empty expression is the identity curve.
// Message, if provided, receives a description of any error.

ERR parse(std::string_view Expression, program &Output, std::string *Message = nullptr);

} // namespace filter_curve

#pragma once

#include "math_fusion.h"

namespace math_expr {

constexpr size_t MAX_SOURCE = 16384;
constexpr int MAX_AST_NODES = 512;
constexpr int MAX_NODES = 256;
constexpr int MAX_DEPTH = 32;

enum class input_role : uint8_t { UNUSED, LANE, SCALAR, VEC2_BROADCAST, VEC2_EMBED };

enum class kind {
   CONSTANT, INPUT_A, INPUT_B, INPUT_C, INPUT_A_X, INPUT_A_Y, INPUT_B_X, INPUT_B_Y, INPUT_C_X, INPUT_C_Y,
   POS_U, POS_V, TIME, OP, TRUNC, NORMALISE, NORMALISE_Y
};

inline bool is_op(kind Kind)
{
   return (Kind IS kind::OP) or (Kind IS kind::TRUNC) or (Kind IS kind::NORMALISE);
}

struct node {
   kind Kind;
   double Value = 0;
   MTH Op = MTH::ADD;
   std::array<int, 4> Args = { -1, -1, -1, -1 };
   int Second = -1; // Scheduled index of NORMALISE_Y, if live.
   bool LaneVarying = false; // Emit per lane, including recomputed operations when hoisting exceeds the budget.
   bool RoundRoot = false;

   int input_index() const {
      switch (Kind) {
         case kind::INPUT_A: case kind::INPUT_A_X: case kind::INPUT_A_Y: return 0;
         case kind::INPUT_B: case kind::INPUT_B_X: case kind::INPUT_B_Y: return 1;
         case kind::INPUT_C: case kind::INPUT_C_X: case kind::INPUT_C_Y: return 2;
         default: return -1;
      }
   }

   bool operator==(const node &Other) const {
      return (Kind IS Other.Kind) and (Op IS Other.Op) and (Args IS Other.Args) and
         (std::bit_cast<uint64_t>(Value) IS std::bit_cast<uint64_t>(Other.Value));
   }
};

struct program {
   std::vector<node> Nodes; // Children precede their readers.
   std::array<input_role, 3> Inputs = {};
   bool IsVector = false;
   int RootX = -1, RootY = -1;
   bool UsesA = false, UsesB = false, UsesC = false;
   bool UsesU = false, UsesV = false, UsesTime = false;
   int PeakRegs = 0;
};

ERR compile(std::string_view Source, program &Out, std::string &Error);

//********************************************************************************************************************
// Inputs are already bound according to their roles.  Only LANE inputs change between output components.
// A shared root must retain double precision until its last internal reader has run.

template<class Ops>
math_fusion::lanes emit_expression(const program &Expr, math_fusion::program &Code,
   const math_fusion::lanes (&Inputs)[3], math_fusion::operand U, math_fusion::operand V, double Time,
   int LaneCount, bool Numeric, bool Strict, std::array<bool, 3> Internal = {})
{
   using namespace math_fusion;
   std::array<operand, MAX_NODES> values;
   auto emit = [&](int Index, int Lane) {
      const auto &n = Expr.Nodes[Index];
      auto &value = values[Index];
      const bool round = n.RoundRoot and Numeric;
      switch (n.Kind) {
         case kind::CONSTANT:  value.Value = n.Value; break;
         case kind::INPUT_A:   value = Inputs[0][Lane]; break;
         case kind::INPUT_B:   value = Inputs[1][Lane]; break;
         case kind::INPUT_C:   value = Inputs[2][Lane]; break;
         case kind::INPUT_A_X: value = Inputs[0][0]; break;
         case kind::INPUT_A_Y: value = Inputs[0][1]; break;
         case kind::INPUT_B_X: value = Inputs[1][0]; break;
         case kind::INPUT_B_Y: value = Inputs[1][1]; break;
         case kind::INPUT_C_X: value = Inputs[2][0]; break;
         case kind::INPUT_C_Y: value = Inputs[2][1]; break;
         case kind::POS_U:     value = U; break;
         case kind::POS_V:     value = V; break;
         case kind::TIME:      value.Value = Time; break;
         case kind::TRUNC:
            value = Code.eval_trunc<Ops>(values[n.Args[0]], round, Strict);
            break;
         case kind::NORMALISE_Y: break; // Already written by NORMALISE.
         case kind::NORMALISE:
         case kind::OP: {
            lanes args = {};
            for (int j = 0; (j < 4) and (n.Args[j] >= 0); ++j) args[j] = values[n.Args[j]];
            operand unused;
            auto second = n.Second >= 0 ? &values[n.Second] : &unused;
            // A terminal operation without in-place rounding is validated by its output store.
            const bool check = Strict and (round or (not n.RoundRoot));
            value = Code.eval<Ops>(n.Op, args, round, check, n.Kind IS kind::NORMALISE ? second : nullptr);
            break;
         }
      }
   };

   // A direct input from another numerical step has already passed through float32 rounding and domain checks.
   // External loads and embedded constants still need the copy, even for a simple pack or swizzle.

   auto result = [&](int ID) {
      const auto &n = Expr.Nodes[ID];
      if (n.RoundRoot or ((not Numeric) and (values[ID].ID >= 0))) return values[ID];
      const int input = n.input_index();
      if ((input >= 0) and Internal[input] and (values[ID].ID >= 0)) return values[ID];
      return Code.eval<Ops>(MTH::VEC_X, { values[ID] }, Numeric, Numeric and Strict);
   };

   lanes out = {};
   for (int i = 0; i < int(Expr.Nodes.size()); ++i) {
      if (not Expr.Nodes[i].LaneVarying) emit(i, 0);
   }
   if (Expr.IsVector) {
      out[0] = result(Expr.RootX);
      out[1] = (Expr.RootY IS Expr.RootX) ? out[0] : result(Expr.RootY);
   }
   else if (not Expr.Nodes[Expr.RootX].LaneVarying) std::fill_n(out.begin(), LaneCount, result(Expr.RootX));
   else {
      for (int j = 0; j < LaneCount; ++j) {
         for (int i = 0; i < int(Expr.Nodes.size()); ++i) {
            if (Expr.Nodes[i].LaneVarying) emit(i, j);
         }
         out[j] = result(Expr.RootX);
      }
   }
   return out;
}

} // namespace math_expr

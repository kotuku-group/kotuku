#pragma once

#include "math_fusion.h"

namespace math_expr {

constexpr size_t MAX_SOURCE = 16384;
constexpr int MAX_NODES = 256;
constexpr int MAX_DEPTH = 32;

enum class kind { CONSTANT, INPUT_A, INPUT_B, INPUT_C, POS_U, POS_V, TIME, OP, TRUNC };

inline bool is_op(kind Kind)
{
   return (Kind IS kind::OP) or (Kind IS kind::TRUNC);
}

struct node {
   kind Kind;
   double Value = 0;
   MTH Op = MTH::ADD;
   std::array<int, 3> Args = { -1, -1, -1 };

   bool operator==(const node &Other) const {
      return (Kind IS Other.Kind) and (Op IS Other.Op) and (Args IS Other.Args) and
         (std::bit_cast<uint64_t>(Value) IS std::bit_cast<uint64_t>(Other.Value));
   }
};

struct program {
   std::vector<node> Nodes; // Children precede their readers.  The last node is the result.
   bool UsesA = false, UsesB = false, UsesC = false;
   bool UsesU = false, UsesV = false, UsesTime = false;
   int PeakRegs = 0;
};

ERR compile(std::string_view Source, program &Out, std::string &Error);

//********************************************************************************************************************
// Each node is emitted once per distinct output lane.  Even a bare input or constant needs a result register
// for the byte encoder and a float boundary for numerical consumers.

template<class Ops>
math_fusion::operand emit_expression_lane(const program &Expr, math_fusion::program &Code,
   math_fusion::operand A, math_fusion::operand B, math_fusion::operand C, math_fusion::operand U,
   math_fusion::operand V, double Time, bool Numeric, bool Strict)
{
   using namespace math_fusion;
   std::array<operand, MAX_NODES> values;
   int index = 0;
   for (const auto &n : Expr.Nodes) {
      auto &value = values[index++];
      switch (n.Kind) {
         case kind::CONSTANT: value.Value = n.Value; break;
         case kind::INPUT_A:  value = A; break;
         case kind::INPUT_B:  value = B; break;
         case kind::INPUT_C:  value = C; break;
         case kind::POS_U:    value = U; break;
         case kind::POS_V:    value = V; break;
         case kind::TIME:     value.Value = Time; break;
         case kind::OP: {
            lanes args = {};
            for (int j = 0; (j < 3) and (n.Args[j] >= 0); ++j) args[j] = values[n.Args[j]];
            const bool final_op = &n IS &Expr.Nodes.back();
            value = Code.eval<Ops>(n.Op, args, final_op and Numeric, final_op ? (Numeric and Strict) : Strict);
            break;
         }
         case kind::TRUNC: {
            const bool final_op = &n IS &Expr.Nodes.back();
            value = Code.eval_trunc<Ops>(values[n.Args[0]], final_op and Numeric, final_op and Numeric and Strict);
            break;
         }
      }
   }
   auto result = values[index - 1];
   if (not is_op(Expr.Nodes.back().Kind)) {
      result = Code.eval<Ops>(MTH::VEC_X, { result }, Numeric, Numeric and Strict);
   }
   return result;
}

} // namespace math_expr

#pragma once

#include "math_kernels.h"
#include <utility>
#include <vector>

// Each strip starts with the external loads.  Instructions reference virtual registers or scalar immediates.
// Component selection and packing of numerical intermediates only copy references.  Consequently the last
// reader of an alias also extends the original value's lifetime.

namespace math_fusion {

using namespace math_kernels;

constexpr int MAX_REGS = 48;

#ifdef UNIT_TESTS
inline thread_local size_t glFusedSteps = 0;
#endif

struct operand {
   int ID = -1;
   double Value = 0;

   source bind(strip *Registers) const {
      return { ID < 0 ? nullptr : Registers[ID].Data, Value };
   }
};

using lanes = std::array<operand, 4>;

enum class opcode { EVAL, POSITION, LUMINANCE, STORE_SCALAR, STORE_VECTOR, STORE_IMAGE, STORE_HDR };

struct instruction {
   opcode Code;
   lanes Args;
   kernel Run = nullptr;
   std::array<int, 4> Dest = { -1, -1, -1, -1 };
   int Target = -1;
   bool Round = false;
   bool Strict = false;
};

struct program {
   std::vector<instruction> Ops;
   std::vector<int> Last;
   std::vector<int> External, Physical;
   bool Strict = false;
   bool PartialCells = false;

   int new_value() {
      Last.push_back(int(Ops.size()));
      return int(Last.size()) - 1;
   }

   operand load() {
      const auto id = new_value();
      Last[id] = 0;
      External.push_back(id);
      return { id };
   }

   void read(const lanes &Args) {
      for (auto arg : Args) {
         if (arg.ID >= 0) Last[arg.ID] = int(Ops.size());
      }
   }

   // Operations whose output can be non-finite when all inputs are finite.

   static bool may_fail_finite(MTH Operator, const inputs &In, kernel Run) {
      if (Run IS invalid_strip) return true;
      switch (Operator) {
         case MTH::NEGATE:
         case MTH::ABS:
         case MTH::SIGN:
         case MTH::FLOOR:
         case MTH::CEIL:
         case MTH::ROUND:
         case MTH::FRACT:
         case MTH::MIN:
         case MTH::MAX:
         case MTH::LESS:
         case MTH::LESS_EQUAL:
         case MTH::GREATER:
         case MTH::GREATER_EQUAL:
         case MTH::EQUAL:
         case MTH::NOT_EQUAL:
         case MTH::SELECT:
         case MTH::SIN:
         case MTH::COS:
         case MTH::ATAN:
         case MTH::ATAN2:
         case MTH::VEC_X:
         case MTH::VEC_Y:
         case MTH::PACK:
         case MTH::POSITION:
         case MTH::TIME:
            return false;
         case MTH::CLAMP:
            return In.B.Data or In.C.Data or (In.B.Value > In.C.Value);
         case MTH::SMOOTHSTEP:
            return In.B.Data or In.C.Data or (In.B.Value IS In.C.Value) or
               ((In.C.Value - In.B.Value) IS 0) or (not std::isfinite(In.C.Value - In.B.Value));
         default:
            return true;
      }
   }

   template<class OpsType>
   operand eval(MTH Operator, lanes Args, bool Numeric, bool Check, operand *Second = nullptr) {
      // prepare() only inspects whether a source is bound and the values of immediates.
      const double bound = 0;
      auto input = [&](operand Arg) -> source { return { Arg.ID < 0 ? nullptr : &bound, Arg.Value }; };
      const inputs in = { input(Args[0]), input(Args[1]), input(Args[2]), input(Args[3]) };
      auto run = prepare<OpsType>(Operator, in);
      bool round = Numeric;
      if (Numeric and (not Check) and (run != invalid_strip)) {
         if (auto rounded = select_row<OpsType, true>(Operator)) {
            run = rounded;
            round = false;
         }
      }
      const bool strict = Check and (round or may_fail_finite(Operator, in, run));
      read(Args);
      const int x = new_value(), y = Second ? new_value() : -1;
      if (Second) Second->ID = y;
      const auto code = (Operator IS MTH::POSITION) ? opcode::POSITION : opcode::EVAL;
      Ops.push_back({ code, Args, run, { x, y, -1, -1 }, -1, round, strict });
      Strict |= strict;
      return { x };
   }

   template<class OpsType>
   operand eval_trunc(operand Arg, bool Numeric, bool Check) {
      lanes args = { Arg };
      read(args);
      const int x = new_value();
      const bool strict = Numeric and Check;
      Ops.push_back({ opcode::EVAL, args, OpsType::eval_trunc, { x, -1, -1, -1 }, -1, Numeric, strict });
      Strict |= strict;
      return { x };
   }

   operand luminance(lanes Args) {
      read(Args);
      const int id = new_value();
      Ops.push_back({ opcode::LUMINANCE, Args, nullptr, { id, -1, -1, -1 } });
      return { id };
   }

   // Even a register-only result must pass through the float store before its next reader.  Separate
   // destinations keep the original operands intact when a branch shares a channel or preserved alpha.

   void store_hdr(lanes &Args, int Target, bool Internal, bool Check) {
      read(Args);
      instruction op = { .Code = opcode::STORE_HDR, .Args = Args, .Target = Target, .Strict = Check };
      if (Internal) {
         for (int i = 0; i < 4; i++) Args[i].ID = op.Dest[i] = new_value();
      }
      Ops.push_back(op);
      Strict |= Check;
   }

   void store(opcode Code, lanes Args, int Target, bool Check = false) {
      read(Args);
      Ops.push_back({ .Code = Code, .Args = Args, .Target = Target, .Strict = Check });
      Strict |= Check;
   }

   // Allocate results before retiring sources.  Some kernels read an argument again after writing the result.
   // On overflow the caller recompiles a shorter prefix with the new live-outs.

   bool allocate() {
      if (Ops.empty()) return External.empty();
      Physical.resize(Last.size());
      int free[MAX_REGS], count = MAX_REGS;
      for (int i = 0; i < MAX_REGS; i++) free[i] = MAX_REGS - 1 - i;

      auto assign = [&](int &ID) {
         if (ID < 0) return true;
         if (not count) return false;
         Physical[ID] = free[--count];
         ID = Physical[ID];
         return true;
      };
      for (auto &id : External) {
         if (not assign(id)) return false;
      }

      std::vector<int> retiring(Ops.size(), -1);
      std::vector<int> next(Last.size());
      for (int id = 0; id < int(Last.size()); id++) {
         next[id] = std::exchange(retiring[Last[id]], id);
      }

      for (int i = 0; i < int(Ops.size()); i++) {
         auto &op = Ops[i];
         for (auto &id : op.Dest) {
            if (not assign(id)) return false;
         }
         for (auto &arg : op.Args) {
            if (arg.ID >= 0) arg.ID = Physical[arg.ID];
         }
         for (int id = retiring[i]; id >= 0; id = next[id]) free[count++] = Physical[id];
      }
      return true;
   }
};

//********************************************************************************************************************
// Numeric instructions round immediately, including those whose only observable effect is a domain error.
// HDR stores apply float precision and coverage before later instructions can read the result.
// Only the byte encoder ends the program.

template<class Ops, bool Strict, class Encode>
inline bool run_strip(const program &Program, strip *Regs, uint8_t *const *Rows, int X, int Count,
   double CentreX, double CentreY, const Encode &StoreImage)
{
   for (const auto &op : Program.Ops) {
      const auto &args = op.Args;
      auto data = [&](int I) { return Regs[args[I].ID].Data; };
      bool error = false;
      switch (op.Code) {
         case opcode::LUMINANCE: {
            auto out = Regs[op.Dest[0]].Data;
            for (int i = 0; i < Count; ++i) {
               out[i] = 0.2126 * data(0)[i] + 0.7152 * data(1)[i] + 0.0722 * data(2)[i];
            }
            break;
         }
         case opcode::STORE_HDR: {
            const auto r = args[0].bind(Regs), g = args[1].bind(Regs);
            const auto b = args[2].bind(Regs), a = args[3].bind(Regs);
            auto row = op.Target < 0 ? nullptr : (float *)Rows[op.Target] + 4 * X;
            for (int i = 0; i < Count; ++i) {
               float pixel[4];
               auto dst = row ? row + 4 * i : pixel;
               store_hdr_f32(dst, r[i], g[i], b[i], a[i], error);
               if (op.Dest[0] >= 0) {
                  for (int j = 0; j < 4; ++j) Regs[op.Dest[j]].Data[i] = dst[j];
               }
            }
            if (Strict and op.Strict and error) return false;
            break;
         }
         case opcode::STORE_SCALAR:
            if (Strict and op.Strict) {
               store_scalar_f32<true, Ops>(data(0), (float *)Rows[op.Target] + X, Count, error);
               if (error) return false;
            }
            else store_scalar_f32<false, Ops>(data(0), (float *)Rows[op.Target] + X, Count, error);
            break;
         case opcode::STORE_VECTOR:
            if (Strict and op.Strict) {
               store_vector_f32<true, Ops>(data(0), data(1), (float *)Rows[op.Target] + 2 * X, Count, error);
               if (error) return false;
            }
            else store_vector_f32<false, Ops>(data(0), data(1), (float *)Rows[op.Target] + 2 * X, Count, error);
            break;
         case opcode::STORE_IMAGE:
            return StoreImage(args, Rows[op.Target] + 4 * X);
         default: {
            inputs in = { args[0].bind(Regs), args[1].bind(Regs), args[2].bind(Regs), args[3].bind(Regs) };
            if (op.Code IS opcode::POSITION) {
               in.A.Value = CentreX;
               in.C.Value *= CentreY;
            }
            auto out = Regs[op.Dest[0]].Data;
            auto second = (op.Dest[1] < 0) ? nullptr : Regs[op.Dest[1]].Data;
            op.Run(in, out, second, Count);
            if ((op.Code IS opcode::POSITION) and Program.PartialCells) {
               adjust_position_edges(out, Count, args[1].Value, args[2].Value);
            }
            if (op.Round) {
               auto round = [&](double *V) {
                  if (Strict and op.Strict) return Ops::template round_f32<true>(V, Count);
                  return Ops::template round_f32<false>(V, Count);
               };
               if ((not round(out)) or (second and (not round(second)))) return false;
            }
            else if (Strict and op.Strict) {
               // A later SELECT or comparison can hide an invalid expression intermediate.
               if ((not Ops::all_finite(out, Count)) or (second and (not Ops::all_finite(second, Count)))) {
                  return false;
               }
            }
         }
      }
   }
   return true;
}

} // namespace math_fusion

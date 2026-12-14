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

struct operand {
   int ID = -1;
   double Value = 0;

   source bind(strip *Registers) const {
      return { ID < 0 ? nullptr : Registers[ID].Data, Value };
   }
};

using lanes = std::array<operand, 4>;

enum class opcode { EVAL, POSITION, STORE_SCALAR, STORE_VECTOR, STORE_IMAGE };

struct instruction {
   opcode Code;
   lanes Args;
   kernel Run = nullptr;
   int X = -1, Y = -1;
   int Target = -1;
   bool Round = false;
   bool Strict = false;
};

struct program {
   std::vector<instruction> Ops;
   std::vector<int> Last;
   std::vector<int> External, Physical;
   bool Strict = false;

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

   template<class OpsType>
   operand eval(MTH Operator, lanes Args, bool Numeric, bool Check, operand *Second = nullptr) {
      // prepare() only inspects whether a source is bound and the values of immediates.
      const double bound = 0;
      auto input = [&](operand Arg) -> source { return { Arg.ID < 0 ? nullptr : &bound, Arg.Value }; };
      auto run = prepare<OpsType>(Operator, { input(Args[0]), input(Args[1]), input(Args[2]), input(Args[3]) });
      bool round = Numeric;
      if (Numeric and (not Check) and (run != invalid_strip)) {
         if (auto rounded = select_row<OpsType, true>(Operator)) {
            run = rounded;
            round = false;
         }
      }
      read(Args);
      const int x = new_value(), y = Second ? new_value() : -1;
      if (Second) Second->ID = y;
      const auto code = (Operator IS MTH::POSITION) ? opcode::POSITION : opcode::EVAL;
      Ops.push_back({ code, Args, run, x, y, -1, round, Check });
      Strict |= Check;
      return { x };
   }

   void store(opcode Code, lanes Args, int Target, bool Check = false) {
      read(Args);
      Ops.push_back({ Code, Args, nullptr, -1, -1, Target, false, Check });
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
         if ((not assign(op.X)) or (not assign(op.Y))) return false;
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
// IMAGE arithmetic keeps double precision until the encoder.  The last image instruction ends the program.

template<class Ops, bool Strict, class Encode>
inline bool run_strip(const program &Program, strip *Regs, uint8_t *const *Rows, int X, int Count,
   double CentreX, double CentreY, const Encode &StoreImage)
{
   for (const auto &op : Program.Ops) {
      const auto &args = op.Args;
      auto data = [&](int I) { return Regs[args[I].ID].Data; };
      bool error = false;
      switch (op.Code) {
         case opcode::STORE_SCALAR:
            store_scalar_f32<false, Ops>(data(0), (float *)Rows[op.Target] + X, Count, error);
            break;
         case opcode::STORE_VECTOR:
            store_vector_f32<false, Ops>(data(0), data(1), (float *)Rows[op.Target] + 2 * X, Count, error);
            break;
         case opcode::STORE_IMAGE:
            return StoreImage(args, Rows[op.Target] + 4 * X);
         default: {
            inputs in = { args[0].bind(Regs), args[1].bind(Regs), args[2].bind(Regs), args[3].bind(Regs) };
            if (op.Code IS opcode::POSITION) {
               in.A.Value = CentreX;
               in.C.Value *= CentreY;
            }
            auto out = Regs[op.X].Data;
            auto second = (op.Y < 0) ? nullptr : Regs[op.Y].Data;
            op.Run(in, out, second, Count);
            if (op.Round) {
               auto round = [&](double *V) {
                  if (Strict and op.Strict) return Ops::template round_f32<true>(V, Count);
                  return Ops::template round_f32<false>(V, Count);
               };
               if ((not round(out)) or (second and (not round(second)))) return false;
            }
         }
      }
   }
   return true;
}

} // namespace math_fusion

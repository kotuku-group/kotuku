#include "agg_span_gradient_contour.h" // Complete type required for the gradient's ContourCache
#include "agg_span_gradient_sdf.h" // Complete type required for the gradient's SDFCache

//********************************************************************************************************************

template <class Obj, auto Field>
static ERR set_unit_field(Obj *Self, Unit &Value)
{
   Self->*Field = Value;
   if ((not std::is_base_of_v<extGradient, Obj>) or Self->initialised()) Self->modified();
   return ERR::Okay;
}

template <class Obj, auto Field>
static ERR set_non_negative_unit_field(Obj *Self, Unit &Value)
{
   if (Value >= 0) return set_unit_field<Obj, Field>(Self, Value);
   return ERR::OutOfRange;
}

template <class Obj>
static ERR set_painter_matrices(Obj *Self, const std::span<const VectorMatrix> *Value)
{
   if (Value) {
      Self->Matrices.assign(Value->begin(), Value->end());

      VectorMatrix *prev = nullptr;
      for (auto &matrix : Self->Matrices) {
         matrix.Vector = nullptr;
         matrix.Next = nullptr;
         if (prev) prev->Next = &matrix;
         prev = &matrix;
      }
   }
   else Self->Matrices.clear();

   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

template <class Obj>
static ERR set_painter_transform(Obj *Self, const std::string_view &Commands)
{
   if (Commands.empty()) return kt::Log().warning(ERR::InvalidValue);

   VectorMatrix matrix {};
   if (auto error = vec::ParseTransform(&matrix, Commands); error != ERR::Okay) return error;

   const std::span<const VectorMatrix> matrices(&matrix, 1);
   return set_painter_matrices(Self, &matrices);
}

template <class Obj, auto Field = &Obj::Units>
static ERR set_painter_units(Obj *Self, VUNIT Value)
{
   if ((Value < VUNIT::NIL) or (Value >= VUNIT::END)) return ERR::OutOfRange;
   if (Self->*Field IS Value) return ERR::Okay;
   Self->*Field = Value;
   if (Self->initialised()) Self->modified();
   return ERR::Okay;
}

static ERR validate_spread_and_units(VSPREAD Spread, VUNIT Units)
{
   kt::Log log;

   if ((int(Spread) <= 0) or (Spread >= VSPREAD::END)) {
      log.traceWarning("Invalid SpreadMethod value of %d", Spread);
      return ERR::OutOfRange;
   }

   if ((int(Units) <= 0) or (Units >= VUNIT::END)) {
      log.traceWarning("Invalid Units value of %d", Units);
      return ERR::OutOfRange;
   }

   return ERR::Okay;
}

//********************************************************************************************************************

#include "colour.cpp"
#include "gradient.cpp"
#include "gradient_linear.cpp"
#include "gradient_radial.cpp"
#include "gradient_conic.cpp"
#include "gradient_diamond.cpp"
#include "gradient_contour.cpp"
#include "gradient_gouraud.cpp"
#include "gradient_mesh.cpp"
#include "gradient_diffusion.cpp"
#include "gradient_distal.cpp"
#include "image.cpp"
#include "pattern.cpp"

#ifdef UNIT_TESTS
#include "../tests/unit_diffusion_output.cpp"
#endif

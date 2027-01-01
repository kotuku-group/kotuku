/*********************************************************************************************************************

MathFX fusion compiles a run of effects into one strip program.  Each worker loads the external inputs once per
strip and keeps intermediate values in registers.  Only results used outside the run need an output surface.

This file is included by filter_math.cpp so both draw paths share the operand conversions and image encoders.

*********************************************************************************************************************/

#include "../../link/simd_avx2.h"
#include "math_fusion.h"

//********************************************************************************************************************
// Leave invalid scalar outputs to MATHFX_Draw() so that it reports the usual error.

bool can_fuse_math(const filter_render_context &Render, const filter_step &Step, bool &Strict)
{
   const auto effect = (const extMathFX *)Step.Effect;
   if ((effect->OutputMode IS FOM::SCALAR) and math_vector_result(effect)) return false;

   // clip_to_subregion() also intersects rotated and skewed primitives with the filter region.

   if ((Render.Transform.shx != 0) or (Render.Transform.shy != 0)) return false;

   // A full-region image can also write the rounded border of the bitmap.  Numerical inputs are clipped to pixel
   // centres there unless the grid is reduced, so leave the image separate if its evaluation would extend past the run.
   if (Step.Format IS filter_surface_format::RGBA8) {
      const auto clip = Render.scratch_clip();
      const auto coverage = filter_coverage_region(Render, Step.Subregion);
      if (math_full_region(Render, Step, clip) and
          (intersect_subregion_box(Render.Inverse, coverage, clip).as_array() != clip.as_array())) return false;
   }

   Strict = effect->DomainPolicy IS MDP::ERROR;
   return Step.Subregion.valid();
}

//********************************************************************************************************************

namespace math_fusion {

// Each load describes one external view and the registers that receive its samples.

struct external_load {
   filter_surface_view View;
   math_operand Input;        // Offsets, valid rectangle and colour conversion for View
   math_read Read;
   lanes Values;              // Registers shared by all readers of this sample
   operand Alpha;             // Source opacity for PRESERVE, including numerical sample validity
};

//********************************************************************************************************************
// Compile the run once and share its instructions and surface bindings across row workers.

struct cluster {
   program Code;
   std::vector<external_load> Loads;
   std::vector<const filter_step *> Targets;

   math_encoder Encode = nullptr;
   channels Offset = {};
   bool Linear;

   // Reuse a load for scalar broadcasts and vector projections.  For an image, distinguish a single channel
   // from the four colour components required by an image operation.

   ERR external(const filter_step &Step, const filter_input &Binding, math_read Read, bool Preserve, lanes &Values,
      operand &Alpha)
   {
      auto effect = (extMathFX *)Step.Effect;
      auto &render = *effect->Filter->Render;

      const auto previous = std::exchange(render.ActiveStep, &Step);
      auto restore = kt::Defer([&]() { render.ActiveStep = previous; });

      filter_surface_view view;
      if (auto error = read_filter_input(effect, Binding, view); error != ERR::Okay) return error;
      if (not active_filter_step(effect)) return ERR::InvalidState;

      const bool image = is_colour_format(view.Format);
      const bool vector = view.Format IS filter_surface_format::VECTOR_F32;
      const bool colour = image and (Read IS math_read::RGBA);

      auto found = std::ranges::find_if(Loads, [&](const external_load &Load) {
         return (Load.View.Data IS view.Data) and ((not image) or
            ((colour IS (Load.Read IS math_read::RGBA)) and (colour or (Load.Input.Channel IS effect->Channel))));
      });

      if (found IS Loads.end()) {
         if (Loads.size() >= MAX_REGS) return ERR::Continue;

         auto &load = Loads.emplace_back();
         if (view.Format IS filter_surface_format::RGBA8) {
            if ((not view.Bitmap) or (view.Bitmap->BytesPerPixel != 4)) return ERR::NoSupport;
            if (auto error = working_input(effect, view, CS::SRGB, filter_alpha::STRAIGHT, load.View);
                error != ERR::Okay) return error;
         }
         else load.View = view;

         load.Input = bind_math_operand(load.View, effect->Channel, Linear, render.VectorClip.left,
            render.VectorClip.top, render.scratch_clip());
         load.Read = colour ? math_read::RGBA : math_read::SCALAR;

         load.Values[0] = Code.load();
         if (vector or colour) load.Values[1] = Code.load();
         if (colour) {
            load.Values[2] = Code.load();
            load.Values[3] = Code.load();
            load.Alpha = load.Values[3];
         }

         found = Loads.end() - 1;
      }

      if ((Preserve or (vector and (Read IS math_read::RGBA))) and (found->Alpha.ID < 0)) {
         found->Alpha = Code.load();
      }

      Values = found->Values;
      if (vector and (Read IS math_read::RGBA)) Values[3] = found->Alpha;
      if (Preserve) Alpha = found->Alpha;
      return ERR::Okay;
   }

   // Select the encoder and byte order once for the final image.

   template<class Ops, bool Strict>
   void encoder(const extMathFX *Effect, MAM Mode) {
      Encode = Linear ? math_select_encoder<Ops, Strict, true>(Mode) :
         math_select_encoder<Ops, Strict, false>(Mode);

      const auto &format = *Effect->Target->ColourFormat;
      Offset = { format.RedPos >> 3, format.GreenPos >> 3, format.BluePos >> 3, format.AlphaPos >> 3 };
   }

   // Compile steps in producer order so each input can refer to its producer's result registers.

   template<class Ops>
   ERR compile(filter_render_context &Render, std::span<const filter_step> Steps,
      std::span<const math_cluster_step> State)
   {
      const bool hdr = Steps.front().Format IS filter_surface_format::RGBA_F32;
      Linear = hdr or (effect_colour_space(Steps.front().Effect) IS VCS::LINEAR_RGB);
      Loads.reserve(std::min<size_t>(MAX_REGS, Steps.size() * 3)); // Input.View points into this array.
      size_t reserve_ops = Steps.size() * 2;
      for (const auto &step : Steps) {
         if (const auto expr = ((const extMathFX *)step.Effect)->ExprProgram.get()) {
            reserve_ops += expr->Nodes.size();
         }
      }
      Code.Ops.reserve(reserve_ops);
      Code.Last.reserve(reserve_ops + 8);
      std::vector<lanes> results(Steps.size());

      for (size_t i = 0; i < Steps.size(); i++) {
         if (not State[i].Evaluate) continue;

         auto &step = Steps[i];
         auto effect = (extMathFX *)step.Effect;
         const auto expr = effect->ExprProgram;
         const auto eval = make_math_evaluator(effect, step, Render);
         const auto op = eval.Operator;
         const bool numeric = is_numeric_format(step.Format);
         const bool strict = State[i].Strict;
         // Skip per-op narrowing when STORE_SCALAR/STORE_VECTOR will narrow and validate directly.
         const bool round_step = numeric and ((State[i].Internal != 0) or (not State[i].Output));

         const auto mode = eval.AlphaMode;
         const auto preserve = (not numeric) and (mode IS MAM::PRESERVE);

         // Resolve each operand to a constant, an earlier result or a load.  A cached result is an external
         // input even when its producer belongs to this run.

         const std::array constants = { &effect->ValueA, &effect->ValueB, &effect->ValueC };
         const int counts[] = { effect->ValueACount, effect->ValueBCount, effect->ValueCCount };
         lanes inputs[3] = {};
         std::array<bool, 3> internal = {};
         operand alpha { -1, 1 };

         const bool active[] = { step.Operation.ActivePrimary, step.Operation.ActiveSecondary,
            expr ? expr->UsesC : eval.Arity >= 3 };
         size_t slot = 0;
         for (int j = 0; j < 3; j++) {
            if (not active[j]) continue;
            const auto &binding = step.Inputs[slot++];
            auto producer = binding.Producer;
            auto &value = inputs[j];

            auto read = eval.Read;
            if (expr) {
               switch (expr->Inputs[j]) {
                  case math_expr::input_role::SCALAR:         read = math_read::SCALAR; break;
                  case math_expr::input_role::VEC2_BROADCAST: read = math_read::BROADCAST; break;
                  case math_expr::input_role::VEC2_EMBED:     read = math_read::EMBED; break;
                  default: break;
               }
            }

            if (binding.Source IS VSF::NONE) {
               const auto constant = resolve_math_constant(read, *constants[j], counts[j]);
               for (int k = 0; k < 4; k++) value[k].Value = constant.Values[k];
               if (not j) alpha.Value = constant.Alpha;
               continue;
            }

            internal[j] = producer and (producer >= Steps.data()) and (not producer->CacheEntry);
            if (internal[j]) {
               value = results[producer - Steps.data()];
               if (hdr) {
                  if (preserve and (not j)) alpha = value[3];
                  if (read != math_read::RGBA) {
                     const auto channel = unsigned(effect->Channel);
                     value = { channel < value.size() ? value[channel] : Code.luminance(value) };
                  }
               }
               else if (producer->Format IS filter_surface_format::VECTOR_F32) value[3].Value = 1;
            }
            else if (auto error = external(step, binding, read, preserve and (not j), value, alpha);
                     error != ERR::Okay) return error;

            const auto format = producer ? producer->Format : filter_surface_format::RGBA8;
            if (format != filter_surface_format::VECTOR_F32) {
               if (read IS math_read::BROADCAST) value[1] = value[0];
               if ((read IS math_read::RGBA) and (format IS filter_surface_format::SCALAR_F32)) {
                  value.fill(value[0]);
               }
            }
         }

         // PACK and component selection can reuse registers that already hold rounded numerical results.
         // Constants and external samples still need to pass through the kernel.

         auto &a = inputs[0], &b = inputs[1], &c = inputs[2];
         auto &out = results[i];

         auto emit = [&](MTH Operator, lanes Args, operand *Second = nullptr) {
            return Code.eval<Ops>(Operator, Args, round_step, round_step and strict, Second);
         };

         auto position = [&](const std::array<double, 3> &P) {
            Code.PartialCells = eval.PartialCells;
            lanes args = { operand{}, { -1, P[0] }, { -1, P[1] }, { -1, P[2] } };
            return Code.eval<Ops>(MTH::POSITION, args, round_step and (not expr),
               round_step and (not expr) and strict);
         };

         if (expr) {
            const auto u = expr->UsesU ? position(eval.PositionX) : operand{};
            const auto v = expr->UsesV ? position(eval.PositionY) : operand{};
            const double time = expr->UsesTime ? Render.scene_time() : 0;

            // A broadcast input aliases lane zero.  Compare immediate bits to distinguish signed zero.
            int count = 1;
            for (int k = 0; k < 3; ++k) {
               if (expr->Inputs[k] != math_expr::input_role::LANE) continue;
               const auto &input = inputs[k];
               for (int j = 1; j < eval.Lanes; ++j) {
                  if ((input[j].ID != input[0].ID) or
                      (std::bit_cast<uint64_t>(input[j].Value) != std::bit_cast<uint64_t>(input[0].Value))) {
                     count = eval.Lanes;
                  }
               }
            }
            out = math_expr::emit_expression<Ops>(*expr, Code, inputs, u, v, time, count, round_step, strict, internal);
            if ((count IS 1) and (not expr->IsVector)) std::fill_n(out.begin(), eval.Lanes, out[0]);
         }
         else if (eval.Kind IS math_kind::COMPONENTWISE) {
            for (int j = 0; j < eval.Lanes; j++) {
               out[j] = emit(op, { a[j], b[j], c[j] });
            }
         }
         else if (op IS MTH::TIME) {
            for (int j = 0; j < eval.Lanes; j++) out[j] = emit(op, { operand { -1, eval.Time[j] } });
         }
         else if (op IS MTH::POSITION) {
            out[0] = position(eval.PositionX);
            out[1] = position(eval.PositionY);
         }
         else if (op IS MTH::PACK) {
            out[0] = internal[0] ? a[0] : emit(MTH::VEC_X, { a[0] });
            out[1] = internal[1] ? b[0] : emit(MTH::VEC_X, { b[0] });
         }
         else if (op IS MTH::NORMALISE) out[0] = emit(op, { a[0], a[1] }, &out[1]);
         else {
            const auto component = a[op IS MTH::VEC_Y ? 1 : 0];
            const bool alias = ((op IS MTH::VEC_X) or (op IS MTH::VEC_Y)) and internal[0] and (component.ID >= 0);
            const auto result = alias ? component : emit(op, { a[0], a[1], b[0], b[1] });

            out[0] = result;
            if (eval.Mode IS FOM::VECTOR) out[1] = result;
            else if (not numeric) out.fill(result);
         }

         const int target = State[i].Output ? int(Targets.size()) : -1;
         if (State[i].Output) Targets.push_back(&step);

         if (hdr) {
            if (preserve) out[3] = alpha;
            else if (mode IS MAM::OPAQUE) out[3] = { -1, 1 };
            Code.store_hdr(out, target, State[i].Internal != 0, strict);
         }
         else if (not State[i].Output) continue;
         else if (numeric) {
            Code.store((eval.Mode IS FOM::VECTOR) ? opcode::STORE_VECTOR : opcode::STORE_SCALAR, out, target,
               strict and (not round_step));
         }
         else {
            if (strict) encoder<Ops, true>(effect, mode);
            else encoder<Ops, false>(effect, mode);

            if (preserve) out[3] = alpha;
            Code.store(opcode::STORE_IMAGE, out, target, strict);
         }
      }

      return Code.allocate() ? ERR::Okay : ERR::Continue;
   }

   // Bind each worker's register file once.  Row pointers are refreshed once per scanline, including the
   // origin and valid span of every external input.  No storage is allocated in the strip loop.

   template<class Ops, bool Strict>
   bool draw(const filter_render_context &Render, const TClipRectangle<int> &Keep,
      const TClipRectangle<double> *Sub = nullptr) const {
      if (not Keep.valid()) return true;

      const auto &clip = Render.VectorClip;
      const auto cost = std::clamp<size_t>(Code.Ops.size() / 2, 1, PROCEDURAL_PIXEL_COST);
      std::atomic<bool> failed = false;

      filter_rows(Keep.width(), Keep.top, Keep.bottom, [&](int Start, int End) {
         strip regs[MAX_REGS], zero = {}, alpha;
         math_input_row rows[MAX_REGS];
         uint8_t *targets[MAX_MATH_CLUSTER];
         std::array<double *, 4> data[MAX_REGS];
         double *opacity[MAX_REGS];

         auto address = [&](operand Arg) {
            return Arg.ID < 0 ? nullptr : regs[Code.Physical[Arg.ID]].Data;
         };

         for (size_t i = 0; i < Loads.size(); i++) {
            for (int j = 0; j < 4; j++) data[i][j] = address(Loads[i].Values[j]);
            opacity[i] = address(Loads[i].Alpha);
         }

         if (Encode) std::fill_n(alpha.Data, STRIP_WIDTH, Code.Ops.back().Args[3].Value);

         for (int y = Start; y < End; y++) {
            if (Strict and failed.load(std::memory_order_relaxed)) return;

            int left = Keep.left, right = Keep.right;
            if (Sub) {
               const auto &inv = Render.Inverse;
               const double sy = double(y) + 0.5;
               intersect_filter_axis(inv.sx, inv.shx * sy, inv.tx, Sub->left, Sub->right, left, right);
               intersect_filter_axis(inv.shy, inv.sy * sy, inv.ty, Sub->top, Sub->bottom, left, right);
               if (left >= right) continue;
            }

            for (size_t i = 0; i < Loads.size(); i++) rows[i].begin_row(Loads[i].Input, y, false);
            for (size_t i = 0; i < Targets.size(); i++) {
               auto step = Targets[i];
               if (auto bitmap = step->Effect->Target) {
                  targets[i] = bitmap->Data + std::ptrdiff_t(y) * bitmap->LineWidth;
               }
               else targets[i] = step->Surface->Data.get() + std::ptrdiff_t(y) * step->Result.Stride;
            }

            for (int x = left; x < right; x += STRIP_WIDTH) {
               const int n = std::min(STRIP_WIDTH, right - x);
               for (size_t i = 0; i < Loads.size(); i++) {
                  const auto &load = Loads[i];
                  rows[i].load_into<Ops, false>(load.Input, load.Read, x, n, opacity[i], data[i]);
               }

               auto encode = [&](const lanes &Args, uint8_t *Dst) {
                  colours src;
                  for (int j = 0; j < 4; j++) {
                     src[j] = (Args[j].ID >= 0) ? regs[Args[j].ID].Data : (j IS 3 ? alpha.Data : zero.Data);
                  }

                  bool error = false;
                  Encode(src, src[3], Dst, n, Offset, error);
                  return not error;
               };

               if (not run_strip<Ops, Strict>(Code, regs, targets, x, n, double(clip.left + x) + 0.5,
                     double(clip.top + y) + 0.5, encode)) {
                  failed.store(true, std::memory_order_relaxed);
                  return;
               }
            }
         }
      }, cost);

      return not failed.load(std::memory_order_relaxed);
   }
};

} // namespace math_fusion

//********************************************************************************************************************
// Choose the instruction set before compiling.  Count draws only after the run fits the register file.

ERR draw_math_cluster(filter_render_context &Render, std::span<const filter_step> Steps,
   std::span<const math_cluster_step> State)
{
   auto dispatch = [&]<class Ops>() {
      math_fusion::cluster cluster;
      if (auto error = cluster.compile<Ops>(Render, Steps, State); error != ERR::Okay) return error;

      #ifdef UNIT_TESTS
         if (Steps.size() > 1) {
            math_fusion::glFusedSteps += Steps.size();
            for (size_t i = 0; i < Steps.size(); i++) {
               if (State[i].Evaluate) Steps[i].Effect->TestDrawCount++;
            }
         }
      #endif

      const auto &first = Steps.front();
      const auto coverage = filter_coverage_region(Render, first.Subregion);
      const TClipRectangle<double> *sub = nullptr;
      auto keep = Render.scratch_clip();
      if (Steps.size() IS 1) {
         if (auto bitmap = first.Effect->Target) {
            const auto &clip = bitmap->Clip;
            keep = { clip.Left, clip.Top, clip.Right, clip.Bottom };
         }
         else keep = first.Result.Valid;
      }
      if ((Steps.size() > 1) or (not math_full_region(Render, first, keep))) {
         if ((Render.Inverse.shx != 0) or (Render.Inverse.shy != 0)) sub = &coverage;
         else keep = intersect_subregion_box(Render.Inverse, coverage, keep);
      }

      // Standalone expressions are clipped by execute_filter_step() after Draw.
      if (Steps.size() > 1) {
         for (auto step : cluster.Targets) clear_filter_margins(*step, keep);
      }

      const bool ok = cluster.Code.Strict ? cluster.draw<Ops, true>(Render, keep, sub) :
         cluster.draw<Ops, false>(Render, keep, sub);
      return ok ? ERR::Okay : ERR::OutOfRange;
   };

#ifdef KOTUKU_AVX2
   if (simd_has_avx2()) return dispatch.operator()<math_kernels::avx2>();
#endif
#ifdef KOTUKU_SSE42
   return dispatch.operator()<math_kernels::sse42>();
#else
   return dispatch.operator()<math_kernels::scalar>();
#endif
}

//********************************************************************************************************************
// A standalone expression is a one-step program.  Its caller already owns the surface and the active step.

static ERR draw_math_expression(filter_render_context &Render, const filter_step &Step)
{
   if ((Step.Format IS filter_surface_format::RGBA8) and
       ((not Step.Effect->Target) or (Step.Effect->Target->BytesPerPixel != 4))) return ERR::InvalidState;
   const math_cluster_step state = { .Output = true, .Evaluate = true,
      .Strict = ((const extMathFX *)Step.Effect)->DomainPolicy IS MDP::ERROR };
   return draw_math_cluster(Render, { &Step, 1 }, { &state, 1 });
}

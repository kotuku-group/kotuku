// MathFX expression compiler.  The parser builds a DAG, folding constants with the same kernels used at draw time.

#include "math_expr.h"
#include <charconv>
#include <numbers>
#include <unordered_map>

namespace math_expr {

struct node_hash {
   size_t operator()(const node &Node) const {
      size_t hash = std::hash<double>{}(Node.Value) ^ (size_t(Node.Kind) << 8) ^ size_t(Node.Op);
      for (int id : Node.Args) hash = hash * 65537 + size_t(id + 1);
      return hash;
   }
};

struct binary_op {
   std::string_view Token;
   int Precedence;
   MTH Op;
};

static constexpr binary_op glBinary[] = {
   { "?", 1, MTH::SELECT }, { "or", 2, MTH::SELECT }, { "||", 2, MTH::SELECT },
   { "and", 3, MTH::SELECT }, { "&&", 3, MTH::SELECT },
   { "==", 4, MTH::EQUAL }, { "!=", 4, MTH::NOT_EQUAL },
   { "<", 5, MTH::LESS }, { "<=", 5, MTH::LESS_EQUAL }, { ">", 5, MTH::GREATER }, { ">=", 5, MTH::GREATER_EQUAL },
   { "+", 6, MTH::ADD }, { "-", 6, MTH::SUBTRACT },
   { "*", 7, MTH::MULTIPLY }, { "/", 7, MTH::DIVIDE }, { "%", 7, MTH::MODULO },
   { "^", 9, MTH::POW }
};

struct function_spec {
   std::string_view Name;
   int Arity;
   MTH Op;
};

static constexpr function_spec glFunctions[] = {
   { "abs", 1, MTH::ABS }, { "sign", 1, MTH::SIGN }, { "floor", 1, MTH::FLOOR }, { "ceil", 1, MTH::CEIL },
   { "round", 1, MTH::ROUND }, { "fract", 1, MTH::FRACT }, { "sqrt", 1, MTH::SQRT }, { "exp", 1, MTH::EXP },
   { "log", 1, MTH::LOG }, { "sin", 1, MTH::SIN }, { "cos", 1, MTH::COS }, { "tan", 1, MTH::TAN },
   { "asin", 1, MTH::ASIN }, { "acos", 1, MTH::ACOS }, { "atan", 1, MTH::ATAN },
   { "atan2", 2, MTH::ATAN2 }, { "hypot", 2, MTH::HYPOT }, { "mod", 2, MTH::MODULO }, { "pow", 2, MTH::POW },
   { "lt", 2, MTH::LESS }, { "le", 2, MTH::LESS_EQUAL }, { "gt", 2, MTH::GREATER }, { "ge", 2, MTH::GREATER_EQUAL },
   { "eq", 2, MTH::EQUAL }, { "ne", 2, MTH::NOT_EQUAL }, { "min", 2, MTH::MIN }, { "max", 2, MTH::MAX },
   { "clamp", 3, MTH::CLAMP }, { "mix", 3, MTH::LERP }, { "lerp", 3, MTH::LERP }, { "select", 3, MTH::SELECT },
   { "not", 1, MTH::EQUAL }, { "trunc", 1, MTH::SELECT }, { "inversesqrt", 1, MTH::DIVIDE },
   { "exp2", 1, MTH::POW }, { "log2", 1, MTH::MULTIPLY }, { "radians", 1, MTH::MULTIPLY },
   { "degrees", 1, MTH::MULTIPLY }, { "step", 2, MTH::GREATER_EQUAL }, { "smoothstep", 3, MTH::SMOOTHSTEP }
};

//********************************************************************************************************************

struct parser {
   std::string_view Source;
   std::string &Error;
   std::string_view Token;
   size_t Cursor = 0;
   double Number = 0;
   bool Literal = false;
   std::vector<node> Nodes;
   std::unordered_map<node, int, node_hash> Interned;
   int Operations = 0;
   ERR Status = ERR::Okay;

   int fail(std::string Message, std::string_view At = {}, ERR Code = ERR::Syntax) {
      if (Status IS ERR::Okay) {
         const size_t offset = At.empty() ? Cursor - Token.size() : size_t(At.data() - Source.data());
         Error = "At byte " + std::to_string(offset + 1) + ": " + Message;
         Status = Code;
      }
      return -1;
   }

   static bool letter(char Ch) {
      return ((Ch >= 'a') and (Ch <= 'z')) or ((Ch >= 'A') and (Ch <= 'Z')) or (Ch IS '_');
   }

   void next() {
      Literal = false;
      const auto start = Source.find_first_not_of(" \t\r\n\f\v", Cursor);
      if (start IS Source.npos) {
         Token = {};
         Cursor = Source.size();
         return;
      }

      const char ch = Source[start];
      Cursor = start + 1;
      if (letter(ch)) {
         while ((Cursor < Source.size()) and (letter(Source[Cursor]) or
                ((Source[Cursor] >= '0') and (Source[Cursor] <= '9')))) ++Cursor;
      }
      else if (((ch >= '0') and (ch <= '9')) or (ch IS '.')) {
         auto result = std::from_chars(Source.data() + start, Source.data() + Source.size(), Number);
         if ((result.ec != std::errc{}) or (not std::isfinite(Number))) {
            Token = Source.substr(start, 1);
            fail("Expected a finite number");
            return;
         }
         Literal = true;
         Cursor = result.ptr - Source.data();
      }
      else {
         const auto pair = Source.substr(start, 2);
         if ((pair IS "<=") or (pair IS ">=") or (pair IS "==") or (pair IS "!=") or
             (pair IS "&&") or (pair IS "||") or (pair IS "**")) ++Cursor;
      }
      Token = Source.substr(start, Cursor - start);
      if (Token IS "**") fail("Use ^ or pow(x, y) for exponentiation");
   }

   bool take(std::string_view Expected) {
      if (Token != Expected) return false;
      next();
      return true;
   }

   int intern(node Node) {
      auto [entry, added] = Interned.try_emplace(Node, int(Nodes.size()));
      if (added) {
         if (is_op(Node.Kind) and (++Operations > MAX_NODES)) {
            return fail("Expression exceeds 256 nodes", {}, ERR::ArrayFull);
         }
         Nodes.push_back(Node);
      }
      return entry->second;
   }

   int constant(double Value) { return intern({ kind::CONSTANT, Value }); }

   static bool is_boolean_op(const node &Node) {
      if (Node.Kind != kind::OP) return false;
      switch (Node.Op) {
         case MTH::LESS:
         case MTH::LESS_EQUAL:
         case MTH::GREATER:
         case MTH::GREATER_EQUAL:
         case MTH::EQUAL:
         case MTH::NOT_EQUAL:
            return true;
         default:
            return false;
      }
   }

   int op(MTH Op, int A, int B = -1, int C = -1) {
      if (Status != ERR::Okay) return -1;
      auto fixed = [&](int ID) { return (ID < 0) or (Nodes[ID].Kind IS kind::CONSTANT); };
      if (fixed(A) and fixed(B) and fixed(C)) {
         auto value = [&](int ID) -> math_kernels::source { return { nullptr, ID < 0 ? 0 : Nodes[ID].Value }; };
         math_kernels::inputs args = { value(A), value(B), value(C), {} };
         double result;
         math_kernels::prepare<math_kernels::scalar>(Op, args)(args, &result, nullptr, 1);
         if (std::isfinite(result)) return constant(result);
      }
      if ((Op IS MTH::POW) and (B >= 0) and (Nodes[B].Kind IS kind::CONSTANT)) {
         const double exp = Nodes[B].Value;
         if (exp IS 1.0) return A;
         if (exp IS 2.0) return op(MTH::MULTIPLY, A, A);
         if (exp IS 3.0) return op(MTH::MULTIPLY, op(MTH::MULTIPLY, A, A), A);
         if (exp IS 4.0) {
            const int sq = op(MTH::MULTIPLY, A, A);
            return op(MTH::MULTIPLY, sq, sq);
         }
         if (exp IS -1.0) return op(MTH::DIVIDE, constant(1), A);
      }
      return intern({ kind::OP, 0, Op, { A, B, C } });
   }

   // Parse arguments in source order.  Convert GLSL signatures to the operand order of the strip kernels.

   int call(std::string_view Name, int Depth) {
      const auto fn = std::ranges::find(glFunctions, Name, &function_spec::Name);
      if (fn IS std::end(glFunctions)) return fail("Unknown function '" + std::string(Name) + "'", Name);
      const bool variadic = (fn->Op IS MTH::MIN) or (fn->Op IS MTH::MAX);
      int args[3] = { -1, -1, -1 };
      int count = 0;
      if (Token != ")") {
         do {
            const int arg = expression(1, Depth + 1);
            if (arg < 0) return -1;
            if (variadic and (count IS 2)) {
               args[0] = op(fn->Op, args[0], args[1]);
               --count;
            }
            if (count >= 3) return fail("Too many arguments to " + std::string(Name));
            args[count++] = arg;
         } while (take(","));
      }
      if (not take(")")) return fail("Expected ')' after arguments to " + std::string(Name));
      const auto [x, y, z] = args;
      if ((Name IS "atan") and (count IS 2)) return op(MTH::ATAN2, x, y);
      if (count != fn->Arity) return fail("Wrong argument count for " + std::string(Name), Name);

      if (Name IS "not") return op(fn->Op, x, constant(0));
      if (Name IS "trunc") {
         if (Nodes[x].Kind IS kind::CONSTANT) {
            const double result = std::trunc(Nodes[x].Value);
            if (std::isfinite(result)) return constant(result);
         }
         return intern({ kind::TRUNC, 0, MTH::FLOOR, { x, -1, -1 } });
      }
      if (Name IS "inversesqrt") return op(fn->Op, constant(1), op(MTH::SQRT, x));
      if (Name IS "exp2") return op(fn->Op, constant(2), x);
      if (Name IS "log2") return op(fn->Op, op(MTH::LOG, x), constant(std::numbers::log2e));
      if (Name IS "radians") return op(fn->Op, x, constant(std::numbers::pi / 180));
      if (Name IS "degrees") return op(fn->Op, x, constant(180 / std::numbers::pi));
      if (Name IS "step") return op(fn->Op, y, x);
      if (Name IS "smoothstep") return op(fn->Op, z, x, y);
      return op(fn->Op, x, y, z);
   }

   int prefix(int Depth) {
      if (Literal) {
         const int id = constant(Number);
         next();
         return id;
      }
      if (take("(")) {
         const int id = expression(1, Depth + 1);
         if (not take(")")) return fail("Expected ')'");
         return id;
      }
      if (take("+")) return expression(8, Depth + 1);
      if (take("-")) return op(MTH::NEGATE, expression(8, Depth + 1));
      if (take("!")) return op(MTH::EQUAL, expression(8, Depth + 1), constant(0));
      if (Token.empty() or not letter(Token.front())) return fail("Expected an operand");

      const auto name = Token;
      for (auto reserved : { "vec2", "pos", "dot", "length", "distance", "normalise", "normalize" }) {
         if (name IS reserved) return fail("'" + std::string(name) + "' is reserved for vector expressions");
      }
      next();
      if (take("(")) return call(name, Depth);
      if (name IS "a") return intern({ kind::INPUT_A });
      if (name IS "b") return intern({ kind::INPUT_B });
      if (name IS "c") return intern({ kind::INPUT_C });
      if (name IS "u") return intern({ kind::POS_U });
      if (name IS "v") return intern({ kind::POS_V });
      if (name IS "time") return intern({ kind::TIME });
      if (name IS "pi") return constant(std::numbers::pi);
      if (name IS "tau") return constant(2 * std::numbers::pi);
      if (name IS "e") return constant(std::numbers::e);
      return fail("Unknown identifier '" + std::string(name) + "'", name);
   }

   int expression(int Min, int Depth) {
      if (Status != ERR::Okay) return -1;
      if (Depth > MAX_DEPTH) return fail("Expression nesting exceeds 32 levels", {}, ERR::Recursion);
      int left = prefix(Depth);
      while (Status IS ERR::Okay) {
         const auto it = std::ranges::find(glBinary, Token, &binary_op::Token);
         if ((it IS std::end(glBinary)) or (it->Precedence < Min)) break;
         next();
         if (it->Token IS "?") {
            const int yes = expression(1, Depth + 1);
            if (not take(":")) return fail("Expected ':' in conditional");
            left = op(MTH::SELECT, left, yes, expression(1, Depth + 1));
         }
         else {
            const int right = expression(it->Precedence + (it->Op != MTH::POW), Depth + 1);
            if (it->Op IS MTH::SELECT) {
               const int truth = is_boolean_op(Nodes[right]) ? right : op(MTH::NOT_EQUAL, right, constant(0));
               const bool conjunction = (it->Token IS "and") or (it->Token IS "&&");
               left = conjunction ? op(MTH::SELECT, left, truth, constant(0)) :
                  op(MTH::SELECT, left, constant(1), truth);
            }
            else left = op(it->Op, left, right);
         }
      }
      return left;
   }
};

//********************************************************************************************************************
// Sethi-Ullman ordering minimises temporary storage for trees.  Shared subexpressions can live much longer,
// so measure actual lifetimes in the final schedule before accepting it.

static bool schedule(const std::vector<node> &Nodes, int Root, program &Out)
{
   std::vector<int> weights(Nodes.size());
   for (size_t i = 0; i < Nodes.size(); ++i) {
      const auto &n = Nodes[i];
      if (not is_op(n.Kind)) continue;
      std::array<int, 3> costs = {};
      for (int j = 0; j < 3; ++j) {
         if (n.Args[j] >= 0) costs[j] = weights[n.Args[j]];
      }
      std::ranges::sort(costs, std::greater<>());
      int live = 0, peak = 0;
      for (int cost : costs) {
         if (cost) peak = std::max(peak, live++ + cost);
      }
      weights[i] = std::max(peak, live + 1);
   }

   std::vector<int> indices(Nodes.size(), -1);
   auto visit = [&](auto &Visit, int ID) -> int {
      if (indices[ID] >= 0) return indices[ID];
      auto n = Nodes[ID];
      auto order = n.Args;
      std::ranges::sort(order, std::greater<>(), [&](int Child) { return Child < 0 ? -1 : weights[Child]; });
      for (int child : order) {
         if (child >= 0) Visit(Visit, child);
      }
      for (auto &child : n.Args) {
         if (child >= 0) child = indices[child];
      }
      Out.UsesA |= n.Kind IS kind::INPUT_A;
      Out.UsesB |= n.Kind IS kind::INPUT_B;
      Out.UsesC |= n.Kind IS kind::INPUT_C;
      Out.UsesU |= n.Kind IS kind::POS_U;
      Out.UsesV |= n.Kind IS kind::POS_V;
      Out.UsesTime |= n.Kind IS kind::TIME;
      indices[ID] = int(Out.Nodes.size());
      Out.Nodes.push_back(n);
      return indices[ID];
   };
   visit(visit, Root);
   if (Out.Nodes.size() > MAX_NODES) return false;

   std::array<int, MAX_NODES> uses = {};
   for (const auto &n : Out.Nodes) {
      for (int id : n.Args) {
         if (id >= 0) ++uses[id];
      }
   }
   int live = 0;
   Out.PeakRegs = 1;
   for (const auto &n : Out.Nodes) {
      if (not is_op(n.Kind)) continue;
      Out.PeakRegs = std::max(Out.PeakRegs, ++live);
      for (int id : n.Args) {
         if ((id >= 0) and (not --uses[id]) and is_op(Out.Nodes[id].Kind)) --live;
      }
   }
   return true;
}

//********************************************************************************************************************

ERR compile(std::string_view Source, program &Out, std::string &Error)
{
   Error.clear();
   if (Source.size() > MAX_SOURCE) {
      Error = "At byte 16385: Expression exceeds 16384 bytes";
      return ERR::BufferOverflow;
   }

   parser p { Source, Error };
   p.next();
   const int root = p.expression(1, 0);
   if (not p.Token.empty()) p.fail("Unexpected token '" + std::string(p.Token) + "'");
   if (p.Status != ERR::Okay) return p.Status;

   program result;
   if (not schedule(p.Nodes, root, result)) {
      p.fail("Expression exceeds 256 nodes");
      return ERR::ArrayFull;
   }

   // All four channels of external colour sources load together.  Each subsequent lane releases at least
   // one input register for its predecessor's result.  Uniform sources only need one evaluation.
   const int channels = 4 * (result.UsesA + result.UsesB + result.UsesC);
   const int reserved = std::max(6, channels + result.UsesU + result.UsesV);
   if (result.PeakRegs > math_fusion::MAX_REGS - reserved) {
      p.fail("Expression exceeds the strip register budget");
      return ERR::InvalidValue;
   }
   Out = std::move(result);
   return ERR::Okay;
}

} // namespace math_expr

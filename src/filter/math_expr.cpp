// MathFX expression compiler.  Infer operand roles before folding constants and sharing scalar strip operations.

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
   { "degrees", 1, MTH::MULTIPLY }, { "step", 2, MTH::GREATER_EQUAL }, { "smoothstep", 3, MTH::SMOOTHSTEP },
   { "vec2", 2, MTH::PACK }, { "dot", 2, MTH::DOT }, { "length", 1, MTH::LENGTH }, { "distance", 2, MTH::LENGTH },
   { "normalise", 1, MTH::NORMALISE }, { "normalize", 1, MTH::NORMALISE }
};

//********************************************************************************************************************
// Tokens are views into Source, retaining the byte location for type diagnostics.  Children precede their
// parent, including the binary steps of a variadic min or max.

enum class form { CONSTANT, INPUT, U, V, TIME, POS, COMPONENT, VEC2, SWIZZLE, DOT, LENGTH, DISTANCE, NORMALISE };
enum class type { UNKNOWN, SCALAR, VEC2 };

struct syntax {
   form Form;
   std::string_view Token;
   type Type;
   MTH Op = MTH::ADD;
   std::array<int, 3> Args = { -1, -1, -1 };
   double Value = 0;

   int input() const { return Token.front() - 'a'; }
};

struct parser {
   std::string_view Source;
   std::string &Error;
   std::string_view Token;
   size_t Cursor = 0;
   double Number = 0;
   bool Literal = false;
   std::vector<syntax> Tree;
   std::array<input_role, 3> Roles = {};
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
      else if (((ch >= '0') and (ch <= '9')) or
               ((ch IS '.') and (Cursor < Source.size()) and (Source[Cursor] >= '0') and (Source[Cursor] <= '9'))) {
         auto result = std::from_chars(Source.data() + start, Source.data() + Source.size(), Number);
         if ((result.ec != std::errc{}) or (not std::isfinite(Number))) {
            Token = Source.substr(start, 1);
            fail("Expected a finite number");
            return;
         }
         Literal = true;
         Cursor = result.ptr - Source.data();
         // from_chars also accepts a trailing decimal point.  Leave it for a following swizzle.
         if ((Source[Cursor - 1] IS '.') and (Cursor < Source.size()) and letter(Source[Cursor])) --Cursor;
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

   int add(syntax Node) {
      if (Status != ERR::Okay) return -1;
      if (Tree.size() >= MAX_AST_NODES) return fail("Expression exceeds 512 AST nodes", Node.Token, ERR::ArrayFull);
      Tree.push_back(Node);
      return int(Tree.size()) - 1;
   }

   int component(std::string_view At, MTH Op, int A, int B = -1, int C = -1) {
      return add({ form::COMPONENT, At, type::UNKNOWN, Op, { A, B, C } });
   }

   int call(std::string_view Name, int Depth) {
      const auto fn = std::ranges::find(glFunctions, Name, &function_spec::Name);
      if (fn IS std::end(glFunctions)) return fail("Unknown function '" + std::string(Name) + "'", Name);
      const bool variadic = (fn->Op IS MTH::MIN) or (fn->Op IS MTH::MAX);
      std::array<int, 3> args = { -1, -1, -1 };
      int count = 0;
      if (Token != ")") {
         do {
            const int arg = expression(1, Depth + 1);
            if (arg < 0) return -1;
            if (variadic and (count IS 2)) {
               args[0] = component(Name, fn->Op, args[0], args[1]);
               --count;
            }
            if (count >= 3) return fail("Too many arguments to " + std::string(Name), Name);
            args[count++] = arg;
         } while (take(","));
      }
      if (not take(")")) return fail("Expected ')' after arguments to " + std::string(Name));
      if ((Name IS "atan") and (count IS 2)) return component(Name, MTH::ATAN2, args[0], args[1]);
      if ((count != fn->Arity) and not ((Name IS "vec2") and (count IS 1))) {
         return fail("Wrong argument count for " + std::string(Name), Name);
      }

      switch (fn->Op) {
         case MTH::PACK:      return add({ form::VEC2, Name, type::VEC2, fn->Op, args });
         case MTH::NORMALISE: return add({ form::NORMALISE, Name, type::VEC2, fn->Op, args });
         case MTH::DOT:       return add({ form::DOT, Name, type::SCALAR, fn->Op, args });
         case MTH::LENGTH:
            return add({ count IS 1 ? form::LENGTH : form::DISTANCE, Name, type::SCALAR, fn->Op, args });
         default: return add({ form::COMPONENT, Name, type::UNKNOWN, fn->Op, args });
      }
   }

   int prefix(int Depth) {
      const auto name = Token;
      auto constant = [&](double Value) {
         return add({ .Form = form::CONSTANT, .Token = name, .Type = type::SCALAR, .Value = Value });
      };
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
      if (take("+")) return component(name, MTH::ADD, expression(8, Depth + 1));
      if (take("-")) return component(name, MTH::NEGATE, expression(8, Depth + 1));
      if (take("!")) return component(name, MTH::EQUAL, expression(8, Depth + 1));
      if (Token.empty() or not letter(Token.front())) return fail("Expected an operand");

      next();
      if (take("(")) return call(name, Depth);
      if ((name IS "a") or (name IS "b") or (name IS "c")) return add({ form::INPUT, name, type::UNKNOWN });
      if (name IS "pos") return add({ form::POS, name, type::VEC2 });
      if (name IS "u") return add({ form::U, name, type::SCALAR });
      if (name IS "v") return add({ form::V, name, type::SCALAR });
      if (name IS "time") return add({ form::TIME, name, type::SCALAR });
      if (name IS "pi") return constant(std::numbers::pi);
      if (name IS "tau") return constant(2 * std::numbers::pi);
      if (name IS "e") return constant(std::numbers::e);
      return fail("Unknown identifier '" + std::string(name) + "'", name);
   }

   int expression(int Min, int Depth) {
      if (Status != ERR::Okay) return -1;
      if (Depth > MAX_DEPTH) return fail("Expression nesting exceeds 32 levels", {}, ERR::Recursion);
      int left = prefix(Depth);
      while ((Status IS ERR::Okay) and (Token IS ".")) {
         const auto dot = Token;
         next();
         if (Token.empty() or not letter(Token.front())) return fail("Expected a vec2 swizzle after '.'", dot);
         if ((Token.size() > 2) or (Token.find_first_not_of("xy") != Token.npos)) {
            return fail("Invalid vec2 swizzle '." + std::string(Token) + "'; use x, y, xx, xy, yx or yy", dot);
         }
         const auto result = Token.size() IS 1 ? type::SCALAR : type::VEC2;
         const std::string_view swizzle(dot.data(), Token.data() + Token.size() - dot.data());
         left = add({ form::SWIZZLE, swizzle, result, MTH::VEC_X, { left, -1, -1 } });
         next();
      }
      while (Status IS ERR::Okay) {
         const auto it = std::ranges::find(glBinary, Token, &binary_op::Token);
         if ((it IS std::end(glBinary)) or (it->Precedence < Min)) break;
         const auto token = Token;
         next();
         if (token IS "?") {
            const int yes = expression(1, Depth + 1);
            if (not take(":")) return fail("Expected ':' in conditional");
            left = component(token, MTH::SELECT, left, yes, expression(1, Depth + 1));
         }
         else {
            const int right = expression(it->Precedence + (it->Op != MTH::POW), Depth + 1);
            left = component(token, it->Op, left, right);
         }
      }
      return left;
   }

   // Resolve explicit scalar constraints before broadcasting.  A scalar subtree ends at a reduction or
   // single-component swizzle, whose own arguments must still be vectors.

   void constrain(const syntax &Input, input_role Role) {
      auto &current = Roles[Input.input()];
      if ((current != input_role::UNUSED) and (current != Role)) {
         fail("Operand '" + std::string(Input.Token) + "' cannot be used as both scalar and vec2", Input.Token);
      }
      current = Role;
   }

   void infer() {
      using enum input_role;
      for (auto it = Tree.rbegin(); it != Tree.rend(); ++it) {
         const auto &n = *it;
         const bool pack = (n.Form IS form::VEC2) and (n.Args[1] >= 0);
         const bool scalar = (n.Form IS form::COMPONENT) and (n.Type IS type::SCALAR);
         if ((n.Form IS form::COMPONENT) and (not scalar)) continue;
         if ((n.Form IS form::VEC2) and (not pack)) continue;
         for (int id : n.Args) {
            if (id < 0) break;
            auto &child = Tree[id];
            if (pack or scalar) {
               if (child.Type IS type::VEC2) {
                  fail("vec2(x, y) arguments must be scalar", child.Token);
                  return;
               }
               if (child.Form IS form::INPUT) constrain(child, SCALAR);
               child.Type = type::SCALAR;
            }
            else if (child.Form IS form::INPUT) constrain(child, VEC2_EMBED);
         }
      }

      // A role inferred in one branch may change the type of another occurrence of the same input.
      // Each iteration can only promote an unconstrained operand to a vector.

      bool changed = true;
      while (changed and (Status IS ERR::Okay)) {
         changed = false;
         for (auto &n : Tree) {
            if (n.Form IS form::INPUT) {
               const auto role = Roles[n.input()];
               n.Type = role IS UNUSED ? type::UNKNOWN : (role IS SCALAR ? type::SCALAR : type::VEC2);
            }
            else if (n.Form IS form::COMPONENT) {
               n.Type = type::SCALAR;
               for (int id : n.Args) {
                  if (id < 0) break;
                  if (Tree[id].Type IS type::UNKNOWN) n.Type = type::UNKNOWN;
                  if (Tree[id].Type IS type::VEC2) {
                     n.Type = type::VEC2;
                     break;
                  }
               }
            }
         }

         // Propagate vector context through unresolved componentwise subtrees.  Known scalars splat in
         // componentwise operations and vec2(s), but cannot be structural vector arguments.

         for (auto it = Tree.rbegin(); it != Tree.rend(); ++it) {
            const auto &n = *it;
            if ((n.Form IS form::COMPONENT) and (n.Type != type::VEC2)) continue;
            if ((n.Form IS form::VEC2) and (n.Args[1] >= 0)) continue;
            for (int id : n.Args) {
               if (id < 0) break;
               auto &child = Tree[id];
               if (child.Type IS type::UNKNOWN) {
                  child.Type = type::VEC2;
                  if (child.Form IS form::INPUT) {
                     Roles[child.input()] = VEC2_BROADCAST;
                     changed = true;
                  }
               }
               else if ((child.Type IS type::SCALAR) and (n.Form != form::COMPONENT) and (n.Form != form::VEC2)) {
                  if (n.Form IS form::SWIZZLE) {
                     fail("Swizzle '" + std::string(n.Token) + "' requires a vec2 operand", n.Token);
                  }
                  else fail(std::string(n.Token) + "() requires a vec2 argument", child.Token);
                  return;
               }
            }
         }
      }
      for (auto &n : Tree) {
         if (n.Type IS type::UNKNOWN) n.Type = type::SCALAR;
         if ((n.Form IS form::INPUT) and (Roles[n.input()] IS UNUSED)) Roles[n.input()] = LANE;
      }
   }
};

//********************************************************************************************************************
// Scalar DAG construction.  A scalar uses the same ID for both components, so lifting an operation only
// requires choosing which component to read.  Fold with the runtime kernels and retain non-finite operations.

struct components {
   int X, Y;
   components(int Value = -1) : X(Value), Y(Value) {}
   components(int X, int Y) : X(X), Y(Y) {}
};

struct lowering {
   std::vector<node> Nodes;
   std::unordered_map<node, int, node_hash> Interned;

   int intern(node Node) {
      auto [entry, added] = Interned.try_emplace(Node, int(Nodes.size()));
      if (added) Nodes.push_back(Node);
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

   int op(MTH Op, int A, int B = -1, int C = -1, int D = -1) {
      auto fixed = [&](int ID) { return (ID < 0) or (Nodes[ID].Kind IS kind::CONSTANT); };
      if (fixed(A) and fixed(B) and fixed(C) and fixed(D)) {
         auto value = [&](int ID) -> math_kernels::source { return { nullptr, ID < 0 ? 0 : Nodes[ID].Value }; };
         math_kernels::inputs args = { value(A), value(B), value(C), value(D) };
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
      return intern({ kind::OP, 0, Op, { A, B, C, D } });
   }

   components normalise(components P) {
      if ((Nodes[P.X].Kind IS kind::CONSTANT) and (Nodes[P.Y].Kind IS kind::CONSTANT)) {
         const math_kernels::inputs args = { { nullptr, Nodes[P.X].Value }, { nullptr, Nodes[P.Y].Value } };
         double x, y;
         math_kernels::prepare<math_kernels::scalar>(MTH::NORMALISE, args)(args, &x, &y, 1);
         if (std::isfinite(x) and std::isfinite(y)) return { constant(x), constant(y) };
      }
      const int x = intern({ kind::NORMALISE, 0, MTH::NORMALISE, { P.X, P.Y, -1, -1 } });
      return { x, intern({ kind::NORMALISE_Y, 0, MTH::NORMALISE, { x, -1, -1, -1 } }) };
   }

   // Convert source signatures to the operand order of the strip kernels.

   int component(const syntax &Node, int X, int Y, int Z) {
      const auto name = Node.Token;
      if ((name IS "+") and (Y < 0)) return X;
      if ((name IS "not") or (name IS "!")) return op(MTH::EQUAL, X, constant(0));
      if (name IS "trunc") {
         if (Nodes[X].Kind IS kind::CONSTANT) return constant(std::trunc(Nodes[X].Value));
         return intern({ kind::TRUNC, 0, MTH::FLOOR, { X, -1, -1, -1 } });
      }
      if ((Node.Op IS MTH::SELECT) and (Z < 0)) {
         const int truth = is_boolean_op(Nodes[Y]) ? Y : op(MTH::NOT_EQUAL, Y, constant(0));
         const bool conjunction = (name IS "and") or (name IS "&&");
         return conjunction ? op(MTH::SELECT, X, truth, constant(0)) : op(MTH::SELECT, X, constant(1), truth);
      }
      if (name IS "inversesqrt") return op(Node.Op, constant(1), op(MTH::SQRT, X));
      if (name IS "exp2") return op(Node.Op, constant(2), X);
      if (name IS "log2") return op(Node.Op, op(MTH::LOG, X), constant(std::numbers::log2e));
      if (name IS "radians") return op(Node.Op, X, constant(std::numbers::pi / 180));
      if (name IS "degrees") return op(Node.Op, X, constant(180 / std::numbers::pi));
      if (name IS "step") return op(Node.Op, Y, X);
      if (name IS "smoothstep") return op(Node.Op, Z, X, Y);
      return op(Node.Op, X, Y, Z);
   }

   components lower(const syntax &Node, components A, components B, components C) {
      switch (Node.Form) {
         case form::CONSTANT: return constant(Node.Value);
         case form::INPUT: {
            constexpr kind scalar[] = { kind::INPUT_A, kind::INPUT_B, kind::INPUT_C };
            constexpr kind x[] = { kind::INPUT_A_X, kind::INPUT_B_X, kind::INPUT_C_X };
            constexpr kind y[] = { kind::INPUT_A_Y, kind::INPUT_B_Y, kind::INPUT_C_Y };
            const int i = Node.input();
            if (Node.Type IS type::VEC2) return { intern({ x[i] }), intern({ y[i] }) };
            return intern({ scalar[i] });
         }
         case form::U:    return intern({ kind::POS_U });
         case form::V:    return intern({ kind::POS_V });
         case form::TIME: return intern({ kind::TIME });
         case form::POS:  return { intern({ kind::POS_U }), intern({ kind::POS_V }) };
         case form::VEC2: return B.X < 0 ? A : components(A.X, B.X);
         case form::SWIZZLE: {
            const auto last = Node.Token.size() - 1;
            const int y = Node.Token[last] IS 'x' ? A.X : A.Y;
            if (Node.Type IS type::SCALAR) return y;
            return { Node.Token[last - 1] IS 'x' ? A.X : A.Y, y };
         }
         case form::DOT:       return op(MTH::DOT, A.X, A.Y, B.X, B.Y);
         case form::LENGTH:    return op(MTH::LENGTH, A.X, A.Y);
         case form::DISTANCE:  return op(MTH::LENGTH, op(MTH::SUBTRACT, A.X, B.X), op(MTH::SUBTRACT, A.Y, B.Y));
         case form::NORMALISE: return normalise(A);
         case form::COMPONENT: {
            const int x = component(Node, A.X, B.X, C.X);
            if (Node.Type != type::VEC2) return x;
            return { x, component(Node, A.Y, B.Y, C.Y) };
         }
      }
      return {};
   }

   components build(const std::vector<syntax> &Tree) {
      std::vector<components> values;
      values.reserve(Tree.size());
      auto get = [&](int ID) { return ID < 0 ? components{} : values[ID]; };
      for (const auto &n : Tree) values.push_back(lower(n, get(n.Args[0]), get(n.Args[1]), get(n.Args[2])));
      return values.back();
   }
};

//********************************************************************************************************************
// Visit only live components, ordering heavier subtrees first.  NORMALISE_Y depends on the instruction
// producing X for scheduling, but does not read the X register.

static bool schedule(const std::vector<node> &Nodes, components Roots, program &Out)
{
   std::vector<int> weights(Nodes.size());
   for (size_t i = 0; i < Nodes.size(); ++i) {
      const auto &n = Nodes[i];
      if (n.Kind IS kind::NORMALISE_Y) weights[i] = weights[n.Args[0]];
      if (not is_op(n.Kind)) continue;
      std::array<int, 4> costs = {};
      for (int j = 0; j < 4; ++j) {
         if (n.Args[j] >= 0) costs[j] = weights[n.Args[j]];
      }
      std::ranges::sort(costs, std::greater<>());
      int live = 0, peak = 0;
      for (int cost : costs) {
         if (cost) peak = std::max(peak, live++ + cost);
      }
      weights[i] = std::max(peak, live + (n.Kind IS kind::NORMALISE ? 2 : 1));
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
         if (child < 0) break;
         child = indices[child];
         n.LaneVarying |= Out.Nodes[child].LaneVarying;
      }
      const int index = int(Out.Nodes.size());
      if (n.Kind IS kind::NORMALISE_Y) Out.Nodes[n.Args[0]].Second = index;
      if ((n.Kind >= kind::INPUT_A) and (n.Kind <= kind::INPUT_C)) {
         n.LaneVarying = Out.Inputs[int(n.Kind) - int(kind::INPUT_A)] IS input_role::LANE;
      }
      Out.UsesA |= (n.Kind IS kind::INPUT_A) or (n.Kind IS kind::INPUT_A_X) or (n.Kind IS kind::INPUT_A_Y);
      Out.UsesB |= (n.Kind IS kind::INPUT_B) or (n.Kind IS kind::INPUT_B_X) or (n.Kind IS kind::INPUT_B_Y);
      Out.UsesC |= (n.Kind IS kind::INPUT_C) or (n.Kind IS kind::INPUT_C_X) or (n.Kind IS kind::INPUT_C_Y);
      Out.UsesU |= n.Kind IS kind::POS_U;
      Out.UsesV |= n.Kind IS kind::POS_V;
      Out.UsesTime |= n.Kind IS kind::TIME;
      indices[ID] = index;
      Out.Nodes.push_back(n);
      return index;
   };

   if (Out.IsVector and (weights[Roots.Y] > weights[Roots.X])) visit(visit, Roots.Y);
   Out.RootX = visit(visit, Roots.X);
   if (Out.IsVector) Out.RootY = visit(visit, Roots.Y);
   if (not Out.UsesA) Out.Inputs[0] = input_role::UNUSED;
   if (not Out.UsesB) Out.Inputs[1] = input_role::UNUSED;
   if (not Out.UsesC) Out.Inputs[2] = input_role::UNUSED;
   return Out.Nodes.size() <= MAX_NODES;
}

//********************************************************************************************************************
// Match emit_expression's invariant pass followed by a varying lane.  Hold shared invariants across lanes.
// Destinations are allocated before sources retire, including an unused output of NORMALISE.

static void measure_registers(program &Expr)
{
   auto &nodes = Expr.Nodes;
   Expr.PeakRegs = 0;
   std::array<int, MAX_NODES> uses = {};
   for (const auto &n : nodes) {
      if (not is_op(n.Kind)) continue;
      for (int id : n.Args) {
         if (id < 0) break;
         ++uses[id];
         if (n.LaneVarying and (not nodes[id].LaneVarying)) ++uses[id];
      }
   }

   auto root = [&](int ID) { return (ID IS Expr.RootX) or (ID IS Expr.RootY); };
   for (int id : { Expr.RootX, Expr.RootY }) {
      if (id < 0) continue;
      auto &n = nodes[id];
      if (uses[id] or (not is_op(n.Kind))) continue;
      if (n.Kind IS kind::NORMALISE) {
         if ((n.Second >= 0) and ((not root(n.Second)) or uses[n.Second])) continue;
         if (n.Second >= 0) nodes[n.Second].RoundRoot = true;
      }
      n.RoundRoot = true;
   }

   ++uses[Expr.RootX];
   if (Expr.IsVector) ++uses[Expr.RootY];

   int live = 0;
   auto allocate = [&](int Count) {
      live += Count;
      Expr.PeakRegs = std::max(Expr.PeakRegs, live);
   };
   for (bool varying : { false, true }) {
      for (int i = 0; i < int(nodes.size()); ++i) {
         const auto &n = nodes[i];
         if ((n.LaneVarying != varying) or (not is_op(n.Kind))) continue;
         const bool pair = n.Kind IS kind::NORMALISE;
         allocate(pair ? 2 : 1);
         for (int id : n.Args) {
            if (id < 0) break;
            if ((not --uses[id]) and (is_op(nodes[id].Kind) or (nodes[id].Kind IS kind::NORMALISE_Y))) --live;
         }
         if (not uses[i]) --live;
         if (pair and ((n.Second < 0) or (not uses[n.Second]))) --live;
      }
   }

   // Each distinct unrounded root needs a VEC_X copy.  Its source can retire after the copy.
   auto materialise = [&](int ID) {
      const auto &n = nodes[ID];
      if (n.RoundRoot) return;
      allocate(1);
      if (is_op(n.Kind) or (n.Kind IS kind::NORMALISE_Y)) --live;
   };
   materialise(Expr.RootX);
   if (Expr.IsVector and (Expr.RootY != Expr.RootX)) materialise(Expr.RootY);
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
   p.expression(1, 0);
   if (not p.Token.empty()) p.fail("Unexpected token '" + std::string(p.Token) + "'");
   if (p.Status IS ERR::Okay) p.infer();
   if (p.Status != ERR::Okay) return p.Status;

   program result;
   result.Inputs = p.Roles;
   result.IsVector = p.Tree.back().Type IS type::VEC2;
   lowering dag;
   const auto roots = dag.build(p.Tree);
   if (not schedule(dag.Nodes, roots, result)) {
      p.fail("Expression exceeds 256 nodes", p.Tree.back().Token, ERR::ArrayFull);
      return p.Status;
   }

   // Reserve all external channels up front.  A four-channel LANE input releases a register per lane
   // for the preceding output.  A uniform input uses fewer registers or needs only one evaluation.
   measure_registers(result);
   int reserved = result.UsesU + result.UsesV;
   for (int i = 0; i < 3; ++i) {
      switch (result.Inputs[i]) {
         case input_role::UNUSED: break;
         case input_role::LANE:   reserved += 4; break;
         case input_role::SCALAR: reserved += 1 + (i IS 0); break;
         default:                 reserved += 2 + (i IS 0); break;
      }
   }

   // Hoisting keeps every shared intermediate live across lanes.  If they do not fit, recompute operations
   // in scheduled order for each lane.  Keep invariant inputs bound to lane zero.

   if ((result.PeakRegs + reserved > math_fusion::MAX_REGS) and result.Nodes[result.RootX].LaneVarying) {
      for (auto &n : result.Nodes) {
         if (is_op(n.Kind) or (n.Kind IS kind::NORMALISE_Y)) n.LaneVarying = true;
      }
      measure_registers(result);
   }
   if (result.PeakRegs + reserved > math_fusion::MAX_REGS) {
      p.fail("Expression exceeds the strip register budget", p.Tree.back().Token, ERR::InvalidValue);
      return p.Status;
   }
   Out = std::move(result);
   return ERR::Okay;
}

} // namespace math_expr

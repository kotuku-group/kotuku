// Lua parser - AST/IR node schema
// Copyright © 2025-2026 Paul Manias
//
// The schema mirrors every construct currently handled by the LuaJIT parser and describes how child nodes, source
// locations and semantic attributes are stored.
//
//  *  Expressions include literals, identifiers, calls, table constructors, unary/binary operators (including Tiri
//     extensions such as `??`, ternary selections and postfix increment), function literals and suffix operations
//     (field access, indexing, method calls, presence checks).
//  *  Statements cover assignments, declarations, control-flow (if/while/repeat, numeric & generic for loops,
//     break/continue), defer blocks, returns, chunk/local blocks and bare expression statements.
//  *  Dedicated structs capture reusable metadata (Identifier, NameRef, FunctionParameter, TableField, BlockStmt) so
//     later work can extend the IR without mutating parser internals.
//
// Nodes own their children through std::unique_ptr / std::vector so lifetime is explicit and node hierarchies can be
// transferred between passes. Every node stores a SourceSpan for diagnostics, and lightweight view helpers expose the
// contents of frequently iterated collections without leaking storage details.  Extensions should prefer adding new
// structs + AstNodeKind tags rather than repurposing existing payloads; see the "Extension guidelines" comment near
// the end of this file.
//
// Extension guidelines
// 1. Add a new AstNodeKind entry and dedicated payload struct. Do NOT overload existing
//    payloads unless semantics are identical.
// 2. Prefer storing ownership via std::unique_ptr/std::vector so that AST lifetimes are
//    explicit. Views (StatementListView / ExpressionListView) should wrap storage instead
//    of returning raw references.
// 3. Always assign a SourceSpan when constructing nodes. Builder helpers above centralise
//    invariant checks; extend them when new nodes require validation.
// 4. Keep Identifier/NameRef semantics stable so scope resolution can be threaded through
//    later passes without rewriting node shapes.

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "lexer.h"
#include "../static_type_descriptor.h"
#include "../../../../packaging/import_module_format.h"
#include "../../../../packaging/import_module_bundle.h"
#include "../../../../packaging/version_constraints.h"

class ParserDiagnostics;
class InstalledImportInterface;

// Forward declarations for recursive ownership.
struct ExprNode;
struct StmtNode;
struct BlockStmt;

using ExprNodePtr = std::unique_ptr<ExprNode>;
using StmtNodePtr = std::unique_ptr<StmtNode>;
using ExprNodeList = std::vector<ExprNodePtr>;
using StmtNodeList = std::vector<StmtNodePtr>;

// Hidden local that holds the base of a lowered field assignment block.  The leading byte cannot be produced by the
// lexer, so user code can never name it.

inline constexpr std::string_view FIELD_BLOCK_BINDING_NAME = "\x1f" "fieldblock";

// Function return type declaration for static analysis
struct FunctionReturnTypes {
   std::array<TiriType, MAX_RETURN_TYPES> types{};  // Return types (Unknown = unused slot)
   std::array<CLASSID, MAX_RETURN_TYPES> object_class_ids{}; // Inferred object-class constraints
   std::array<struct_record *, MAX_RETURN_TYPES> struct_defs{}; // Resolved layouts for struct<Name> results
   std::array<ArrayElementDescriptor, MAX_RETURN_TYPES> array_elements{};
   std::array<StaticValueHandle, MAX_RETURN_TYPES> descriptors{};
   std::array<bool, MAX_RETURN_TYPES> required{};
   uint8_t count = 0;           // Number of stored result types (0 = none)
   bool is_variadic = false;    // True if declaration ends with ... (last type repeats)
   bool is_explicit = false;    // True if explicitly declared, false if inferred
   bool is_inferred = false;    // True when semantic analysis validated every returned position
   bool has_thunk_type = false; // First result also supplies an advisory runtime type for a synthetic thunk

   [[nodiscard]] bool is_void() const { return count IS 0 and is_explicit; }
   [[nodiscard]] bool is_any() const { return count IS 1 and types[0] IS TiriType::Any; }
   [[nodiscard]] TiriType type_at(size_t Index) const {
      if (Index >= count) return is_variadic ? types[count - 1] : TiriType::Unknown;
      return types[Index];
   }
   [[nodiscard]] bool required_at(size_t Index) const {
      if (Index >= count) return is_variadic and count > 0 ? required[count - 1] : false;
      return required[Index];
   }
   [[nodiscard]] TiriType thunk_type() const {
      if (count IS 0 or (not is_explicit and not has_thunk_type)) return TiriType::Unknown;
      return types[0];
   }
};

// Convert type name string to TiriType
[[nodiscard]] TiriType parse_type_name(std::string_view Name);

// Convert TiriType to display string
[[nodiscard]] std::string_view type_name(TiriType Type);

// Infer the result type of an expression from its AST structure
// Returns TiriType::Unknown if type cannot be inferred (e.g., function calls without return type info)
[[nodiscard]] TiriType infer_expression_type(const ExprNode& Expr);

// Extended type inference that also returns object class ID for object types
struct InferredTypeInfo {
   TiriType type = TiriType::Unknown;
   CLASSID object_class_id = CLASSID::NIL; // Object type identifier
   struct_record *struct_def = nullptr; // Resolved layout for Struct results
};
[[nodiscard]] InferredTypeInfo infer_expression_type_ext(const ExprNode& Expr);

// Convert TiriType to LJ type tag base value (0-13)
// The LJ_T* tags are defined as ~value, so LJ_TNIL = ~0, LJ_TSTR = ~4, etc.
// Returns 0xFF (255) for Unknown/Any types that should trigger evaluation
[[nodiscard]] uint8_t tiri_type_to_lj_tag(TiriType Type);

enum class LiteralKind : uint8_t {
   Nil,
   Boolean,
   Number,
   String
};

// Annotation argument value - supports the types allowed in annotation syntax
struct AnnotationArgValue {
   enum class Type : uint8_t { Nil, Bool, Number, String, Array };
   Type type = Type::Nil;
   bool bool_value = false;
   double number_value = 0.0;
   GCstr* string_value = nullptr;
   bool string_literal = false;
   std::vector<AnnotationArgValue> array_value;
};

// Single annotation entry with name and arguments
struct AnnotationEntry {
   GCstr* name = nullptr;                                     // Annotation name (e.g., "Test", "Requires")
   SourceSpan span{};                                         // Source location of the annotation
   std::vector<std::pair<GCstr*, AnnotationArgValue>> args;   // Named arguments (key-value pairs)
};

enum class AstUnaryOperator : uint8_t {
   Negate,
   Not,
   Length,
   BitNot
};

enum class AstUpdateOperator : uint8_t {
   Increment,
   Decrement
};

enum class AstBinaryOperator : uint8_t {
   Add,
   Subtract,
   Multiply,
   Divide,
   Modulo,
   Power,
   Concat,
   NotEqual,
   Equal,
   Approx,
   LessThan,
   GreaterEqual,
   LessEqual,
   GreaterThan,
   BitAnd,
   BitOr,
   BitXor,
   ShiftLeft,
   ShiftRight,
   LogicalAnd,
   LogicalOr,
   IfEmpty,
   HasFlag,
   Contains
};

enum class TernaryConditionMode : uint8_t {
   Standard,
   Extended
};

enum class NameResolution : uint8_t {
   Unresolved,
   Local,
   Upvalue,
   Global,
   Environment,
   BuiltinCallable
};

enum class AssignmentTargetResolution : uint8_t {
   Unresolved,
   Blank,
   ExistingLocal,
   ExistingUpvalue,
   ExistingGlobal,
   NewLocal,
   Invalid
};

[[nodiscard]] bool assignment_target_is_existing_lexical(AssignmentTargetResolution Resolution) noexcept;
[[nodiscard]] bool assignment_target_is_existing_storage(AssignmentTargetResolution Resolution) noexcept;
[[nodiscard]] bool assignment_target_creates_local(AssignmentTargetResolution Resolution) noexcept;

enum class TableFieldKind : uint8_t {
   Array,
   Record,
   Computed
};

enum class AssignmentOperator : uint8_t {
   Plain,
   Add,
   Subtract,
   Multiply,
   Divide,
   Modulo,
   Concat,
   IfEmpty,
   IfNil
};

enum class LoopStyle : uint8_t {
   WhileLoop,
   RepeatUntil
};

enum class CallDispatch : uint8_t {
   Direct,
   // Member forms retain their receiver.  Runtime context management is gated on that receiver being a table.
   MemberNamed,
   MemberComputed,
   SafeMemberNamed,
   SafeMemberComputed,
   // receiver.member?(...): the receiver must be a table and only a nil member skips the call.
   OptionalMemberNamed,
   LegacyMethod,
   LegacySafeMethod
};

// Receiver handling for a statically selected built-in dot method.

enum class MethodReceiverGuard : uint8_t {
   None,         // receiver.method(...)
   NilSafe,      // receiver?.method(...): a nil receiver skips the call
   RequireTable  // receiver.method?(...): a non-table receiver raises before the call
};

enum class CallArgumentSyntax : uint8_t {
   Synthetic,
   Parenthesised,
   TableConstructor,
   StringLiteral
};

// Retention performed by compiler-generated typed-array constructors, including their optional padding wrapper.
// Ordinary calls never acquire retention semantics from their name or signature.
enum class CallResultRetention : uint8_t {
   None,
   ArrayElements,
   FirstArgument
};

//********************************************************************************************************************

struct Identifier {
   GCstr *symbol = nullptr;
   SourceSpan span{};
   bool is_blank = false;
   bool has_close = false;
   bool has_const = false;  // Const attribute flag - variable cannot be reassigned
   bool has_view = false;   // View attribute flag - first object array read is non-owning
   bool has_weak = false;   // Weak-value cell backing for a local target
   bool is_future_reserved = false;  // True when parsed from a keyword reserved for future syntax
   TiriType type = TiriType::Unknown;  // Explicit type annotation (Unknown = no annotation)
   struct_record *struct_def = nullptr; // Resolved layout for struct<Name> annotations
   ArrayElementDescriptor array_element{}; // Member identity for array<Element> annotations
   mutable StaticBindingID binding_id{};
   mutable StaticValueHandle static_value{};
   mutable TiriType global_contract_type = TiriType::Unknown;
   mutable CLASSID global_contract_object_class_id = CLASSID::NIL;
   mutable struct_record *global_contract_struct_def = nullptr;
   mutable ArrayElementDescriptor global_contract_array_element{};
   mutable GlobalContractPolicy global_contract_policy = GlobalContractPolicy::Advisory;

   // Default constructor
   Identifier() = default;

   // Constructor for creating identifier from a string
   // Uses lua_State to intern the string
   Identifier(lua_State* L, const char* Name, SourceSpan Span = {});

   // Constructor for creating identifier using keepstr (LexState method)
   // This variant is used when the string needs to be kept in the lexer's string table
   static Identifier from_keepstr(GCstr* Symbol, SourceSpan Span = {}) {
      Identifier id;
      id.symbol = Symbol;
      id.span = Span;
      id.is_blank = false;
      id.has_close = false;
      id.has_const = false;
      id.has_view = false;
      id.has_weak = false;
      id.is_future_reserved = false;
      return id;
   }
};

struct NameRef {
   Identifier identifier;
   NameResolution resolution = NameResolution::Unresolved;
   AssignmentTargetResolution assignment_resolution = AssignmentTargetResolution::Unresolved;
   uint16_t slot = 0;
   mutable StaticBindingID binding_id{};
   bool sees_initial_forward_function = false;
   bool sees_completed_function = false;
};

struct LiteralValue {
   LiteralKind kind = LiteralKind::Nil;
   bool bool_value = false;
   lua_Number number_value = 0.0;
   GCstr *string_value = nullptr;

   // Default constructor (nil)
   LiteralValue() = default;

   // Construct a nil literal
   static LiteralValue nil() { return LiteralValue{}; }

   // Construct a boolean literal
   static LiteralValue boolean(bool Value) {
      LiteralValue lit;
      lit.kind = LiteralKind::Boolean;
      lit.bool_value = Value;
      return lit;
   }

   // Construct a number literal
   static LiteralValue number(lua_Number Value) {
      LiteralValue lit;
      lit.kind = LiteralKind::Number;
      lit.number_value = Value;
      return lit;
   }

   // Construct a string literal
   static LiteralValue string(GCstr* Value) {
      LiteralValue lit;
      lit.kind = LiteralKind::String;
      lit.string_value = Value;
      return lit;
   }
};

struct FunctionParameter {
   Identifier name;
   TiriType type = TiriType::Any;
   struct_record *struct_def = nullptr;
   ArrayElementDescriptor array_element{};
   bool type_is_explicit = false;
   bool required = false;
};

struct DirectCallTarget {
   DirectCallTarget() = default;
   DirectCallTarget(const DirectCallTarget&) = delete;
   DirectCallTarget& operator=(const DirectCallTarget&) = delete;
   DirectCallTarget(DirectCallTarget&&) noexcept = default;
   DirectCallTarget& operator=(DirectCallTarget&&) noexcept = default;
   ExprNodePtr callable;
   ~DirectCallTarget();
};

using CallTarget = std::variant<DirectCallTarget>;

struct CurrentContextExprPayload {};
struct VarArgExprPayload {};

struct UnaryExprPayload {
   UnaryExprPayload() = default;
   UnaryExprPayload(const UnaryExprPayload&) = delete;
   UnaryExprPayload& operator=(const UnaryExprPayload&) = delete;
   UnaryExprPayload(UnaryExprPayload&&) noexcept = default;
   UnaryExprPayload& operator=(UnaryExprPayload&&) noexcept = default;
   AstUnaryOperator op = AstUnaryOperator::Negate;
   ExprNodePtr operand;
   ~UnaryExprPayload();
};

struct UpdateExprPayload {
   UpdateExprPayload() = default;
   UpdateExprPayload(const UpdateExprPayload&) = delete;
   UpdateExprPayload& operator=(const UpdateExprPayload&) = delete;
   UpdateExprPayload(UpdateExprPayload&&) noexcept = default;
   UpdateExprPayload& operator=(UpdateExprPayload&&) noexcept = default;
   AstUpdateOperator op = AstUpdateOperator::Increment;
   bool is_postfix = false;
   ExprNodePtr target;
   ~UpdateExprPayload();
};

struct TypeTestDescriptor {
   TiriType type = TiriType::Unknown;
   ArrayElementDescriptor array_element{};
   CLASSID object_class_id = CLASSID::NIL;
   struct_record *struct_def = nullptr;
   bool constrained = false;
};

struct TypeTestExprPayload {
   TypeTestExprPayload() = default;
   TypeTestExprPayload(const TypeTestExprPayload&) = delete;
   TypeTestExprPayload& operator=(const TypeTestExprPayload&) = delete;
   TypeTestExprPayload(TypeTestExprPayload&&) noexcept = default;
   TypeTestExprPayload& operator=(TypeTestExprPayload&&) noexcept = default;
   ExprNodePtr value;
   TypeTestDescriptor descriptor{};
   bool negated = false;
   ~TypeTestExprPayload();
};

struct BinaryExprPayload {
   BinaryExprPayload() = default;
   BinaryExprPayload(const BinaryExprPayload&) = delete;
   BinaryExprPayload& operator=(const BinaryExprPayload&) = delete;
   BinaryExprPayload(BinaryExprPayload&&) noexcept = default;
   BinaryExprPayload& operator=(BinaryExprPayload&&) noexcept = default;
   AstBinaryOperator op = AstBinaryOperator::Add;
   ExprNodePtr left;
   ExprNodePtr right;
   ~BinaryExprPayload();
};

struct ComparisonChainExprPayload {
   ComparisonChainExprPayload() = default;
   ComparisonChainExprPayload(const ComparisonChainExprPayload&) = delete;
   ComparisonChainExprPayload& operator=(const ComparisonChainExprPayload&) = delete;
   ComparisonChainExprPayload(ComparisonChainExprPayload&&) noexcept = default;
   ComparisonChainExprPayload& operator=(ComparisonChainExprPayload&&) noexcept = default;
   std::vector<AstBinaryOperator> operators;
   ExprNodeList operands;
   ~ComparisonChainExprPayload();
};

struct TernaryExprPayload {
   TernaryExprPayload() = default;
   TernaryExprPayload(const TernaryExprPayload&) = delete;
   TernaryExprPayload& operator=(const TernaryExprPayload&) = delete;
   TernaryExprPayload(TernaryExprPayload&&) noexcept = default;
   TernaryExprPayload& operator=(TernaryExprPayload&&) noexcept = default;
   TernaryConditionMode condition_mode = TernaryConditionMode::Standard;
   ExprNodePtr condition;
   ExprNodePtr if_true;
   ExprNodePtr if_false;
   ~TernaryExprPayload();
};

struct PresenceExprPayload {
   PresenceExprPayload() = default;
   PresenceExprPayload(const PresenceExprPayload&) = delete;
   PresenceExprPayload& operator=(const PresenceExprPayload&) = delete;
   PresenceExprPayload(PresenceExprPayload&&) noexcept = default;
   PresenceExprPayload& operator=(PresenceExprPayload&&) noexcept = default;
   ExprNodePtr value;
   ~PresenceExprPayload();
};

struct PipeExprPayload {
   PipeExprPayload() = default;
   PipeExprPayload(const PipeExprPayload&) = delete;
   PipeExprPayload& operator=(const PipeExprPayload&) = delete;
   PipeExprPayload(PipeExprPayload&&) noexcept = default;
   PipeExprPayload& operator=(PipeExprPayload&&) noexcept = default;
   ExprNodePtr lhs;              // Left-hand side expression (piped value)
   ExprNodePtr rhs_call;         // Right-hand side CallExpr or SafeCallExpr
   uint32_t limit = 0;           // Result limit (0 = unlimited)
   ~PipeExprPayload();
};

struct CallExprPayload {
   CallExprPayload() = default;
   CallExprPayload(const CallExprPayload&) = delete;
   CallExprPayload& operator=(const CallExprPayload&) = delete;
   CallExprPayload(CallExprPayload&&) noexcept = default;
   CallExprPayload& operator=(CallExprPayload&&) noexcept = default;
   CallTarget target;
   CallDispatch dispatch = CallDispatch::Direct;
   ExprNodeList arguments;
   CallArgumentSyntax argument_syntax = CallArgumentSyntax::Synthetic;
   CallResultRetention result_retention = CallResultRetention::None;
   bool forwards_multret = false;
   bool receives_pipe_results = false;
   BuiltinCallableID compiler_callable = BuiltinCallableID::Invalid;
   struct BuiltinMethodCall {
      const fprototype *prototype = nullptr;
      BuiltinCallableID callable = BuiltinCallableID::Invalid;
      TiriType receiver_type = TiriType::Unknown;
      MethodReceiverGuard guard = MethodReceiverGuard::None;
      bool arguments_validated = false;
   };
   mutable std::optional<BuiltinMethodCall> builtin_method;
   mutable const fprototype *native_prototype = nullptr;
   mutable bool native_arguments_validated = false;
   struct RuntimeBuiltinMethodCall {
      GCstr *member = nullptr;
      bool safe = false;
   };
   mutable std::optional<RuntimeBuiltinMethodCall> runtime_builtin_method;
   // Set when this is a direct call to the unshadowed built-in setmetatable() whose target the author owns.
   // Only an authorised call may promote an ordinary table to contextual; every other spelling raises at runtime instead.
   mutable bool authorised_contextual_designation = false;
   // Static contextuality of the table returned by an authorised designation.  An unresolved metatable deliberately
   // leaves this Unknown unless the target was already contextual.
   mutable StaticContextuality contextual_designation_result = StaticContextuality::Unknown;
   mutable bool unresolved_method_reported = false;
   mutable bool optional_receiver_reported = false;
   mutable bool no_discard_reported = false;
   mutable TiriType result_type = TiriType::Unknown;  // Inferred return type (e.g., Object for obj.new())
   mutable CLASSID object_class_id = CLASSID::NIL; // CLASSID if result is Object
   mutable struct_record *struct_def = nullptr; // Resolved layout if result is Struct, or callable struct definition
   mutable StaticCallableHandle callable{};
   mutable StaticResultSetHandle results{};
   ~CallExprPayload();
};

struct MemberExprPayload {
   MemberExprPayload() = default;
   MemberExprPayload(const MemberExprPayload&) = delete;
   MemberExprPayload& operator=(const MemberExprPayload&) = delete;
   MemberExprPayload(MemberExprPayload&&) noexcept = default;
   MemberExprPayload& operator=(MemberExprPayload&&) noexcept = default;
   ExprNodePtr table;
   Identifier member;
   bool is_call_target = false;                       // True if this expression is the callee of a function call
   mutable CLASSID class_id = CLASSID::NIL;           // CLASSID if base is Object
   mutable bool builtin_shadow_reported = false;
   ~MemberExprPayload();
};

// Selection of a module function through a compiler-managed namespace, e.g. mCore.PreciseTime.
//
// This is a leaf node: it carries no base expression, because a module namespace is compiler metadata rather than a
// script value.  The emitter resolves `binding` to the hidden local that dependency activation produced, so no
// table member lookup is involved.  Retaining a dedicated node keeps generic member emission from restoring table
// semantics to a namespace, and gives static analysis the module signature without a value descriptor.

struct ModuleFunctionExprPayload {
   Identifier binding;                                // Hidden local holding the callable, assigned by the dependency
   Identifier function;                               // Canonical function name, for diagnostics and metadata lookup
   StaticModuleHandle module = nullptr;               // Immutable module signature; never a script value
   GCstr *namespace_name = nullptr;                   // Source namespace spelling, for diagnostics
};

struct IndexExprPayload {
   IndexExprPayload() = default;
   IndexExprPayload(const IndexExprPayload&) = delete;
   IndexExprPayload& operator=(const IndexExprPayload&) = delete;
   IndexExprPayload(IndexExprPayload&&) noexcept = default;
   IndexExprPayload& operator=(IndexExprPayload&&) noexcept = default;
   ExprNodePtr table;
   ExprNodePtr index;
   ~IndexExprPayload();
};

struct SafeMemberExprPayload {
   SafeMemberExprPayload() = default;
   SafeMemberExprPayload(const SafeMemberExprPayload&) = delete;
   SafeMemberExprPayload& operator=(const SafeMemberExprPayload&) = delete;
   SafeMemberExprPayload(SafeMemberExprPayload&&) noexcept = default;
   SafeMemberExprPayload& operator=(SafeMemberExprPayload&&) noexcept = default;
   ExprNodePtr table;
   Identifier member;
   bool is_call_target = false;                       // True if this expression is the callee of a function call
   mutable CLASSID class_id = CLASSID::NIL;           // CLASSID if base is Object
   ~SafeMemberExprPayload();
};

struct SafeIndexExprPayload {
   SafeIndexExprPayload() = default;
   SafeIndexExprPayload(const SafeIndexExprPayload&) = delete;
   SafeIndexExprPayload& operator=(const SafeIndexExprPayload&) = delete;
   SafeIndexExprPayload(SafeIndexExprPayload&&) noexcept = default;
   SafeIndexExprPayload& operator=(SafeIndexExprPayload&&) noexcept = default;
   ExprNodePtr table;
   ExprNodePtr index;
   ~SafeIndexExprPayload();
};

struct ResultFilterPayload {
   ResultFilterPayload() = default;
   ResultFilterPayload(const ResultFilterPayload&) = delete;
   ResultFilterPayload& operator=(const ResultFilterPayload&) = delete;
   ResultFilterPayload(ResultFilterPayload&&) noexcept = default;
   ResultFilterPayload& operator=(ResultFilterPayload&&) noexcept = default;

   ExprNodePtr expression;     // The wrapped expression (must be a call)
   uint64_t keep_mask = 0;     // Bitmask: bit N = 1 means keep value N
   uint8_t explicit_count = 0; // Number of explicitly specified positions
   bool trailing_keep = false; // True if last symbol was *, false if _

   ~ResultFilterPayload();
};

struct TableField {
   TableField() = default;
   TableField(const TableField&) = delete;
   TableField& operator=(const TableField&) = delete;
   TableField(TableField&&) noexcept = default;
   TableField& operator=(TableField&&) noexcept = default;
   TableFieldKind kind = TableFieldKind::Array;
   SourceSpan span{};
   std::optional<Identifier> name;
   ExprNodePtr key;
   ExprNodePtr value;
   bool builtin_shadow_reported = false;
   ~TableField();
};

struct TableExprPayload {
   TableExprPayload() = default;
   TableExprPayload(const TableExprPayload&) = delete;
   TableExprPayload& operator=(const TableExprPayload&) = delete;
   TableExprPayload(TableExprPayload&&) noexcept = default;
   TableExprPayload& operator=(TableExprPayload&&) noexcept = default;
   std::vector<TableField> fields;
   bool has_array_part = false;
   // Set by the `entity { ... }` prefix designation form.  The constructed table is permanently contextual, and the
   // emitter appends the uniform table-marking operation after the constructor has been materialised.
   bool contextual = false;
   ~TableExprPayload();
};

// Context binding declared by `function[...]`.  The reference is evaluated once, in the enclosing scope, when the
// closure is created.  Every kind other than None carries the ordinary dispatch policy, so entity dispatch does not
// push the receiver and native callback registration captures no context.

enum class FunctionContextKind : uint8_t {
   None,     // No binding; entity dispatch pushes the receiver
   Ordinary, // function[]: inherits the caller's context and binds nothing
   Strong,   // function[X]: always runs in X, which the closure retains
   Weak      // function[<weak> X]: always runs in X, which the closure holds weakly
};

struct FunctionContextBinding {
   FunctionContextKind kind = FunctionContextKind::None;
   ExprNodePtr reference;              // X for Strong and Weak; null otherwise
   mutable bool reported = false;      // A binding diagnostic was issued; suppresses repeats from later passes

   [[nodiscard]] bool is_bound() const {
      return kind IS FunctionContextKind::Strong or kind IS FunctionContextKind::Weak;
   }
};

struct FunctionExprPayload {
   FunctionExprPayload() = default;
   FunctionExprPayload(const FunctionExprPayload&) = delete;
   FunctionExprPayload& operator=(const FunctionExprPayload&) = delete;
   FunctionExprPayload(FunctionExprPayload&&) noexcept = default;
   FunctionExprPayload& operator=(FunctionExprPayload&&) noexcept = default;
   std::vector<FunctionParameter> parameters;
   bool is_vararg = false;
   bool is_thunk = false;              // Marks function as thunk
   FunctionContextBinding context;     // function[], function[X] or function[<weak> X]
   mutable FunctionReturnTypes return_types{}; // Declared, validated inferred or advisory result metadata
   mutable StaticCallableHandle callable{};
   const FunctionExprPayload *forward_declaration = nullptr; // Earlier local declaration sharing this binding
   std::unique_ptr<BlockStmt> body;
   std::vector<AnnotationEntry> annotations;  // Annotations attached to this function

   // Result positions that callers must store or forward (bit N is result N+1).  This semantic contract is normalised
   // from @NoDiscard and remains independent of the runtime annotation payload, which may omit annotation details.

   static_assert(MAX_RETURN_TYPES <= 8, "no_discard_results stores one bit per result position");
   uint8_t no_discard_results = 0;
   SourceSpan no_discard_span{};               // Location of the @NoDiscard declaration for diagnostics
   mutable bool no_discard_reported = false;   // Suppresses repeat declaration diagnostics across analysis passes

   [[nodiscard]] bool no_discard_at(size_t Position) const {
      return Position < MAX_RETURN_TYPES and (this->no_discard_results & (1u << Position)) != 0;
   }

   // True if the function inherits the caller's context during entity member dispatch.
   [[nodiscard]] bool is_ordinary() const { return context.kind != FunctionContextKind::None; }
   [[nodiscard]] bool is_forward_declaration() const;

   ~FunctionExprPayload();
};

// Render a function context binding for diagnostics and tooling.  The reference overload returns the reference as
// written ('a.b', 'a[...]', '&field' or '&&'); the binding overload returns '[]', '[X]' or '[<weak> X]', or an empty
// string when there is no binding.

[[nodiscard]] std::string context_binding_text(const ExprNode &Reference);
[[nodiscard]] std::string context_binding_text(const FunctionContextBinding &Binding);

// Deferred expression payload: wraps an expression for lazy evaluation <{ expr }> or <type{ expr }>
struct DeferredExprPayload {
   DeferredExprPayload() = default;
   DeferredExprPayload(const DeferredExprPayload&) = delete;
   DeferredExprPayload& operator=(const DeferredExprPayload&) = delete;
   DeferredExprPayload(DeferredExprPayload&&) noexcept = default;
   DeferredExprPayload& operator=(DeferredExprPayload&&) noexcept = default;
   ExprNodePtr inner;              // The wrapped expression to be evaluated lazily
   TiriType deferred_type = TiriType::Unknown;  // Expected result type (inferred or explicit)
   bool type_explicit = false;     // True if type was explicitly annotated (e.g. <string{ expr }>)
   ~DeferredExprPayload();
};

// Range expression payload: represents {start to stop} or {start into stop} literal syntax

struct RangeExprPayload {
   RangeExprPayload() = default;
   RangeExprPayload(const RangeExprPayload&) = delete;
   RangeExprPayload& operator=(const RangeExprPayload&) = delete;
   RangeExprPayload(RangeExprPayload&&) noexcept = default;
   RangeExprPayload& operator=(RangeExprPayload&&) noexcept = default;
   ExprNodePtr start;      // Start index expression
   ExprNodePtr stop;       // Stop index expression
   ExprNodePtr step;       // Optional step expression
   bool inclusive = false; // True for `into` (inclusive), false for `to` (exclusive)
   ~RangeExprPayload();
};

// Relational operator for choose expression patterns

enum class ChooseRelationalOp : uint8_t {
   None,         // Equality comparison (default)
   LessThan,     // < pattern
   LessEqual,    // <= pattern
   GreaterThan,  // > pattern
   GreaterEqual  // >= pattern
};

// A single case arm in a choose expression

struct ChooseCase {
   ChooseCase() = default;
   ChooseCase(const ChooseCase&) = delete;
   ChooseCase& operator=(const ChooseCase&) = delete;
   ChooseCase(ChooseCase&&) noexcept = default;
   ChooseCase& operator=(ChooseCase&&) noexcept = default;

   ExprNodePtr pattern;     // Pattern to match (nullptr for else, wildcard, tuple or type pattern)
   std::optional<TypeTestDescriptor> type_pattern; // Type-test descriptor for a single-value type pattern
   ExprNodeList tuple_patterns;    // Patterns for tuple match positions (empty if single-value)
   std::vector<bool> tuple_wildcards; // True for wildcard positions in tuple patterns
   ExprNodePtr guard;       // Optional when clause (nullptr if none)
   ExprNodePtr result;      // Result expression (nullptr if statement result)
   StmtNodePtr result_stmt; // Result statement for statement context (nullptr if expression result)
   bool is_else = false;    // True if this is the else branch
   bool is_wildcard = false; // True if pattern is _ (matches any value, no comparison)
   bool is_table_pattern = false; // True if pattern is { key = value, ... } (table pattern)
   bool is_tuple_pattern = false; // True if pattern is (p1, p2, ...) (tuple pattern)
   bool has_statement_result = false; // True if result is a statement (assignment) rather than expression
   ChooseRelationalOp relational_op = ChooseRelationalOp::None; // Relational pattern operator (< <= > >=)
   SourceSpan span{};

   ~ChooseCase();
};

// Choose expression payload: choose scrutinee from pattern -> result ... end
struct ChooseExprPayload {
   ChooseExprPayload() = default;
   ChooseExprPayload(const ChooseExprPayload&) = delete;
   ChooseExprPayload& operator=(const ChooseExprPayload&) = delete;
   ChooseExprPayload(ChooseExprPayload&&) noexcept = default;
   ChooseExprPayload& operator=(ChooseExprPayload&&) noexcept = default;

   ExprNodePtr scrutinee;           // Single value being matched (nullptr if tuple)
   ExprNodeList scrutinee_tuple;    // Tuple scrutinee elements (empty if single-value)
   std::vector<ChooseCase> cases;   // Pattern cases
   size_t inferred_tuple_arity = 0; // Non-zero when arity was inferred from first pattern (for func() returning N values)

   // Helper methods for tuple scrutinee
   bool is_tuple_scrutinee() const { return not scrutinee_tuple.empty(); }
   size_t tuple_arity() const { return scrutinee_tuple.size(); }
   bool has_inferred_arity() const { return inferred_tuple_arity > 0; }

   ~ChooseExprPayload();
};

// Shared raise payload. A single value is classified as code or message at runtime.
struct RaisePayload {
   RaisePayload() = default;
   RaisePayload(const RaisePayload&) = delete;
   RaisePayload& operator=(const RaisePayload&) = delete;
   RaisePayload(RaisePayload&&) noexcept = default;
   RaisePayload& operator=(RaisePayload&&) noexcept = default;

   bool rethrow = false;
   ExprNodePtr error_code;   // Code or message value; absent only for rethrow
   ExprNodePtr message;      // Optional: explicit custom error message

   ~RaisePayload();
};

struct ExprNode {
   AstNodeKind kind = AstNodeKind::LiteralExpr;
   SourceSpan span{};
   bool is_grouped = false;
   bool is_checked = false; // Promote an unsafe first result while preserving the expression's complete result set
   mutable StaticValueHandle static_value{};
   mutable StaticResultSetHandle static_results{};
   std::variant<LiteralValue, NameRef, CurrentContextExprPayload, VarArgExprPayload, UnaryExprPayload,
      UpdateExprPayload, TypeTestExprPayload, BinaryExprPayload, ComparisonChainExprPayload, TernaryExprPayload,
      PresenceExprPayload, PipeExprPayload, CallExprPayload, MemberExprPayload,
      IndexExprPayload, SafeMemberExprPayload, SafeIndexExprPayload,
      ResultFilterPayload, TableExprPayload, FunctionExprPayload, DeferredExprPayload,
      RangeExprPayload, ChooseExprPayload, ModuleFunctionExprPayload, RaisePayload>
      data;

   ExprNode() = default;
   ExprNode(AstNodeKind Kind, SourceSpan Span) : kind(Kind), span(Span) {}
};

[[nodiscard]] bool expression_never_returns(const ExprNode &Expression);

struct IfClause {
   IfClause() = default;
   IfClause(const IfClause&) = delete;
   IfClause& operator=(const IfClause&) = delete;
   IfClause(IfClause&&) noexcept = default;
   IfClause& operator=(IfClause&&) noexcept = default;
   ExprNodePtr condition;
   std::unique_ptr<BlockStmt> block;
   ~IfClause();
};

struct AssignmentStmtPayload {
   AssignmentStmtPayload() = default;
   AssignmentStmtPayload(AssignmentOperator op, ExprNodeList targets, ExprNodeList values)
      : op(op), targets(std::move(targets)), values(std::move(values)) {}
   AssignmentStmtPayload(const AssignmentStmtPayload&) = delete;
   AssignmentStmtPayload& operator=(const AssignmentStmtPayload&) = delete;
   AssignmentStmtPayload(AssignmentStmtPayload&&) noexcept = default;
   AssignmentStmtPayload& operator=(AssignmentStmtPayload&&) noexcept = default;
   AssignmentOperator op = AssignmentOperator::Plain;
   ExprNodeList targets;
   ExprNodeList values;
   ~AssignmentStmtPayload();
};

struct LocalDeclStmtPayload {
   LocalDeclStmtPayload(AssignmentOperator op, std::vector<Identifier> names, ExprNodeList values)
      : op(op), names(std::move(names)), values(std::move(values)) {}
   LocalDeclStmtPayload(const LocalDeclStmtPayload&) = delete;
   LocalDeclStmtPayload& operator=(const LocalDeclStmtPayload&) = delete;
   LocalDeclStmtPayload(LocalDeclStmtPayload&&) noexcept = default;
   LocalDeclStmtPayload& operator=(LocalDeclStmtPayload&&) noexcept = default;
   AssignmentOperator op = AssignmentOperator::Plain;  // Supports ??= conditional assignment
   std::vector<Identifier> names;
   ExprNodeList values;
   bool implicit_declaration = false; // Source omitted the explicit 'local' keyword
   uint32_t module_dependency = UINT32_MAX; // Descriptor ordinal for compiler-generated module activation
   ~LocalDeclStmtPayload();
};

struct GlobalDeclStmtPayload {
   GlobalDeclStmtPayload(AssignmentOperator op, std::vector<Identifier> names, ExprNodeList values)
      : op(op), names(std::move(names)), values(std::move(values)) {}
   GlobalDeclStmtPayload(const GlobalDeclStmtPayload&) = delete;
   GlobalDeclStmtPayload& operator=(const GlobalDeclStmtPayload&) = delete;
   GlobalDeclStmtPayload(GlobalDeclStmtPayload&&) noexcept = default;
   GlobalDeclStmtPayload& operator=(GlobalDeclStmtPayload&&) noexcept = default;
   AssignmentOperator op = AssignmentOperator::Plain;  // Supports ??= conditional assignment
   std::vector<Identifier> names;
   ExprNodeList values;
   ~GlobalDeclStmtPayload();
};

struct ExternDeclStmtPayload {
   explicit ExternDeclStmtPayload(std::vector<Identifier> Names)
      : names(std::move(Names)) {}
   ExternDeclStmtPayload(const ExternDeclStmtPayload&) = delete;
   ExternDeclStmtPayload& operator=(const ExternDeclStmtPayload&) = delete;
   ExternDeclStmtPayload(ExternDeclStmtPayload&&) noexcept = default;
   ExternDeclStmtPayload& operator=(ExternDeclStmtPayload&&) noexcept = default;
   std::vector<Identifier> names;
   ~ExternDeclStmtPayload();
};

struct LocalFunctionStmtPayload {
   LocalFunctionStmtPayload(Identifier name, std::unique_ptr<FunctionExprPayload> function)
      : name(std::move(name)), function(std::move(function)) {}
   LocalFunctionStmtPayload(const LocalFunctionStmtPayload&) = delete;
   LocalFunctionStmtPayload& operator=(const LocalFunctionStmtPayload&) = delete;
   LocalFunctionStmtPayload(LocalFunctionStmtPayload&&) noexcept = default;
   LocalFunctionStmtPayload& operator=(LocalFunctionStmtPayload&&) noexcept = default;
   Identifier name;
   std::unique_ptr<FunctionExprPayload> function;
   ~LocalFunctionStmtPayload();
};

struct FunctionNamePath {
   std::vector<Identifier> segments;
   bool is_explicit_global = false;  // True when declared with `global function`
};

struct FunctionStmtPayload {
   FunctionStmtPayload(FunctionNamePath name, std::unique_ptr<FunctionExprPayload> function)
      : name(std::move(name)), function(std::move(function)) {}
   FunctionStmtPayload(const FunctionStmtPayload&) = delete;
   FunctionStmtPayload& operator=(const FunctionStmtPayload&) = delete;
   FunctionStmtPayload(FunctionStmtPayload&&) noexcept = default;
   FunctionStmtPayload& operator=(FunctionStmtPayload&&) noexcept = default;
   FunctionNamePath name;
   std::unique_ptr<FunctionExprPayload> function;
   ~FunctionStmtPayload();
};

struct IfStmtPayload {
   IfStmtPayload(std::vector<IfClause> clauses)
      : clauses(std::move(clauses)) {}
   IfStmtPayload(const IfStmtPayload&) = delete;
   IfStmtPayload& operator=(const IfStmtPayload&) = delete;
   IfStmtPayload(IfStmtPayload&&) noexcept = default;
   IfStmtPayload& operator=(IfStmtPayload&&) noexcept = default;
   std::vector<IfClause> clauses;
   ~IfStmtPayload();
};

struct LoopStmtPayload {
   LoopStmtPayload(LoopStyle style, ExprNodePtr condition, std::unique_ptr<BlockStmt> body)
      : style(style), condition(std::move(condition)), body(std::move(body)) {}
   LoopStmtPayload(const LoopStmtPayload&) = delete;
   LoopStmtPayload& operator=(const LoopStmtPayload&) = delete;
   LoopStmtPayload(LoopStmtPayload&&) noexcept = default;
   LoopStmtPayload& operator=(LoopStmtPayload&&) noexcept = default;
   LoopStyle style = LoopStyle::WhileLoop;
   ExprNodePtr condition;
   std::unique_ptr<BlockStmt> body;
   ~LoopStmtPayload();
};

struct NumericForStmtPayload {
   NumericForStmtPayload(Identifier control, ExprNodePtr start, ExprNodePtr stop,
                         ExprNodePtr step, std::unique_ptr<BlockStmt> body)
      : control(std::move(control)), start(std::move(start)), stop(std::move(stop)),
        step(std::move(step)), body(std::move(body)) {}
   NumericForStmtPayload(const NumericForStmtPayload&) = delete;
   NumericForStmtPayload& operator=(const NumericForStmtPayload&) = delete;
   NumericForStmtPayload(NumericForStmtPayload&&) noexcept = default;
   NumericForStmtPayload& operator=(NumericForStmtPayload&&) noexcept = default;
   Identifier control;
   ExprNodePtr start;
   ExprNodePtr stop;
   ExprNodePtr step;
   std::unique_ptr<BlockStmt> body;
   ~NumericForStmtPayload();
};

struct RangeForStmtPayload {
   RangeForStmtPayload(Identifier Control, ExprNodePtr Start, ExprNodePtr Stop, ExprNodePtr Step,
                       bool Inclusive, std::unique_ptr<BlockStmt> Body)
      : control(std::move(Control)), start(std::move(Start)), stop(std::move(Stop)), step(std::move(Step)),
        inclusive(Inclusive), body(std::move(Body)) {}
   RangeForStmtPayload(const RangeForStmtPayload&) = delete;
   RangeForStmtPayload& operator=(const RangeForStmtPayload&) = delete;
   RangeForStmtPayload(RangeForStmtPayload&&) noexcept = default;
   RangeForStmtPayload& operator=(RangeForStmtPayload&&) noexcept = default;
   Identifier control;
   ExprNodePtr start;
   ExprNodePtr stop;
   ExprNodePtr step;
   bool inclusive = false;
   std::unique_ptr<BlockStmt> body;
   ~RangeForStmtPayload();
};

enum class GenericForTarget : uint8_t {
   IteratorProtocol,
   BareTable,
   BareTarget
};

struct GenericForStmtPayload {
   GenericForStmtPayload(std::vector<Identifier> names, ExprNodeList iterators,
                         std::unique_ptr<BlockStmt> body)
      : names(std::move(names)), iterators(std::move(iterators)), body(std::move(body)) {}
   GenericForStmtPayload(const GenericForStmtPayload&) = delete;
   GenericForStmtPayload& operator=(const GenericForStmtPayload&) = delete;
   GenericForStmtPayload(GenericForStmtPayload&&) noexcept = default;
   GenericForStmtPayload& operator=(GenericForStmtPayload&&) noexcept = default;
   std::vector<Identifier> names;
   ExprNodeList iterators;
   GenericForTarget target = GenericForTarget::IteratorProtocol;
   std::unique_ptr<BlockStmt> body;
   ~GenericForStmtPayload();
};

struct ReturnStmtPayload {
   ReturnStmtPayload(ExprNodeList values, bool forwards_call)
      : values(std::move(values)), forwards_call(forwards_call) {}
   ReturnStmtPayload(const ReturnStmtPayload&) = delete;
   ReturnStmtPayload& operator=(const ReturnStmtPayload&) = delete;
   ReturnStmtPayload(ReturnStmtPayload&&) noexcept = default;
   ReturnStmtPayload& operator=(ReturnStmtPayload&&) noexcept = default;
   ExprNodeList values;
   bool forwards_call = false;
   ~ReturnStmtPayload();
};

struct BreakStmtPayload {};

struct ContinueStmtPayload {};

struct DeferStmtPayload {
   DeferStmtPayload(std::unique_ptr<FunctionExprPayload> callable, ExprNodeList arguments = {})
      : callable(std::move(callable)), arguments(std::move(arguments)) {}
   DeferStmtPayload(const DeferStmtPayload&) = delete;
   DeferStmtPayload& operator=(const DeferStmtPayload&) = delete;
   DeferStmtPayload(DeferStmtPayload&&) noexcept = default;
   DeferStmtPayload& operator=(DeferStmtPayload&&) noexcept = default;
   std::unique_ptr<FunctionExprPayload> callable;
   ExprNodeList arguments;
   ~DeferStmtPayload();
};

struct DoStmtPayload {
   DoStmtPayload(std::unique_ptr<BlockStmt> block)
      : block(std::move(block)) {}
   DoStmtPayload(const DoStmtPayload&) = delete;
   DoStmtPayload& operator=(const DoStmtPayload&) = delete;
   DoStmtPayload(DoStmtPayload&&) noexcept = default;
   DoStmtPayload& operator=(DoStmtPayload&&) noexcept = default;
   std::unique_ptr<BlockStmt> block;
   ~DoStmtPayload();
};

struct ContextStmtPayload {
   ContextStmtPayload(ExprNodePtr Reference, std::unique_ptr<BlockStmt> Block)
      : reference(std::move(Reference)), block(std::move(Block)) {}
   ContextStmtPayload(const ContextStmtPayload&) = delete;
   ContextStmtPayload& operator=(const ContextStmtPayload&) = delete;
   ContextStmtPayload(ContextStmtPayload&&) noexcept = default;
   ContextStmtPayload& operator=(ContextStmtPayload&&) noexcept = default;
   ExprNodePtr reference;
   std::unique_ptr<BlockStmt> block;
   ~ContextStmtPayload();
};

struct ConditionalShorthandStmtPayload {
   ConditionalShorthandStmtPayload(ExprNodePtr condition, StmtNodePtr body)
      : condition(std::move(condition)), body(std::move(body)) {}
   ConditionalShorthandStmtPayload(const ConditionalShorthandStmtPayload&) = delete;
   ConditionalShorthandStmtPayload& operator=(const ConditionalShorthandStmtPayload&) = delete;
   ConditionalShorthandStmtPayload(ConditionalShorthandStmtPayload&&) noexcept = default;
   ConditionalShorthandStmtPayload& operator=(ConditionalShorthandStmtPayload&&) noexcept = default;
   ExprNodePtr condition;
   StmtNodePtr body;
   ~ConditionalShorthandStmtPayload();
};

// Exception clause for try...except...end blocks
struct ExceptClause {
   ExceptClause() = default;
   ExceptClause(const ExceptClause&) = delete;
   ExceptClause& operator=(const ExceptClause&) = delete;
   ExceptClause(ExceptClause&&) noexcept = default;
   ExceptClause& operator=(ExceptClause&&) noexcept = default;

   std::optional<Identifier> exception_var;  // Optional: e in "except e when ..."
   ExprNodeList filter_codes;                // Error codes from when clause (empty = catch-all)
   std::unique_ptr<BlockStmt> block;         // except block body
   SourceSpan span{};

   ~ExceptClause();
};

// Try-except statement payload: try ... except ... success ... end
struct TryExceptPayload {
   TryExceptPayload() = default;
   TryExceptPayload(const TryExceptPayload&) = delete;
   TryExceptPayload& operator=(const TryExceptPayload&) = delete;
   TryExceptPayload(TryExceptPayload&&) noexcept = default;
   TryExceptPayload& operator=(TryExceptPayload&&) noexcept = default;

   std::unique_ptr<BlockStmt> try_block;       // The try body
   std::vector<ExceptClause> except_clauses;   // Zero or more except handlers
   std::unique_ptr<BlockStmt> success_block;   // Optional success block (runs after defers, only if no exception)
   bool enable_trace = false;                  // If true, capture stack trace on exception

   ~TryExceptPayload();
};

struct CheckallStmtPayload {
   CheckallStmtPayload() = default;
   explicit CheckallStmtPayload(std::unique_ptr<BlockStmt> Block) : block(std::move(Block)) {}
   CheckallStmtPayload(const CheckallStmtPayload&) = delete;
   CheckallStmtPayload& operator=(const CheckallStmtPayload&) = delete;
   CheckallStmtPayload(CheckallStmtPayload&&) noexcept = default;
   CheckallStmtPayload& operator=(CheckallStmtPayload&&) noexcept = default;

   std::unique_ptr<BlockStmt> block;

   ~CheckallStmtPayload();
};

using RaiseStmtPayload = RaisePayload;

// Check statement payload: check expression
struct CheckStmtPayload {
   CheckStmtPayload() = default;
   CheckStmtPayload(const CheckStmtPayload&) = delete;
   CheckStmtPayload& operator=(const CheckStmtPayload&) = delete;
   CheckStmtPayload(CheckStmtPayload&&) noexcept = default;
   CheckStmtPayload& operator=(CheckStmtPayload&&) noexcept = default;

   ExprNodePtr error_code;   // Expression evaluating to error code

   ~CheckStmtPayload();
};

enum class ImportedModuleState : uint8_t {
   Resolving,
   Parsed,
   InterfaceReady,
   Emitted,
   Failed
};

struct ImportedModuleKey {
   std::string resolved_path;
   std::string logical_request;
   std::string selected_version;
   bool package_managed = false;
   bool imported_root = true;

   bool operator==(const ImportedModuleKey &) const = default;
};

struct ImportedModuleKeyHash {
   size_t operator()(const ImportedModuleKey &Key) const noexcept {
      size_t hash = std::hash<std::string>{}(Key.resolved_path);
      hash ^= std::hash<std::string>{}(Key.logical_request) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
      hash ^= std::hash<std::string>{}(Key.selected_version) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
      hash ^= size_t(Key.package_managed) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
      hash ^= size_t(Key.imported_root) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
      return hash;
   }
};

// Exports of a module compiled from source, indexed by the same declarations and first-declaration precedence that
// its portable interface applies.  Cold importers use it before interface preparation; see source_module_member().
struct SourceModuleExports {
   std::unordered_map<std::string, const FunctionExprPayload *> exports; // Qualified name to callable, if any
   std::unordered_set<std::string> namespaces;
};

// Definition-level state shared by every non-local import edge in one root compilation.
struct ImportedModuleUnit {
   ImportedModuleKey key;
   ImportedModuleState state = ImportedModuleState::Resolving;
   std::shared_ptr<BlockStmt> body;
   std::string module_identity;
   tiri::import_cache::Identity module_cache_identity;
   std::string_view module_cache_miss_reason = "new";
   std::optional<tiri::PackageIdentity> declared_package;
   std::optional<tiri::DependencyRequirements> dependency_requirements;
   tiri::import_cache::FinalisedInterfacePtr interface_artifact;
   tiri::import_cache::CachedModuleArtifactPtr cache_artifact; // Validated fragment graph of a cache hit.
   std::shared_ptr<const InstalledImportInterface> installed_interface;
   std::unique_ptr<SourceModuleExports> source_exports;
   std::vector<FuncState::DependencyDescriptor> module_dependencies;
   uint8_t file_source_idx = 0;
   bool module_cache_hit = false;
   bool assignment_resolved = false;
   bool static_discovered = false;
   uint32_t static_propagation_generation = 0;
   bool type_analysed = false;
   bool unanalysed_lowered = false;
   bool interface_prepared = false;
   bool ownership_visited = false;
   uint32_t compilation_record = UINT32_MAX;
};

struct ImportEntryPayload {
   ImportEntryPayload() = default;
   ImportEntryPayload(const ImportEntryPayload&) = delete;
   ImportEntryPayload& operator=(const ImportEntryPayload&) = delete;
   ImportEntryPayload(ImportEntryPayload&&) noexcept = default;
   ImportEntryPayload& operator=(ImportEntryPayload&&) noexcept = default;

   std::optional<Identifier> namespace_name;   // The local variable name (alias or default)
   std::string lib_path;                       // Resolved path to library file
   std::string default_namespace;              // The declared namespace for _LIB lookup
   std::unique_ptr<BlockStmt> inlined_body;    // Parsed content of imported file
   std::shared_ptr<ImportedModuleUnit> module_unit; // Shared definition for a non-local imported module
   std::optional<tiri::PackageImportRequirement> package_requirement; // Constraint belonging to this import edge
   uint8_t file_source_idx = 0;                // FileSource index for this imported file
   bool module_initialiser = false;            // Execute body through a child prototype for non-local imports
   bool module_already_imported = false;       // Publish aliases without repeating an earlier module activation
   bool state_satisfied = false;               // Active state supplies the module; emit no executable reference
   bool reuses_namespace_binding = false;      // A declaration or import already bound this registry namespace locally

   ~ImportEntryPayload();
};

// Import statement payload: local imports are inlined; non-local imports retain source AST for module initialisers.
struct ImportStmtPayload {
   ImportStmtPayload() = default;
   ImportStmtPayload(const ImportStmtPayload&) = delete;
   ImportStmtPayload& operator=(const ImportStmtPayload&) = delete;
   ImportStmtPayload(ImportStmtPayload&&) noexcept = default;
   ImportStmtPayload& operator=(ImportStmtPayload&&) noexcept = default;

   std::vector<ImportEntryPayload> entries;

   ~ImportStmtPayload();
};

enum class NamespaceDeclarationMode : uint8_t {
   Create,
   Join
};

struct NamespaceStmtPayload {
   NamespaceStmtPayload() = default;
   NamespaceStmtPayload(const NamespaceStmtPayload&) = delete;
   NamespaceStmtPayload& operator=(const NamespaceStmtPayload&) = delete;
   NamespaceStmtPayload(NamespaceStmtPayload&&) noexcept = default;
   NamespaceStmtPayload& operator=(NamespaceStmtPayload&&) noexcept = default;

   Identifier name;
   ExprNodePtr initialiser;
   NamespaceDeclarationMode mode = NamespaceDeclarationMode::Join;
   bool reuses_import_binding = false;

   ~NamespaceStmtPayload();
};

// With statement payload: with obj1, obj2 do ... end - auto-lock/unlock objects
struct WithStmtPayload {
   WithStmtPayload(ExprNodeList objects, std::unique_ptr<BlockStmt> block)
      : objects(std::move(objects)), block(std::move(block)) {}
   WithStmtPayload(const WithStmtPayload&) = delete;
   WithStmtPayload& operator=(const WithStmtPayload&) = delete;
   WithStmtPayload(WithStmtPayload&&) noexcept = default;
   WithStmtPayload& operator=(WithStmtPayload&&) noexcept = default;
   ExprNodeList objects;
   std::unique_ptr<BlockStmt> block;
   ~WithStmtPayload();
};

struct ExpressionStmtPayload {
   ExpressionStmtPayload(ExprNodePtr expression)
      : expression(std::move(expression)) {}
   ExpressionStmtPayload(const ExpressionStmtPayload&) = delete;
   ExpressionStmtPayload& operator=(const ExpressionStmtPayload&) = delete;
   ExpressionStmtPayload(ExpressionStmtPayload&&) noexcept = default;
   ExpressionStmtPayload& operator=(ExpressionStmtPayload&&) noexcept = default;
   ExprNodePtr expression;
   ~ExpressionStmtPayload();
};

//********************************************************************************************************************

struct StmtNode {
   AstNodeKind kind = AstNodeKind::ExpressionStmt;
   SourceSpan span{};
   std::variant<AssignmentStmtPayload, LocalDeclStmtPayload, GlobalDeclStmtPayload,
      ExternDeclStmtPayload, LocalFunctionStmtPayload, FunctionStmtPayload, IfStmtPayload,
      LoopStmtPayload, NumericForStmtPayload, RangeForStmtPayload, GenericForStmtPayload,
      ReturnStmtPayload, BreakStmtPayload, ContinueStmtPayload, DeferStmtPayload,
      DoStmtPayload, ContextStmtPayload, ConditionalShorthandStmtPayload, TryExceptPayload,
      CheckallStmtPayload, RaiseStmtPayload, CheckStmtPayload, ImportStmtPayload, NamespaceStmtPayload, WithStmtPayload,
      ExpressionStmtPayload>
      data;

   StmtNode() = default;
   StmtNode(AstNodeKind Kind, SourceSpan Span) : kind(Kind), span(Span) {}
};

//********************************************************************************************************************

// Concept for AST node pointer types (ExprNodePtr, StmtNodePtr)
template<typename NodePtr>
concept AstNodePointer = requires(NodePtr ptr) {
   { *ptr } -> std::convertible_to<const typename NodePtr::element_type&>;
   { ptr.get() } -> std::same_as<typename NodePtr::element_type*>;
};

// Unified template for AST node list views
// Provides a read-only view over std::vector<std::unique_ptr<T>> collections.
template<AstNodePointer NodePtr>
class AstNodeListView {
   using NodeList = std::vector<NodePtr>;
   using NodeType = typename NodePtr::element_type;

public:
   constexpr AstNodeListView() noexcept = default;
   explicit constexpr AstNodeListView(const NodeList& Nodes) noexcept : storage(&Nodes) {}

   class Iterator {
   public:
      using InnerIterator = typename NodeList::const_iterator;
      using iterator_category = std::forward_iterator_tag;
      using difference_type = std::ptrdiff_t;
      using value_type = const NodeType;
      using pointer = const NodeType*;
      using reference = const NodeType&;

      Iterator() = default;
      explicit Iterator(InnerIterator It) : iter(It) {}
      reference operator*() const { return *(*this->iter); }
      pointer operator->() const { return this->iter->get(); }
      Iterator& operator++() { ++this->iter; return *this; }
      bool operator==(const Iterator& Other) const { return this->iter IS Other.iter; }
      bool operator!=(const Iterator& Other) const { return not(*this IS Other); }

   private:
      InnerIterator iter{};
   };

   [[nodiscard]] const NodeType& operator[](size_t Index) const {
      lj_assertX(this->storage and Index < this->storage->size(), "Node index out of range");
      return *(*this->storage)[Index];
   }

   [[nodiscard]] Iterator begin() const { return this->storage ? Iterator(this->storage->begin()) : Iterator(); }
   [[nodiscard]] Iterator end() const { return this->storage ? Iterator(this->storage->end()) : Iterator(); }
   [[nodiscard]] size_t size() const noexcept { return this->storage ? this->storage->size() : 0; }
   [[nodiscard]] bool empty() const noexcept { return this->size() IS 0; }

private:
   const NodeList* storage = nullptr;
};

// Type aliases for specific node list views
using StatementListView = AstNodeListView<StmtNodePtr>;
using ExpressionListView = AstNodeListView<ExprNodePtr>;

//********************************************************************************************************************

struct BlockStmt {
   SourceSpan span{};
   StmtNodeList statements;

   [[nodiscard]] StatementListView view() const { return StatementListView(this->statements); }

   ~BlockStmt();
};

//********************************************************************************************************************
// Builder helpers

ExprNodePtr make_literal_expr(SourceSpan span, const LiteralValue& literal);
ExprNodePtr make_identifier_expr(SourceSpan span, const NameRef& reference);
ExprNodePtr make_current_context_expr(SourceSpan span);
ExprNodePtr make_vararg_expr(SourceSpan span);
ExprNodePtr make_unary_expr(SourceSpan span, AstUnaryOperator op, ExprNodePtr operand);
ExprNodePtr make_update_expr(SourceSpan span, AstUpdateOperator op, bool is_postfix, ExprNodePtr target);
ExprNodePtr make_type_test_expr(
   SourceSpan span, ExprNodePtr value, TypeTestDescriptor descriptor, bool negated);
ExprNodePtr make_binary_expr(SourceSpan span, AstBinaryOperator op, ExprNodePtr left, ExprNodePtr right);
ExprNodePtr make_comparison_chain_expr(SourceSpan span, std::vector<AstBinaryOperator> operators,
   ExprNodeList operands);
ExprNodePtr make_ternary_expr(SourceSpan span, TernaryConditionMode mode, ExprNodePtr condition, ExprNodePtr if_true,
   ExprNodePtr if_false);
ExprNodePtr make_presence_expr(SourceSpan span, ExprNodePtr value);
ExprNodePtr make_pipe_expr(SourceSpan span, ExprNodePtr lhs, ExprNodePtr rhs_call, uint32_t limit);
ExprNodePtr make_call_expr(SourceSpan span, ExprNodePtr callee, ExprNodeList arguments, bool forwards_multret,
   CallArgumentSyntax argument_syntax = CallArgumentSyntax::Synthetic);
ExprNodePtr make_optional_member_call_expr(SourceSpan span, ExprNodePtr callee, ExprNodeList arguments,
   bool forwards_multret);
ExprNodePtr make_member_expr(SourceSpan span, ExprNodePtr table, Identifier member);
ExprNodePtr make_module_function_expr(SourceSpan span, Identifier binding, Identifier function,
   StaticModuleHandle module, GCstr *namespace_name);
ExprNodePtr make_index_expr(SourceSpan span, ExprNodePtr table, ExprNodePtr index);
ExprNodePtr make_safe_member_expr(SourceSpan span, ExprNodePtr table, Identifier member);
ExprNodePtr make_safe_index_expr(SourceSpan span, ExprNodePtr table, ExprNodePtr index);
ExprNodePtr make_result_filter_expr(SourceSpan span, ExprNodePtr expression, uint64_t keep_mask, uint8_t explicit_count, bool trailing_keep);
ExprNodePtr make_table_expr(SourceSpan span, std::vector<TableField> fields, bool has_array_part);
ExprNodePtr make_function_expr(SourceSpan Span, std::vector<FunctionParameter> Parameters, bool IsVararg,
   std::unique_ptr<BlockStmt> Body, bool IsThunk = false, FunctionReturnTypes ReturnTypes = {});
ExprNodePtr make_deferred_expr(SourceSpan span, ExprNodePtr inner, TiriType type = TiriType::Unknown, bool type_explicit = false);
ExprNodePtr make_range_expr(SourceSpan span, ExprNodePtr start, ExprNodePtr stop, bool inclusive,
   ExprNodePtr step = nullptr);
ExprNodePtr make_choose_expr(SourceSpan span, ExprNodePtr scrutinee, std::vector<ChooseCase> cases, size_t inferred_arity = 0);
ExprNodePtr make_choose_expr_tuple(SourceSpan span, ExprNodeList scrutinee_tuple, std::vector<ChooseCase> cases);
std::unique_ptr<FunctionExprPayload> make_function_payload(std::vector<FunctionParameter> Parameters, bool IsVararg,
   std::unique_ptr<BlockStmt> Body, bool IsThunk = false, FunctionReturnTypes ReturnTypes = {});
std::unique_ptr<BlockStmt> make_block(SourceSpan span, StmtNodeList statements);
StmtNodePtr make_assignment_stmt(SourceSpan span, AssignmentOperator op, ExprNodeList targets, ExprNodeList values);
StmtNodePtr make_local_decl_stmt(SourceSpan span, std::vector<Identifier> names, ExprNodeList values);
StmtNodePtr make_return_stmt(SourceSpan span, ExprNodeList values, bool forwards_call);
StmtNodePtr make_expression_stmt(SourceSpan span, ExprNodePtr expression);

[[nodiscard]] size_t ast_statement_child_count(const StmtNode& node);
[[nodiscard]] size_t ast_expression_child_count(const ExprNode& node);

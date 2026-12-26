# XQuery Expression Evaluator Architecture

## Overview
The XPath/XQuery expression evaluator traverses the AST produced by the parser and computes the runtime value for each
node. The implementation lives primarily in `eval_expression.cpp` with supporting routines in adjacent files.

## Dispatch Mechanism
`XPathEvaluator::evaluate_expression()` checks recursion depth and sandbox limits, then switches on
`ExprNode->type`. Related node kinds can share a handler, as cast and castable do. Callback-based
Search starts at `evaluate_ast()` in `eval_context.cpp`. The XML-specific predicate operations are
recognised in `evaluate_predicate()` before normal expression evaluation.

When adding a node type, update `src/xquery/constants.tdl` and regenerate headers. Declare the handler
in `xquery.h`, implement it in the appropriate evaluator file and add a case to the expression switch.
Add Flute coverage under `src/xquery/tests/` and run the XQuery tests.

## Focus and cardinality

Use a local `ContextGuard` from `xquery.h` to establish a nested focus. It restores the previous node,
attribute, atomic item, position and size on scope exit. Use `VariableBindingGuard` for variable bindings.
Use `for_sequence_length()` from `eval_detail.h` to count XPath items. An empty string, map or array is
one item. A sequence can contain attributes or composite values without a corresponding node pointer.

## Handler Method Conventions
All handlers use the signature:

```cpp
XPathVal handle_<type>(const XPathNode *Node, uint32_t CurrentPrefix);
```

* **Node**: Non-null AST node provided by the dispatcher.
* **CurrentPrefix**: Namespace prefix index for QName resolution during evaluation.
* **Return**: `XPathVal` representing the computed result (empty with `expression_unsupported` flagged on failure).

Handlers must:

* Validate structural preconditions and record user-facing diagnostics with `record_error()`.
* Set `expression_unsupported = true` on unrecoverable errors and propagate child flags.
* Reuse helper utilities (e.g., `evaluate_predicate()`, `promoted_numeric_type()`) to enforce consistent semantics.
* Use accessor helpers on `XPathNode` instead of manual child/field indexing.

## Performance Considerations
* Handler functions are intentionally small to encourage inlining and instruction cache locality.
* Binary operator handling is split into logical, set, sequence, arithmetic, and comparison helpers for clarity and
  CPU-friendly branching.
* Avoid heap allocations in hot paths; prefer arena-backed storage provided by the evaluator.
* Operator nodes produced by the parser populate cached enum hints (`BinaryOperationKind`, `UnaryOperationKind`). The
  handlers consult `get_cached_binary_kind()` / `get_cached_unary_kind()` first and decode the operator text when
  hints are absent.

## Testing
After modifying dispatch logic or handlers, run the module build and labelled tests:

```bash
cmake --build --preset agents --target xquery
cmake --install build/agents
ctest --preset agents -L xquery
```

These steps rebuild the evaluator, install updated artefacts, and execute the dedicated XQuery regression suite.

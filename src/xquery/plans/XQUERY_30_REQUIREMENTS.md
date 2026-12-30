# XQuery 3.0 Compliance Requirements

This document records missing W3C XQuery 3.0 features discovered during the audit of Kōtuku's XQuery module.

## Summary of audited 3.0 features

| Feature | Current status | Evidence | Impact |
| --- | --- | --- | --- |
| Try/catch expressions | [Implemented](XQUERY_TRY_CATCH_PLAN.md) | 164 of 165 QT3 cases pass | One computed namespace constructor remains blocked. |
| Switch expressions | Not tokenised or parsed | `switch` is absent from the tokenizer's reserved keywords, so expressions like `switch($x)` cannot even lex | Users must fall back to verbose `typeswitch` cases |
| FLWOR windowing | [Implemented](XQUERY_WINDOWING_PLAN.md) | 97 of 98 QT3 cases pass | One XML assertion strips expected indentation. |
| Extension expressions | [Implemented](#extension-expressions) | 47 of 51 QT3 extension cases pass | Four XML assertions strip expected indentation. |
| Higher-order functions (inline `function(){}` expressions, function items, dynamic invocation) | Parser only supports prolog `declare function` and runtime function calls; no inline literals, simple map operator, arrow operator, or lookup operator | `parse_primary_expr` never handles inline `function` nodes; binary operator table lacks `!` and tokenizer lacks `=>` | Blocks arrow chains, partial application, and dynamic function APIs added in 3.0 |

## Detailed gap notes

### Try/catch expressions

The parser recognises contextual `try` and `catch` in XQuery 3.0. Handlers match expanded names and wildcards and bind seven implicit error variables. See the [Flute cases](../tests/test_func_ext.tiri), [compiled checks](../unit_tests.cpp) and [Stage 3 results](../../../docs/plans/xquery_qt3_phase_4.md#stage-3-results).

### Switch expressions
- XQuery 3.0 adds the `switch` expression that simplifies `typeswitch`; only `typeswitch` exists today, so queries must emulate switch semantics.
- Implement keyword recognition, parser production, and evaluation analogous to the existing `typeswitch` handler.

### FLWOR windowing and allowing empty
- XQuery 3.0 supports interleaved clauses, grouping, typed bindings and `allowing empty`. An ordinary `for` binding with this modifier retains an empty input as one tuple with position zero. The [FLWOR tests](../tests/test_flwor.tiri) cover empty inputs and dynamic type checks.
- [Tumbling and sliding windows](XQUERY_WINDOWING_PLAN.md) bind typed sequences and optional boundary variables in start order. An empty window input produces no windows.

### Extension expressions

The [tokeniser](../parse/xquery_tokeniser.cpp) reads each pragma as one token. The [parser](../parse/xquery_parser.cpp) validates its name in the enclosing namespace scope. Kōtuku ignores all pragma namespaces and evaluates the fallback once. An absent fallback raises `XQST0079`. An explicit `()` returns the empty sequence. The [Flute tests](../tests/test_func_ext.tiri) cover language versions, raw content, namespace errors and preservation of node identity.

Attribute templates use the query tokeniser so that `(#` and `(:` remain literal in nested XML text. URI-qualified pragma names reject the reserved XMLNS namespace after decoding character references and normalising whitespace.

### Higher-order functions & arrow/simple map operators
- Inline `function($x){ ... }` expressions, the simple map operator `!`, and the arrow operator `=>` are the primary entry points to function items in 3.0, but the parser only permits prolog `declare function` definitions and call expressions.
- Adding these constructs requires AST additions, call-site bindings for closures, dynamic function invocation, and operator parsing for `!` and `=>`.

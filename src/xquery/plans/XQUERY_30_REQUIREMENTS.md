# XQuery 3.0 Compliance Requirements

This document records missing W3C XQuery 3.0 features discovered during the audit of Kōtuku's XQuery module.

## Summary of unsupported 3.0 features

| Feature | Current status | Evidence | Impact |
| --- | --- | --- | --- |
| Try/Catch expressions | Not tokenised or parsed | Keyword table in `src/xquery/parse/xquery_tokeniser.cpp` lacks `try`/`catch`; parser never branches on a try expression | Error recovery specified by 3.0 cannot be expressed |
| Switch expressions | Not tokenised or parsed | `switch` is absent from the tokenizer's reserved keywords, so expressions like `switch($x)` cannot even lex | Users must fall back to verbose `typeswitch` cases |
| FLWOR windowing | [Planned](XQUERY_WINDOWING_PLAN.md) | The parser recognises ordinary `for` bindings but lacks `for tumbling window` and `for sliding window`. | Queries cannot partition an input sequence into windows. |
| Higher-order functions (inline `function(){}` expressions, function items, dynamic invocation) | Parser only supports prolog `declare function` and runtime function calls; no inline literals, simple map operator, arrow operator, or lookup operator | `parse_primary_expr` never handles inline `function` nodes; binary operator table lacks `!` and tokenizer lacks `=>` | Blocks arrow chains, partial application, and dynamic function APIs added in 3.0 |

## Detailed gap notes

### Try/Catch expressions
- The tokenizer enumerates every reserved word it recognises, but `try` and `catch` are missing, so a `try { ... } catch` sequence is lexed as generic identifiers and rejected during parsing.
- Add tokens, AST nodes, and evaluator handlers so queries can handle dynamic errors as required by §3.0 "Try/Catch Expressions".

### Switch expressions
- XQuery 3.0 adds the `switch` expression that simplifies `typeswitch`; only `typeswitch` exists today, so queries must emulate switch semantics.
- Implement keyword recognition, parser production, and evaluation analogous to the existing `typeswitch` handler.

### FLWOR windowing and allowing empty
- XQuery 3.0 supports interleaved clauses, grouping, typed bindings and `allowing empty`. An ordinary `for` binding with this modifier retains an empty input as one tuple with position zero. The [FLWOR tests](../tests/test_flwor.tiri) cover empty inputs and dynamic type checks.
- [Window clauses](XQUERY_WINDOWING_PLAN.md) require separate grammar and evaluation. An empty window input produces no windows.

### Higher-order functions & arrow/simple map operators
- Inline `function($x){ ... }` expressions, the simple map operator `!`, and the arrow operator `=>` are the primary entry points to function items in 3.0, but the parser only permits prolog `declare function` definitions and call expressions.
- Adding these constructs requires AST additions, call-site bindings for closures, dynamic function invocation, and operator parsing for `!` and `=>`.

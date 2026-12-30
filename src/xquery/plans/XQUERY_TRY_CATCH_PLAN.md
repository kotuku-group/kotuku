# XQuery 3.0 try/catch

Implemented on 30 December 2026 in [Wave 4, Stage 3](../../../docs/plans/xquery_qt3_phase_4.md#stage-3-results). The [XQuery 3.0 grammar](https://www.w3.org/TR/xquery-30/#id-try-catch) supersedes the earlier proposal for typed catch parameters and an error object.

## Grammar and scope

[The parser](../parse/xquery_parser.cpp) recognises `try` at the same expression level as `if` and `typeswitch`. Both `try` and `catch` remain available as names. Each pair of braces encloses a full expression. Write `()` for an empty sequence. Missing handlers, empty braces and explicit handler parameters raise `XPST0003`.

```xquery
try { 10 div xs:integer($input) }
catch err:FOAR0001 | err:FORG0001 { 0 }
catch * { error($err:code, $err:description, $err:value) }
```

Each handler has one or more name tests separated by `|`. Names match by namespace URI and local name. Wildcards include `*`, `prefix:*`, `*:local` and `Q{uri}*`. Prefixes, variable references, types and call signatures are checked even in skipped branches. The handler variables belong to the standard error namespace regardless of the prefix chosen in the prolog.

In automatic mode, a `try` expression selects XQuery 3.0 evaluation for the module's own functions and variable initialisers. Shared declarations retain their original mode. The parser checks parenthesised item types and nested function parameter types in skipped handlers. Each imported library resolves calls against its own declarations, including private helpers.

## Evaluation

[The evaluator](../eval/eval_expression.cpp) returns a successful target unchanged. When a dynamic or type error occurs, it discards partial results and runs the first matching handler in the enclosing focus. A call made inside the target can raise a catchable error. An earlier binding, including a lazily evaluated global, retains its original error scope. An unmatched error or a new error in a handler propagates to the outer expression. Static failures and sandbox limits bypass handlers.

An explicit `fn:serialize()` call inside the target can raise a catchable serialization error. The single-argument call `fn:error(())` raises `XPTY0004`. With a description, `fn:error((), "detail")` uses the default error code.

[Engine diagnostics](../eval/eval.cpp) and [fn:error](../functions/func_diagnostics.cpp) retain the formatted message for uncaught errors. The handler receives these implicit variables.

| Variable | Value |
|---|---|
| `$err:code` | An `xs:QName` retaining the original prefix. The default is `err:FOER0000`. |
| `$err:description` | An optional string. Omitted descriptions in `fn:error` give `()`. |
| `$err:value` | The typed third argument of `fn:error`, or `()`. Nodes keep their identity. |
| `$err:module` | The library location when known, otherwise `()`. |
| `$err:line-number`, `$err:column-number` | One-based positions in the enclosing source for calls and binary operators, including those inside attribute templates, otherwise `()`. |
| `$err:additional` | Currently `()`. |

## Verification

[Compiled checks](../unit_tests.cpp) cover grammar, languages, static scope, skipped signatures and error propagation. [Flute tests](../tests/test_func_ext.tiri) cover namespace aliases, typed payloads, constructor unwinding, nested handlers and query reuse. [Reserved names](../tests/test_reserved_words.tiri) and [sandbox tests](../tests/test_sandbox.tiri) cover XML integration.

The two QT3 suites pass 164 of 165 cases after [Stage 4](XQUERY_WINDOWING_PLAN.md). In `try-catch-variable-binding-outside-5` the window type error propagates before the return expression runs. In `-6` the enclosing handler returns 0. The remaining case, `try-catch-all-dynamic-errors-caught-14`, needs the computed namespace constructor to raise `XQDY0101` (QT-22).

The review fixes passed all 29 standard XQuery suites, including the [cached import regression](../tests/test_module_loading.tiri) and the [QT3 harness tests](../tests/test_qt_harness.tiri). Across 17 selected QT3 suites, 1,390 of 1,568 cases passed. Compared with the Stage 3 results, `K-ErrorFunc-4` and `XPTY0004_12` now pass and no previously passing case failed. The `fn:error` suite passed all 97 cases.

# XQuery 3.0 window clauses

Implemented on 30 December 2026 in Wave 4, Stage 4. The [window clause grammar](https://www.w3.org/TR/xquery-30/#id-windows) applies in XQuery 3.0. XPath, XQuery 1.0 and automatic XML searches retain their existing grammar.

## Grammar and scope

[The parser](../parse/xquery_parser.cpp) recognises `for tumbling window` and `for sliding window` as initial or intermediate FLWOR clauses. The keywords keep their ordinary meanings as names elsewhere. Both forms require `start`. Sliding windows also require `end`. Each condition can bind the current item, its one-based position, the previous item and the next item, in that order. A missing neighbour binds to `()`.

```xquery
for sliding window $pair as xs:integer+ in 1 to 4
   start at $i when true()
   only end at $j when $j eq $i + 1
return sum($pair)
```

This returns `(3, 5, 7)`. Removing `only` also returns 4 for the last, incomplete pair.

A single [WINDOW_CLAUSE node](../xquery.h) carries the window variable and its optional sequence type. Its children hold the input expression, start test and optional end test. `XPathWindowClause` records the mode, `only` and both sets of names. The parser reuses the ordinary binding grammar for the variable, type and input. Only ordinary `for` bindings accept `allowing empty`.

The input sees the incoming tuple. Start bindings enter scope before the start condition and remain visible in the end condition. End bindings enter scope before the end condition. The window variable itself enters scope afterwards. Later clauses see all declared bindings. Duplicate expanded names in one window raise `XQST0103`. Unknown variable references raise `XPST0008`.

## Evaluation

[The FLWOR evaluator](../eval/eval_flwor.cpp) evaluates the input once per incoming tuple, retaining the enclosing focus. It tests starts in input order. For each successful start it searches for the first matching end from that item onwards, keeping the start bindings fixed.

- Tumbling windows with an explicit end resume at the item after the end. With an implicit end, the next successful start closes the pending window immediately before the new start.
- Sliding windows resume the start search at the next item. This allows overlaps and preserves start order even when later windows close first.
- At the end of input, `only end` discards unmatched windows. Other windows close on the final item and bind any end variables there. Empty input produces no windows.

Each emitted tuple preserves item types, duplicates and node identity. The evaluator checks the whole window against its declared sequence type before running later clauses. A mismatch raises `XPTY0004`. A handler enclosing the window can catch it. A handler inside the return expression cannot.

For sliding windows, the evaluator can reuse a matching end or an exhausted search within the same input tuple. It does so for simple expressions built from constants, end variables and pure operators when no callbacks are registered. A later start inside the searched interval has the same first matching end. Tests that depend on start variables still run separately for each start.

The evaluator materialises the input and charges sandbox steps for emitted items. Copying overlapping windows can still require quadratic work when many starts share a late end.

## Verification

The [compiled checks](../unit_tests.cpp) cover clause order, scope, namespace aliases, cardinality and error recovery. The [FLWOR tests](../tests/test_flwor.tiri) cover boundaries, ordering, grouping, counting, nested windows, copied whitespace, language selection and errors. Separate tests cover [contextual names](../tests/test_reserved_words.tiri) and [document focus](../tests/test_accessor.tiri).

The QT3 window suite passes 97 of 98 cases. Both window cases in the try/catch suites pass. The remaining `WindowingUseCase19` assertion strips indentation from the expected XML.

The review fixes cover equivalent expanded variable names, document identity and copying, and a 600-item sliding window with no matching end. The latter finishes within the sandbox evaluation budget.

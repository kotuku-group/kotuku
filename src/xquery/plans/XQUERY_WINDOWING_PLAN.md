# XQuery 3.0 window clauses

Ordinary `for` bindings already support [`allowing empty`](https://www.w3.org/TR/xquery-30/#id-for-clause). The [FLWOR tests](../tests/test_flwor.tiri) cover position zero and type checks for empty inputs. Tumbling and sliding windows remain [outstanding](XQUERY_30_REQUIREMENTS.md#flwor-windowing-and-allowing-empty).

## Objectives
1. Extend the XQuery parser and evaluator to support tumbling and sliding windows in FLWOR expressions.
2. Support `start`, `end` and `only end` with optional current item, position, previous and next variables.
3. Provide robust error handling, variable scoping, and sequence materialisation so windowing interacts correctly with existing `for`/`let` clauses, grouping, and order by clauses.

## References and Constraints
- [XQuery 3.0 window clauses](https://www.w3.org/TR/xquery-30/#id-windows), productions 50–55.
- Current implementation touch points (from previous investigations):
  - Tokeniser: `src/xquery/parse/xquery_tokeniser.cpp`
  - Parser: `src/xquery/parse/xquery_parser.cpp`
  - AST definitions: `src/xquery/xquery.h`
  - Evaluator: `src/xquery/eval/eval_flwor.cpp`
  - Tests: `src/xquery/tests/test_flwor.tiri` (and related files)
- Follow repository guidelines in `AGENTS.md` (British English, tab width, no `static_cast`, etc.).

## Step-by-step Implementation Plan

### Phase 1 – Lexical support
1. **Introduce windowing keywords**
   - Recognise `window`, `tumbling`, `sliding`, `start`, `end`, `when`, `previous`, `next` and `only` in context. Follow the contextual keyword handling in `parse_binding()`.
   - Ensure legacy behaviour (these words treated as QNames) remains available when they appear in positions other than the FLWOR grammar, using context-sensitive token types or fallback to identifier tokens if the parser does not expect the keyword.
   - Test the keywords as element names, path steps and variables.

### Phase 2 – AST and parser modelling
2. **Define data structures**
   - Extend `enum XQueryNodeType` with entries for `FLWOR_TUMBLING_WINDOW` and `FLWOR_SLIDING_WINDOW` (or a single `FLWOR_WINDOW` node carrying a mode flag).
   - Create a `struct XQueryWindowClause` in `xquery.h` containing:
     - Window type (`Tumbling`/`Sliding`).
     - Window variable name and optional sequence type.
     - Required start and optional end conditions with their bindings. Store `only` on the end condition.
     - Child expressions for the input sequence and conditions.

3. **Parse window clauses**
   - Extend the initial clause lookahead and `parse_flwor_expr()` to recognise `for tumbling window` and `for sliding window`, including after intermediate clauses.
   - Parse the window variable, optional type and `in ExprSingle`. Require `start` for both kinds and `end` for sliding windows.
     - Each condition can bind a current item, position, previous item and next item in that order before `when ExprSingle`.
     - Only the end condition accepts a leading `only`.
   - Record source locations for diagnostic messages.
   - Maintain compatibility with the existing `for` clause AST so downstream evaluator logic can iterate over a single representation for FLWOR clauses.

4. **Update variable scoping**
   - Ensure the parser registers all declared windowing variables (main, positional, start/end, previous, next) in the FLWOR variable environment so later clauses and return expression can resolve them.
   - Start bindings are visible in both conditions. End bindings enter scope in the end condition. All bindings are visible downstream.

### Phase 3 – Evaluator groundwork
5. **Extend the tuple evaluator**
   - Add a window clause handler to `evaluate_flwor_pipeline()` in `eval_flwor.cpp`.
   - Evaluate the input sequence for each incoming tuple and reset all window state between tuples.
   - Track start and end indices, buffered items and boundary variable bindings.

6. **Implement tumbling windows**
   - Evaluate the input sequence eagerly enough to determine window boundaries, but avoid materialising the entire sequence unless necessary.
   - For each window:
     - Bind the main window variable to a sequence representing the items in the window.
     - Bind requested positions to the one-based indices of the boundary items in the input sequence.
     - Find the first item that satisfies the start condition. After an explicit end, resume the search at the following item.
     - Evaluate the `end when` expression. If `end` is omitted, treat the window as running until the next `start` satisfies or the input is exhausted.
     - Emit no windows if the input is empty or no start condition succeeds.

7. **Implement sliding windows**
   - Allow overlapping windows where the window starts at each item that satisfies the `start when` expression while previous windows may still be active until their `end when` condition is met.
   - Maintain a deque of active windows with metadata (start index, bound variables, state) and update them as each input item is processed.
   - Close windows when their `end when` expression succeeds; emit them in order, binding the window variable accordingly.
   - With `only end`, discard unfinished windows at the end of input. Otherwise close them at the last item.

8. **Variable binding semantics**
   - Within `start when` and `end when` expressions, bind the `start/end` variables to the item being examined, the `previous` variable to the preceding item, and the `next` variable to the following item if available (empty sequence otherwise).
   - Ensure these bindings are updated per iteration without leaking into other windows.
   - Keep start bindings stable while looking for the end of each window.

9. **Check the window type**
   - Check each completed window against the declared sequence type before evaluating downstream clauses.
   - Report `XPTY0004` for a mismatch, including in `try-catch-variable-binding-outside-5`.

10. **Integrate with downstream clauses**
    - Feed output tuples to the next clause in window start order.
    - Reuse existing tuple/variable frame infrastructure so `window` behaves like `for`/`let` in evaluation order.

### Phase 4 – Error handling and diagnostics
11. **Static errors**
    - Report `XPST0003` for malformed window syntax, including a misplaced `allowing empty`.
    - Report `XQST0103` for duplicate names within one window clause.

12. **Dynamic errors**
    - Evaluate the effective boolean value of each condition and propagate errors.

### Phase 5 – Testing
13. **Unit tests**
    - Extend `src/xquery/tests/test_flwor.tiri` (or create `test_windowing.tiri`) with coverage for:
      - Tumbling windows with explicit and implicit ends and empty input.
      - Sliding windows with overlapping boundaries.
      - Incomplete windows with and without `only end`, including `previous` and `next` at sequence boundaries.
      - Duplicate names, invalid `allowing empty` placement and type errors.
    - Include sequences of nodes and atomics to ensure both are supported.

14. **Interop tests**
    - Run `prod_windowclause` and `try-catch-variable-binding-outside-5` from the generated QT3 suites.
    - Add regression tests ensuring legacy FLWOR expressions still evaluate identically (no performance regressions).

### Phase 6 – Documentation and follow-up
15. **Update planning documents**
    - Amend `XQUERY_30_REQUIREMENTS.md` to mark the windowing gap as targeted once this implementation begins.
    - Cross-reference this plan from future higher-level XQuery roadmap documents.

17. **Future considerations**
    - Evaluate whether higher-order windowing (interaction with `group by`, `count`, or streaming) requires additional optimisations.
    - Consider how maps/arrays and lookup operator support integrate with windowing variables once both feature sets land.

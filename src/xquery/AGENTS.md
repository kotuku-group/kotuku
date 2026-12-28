# XQuery Module - AI Agent Guide

## Overview

The XQuery module compiles XPath and XQuery statements and evaluates them with or without an XML document.
The standard regression tests and the separate W3C QT3 suite cover different parts of the language.

- XPath location paths, axes and predicates
- XQuery language support with FLWOR expressions
- Comprehensive function library (100+ functions)
- Expression compilation and optimisation
- Schema-aware type system integration
- Schema-aware XML Schema type constructors (`xs:double`, `xs:date`, `xs:duration`, `xs:QName`, etc.)
- Type expressions (cast, castable, treat-as, instance-of, typeswitch)
- XQuery module system with import/composition support
- Namespace-aware query processing
- Variable binding and parameterised queries
- Node constructor expressions (direct and computed)

## Module Architecture

### Core Files Structure

```
src/xquery/
├── xquery.tdl                 # Interface definition (XQuery class, method registration)
├── constants.tdl              # XQuery-specific enumerations and flags (XQueryNodeType, XQF, XIF)
├── xquery.cpp                 # Module initialisation and core functions
├── xquery.h                   # Module header with AST, parser, and prolog structures
├── xquery_def.cpp             # Generated module definitions
├── xquery_class.cpp           # XQuery class implementation
├── xquery_class_def.cpp       # Auto-generated XQuery class definitions
├── unit_tests.cpp             # C++ unit tests for internal components
├── CMakeLists.txt             # Build and Flute test registration
├── AGENTS.md                  # AI agent guide for this module
├── W3C Error Codes.md         # W3C XPath/XQuery error code documentation
├── api/                       # Axis traversal, function interface and prolog
│   ├── xquery_axis.cpp            # XQuery axis evaluation (13 standard axes)
│   ├── xquery_errors.h            # Error code definitions
│   ├── xquery_functions.cpp/h     # Function declarations and shared value helpers
│   └── xquery_prolog.cpp          # XQuery prolog management and module loading
├── parse/                         # Expression parsing and tokenisation
│   ├── xquery_parser.cpp          # XPath/XQuery expression parser
│   └── xquery_tokeniser.cpp       # Lexical analysis and tokenisation
├── eval/                          # Expression evaluation engine
│   ├── AGENTS.md                  # Evaluator architecture guide for developers
│   ├── eval.cpp                   # Main evaluation entry points
│   ├── eval_common.cpp            # Common evaluation utilities
│   ├── eval_context.cpp           # Context stack, path steps, predicates and callbacks
│   ├── eval_detail.h              # Internal evaluation details
│   ├── eval_expression.cpp        # Expression dispatch, handlers and conversions
│   ├── eval_flwor.cpp             # FLWOR expression support
│   ├── eval_navigation.cpp        # Node navigation
│   ├── eval_predicates.cpp        # Value and atomic comparisons
│   ├── eval_values.cpp            # Value operations
│   ├── date_time_utils.cpp/h      # Shared date/time canonicalisation helpers
│   └── checked_arith.h            # Arithmetic overflow checking utilities
├── functions/                     # Function implementations by category
│   ├── function_library.cpp       # Registration, argument checking and dispatch
│   ├── func_common.h              # Shared function helpers and SequenceBuilder
│   ├── func_map_array_common.h    # Map and array utilities
│   ├── func_arrays.cpp            # Array functions
│   ├── func_maps.cpp              # Map functions
│   ├── func_math.cpp              # Math namespace functions
│   ├── accessor_support.cpp/h     # Accessor function utilities
│   ├── func_accessors.cpp         # Accessor functions (base-uri, data, etc.)
│   ├── func_booleans.cpp          # Boolean functions (not, true, false, etc.)
│   ├── func_datetimes.cpp         # Date/time functions (current-date, etc.)
│   ├── func_diagnostics.cpp       # Diagnostic functions (error, trace)
│   ├── func_documents.cpp         # Document functions (doc, collection, etc.)
│   ├── func_nodeset.cpp           # Node-set functions (name, local-name, etc.)
│   ├── func_numbers.cpp           # Numeric functions (sum, round, etc.)
│   ├── func_qnames.cpp            # QName functions
│   ├── func_regex.cpp             # XPath regular expressions and Unicode character classes
│   ├── func_sequences.cpp         # Sequence functions (distinct-values, etc.)
│   └── func_strings.cpp           # String functions (concat, substring, etc.)
└── tests/                         # Test infrastructure
    ├── test_*.tiri                # Standard Flute tests
    ├── QT3_1_0/                   # W3C test data used by the QT3 harness
    ├── qt/test_*.tiri             # Generated W3C QT3 groups, including test_math_*.tiri
    └── modules/                   # Library modules and error fixtures
```

### Module Architecture Notes

Parser and AST structures live in `xquery.h`. Register each function implementation file in the
`xquery_lib` source list in `CMakeLists.txt`. Keep file-local helpers with their callers and declare
shared helpers in `functions/func_common.h`. CMake batches the sources for unity builds. An explicit
`-DCMAKE_UNITY_BUILD=OFF` compiles them independently. The optional precompiled header is controlled by
`KOTUKU_SMALL_TARGET_PCH`.

### Dependencies

- **base64** and **unicode** libraries for binary and text conversion
- **xml** module - For XML document structures and schema integration
- **regex** module (dynamically loaded) - For pattern matching in XQuery functions

## XQuery Class

Include `<kotuku/modules/xquery.h>` for the public class. Set `Statement` before initialisation to compile
immediately. Changing the statement invalidates the previous compilation and results.

- `Activate()` evaluates without an XML document.
- `Evaluate(XML, Index, Flags)` supplies an optional document and initial tag. Read `Result`, `ResultType`
  or `ResultString` after a successful call. The query owns the result.
- `Search(XML, Callback, Index, Flags)` invokes a callback for matches or stops at the first match when
  the callback is absent. `ERR::Search` means no matches.
- `RegisterFunction(FunctionName, Callback)` registers a native C++ callback.
- `RegisterDocument(XML)` makes externally bound XML nodes available to axis navigation.
- `InspectFunctions(Name, ResultFlags, Result)` returns XML metadata for matching declared functions.

Use index zero for the normal document context. `XEF::LIMIT_SCOPE` restricts navigation to an indexed subtree.
`XEF::SANDBOX` limits resource access, module imports and evaluation work.

## Core Structures and Types

### XPathValue Structure

`XPathValue` in `<kotuku/modules/xml.h>` holds the public result. `XPathVal` in `src/xml/xpath_value.h`
adds schema annotations and conversions. Use `for_sequence_length()` for XPath cardinality. A node set can
carry nodes, attributes, strings, an override or composite items. Scalars, maps and arrays each count as one
item even when their content is empty.

### XQueryNodeType Enumeration

Describes the type of nodes in the XQuery Abstract Syntax Tree.

**Include:** `<kotuku/modules/xquery.h>`

Key node types include:
- `LOCATION_PATH`, `STEP`, `NODE_TEST`, `PREDICATE`, `ROOT`
- `BINARY_OP`, `UNARY_OP`, `CONDITIONAL`
- `FLWOR_EXPRESSION`, `WHERE_CLAUSE`, `ORDER_CLAUSE`, `GROUP_CLAUSE`, `COUNT_CLAUSE`
- `FUNCTION_CALL`, `LITERAL`, `VARIABLE_REFERENCE`
- `QUANTIFIED_EXPRESSION` - For `some`/`every` expressions
- Constructor types: `DIRECT_ELEMENT_CONSTRUCTOR`, `COMPUTED_ELEMENT_CONSTRUCTOR`, etc.
- Type expressions: `INSTANCE_OF_EXPRESSION`, `TREAT_AS_EXPRESSION`, `CASTABLE_EXPRESSION`, `TYPESWITCH_EXPRESSION`

### XQF Flags (XQuery Feature Flags)

Flags indicating the features of a compiled XQuery expression.

**Include:** `<kotuku/modules/xquery.h>`

- `XQF::XPATH` - The expression is an XPath location string
- `XQF::HAS_PROLOG` - The XQuery declares a prolog
- `XQF::LIBRARY_MODULE` - Prolog declares a module namespace (library module)
- `XQF::MODULE_IMPORTS` - One or more module imports are declared
- `XQF::DEFAULT_FUNCTION_NS` - Default function namespace declared
- `XQF::DEFAULT_ELEMENT_NS` - Default element namespace declared
- `XQF::BASE_URI_DECLARED` - Static base URI declared
- `XQF::DEFAULT_COLLATION_DECLARED` - Default collation declared
- `XQF::BOUNDARY_PRESERVE` - Boundary-space preserve mode
- `XQF::CONSTRUCTION_PRESERVE` - Construction preserve mode
- `XQF::ORDERING_UNORDERED` - Ordering mode is unordered
- `XQF::HAS_WILDCARD_TESTS` - Wildcard name tests present

### XIF Flags (Inspect Functions Result Flags)

Result flags for the `InspectFunctions()` method controlling which metadata is returned.

**Include:** `<kotuku/modules/xquery.h>`

- `XIF::AST` - Include the compiled function body in the inspection result
- `XIF::NAME` - Include function name in the inspection result
- `XIF::PARAMETERS` - Include function parameters in the inspection result
- `XIF::RETURN_TYPE` - Include function return type in the inspection result
- `XIF::USER_DEFINED` - Include user-defined status in the inspection result
- `XIF::SIGNATURE` - Include function signature in the inspection result
- `XIF::ALL` - Include all available information (default if no flags specified)

## XPath 2.0 Language Support

### Path Expressions

The path parser recognises the following forms.

**Axes (all 13 standard axes):**
- `child::` - Child elements (default axis)
- `descendant::` - All descendants
- `descendant-or-self::` - Self and all descendants
- `parent::` - Parent element
- `ancestor::` - All ancestors
- `ancestor-or-self::` - Self and all ancestors
- `following::` - All following nodes
- `following-sibling::` - Following siblings only
- `preceding::` - All preceding nodes
- `preceding-sibling::` - Preceding siblings only
- `self::` - Current node
- `attribute::` - Attributes (short form: `@`)
- `namespace::` - Namespace nodes

**Node Tests:**
- Element names: `/root/element`
- Wildcards: `/root/*`
- Attribute selectors: `@attr`, `@*`
- Node type tests: `node()`, `text()`, `comment()`

**Path Types:**
- Absolute paths: `/root/element`
- Relative paths: `element/subelement`
- Recursive descent: `//element`

### Predicates

Complex predicate expressions with full boolean logic:

**Position Predicates:**
- `[1]` - First element
- `[last()]` - Last element
- `[position() < 5]` - First 4 elements

**Comparison Predicates:**
- `[@price < 10]` - Numeric comparison
- `[@category='fiction']` - String equality
- `[@*='value']` - Any attribute matching (Kōtuku extension)

**Boolean Predicates:**
- `[not(@deprecated)]` - Negation
- `[@a and @b]` - Logical AND
- `[@a or @b]` - Logical OR

**Content Matching:**
- `[=pattern]` - Match on text content (Kōtuku extension)

## XQuery Language Support

### FLWOR Expressions

FLWOR clauses bind, filter, order and return items.

**For Clause:**
```xquery
for $book in //book return $book/title
```

**Let Clause:**
```xquery
let $total := sum(//book/@price) return $total
```

**Where Clause:**
```xquery
for $book in //book where $book/@price < 20 return $book/title
```

**Order By Clause:**
```xquery
for $book in //book order by $book/@price return $book
```

**Return Clause:**
```xquery
for $x in 1 to 10 return $x * $x
```

**Combined Example:**
```xquery
for $book in //book
let $discount := $book/@price * 0.1
where $book/@category = 'fiction'
order by $book/@price descending
return $book/title
```

### Additional XQuery Features

**Group By Clause:**
```xquery
for $book in //book
group by $category := $book/@category
return $category
```

**Count Clause:**
```xquery
for $book in //book
count $index
return concat($index, ': ', $book/title)
```

**Quantified Expressions:**
```xquery
some $book in //book satisfies $book/@price < 10
every $book in //book satisfies $book/@isbn
```

### Node Constructors

XQuery supports both direct and computed constructors for creating new XML nodes:

**Direct Element Constructor:**
```xquery
<result>{//book/title}</result>
```

**Computed Element Constructor:**
```xquery
element book { attribute isbn {'123'}, 'Title' }
```

**Attribute Constructor:**
```xquery
attribute price { $book/@price * 0.9 }
```

**Text, Comment, and PI Constructors:**
```xquery
text { 'Hello' }
comment { 'This is a comment' }
processing-instruction target { 'data' }
```

### Type Expressions

XQuery provides comprehensive type system support for runtime type checking and conversion:

**Cast Expression:**
```xquery
$value cast as xs:decimal
"123" cast as xs:integer
current-date() cast as xs:string
```

**Castable Expression:**
```xquery
$value castable as xs:decimal  (: returns true/false :)
"abc" castable as xs:integer   (: returns false :)
```

**Treat As Expression:**
```xquery
$value treat as xs:string  (: raises error if not a string :)
```

**Instance Of Expression:**
```xquery
$value instance of xs:decimal
$sequence instance of element()*
```

**Typeswitch Expression:**
```xquery
typeswitch($value)
   case xs:integer return $value * 2
   case xs:string return upper-case($value)
   default return $value
```

**To Range Operator:**
```xquery
1 to 10                    (: sequence 1, 2, 3, ..., 10 :)
for $i in 1 to 5 return $i (: iterate over range :)
```

### XQuery Module System

XQuery supports modular programming through library module imports:

**Module Declaration:**
```xquery
module namespace math = "http://example.com/math";
declare function math:add($a, $b) { $a + $b };
```

**Module Import:**
```xquery
import module namespace math = "http://example.com/math" at "math_utils.xq";
math:add(1, 2)
```

**Multiple Function Imports:**
```xquery
import module namespace str = "http://example.com/strings" at "string_utils.xq";
import module namespace math = "http://example.com/math" at "math_utils.xq";
str:uppercase(math:add(1, 2))
```

**Module Composition:**
```xquery
(: composite.xq can import and re-export multiple modules :)
import module namespace comp = "http://example.com/composite" at "composite.xq";
```

## Function Library

The XQuery module provides an extensive function library organised by category.

### Node Functions

See `functions/func_nodeset.cpp`, `functions/func_documents.cpp` and `functions/func_accessors.cpp`.

- `position()` - Current node position in context
- `last()` - Size of context node set
- `count(node-set)` - Count nodes in set
- `id(string)` - Find element by ID attribute
- `idref(string)` - Find elements by IDREF
- `name([node])` - Qualified name of node
- `local-name([node])` - Local part of node name
- `namespace-uri([node])` - Namespace URI of node
- `root([node])` - Root node of document
- `node-name([node])` - QName of node
- `base-uri([node])` - Base URI of node

### String Functions

**Include:** `functions/func_strings.cpp`

- `string(value)` - Convert to string
- `concat(string, ...)` - Concatenate strings
- `substring(string, start, [length])` - Extract substring
- `substring-before(string, delimiter)` - Text before delimiter
- `substring-after(string, delimiter)` - Text after delimiter
- `string-length([string])` - Length of string
- `normalize-space([string])` - Normalise whitespace
- `normalize-unicode(string, [form])` - Unicode normalisation
- `translate(string, from, to)` - Character translation
- `upper-case(string)` - Convert to uppercase
- `lower-case(string)` - Convert to lowercase
- `contains(string, substring)` - Substring test
- `starts-with(string, prefix)` - Prefix test
- `ends-with(string, suffix)` - Suffix test
- `string-join(sequence, separator)` - Join strings
- `encode-for-uri(string)` - URL encoding
- `iri-to-uri(string)` - IRI to URI conversion
- `escape-html-uri(string)` - HTML URI escaping

### Numeric Functions

**Include:** `functions/func_numbers.cpp`

- `number([value])` - Convert to number
- `sum(node-set)` - Sum numeric values
- `floor(number)` - Round down
- `ceiling(number)` - Round up
- `round(number)` - Round to nearest
- `round-half-to-even(number)` - Banker's rounding
- `abs(number)` - Absolute value
- `min(sequence)` - Minimum value
- `max(sequence)` - Maximum value
- `avg(sequence)` - Average value

### Boolean Functions

**Include:** `functions/func_booleans.cpp`

- `boolean(value)` - Convert to boolean
- `not(boolean)` - Logical negation
- `true()` - Boolean true
- `false()` - Boolean false
- `lang(string)` - Language test

### Sequence Functions

**Include:** `functions/func_sequences.cpp`

- `distinct-values(sequence)` - Remove duplicates
- `index-of(sequence, value)` - Find value positions
- `insert-before(sequence, position, values)` - Insert items
- `remove(sequence, position)` - Remove item
- `reverse(sequence)` - Reverse order
- `subsequence(sequence, start, [length])` - Extract subsequence
- `unordered(sequence)` - Remove ordering
- `exists(sequence)` - Test non-empty
- `empty(sequence)` - Test empty
- `deep-equal(sequence1, sequence2)` - Deep comparison
- `zero-or-one(sequence)` - Cardinality check
- `one-or-more(sequence)` - Cardinality check
- `exactly-one(sequence)` - Cardinality check

### Regular Expression Functions

**Include:** `functions/func_regex.cpp`

- `matches(string, pattern, [flags])` - Pattern matching
- `replace(string, pattern, replacement, [flags])` - Pattern replacement
- `tokenize(string, pattern, [flags])` - Split by pattern
- `analyze-string(string, pattern, [flags])` - Detailed analysis

### Date and Time Functions

**Include:** `functions/func_datetimes.cpp`

**Current Date/Time:**
- `current-date()` - Current date
- `current-time()` - Current time
- `current-dateTime()` - Current date and time
- `implicit-timezone()` - System timezone

**Date/Time Components:**
- `year-from-dateTime(dateTime)` - Extract year
- `month-from-dateTime(dateTime)` - Extract month
- `day-from-dateTime(dateTime)` - Extract day
- `hours-from-dateTime(dateTime)` - Extract hours
- `minutes-from-dateTime(dateTime)` - Extract minutes
- `seconds-from-dateTime(dateTime)` - Extract seconds
- `timezone-from-dateTime(dateTime)` - Extract timezone

**Similar extractors for date and time types**

**Timezone Adjustments:**
- `adjust-dateTime-to-timezone(dateTime, [timezone])` - Adjust timezone
- `adjust-date-to-timezone(date, [timezone])` - Adjust date timezone
- `adjust-time-to-timezone(time, [timezone])` - Adjust time timezone

**Duration Functions:**
- `years-from-duration(duration)` - Extract years
- `months-from-duration(duration)` - Extract months
- `days-from-duration(duration)` - Extract days
- `hours-from-duration(duration)` - Extract hours
- `minutes-from-duration(duration)` - Extract minutes
- `seconds-from-duration(duration)` - Extract seconds

### QName Functions

**Include:** `functions/func_qnames.cpp`

- `QName(namespace, local-name)` - Create QName
- `resolve-QName(string, element)` - Resolve QName from string
- `prefix-from-QName(qname)` - Extract prefix
- `local-name-from-QName(qname)` - Extract local name
- `namespace-uri-from-QName(qname)` - Extract namespace URI
- `namespace-uri-for-prefix(prefix, element)` - Resolve prefix to URI
- `in-scope-prefixes(element)` - Get all prefixes in scope

### Document Functions

**Include:** `functions/func_documents.cpp`

- `doc(uri)` - Load external XML document
- `doc-available(uri)` - Test document availability
- `collection([uri])` - Access document collection
- `uri-collection([uri])` - Get URIs in collection
- `document-uri([node])` - Get document URI
- `unparsed-text(uri, [encoding])` - Read text file
- `unparsed-text-available(uri, [encoding])` - Test text availability
- `unparsed-text-lines(uri, [encoding])` - Read text as line sequence

### Accessor Functions

**Include:** `functions/func_accessors.cpp`

- `data([sequence])` - Extract typed values
- `nilled([node])` - Test for nilled element
- `static-base-uri()` - Get static base URI
- `default-collation()` - Get default collation

### Utility Functions

**Include:** `functions/func_diagnostics.cpp`

- `error([code], [description], [object])` - Raise error
- `trace(value, label)` - Trace value with label

## Variable Binding

Use the XQuery object's SetKey action for string bindings.

```tiri
local query <close> = obj.new('xquery', { statement='$category' })
check query.acSetKey('category', 'fiction')
check query.acActivate()
print(query.resultString)
```

**FLWOR Variables:**
Variables defined in `for` and `let` clauses are automatically bound:
```xquery
for $book in //book
let $discount := $book/@price * 0.1
return $discount
```

## Schema-Aware Type System

When an XML document has a loaded schema, the XQuery module can leverage schema type information for type-aware operations.

**Schema Integration:**
- Type-aware comparisons
- Type casting and validation
- Schema type information in predicates
- Enhanced type checking in functions

```xquery
//book[@price cast as xs:decimal > 10.0]
```

### Schema Type Constructors

Type constructors (`xs:double("INF")`, `xs:date(fn:current-dateTime())`, etc.) are handled directly in the evaluator via
`evaluate_type_constructor()` so operands are atomised, validated, and canonicalised according to the W3C XQuery 3.0 rules.
Constructor EQNames are resolved through the namespace-aware schema registry (including user-defined simple types) and return
precise static errors:

- `XPST0081` when the constructor prefix is unbound
- `XPST0051` when the referenced type is unknown
- `FORG0001`/`FODT0001`/`FONS0004` when the lexical form is invalid for the requested type

`eval_values.cpp` resolves constructor names. `eval_expression.cpp` shares conversion logic between
constructors, cast and castable expressions. Regression coverage lives in `src/xquery/tests/test_type_constructors.tiri`.

## Namespace Support

Declare prefixes in the query prolog or share a compiled prolog using the `Prolog` field.

```xquery
declare namespace bk = "http://example.com/books";
//bk:book/bk:title
```

## Performance Considerations

- Reuse a compiled XQuery object when the statement stays the same. Set new variable values before each run.
- The parser caches operator kinds. The evaluator dispatches expressions through a single switch.
- Axis traversal uses arena-backed scratch space. Preserve axis order until positional predicates have run.
- Keep the XML document alive while using node pointers. The XQuery object retains constructed nodes until
  its results are cleared or replaced.

## Testing Framework

The standard module tests carry both `xquery` and `suite_xml`. Generated tests under `tests/qt/` carry
`xquery` and `qt3`. Run from the repository root after building and installing.

```bash
ctest --preset agents -L '^xquery$' -N
ctest --preset agents -L xquery
ctest --preset agents -L suite_xml
ctest --preset agents-qt3
```

The exact label lists the module tests. The broader match includes integration tests with XQuery in their
name label. The standard preset excludes QT3. To run just the generated maths tests, use
`ctest --preset agents-qt3 -R '^xquery_qt_math_'`.

Run an individual Flute file with the installed runtime.

```bash
build/agents-install/origo tools/flute.tiri file=src/xquery/tests/test_core.tiri --log-warning
```

### C++ Unit Testing for Internal Components

With `UNIT_TESTS=ON`, `tests/test_unit_tests.tiri` calls `mod.test('xquery')`. The module's `MODTest`
hook invokes `run_unit_tests()` in `unit_tests.cpp`. Add internal tests there and register them in the
default branch of the runner. Use `ctest --preset agents -R '^xquery_unit_tests$'` to run them.
Use Flute tests for public query behaviour, errors and integration with XML documents.

## Common Usage Patterns

### Compiled query

```tiri
local xml <close> = obj.new('xml', { statement='<books><book price="15">One</book></books>' })
local query <close> = obj.new('xquery', { statement='/books/book[@price < 20]' })
check query.mtEvaluate(xml, 0, 0)
print(query.resultString)
check query.mtSearch(xml, function(XML, TagID, Attrib)
   print(TagID)
end, 0, 0)
```

### Custom Function Registration

The callback signature is `xq::XQueryFunction`. Pass the native callback with `C_FUNCTION` to
`registerFunction()`. See `registered_function_test_callback()` in `unit_tests.cpp` for an example.
Script callbacks are supported for Search. RegisterFunction and ResolveVariable require native callbacks.

## Error Handling

### Common Error Conditions

- `ERR::Syntax` - XQuery expression syntax error
- `ERR::Search` - Search matched no nodes
- `ERR::NoData` - XML document is empty
- `ERR::NullArgs` - Required parameter is NULL
- `ERR::NoSupport` - Unsupported XQuery feature
- `ERR::AllocMemory` - Memory allocation failure

### Best Practices

- Always check return codes from XQuery functions
- Use the XQuery object's `ErrorMsg` field for detailed error diagnostics after compilation failures
- Enable appropriate logging levels (`--log-warning` or `--log-api`)
- Validate XQuery expressions during development
- Handle `ERR::Search` appropriately (it indicates no matches, not a failure)

## Development Guidelines

### Build Integration

**Module Target:**
```bash
cmake --build --preset agents --target xml xquery
cmake --install build/agents
```

**Dependency Note:**
XQuery shares the XML unescape and schema objects.  CMake builds these and orders generated headers automatically.
Install both XML and XQuery for runtime tests.

## Integration Points

### With XML Module

The XQuery module has a tight integration with the XML module:
- Operates on `XTag` structures from XML documents
- Uses XML namespace resolution
- Leverages XML schema type system
- Accesses XML document metadata

### With Other Modules

- **Core Module**: Uses Core's object system and memory management
- **Unicode Module**: For text encoding and string operations
- **Regex Module**: Dynamically loaded for pattern matching functions

### Evaluator Architecture

For developers modifying or extending the XQuery evaluator, see `src/xquery/eval/AGENTS.md` for detailed documentation on:
- Expression evaluation dispatch mechanism
- Handler method conventions
- Performance considerations for hot paths
- Testing procedures for evaluator changes

## Related Documentation

- **XML Module**: See `src/xml/AGENTS.md` for XML document handling
- **XQuery Specification**: W3C XQuery 1.0 Recommendation
- **API Reference**: See `docs/xml/modules/xquery.xml` and `docs/xml/modules/classes/xquery.xml`.

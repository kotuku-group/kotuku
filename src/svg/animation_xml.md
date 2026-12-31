# `animation.xml` Specification

This document specifies `src/svg/animation.xml`, the declarative description of every SVG and XVG attribute that the
SVG module can animate.  It is the reference for anyone adding an animatable element, attribute, enum or hook.

This document and `gen_animation.tiri` are the authoritative references for the format.

## 1. Overview

| File | Role |
|---|---|
| `animation.xml` | Hand-maintained source of truth (this specification). |
| `gen_animation.tiri` | Generator.  Parses `animation.xml`, validates it against the class and module documentation, and emits C++ tables. |
| `anim_generated.h` | Generated descriptor types, enums and hook prototypes.  Included by `anim.h`. |
| `anim_generated.cpp` | Generated `constexpr` tables and lookup functions.  Included by `class_svg.cpp`. |
| `anim.h`, `anim_timeline.h` | Animation classes, and the timing model for begin, end and repeat instances. |
| `anim_parsing.cpp` | Parses the attributes of animation elements, including timing lists, `keyTimes` and `keySplines`. |
| `anim_timing.cpp` | Resolves timelines, evaluates each frame and restores base values. |
| `anim_input.cpp` | Pointer and access key input for event-based timing. |
| `anim_metrics.cpp` | Seeking, interpolation and sampling of numbers, colours and paths, and motion distances. |
| `anim_value.cpp` | Number list parsing and sampling, animated font properties, and the entry point that applies a sampled value. |
| `anim_transform.cpp` | `<animateTransform>` evaluation. |
| `anim_motion.cpp` | `<animateMotion>` evaluation, including path tangents and rotation. |
| `anim_style.cpp` | CSS cascade for animated classes and live styles. |
| `anim_dispatch.cpp` | Attribute lookup, the generic field appliers and readers, length resolution, and hooks for vectors and text. |
| `anim_resources.cpp` | Pair, filter input and sub-element access, and hooks for filters, paint servers and other definitions. |
| `tests/test_anim_generator.tiri` | Flute tests for the generator. |
| `tests/test_animation.tiri` | Flute tests for animation behaviour. |

The generator reads three inputs:

1. `src/svg/animation.xml`.
2. The generated class documentation in `docs/xml/modules/classes/*.xml`.  This supplies field names, access rights,
   types, lookup types and each class's `<idstring>` (its `CLASSID`).
3. The module documentation in `docs/xml/modules/{core,vector,filter}.xml`.  This supplies `<constants>` and
   `<structs>`.

No `.tdl` parsing and no compiled binaries are involved, so adding a field to a class and regenerating the
documentation is enough for the generator to see it.

### 1.1 Build integration

The generated files are checked in.  Normal builds compile them as they are.  `build_headers` regenerates them
through the `svg_anim_gen` target, which runs after `core_defs`, `vector_defs` and `filter_defs`.  It reruns when
`animation.xml`, `gen_animation.tiri` or any of the input documentation changes.

```bash
# Regenerate everything, including the animation tables
cmake --build --preset agents-headers

# Validate only, with diagnostics and a coverage report (run from the repository root)
build/agents-install/origo src/svg/gen_animation.tiri --log-warning sdk=. check=true feedback=verbose \
   report=anim_report.md

# Regenerate the two files directly
build/agents-install/origo src/svg/gen_animation.tiri --log-warning sdk=.
```

| Option | Description |
|---|---|
| `src=` | Specification path.  Default: `src/svg/animation.xml` in the SDK. |
| `sdk=` | Repository root.  If omitted, parent folders are searched for `CMakeLists.txt`. |
| `output-header=`, `output-source=` | Output paths.  Default: `<metadata><output>`. |
| `check=true` | Validate without writing C++. |
| `report=` | Write a Markdown coverage summary grouped by element, specification and status. |
| `feedback=verbose` | Print diagnostics, including the fields that `<auto-fields>` skipped and why. |

Outputs are written only if their content changes.  The generator reports every validation error, then fails
without writing anything.

> Class documentation must be current.  If you add or change a field, rebuild and install the module, then run
> `build_headers` so that `docs/xml/modules/classes/*.xml` reflects it **before** you reference the field here.

## 2. Document structure

```xml
<?xml version="1.0" encoding="utf-8"?>
<svg-animation version="1">
  <namespaces> … </namespaces>   <!-- optional, informational -->
  <metadata>   … </metadata>     <!-- required -->
  <codecs>     … </codecs>       <!-- required in practice -->
  <enums>      … </enums>
  <groups>     … </groups>
  <elements>   … </elements>
</svg-animation>
```

The root must be `<svg-animation>`.  Sections are found by name and their order does not matter.  Within `<groups>`
and `<elements>`, unknown child tags of `<element>` and `<attr>` raise an error.  Every enumerated attribute value
listed below is validated; an unlisted value is an error that reports the line number.

Booleans accept only `true` or `false`.  Lists are comma-separated and whitespace around items is ignored.

## 3. `<namespaces>`

```xml
<namespaces>
  <ns prefix="svg"   uri="http://www.w3.org/2000/svg" default="true"/>
  <ns prefix="xlink" uri="http://www.w3.org/1999/xlink"/>
  <ns prefix="xvg"   uri="http://www.kotuku.dev/xmlns/svg">
    <alias uri="http://www.kotuku.dev/namespaces/kotuku"/>
  </ns>
</namespaces>
```

The generator parses this section but **does not emit it**.  It documents the namespaces that the runtime accepts.
The runtime's namespace handling is hard-coded (see §9.2).

## 4. `<metadata>` (required)

| Child | Required | Description |
|---|---|---|
| `<class-docs path="…"/>` | Yes | Repository-relative folder of class documentation.  Each class is loaded on demand from `<path>/<lowercase class name>.xml`. |
| `<module-doc path="…"/>` | No, repeatable | Repository-relative module documentation.  Its `<types><constants lookup>` and `<structs>` are indexed.  The first definition of a name wins. |
| `<output header="…" source="…"/>` | No | Default output paths, relative to the repository root. |

Class documents also contribute their own `<types>` and `<structs>` when they load.  `core.xml` must be listed
because shared constants (for example `CMP`) are defined there.

## 5. `<codecs>`

A codec names a value type and how the runtime parses, interpolates and writes it.  The C++ enum `AnimCodec` is
generated from the codec names in document order.  **A new codec name is not usable until the runtime implements
it** (§8).

| Attribute | Description |
|---|---|
| `name` | Required, unique.  Becomes `AnimCodec::<NAME>` (hyphens become underscores). |
| `field-types` | Class documentation `<type>` values for which this codec is inferred, e.g. `DOUBLE,FLOAT` or `DOUBLE []`.  A field type may be claimed by only one codec. |
| `cpp-type`, `arity`, `interpolate`, `additive`, `paced` | Descriptive only.  They are parsed but not emitted, and the runtime encodes this behaviour per codec. |

### 5.1 Codec catalogue

"Generic" means the runtime can write the codec without a hook.  "Field types" lists the types a generic write
accepts; the validator rejects any other type unless the attribute has a `hook`.

| Codec | Generic | Field types (no hook) | Typical use |
|---|---|---|---|
| `number` | Yes | `DOUBLE`, `FLOAT` | `opacity`, `k1`–`k4`, `surfaceScale` |
| `angle` | Yes | `DOUBLE`, `FLOAT` | Angles |
| `integer` | Yes | `INT`, `INT64` | `numOctaves`, `vertices` |
| `int64` | Yes | `INT64`, `LARGE` | 64-bit seeds |
| `length` | Yes | `UNIT` | Geometry, resolved with `unit-context` |
| `number-list` | Yes | `DOUBLE []` | `values`, `kernelMatrix`, `tableValues`, `dx` |
| `colour` | Yes | `FRGB`, `struct FRGB` | `flood-color`, `lighting-color`, `stop-color` on a sub-element |
| `string` | Yes | `STRING` | `font-family`, `xvg:string` |
| `url-ref` | Yes | `STRING` | `url(#id)` or `none` |
| `bool` | Yes | `INT` | `preserveAlpha` |
| `enum`, `flags` | Yes | Any field with a `lookup` type | Keyword fields (§6) |
| `effect-ref` | Yes | Not checked | Earlier filter `result`, written as a `FilterEffect` reference |
| `filter-input` | Yes | Through `<input>` | `in`, `in2` |
| `number-opt-pair`, `number-pair`, `int-opt-pair`, `length-pair`, `length-opt-pair` | Yes | Through `<bind>` | `stdDeviation`, `origin`, `threshold` |
| `transform` | Yes | Not checked | Transform lists |
| `length-list`, `points`, `viewbox`, `path`, `paint`, `aspect-ratio`, `href`, `custom` | No: `hook` required | — | `points`, `viewBox`, `d`, `fill`, `preserveAspectRatio`, `href` |

## 6. `<enums>`

An enum table maps SVG keywords to the constants of a Kōtuku lookup type.

```xml
<enum name="VLJ" kotuku="VLJ" auto="none">
  <map svg="miter"      kotuku="MITER"/>
  <map svg="miter-clip" kotuku="MITER_SMART"/>
</enum>
<enum name="VLC" kotuku="VLC" auto="lower"/>
```

| `<enum>` attribute | Default | Description |
|---|---|---|
| `name` | Required | Unique table name, referenced by `<attr enum>`.  Several tables may share one `kotuku` type (e.g. `VCS` and `VCS_FILTER`). |
| `kotuku` | `name` | Constant group, matching `<constants lookup="…">` in the documentation. |
| `kind` | `enum` | `enum` or `flags`.  Flags tables accept space-separated keywords combined with OR. |
| `auto` | `none` | `none`, `lower`, `camel` or `kebab`.  Derives a keyword for every constant that has no `<map>`: `SMOOTH_STEP` becomes `smoothstep`, `smoothStep` or `smooth-step`. |
| `case-sensitive` | `false` | Keyword matching mode. |

| Child | Description |
|---|---|
| `<map svg="…" kotuku="…" aliases="…" ns="svg\|xvg\|any"/>` | Explicit keyword.  `aliases` add non-primary spellings.  `ns` (default `any`) restricts the entry to a namespace.  An explicit map for a constant suppresses its `auto` keyword. |
| `<exclude kotuku="…"/>` | Removes a constant from `auto` derivation. |

Entries are sorted by keyword.  When the runtime formats a value as text (to read a base value), it uses the first
*primary* entry for that constant in keyword order.  Add spellings through `aliases`, not a second `<map>`, so that
the canonical keyword stays predictable.

**Implicit tables.** If an `enum` or `flags` attribute has no `enum=` and its field has a lookup type, the generator
uses the first declared table with the same `kotuku`.  If no such table exists, it synthesises one named after the
lookup type, using `auto="lower"` for enums and `auto="camel"` for flags.  An explicit table is needed only when SVG
keywords differ from the constant names.

## 7. `<groups>` and `<elements>`

### 7.1 `<group>`

```xml
<group name="filter-in">
  <attr name="in" codec="filter-input" ns="any">
    <input type-field="SourceType" ref-field="Input" allow-none="true" allow-paint="true"/>
  </attr>
</group>
```

A group is a named, reusable list of `<attr>` declarations.  Group names must be unique.  A group is parsed again,
with element context, for each `<include group="…"/>`, so element defaults (namespace, evaluation order,
invalidation and spec) apply to its attributes per element.

### 7.2 `<element>`

| Attribute | Default | Description |
|---|---|---|
| `name` | Required | Local element name. |
| `ns` | `svg` | `svg` or `xvg`.  XVG elements are qualified as `xvg:<name>`. |
| `aliases` | — | Additional element names in the same namespace, e.g. `feBlur`, `pathTransition`. |
| `class` | Required unless audit-only | Kōtuku class rendered for the element.  For a sub-element, this is the **struct** that holds the member values (e.g. `GradientStop`). |
| `base-class` | — | Base class searched for fields that `class` does not declare (`Vector`, `FilterEffect`, `Gradient`). |
| `target-kind` | `vector` | `vector`, `object`, `subelement` or `virtual` (see below). |
| `parent-class` | — | Sub-elements only: owner class (e.g. `Gradient`, `RemapFX`, `LightingFX`). |
| `sub-storage` | `none` | Sub-elements only: `array-field`, `struct-field`, `indexed-api` or `key-api`. |
| `sub-field` | — | Sub-elements only: owner field or API name (`Stops`, `RedTransfer`, `Light`, `Key`). |
| `eval-order` | `normal` | Default for the element's attributes (§7.3). |
| `invalidate` | — | Default for the element's attributes. |
| `spec` | `svg1.1` | `svg1.1`, `svg2`, `fe1` or `xvg`.  Default for the element's attributes. |
| `status` | `supported` | `supported`, `partial`, `deferred` or `unsupported`. |
| `anim-children`, `explicit-href` | — | Parsed but not emitted.  Reserved; the runtime does not yet honour them. |

| `target-kind` | Meaning |
|---|---|
| `vector` | The target is the element's own `Vector`. |
| `object` | The target is a non-vector object: `VectorFilter`, a `FilterEffect`, a `Gradient`, `VectorPattern`, `VectorClip` or `VectorTransition`. |
| `subelement` | The target is part of an owner object, addressed by `sub-storage`, `sub-field` and an index or key.  Attributes use `member=` rather than `field=`. |
| `virtual` | The target is resolved by hooks (`<use>`, which renders as generated groups and viewports). |

| `sub-storage` | Access on `parent-class` |
|---|---|
| `array-field` | Element *i* of an array field (`Gradient.Stops`, `MergeFX.Layers`, `ScatterFX.Particles`). |
| `struct-field` | A struct-valued field (`RemapFX.RedTransfer`). |
| `indexed-api` | Indexed getter and setter methods (`LightingFX` lights). |
| `key-api` | Keyed parameter API (`FilterEffect` `GetKey`/`SetKey`, used by `xvg:param`). |

An element with `status="deferred"` or `"unsupported"` is recorded for the coverage report only.  Its children are
neither parsed nor validated, and no code is emitted, so `<element name="marker" status="unsupported"/>` needs no
`class`.

Child tags of `<element>` are `<include>`, `<auto-fields>` and `<attr>`.

### 7.3 `<attr>`

| Attribute | Default | Description |
|---|---|---|
| `name` | Required | Attribute or property name, without a prefix. |
| `ns` | Element's `ns` | `svg`, `xvg` or `any`.  `any` registers both an SVG key and an XVG key. |
| `aliases` | — | Additional names for the same attribute (`colour`, `xlink:href`, `flood-colour`). |
| `codec` | Inferred | See §7.6.  Required when the attribute has no `field` or the field type is not claimed by a codec. |
| `field` | — | Kōtuku field on `class` or `base-class`.  Must exist and be writable. |
| `member` | — | Sub-elements: struct member, optionally one level deep (`RGB.Alpha`). |
| `struct` | Element's `class` | Sub-elements: the struct that declares `member`. |
| `count-member` | — | Sub-elements: struct member holding the length of a `number-list` member (`Count` for `Values`). |
| `enum` | Inferred | Enum table for `enum` and `flags` codecs.  It must map the same lookup type as `field`.  Naming a table with any other codec is an error. |
| `unit-context` | `none` | Reference for `%` and `em` values: `none`, `viewport-x\|y\|diag`, `object-bbox-x\|y\|diag`, `primitive-x\|y\|diag`, `font-size`, `fraction` or `strand-width` (the resolved `StrandWidth` of a `FlowFX`). |
| `min`, `max` | Unbounded | Numeric bounds.  `min` must not exceed `max`. |
| `clamp` | `false` | Clamp interpolated values to `[min, max]`.  Without `clamp`, the outcome depends on the write path (§8.4). |
| `eval-order` | Element's | `class`, `viewport`, `color`, `paint`, `normal`, `definition` or `transform`. |
| `group-propagate` | `children` | When the attribute is animated on a container: `none` (the container only), `children` (copied to child vectors), `live-style` (applied to the container's live style) or `text-cascade` (applied through the text cascade). |
| `hook` | — | C++ apply hook.  Required for non-generic codecs. |
| `read-hook` | — | C++ base-value reader.  Without one, the generic reader is used. |
| `initial`, `inherited`, `domain`, `invalidate`, `max-count` | — | Recorded for future use (§9.1).  `domain` is `xml`, `css` or `presentation`; `invalidate` takes a list of `redraw`, `live-paint`, `style-cascade`, `gradient-stops`, `filter-plan`, `clip-viewport` and `pattern-tile`. |
| `spec` | Element's | Origin of the attribute, used in the report. |
| `status` | `supported` | `deferred` and `unsupported` attributes are reported but neither validated nor emitted. |

#### Child tags of `<attr>`

| Child | Description |
|---|---|
| `<bind slot="N" field="…" fallback-slot="M" unit-context="…"/>` | Maps component *N* of a pair codec to a field.  Slots must run from 0 without gaps, with at most four.  `fallback-slot` names a lower slot whose value is used when the component is omitted (`stdDeviation="4"` sets both `SX` and `SY`).  `unit-context` overrides the attribute's context for that slot. |
| `<input type-field="…" ref-field="…" allow-none="…" allow-paint="…"/>` | Filter input.  `type-field` receives the `VSF` source type and `ref-field` the referenced effect.  Both fields must be writable.  `allow-none` and `allow-paint` default to `false`. |
| `<constraint expr="…"/>` | Slot invariant.  The only supported expression is `slot[0] <= slot[1]` (escaped as `&lt;=`) on an attribute with exactly two slots.  It sets the descriptor's `ordered_slots` flag. |

### 7.4 `<include group="…"/>`

Expands a group in place.  An unknown group name is an error.

### 7.5 `<auto-fields/>`

`<auto-fields>` binds the writable fields of the element's `class` (not its `base-class`) automatically, in the
documentation's field order.

| Attribute | Default | Description |
|---|---|---|
| `naming` | `camel` | `camel` (`WarpSpacing` → `warpSpacing`, `CX` → `cx`, `XOffset` → `xOffset`), `lower` or `exact`. |
| `exclude` | `XMLDef,Next,Prev,Target,Input,Mix` | Fields to skip.  **Setting `exclude` replaces the default list**, so repeat its entries when you add to it. |
| `unit-context` | `none` | Applied to the fields that infer the `length` codec. |
| `colour-aliases` | `true` | Adds `Color` and `color` spellings for names containing `Colour` or `colour`. |
| `ns` | Element's `ns` | Namespace rule for the generated attributes. |

For each field, the codec is chosen in this order:

1. A field with a lookup type uses `enum`, or `flags` if the first table for that lookup type has `kind="flags"`.
2. A field whose type references the `FilterEffect` class uses `effect-ref`.
3. Otherwise the codec is the one whose `field-types` claims the field's type.

Read-only fields and fields of unclaimed types are skipped.  `feedback=verbose` lists each skipped field.

### 7.6 Merge order and defaults

Attributes are assembled per element as follows:

1. `<include>` and `<auto-fields>` are processed in document order.
2. All explicit `<attr>` children are then merged, wherever they appear in the element.
3. Merging is keyed on `name` and the `ns` value **as written**.  A later entry with the same key replaces the
   earlier one.  An unset `ns` and `ns="any"` are different keys, so an override must repeat the `ns` of the entry it
   replaces.  Otherwise both entries survive, and validation reports a duplicate attribute.

Each attribute then takes its unset defaults from the element (`ns`, `eval-order`, `spec`, and `invalidate` if
empty).  If the attribute has a `field` but no `codec`, the codec is inferred: a field with a lookup type uses `enum`,
and any other field uses its type's codec.  This is why `<attr name="dx" field="XOffset"/>` needs no codec.

### 7.7 Effect stacks and aliases

Each attribute has a stack key that determines which animations combine (additive and sandwich composition):

- the field hash, if `field` is set;
- otherwise the member hash, if `member` is set;
- otherwise the hash of `name`.

Aliases always share their attribute's stack.  Two attributes on one element that bind the **same field** also share
a stack.  For example, `clip-path` and `mask` both bind `Mask`, so animating both on one element composes their
values.

## 8. Generated output and the runtime contract

### 8.1 Tables

`anim_generated.cpp` contains `glAnimEnumEntries`, `glAnimEnums`, `glAnimSlots`, `glAnimInputs`, `glAnimAttrs`,
`glAnimAttrKeys` and `glAnimElements`, together with:

- `find_anim_element(TagHash)`, a binary search over elements sorted by tag hash;
- `find_anim_element(ClassID)`, which returns the first non-sub-element in table order that renders as the class.
  This is a fallback for targets without an animation tag, such as groups generated for definitions;
- `find_anim_attr(Element, Hash, Ns)`, a binary search over the element's keys;
- `lookup_anim_enum()` and `format_anim_enum()`;
- `apply_generated_attr()` and `read_generated_attr()`.  These dispatch to the hook, the generic sub-element
  accessor or the generic field accessor, in that order;
- `visit_anim_member()` templates for each struct that is accessed through generic member access;
- a `static_assert` for every hash, and `anim_tables_valid()`, which checks ordering and ranges at compile time.

Element tag hashes are `kt::strhash()` of the qualified name (`rect`, `xvg:shape`).  Field hashes use
`kt::fieldhash()`.

### 8.2 Hooks

Every distinct `hook` and `read-hook` name is declared in `anim_generated.h` as:

```cpp
static bool apply_x(extSVG *, Object *, const AnimTarget &, const AnimAttrDesc &, const AnimSample &) noexcept;
static bool read_x(extSVG *, Object *, const AnimTarget &, const AnimAttrDesc &, std::string &) noexcept;
```

Hooks are `static`, so they must be defined in a source file compiled into the `class_svg.cpp` unit, in practice one
of `anim_dispatch.cpp`, `anim_resources.cpp` or `anim_style.cpp`.  A hook named in the XML but not defined is a link
or compile error; a defined hook that is no longer named produces an unused-function warning.  An apply hook receives
a restore sample (`Sample.restoring()` is true) when an animation ends without `fill="freeze"`.  It should then
restore the base value.  A hook returns `true` on success.

### 8.3 Descriptor fields the runtime honours

| Descriptor field | Runtime use |
|---|---|
| `codec` | Parsing, interpolation and write path.  The paint codec drives the live paint cascade order. |
| `unit_ctx`, `min`, `max`, `clamp`, `ordered_slots` | Unit resolution and range handling in the generic appliers. |
| `eval_order` | Only `viewport` (evaluated first), `definition` (evaluated after the paint cascade) and `class` (applied by `update_animated_classes()`) are consulted.  `color`, `paint`, `transform` and `normal` have no effect. |
| `propagate` | Container behaviour in `anim_timing.cpp`. |
| `enum_id`, slots, inputs | Generic enum, pair and filter-input writes. |
| `hook`, `read_hook` | Dispatch. |
| `ns` | Key lookup and enum namespace selection. |

`initial`, `inherited`, `domain`, `invalidate`, `spec`, `status` and `base_class_id` are emitted but not yet read.
Invalidation is currently performed by the hooks and generic appliers themselves.  An element's `eval-order` is only the
default for its attributes and is not emitted.

### 8.4 Numeric bounds

With `clamp="true"`, the generic appliers limit interpolated numbers and lengths to `[min, max]`.  Without it:

- the generic field applier ignores the bounds and writes the value to the field, whose setter may still reject it;
- `<bind>` slots and numeric sub-element members reject an out-of-range sample, so the next animation in the stack or
  the base value applies instead.  Sub-element members that use the `length` codec are not checked;
- a hook applies the bounds only if it samples through `anim_sample_number()`, which rejects out-of-range values.

## 9. Runtime resolution rules

### 9.1 Reserved attributes

These attributes are accepted and validated so that the specification can describe the intended behaviour, but they
have no runtime effect yet: `initial`, `inherited`, `domain` (and therefore `attributeType`), `invalidate`,
`max-count`, element `anim-children` and `explicit-href`, `<namespaces>`, and the descriptive codec attributes.
Values for them may be added freely.  Do not rely on them until the runtime is updated, and update this section when
it is.

### 9.2 Namespaces

- **Elements.** A tag resolves only if its namespace is SVG (or none) or one of the two Kōtuku URIs.  A tag in a
  Kōtuku namespace is hashed as `xvg:<local name>` **only if `svg_tag_hash()` in `svg.cpp` lists it**, through an
  `SVF_kotuku_*` constant in `svg.h`.  Otherwise it is ignored.
- **`attributeName`.** The full name is tried first as an SVG key, so declared aliases such as `xlink:href` resolve
  directly.  Otherwise, if the name has a prefix, the local name is looked up as an XVG key.  The prefix itself is not
  checked against a URI.  An unprefixed name on an `xvg:` element is also looked up as an XVG key, so included groups
  such as `presentation-paint` need no `ns="any"` for `attributeName="stroke-opacity"` to work on `xvg:shape`.
- **Enum keywords.** An attribute declared `ns="xvg"` looks keywords up in the XVG namespace.  All others, including
  `ns="any"` and sub-element members, use the SVG namespace.  As a result, a `<map ns="xvg">` entry is visible only to
  `ns="xvg"` attributes.

### 9.3 Definition animations

Animations nested inside definitions and filter primitives are discovered by `svgState::scan_definition_animations()`
(`parser.cpp`).  Its callers are in `gradients.cpp`, `parser.cpp` (clip paths, masks, patterns and transitions) and
`parser_filters.cpp` (filter primitives and `feMergeNode` layers).  A new `object` or `subelement` element is
animatable only if its parser calls `scan_definition_animations()` with the correct owner and index.  A table entry
alone is not enough.

## 10. Validation rules

`gen_animation.tiri` rejects the specification if any of the following holds.  All errors are collected and reported
together.

**Enums**
- `kotuku` names no indexed constant group.
- A mapped constant does not exist.
- A keyword (case-folded unless `case-sensitive`) maps to two constants in the same namespace.

**Elements**
- `name` is missing.
- An emitted element has no class documentation, or its document has no `<idstring>`.  This also applies to
  `base-class` and `parent-class`.
- A sub-element lacks `parent-class`, `sub-field` or `sub-storage`.  For `array-field` and `struct-field`, the storage
  field must exist and be writable, and readable except on `VectorTransition`.
- A qualified element name or alias is duplicated, or two tag hashes collide.

**Attributes**
- The codec is unknown, or no codec could be inferred.
- A bound `field` is unknown or read-only.  Without a hook, its type must also be accepted by the codec (§5.1).
- An `enum` or `flags` attribute binds a field with no lookup type, has no table, names an unknown table, or names a
  table whose `kotuku` differs from the field's lookup type.
- A non-enum codec names an `enum`.
- A non-generic codec has no `hook`, or a generic one has no `field`, `member`, `<bind>` or `<input>` (except on
  `key-api` sub-elements).
- `min` is greater than `max`.
- `<bind>` slots are not contiguous from 0, there are more than four, a `fallback-slot` does not refer to a lower slot,
  or a bound field is unknown or read-only.
- A `<constraint>` is anything other than `slot[0] <= slot[1]` with two slots.
- An `<input>` field is unknown or read-only.
- A sub-element `member`, its nested path, or its `count-member` does not exist in the struct.
- A name or alias is duplicated in the same namespace, or two attribute hashes collide.

Separately, the compiler verifies every hash (`static_assert`) and the table invariants (`anim_tables_valid()`).

## 11. Procedures

### Add an attribute to an existing element

1. If the field is new, add it to the class, then rebuild, install and run `build_headers` so that the class
   documentation includes it.
2. If the element uses `<auto-fields>` and the attribute name follows the naming rule, nothing more is required.
   Otherwise add an `<attr>` with `field=` and, where it differs from the inferred value, `codec=`, `unit-context=`,
   `min`/`max`/`clamp` and an enum table.
3. Run the generator with `check=true feedback=verbose`, then regenerate and build.
4. Add a case to `tests/test_animation.tiri`.

### Add an XVG element

1. Add the `<element ns="xvg">` entry.
2. Add `SVF_kotuku_<name> = kt::strhash("xvg:<name>")` to `svg.h`, and the matching case to `svg_tag_hash()` in
   `svg.cpp`.  This is also required for element aliases.
3. For definitions and filter primitives, make sure the parser calls `scan_definition_animations()` (§9.3).

### Add a hook

Name it in `hook=` or `read-hook=`, regenerate, and define it as a `static` function with the declared signature in
`anim_dispatch.cpp`, `anim_resources.cpp` or `anim_style.cpp`.

### Add a codec

Declare it in `<codecs>`.  Then implement parsing and interpolation in the runtime, and either the generic write path
(also add it to `GENERIC_CODECS` and `CODEC_FIELD_TYPES` in the generator) or require hooks for it.  Interpolation
and composition are hard-coded per codec in `anim_timing.cpp` and `anim_dispatch.cpp`, so review those switches as
well.

### Track an unimplemented feature

Add the element or attribute with `status="deferred"` (planned) or `status="unsupported"` (not planned), and with an
accurate `spec`.  It will appear struck through in the `report=` output.

## 12. Testing

- Generator: `tests/test_anim_generator.tiri`.  It is commented out in `CMakeLists.txt` and is run manually:
  ```bash
  build/agents-install/origo tools/flute.tiri file=src/svg/tests/test_anim_generator.tiri --log-warning
  ```
- Behaviour: `ctest --preset agents -R svg_animation`.
- After changes, `check=true` must pass, and the regenerated files must be committed with the `animation.xml` change.

# XSLT 3.0 schema-aware processing — design and scoping

Tracking issue: **leptris/leptris#2685** (Arrolio session, owner directive;
moxml wraps the API). Companion: `docs/XSLT30-STREAMING-DESIGN.md` (#2684).
The engine already ships a full XSD 1.0/1.1 validator (`src/leptris/xsd/`,
manifest gate `test_xsd11_conformance` 2211/2211); this is the XSLT/XPath
bridge that turns schema knowledge into typed values and schema-aware
patterns.

## 1. Goal and spec scope

Make XSLT schema-aware per W3C XSLT 3.0 §3.11 (`xsl:import-schema`), §5.14
(`schema-element`/`schema-attribute` patterns and node tests), the XDM/F&O
typed-value model for nodes, and validation attributes on result
construction.

**In scope**
- `xsl:import-schema` (named + unnamed target namespaces, `schema-location`
  and inline `xs:schema` child) compiled with the existing XSD engine and
  attached to the stylesheet; static errors for bad/unresolvable schemas.
- A **type-annotation map** (PSVI-lite) for validated elements/attributes
  (node pointer → type name + schema), populated by the XSD validator on
  demand.
- Typed value semantics in XPath: `data()`, atomization, `instance of`,
  `cast as`/`castable as`, comparisons, arithmetic and `string()` on
  annotated nodes use the schema type rather than lexical heuristics.
- **`schema-element(name)` / `schema-attribute(name)`** kind tests in XPath
  expressions, sequence-type checks and template match patterns (with
  substitution-group membership).
- **Validation at result construction**: `validation="strict|lax|preserve|strip"`
  and `type="xs:…"` on `xsl:copy`, `xsl:copy-of`, literal result elements,
  `xsl:element`, `xsl:attribute`; validation + annotation of constructed
  nodes.
- Compile/apply API to supply schemas and base URIs (moxml supplies them).

**Out of scope (now)**
- CSA multi-output; streaming XSLT (#2684 — shares only `xsl:mode typed`
  and the type map).
- Full PSVI (identity-constraint exposure; the `xsl:validate`
  instruction landed in S6 — see §7), XSLT packages, XQuery modules.
- `xsl:function` (XSLT 2.0/3.0 user-defined functions): `xslt_parse.c:1323,
  1385` recognises only EXSLT `func:function`; separate gap, typed
  signatures may land later.

## 2. Current state in the engine (main `694c5d80`)

**XSLT compiler/executor.** Top-level handler chain `parse_top_level`
(`xslt_parse.c:1323-1560+`) handles `xsl:import` (1346), `xsl:include`
(1363), `xsl:template` (1385), EXSLT `func:function` (1323),
`xsl:variable`/`param`, `xsl:output`, `xsl:key`, `xsl:accumulator` (1418),
`xsl:mode` (1450), `xsl:global-context-item` (1505), etc. **No
`xsl:import-schema` handler exists anywhere in `src/leptris/`** (zero
occurrences of `import-schema`); unknown top-level elements fall through
and are ignored. `version_major` parsed at `xslt_parse.c:2427-2446`;
`xsl:mode/@typed` is not read (`xslt_parse.c:1446-1497` captures only the
unnamed mode's `use-accumulators`/`on-no-match`). No `validation`/`type`
attribute is recognised on any XSLT instruction (grep for `validation` in
`src/leptris/xslt/` is empty). Template matching: XSLT 1.0-style pattern
expressions (`xslt_pattern.c:1-60`) with a fast step ladder (name/kind
checks up the parent chain) falling back to the general ladder; steps know
only plain name/kind tests. Public API (`leptris.h:3645-3730`):
`leptris_xslt_parse[_file]`, `leptris_xslt_free`, `leptris_xslt_apply[_params]`,
`leptris_xslt_apply_string[_params]` — no compile options, schema input or
validation entry.

**XSD engine.** Public API (`leptris.h:895-1040`): `leptris_xsd_compile`,
`leptris_xsd_compile_file`, `leptris_xsd_compile_set(paths, count,
&status)` (multi-schema sets, per-member error handles),
`leptris_xsd_validate(schema, doc)`, `leptris_xsd_content_valid`,
`leptris_xsd_simple_valid`, `leptris_xsd_builtin_valid`,
`leptris_xsd_set_processor_dialect`, error reports. Internals
(`src/leptris/xsd/xsd_internal.h`): `XsdTypeRes` per-schema
element/particle type-resolution cache (179-190); `XsdElementDecl` +
`xsd_is_substitute` / `xsd_substitute_member` (435-450); element lookups
`xsd_find_element_ns` / `xsd_find_element_child_ns` (validate.c:44-56);
attribute lookup `xsd_find_top_attr` (xsd_internal.h:133, `XsdAttrDecl`
457-502); simple types `xsd_find_simple_ns_pub` (compile.c:1153),
`xsd_simple_valid_chain`, `xsd_builtin_valid`; `xsd_type_derives_from`
(xsd_internal.h:341). Validator: `struct xsd_validator` (validate.c:86-111)
walks the DOM; lexical checks go through `text_valid` (validate.c:471-560).
**Each validated element's type name is already recorded** by
`xsd_record_element_type` (validate.c:159, called 3933, via
`xsd_type_rec_bucket` — the hash fixed in #2676) into a per-validator
pointer→type map, currently used only for identity constraints and gated
on `xsd_schema_has_ics(s)`. That is the precedent/reusable machinery for a
PSVI-lite type map.

**XPath typed values and kind tests.** Result atoms carry `atomic_type`
plus family marks (`\x03U` untypedAtomic from #2682; typed `\x03X…`
markers, stripped at `evaluator_operators.c:2196-2215`); `instance of`
classification via `xp40_classify_atomic_raw` / `xp40_item_matches_type`
(`evaluator_operators.c:2095-2240`); cast/instance-of dispatch
5795-6250 (`XPATH_OP_CASTABLE`, `XPATH_OP_CAST`, `XPATH_OP_INSTANCE_OF`,
`XPATH_OP_TREAT`); sequence-type check
`xpath_result_matches_sequence_type` (2617). **The type system is lexical,
not schema-driven**: `xs:date` etc. match by trying the parser
(`evaluator_operators.c:2213`), so any date-looking string matches;
`element(name, type)` checks only the name (1380-1397) and
`attribute(name, type)` only the node kind (1398-1403). No
`schema-element`/`schema-attribute` exists anywhere (kind-test argument
buffer at `xpath/parser.c:586-628` rebuilds generic `name(args)`
spellings). `XPathContext` (`leptris_internal.h:1090-1163`) already
carries caller-set mode flags (`xquery_spelling`, `xpath40`,
`assert_data_model`, `xquery_assert_root`, …) — the natural home for a
typed-node hook. Document side-state precedent (`leptris_internal.h:154-160`):
`xslt_state`, `sch_state`, `custom_xpath_fns`, `element_index`;
`xslt_exec.c:5177+` installs `xslt_state` on the source doc for the
transform's duration.

**DOM.** Elements are 36 bytes (`src/include/leptris/dom/element.h`), no
type-annotation field → annotations must be a **side table keyed by node
pointer** per transform/exec (like `XsltAccMap` keyed by document,
`xslt_functions.c:560-575`), not a DOM field.

## 3. Design

### 3.1 Schemas on the stylesheet

```c
/* xslt_internal.h */
typedef struct xslt_imported_schema {
    char* target_ns;              /* NULL/"" = no-namespace schema */
    char* location;               /* schema-location, NULL = inline */
    LeptrisXsdSchema compiled;    /* from the XSD engine */
    struct xslt_imported_schema* next;
} XsltImportedSchema;
/* XsltStylesheet gains: XsltImportedSchema* schemas;
 *                         LeptrisXsdSchema schema_set; (union when >1) */
```

- Parsing: `xsl:import-schema` branch in `parse_top_level` (near the
  `xsl:import` handler): attributes `namespace`, `schema-location`; inline
  schema content serialized to XSD text with the existing serializer.
  Relative locations resolve against the stylesheet base URI — absent for
  `leptris_xslt_parse(xml, len)`, supplied via compile options (§3.5),
  with an optional `schema_resolver` callback so moxml can feed schemas
  from its bundle without filesystem access.
- Compile with the XSD engine (`leptris_xsd_compile` per text; multiple
  imports merged through the `leptris_xsd_compile_set` machinery — needs
  an in-memory text-based set entry since the public one takes paths).
  Failure → stylesheet parse fails with `leptris_last_error` and a static
  §3.11 error (`XTSE0215`-class; exact code checked in implementation PR).
- Free in `xslt_stylesheet_free` (`xslt_public.c:110`).
- `xsl:mode/@typed` → `XsltModeDecl.typed` (shared table, streaming doc
  §3.2).

### 3.2 Type annotation map (PSVI-lite)

```c
/* xslt/xslt_types.c (new TU) */
typedef struct xslt_type_ann {
    const void* node;        /* LeptrisElement or LeptrisAttributeNode */
    const char* type_name;   /* interned "xs:integer" / "Q{uri}local" */
    const char* schema_ns;   /* NULL = builtin namespace */
    unsigned char validated; /* strict/lax/preserve marker */
} XsltTypeAnn;
typedef struct xslt_type_map { /* open-addressed node* -> ann */ ... } XsltTypeMap;
```

- One `XsltTypeMap` per transform exec per document, stored with
  `ex->accs`/`ex->docs` in `XsltExec`, reachable from XPath via a new
  `XPathContext` field `const XsltTypeMap* doc_types` set by
  `xpath_context_init` (`evaluator.c:132-174`) from `doc->xslt_state`
  when the exec is schema-aware (NULL otherwise → zero change for
  non-schema-aware transforms). Immutable after validation (source trees
  don't mutate during a transform).
- **Population**: the XSD validator's element/attribute type resolution is
  the single source of truth. Add an internal entry
  `xsd_validate_annotate(schema, doc, callback, user_data)` in
  `validate.c` running the same walk as `leptris_xsd_validate` and calling
  the callback `(node, type_name, is_attr)` per resolved element/attribute
  — the existing `xsd_record_element_type` call site (3933) already has
  the type in scope; the callback fills `XsltTypeMap`.
- **When validation runs**: `xsl:mode typed="yes"` (or explicit
  `leptris_xslt_validate_source`) validates the principal source at
  transform start; nodes without a matching schema stay untyped (§3.12);
  `validation="strict|lax"` on result construction validates and annotates
  the constructed element (and children validated with it);
  `preserve` keeps source annotations on copies; `strip` (default for
  untyped stylesheets) drops them. Annotations live in the **exec** (source
  docs may be shared/cached by moxml) — never in the DOM or a
  document-global slot visible to other concurrent transforms.

### 3.3 XPath evaluator hooks

- **Atomization / `data()`** (`fn_data`, `functions_ext31.c:550-610`;
  `collect_items(..., atomize=1)`): annotated nodes produce atoms whose
  `atomic_type` is the annotated type and whose value is canonicalised for
  it (`xs:integer` `"007"` → 7, dates as date atoms); untyped nodes keep
  the current string/`xs:untypedAtomic` marks.
- **`instance of` / `cast as` / `castable as` / `treat as`**
  (`evaluator_operators.c:5795-6250`): classify typed atoms by
  `atomic_type` first, lexical heuristic only for untyped. Keeps existing
  XPath tests green.
- **Comparisons/arithmetic**: already dispatch on atomic family/marks;
  typed atoms give `eq`/`lt`/`+` the schema type instead of string
  promotion.
- **Kind tests `schema-element(QName)` / `schema-attribute(QName)`**:
  parser canonicalises in the kind-test buffer (`xpath/parser.c:586-628`);
  `instance of`/sequence-type matching (`evaluator_operators.c:1353-1410,
  2038-2110`) resolves the QName and looks up the declaration in the
  stylesheet schema set (`xsd_find_element_ns`, `xsd_find_element_child_ns`,
  `xsd_find_top_attr`), accepting the head **or** a substitution-group
  member (`xsd_is_substitute`, `xsd_substitute_member`). For patterns
  (`xslt_pattern.c`): `pat_parse` returns "unmodelled" for schema
  steps so the general ladder evaluates the compiled expression.

### 3.4 Validation at result construction

- Parse `validation` and `type` attributes on `xsl:copy`, `xsl:copy-of`,
  literal result elements, `xsl:element`, `xsl:attribute` (instr structs
  in `xslt_internal.h`; parse in `xslt_parse.c`).
- Execution (`xslt_exec.c`): after building the result node, if
  `validation` is strict/lax or `type` set, resolve the declaration/type
  in the schema set (name+namespace, or explicit `type`), validate content
  (reuse the XSD validator on a scratch subtree or a new internal
  `xsd_validate_element_subtree`), raise the XSLT validation error on
  failure (exact §3.12 `XTTE*` code in the PR), record the annotation in
  `XsltTypeMap`. `xsl:copy-of` of validated source nodes keeps annotations
  under `preserve`, drops under `strip`.

### 3.5 Public API (append-only ABI)

New declarations in `leptris.h`; capability bit
`LEPTRIS_CAP_XSLT_SCHEMA_AWARE = 1ULL << 27` (`core.c`,
`test_capabilities`):

```c
typedef int (*LeptrisSchemaResolver)(void* user_data,
                                     const char* location,
                                     const char* base_uri,
                                     char** out_bytes, size_t* out_len);
/* returns 1 with a malloc'd buffer the engine frees; 0 on failure */

typedef struct LeptrisXsltCompileOptions {
    size_t struct_size;           /* append-only */
    const char* base_uri;         /* stylesheet base for relative hrefs */
    LeptrisSchemaResolver resolve_schema;
    void* schema_user_data;
    unsigned flags;               /* bit0 = require schema-aware; bit1 = XSD 1.1 */
} LeptrisXsltCompileOptions;

LEPTRIS_API LeptrisXslt leptris_xslt_parse_ex(
    const char* stylesheet_xml, size_t len,
    const LeptrisXsltCompileOptions* opts);
LEPTRIS_API LeptrisXslt leptris_xslt_parse_file_ex(
    const char* path, const LeptrisXsltCompileOptions* opts);
LEPTRIS_API int leptris_xslt_is_schema_aware(LeptrisXslt xslt);
LEPTRIS_API LeptrisStatus leptris_xslt_validate_source(
    LeptrisXslt xslt, LeptrisDocument doc, unsigned validation_mode,
    char* errbuf, size_t errcap);
```

`leptris_xslt_apply*` unchanged: a schema-aware stylesheet with
`xsl:mode typed="yes"` validates the source itself. `errbuf` carries the
`XTSE*`/`XTTE*` code and message (same style as `ex->error`).

### 3.6 Error reporting

- Static: `parse_ex` fails with `"XTSE0215: …"` (import-schema
  resolution/compile) or `"XTSE0020: …"` (bad mode/validation attributes);
  exact XSLT 3.0 code table taken from §3.11/§3.12/§5.14 in the PR.
- Missing schema for a `schema-element(name)` reference → static `XTSE`
  at compile (§5.14).
- Dynamic result-validation failure → transform fails with the instruction
  path + validator message.

## 4. Phased implementation plan (one PR each)

- **S0 — import-schema + compile options.** `xsl:import-schema` parsing
  (inline + location), resolver/base_uri via `LeptrisXsltCompileOptions`,
  `leptris_xslt_parse_ex`/`parse_file_ex`, in-memory schema-set entry,
  `schemas` on `XsltStylesheet` + free path, `leptris_xslt_is_schema_aware`,
  static errors; tests `test/xslt/test_xslt_schema.cpp`.
- **S1 — type annotations + typed atomization.** `xslt_types.c`,
  `xsd_validate_annotate` hook in `validate.c`, `XPathContext.doc_types`,
  `xsl:mode typed` + `leptris_xslt_validate_source`, typed
  `data()`/instance-of/cast via `atomic_type`. Tests: validated
  integer/date atoms, comparisons, typed vs untyped contrast.
- **S2 — schema-element/schema-attribute kind tests.** Parser
  canonicalisation, matcher with schema lookup + substitution groups,
  pattern ladder fallback; unit tests + `match="schema-element(...)"`.
- **S3 — validation modes on result construction.** `validation=`/`type=`
  on copy/copy-of/literal result/xsl:element/xsl:attribute;
  strict/lax/preserve/strip; errors. Adopt `attr/validation`,
  `attr/strip-type-annotations`.
- **S4 — conformance runner & suite (SHIPPED).** Shared catalog-driven
  runner `test/xslt30/test_xslt30.cpp` + self-hosted corpus under
  `test/xslt30/` (`PIN` + README with the adoption table). The
  upstream saxon-xslt30tests corpus is **not public on GitHub** and is
  not available on the build machines, so the cases are authored from
  the XSLT 3.0 Recommendation semantics and the engine's verified
  expectations. `sets/schema-aware.xml` carries **40 cases** covering
  `xsl:import-schema` inline / filesystem location / resolver (+
  `base-uri` propagation), typed atomization for elements and
  attributes, `schema-element()`/`schema-attribute()` node tests,
  patterns and substitution groups, namespaced QNames, validation
  modes on result construction (`strict`/`lax`/`preserve`/`strip`,
  `type=`, `xsl:attribute` validation, typed result annotations),
  copy/copy-of preserve/strip, `instance of` and `typeswitch` schema
  kind tests and `leptris_xslt_validate_source` strict/lax verdicts —
  all 40 adopted, 0 named-excluded, 0 red. Engine fix surfaced by the
  corpus: `typeswitch` arms matched empty sequences for exact-one
  schema kind tests (the evaluator now enforces exact-one cardinality
  for occurrence-less arms).
- **S5 (optional)** — `xsl:function` typed signatures; `xsl:validate`;
  schema-aware streaming.
- **S6 — `xsl:validate` + chameleon schema resolution (#2692, shipped).**
  `xsl:validate` instruction (validation model of §25.4: `validation`
  `strict|lax|preserve|strip` / `type`, `select` or sequence-constructor
  operand, validated annotated copies; `XTTE1510`/`XTTE1540` errors),
  XTSE1505 mutual-exclusion check, and nested `xs:include`/`xs:import`
  resolution through the XSLT schema resolver (chameleon includes adopt
  the includer's target namespace; import namespace rules per XSD 1.0
  §4.2.3). See §7; tests `test/xslt/test_xslt_schema_validate.cpp`
  (20 specs).

## 5. Test and conformance plan

- Unit tests: `test/xslt/test_xslt_schema.cpp` (`leptris_add_test`):
  import-schema inline/location/resolver, static errors,
  `is_schema_aware`; typed atomization/instance-of/cast for xs:integer,
  xs:decimal, xs:date, xs:boolean, contrast with xs:untypedAtomic;
  `schema-element`/`schema-attribute` incl. substitution groups;
  `validation=`/`type=` on copy/copy-of/literal result.
- Suite: shared `test/xslt30/` runner + `PIN` + README adoption table
  (shipped: 40 schema-aware cases, all adopted).
- Regression gates: `test_xsd11_conformance` **2211/2211**,
  `test_xsd_compile`, `test_xsd11_datatypes`, `test_xsd11_assertions`,
  `test/xslt` libxslt suite (205/205), XsltFull, `test_xpath`/
  `test_xpath_conf`/`test_qt3`/`test_xquery`/`test_xpath40`, `test_abi`/
  `test_descriptor`/`test_capabilities`, ASAN/LSan.

## 6. Risks and open questions

- **In-memory schema sets**: `leptris_xsd_compile_set` is path-based;
  resolver-supplied schemas need a text-based set entry preserving
  per-member errors and `xs:import`/`xs:include` base resolution (small
  `xsd/compile.c` refactor).
- **Annotation memory**: an open-addressed pointer map is O(nodes) extra;
  allocate only for schema-aware typed/lax transforms, and reuse the
  validator's type-resolution cache.
- **Lexical normalisation**: `xsd_builtin_valid` validates but does not
  canonicalise typed values; the atomizer must canonicalise (reuse the
  XPath cast path per type) so `eq`/arithmetic match the spec.
- **Existing lexical heuristics**: consulting `atomic_type` only for
  annotated atoms keeps untyped `instance of xs:date` behaviour untouched
  (avoid breaking existing XPath/qT3 tests).
- **Subtree validation**: validating one constructed element needs schema
  context — wrap in a scratch document (cheap for small outputs) or add a
  subtree entry; choose after profiling in S3.
- **XSD dialect**: `leptris_xsd_set_processor_dialect` exists on the schema
  handle; XSLT 3.0 defaults to XSD 1.0 — expose via a compile-option flag
  rather than hard-wiring either.
- **Thread safety**: annotations are per-exec; the compiled schema set is
  immutable and shared across concurrent transforms — verify the schema's
  `type_cache` (`xsd_internal.h:313`) is thread-safe or move the cache
  per validate call.

## 7. S6 shipped: `xsl:validate` and chameleon schema resolution (#2692)

### 7.1 `xsl:validate` — semantics and spec status

**Spec status (verified against W3C XSLT 3.0 Recommendation and drafts).**
The XSLT 3.0 Recommendation (`https://www.w3.org/TR/xslt-30/`) defines
**no `xsl:validate` instruction**: its validation model is §25.4 —
`[xsl:]validation` (`strip|preserve|strict|lax`) and `[xsl:]type` on
construction instructions (§25.4.1.1/§25.4.1.2, "The Validation Process"
§25.4.1.3), with static error `XTSE1505` (both attributes),
`XTSE1660` (schema-aware feature unsupported) and dynamic errors
`XTTE1510`/`XTTE1512`/`XTTE1515`/`XTTE1540`. The XSLT 2.0/2.1/3.0
working drafts and the XSLT 4.0 editor's draft likewise contain no such
element. The nearest W3C-defined per-node primitive is XQuery 3.1 §3.21
"Validate Expressions" (`validate strict|lax|type Name { Expr }`), which
returns a new annotated copy, defaults to `strict`, and raises
`XQDY0027`/`XQDY0084`/`XQDY0061`/`XQTY0030`/`XQST0104`.

`xsl:validate` is therefore shipped as an instruction **following the
§25.4 validation model** (attributes, error codes and annotation rules
match the construction-instruction validation already shipped in S3/S5):

| part | behaviour |
|---|---|
| attributes | `validation` = `strict` \| `lax` \| `preserve` \| `strip`; `type` = type QName (mutually exclusive → `XTSE1505`); unknown mode → `XTSE0020`; unbound `type` prefix → `XTSE0020`; neither given → default `strict` (XQuery §3.21 analogy); strict/lax/`type` without an `xsl:import-schema` → `XTSE1660` |
| operand | `@select` expression, else the sequence-constructor content (captured as an RTF and re-emitted); typically `<xsl:copy-of select="."/>` |
| result | validated, annotated copies emitted with the same item rules as `xsl:copy-of` (elements deep-copied, attributes bound on the pending parent, text/comment/PI copied); works in sequence constructors, `xsl:variable` content, and named templates |
| validation | reuses `xslt_validate_result_element` / `xslt_validate_result_type` / `xslt_validate_result_attr` (same helpers as `xsl:copy-of` `validation=`/`type=`): strict requires a top-level element/attribute declaration; lax accepts undeclared nodes untyped; `preserve` carries source annotations; `strip` drops them |
| errors | `XTTE1510` (declaration validation failure) / `XTTE1540` (`@type` failure) through the shared result-validation helper |

Implementation: `XSLT_INSTR_VALIDATE` (`xslt_internal.h`), parse handler
in `xslt_parse.c`, `op_validate` plus the factored
`xslt_copy_validated_result` helper shared with `op_copy_of`
(`xslt_exec.c`). The XTSE1505 check lives in `parse_validation_attrs`
so it also covers the existing construction instructions.

### 7.2 Chameleon `xs:include`/`xs:import` through the XSLT schema resolver

The compile options resolver (`LeptrisSchemaResolver`) previously served
only the top-level `xsl:import-schema/@schema-location`; schemas
compiled with `leptris_xsd_compile` had no base directory, so nested
`xs:include`/`xs:import`/`redefine`/`override` documents were silently
skipped. `xsd_compile_with_resolver` (internal, `xsd_internal.h`)
threads the resolver + document URI into the XSD compiler
(`compile.c`: `resolver`, `resolver_ud`, `resolver_base`), and every
schemaLocation chase (include-tns check, ref collection, override
checks, capture chase) fetches sub-documents through it. The resolver
callback receives the `schemaLocation` as written and the including
document's resolved URI as `base_uri`; without a resolver the same
paths resolve against the schema document's filesystem directory (so
`leptris_xslt_parse_file_ex`/disk fixtures work for nested includes).
Chameleon includes (sub-schema without `targetNamespace`) adopt the
includer's namespace via the existing `unit_tns_override` capture path;
`xs:import` applies the XSD 1.0 §4.2.3 rules (`src-import.1`/`.2`) and
a foreign-namespace `xs:include` is rejected (`src-include.1`).
Foreign-namespace components reached through an `xs:import` inside an
imported schema are now found by the XSLT schema lookups
(`xslt_schema_for_doc` / `xslt_validate_result_element` match by
declaration when the entry namespace does not match).

Tests: `test/xslt/test_xslt_schema_validate.cpp` — 20 specs (the
initial 18 all failed against `a557c33f`; default-mode and
attribute-operand specs were added alongside): xsl:validate strict/lax
success and failure codes, `@type`, default mode, attribute operands,
variable / sequence-constructor / named-template placement,
preserve/strip, static errors (`XTSE0020`, `XTSE1505`, `XTSE1660`);
chameleon include via resolver (typed source atomization,
`schema-element()` pattern, constructed validation, inline
`xsl:import-schema` + resolver, disk base-URI fixture); import
namespace rules and include-tns rejection.

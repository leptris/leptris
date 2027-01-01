# XSLT 3.0 streaming mode — design and scoping

Tracking issue: **leptris/leptris#2684** (Arrolio session, owner directive;
moxml wraps the API). Companion: `docs/XSLT30-SCHEMA-AWARE-DESIGN.md` (#2685).

## 1. Goal and spec scope

Support XSLT 3.0 streaming (W3C XSLT 3.0 §19 "Streaming", §18
"Accumulators") so a streamable stylesheet transforms a large document
in bounded memory instead of building the full source tree.

**In scope**
- `xsl:mode streamable="yes"` (named + unnamed) and companion attributes
  (`use-accumulators`, `on-no-match`, …).
- Static streamability ("grounded expression") checking (§19.2/§19.8):
  accept what the rules allow, reject the rest with `XTSE3430` naming the
  offending expression and instruction.
- **Accumulators** (§18) driven by the streamed event flow: the state
  machine runs as events arrive and `accumulator-before()` /
  `accumulator-after()` are available on the streamed context node.
  Shares declarations/semantics with the existing tree-folded fold.
- A **streaming walker** for common streamable shapes: template rules and
  `xsl:for-each`/`xsl:apply-templates` over child/attribute axes at the
  streamed depth; grounded `xsl:value-of`/`xsl:sequence`; deep
  `xsl:copy`/`xsl:copy-of` of streamed subtrees; `xsl:if`/`xsl:choose`;
  `xsl:comment`/`xsl:processing-instruction`; grounded `xsl:variable`;
  literal result elements + AVTs/text value templates.
- **Chunked output**: serialize while streaming into a caller sink
  (callback) with bounded auxiliary memory (depth × state).

**Out of scope (now)**
- CSA multi-output and `xsl:result-document` streaming (explicitly
  deferred by the request).
- Streaming for arbitrary XPath (windows, `last()`, reverse axes,
  unbounded `position()`, `xsl:iterate` non-streamable bodies, `xsl:fork`,
  `xsl:merge`, packages), `xsl:source-document`/multi-document streaming.
- Changing the default path: non-streamable stylesheets keep DOM +
  result-tree execution.

## 2. Current state in the engine (main `694c5d80`)

**Modes.** Templates carry a string `mode` (`XsltTemplate.mode`,
`src/leptris/xslt/xslt_internal.h:350`), parsed at `xslt_parse.c:1176-1182`
into per-mode buckets `XsltModeBucket` (`xslt_internal.h:380-398`, built
`xslt_parse.c:2024-2031, 2201`, lookup `xslt_sheet_mode()`
`xslt_internal.h:829-830`); dispatch is string-based with no per-mode
`on-no-match`. `xsl:mode` (`xslt_parse.c:1446-1497`) captures **only the
unnamed mode**: `use-accumulators` (`mode_acc_names/count/all`,
`xslt_internal.h:481-489`) and `on-no-match` (7 values,
`xslt_internal.h:490-493`). Named `xsl:mode` declarations are ignored and
**`streamable` is never read** (no occurrence in `src/leptris/`).

**Accumulators (already shipped, tree-folded).** Declarations
`XsltAccumulator`/`XsltAccRule` (`xslt_internal.h:417-437`), parsed at
`xslt_parse.c:1418-1444` — attributes only (`initial-value`, rule
`select`/`match`/`phase`); sequence-constructor bodies are not compiled.
Evaluation is a lazy per-(accumulator, tree) whole-tree fold cached on the
exec (`XsltAccMap`/`XsltAccVal`, `xslt_functions.c:547-620, 620-790`),
built on the first `accumulator-before/after` call (fn
`xslt_functions.c:844-910`, registered 1546-1549) with codes `XTDE3340`,
`XTDE3350`, `XTDE3360`, `XTDE3362`, `XTDE3400`; applicability checks only
the unnamed mode's list (`acc_applicable`, `xslt_functions.c:~793-805`).

**Existing "streaming" is RESULT-side only (#682).** `sheet->can_stream`
(`xslt_parse.c:2524-2544`) gates on `stream_instrs_ok`
(`xslt_parse.c:2358-2415`): version < 3, no encoding/html/output options,
literal elements without ns/attr-set, text/value-of, comment/PI, control
flow. When admitted, `transform_doc_ex` (`xslt_exec.c:5177`) sets
`ex->sbuf`/`ex->streaming` (`xslt_internal.h:655-664`) and the emitters at
`xslt_exec.c:407+` (`stream_emit_text`, `stream_emit_attr_value`, …) write
the result straight to a `SerializeBuffer`. **The source is still a full
DOM.** This machinery is reusable for the output half of streaming.

**Event substrates available.** Push SAX + parser (`sax.h:248-360`,
including `leptris_sax_parser_set_streaming/set_one_shot`); pull parser
(`leptris_pull_new[_file][_flags]`, `leptris_pull_next`,
`leptris_pull_next_batch`, `leptris_pull_attrs/attr_count/attr_name/
attr_value` — `sax.h:380-489`), SAX recorder (`sax.h:519-593`),
structural-index streaming scalar eval (`leptris_index_stream_eval`,
`src/include/leptris/index/index.h:401`). No grounded-expression checks,
`xsl:stream` or `xsl:source-document` exist (grep confirms zero).

**Version.** `sheet->version_major` from `xsl:stylesheet/@version`
(`xslt_parse.c:2427-2446`); used for `expand-text` and to exclude
version ≥ 3 from `can_stream`. Streaming is a 3.0 feature keyed on
`version_major >= 3` + `xsl:mode/@streamable`.

## 3. Design

### 3.1 Streamability model (pragmatic grounded-expression subset)

- A **streamed node** is a lightweight handle `XsltStreamNode` (kind,
  qname/local/prefix/ns_uri, attributes from the event, depth) plus, only
  when a grounded expression needs a subtree (`value-of select="a/b"`), a
  materialised mini-DOM capture with a configurable budget.
- **Grounded expressions**: evaluable from the current node without
  looking outside the consumed scope and without returning source nodes
  for further traversal — literals/constructors, `@*`, `./@a`,
  `child::name`, `string(.)`, `data(.)`, `name()`/`local-name()`,
  `number(.)`, arithmetic/boolean constructors over grounded operands,
  `accumulator-before/after(.)`, variables bound to grounded values.
  Anything else → `XTSE3430`.
- **Streaming constructs** in a streamable-mode template body:
  `xsl:apply-templates`/`xsl:for-each` on `child::`/`@` from the streamed
  node; grounded `xsl:value-of`/`xsl:sequence`; deep `xsl:copy`/`copy-of`;
  `xsl:if`/`xsl:choose`; `xsl:comment`/`xsl:processing-instruction`;
  grounded `xsl:variable/@select`; literal result elements with grounded
  AVTs; text value templates. Others → `XTSE3430`.

### 3.2 Mode declaration table

Replace unnamed-only `mode_acc_*` with a table shared with #2685:

```c
/* xslt_internal.h */
typedef struct xslt_mode_decl {
    const char* name;          /* NULL = unnamed mode */
    int streamable;            /* -1 unset, 0 no, 1 yes */
    int on_no_match;           /* 0 unspecified, 2..7 as mode_on_no_match */
    char** use_accumulators; size_t use_accumulator_count; int use_acc_all;
    int typed;                 /* xsl:mode typed (#2685) */
    int visibility;            /* public/private/final/abstract */
    struct xslt_mode_decl* next;
} XsltModeDecl;
```

- Parser reads every `xsl:mode` attribute for named and unnamed modes;
  repeated declarations of one mode merge per §6.6 (conflict →
  `XTSE0020`); non-streamable combinations rejected at check time.
- Keep `mode_acc_names/count/all` as a compatibility mirror for the
  unnamed mode (existing accumulator tests depend on it); lookups go
  through the table.
- Per-mode `on-no-match` used at built-in-rule fallback (template bucket
  already exists).

### 3.3 Grounded-expression validator (static pass)

New TU `src/leptris/xslt/xslt_grounded.c`:

```c
int xslt_expr_is_grounded(const XPathASTNode* e, const XsltStylesheet* sheet,
                          int stream_depth, char* why, size_t why_cap);
```

- Runs at the end of `leptris_xslt_parse` for every template whose mode is
  streamable and for globals; walks AVTs and `xsl:element`/`xsl:attribute`
  name AVTs too.
- Mirrors the style of `stream_instrs_ok` but descends into compiled XPath
  ASTs (steps, predicates, calls, operators). Conservative: unknown
  function → not grounded (named in the message); `//`, `..`, `parent::`,
  `ancestor*`, `following*`, `preceding*`, unbounded `position()`/`last()`,
  multi-level node-returning select → `XTSE3430`.
- Diagnostics exposed via `leptris_xslt_check_streamable` (§3.7).

### 3.4 Streamed execution engine

New TU `src/leptris/xslt/xslt_stream.c` (+ decls in `xslt_internal.h`):

- **Event source**: the pull parser (`leptris_pull_new_file_flags` /
  `leptris_pull_new` + `next`/`next_batch` + `attrs` accessors). The
  walker drives it synchronously at its own depth — no callback
  re-entrancy. A small `XsltEventSource` adapter isolates it (SAX push
  via `leptris_sax_parser_*` streaming mode is the fallback).
- **Walker state** per `leptris_xslt_apply_stream` call: explicit frame
  stack (one frame per open element: stream node, template body cursor,
  variable scope, accumulator before/after snapshots); the node handle;
  a lazily-allocated subtree capture buffer; the output `SerializeBuffer`
  with chunk flush.
- **Dispatch**: on a start-element at depth d, candidates come from the
  mode bucket (`xslt_sheet_mode`); matching uses the existing pattern
  matcher (`xslt_pattern.c`) against the stream node + ancestor name
  stack (name/kind tests local; predicates evaluated on the capture of
  the current node). Body executes with the stream node as context item
  (`ex->current_node/current_pos/size` reused). `apply-templates` /
  `for-each` on `child::X` pulls until the child's `end_element` and
  recurses.
- **Deep copy** (`xsl:copy`/`copy-of`): forward the subtree's events to
  the output emitter — no DOM.
- **Built-in rules** follow the mode's `on-no-match`: `deep-copy`,
  `shallow-copy`, `text-only-copy` forward events; `fail` raises the
  §6.7 no-matching-template error (code verified from spec in the PR).
- **Memory bound**: O(depth + accumulator state + output chunk + capture
  buffer). Defaults: output chunk 64 KiB, capture budget 1 MiB
  (configurable in options; overflow is a dynamic stream error — exact
  spec code chosen in S3).

### 3.5 Accumulators over the event stream

- The streamed exec uses the mode's `use-accumulators` (named or `#all`);
  `acc_applicable()` is re-evaluated against that mode declaration.
- Per accumulator keep the live state value and a per-depth stack of
  `before` snapshots. Per event: (1) `before` = current state snapshot;
  (2) if a phase-`start` rule matches, evaluate its `select` with the node
  as context and `$value` = running value, update state; (3) children
  update state as they stream past; (4) at `end_element`: if a phase-`end`
  rule matches, evaluate with `$value` = state-after-children; `after` =
  result; unwind depth snapshot.
- `accumulator-before/after()` on a streamed context returns the current
  node's snapshot; `XTDE3362` when not in use-accumulators; `XTDE3350`/
  `XTDE3360` as existing. On captured-subtree nodes it is a static
  `XTSE3430`, not dynamic.
- The tree path keeps the existing lazy whole-tree fold untouched; shared
  helpers: rule precedence (last matching rule per phase in declaration
  order) and `initial-value` evaluation.
- Extend the parser to sequence-constructor bodies (`initial-value`
  content and rule content) — required by xslt30tests `decl/accumulator`.

### 3.6 Streaming serializer path

- Reuse `SerializeBuffer` (`src/leptris/serialize/serialize.h`) and the
  #682 emitters (`xslt_exec.c:407+`); add a flush hook so the buffer
  never grows past the chunk. Start with XML/UTF-8/no-indent; HTML, text,
  indent, encoding transcoding and cdata/character maps follow in S5.
- S5 serializer state (S5 PR): an open-result-element stack in
  `XsltSOut` carries html void/rawtext flags, cdata-section-elements
  membership and indent mixed-content state; emit primitives resolve
  the output method (including the unqualified-`html`-root sniff when
  xsl:output names no method) and prologue (XML declaration with
  encoding/standalone, doctype, HTML5 doctype) on the first output
  token; the flush path transcodes UTF-8 chunks (us-ascii numeric
  character references, legacy encodings via `leptris_encoding_convert`)
  holding back partial codepoints at chunk boundaries; character maps
  substitute on the escaped serialized text/attribute span (never
  inside CDATA, matching the tree path); `<head>` meta charset injection
  is deferred to the first child so an author `<meta charset>` wins.
  Streaming layout notes: HTML output is compact (the DOM-lookahead
  formatter newlines are not streamable; indent="no" tree output is the
  byte-parity oracle), XML indent="yes" is adaptive (an element formats
  until its first text/CDATA child marks it — and its descendants —
  mixed), and XHTML serialization mode (XHTML 1.0 doctype ids) is not
  applied on the stream path.
- CLI: `leptris xslt --stream` writes the streamed result to stdout;
  `--stream-strict` also sets require_streamable (XTSE3430 without a
  streamable mode). Both go through the public stream API only.
- The existing `can_stream` fast path stays for non-streaming inputs.

### 3.7 Public API (append-only ABI)

Add to `src/include/leptris.h`; capability bit
`LEPTRIS_CAP_XSLT_STREAMING = 1ULL << 26` (`core.c`, `test_capabilities`):

```c
typedef size_t (*LeptrisXsltSinkWrite)(void* user_data,
                                       const char* data, size_t len);
typedef struct LeptrisXsltOutputStream {
    LeptrisXsltSinkWrite write;   /* required; returns bytes written */
    void* user_data;
} LeptrisXsltOutputStream;
typedef struct LeptrisXsltStreamOptions {
    size_t struct_size;           /* append-only convention */
    unsigned flags;               /* bit0 = require_streamable */
    size_t output_chunk;          /* 0 = 64 KiB */
    size_t capture_limit;         /* 0 = 1 MiB (grounded captures) */
} LeptrisXsltStreamOptions;

LEPTRIS_API LeptrisStatus leptris_xslt_check_streamable(
    LeptrisXslt xslt, char* errbuf, size_t errcap);
LEPTRIS_API LeptrisStatus leptris_xslt_apply_stream(
    LeptrisXslt xslt, const char* xml, size_t len,
    const LeptrisXsltOutputStream* out,
    const LeptrisXsltStreamOptions* opts,
    char* errbuf, size_t errcap);
LEPTRIS_API LeptrisStatus leptris_xslt_apply_stream_file(
    LeptrisXslt xslt, const char* path,
    const LeptrisXsltOutputStream* out,
    const LeptrisXsltStreamOptions* opts,
    char* errbuf, size_t errcap);
```

`leptris_xslt_parse`/`leptris_xslt_apply` semantics unchanged. `errbuf`
receives `"XTSE3430: <reason> at <instruction>"` or a dynamic `XTDE*`.

### 3.8 Error codes

| Code | When |
|---|---|
| `XTSE0020` | conflicting/unknown `xsl:mode` attributes |
| `XTSE0010` | bad `xsl:accumulator`/`xsl:accumulator-rule` declaration |
| `XTSE3430` | streamability/grounded violation in a streamable mode |
| `XTDE3340/3350/3360/3362/3400` | existing accumulator errors (shared with tree path) |
| dynamic stream errors | capture-budget overflow, `on-no-match="fail"` — exact `XTDE*` from spec in S3 |

## 4. Phased implementation plan (one PR each)

- **S0 — mode declarations.** `XsltModeDecl`; parse named + unnamed
  `xsl:mode` (`name`, `streamable`, `on-no-match`, `use-accumulators`,
  `typed`); validate `xsl:template/@mode`; per-mode `on-no-match`;
  `XTSE0020`. Tests `test/xslt/test_xslt_mode.cpp`; no change for 1.0
  sheets.
- **S1 — accumulators complete (tree path).** Sequence-constructor bodies
  (initial-value + rule content), per-mode `use-accumulators` via
  `XsltModeDecl`, accumulator fns in named modes. Adopt `decl/accumulator`
  non-streaming cases.
- **S2 — grounded checker.** `xslt_grounded.c` + AST walker + unit tests
  (accepts/rejects); `leptris_xslt_check_streamable`; capability bit.
- **S3 — streamed walker + output.** `xslt_stream.c` over pull events:
  template dispatch, for-each/apply-templates child axis, grounded
  value-of, conditionals, literal result elements + AVTs, deep copy,
  chunked XML output, `apply_stream[_file]`; unit tests + memory
  benchmark (100 MB streamed input peak RSS < ~8 MB vs DOM hundreds MB).
- **S4 — streaming accumulators.** Event-driven state machine,
  before/after snapshots, per-mode use-accumulators, content-body rules;
  adopt `decl/accumulator` `*s` streaming environments.
- **S5 — serializer completeness + CLI.** HTML/text output, indent,
  chunked encoding transcode, cdata/character maps where streamable;
  `leptris xslt --stream` (`--stream-strict`).
- **S6 — conformance runner + suite (SHIPPED).** Pin-based catalog
  runner (`test/xslt30/test_xslt30.cpp`, modelled on
  `test/qt4/test_qt4.cpp`) with the per-set exact gate (`red == 0`,
  `adopted == expected_adopted`). The upstream saxon-xslt30tests
  corpus is **not public on GitHub** (`saxon-xslt30tests` repository
  not found) and is not available on the build machines, so the corpus
  is **self-hosted and spec-derived**: `test/xslt30/` carries
  **150 cases** across six sets — `stream-modes` 31,
  `stream-walker` 29, `stream-accumulators` 19, `serializer` 19,
  `schema-aware` 40, `tree-stream-parity` 12 — all 150 adopted,
  0 named-excluded, 0 red. `test/xslt30/PIN` and
  `test/xslt30/README.md` record the provenance, catalog format and
  the full adoption table. Engine defects surfaced and fixed while
  authoring the corpus: XSLT 3.0's default `on-no-match` was
  `shallow-copy` instead of the spec's `text-only-copy`; the streamed
  walker did not dispatch templates to text/comment/PI nodes and
  `node()` steps never matched element children; `xsl:value-of`
  content bodies were not compiled or executed on either path; stream
  execution initialised the exec by running the root template against
  a placeholder document (double side effects / premature
  `xsl:message terminate`); and `typeswitch` arms matched empty
  sequences for exact-one schema kind tests.

## 5. Test and conformance plan

- Unit tests: `test/xslt/test_xslt_stream.cpp` (+ `test_xslt_mode.cpp`),
  wire via `leptris_add_test`. Cover mode table, grounded accepts/rejects
  with codes, streamed output byte-equality vs tree path on small docs,
  deep-copy, AVTs, for-each/apply-templates, accumulator before/after
  (stream vs tree-fold equality), memory bound, sink chunking, errors.
- Suite: vendored `test/xslt30/` subset, `PIN` + README adoption table,
  catalog-driven runner (`LEPTRIS_XSLT30_DIR`, report mode).
- Memory bound (S6): `test/xslt/test_xslt_streaming_memory.cpp` streams
  a generated 32 MiB source file (136,261 records) with a counting
  accumulator through `leptris_xslt_apply_stream_file` and measures
  peak RSS via `getrusage`: delta ~4.7 MB (asserted < 16 MB and
  < input/2) in ~0.5 s, versus ~153 MB for the one-shot DOM path on
  the same file. The spec skips under Debug, ASAN/TSAN and Windows.
- Regression gates each slice: `test/xslt` libxslt suite (205/205),
  XsltFull, `test_xpath`/`test_xpath_conf`/`test_qt3`/`test_xquery`/
  `test_xpath40`, `test_xsd11_conformance` **2211/2211**, ASAN/LSan,
  `test_abi`/`test_descriptor`/`test_capabilities`.

## 6. Risks and open questions

- **Grounded checker accuracy**: conservative rules may reject what Saxon
  accepts; report the exact construct, grow the subset along the S6
  scoreboard rather than by guessing.
- **Pull parser metadata**: confirm it exposes namespace URI/prefix per
  element and attribute (or build the stream node over the SAX push
  handler) for namespace-aware template matching.
- **Predicates in streamed patterns** needing children (`item[@id='x']`)
  rely on the capture buffer — bounded by `capture_limit`, but large
  captures silently cost O(size); expose a stats counter.
- **Accumulator state as arbitrary sequences/nodes**: snapshots are
  deep-copied per depth (O(depth × state)); cap and report clearly.
- **Exact dynamic error codes** (capture overflow, `on-no-match="fail"`)
  must be read from XSLT 3.0 §6.7/§19 in the S3/S4 PRs, not guessed.
- **Do not regress #682**: the `can_stream` gate (`version_major < 3`)
  stays for the non-streaming path; the new walker runs only when the
  mode declares `streamable="yes"` (or `require_streamable` is set).

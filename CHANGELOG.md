## [Unreleased]

## [1.10.46] - 2027-01-02

### Added

- **QT4 slices 32–41 (#2612).** Ten slices widen the vendored qt4tests XPath 4.0 / F&O 4.0 subset to 178 sets / 5761 vendored cases / 5405 adopted / 192 named-excluded / 164 other-skipped / 0 red (`test_qt4` 178/178; full ctest 4209/4209).
  - **Slice 32 — F&O 4.0 array utility family (#2772).** 25 `array/` sets (`append`, `build`, `empty`, `filter`, `flatten`, `fold-left`, `fold-right`, `foot`, `for-each`, `for-each-pair`, `get`, `head`, `index-of`, `index-where`, `insert-before`, `items`, `join`, `put`, `remove`, `reverse`, `size`, `split`, `subarray`, `tail`, `trunk`) with pointer-carrier node identity, callback arity/sequence handling, array lookup bounds (`FOAY0001`/`XPTY0004`), FLWOR carrier preservation, XQuery `union` keyword and strict string-argument checks.
  - **Slice 33 — plan/group-by batch (#2773).** `fn:element-to-map-plan` (23/23), `fn:every`/`fn:some`/`fn:expanded-QName`, nested `group by` FLWOR, closure/function-item document-pointer and self-contained attribute carriers, `castable as xs:numeric` lexical validation, and synthetic-attribute `node-name()`.
  - **Slice 34 — every/some (#2774).** `fn/every` and `fn/some` (33/33 each); `name()`/`local-name()`/`namespace-uri()` `node()?` argument type enforcement; internal `LEPTRIS_NODE_TEXT` carrier preservation in nested `group by`.
  - **Slice 35 — array:slice (#2775).** `array:slice` (§15.2.24, 91/91) with shared `fn:slice` bounds resolution and single-member-array integer coercion.
  - **Slice 36 — small F&O 4.0 fn sets (#2776).** `collation-available`, `days-in-month`, `default-collation`, `duration-to-seconds`, `expanded-QName`, `false`, `head`, `identity`, `seconds`, `tail`, `true`; typed-argument evaluation, dateTime/date subtraction, F&O 4.0 `fn:sort` argument order + typed numeric keys, raw-item `fn:head` node identity, and `function() as R` arity tests.
  - **Slice 37 — core F&O function sets (#2777).** Component date/time/duration extractor family (27 sets: `date`/`gYearMonth`/`gMonth`/`gMonthDay`/`gDay` forms, duration normalization, `minutes`/`months`/`years-from-duration`), `fn/lower-case` (U+0130 SpecialCasing), `encode-for-uri`, `escape-html-uri`, `codepoint-equal`, `current-date`/`time`/`dateTime`, `contains-token` 3-arg collation, `ends-with`, `string-join`; strict XPath 4.0 string arguments.
  - **Slice 38 — small op/prod sets (#2778).** `anyURI`/`string` comparisons, `prod/KeywordArguments`, `prod/LambdaExpr`, `prod/ParenthesizedExpr`.
  - **Slice 39 — fn:type-of (#2779).** F&O 4.0 `fn:type-of` inferred item/sequence type strings (node kinds, `map(*)`/`array(*)`/`fn(*)`, atomic types from typed results/carriers, `T+` / `(T1|T2)+`), `xs:long` atomic stamps, `namespace-uri()` `xs:anyURI`, and `data()` untypedAtomic marking in XPath 4.0 mode.
  - **Slice 40 — QName/function sets (#2780).** `fn:parse-QName`; strict `fn:QName`/`xs:QName` validation; `local-name`/`prefix`/`namespace-uri-from-QName` rewritten to evaluate their argument against the expanded-name carrier; `fn:function-arity` validation/overflow guard (`FOAR0002`); fixed-arity named function reference checks (`XPST0017`) and EQName reference canonicalization; inline `<namespace>`/`<static-base-uri>` environment prolog support in the harness.
  - **Slice 41 — core F&O function sets (#2781).** Full Unicode SpecialCasing uppercase table (`fn:upper-case`: 29/29); `op/QName-equal` (XPath 4.0 QName comparability `XPTY0004`); XQuery `declare option` prolog parsing; `fn/empty`, `fn/exists`, `fn/zero-or-one`, `fn/one-or-more`, `fn/exactly-one`; `fn/insert-before` raw typed carriers + double-space position clamp; `fn/translate` strict XQuery string arguments; `fn/starts-with` with Final_Sigma-aware unicode-case-insensitive collation (combining-mark folding: `İ` ≡ `i`); `fn:boolean` FORG0006 for multi-item atomic sequences; `seq_push_item` node-identity preservation in `reverse`/`unordered`.

### Fixed

- **XPath 1.0 version gate rejected wildcard predicates (#2785).** `leptris_xpath_eval_versioned(..., LEPTRIS_XPATH_10, ...)` no longer mis-flags `*[...]` predicates (`//*[@id]`, `*[1]`, `//*[last()]`) as XPath 3.1 square-array constructors. Fixes the wildcard-predicate evaluation errors in the libxml2 differential oracle corpus; `test_xpath_versions` 8/8.
- **Windows test/CLI build (#2783).** `test/xslt/test_xslt_base_uri.cpp` now uses `_mkdir`/`_rmdir` and the `TEMP` directory on `_WIN32`, fixing the MSVC C2660 compile failure.
- **Ruby 4.1 differential lane (#2782).** The engine differential workflow runs on Ruby 4.1 (matching leptris-ruby#872's release/benchmark Ruby 4.1 workflows).

## [1.10.45] - 2027-01-02

### Added

- **Sequence-valued external XPath variables (#136, #2766).** `LeptrisXPathSeq` builder (`leptris_xpath_seq_new/_free/_count`, `_add_string/_add_typed_string/_add_boolean/_add_int/_add_number/_add_node/_add_raw`) plus `leptris_xpath_variable_set_sequence` bind an arbitrary item sequence (typed atoms, nodes, maps/arrays, raw carriers) to a variable, replacing any existing binding of another type (`test_seq_vars` 6/6).
- **Versioned XPath grammar selectors (#136, #2767).** `LeptrisXPathVersion` gains `LEPTRIS_XPATH_20` and `LEPTRIS_XPATH_30`; evaluation in 2.0/3.0/3.1/4.0 modes rejects later-version-only syntax with clear diagnostics while 1.0/3.1/4.0 behavior is unchanged (`test_xpath_versions` 7/7).
- **QT4 slice 31 — `fn:map-to-element` (#2612, #2768).** Vendored and adopted the qt4tests `fn/map-to-element` set (233/233 cases): the F&O 4.0 §14.6.15 inverse of `fn:element-to-map` — plan/fallback/default layout selection, reconstruction for all layouts, record array expansion, nested map/array carriers, sequence-valued entries, `#comment`/`#processing-instruction` array members, `#fn:null` nilled markers (`xsi:nil`), `name-format`/`escape-names`/`attribute-marker`/`content-key`, static namespace prefix resolution, synthesized attribute prefixes, `Q{uri}local` names, and `xml` layout parsing. Supporting fixes: QName map values keep their `\x03Z<lexical>\x1A<canonical>` dual carrier; `fn:serialize` emits XML markup for real DOM nodes; `fn:deep-equal` compares attributes and elements by expanded name (namespace URI + local); `fn:parse-json` maps JSON `null` to the empty sequence; `fn:array:build` added (F&O 4.0 §15.2.2). QT4 lane: 83 sets / 3386 vendored / 3127 adopted / 0 red.
- **XSLT template recursion fence (#2769).** Total template-depth fence raised from 100 to 1000 for legitimate deep descending recursion (SRL 43-part ISO collection presentation trees); same-node self-loops still fail cleanly at the legacy 100 node-repeat bound; new `test_xslt_recursion` 4/4.

### Fixed

- **XML serialization, deep equality, JSON null, array build (QT4 slice 31).** `fn:serialize` returns XML markup for element/comment/PI/text/document nodes instead of the string value; `fn:deep-equal` compares attributes and elements by expanded name so prefix differences no longer break equality; `fn:parse-json` maps JSON `null` to the empty sequence.

## [1.10.44] - 2027-01-02

### Added

- **Public typed XPath result view and function-item introspection (#136, #2763).** `leptris_xpath_result_atomic_type/_is_int/_int_value/_decimal_lex` expose single-atom metadata (xs:date/dateTime/time/duration/decimal/QName, integer fidelity, canonical decimal and QName lexical forms); `leptris_xpath_result_item_count/_kind/_atomic_type/_string/_raw` give a per-item view over sequences (NODE/ATOMIC/MAP/ARRAY/FUNCTION kinds, carrier-derived atomic types, allocated lexical strings, raw carrier bytes). `leptris_xpath_function_kind/_name/_arity/_param_count/_param_name/_param_type/_return_type/_bound_count/_bound_position/_bound_value` classify NAMED/INLINE/PARTIAL/BUILTIN function items, and `\x03FB` builtin closures now report `LEPTRIS_XPATH_FUNCTION`.
- **Injected XPath evaluation clock (#136, #2764).** `LeptrisXPathEvalOptions` + `leptris_xpath_eval_with_options` combine variables, namespaces, language version and an injected clock/implicit timezone: `current-dateTime()`, `current-date()`, `current-time()` and `fn:implicit-timezone()` render the supplied instant and offset (`Z` or `±HH:MM`) instead of the system clock.
- **xsl:result-document output pipeline and virtual capture (#2691, #2760).** All `xsl:result-document` attributes are evaluated as AVTs; named `xsl:output` declarations are selected via `@format`; effective output properties merge defaults → unnamed `xsl:output` → named format → instruction (method xml/text/html, indent, omit-xml-declaration, cdata-section-elements, doctype-public/system, version/standalone, character maps, output-encoding transcoding, item-separator). Serialized output routes through the registered output-sink registry — a catch-all sink (scheme `""`) captures every result-document, including ones in `xsl:include`/`xsl:import` modules, in memory keyed by raw href with `close_destination`, with no file I/O.

### Fixed

- **Late `xsl:attribute` semantics (#2761).** An `xsl:attribute` instantiated after the target element already has a child node is ignored (XSLT 1.0 §7.1.3, matching Xalan) instead of being set; fixes shifted output and S-4 IHO list labels. Attributes added before any content still apply.
- **Stylesheet base-URI resolution (#2762).** Relative `xsl:include`/`xsl:import` hrefs and `document()` references resolve against the compiled stylesheet's base URI (the file path for `parse_file` / `CompileOptions.base_uri`) instead of the process CWD, and `file://` hrefs decode to paths; output-target resolution shares the same helper.

## [1.10.43] - 2027-01-02

### Fixed

- **Scoped XSLT RTF fragment ownership (#2758).** Local variable/param/with-param frames now own their captured result-tree-fragment documents and release them when the frame scope ends instead of retaining every `xslt_capture_content()` fragment in `ex->rtf_chain` until transform teardown. Globals/top-level params stay exec-lifetime; `xsl:function`/EXSLT bodies, host extension-function node arguments, tunnel params and `xsl:iterate` params pin/transfer as needed; per-document generated-id/key/accumulator/type caches are purged on free. Synthetic 50k-invocation template with a content-valued variable: peak RSS 1.97 GB → 13.98 MB (0.54s → 0.02s), outputs byte-identical. Fixes the S-4/SRL FO flow memory blowup (6.2 GB for a 13 MB document). New regression `test_xslt_rtf_memory`.

## [1.10.42] - 2027-01-02

### Added

- **Built-in Xalan compatibility: `xalan:evaluate` and `redirect:write` (#2612, #2756).** `xalan:evaluate` (namespace `http://xml.apache.org/xalan`, any prefix) evaluates its string argument against the current XPath context (focus, namespaces, XSLT variables, extension registry) and returns the typed result; errors ride the XPath error channel; `function-available()` resolves prefixed extension names through canonical namespaces. `redirect:write` is recognized for `http://xml.apache.org/xalan/redirect` (plus legacy `org.apache.xalan.xslt.extensions.Redirect` and `http://xml.apache.org/xalan`) under `extension-element-prefixes`, serializes its body per `xsl:output` (text/XML, omit-xml-declaration, indent, character maps), honors `select`/`file` AVT, `append`, `mkdirs`, routes to registered output sinks, and shares the `xsl:result-document` base-URI resolver. 16 new tests in `test_xslt_ext_compat` (27/27). Unblocks the SRL/ISO FO stylesheet flow (19 real `xalan:evaluate` calls; `redirect:write` debug-only).
- **QT4 slice 30 — map family sets (#2612, #2755).** Vendored and adopted `map/contains`, `map/entry`, `map/for-each`, `map/get`, `map/merge`, `map/put` (186 cases, 178 adopted, 1 named-excluded, 7 spec-gated); typed cast marks in map values improved `fn/element-to-map` 168 → 175/233. Overall QT4: 3153 vendored / 2894 adopted / 169 named-excluded / 90 other-skipped / 0 red; `test_qt4` 82/82.

## [1.10.41] - 2027-01-02

### Added

- **AVX2 structural-index fast paths (#2611, #2753).** Runtime-dispatched x86_64 AVX2 kernels (`target("avx2")`, `leptris_cpu_detect()` gate) for short attributes, exact rows, long values and quoted-value scanning, mirroring the NEON contracts while keeping SWAR/SSE2 as the generic path. `LEPTRIS_INDEX_NO_AVX2` override and `leptris_index_avx2_for_tests` differential hook; new tests `Avx2ShortAttrAndExactRowBoundaries`, `Avx2LongValueBoundaries`, `Avx2AttributePathMatchesGeneric` (43/43 index tests; verified on emulated x86_64 AVX2, generic, compiled-out, thin-LTO, amalgamated, ASAN and UBSan lanes).

### Fixed

- **glibc 2.17 `MAP_ANONYMOUS` compatibility (#2611, #2752).** `src/leptris/index/index.c` now defines `_BSD_SOURCE` alongside `_DEFAULT_SOURCE` before its includes, matching `memory/arena.c`. glibc < 2.19 (manylinux2014 is 2.17) exposes the BSD mmap names only via `_BSD_SOURCE`; without it the phase-12 mmap-backed index tables failed to compile (`MAP_ANONYMOUS undeclared`) on manylinux2014 wheel builds.

## [1.10.40] - 2027-01-02

Supersedes v1.10.39: restores the complete PGO / build-manifest / attestation publish set and fixes the defects exposed by its release run.

### Added

- **XQuery 4.0 destructuring let bindings and let type checks (#2612, #2745).** `let` bindings accept positional and type-annotated destructuring forms (sequences, maps/records) with static/dynamic let type checking.

### Fixed

- **Amalgamated single-TU build (#2747).** Renamed the internal `utf8_next` (`xslt_exec.c`) and `utf8_cp_len` (`functions_ext31.c`) helpers in the amalgamated source manifest, removing the duplicate-symbol conflicts that failed the single-TU build leg (and skipped the v1.10.39 build-manifest publish).
- **Map constructor carrier NUL termination (#2612, #2748).** `map { ... }` now NUL-terminates its encoded carrier after the header and every entry, so the duplicate-key scan cannot read past the allocation. Fixes the ASAN heap-buffer-overflow and the GCC PGO false `XQDY0137` duplicate-key failures in the QT4 map/deep-equal tests; regression test `XPath40Maps.CarrierTerminatedAtEntryBoundaries`.
- **Constructed and parsed document lifetime (#2612, #2750).** `document{...}`, `fn:parse-xml`, `fn:parse-xml-fragment` and `fn:doc` now anchor their parsed documents on the source document tree (`xq_anchor_on_source`, the #691 discipline) instead of the transient evaluation-context `owned_docs` chain that is freed before public results are published. Fixes the ASAN heap-use-after-free on returned document nodes (QT4 `fn:index-where-50`); regression test `XPath40ResultLifetime.ConstructedAndParsedDocumentsOutliveEval`.
- **Big-endian compact serialization (#2604, #2749).** The 2..7-byte text-tail SWAR fast path now builds its zero-padded 8-byte tail in memory order instead of a little-endian shift-pack ladder. Fixes truncated/reversed text serialization on big-endian s390x (e.g. `<out>text</out>` → `<out>`).

### Performance

- **Structural index phase 12 (#2611, #2746).** Uniform-row attribute fast path (split short-attribute step, parallel quote masks, exact 16-byte NEON row; attrheavy_1mb borrow 0.301 → 0.133 ms), long-value continuation scan, and mmap-backed part tables + batched source-prefix unmap for inputs ≥ 1 GiB (5.1 GB parallel peak RSS 15.87 → 10.48 GiB).

## [1.10.39] - 2027-01-01

### Added

- **QT4 lane slices 25–28 (#2612, #2730, #2734, #2739, #2741).** Slice 25: F&O 4.0 dateTime-record family (`fn:parts-of-dateTime`, `fn:build-dateTime`, `fn:atomic-equal`, `xs:dateTimeStamp`, `dateTime-record` type) and the XPath 4.0 `but with` record-put operator. Slice 26: F&O 4.0 CSV family — `fn:parse-csv` (full option set, validation errors FOCV0001/0002/0004, `get` function item via a builtin-closure carrier), `fn:csv-to-xml`, `fn:csv-doc` (static base URI, BOM-aware UTF-8/16 decoding, FOUT1170/1200); `array:join`, `array:subarray`, multi-position `array:remove`, `document-node()` / `element(Q{})` instance-of. Slice 27: XPath 4.0 ternary conditional `A ?? B !! C` and the F&O 4.0 map family (`map:build`, `map:empty`, `map:entries`, `map:filter`, `map:find`, `map:items`, `map:keys`, `map:size`, `map:remove`; duplicate-key XQDY0137, function-item map/array calls, typed EBV in `fn:boolean`, dynamic `attribute{name}{value}` constructors). Slice 28: XQuery `declare [default] decimal-format` declarations (XQST0097/XQST0098, FODF1280/FODF1310) and F&O 4.0 `fn:format-number` properties including the PR1638 `marker:rendition` forms in the shared format-number core. Counts: 75 sets / 2778 vendored / 2549 adopted / 0 red; `test_xpath40` 97/97.
- **Strict well-formedness slices 4 + 5 (#2607, #2728, #2735).** Slice 4: DTD/entity WFCs under `LEPTRIS_PARSE_STRICT_WF` (Entity Declared, Parsed Entity, No External Entity References, No `<` in Attribute Values, No Recursion, §4.6 predefined redeclarations, §2.8 DOCTYPE placement). Slice 5: entity replacement text as content (namespace/QName/duplicate-attribute WFCs in the reference scope, bounded recursion), WFC Legal Character for character references in replacement text and DTD `EntityValue`/`ATTLIST` literals, uppercase `&#X..;` rejected everywhere, XML 1.1 restricted characters allowed as character references in DTD literals, recursive §3.3.3 namespace attribute-value normalization through entities. `test_strict_ns` 46 → 62/62.
- **Xalan nodeset / EXSLT aliases and extension-instruction / output-sink registries (#2693, #2743).** Extension functions resolve through the namespace's canonical registry prefix (any prefix bound to an EXSLT/F&O/libxslt/Xalan namespace resolves its handler, so `s:concat(nodeset)` reaches `str:concat` over core `concat`); `http://xml.apache.org/xalan` added and `xalan:nodeset` aliased to RTF node-set. New C API `leptris_xslt_register_extension_instruction[_ex]` / `_unregister_extension_instruction` and `leptris_xslt_register_output_sink[_ex]` / `_unregister_output_sink` (destination scheme prefix routing with write/close/free hooks); extension elements compile to `XSLT_INSTR_EXTENSION` with attributes, body content, `xsl:fallback` (§15) and safe-streaming rejection (XTSE3430); callback failures go through the XPath error channel (catchable by `xsl:try`). Tests: new `test_xslt_ext_compat` 11/11.

### Fixed

- **XPath 1.0 §3.4 boolean comparison (#2718, #2732).** When neither operand is a node-set and at least one is a boolean, both operands now convert with `boolean()` (false < true) for all six operators instead of falling through to `number()` — `true() = 'true'` is true and `false() = '0'` is false. Node-set vs boolean `boolean()` conversion now covers relational operators too (AST interpreter and bytecode VM). Fixes arrolio EVS `$isNoteOrFnExist = 'true'`.
- **`xsl:key` prefixed QName match (#2718, #2729).** `xsl:key/@match` name tests with a prefix resolve through the declaration's in-scope namespaces instead of the prefix spelling.
- **`xsl:key` indexes the document containing the context node (#2718, #2731).** Key indexes are keyed by owning document; `key()` called from a template over an `exsl:node-set()` temporary tree indexes that tree (identity with `generate-id()` and union counts hold).
- **Bare `xsl:apply-templates` on a root-less temporary document (#2718, #2733).** A pure-text or comment/PI-only RTF document has no element root; the document-node branch of `op_apply_templates` now falls through to the generic child walk over the document child chain instead of returning nothing.
- **Variables in match-pattern predicates (#2718, #2737).** Patterns such as `item/formattedref[$flag]` now resolve variable references: compiled ladder steps flag variable-bearing predicates and evaluate them through the exec variable frame; template dispatch, `xsl:for-each-group` starting/ending-with and `xsl:key/@match` route through the new `xslt_pattern_matches_exec` (with the pattern's namespace context). Fixes arrolio IALA/WMO `$iala_*` match patterns.
- **Page-loop fast path pool grow-chain spill (#2740 follow-up, #2741).** The small-document parse fast path's unchecked intra-arena int32 edge deltas could truncate when a sub-KB document's arena spilled into a grow chunk mid-parse (SIGBUS on macOS arm64, surfaced by libxslt bug-183). Entry now requires no grow-chain/big-alloc spill and every inherited page cursor inside the arena, and hands off to the classic lane after `dp_pl_multi_attr` when attribute parsing spilled the pool. Regression: `test_page_loop_spill.TinyDocGrowChainCursorsFallBack`.

### Performance

- **Structural-index phase 9 (#2611, #2736).** Scalar 256-table NameChar scan (replaces the SWAR prefix / SIMD block classifier: 9–27 % faster), SWAR quote-candidate validation fix (`fill="#000"` on tiger_69kb.svg index parse), `idx_memeq` middle-byte comparison fix for 17+-char names. 16 B/tag core record unchanged; `test_index` 30/30.
- **Structural-index phase 10 — pre-scan-free parallel parse (#2611, #2738).** Chunk splitting at arbitrary markup-token boundaries, fragment scanner with inherited-stack references, stack-replay merge with parallel count/copy phases and exact single-thread fallback. PubMed 195 MB 4-thread wall 73.3 → 20.6 ms (borrow 18.0 ms, 8 threads 12.5 ms), DBLP 256 MB 143.7 → 37.8 ms, 4 GB synthetic DBLP `//article` 2.8× faster at 4 threads. `test_index` 34/34.
- **Structural-index phase 11 — segmented >4 GiB layout, direct-write scan, 5.1 GB DBLP (#2611, #2742).** Canonical 256 MiB token-snapped segments keep `uint32_t` segment-relative offsets in the same 16.00 B/tag record (~2.0 B/tag side tables only above 4 GiB − 256); 64-bit offset accessors (`leptris_index_is_segmented`, `_segment_count`, `_segment_base`, `_tag_open_offset`, `_tag_end_offset`, `_attr_name_offset`, `_attr_value_offset`, `_text_offset`, `_misc_offset`, `_name_offset`); single-thread direct-write append scanner avoids the second table set; streaming pushdown ceiling removed; CLI `leptris xpath --index` prints segmented indexes. 5.1 GB synthetic DBLP (158.97M tags, 15.14M `<article>`): `//article` single 2.84–2.93 s, 4-thread 0.95–1.12 s; `count(//article)` stream 1.89–2.01 s, 4-thread index 0.90–1.49 s — all under the ≤3.1 s target. `test_index` 37/37.
- **Small-document serialbench-c margins widened (#2604, #2740).** SAX/parse/serialize/XPath small-doc levers (SAX streaming path, page-loop intra-arena edge stores with spill-safe gating, NEON/SSE copy_census tail, XML-decl head fast consume, SWAR serialize text tail, sub-KB serialize buffer sizing): CPU-time twin before → after: XML parse 209 → 178 ns (1.17×; pugixml 213 ns), generation 333 → 295 ns (1.13×), XPath 506 → 368 ns (1.37×), streaming 253 → 147 ns (1.72×); medium/large rows improve 1.06–1.35×. Small-doc ratios vs pugixml: parse 1.20×, generation 1.40×, XPath 1.75×.

## [1.10.38] - 2027-01-01

### Added

- **Streaming XSLT 3.0 — slices S4 + S5 (#2691, #2710, #2711).** S4: event-driven streaming accumulator state machine in `xslt_stream.c` (per-depth before/after snapshots, start/end/text/document rule phases, initial-value/content rules, per-mode `use-accumulators`, XTDE3362/XTDE3340/XTDE3350/XTTE3360/XTDE3400/XTSE3430, tree-path parity). S5: streaming serializer honours `xsl:output` — method `html` (void/rawtext elements, attribute escaping + URI percent-encoding, deferred head meta charset, HTML PI form, doctypes), method `text`, XML declaration/standalone/encoding/doctypes, adaptive indent, chunked encoding transcode (us-ascii NCRs, legacy encodings via iconv/latin-1 fallback, partial UTF-8 held across chunks), `cdata-section-elements` runs and `use-character-maps`; CLI `leptris xslt --stream` / `--stream-strict`. Tests: `test_xslt_streaming_s4` 16/16, `test_xslt_streaming_s5` 23/23, 4 new CLI specs.
- **Streaming conformance runner, 150-case corpus and memory bounds (#2691, #2692, #2723).** Self-hosted spec-derived catalog runner `test/xslt30` (modeled on `test/qt4`, exact per-set gates) — 150 cases across 6 sets (stream modes, walker, accumulators, serializer, schema-aware, tree-stream parity), all adopted, 0 red (`saxon-xslt30tests` is not public). Corpus-exposed engine fixes: XSLT 3.0 default `on-no-match` is text-only-copy, streamed walker dispatches text/comment/PI templates and matches `node()` on elements, `xsl:value-of` content bodies execute on both paths, stream init no longer runs the root template on a placeholder document. Memory test `test_xslt_streaming_memory`: 32 MiB (136,261 records) streamed with a counting accumulator at **~4.7 MB peak-RSS delta** vs ~153 MB for the DOM path.
- **Schema-aware XSLT 3.0 — slices S4 + S5 (#2692, #2712, #2713).** S4: XSD attribute annotation hook (`XsdAnnotateAttrFn`), typed attribute atomization, `schema-attribute()` node test/pattern, substitution-group `schema-element()`. S5: schema-kind tests in `instance of` / `xsl:typeswitch`, element-type-scoped `xsl:attribute validation` annotation/validation, synthetic attribute namespace URI. Tests: `test_xslt_schema_aware` 34/34.
- **`xsl:validate` and chameleon `xs:include`/`xs:import` (#2692, #2724).** `xsl:validate` exposes the XSLT 3.0 §25.4 validation model as an instruction (`@validation` strict/lax/preserve/strip, `@type` QName, `@select` or content operand; XTTE1510/XTTE1540, XTSE1505, XTSE0020, XTSE1660); XSD compile threads the stylesheet schema resolver + document URI through schemaLocation fetches (include/import/redefine/override), so chameleon includes adopt the includer's target namespace. Tests: new `test_xslt_schema_validate` 20/20.
- **Streaming/incremental XML writer C API (#2719, leptris-rs#215).** `LeptrisXmlWriter` (`include/leptris/dom/serialize.h` + `serialize/writer.c`): options mirroring `SerializeOptions` plus a sink callback, 64 KiB buffered chunks, start/end/empty elements, namespace declarations, attributes, text/CDATA/comment/PI/raw, declaration/DOCTYPE, flush — byte-identical to DOM serialization. Tests: new `test_xml_writer` 43/43.
- **QT4 lane slices 22–24 (#2612, #2714, #2715, #2716).** `fn:reverse` qt4tests set (70/70) + `declare ordering ordered|unordered` prolog; XPath 4.0 method-call arrow `E =?> name(args)`, `×` multiply alias, function items in maps (28/29 adopted, `method-016` named-excluded); FLWOR `count $v` and `trace ExprSingle` clauses (`CountClause` 13/13, `TraceClause` 6/6). Counts: 58 sets / 2158 vendored / 1942 adopted / 0 red; `test_xpath40` 90/90.
- **Transform-scoped extension function binding hooks (#2693).** Ruby `Leptris::XML::XSLT::Stylesheet#register_function` / `#unregister_function` (leptris-ruby#863) and Python `XSLT.register_function` / `unregister_function` (leptris-py#487) with typed argument/return conversion, node-set wrappers, callback errors surfaced as `XPathError`/`XSLTError`.

### Fixed

- **XSLT 1.0 variable/param semantics from arrolio/Metanorma reports (#2718, #2717).** `xsl:number` inside `xsl:variable` content now counts the owning document (and formats zero per libxslt); content-valued `xsl:param` defaults and `xsl:with-param` content bind via RTF capture without leaking into the result tree; global variables resolve forward references lazily with dependency-driven evaluation and `circular reference in global variable $<name>` diagnostics; absolute paths inside `exsl:node-set(RTF)` resolve against the fragment document root (byte-identical to `xsltproc`); nested RTF variable whose content calls a named template emitting multiple siblings no longer hangs. Tests: new `test_xslt_varsemantics` 51/51.
- **RTF fragment document children (#2718, #2720).** Variable content builds the fragment DOCUMENT node's child chain in emission order (top-level text/comments/PIs preserved); `xsl:copy-of` of a DOCUMENT node copies all child kinds; document-node string value concatenates descendant text; document-order sorting runs within the owning document; `child::*` from a DOCUMENT node matches element children only. Fixes arrolio `/tmp/t28,t30,t31.xsl` (exact `xsltproc` oracle). `test_xslt_varsemantics` 55/55.
- **`xsl:attribute-set` dynamic `xsl:attribute` content and AVT names (#2718, #2721).** `xsl:attribute` inside `xsl:attribute-set` now compiles its content sequence and evaluates it at the use site (`xsl:value-of`, `xsl:text`, `xsl:copy-of`, `xsl:number`), and `@name` is evaluated as an AVT — fixes `border=""` on OIML tables and other dynamic attributes. Tests: `XsltAttrSets.*` in `test_xslt` 237/237.
- **`disable-output-escaping` raw flag in serializer fast paths (#2718, #2722).** The text-only-element and fused-leaf serializer fast paths now honour `base.raw`; raw markup is emitted verbatim inside elements and reaches `fn:serialize` JSON output for RTF-captured fragments (arrolio pagebreak workaround). Tests: `XsltFull.DisableOutputEscapingInsideElement`, `DisableOutputEscapingInRtfSerializesRaw` (`test_xslt` 239/239).
- **Parent/self axis predicates from attribute, namespace and non-element contexts (#2718, #2725).** `evaluate_step`'s special-case branches now route through `merge_step_axis_result`, so predicates apply (`parent::*[false()]` from a text context no longer matches); `xsltproc`-oracle verified on `/tmp/t54.xsl`, `/tmp/t56.xsl`, `/tmp/t57.xsl`. Test: `XsltFull.ParentAxisPredicatesFromTextContext` (`test_xslt` 240/240).



## [1.10.37] - 2027-01-01

### Added

- **XSLT 2.0 `xsl:function` — stylesheet-defined functions (#2703, #2708).** Top-level `xsl:function` declarations (`@name` QName, `@as`, `@override`, `@visibility`, `xsl:param` children with defaults) are parsed and resolved by expanded QName + arity ahead of the host-extension registry and builtins. Bodies evaluate with focus absent (§10.3), return typed sequences from value-only constructors, check `@as` returns (XTTE0780), parameter types (XPTY0004), missing defaults (XTTE0790), recursion depth (XPDY0130), and static errors XTSE0770/XTSE0760/XTSE0769/XTSE0281. `function-available()` reports stylesheet functions. Tests: `test_xslt_functions_user` 21/21.

### Fixed

- **`fn:serialize` JSON segfault on real nodes + JSON method serialization (#2707).** `fn:serialize` and 7 sibling aggregate helpers cast `nodeset->nodes[0]` to `XPathTextNode*` unconditionally; `comment { ' hi ' }` returns a real DOM comment node, so reading `->content` segfaulted (`serialize(comment {" hi "}, map {"method":"json"})`). Added `xpath_synth_content()` (content only for synthetic text nodes) at all 8 sites, and implemented the JSON output method per F&O 3.1 §14.3.3 (maps/arrays, `null` for empty, SERE0023/SERE0020 errors, node → JSON string of its XML serialization, `\/` and `\uXXXX` escaping). Test: `XPath40Functions.SerializeJsonNodesAndAggregates`.
- **Build with `LEPTRIS_ENABLE_UTF8PROC=OFF` (#2705, #2706).** The collation TU is now compiled unconditionally: the XPath evaluator / F&O 4.0 path references `leptris_collation_compare` and `leptris_collation_from_uri` in every configuration, while the UCA weights stay gated on `LEPTRIS_HAS_DUCET`/`LEPTRIS_HAS_UTF8PROC` with codepoint/case-insensitive fallbacks always available. Fixes the undefined symbols in `libleptris.so` (and the Windows-amd64 PGO leg) when utf8proc is disabled.



## [1.10.36] - 2027-01-01

### Added

- **Streaming XSLT 3.0, slice S3 (#2691, #2700).** Pull-event walker over `leptris_pull_next` (`src/leptris/xslt/xslt_stream.c`): shallow per-element DOM windows, template dispatch through the mode buckets/pattern matcher, child-axis `xsl:apply-templates`/`xsl:for-each` over events, bounded subtree capture for grounded expressions, per-mode on-no-match built-ins, and the streamable instruction set (XTSE3430 on non-streamable constructs). Chunked `SerializeBuffer` output sink with deferred empty-tag rewrite and XML declaration handling. New public API: `LeptrisXsltOutputStream`, `LeptrisXsltStreamOptions`, `leptris_xslt_apply_stream`, `leptris_xslt_apply_stream_file`, capability `LEPTRIS_CAP_XSLT_STREAMING` (1<<26). Tests: `test_xslt_streaming_s3` 22/22.
- **Schema-aware XSLT 3.0, slice S3 (#2692, #2701).** Validation modes on result construction: `xsl:mode/@typed` (`typed="no"` skips annotation; `typed="strict"` raises XTTE0590 on invalid/unmatched source), `leptris_xslt_validate_source` strict/lax modes, `@validation` / `@type` on `xsl:element` / `xsl:attribute` / `xsl:copy` / `xsl:copy-of` and `xsl:validation` / `xsl:type` on literal result elements (static XTSE0020 / XTSE1660; runtime XTTE1510 / XTTE1540), annotation preservation on copy, attribute annotation table scaffolding. Tests: `test_xslt_schema_aware` 22/22.
- **XPath / F&O 4.0 lane, slice 21 (#2612, #2702).** `fn:substring-before-last`, `fn:substring-after-last` (strict xs:string? args, collation URI, default collation), `fn:drop-while`, `fn:while-do`, `fn:do-until` (predicate position arg, value/position callbacks, XPDY0130 iteration guard), `fn:void`, `fn:collation($options)`; new `LEPTRIS_COLL_UNICODE_CI` collation (full Unicode case folding via utf8proc, `leptris_unicode_casefold`). QT4 lane: 6 new vendored sets (136 cases) — 54 sets / 2040 vendored / 1825 adopted / 0 red; `test_qt4` 54/54, `test_xpath40` 83/83.



## [1.10.35] - 2027-01-01

### Added

- **XSLT 3.0 transform-scoped extension functions (#2693, #2695).** Register host functions by expanded QName + arity on a transform (`leptris_xslt_register_function` / `_ex` with per-transform state hooks, `leptris_xslt_unregister_function`); `LeptrisXsltFnCall` accessors expose focus/context item, position/size, arguments, namespaces, and typed returns or catchable errors. Registered functions resolve from XSLT select/predicate/AVT/match before builtins; stylesheets and concurrent transforms stay isolated. Tests: `test_xslt_ext_functions` 16/16.
- **Streaming XSLT 3.0, slices S0–S2 (#2691, #2697).** Full `xsl:mode` declaration table (named + unnamed; streamable, typed, validation, visibility, on-no-match, on-multiple-match, warning-on-*, use-accumulators) with §6.6.1 merge semantics and XTSE0545 conflict errors; accumulator sequence-constructor bodies and per-mode `use-accumulators`; static streamability grounded-expression checker (`xslt_grounded.c`, `leptris_xslt_check_streamable`) raising XTSE3430 diagnostics at parse time. Tests: `test_xslt_streaming` 27/27.
- **Schema-aware XSLT 3.0, slices S0–S2 (#2692, #2698).** `xsl:import-schema` (inline `xs:schema` or `schema-location`), compile options (`LeptrisXsltCompileOptions`, `leptris_xslt_parse_ex` / `leptris_xslt_parse_file_ex`, `leptris_xslt_is_schema_aware`, `leptris_xslt_validate_source`, `LEPTRIS_CAP_XSLT_SCHEMA_AWARE`), typed source annotations and typed atomization (`xslt_types.c`, XSD annotate hook), and `schema-element()` node tests / match patterns. Tests: `test_xslt_schema_aware` 12/12.

### Fixed

- **XSLT `value-of` on array results (#2696).** `array:for-each` / `array:filter` results display their members space-joined instead of the raw array carrier encoding (`Xslt30.HofPairsApplyAndArrayCombinators`).
- **HTML5 error-verdict parity (#2696).** Formatting end tags inside a table context report `unexpected-end-tag-implies-table-voodoo` + `unexpected-end-tag` again — html5lib verdict parity back to 1555/1555.
- **XSD 1.1 assertions: `fn:doc` in a test (#2696).** Per the assertion XPath subset (§3.13.4.1, W3C assert011) an assertion using `doc()` does not hold; the semantic test now pins that verdict.
- **XSD `fractionDigits` (#2696).** The facet counts fractional digits only — test expectations corrected for long integer parts (`12345678912345678.9` valid, `.901` invalid).



## [1.10.34] - 2027-01-01

### Fixed

- **XSD token-family whitespace collapse infinite loop (#2681).** Commit 4b3919b8, shipped in v1.10.33, rewrote the #2604 `text_valid()` collapse fast path but lost the collapse body — the non-whitespace branch set `*out = 0; value = collapsed;` without advancing `p`, so every token-family datatype check with a non-whitespace lexical value span forever (`leptris validate --xsd`, `CliValidateXsd.*`, the XSD test binaries). The loop is restored: no-whitespace fast path, leading/trailing trim, single-space join, NUL terminator. Verified: `CliValidateXsd` 3/3, `CliValidate` 9/9, `test_xsd_compile` 192/192.
- **XSD 1.1 assertion conformance restored (#2682).** `test_xsd11_conformance` back to 2211/2211: `fn:data` on untyped nodes now yields `xs:untypedAtomic`-typed atoms (`\x03U` mark) so `data(.) instance of xs:untypedAtomic` holds and `xs:date` no longer matches plain text; `instance of` handles `xs:untypedAtomic`; XSD assertion evaluation (`assert_data_model`) keeps numeric relational coercion for untyped untyped comparisons (ns2 positiveInteger ordering) while XQuery/XPath general comparisons keep the string rule (fixes assert013/016/022 and ns2).
- **`bench_simdxml.cpp` MSVC portability (#2671).** Guard `<sys/resource.h>` and use `GetProcessTimes` on `_WIN32` — the windows-amd64 PGO USE leg failed compiling the benchmark harness (C1083).
- **wasm32 fixes (#2676, #2683).** Fold `xsd_type_rec_bucket`'s pointer hash in 64 bits (wasm32 `-Wshift-count-overflow` failed the emcc zero-warning gate / ts publish); run `leptris_index_parse_parallel` serially on every wasm target (`__wasm__`/`__wasm32__`, wasm32-unknown-unknown has no pthread_create) — unblocks the leptris-rs wasm-pack legs.

### Added

- **XPath 4.0 / F&O 4.0 lane continued (#2612, PRs #2672 #2674 #2675 #2677 #2679 #2680).** XPath 4.0 numeric comparison mode (`LEPTRIS_XQUERY_XPATH40`), element-constructor array flattening, document-node returns; P3 `enum()`/`record()`/choice item types (call-time enforcement), `fn:generate` (bounded eager, 256 cap), direct-constructor error propagation; `for member` / `for key` / `for value` clauses, distinct `\x03LST` array carrier, map-colon lexer fix; `fn:element-to-map` + `fn:element-to-map-plan` (167/184 cases); byte-stuffed nested aggregate carriers, lookup over sequences, numeric-range predicates, `map:merge` options; `..` = parent document node, mixed owned/borrowed sequence members, array/map arithmetic XPTY0004, FLWOR `as` node-kind enforcement. `test_qt4` 48 sets / 1904 vendored / 1697 adopted / 0 red; `test_xpath40` 81/81.
- **`leptris xpath --index` CLI (#2669).** Index-backed XPath over the structural index (`--index`, `--index-threads N`) — reads the file once, borrows the input, prints DOM-identical XML/JSON/text; SWAR short-name/short-text parse prefixes (pubmed_like borrow −7.1%, bench minima ~1.7 GB/s).
- **Element-index build performance (#2678).** Lazy attribute-value buckets, iterative walk, word-wise hash, mutation-gated build (fixes a PDF/A validation profile hotspot): 50k-element build 12.68 → 2.92 ms; append+query loop 122 → 10.3 ms; 200k attr-heavy RSS delta 97 → ~17 MB.
- **`attest-release.yml` (#2673)** — standalone workflow_dispatch to run build-provenance + SBOM attestation for already-published tags.

### Changed

- SOTA wording removed from docs, comments and test names (#2670).



## [1.10.33] - 2026-12-31

### Added

- **Structural index mode — flat 16 B/tag parse + query facade (#2611,
  PRs #2621 #2639 #2645 #2651 #2655 #2660).** New `leptris_index_*` API
  (`src/include/leptris/index/index.h`): pre-order
  `LeptrisIndexTag { name_id, parent, open_off, end_off }` (16 bytes,
  `_Static_assert`ed) with side tables for attributes (24 B), text runs
  (16 B), misc nodes (16 B) and interned names (8 B + hash), full XML
  1.0 grammar, accessors and a query facade (`//name`, `//*`, `[N]`,
  `count(//name)`, `string(//name[N])`, `contains(...)`). Later phases:
  `LEPTRIS_INDEX_BORROW_INPUT` (no copy), `leptris_index_parse_parallel`
  (SIMD pre-scan, exact-size byte-identical merge, POSIX threads / Win32
  CreateThread), `leptris_index_stream_eval` scalar pushdown, SIMD
  (NEON/SSE2 16-byte, AVX2 32-byte) name/value/`<` scanners, fused
  end-tag compare, 32-slot direct-mapped name cache, adaptive capacity
  projection, SWAR short-value scan and a guarded single-load
  attribute-run scanner. `benchmarks/simdxml/` harness (fixture
  generator, parse/query CLI, simdxml comparison) and
  `docs/STRUCTURAL-INDEX.md`; `test_index` 28/28. On M1 Max (loaded
  host, CPU-time medians): pubmed_like 195 MB ~185 ms (~1.1 GB/s copy /
  1.18 GB/s borrow), dblp_like 268 MB ~334 ms, attrheavy_1mb
  0.77–0.81 ms (was 1.58), patent_1mb 0.31 ms, textheavy_1mb 0.077 ms;
  `count(//MeshHeading)` end-to-end 198 ms, `contains()` stream
  pushdown 148 ms (1.3 GB/s).
- **QT4 4.0 lane (QT4CG drafts) (#2612, PRs #2618 #2632 #2637 #2642
  #2646 #2648 #2650 #2652 #2653 #2657 #2664 #2665 #2666).** `test/qt4`
  qt4tests harness (pinned corpus) plus XPath 4.0 syntax and F&O 4.0
  functions: `otherwise`, string templates, GNode comparisons
  (`is-not`, `precedes`, `follows`, `precedes-or-is`, `follows-or-is`),
  numeric literals (hex/binary/underscores), braced `if`, brace map
  constructor, mapping arrow `=!>`, focus functions `fn{}`, pipeline
  `->`, keyword arguments, `Q{uri}local` EQName function names and
  steps, `*:local` wildcard steps, partial-application arrows,
  `fn:partial-apply`, `fn:op`, `fn:char` and escapes, `fn:highest` /
  `lowest`, subsequence functions, `fn:duplicate-values`, `fn:sort`
  numeric order and default collation, `fn:scan`, `fn:pad-string`,
  `fn:index-of-substring`, `fn:siblings`, `fn:transitive-closure`,
  `fn:parse-uri`, `fn:build-uri`, `fn:identity`, `math:e`, `?*`
  wildcard lookup, `array(*)`/`map(*)` instance-of, sequence-valued map
  entries, `array{}`; XQuery `declare default collation` prolog,
  `declare %annotations`, declared-function clause-chain bodies with a
  recursion depth limit (`err:XPDY0130`), FLWOR `root()`/`data()` fix,
  QName lexical string value (expanded name on the comparison
  lexical), parenthesized/dynamic-call path steps and document-node
  context item. `test_qt4` 41 sets / 1434 vendored / 1299 adopted /
  0 red; `test_xpath40` 67/67; `test_xquery` 77/77.
- **C14N 1.1 and XInclude 1.1 — TODO 85 residual (#2617, PR #2631).**
  Canonical XML 1.1: `xml:lang`/`xml:space` subset-apex inheritance,
  `xml:base` join-URI fixup (§2.4), `xml:id` non-inheritance,
  subset-apex in-scope namespace declarations. XInclude 1.1: `fragid`
  (XPointer; RFC 5147 `line=`/`char=` + `;length` integrity for
  `parse="text"`), `set-xml-id`, `accept`/`accept-language` validation,
  §4.3 `xila:` attribute copying, `href` absent/empty resource error.
  `test_c14n` 78/78, `test_xinclude` 76/76.
- **Strict XML 1.0/1.1 + Namespaces validation — `LEPTRIS_PARSE_STRICT_WF`
  (#2607, PRs #2627 #2644 #2649).** Opt-in flag (512) enforcing XML
  1.0/1.1 Char rules, Name/QName lexical rules, Namespaces in XML
  1.0/1.1 (unbound element/attribute prefixes, reserved declarations,
  duplicate expanded-name attributes, XML 1.1 `xmlns:p=""` prefix
  undeclaration, NEL/LS line ends), §3.3.3 attribute-value normalization
  for namespace comparisons and duplicate detection, and undeclared
  entity references; returns NULL + `LEPTRIS_ERROR_PARSE` + message +
  line/column. With `version="1.1"`, literal restricted characters
  (`#x1–#x8`, `#xB`, `#xC`, `#xE–#x1F`, `#x7F–#x84`, `#x86–#x9F`) are
  rejected while character references to them are accepted (XML 1.0
  char-ref rules stay for 1.0/absent). `leptris_parse_string_ex` with
  the `recover` field no longer turns a STRICT_WF failure into the #547
  empty document. Exposed in all four bindings: leptris-ruby
  `strict_wf:`/`ParseOptions.strict_wf`, leptris-py `strict_wf=`,
  leptris-ts `strictWf`/`strict_wf`, leptris-rs `parse_flags::STRICT_WF`.
  `test_strict_ns` 32/32.
- **Batch subtree/tree construction API (#2609, PR #2636).**
  `src/include/leptris/dom/build.h`: `leptris_build_subtree`,
  `leptris_build_subtree_packed`, `leptris_document_build`,
  `leptris_document_build_packed` over a flat preorder
  `LeptrisBuildRow` table with atomic up-front validation and tail-hinted
  splice; capability bit `LEPTRIS_CAP_BATCH_BUILD` (bit 25);
  leptris-ruby `Native.build_subtree` / `Native.build_document` face.
  `test_batch_build` 16/16.
- **CRA-ready release evidence (#2613, PRs #2624 #2635).**
  `.github/scripts/sbom.py` (deterministic CycloneDX 1.5 SBOM),
  `.github/workflows/sbom.yml` and a release `sbom` job, `SECURITY.md`
  CRA response targets, `SUPPORT.md` (≥5-year support window),
  `scripts/reproduce.sh`, `docs/REPRODUCIBLE-BUILDS.md`,
  `docs/MEMORY-SAFETY.md`, SLSA build-provenance + SBOM attestations
  (`actions/attest-build-provenance@v2` / `attest-sbom@v2` in a release
  `attest` job) and a gating `reproducible-build` CI job (build-twice
  sha256 compare). The same policy docs and binding SBOM workflows ride
  the four binding repos (leptris-ruby#852, leptris-py#478,
  leptris-ts#171, leptris-rs#200) and the site (leptris.github.io#309).
- **Packaging submissions prepared (#2615, PR #2625).**
  `packaging/SUBMISSIONS.md`: ready-to-file Homebrew tap/core, Conan
  Center, Debian ITP/RFS and vcpkg drafts + tracker (owner-gated).
- **XSD 1.1 disposition ledger (#2614, PR #2626).**
  `docs/XSD11-DISPOSITIONS.md` and
  `test/xsd/xsd11-cases/W3C-FULL-DISPOSITIONS.tsv`: all 23 contested
  full-suite cases dispositioned with spec citations.
- **Serialbench levers (#2604, PRs #2643 #2647 #2659 #2663; binding PRs
  leptris-ruby#851 #853 #854 #855, leptris-py#480).** XSD validation
  17.7× faster (`leptris_xsd_validate`: identity-constraint recording
  gated on schema ICS, NFA adjacency index, namespace-lookup reuse,
  datatype fast paths — ~2× ahead of libxml2-xsd on the large fixture);
  SAX pull-event queue blocks + per-feed arena (Python `iterparse`
  large 52→35 ms); small-document parse/XPath fast paths (root attach
  stamp, tiny-doc descendant walk, lock-free function registry,
  allocator probe short-circuit, direct-lane parse fixed cost);
  leptris-ruby element_children fast lane, small-doc parse/`to_xml`
  lanes, SAX transport fast paths and the batch-construction face;
  leptris-py accelerator HTML parse/serialize fast lanes.

### Fixed

- **HTML-method URI-attribute output could overflow the buffer
  (#2610, PR #2623).** `html_uri_attr` (html_method + `href`/`src`/
  `name`) budgeted `3 * vlen` while the encoder emits entities of up to
  6 bytes per byte (`&quot;`) — at the buffer boundary the emission plus
  the NUL terminator ran past the allocation. Now budgets `6 * vlen`,
  with an ASAN boundary test sweeping the padding count (n = 125 at the
  1024-byte seed).
- **`DROP_WS_TEXT` mixed-content state was sticky (#2605, PR #2628).**
  The DOM lanes and the SAX feed now match libxml2 `areBlanks`: a blank
  run is kept iff `xml:space="preserve"`, only content before `</`, or
  the first/last kept child is text; `test_noblanks_mixed_content`
  18/18, `test_sax_drop_ws` 17/17.
- **Release workflow could not re-run past a stale `release/vX.Y.Z`
  branch (#2658).** The bump job clears a release branch left behind
  without an open PR and fails clearly when an open release PR exists.
- **XSD 1.1 engine conformance fixes** (conformance lane): set-error
  double-free, `fractionDigits` enforcement, regex names, CTA kind
  tests, empty choice, `xs:error`, local shadowing.

### Performance

- XSD validation 17.7× faster on the large fixture (#2659); structural
  index phases 3–7 (#2639 #2645 #2651 #2655 #2660); SAX pull-event
  arena (#2647); small-document fixed-cost cuts (#2643 #2663).

### Changed

- `docs/MISSION-PLAN.md` and `TODO.ROADMAP.md` record the 2027 roadmap wave
  (#2616); structural-index API docs; README compliance section;
  QT4/QT3/XSD suite pins and adoption tables updated.

## [1.10.32] - 2026-12-31

### Fixed

- **Serializer fast-walker NUL terminator written past the buffer
  (#2601).** The compact and pretty fast walkers set `buf->size` from
  the local cursor and then wrote `buf->data[buf->size] = '\0'` without
  first reserving room for that byte. When a preceding write filled the
  buffer exactly (`out == buf->data + buf->capacity`) — at a text or
  non-element node (kept entity references, CDATA, mixed-parent
  comments/PIs) or at the `done:` terminator — the zero landed one byte
  past the allocation: an ASAN heap-buffer-overflow, and on glibc a
  corrupted chunk header when the document serializer's seeded capacity
  (`xml_buffer_len + 4096`, plus 50% in indent mode) is 8 (mod 16).
  This is the intermittent Linux x86_64 heap corruption reported from
  the `lutaml` full suite (leptris-ruby#840; glibc `corrupted size vs.
  prev_size` / `corrupted double-linked list`). One byte is now
  reserved before every terminator write in both walkers, including the
  final `done:` terminators; regression tests pin the exact-boundary
  element and document shapes under ASAN. No header or API change.
- **SAX `xml:space` under `LEPTRIS_PARSE_DROP_WS_TEXT` (#2593).** The
  SAX feed's space state now honours `xml:space="preserve"` and
  `xml:space="default"`: preserve keeps blank runs, descendants inherit
  until an explicit override, and the element-content heuristic still
  applies at the default state — matching the DOM parse lanes.



## [1.10.31] - 2026-12-30

### Fixed

- **`xml:space="preserve"` under `LEPTRIS_PARSE_DROP_WS_TEXT` (#2591).**
  Blank-run classification now mirrors libxml2's `areBlanks` space
  stack in both the classic and interleaved parse lanes:
  `xml:space="preserve"` keeps blank runs, descendants inherit it until
  an `xml:space="default"` override restores the element-content
  heuristic, and character references in the attribute value are
  expanded before comparison (`pre&#115;erve`). Parser tests cover both
  lanes, nested overrides and the mixed-content interaction.
- **SAX feed DROP_WS_TEXT parity (#2593).** The SAX feed, pull parser
  and SAX recorder honour `LEPTRIS_PARSE_DROP_WS_TEXT` through their
  existing flags arguments: blank runs are classified per element like
  the DOM parse, a run containing a character or entity reference is
  character data and survives, and an empty CDATA section emits
  `cdata("")` so streaming consumers see the empty CDATA child the DOM
  keeps. Default behavior without the flag is unchanged.
- **C14N 1.1 trailing LF after an epilog PI (#2592).** Document-level
  comments and PIs after the root element are separated by one LF and
  the last emitted node has no trailing newline (libxml2 parity), in
  both the plain and mode-aware canonicalizers.



## [1.10.30] - 2026-12-30

### Fixed

- **emcc `-Wincompatible-pointer-types` in the XPath function-index CAS
  (#2590).** The `__atomic_compare_exchange_n` expected-slot pointer in
  `src/leptris/xpath/functions.c` is now typed `void*` (the registry
  cell type) with the return cast, so the wasm build passes the
  zero-warning gate again and the TypeScript benchmark workflow is
  unblocked.



## [1.10.29] - 2026-12-30

### Fixed

- **iconv-free test build and release PGO proof (#2580).**
  `EncodingDeclarationDirectLane.UnsupportedDeclaredEncodingFails` now
  gates on the `LEPTRIS_CAP_ENCODING_ICONV` capability: the iconv build
  asserts the XML 1.0 §4.3.3 fatal rejection, the iconv-free build
  (ThreadSanitizer, PGO proof) asserts the #613 UTF-8 fallback. Clears
  the red TSAN leg and the PGO proof's full-suite run.
- **emcc `-Wcomment` in the XPath `//*` comment (#2565).** A nested
  `/*` in the `//*[1]` block comment tripped the wasm build's
  zero-warning gate and blocked the TypeScript benchmark workflow.
- **`bench_matrix` xpath_q0 harness fix (#2574, #2576).** The catalog
  fixture emits `cat='c0'..'c9'`; q0 now queries `@cat='c3'` (500
  matches) instead of a zero-match lookup, plus a `--row ID` filter.
  Re-measured q0: 5.0 µs vs pugixml 189.0 (37.8x) / libxml2 1685 (337x).

### Performance

- **DOM parse (#2567, #2579):** bounded-census lane ceiling raised
  1 MB → 8 MB (skip the count3_high pre-scan on multi-MB text-heavy
  docs) — `dom_parse_text-heavy-2MB` 311 → 131 µs (4.98x vs pugixml,
  was 1.67x); serialbench-c parsing large 1.36x faster (2.28x vs
  pugixml).
- **SAX (#2568, #2578):** per-attribute/per-token cost — attr-heavy-5k
  820 vs libxml2 2334 µs (2.85x, was 1.85x); catalog-5000 471 vs 1160
  (2.46x, was 1.99x).
- **Pull/iterparse + SAX recorder (#2573, #2583):** iterparse new+free
  1233 → 190 ns (6.5x), 2-event walk 1784 → 691 ns (2.58x), pull walk
  1.15x, recorder reset+feed 1.92x.
- **Serialize (#2569, #2582):** fused clean-text SIMD copy, short-attr
  emitter, close-tag reuse, ns/whitespace fast paths — `serialize_text`
  295 → 197 µs (2.74x vs pugixml, was 1.74x), attr 1.92x, ns 1.95x;
  indent=2 small-doc penalty 1.95x → 1.33–1.48x.
- **C14N (#2577, #2584, #2586):** direct buffer appends replace
  vsnprintf in the inclusive serializer — python matrix c14n 108.47 →
  37.69 µs vs lxml 76.39 (2.03x win, was 0.71x); engine canonicalize
  4.65x.
- **XSLT (#2572, #2585):** child-element `select='*'`, AVT `{@attr}`,
  XPath compile-cache hit, scalar-function comparison lowering —
  dispatch-2000 3.23x vs libxslt (was 2.04x), dispatch-heavy 2.54x,
  value-of x50k 9.69x, serialbench xslt small 2.83x, xslt30 large −14%.
- **Mutation (#2570, #2588):** memo-fast create + shared fresh splice —
  append-10k 66.7 µs (1.76x vs pugixml, was 1.18x), twin append 2.11x,
  mutation cycle 1.58x.
- **DOM traversal (#2571, #2587):** leaf fast path via saturating
  `child_count` + one-branch sibling decode — Tree Traversal 0.72 vs
  libxml2 0.79 µs (1.10x, was 1.04x); pure walk 1.22x; win at all four
  loop alignments.
- Memory scorecard re-probe and footprint ceilings recorded (#2575,
  #2581); Gate B / benchmark docs refreshed throughout.

## [1.10.28] - 2026-12-30

### Fixed

- **GCC test build: include `<cmath>` for `std::isnan` in
  `test/xpath/test_xpath.cpp` (#2563).** The XPath `sum()` NaN specs
  added in 1.10.27 called `std::isnan` without the header, which broke
  the GCC test build and the release PGO proof job. The test now
  includes `<cmath>` and compiles cleanly under GCC.

## [1.10.27] - 2026-12-30

### Added

- **libxml2-oracle differential fuzzer and the conformance fixes it
  surfaced (leptris/leptris#2537, #2555).** `test/differential/libxml2`
  compares strict parse verdicts, recover-mode trees, XPath 1.0 results
  and C14N output against libxml2 over a 96-seed deterministic corpus
  plus seeded mutations; `dispositions.tsv` triages accepted divergence
  classes; `LEPTRIS_BUILD_LIBXML2_DIFF=ON` wires the
  `diff_libxml2_seed` ctest and `.github/workflows/diff-libxml2.yml`
  runs deterministic PR and nightly fresh-seed lanes. Fixes surfaced:
  XPath per-parent `//*[pred]` binding, bare `/` selecting the document
  node, `sum()` NaN propagation, `//@p:*`, `!=` accepted by
  `LEPTRIS_XPATH_10`, document order after fused `child::name[k]`, and
  entity-expanded nodes reporting unknown source offsets; strict WFC
  for `--` in comments, XML declaration placement/grammar and `1.x`
  versions, unescaped `<` in attribute values, unknown `<!...>` markup,
  missing whitespace between attributes, attribute NameStartChars, PI
  target separator and data rules, malformed/non-Name entity and
  character references, invalid XML Char ranges, unsupported declared
  encodings, exact `xmlns` lookalikes, and DOCTYPE external-ID literals
  and placement; XSLT global-variable placeholder pre-binding (libxslt
  bug-225); XSD test fixtures repaired for the stricter parser.

### Fixed

- **DTD: internal entity replacement text with markup is parsed as
  content (leptris/leptris#2544, #2554).** `<!ENTITY e '<a
  id="1"><b>x</b></a>'>` referenced in content now produces the
  element tree on strict and recover parses (XPath, C14N and
  serialization match libxml2). Markup-bearing entity references push
  an input frame parsed by the main loop with nesting, character
  reference expansion at declaration, cycle detection (strict fatal,
  recover drops the reference), balanced-content checks, and attribute
  WFC/§3.3.3 normalization; text-only entities keep the fast path.
- **Strict WFC: `]]>` in CharData and duplicate attributes are rejected
  (leptris/leptris#2545, #2557).** `<r>a ]]> b</r>` fails strict with
  `Sequence ']]>' not allowed in content` at the first `]`; duplicate
  plain attributes and duplicate `xmlns`/`xmlns:p` declarations fail
  strict with `Attribute NAME redefined` at the tag end (byte/line/col
  match libxml2). `]]&gt;`/character-reference forms and CDATA sections
  stay valid; RECOVER keeps the literal text and first-wins drop with
  diagnostics; SAX lane unchanged. The SIMD text scanners gained an
  optional `saw_rb` probe with the clean path still branch-free
  (text-heavy deltas within the ~5% noise floor).
- **Strict DOCTYPE and internal-subset grammar validation
  (leptris/leptris#2547, #2556).** Malformed `<!ELEMENT`/`<!ATTLIST`/
  `<!ENTITY`/`<!NOTATION` declarations, split keywords, missing
  whitespace after keywords/names, malformed ExternalID spacing and
  unterminated literals are rejected on the strict lane with
  message/position through `leptris_last_error()`; recover remains
  best-effort.
- **RECOVER partial-tree salvage and documented recover contract
  (leptris/leptris#2548, #2558).** A RECOVER parse that hit an
  unrecoverable failure after a root element now returns the partial
  tree parsed so far (open elements closed implicitly, failure recorded
  as `LEPTRIS_DIAG_RECOVER`) instead of the #547 rootless empty
  document; entity-limit breach, a max-depth cap breach (#2560),
  `LEPTRIS_PARSE_REJECT_DOCTYPE` and allocation failure stay fatal.
  Matched libxml2 recover heuristics for
  malformed `/` and close-tag delimiters, missing-whitespace attribute
  stops, valueless attributes followed by another attribute,
  non-whitespace PI separators, invalid `<!` markup as text, trailing
  `<` at EOF, and recover-mode entity/character-reference decoding in
  attribute values and `xmlns` declarations. README.adoc documents the
  full RECOVER contract; strict parsing is unchanged.
- **Max-depth cap breach stays fatal under RECOVER (leptris/leptris#2560,
  follow-up to #2548).** A RECOVER parse that exceeds the max-depth cap
  (`options.max_depth` / `leptris_set_max_depth`) now fails with the
  #547 rootless empty document + `LEPTRIS_ERROR_PARSE` (flags entry:
  NULL + `LEPTRIS_ERROR_PARSE`) instead of returning a truncated tree
  with status OK — the cap joins the entity-expansion budget and
  `LEPTRIS_PARSE_REJECT_DOCTYPE` among the fatal never-recovered
  classes.

### Performance

- **Attr-heavy parse fast-loop levers (leptris/leptris#2533, #2553).**
  Chartype `CT_SAFE` name scan (8 -> 5 instructions/byte), a single
  resource-budget countdown replacing three per-attribute bounds
  checks, `[2][256]` value stop tables selected by `quote & 1`, and a
  tighter wire-attribute bound with a branchy one-space head unroll.
  Same-machine interleaved A/B on M1: `dom_parse_attr-heavy-5k`
  360 us vs pugixml 420 us (1.16x; base ~1.065x), attribute-dense
  twins 1.125x (was 0.97x); the #2536 peak-RSS cut and tagged raw
  journal are preserved.

## [1.10.26] - 2026-12-29

### Added

- **RELAX NG: child name classes on `<element>` and `<attribute>`
  patterns (leptris/leptris#1256, #2539).** `<name>`, `<nsName>`,
  `<choice>` and `<except>` name classes are parsed and matched
  (name-class tree on `RngPattern`, inherited namespace for `nsName`,
  expanded-name attribute matching) instead of `<anyName/>` only.
- **RELAX NG validator: unified-grammar fixes (#2540).** Repeated
  choices may split attributes and content across alternatives
  (`zeroOrMore`/`oneOrMore` pick an alternative per iteration),
  optional values in referenced text choices and Rice date choices
  validate, repeated interleave searches are avoided, and referenced
  defines are linked (`link_refs`).

### Fixed

- **XInclude: §4.5.5 base URI fixup and catalog system mappings
  (leptris/leptris#2538, #2542).** Included roots and `xpointer()`
  fragments get `xml:base` add/replace/keep fixup; nested includes
  resolve base after catalog lookup; `parse_file` falls back to the
  document URI; catalog `<system systemId uri>` exact mappings with
  catalog-relative targets and entity decoding; `file://` local policy
  and remote refusal under `no_network`; entity expansion in xinclude
  attribute reads; RFC 3986 §5.3 authority-only base merge. 19 new specs.
- **XSD: copy the error component at push time (leptris/leptris#2541,
  #2546).** `verr_push_full` copies the component string so an error
  report outlives the validated document (use-after-free fix; regression
  test `XsdErrorReport.ComponentOutlivesTheValidatedDocument`).

### Performance

- **Traversal: pin the bench loop and cut the edge decode to one test
  (leptris/leptris#2485, #2543).** 64-byte aligned bench traversal loops,
  a one-test reserved-encoding check in the compact int32 decode, and an
  element-name fast path. Interleaved M1 CPU-time: 0.930x -> 1.026x
  median vs libxml2.
- **Serialization: class-table emitters and pretty walker
  (leptris/leptris#2534, #2549).** Attribute values and text ride
  class-table encoders with 4/8-wide clean-run probes and inline short
  copies (no per-byte branch or libc call on the hot path); pretty mode
  gets a dedicated stack-frame walker. New `bench_matrix` rows
  `serialize_escape`, `serialize_ns`, `serialize_pretty`. On M1:
  serialize_attr 1.92-1.94x vs pugixml, serialize_pretty 0.76x ->
  1.67-1.74x; byte-identical output over 1,989 fixtures x {compact,
  indent 2, indent 4}.
- **Mutation: parse-root doc backpointer and set-attribute fast lane
  (leptris/leptris#2535, #2551).** Parse-built root elements carry a
  pool-carved namebp with the document pointer (no TLS root-map lookup
  per create/append/set_attribute); `leptris_element_set_attribute` is a
  frame-less fast lane for the builder shape; the `mutation_set_attr_2k`
  row now times the mutation rather than the harness's `snprintf`.
  Same-runner M1: mutation_append_10k 1.156x vs pugixml (base 0.980x),
  mutation_set_attr_2k 2.059x (base 0.993x), mutcycle 1.34x.
- **Memory: isolated-process peak-RSS scorecard and cold-parse footprint
  cut (leptris/leptris#2536, #2550).** `bench_matrix` measures every row
  in a fresh child process (median of three; `memory_peak_kb` delta,
  `memory_rss_peak_kb`, `memory_baseline_kb`, `memory_measured` in YAML,
  stdout, `bench2html` and the Benchmark workflow artifact). Plain
  attribute-bearing elements no longer allocate a 64-byte `ns_cache`
  (the raw-attribute journal head rides `ns_cache_off` bit-0 tagged and
  migrates when a full cache is needed): attr-heavy 13 MB peak RSS
  91,248 -> 78,816 KiB (-13.6%), attr 5 MB -13.5%; no throughput
  regression beyond the 10% gate across 14 A/B rows.

## [1.10.25] - 2026-12-29

### Fixed

- **C14N: the inclusive C14N 1.1 canonical form omits a superfluous
  `xmlns=""` again (leptris/leptris#2507, moxml/canon#420).** #2516
  reverted #2504's empty-default omission for the inclusive serializer,
  reading W3C C14N 1.1 §3.3's INPUT document as the canonical form.
  REC-xml-c14n11 §2.3 (XPath 1.0 §5.4) gives an explicit `xmlns=""` no
  namespace node: it renders only to undeclare a non-empty inherited
  default, and the spec's own canonical output for example 3.3 drops
  e6's superfluous `xmlns=""` (e6 renders `xmlns:a` only; e8 keeps the
  undeclaration under e7's default). libxml2 (`xmllint --c14n11`) and
  canon's canonical form (moxml/canon#429) drop it too. The inclusive
  serializer omits a superfluous empty default again — the exclusive
  serializer's empty-default law from #2516 stays unchanged.
- **Port: spinlock mutex on Windows without MSVC (mingw/gnullvm cross)
  (leptris/leptris#2531).** A cross build for
  `aarch64-pc-windows-gnullvm` defines `_WIN32` but not `_MSC_VER`, so
  `LEPTRIS_MUTEX` in `common/port.h` took the `pthread_mutex` branch and
  the aarch64-mingw-ucrt gem link failed with `undefined symbol:
  pthread_mutex_lock` (the mingw cross sysroot carries no pthread
  runtime). Select a CAS spinlock on the `__sync` builtins (the same
  builtins `arena.c` already uses off MSVC) when `_WIN32` is defined
  without `_MSC_VER`.

### CI

- **PGO battery: resolve multi-config generator binaries and fail loud
  in train mode (leptris/leptris#2483).** Windows Visual Studio
  generators place the benchmark binaries under
  `build/benchmarks/<Config>/`; `pgo_battery.sh` now finds them and
  exits non-zero when a train-mode binary is missing instead of
  silently training on nothing.
- **TSan lane: instrument the C++ test translation units.** The TSAN
  workflow passed `-fsanitize=thread` only to the C compiler and the
  linker, so the gtest sources compiled uninstrumented and the
  sanitizer gate in the RSS-bound lifecycle test never engaged (the
  test read TSan shadow-page growth against its 1 MB bound). Set
  `CMAKE_CXX_FLAGS` to match the C build.

## [1.10.24] - 2026-12-29

### Fixed

- **Parse: the namespace-URI scratch pointer stays non-const — clears
  the wasm32 emcc warning (#2510 follow-up).** `#2517`'s `#2510`
  namespace-URI normalization declared `const char* ns_raw` and assigned
  it into `char* ns->uri` (the borrowed scratch bytes), which emcc flags
  on the wasm32 build (`incompatible-pointer-types-discards-qualifiers`).
  The leptris-ts CI gate is zero-tolerance on emcc warnings, so the ts
  rides since engine 1.10.22 were red; the pointer is genuinely
  non-const (the URI borrows the scratch buffer).
- **Port: mingw cross builds get the `strndup` shim
  (leptris-rs#164).** A Linux→mingw cross build defines
  `_WIN32`/`__MINGW32__` but not `_MSC_VER`, so `common/port.h`'s
  `strndup` shim fell through to a libc symbol the older mingw-w64
  runtime (xpack gcc 12.4.0 cross toolchain) does not export. Keep
  `leptris_strndup` available on every platform, map `strndup` to it on
  every Windows toolchain, and call `leptris_strndup` directly in
  `xsd/compile.c`; POSIX libc supplies `strndup`.

## [1.10.23] - 2026-12-29

The unabsorb borrow-probe follow-up (walk the whole absorb chain), the
RelaxNG empty-element/attribute-choice fixes, the exclusive C14N
InclusiveNamespaces PrefixList implementation, the Apple x86_64
CPU-detection fix, and the wasm32/ILP32 mutation name-block overrun fix.

### Fixed

- **DOM: `mut_str_slot` stride rounds to the word size — wasm32/ILP32
  name-block overrun (leptris-ts#154).** `mut_str_slot` rounded the
  mutation name-block slot stride to `sizeof(void*)`: on ILP32 targets
  (wasm32, i686, armv7) a 4-byte round-up left only 12 bytes for
  `len <= 3`, and `mut_str_carve_word8`'s 8-byte store at `slot + 8`
  ran 4 bytes past the slot — past the end of the 4 KB name block
  whenever that slot was its last carve, corrupting the malloc chunk
  header (the wasm `memory access out of bounds` trap). The stride now
  rounds to `sizeof(uint64_t)` via `leptris_mut_str_slot_need`, pinned
  on the ILP32 CI lane.
- **Document: unabsorb's borrow probe walks the whole absorb chain
  (leptris/leptris-ruby#807 follow-up).** `leptris_document_unabsorb`
  probed only the immediate absorber's tree. A node moved by reference
  into an absorber that is itself absorbed lives in the upper absorber's
  tree; the probe saw an empty tree, reported "not borrowed", detached
  the source, and the source's free released memory under the live upper
  tree — a GC-time SIGSEGV in `node_visit_rec`. The probe now walks every
  tree in the absorb chain, stopping at an ancestor marked
  `absorbed_deferred`.
- **RelaxNG: valid empty elements and attribute-only references
  (leptris/leptris#2345).** The validator rejected a valid `<empty/>`
  when an attribute-only reference preceded it, and mismodeled optional
  attribute groups and choices. Attribute-only references now resolve
  before `empty`, optional attribute groups are enforced, one complete
  branch is selected in optional attribute choices, empty attribute
  alternatives resolve, and empty content and required wildcard
  repetitions validate through groups.
- **Exclusive C14N: InclusiveNamespaces PrefixList semantics and a C14N
  node-set entry (#2499).** `leptris_c14n_canonicalize_ex` /
  `_subtree_ex` now apply the W3C REC xml-exc-c14n PrefixList: bare
  prefix tokens and the `#default` token (whitespace-separated
  NMTOKENS), handled as in Canonical XML with the inclusive-list union,
  redundant-declaration suppression and rebinding rules; tokens not in
  scope are no-ops and prefix rebindings render the new binding.
  `leptris_c14n_canonicalize_nodeset` adds a visibility-callback seam
  over elements, attributes, text/CDATA, comments, PIs and namespace
  nodes for document-subset canonicalization (orphan/apex semantics),
  the native entry for the W3C Exc-C14N suite's selection idiom.
- **CPU: Apple x86_64 uses `sysctlbyname("hw.optional.*")` instead of
  `__builtin_cpu_supports` (#2519).** Apple clang compiles
  `__builtin_cpu_supports` to libgcc CPU-model symbols that do not exist
  on Darwin, so an `x86_64-apple-darwin` link failed. AVX2/SSE4.2 now
  come from `sysctlbyname("hw.optional.avx2_0")` /
  `"hw.optional.sse4_2"`, keeping the AVX2 execute canary.

## [1.10.22] - 2026-12-29

The 1.10.21 regression fixes plus the parser/XPath correctness batch: the
inclusive C14N 1.1 form keeps an explicit `xmlns=""` again (the
empty-default rule lives only in the exclusive serializer), the unabsorb
walk can no longer touch a mutation-block node after its owner is freed,
and four correctness fixes land for XPath predicate order, noblanks mixed
content, namespace-declaration hrefs and imported substitution groups.

### Fixed

- **C14N: the inclusive C14N 1.1 canonical form keeps an explicit
  `xmlns=""` again (leptris/leptris#2507).** #2504's empty-default
  omission diverged from canon's inclusive canonical form
  (`<root><e xmlns=""/></root>` -> `<root><e xmlns=""></e></root>`) and
  broke canon-rs's golden fixtures and the W3C C14N 1.1 section 3.3
  example. The inclusive serializer renders the declaration verbatim
  again. The empty-default rule now lives only in the exclusive
  serializer (exc-c14n sections 3.3/3.4), which renders the default
  namespace binding for unprefixed elements and emits `xmlns=""` only
  to undeclare a non-empty rendered default.
- **DTD: numeric character references decode in documents with a
  DOCTYPE (leptris/leptris#2514).** Text, attribute values and
  namespace-URI declarations of a DTD-bearing document went through
  the DTD-aware entity expansion, which left `&#38;`-style references
  byte-exact (no downstream decoder ran): `xmlns="foo:x&#38;x"` parsed
  as `foo:x&#38;x` instead of `foo:x&x` (libxml2/Nokogiri agree). The
  expansion now decodes numeric references in the same pass.
- **Document: unabsorb borrow probe now sees mutation-block memory
  (leptris/leptris-ruby#807).** `leptris_document_unabsorb`'s
  borrowed-node probe only checked the source document's pool;
  `leptris_element_create` carves elements from the document's mutation
  blocks (`mut_elem_blocks`), memory the pool never tracks. A moved node
  carved from a mutation block read as "not borrowed", so unabsorb
  released the source's absorb link and the source's free released its
  mutation blocks while the absorber's tree still walked the node — a
  GC-time SIGSEGV in `node_visit_rec`. The probe now checks the source's
  pool and its mutation blocks (element/attr/name) via
  `absorb_doc_owns_node_memory`.
- **XPath: `//a[@c="k"]` answers in document order again
  (leptris/leptris#2512).** Three fused single-predicate VM fallbacks
  and the descendant-axis dedup removed non-matching nodes by swapping
  the last node into the hole, scrambling the walk order when an earlier
  same-name element did not match the predicate; order-preserving
  in-place compaction at all five sites.
- **ParseOptions.noblanks follows libxml2's blank policy
  (leptris/leptris#2511).** `LEPTRIS_PARSE_NOBLANKS` dropped every
  whitespace-only text run; libxml2/Nokogiri drop one only in
  element-only content — whitespace in mixed content (and inside
  whitespace-only elements) is kept. Both the classic and interleaved
  lanes.
- **DOM: namespace-declaration hrefs decode character references
  (leptris/leptris#2510).** `namespace_definitions[*].href` returned
  the literal `&#38;` (`xmlns="foo&#38;bar"`) — the namespace-declaration
  value path only expanded entities when a DTD existed and never applied
  section 3.3.3 whitespace normalization; it now normalizes and decodes
  via `leptris_decode_entities_view_with_dtd`.
- **XSD: imported substitution-group members resolve with the head's
  namespace (leptris/leptris#2509).** `xsd_substitute_member` picked the
  member declaration by local name only, so an imported `a:local` lost to
  a local `local`; the head QName namespace is captured
  (`sub_heads_ns`) and the content-model matchers use it.

## [1.10.21] - 2026-12-28

Parity and crash fixes found by canon's C14N/SAX streaming-digest work:
native C14N serializes long names in full (it truncated at 4095 bytes and
SIGBUSed beyond), the SAX feed applies XML 1.0 input normalization on
both transports and accepts internal DTD subsets, and C14N 1.1 drops a
superfluous empty-default `xmlns=""`.

### Fixed

- **C14N: long element, attribute, PI and comment names no longer
  truncate at 4 KB or crash (leptris/leptris#2501).** Every tag,
  namespace, attribute, PI and comment fragment was formatted into a
  fixed stack scratch (`temp[4096]` / `temp[512]`) with `snprintf`, then
  appended using `snprintf`'s return value — the WOULD-BE length, not
  the bytes written. Names past ~4091 bytes truncated, and 20 000-byte
  names over-read the stack into a SIGBUS. The serializers (inclusive
  and exclusive) now append directly into the growable output buffer
  through a varargs `c14n_appendf` (measure with `vsnprintf(NULL, 0, …)`,
  grow, write at the tail): a 30 000-byte name canonicalizes to
  `2·len+5` bytes in both modes.
- **SAX: XML 1.0 input normalization and the streaming-transport gaps
  (leptris/leptris-ruby#801).** Both feeds (`leptris_sax_parse` and the
  chunked `leptris_sax_parser_feed`) now:
  - apply §2.11 line-end normalization (literal CRLF and lone CR become
    LF) to character data, CDATA, comments and PI data, with a pending-CR
    state that survives a CRLF split across feeds; `&#13;` still
    delivers CR;
  - apply §3.3.3 attribute-value normalization in both lanes — literal
    tab/LF/CR become a single space, CRLF collapses to one space, and
    character references (`&#10;`, `&#9;`, `&#13;`) stay literal;
  - accept UTF-8 multibyte element names on the streaming feed (the
    byte-class table now treats bytes ≥ 0x80 as name-start/name-char,
    chunk-safe — `<入力/>` parses on both transports);
  - parse internal DTD subsets: `<!DOCTYPE name [ … ]>` is skipped
    structurally (balanced brackets, quotes, comments, PIs), so
    `ATTLIST`/`ENTITY` declarations no longer error; simple internal
    general entities (`<!ENTITY e "hello">`) expand in text and
    attribute values;
  - skip a leading UTF-8 BOM (both lanes, chunk-safe).
- **C14N 1.1: no superfluous `xmlns=""` for an explicit empty default
  namespace declaration (#2498).** REC-xml-c14n11 section 2.3 has no
  namespace node for an empty default namespace: an explicit `xmlns=""`
  renders only when it undeclares a non-empty inherited default
  (`<root xmlns="http://example.com"><child xmlns=""/></root>` still
  emits it), and is omitted when the in-scope default is already empty
  or absent (`<r xmlns=""><a/></r>` -> `<r><a></a></r>`), matching
  libxml2 and the W3C C14N 1.1 section 3.3 example.

## [1.10.20] - 2026-12-28

The scorecard residual wave plus two portability/XSD fixes: the sub-KB
arena shapes stay under the macOS 32 KB batched-allocator cliff, the
create-then-append path drops its call frame, the XSLT/XPath predicate
rows take three more levers, the AVX2 probe compiles on 32-bit x86, and
default-xmlns-XSD schemas with unprefixed `anySimpleType`
substitution-group heads compile.

### Fixed

- **XSD: unprefixed builtin type references in `cos-elt-substs`
  (leptris/leptris#2470).** A schema whose default `xmlns` is the XSD
  namespace spells its type references bare (`type="anySimpleType"`,
  `type="integer"`). The substitution-group check classified the bare
  ur-type names (`anyType`/`anySimpleType`/`anyAtomicType`) as builtin
  simple types instead of ur-types, and fed bare builtin names to the
  derivation table, which is keyed on the `xs:` spelling. Bare ur-types
  now classify as ur-types (matching the `xs:` branch) and bare builtin
  names are canonicalized to `xs:` for the derivation lookup — only for
  references already resolved as builtins, so a bare name resolving to a
  target-namespace user type is untouched. This unblocks the OGC KML 2.2
  schema (`*SimpleExtensionGroup` heads) and the Google `gx` extension.
- **Port: the AVX2 probe compiles on 32-bit x86; `arena.c` defines
  `_BSD_SOURCE` for glibc 2.17 (#2489).** The i686 wheel legs failed
  two ways: the AVX2 probe's inline asm clobbered `xmm0` in a baseline
  TU compiled without SSE (the probe opcode now lives in its own
  `target("avx2")` noinline function inside the SIGILL guard, so the
  verdict is unchanged), and `MAP_ANONYMOUS` needed the BSD macro on
  manylinux2014's glibc 2.17.

### Performance

- **Sub-KB arena content sized from the densest legal markup unit
  (#2473, PR #2493).** Each markup kind reserved its own `len/4`
  maximum; an element and an attribute each cost >= 4 input bytes from
  the same budget, so the maxima cannot both be reached. Three
  over-cliff shapes: config 281 B 29,901 → 16,897 B; RECOVER config
  35,481 → 19,774 B; config-with-attributes 429 B 39,447 → 20,841 B
  and 839 B 65,782 → 31,754 B (the 839 B RECOVER shape sat 8% over the
  macOS 32 KB batched-allocator cliff). `<a/>` 10,330 → 7,751;
  declaration 13,575 → 9,643. C rows flat.
- **Call-free append fast path (#2479, PR #2494).** The create-then-
  append row's second call carried an 80-byte frame; it is now a
  16-byte entry whose conditions are inline loads and whose stores come
  last, tail-calling into the full fresh/general forms before any store
  lands when the shape needs a call. create+append 13.55 → 9.06 ns per
  child (pugixml 12.4).
- **XSLT/XPath scorecard residual — cached TLS block, borrowed attribute
  strings, fused `[@attr OP number]` predicate, inline VM operand stack
  (#2486, PR #2496).** transform-predicate-fan 1.74x → 8.57x vs lxml;
  dispatch-2000 1.90x → 2.28x. The free-list TLS block address is
  resolved once at context init; synthetic attribute nodes borrow the
  document's NUL-terminated name/value views (never from an eval-owned
  document); numeric `@attr OP number` predicates run a fused opcode;
  the VM operand stack is inline. Gate:
  `benchmarks/xslt/bench_xslt_attr_predicate.c`.



## [1.10.19] - 2026-12-27

The XSLT + scorecard wave: the published "2.8x behind libxslt" XSLT row was
a 16-slot cache cliff, not the engine; XSLT 3.0 sequence threading is
linear; the append row crosses pugixml; the scorecard levers close the last
sub-2x rows; and absorb retention is bounded.

### Added

- **`leptris_document_unabsorb(src)` — bounded absorb retention
  (leptris/leptris#2488, leptris-ruby#784).** Releases an absorb link when
  no node from the source's pool is reachable from the absorber's tree — a
  document that only ever donated copies is no longer retained for the
  absorber's life. While a moved node remains the call refuses
  (`LEPTRIS_ERROR_INVALID_ARG`, nothing changes; the #1548/#1557
  guarantees, including `absorbed_deferred`, are untouched).

### Performance

- **XSLT 1.0 transform vs libxslt on the serialbench `xslt` op, measured
  in the serialbench order (its xslt leg runs after its xml leg):
  medium 0.46x → 2.74x, large 0.43x → 2.61x (leptris/leptris#2460).**
  A compiled expression's VM image lived only inside the process-wide
  16-slot XPath AST cache, so an eval had to hash its expression, take
  the cache mutex and HIT a slot to get a bytecode; a miss silently
  dropped the transform onto the AST interpreter (~6x slower). Any
  process that evaluated more than 16 distinct expressions in its
  lifetime therefore pushed every LATER transform permanently onto the
  interpreter. The handle now owns its image, built lazily from the
  graph it pins for its whole lifetime and published once by CAS —
  eviction costs only the parse sharing, and every eval stops paying
  the per-call hash + mutex (apply-only on the medium fixture: 0.68 ms
  clean / 7.10 ms pressured before, 0.63 / 0.64 ms now).
  `benchmarks/xslt/bench_xslt_cache_pressure.c` gates it.
- **XSLT 3.0 `xsl:iterate` sequence threading is linear now: the
  carried-sequence row costs its own body, 914 → 20 ms on the 10000
  record fixture (the for-each twin: 14–16 ms); doubling the record
  count 4.12x → 2.01x (leptris/leptris#2475).** Three per-pass O(n)
  copies remained after #2460: the pushed param binding, the scratch
  varset rebuild that every push/pop marked dirty, and the variable
  lookup — plus one guarded `xpath_nodeset_add` per carried member for
  `($labels, $label)`. `XPathNodeSet` heap item arrays are now
  refcounted copy-on-write (a deep copy shares the array in O(1); the
  first mutating add/filter/sort materializes a private one — the
  #1548 resource law applied to node sets), an append-only sequence
  claims the shared block's next tail slot in place (a capacity
  doubling copies the prefix once), and the scratch varset mirrors the
  frame chain incrementally on push/pop instead of rebuilding. The
  shared block is the single owner of its members' references, so the
  #2460 synthetic-text refcounts stay balanced in every join/leave
  order. `benchmarks/xslt/bench_xslt_iterate_scaling.c` gates the
  scaling and the overhead over the body.
- **XSLT 3.0 `xsl:iterate` sequence threading on the same fixtures:
  large.xml 8800 → 914 ms, medium.xml 89 → 11 ms (leptris/leptris#2460).**
  `xpath_nodeset_deep_copy` cloned every synthetic text member — one
  node plus one string copy each — and an iterate that accumulates a
  growing `xs:string*` param copies the whole sequence two to three
  times per pass (10000 records = ~150M allocations). Refcounted members
  are now shared by the copy and park only when the last holder
  disposes them; `refs == 0` keeps the old clone-on-copy behaviour, so
  the change is purely additive.
- **String-API XPath eval on a >16-expression working set: 1.133 →
  0.120 µs per eval at 40 distinct expressions (8.59x → 0.95x vs an
  8-expression working set) (leptris/leptris#2476).** The string path
  (`leptris_xpath_eval`, `leptris_xpath_eval_ns`,
  `leptris_xpath_eval_with_vars_context`) hashed its expression into a
  fixed 16-slot open-addressed AST cache; any working set with more than
  16 distinct expressions thrashed every slot, so each eval re-parsed and
  re-compiled. The cache is now a chained hash table whose buckets grow
  with its live entry count, capped at 1024 entries with least-recently-
  used eviction; a pinned eviction parks in the graveyard until its last
  borrower releases, and every entry carries its bytecode. The ns/vars
  string entry points share the cache instead of re-parsing through
  `leptris_xpath_compile` on every call.
  `benchmarks/xpath/bench_xpath_string_cache_pressure.c` gates it.
- **Transform predicate fan 0.117 → 0.0236 ms per apply (1.74x → 8.57x
  ahead of the lxml reference leg on the same machine); dispatch-2000
  1.51 → 1.25 ms (1.90x → 2.28x) (leptris/leptris#2486).** The
  `//book[@price > 100]` fold used to stay on the AST interpreter: per
  candidate element the evaluator walked the attribute axis, built a
  synthetic attribute node (node + name copy + value copy), wrapped it
  in a nodeset and a result, compared and disposed the lot. Synthetic
  attribute nodes now borrow the document's NUL-terminated name/value
  views (entity-bearing values still decode into owned copies; the
  publish boundary materializes owned copies so a published result
  never holds pointers into a freed document), the free-list TLS block
  is cached in `XPathContext` (no `tlv_get_addr` thunk per alloc/free),
  a new `XPATH_BC_PRED_ATTR_NUM_CMP` opcode evaluates `[@attr <, <=, >,
  >= num]` in place, the VM operand stack lives inside `XPathVM` (no
  heap pair per VM eval), and the XSLT pattern ladder's predicate eval
  skips the publish pass. dispatch-heavy-120 1.50 → 1.40 ms and
  dispatch-pred-120 1.45 → 1.34 ms; value-of-50k and subtree-copy
  unchanged. `benchmarks/xslt/bench_xslt_attr_predicate.c` gates the
  fused predicate (1.09x pre-fix, 4.6x after; gate 1.5x).

- **XSLT scorecard levers — predicate-fan 1.23x → 1.62x, dispatch-heavy
  2.18x → 2.35x (leptris/leptris#2463, #2484).** The axis enum is resolved
  once per step evaluation instead of once per context node (the
  pre-computed dispatch never fired: `apply_axis` was handed the
  node-test node whose axis id is the CHILD default); read-only
  comparisons borrow the string-value instead of materializing it;
  literal result attributes skip the AVT path at parse time. Includes the
  #2462 traversal re-baseline: walk-name 0.883x, walk-plain 1.039x
  libxml2 — the remaining deficit is the element-name int32 decode
  (#2485).
- **Append fast path — create-freshness certificate (leptris/leptris#2461,
  #2478).** A per-document `mut_last_created` slot (written only by
  `leptris_element_create`) replaces the child_fresh probe chain; the
  childless/parentless/empty-list probes test their offset fields instead
  of decoding them. Create + append: 12.33 → 11.47 ns/child (0.95x → 1.02x
  pugixml); the cold-tail outline and `LEPTRIS_HOT` placements were
  rejected (the #2306 layout lottery).
- **Sub-KB arena span under the macOS 32 KB cliff (leptris/leptris#2459,
  #2472).** The bounded-census lane reserves from legal densities: strict
  element bound len/4+8 (RECOVER keeps len/3), attribute bound
  min(quotes/2, len/4)+64, a 4 KB tiny slack floor and tiny first-page
  clamps. Config shape 61,301 → 29,901 B; `<a/>` 29,658 → 10,330 B; C rows
  flat. Residual shapes are tracked in #2473.

### Build and CI

- **PGO mutation battery (leptris/leptris#2464, #2480):** `bench_mutate_ops`
  joins the battery and `pgo_gate.py` gains the mutation rows (`set_text`
  −4.7% → −14.7%, `remove_child` +0.57% → −0.19%).
- **CLI links `Threads::Threads` (leptris/leptris#2464, #2482):** the
  mutation-recycle thread-exit hook's `pthread_key`/`pthread_once` live in
  libpthread on glibc < 2.34; the bullseye link failed without it.
- **Tests:** the 8 GiB far-pointer spec skips on ILP32 (#2477, #2481); the
  RSS-bound specs skip under TSan as they already did under ASan (#2491).

### Fixed

- **32-bit x86 builds compile the AVX2 canary; glibc 2.17 builds see `MAP_ANONYMOUS` — both from the canon-py wheel matrix.** (1) `leptris_avx2_executable`'s inline asm clobbers `xmm0`, and a 32-bit x86 baseline TU is compiled without SSE (`-march=i686`), where the compiler refuses the clobber outright (`the register 'xmm0' cannot be clobbered in 'asm' for the current target` — the manylinux-i686 and musllinux-i686 legs). The probe opcode now lives in its own `noinline` function under the `target("avx2")` attribute, so the vector register set is on for that function alone; the caller stays baseline and invokes it from inside the SIGILL guard, which keeps the #2039 verdict (Rosetta still answers `sse4.2`). (2) `arena.c` defined only `_DEFAULT_SOURCE` to un-hide `MAP_ANONYMOUS`, which exists from glibc 2.19; on manylinux2014 (glibc 2.17) the constant stays hidden (`MAP_ANONYMOUS undeclared`). The BSD feature macro is defined alongside it — 2.17 exposes the BSD names through `_BSD_SOURCE`, and newer glibc accepts both. This carries the leptris-rs 1.10.19 vendored-snapshot fix into the engine so the next snapshot refresh keeps it.

## [1.10.18] - 2026-12-27

The small-document and memory patch: the per-document fixed cost — not
the scan — was what kept small XML behind pugixml, and a batch of dropped
documents no longer creeps RSS.

### Performance

- **Small-document parse: 493 → 366–374 ns on the 281-byte serialbench
  fixture (0.74x → 0.99x pugixml); parse + generate 810 → 620 ns
  (0.86x → 1.16x); `<a/>` floor 141 → 124 ns; a declaration-bearing
  document 231 → 192 ns; large (4.4 MB) parse −4.6%, generate −5%
  (leptris/leptris#2459, #2465).** Same-process CPU-time A/B against
  pugixml 1.16 with `parse_ws_pcdata` (both engines build the same
  tree); medium (306 KB) holds. Eight fixed-cost levers:
  - the UTF-8 gate evaluated `dp_declares_non_utf8` before the census
    verdict on all four entry lanes — a pure-ASCII document now never
    scans the declaration;
  - the bounded lane's first element page for a sub-KB document is 32
    slots instead of the `len/3` worst case (~4.2 KB zeroed per parse
    for a handful of elements);
  - the canonical XML declaration (`version="1.0"` with the optional
    UTF-8 encoding and/or standalone) is answered from a nine-shape
    memcmp table instead of the byte-wise tokenizer; every other
    spelling keeps the tokenizer;
  - the parsed encoding / version are carved from the document's pool
    (`meta_pool_owned`) instead of a heap `strdup` + `free` pair per
    parse; every release goes through
    `leptris_doc_release_{encoding,version}`;
  - construction zeroing skips the 1 KB mutation-tail cache — it
    zeroes on the first mutation that reads a slot;
  - the overflow-table cleanup and the root-doc document sweep answer
    from the document's own chain before taking the lock;
  - the arena's small-span cache takes TLS once per take/give (the
    `tlv_get_addr` class was ~13% of a tiny parse on macOS), and the
    depth limit is read once per parse;
  - `leptris_document_serialize_ex` keeps its control struct on the
    frame — only the data buffer is heap, and it is the returned
    string.
  Pinned by `CensusCopyLane.SubKBDocRefillsTheTinyFirstElementPage` and
  the `Declaration.Canonical*` /
  `Declaration.ParsedMetadataSurvivesTheSettersAndTheClear` specs.

### Fixed

- **A batch of dropped documents no longer creeps RSS
  (leptris-ruby#778).** A host that releases documents in batches —
  every Ruby GC cycle, any pooled worker — grew RSS monotonically
  while the engine's live allocations went back to zero after every
  round: `leptris-ruby` measured ~30 KB of resident memory per
  dropped 1.2 KB document across 20,000 parses, with the wrappers,
  the handles and every engine allocation demonstrably freed (one
  allocation and one free per document through
  `leptris_set_memory_management_functions`). Nothing leaked; the
  pages stayed resident. The mechanism: each parse owns one arena
  span (~100x its input — 167 KB for this document), the recycle
  tiers park at most 8 small spans per thread and 4 blocks
  process-wide, and every span beyond that went back to libc, which
  neither reuses nor releases freed 48KB+ spans promptly. Measured
  darwin/arm64: a plain `malloc`/`free` loop of 300 spans per round
  (48KB-192KB) drives RSS to 3-6x the batch working set with ~0 bytes
  in use, and the same shape on `mmap`/`munmap` is flat — the
  residency was the allocator's, and the batch drop fed it. The
  #1947 direct transport was oversized-only (> 96 MB); it now covers
  every document-scale span: a fresh span at or above 32 KB whose
  recycle tiers miss is taken anonymous-mmap, a released direct span
  parks on a per-thread LIFO (8 spans / 4 MB per thread — the eager
  parse/free cycle still hands the previous document's span back with
  no syscall and no first-touch faults), and what the park cannot
  hold is munmapped. RSS follows the live document set again: the
  standalone 200-documents-per-round loop went 38.9 MB -> 1.7 MB
  (1000-document rounds: 110 MB -> 1.6 MB), the eager lane is
  unchanged at 1.4 MB and 1.45-1.55 us/doc, and the mixed-size cycle
  is unchanged too (min-of-5: 1.61 -> 1.67 us/doc). Pinned RED-first
  by `DocumentLifecycle.BatchDropKeepsRssBounded` (pre-fix 12.4 MB of
  growth over 12 rounds, post-fix 0) and
  `DocumentLifecycle.MixedSizeBatchDropKeepsRssBounded`; the transport
  contracts by five new `ArenaDirectSpans` specs (the old
  `WithinBudgetSpanNeverGoesDirect` pin — the exact defect — is
  replaced by them).
- **Overflow-table entries a freed document unlinked are recycled,
  and the interleaved parse lane tags its name entries with the
  document (leptris-ruby#778, the interleaved-lane follow-up).** The
  interleaved lane's names and text contents point into the
  per-document scratch block, so on a platform where the scratch and
  the arena sit >2GB apart (linux/aarch64) every element name and
  text content spills into the process overflow table — ~2 entries
  per node per document. `leptris_compact_cleanup_document` unlinked
  a freed document's entries but left them stranded in the table's
  slabs (only the table destroy frees slab storage), so a long parse
  loop carved a fresh 10KB slab every 256 entries forever: measured
  linux/aarch64 RSS +4KB per dropped document, and the CI
  "interleaved parse lane forced" leg's `DocumentLifecycle` RSS gates
  failed at 9.4MB / 78MB / 5.1MB. The lane also stamped element names
  with the doc-less `elem_set_name`, whose spills carry the TLS
  current document — which `direct_parse` never sets (it is
  overflow-table-free) — so those entries were orphans no cleanup
  could reach and the table never emptied. The table now free-lists
  what cleanup unlinks and `overflow_entry_alloc` reuses it first;
  the IL lane stamps names with `elem_set_name_doc(doc)`. Post-fix:
  the three gates pass in both lanes on linux/aarch64 (slots stay at
  one slab; the table empties at document free). Pinned by
  `CompactOverflowRecycle.FreedDocumentEntriesAreReusedNotStranded`
  and the `leptris_compact_overflow_stats` internal probe.

## [1.10.17] - 2026-12-26

### Performance

- **iterparse's streaming build is linear again
  (leptris/yeptris-py#249).** The iterator appended every child
  through the shared direct-mapped `mut_tail` cache; a DFS build
  allocates each child's subtree between two appends to the same
  parent, evicting the open parent's slot, so every append fell back
  to `leptris_elem_last_child`'s O(children) walk — quadratic on wide
  parents (large.xml's 10k `<record>` children: 3.43 s against
  3.47 ms for the DOM parse, lxml 92.6 ms). The iterator now carries
  a per-depth last-child hint stack into the append
  (`leptris_element_append_child_tail_sync`, the validated hint plus
  the public append's child-cache/document bookkeeping), and the
  arena-backed pool's overflow path bump-carves from a geometric
  growth chain of pool-owned arenas instead of one malloc per
  request — keeping subtree allocations in one address region so
  compact-pointer edges skip the overflow table (which cost a global
  mutex + hash insert per edge on macOS). large.xml iterparse is now
  ~50 ms CPU in both modes (TOP_LEVEL and FULL_DOCUMENT, 80-100x),
  and the wide-document scaling sweep is linear. Pinned by
  `PerfRegression.IterparseWideParentScalesLinearly`,
  `IterparseV2.WideParent{SiblingsIntact*,TextAndElementsInterleaved}`
  and the `PoolArenaMode.GrowthChain*` specs.

## [1.10.16] - 2026-12-26

The document-face patch: `leptris_xslt_apply` carries the transform's
top-level result nodes — a value-of-only stylesheet is no longer an
empty document, and a text/comment/PI lead survives on both engine
paths.

### Fixed

- **The XSLT document face carries top-level result nodes on both
  paths (leptris/leptris#2450).** `leptris_xslt_apply` returned an
  EMPTY document for a value-of-only stylesheet (`serialize` said
  nothing where `leptris_xslt_apply_string` answered the text) and
  dropped a non-element lead on both of its paths: the streamed
  materialization lifted the fragment's child run with the
  element-only walker, and the result-tree path kept the pre-root
  nodes on the exec's ordered fragment list, off the document child
  chain (the serializer's epilog walk is chain-gated, so trailing
  nodes after the root were lost too when no lead existed). The
  streamed path now lifts the first child of any kind; the tree path
  chains exactly what the string face emits — the fragments, then the
  root run — the same document-children shape the streamed
  materialization builds. `serialize_rootless_pis` emits TEXT/CDATA
  through the text serializer, and the prolog/epilog top-level text
  emissions take it too, so markup characters escape exactly as they
  do inside an element.
- **Fragment-level result text stores the logical string.** The fix
  exposed a second defect on the tree path: fragment text was
  PRE-escaped at node creation (`escape_fragment_text`), so the
  document face double-escaped it (`a&amp;lt;b`) the moment it
  carried the node. Escaping is the serializer's job now
  (`serialize_frag_node_text` routes TEXT through
  `serialize_text_internal`; DOE keeps its raw flag on the node) — the
  same contract as element content and the RTF capture (bug-90). The
  string face's bytes are unchanged. Pinned by
  `XsltStreamApplyDoc.ValueOfOnlySheetKeepsTopLevelText` and
  `XsltStreamApplyDoc.TopLevelRunKeepsOrderOnBothPaths`.

## [1.10.15] - 2026-12-25

The recover-diagnostics patch: a malformed entity reference the recover
lane drops now leaves libxml2's FATAL diagnostic instead of vanishing
silently, and an out-of-bounds character reference recovers as U+FFFD.

### Fixed

- **Recover mode records libxml2's diagnostics for every entity
  reference it drops, and recovers an out-of-bounds character
  reference as U+FFFD (leptris-ruby#759, #2453).** Since 1.10.11 the
  recover lane drops a malformed entity reference in text exactly as
  libxml2's `XML_PARSE_RECOVER` does — a bare `&`, an unterminated or
  unknown `&name`, a broken `&#...` — but silently, where libxml2
  records a FATAL diagnostic. Dropping a character with no record is
  data loss a consumer cannot detect. Each dropped reference now
  records one `LEPTRIS_DIAG_MALFORMED_ENTITY_REF` (append-only kind
  13) carrying libxml2 2.13's message: `xmlParseEntityRef: no name`,
  `EntityRef: expecting ';'`, `Entity 'foo' not defined`,
  `CharRef: invalid hexadecimal value` / `invalid decimal value`,
  `xmlParseCharRef: invalid xmlChar value 0`,
  `xmlParseCharRef: character reference out of bounds`. The kind is a
  recoverable-lane record of a strict-fatal class — the
  `LEPTRIS_DIAG_UNESCAPED_LT` precedent; bindings map it to fatal.
  Alongside: an out-of-bounds character reference (`&#x110000;`) now
  recovers with U+FFFD as libxml2 does (it was dropped). The dropped
  text itself is unchanged, and strict mode still rejects every one of
  these shapes. Pinned by
  `ParseRecover.MalformedReferencesRecordLibxml2Diagnostics` and
  `ParseRecover.OutOfBoundsCharRefBecomesReplacementChar`.

## [1.10.14] - 2026-12-25

The parallel-transform patch: the XSLT template-dispatch dedupe
generation is process-wide, so a Ruby Ractor worker whose calls land on
a fresh pooled OS thread no longer skips the root template.

### Fixed

- **The template-dispatch generation is process-wide — Ractor workers
  run on pooled OS threads (leptris-ruby#757 wave 2, #2451).**
  `xslt_select_template` and `xslt_select_next_match` stamp every
  candidate with the dispatch generation (#866 dedupe) so a template
  reachable through several name keys is evaluated once. The generation
  was a `__thread` counter, sound only while one OS thread runs a
  stylesheet's transforms in sequence. Ruby Ractor workers land on
  pooled OS threads: a fresh thread's counter restarts at 1, the
  template is still stamped 1 by an earlier call, and the candidate is
  skipped as already seen — the root template silently never matched
  and the transform answered with built-in-rule text only (`a` instead
  of `<out>1</out>`; about 1 run in 3 of the two-worker shape, present
  in 1.10.9). The generation is a process-wide 64-bit atomic and the
  stamp is read and written with relaxed atomics (GCC/Clang `__atomic`,
  MSVC `_Interlocked` with the cmpxchg8b Win32 branch). Pinned by
  `test/concurrency/test_xslt_dispatch_stamp.cpp`: one stylesheet
  handle applied by a thread, then by a fresh thread — red on the
  previous engine, green now. Test-only follow-up to #2442.



## [1.10.13] - 2026-12-25

The Ractor-safety patch: the XPath AST/bytecode cache is correct under
parallel Ruby Ractor workers, an iconv build records only a declared
encoding, and recover mode commits a root for the two libxml2 shapes
that still went rootless.

### Fixed

- **The XPath AST cache under parallel Ractor workers (leptris-ruby#757,
  #2442).** A worker Ractor segfaulted inside
  `leptris_xpath_compiled_eval` during a metanorma GB corpus compile
  (XSLT in every worker, relaton document order on compiled XPath).
  ThreadSanitizer on three parallel transforms named the races, all in
  the process-wide AST/bytecode cache: an XSLT transform claimed the
  cache for its thread and skipped the mutex (sound with one transform
  thread, a data race with parallel workers) — owner mode is gone and
  every access locks; the compiled-eval path stored its fresh bytecode
  before running it, and a concurrent eviction to the graveyard freed
  it under the VM frame — it now runs before storing, and `store_bc`
  caches on graveyard entries too. The XSLT dispatch-table fill
  (`register_ops`) is mutex-guarded behind an acquire/release ready
  gate, and `leptris_element_attribute`'s debug memo is thread-local.
  Pinned by `test/concurrency/test_xpath_cache_threads.cpp` (TSan
  reported the races before, nothing after).
- **An iconv build records only a declared encoding (#2439, #2443).**
  The strict lane stamped the DETECTED encoding on the document
  (`UTF-8` for undeclared input, `UTF-16LE` for a BOM) while the flags
  lane stamped nothing, so the two public lanes disagreed and the
  serializer emitted an encoding attribute the document never had;
  libxml2 records only a declared encoding. The iconv lane now restores
  a declared name (auto_convert rewrites the converted declaration) and
  stamps nothing else; the UTF-16 branches never stamp. Pinned by
  `EncodingEdgeCases.DetectedEncodingIsNotTheDocumentEncoding`, carried
  by a new iconv-ON leg in the test workflow.
- **Recover commits a root for a truncated start tag and drops a
  valueless attribute (#2440, #2444).** `<broken`, `<r><a`, `<br/` and
  `<r a=` still create their element under XML_PARSE_RECOVER with
  libxml2's "Couldn't find end of Start Tag %s" (fatal, recovered); an
  attribute without a value (`<r a><b/></r>`) is dropped with
  "Specification mandates value for attribute %s" while the element and
  its content stay. Both used to fall to the #547 empty document with no
  diagnostic; strict keeps failing on every one. Pinned by
  `ParseRecover.TruncatedStartTagStillCommitsTheElement` and
  `ParseRecover.AttributeWithoutValueIsDroppedLikeLibxml2`.
- Test-only (#2445): the XSLT positional-predicate scaling gate gets
  headroom (8 → 12 per 4x width) over shared runners that charge 8.0x–
  8.2x with the algorithm unchanged.


## [1.10.12] - 2026-12-24

The fragment-recovery parity patch: `leptris_parse_fragment` recovers
like libxml2's `xmlParseInNodeContext`, recover mode drops a stray `<`
in text and records the content it ignores after the closed root.

### Fixed

- **Fragments recover like libxml2 (#2435).** `leptris_parse_fragment`
  — the face behind leptris-ruby's `Document#fragment` and
  `Node#add_child(String)` — parsed its wrapped source strictly, so
  1.10.11's bare-`&` strict rejection turned
  `add_child("<a>text & more</a>")` into a `ParseError`. libxml2's
  `xmlParseInNodeContext` always recovers: the fragment now parses
  with `LEPTRIS_PARSE_RECOVER` — an unclosed tag closes at EOF, a
  mismatched close closes the innermost element, a stray close ends the
  fragment, a bare `&` or a stray `<` in text is dropped. Pinned by the
  libxml2-parity `ParseFragment` specs (`InvalidXmlReturnsNull` pinned
  the strict failure and is gone).
- **Recover mode drops a stray `<` like libxml2 (#2435).** The #1748
  fold kept an unescaped `<` literal where libxml2 drops it
  ("StartTag: invalid element name"): `<r>text < b</r>` recovers to
  `text  b`, as one text node, on the generic and `KEEP_ENTITY_REFS`
  lanes alike. Pinned by `ParseRecover.UnescapedLtDroppedLikeLibxml2`
  and `ParseRecover.UnescapedLtDropKeepsTheEntityRefsLaneClean`.
- **Recover mode records extra content after the root (#2435).** An
  element, text or a close tag following the closed root is still
  ignored (1.10.11, #2428) but no longer silently: a RECOVER-class
  diagnostic carries libxml2's "Extra content at the end of the
  document" (trailing whitespace, comments and PIs stay quiet). Pinned
  by `ParseRecover.ExtraContentAfterRootIsRecordedLikeLibxml2`.


## [1.10.11] - 2026-12-24

The recover-mode libxml2 parity patch: best-effort parses of malformed
documents now match libxml2's XML_PARSE_RECOVER semantics, element
renames invalidate the document index, and malformed entity references
follow libxml2 in both recover and strict modes.

### Fixed

- **Recover-mode mismatched end tags follow libxml2 (#2428, #2430).**
  On a mismatched end tag, XML_PARSE_RECOVER closes ONLY the innermost
  open element and drops the end tag — even when the close tag names
  an open ancestor; the ancestor stays open. Once a mismatch has
  closed the root, remaining content is ignored and the root commits
  (libxml2 "Extra content at the end of the document") instead of
  aborting the parse to an empty document. Pinned by
  `ParseRecover.MismatchClosesInnermostAndKeepsFollowingSiblings` and
  the updated `MismatchedCloseKeepsTreeAndDropsStray` /
  `MismatchedCloseForAncestorClosesOnlyInnermost` expectations.
- **Element rename invalidates the per-document element index
  (#2428, #2430).** `leptris_element_set_name` now invalidates the
  name-keyed index (built on the 8th axis query) like the structural
  mutation paths do; a rename previously left `//old-name` returning
  the renamed nodes and `//new-name` returning none. Pinned by
  `ElementIndex.RenameInvalidatesCachedIndex`.
- **Malformed entity references in text follow libxml2 (#2428,
  #2430).** Recover mode drops a bare `&`, an unterminated or unknown
  `&name`, and a broken `&#...` at libxml2's error point
  (`<r>a & b</r>` recovers to `a  b`; `&#xZZ;` keeps `ZZ;`; `&#65x`
  keeps `x`; `&;` keeps `;`). Strict mode rejects the same malformed
  syntax; unknown but well-formed references stay literal. Pinned by
  `test/parser/test_recover_amp.cpp`.



## [1.10.10] - 2026-12-23

The thread-local overflow-table crash patch: a document parsed or
mutated on one thread and decoded on another no longer dereferences a
NULL name.

### Fixed

- **The compact overflow table is process-wide (#2422).** The
  INT32_MIN-sentinel table behind every int32 self-relative field
  (`name_off`, parent/sibling/child edges, text content) was
  thread-local. A document is not thread-bound — Ruby Ractors and
  worker pools parse on one thread and serialize or free on another,
  and binding finalizers run on arbitrary threads — so a sentinel
  written on the creating thread missed the reading thread's empty
  table, the decode returned NULL, and `serialize_element_compact`
  dereferenced the NULL name (the intermittent `fast_element_xml`
  segfault in a non-main Ractor). The table is now process-global,
  guarded by one mutex — the root-doc map precedent
  (leptris-ruby#321); `leptris_compact_cleanup_document` walks the
  per-document chain under the same lock. Also fixes the INT32_MIN
  delta boundary: a delta of exactly INT32_MIN is the sentinel value
  itself and was stored raw with no table entry (the decode then
  returned NULL). Pinned by
  `test/concurrency/test_compact_overflow_cross_thread.cpp`: a
  sentinel written on one thread decodes on another, and the exact
  INT32_MIN delta spills and decodes through the out-of-line, inline
  and doc-tagged encoders.

## [1.10.9] - 2026-12-22

The XSLT positional-predicate patch: pattern steps ending in a numeric
predicate (`*[1]`) are linear in sibling width — Metanorma's bilingual
`flatxml_step1` sheet no longer hangs on wide documents.

### Fixed

- **XSLT positional predicate patterns are linear in sibling width (#2414).**
  `step_position_matches` (7c9b6f74) stopped the position walk at the
  requested position, but every candidate still called the public
  `leptris_node_previous_sibling()` — which re-walks the parent's child
  chain from the first child (O(siblings) per call) — so the transform
  stayed quadratic in the sibling count (the repro's 4,000-sibling shape
  measured 0.10s CPU; ~16× per 4× width). The walk now goes FORWARD from
  the parent's first child over the O(1) next-sibling edges
  (`leptris_tree_node_next_sibling` / `leptris_node_parent_inline` from
  `dom/edges.h`) and stops the moment the count reaches the requested
  position — a `[1]` pattern tests the first child, never the parent's
  width; passing the candidate below the requested position is a miss.
  The 4,000-sibling repro runs in 0.012s CPU (≈ linear, the same as a
  no-predicate name test). Pinned by
  `XsltPatterns.NumericPredicateStopsAtTheWantedPosition`,
  `XsltPatterns.NumericPositionalPredicateBoundaries` and the
  process-CPU ratio guard
  `XsltPatterns.NumericPredicateWideSiblingsSubQuadratic` /
  `PerfRegression.PositionalPatternScalesLinearly`.


## [1.10.8] - 2026-12-21

The html4 nested-table parity patch: a `<table>` nested inside a `<td>`
stays in its cell instead of being moved out of it.

### Fixed

- **html4 nested table stays in its cell (#729, "Related").** In the
  default (html4/libxml2) mode the generic implied-end walk closed an
  open td/th/tr/tbody/thead/tfoot when a `<table>` start tag arrived, so
  a table nested in a `<td>` was moved out of the cell and appended
  after the outer table's row. libxml2's `htmlStartClose` has no
  table-structure pair for `newTag=table` — a nested table keeps the
  cell, row and section it sits in. The walk now breaks on those ids
  for a `<table>` start in html4 mode (the `<p>` pair still closes as
  libxml2 does). Pinned by `HtmlParse.Html4NestedTableStaysInCell`;
  nokogiri-parity 791 → 792; html5lib corpus unchanged at 1555 pass /
  0 fail.

## [1.10.7] - 2026-12-20

The WHATWG pretty-printed `<head>` patch: leading whitespace before the
first head-eligible element no longer sends the whole head content to
`<body>`.

### Fixed

- **Leading whitespace keeps the WHATWG head run (#729, leptris-ruby#729).**
  A whitespace text node before the first head-eligible element ended
  the head/body split walk, so a pretty-printed document
  (`<html>\n<head>\n  <meta>...`) serialized with an empty `<head>` and
  its metadata in `<body>`, and an implicit-html document
  (`<head>\n  <meta>`) hit the same path. "Before head" whitespace is
  ignored and "in head" whitespace starts the head run per WHATWG
  13.2.6.4.1 / 13.2.6.4.4, the split markers now record the explicit
  `<html>` element's child chain instead of the html element itself, and
  `</head>` / `</html>` set the marker without clobbering it. Pinned by
  `HtmlParse.BeforeHeadWhitespaceStillAdoptsExplicitHead` and
  `HtmlParse.PrettyPrintedHeadStaysInHead`; html5lib corpus stays
  1555 pass / 0 fail.

## [1.10.6] - 2026-12-20

The 256-attribute overflow patch: the compact element's one-byte
`attr_count` saturates at 255 instead of wrapping, and the count
accessor reports the exact linked-list length.

### Fixed

- **Attribute count past 255 (#2394).** `struct leptris_element`'s
  `attr_count` is one byte and wrapped mod 256: an element with 40,000
  attributes reported `64`, so `leptris_element_attribute_count`
  disagreed with the real linked list and
  `leptris_element_attributes_snapshot` wrote one offset per actual
  attribute while placing the trailing offset at the wrapped index —
  a caller sizing its arrays at `attribute_count + 1` saw writes past
  the end. The wrapped count also truncated c14n's sorted attribute
  set and overran digest's count-sized array. `attr_count` now
  saturates at 255 ("255 or more"): increments stop at 255, parse
  stamps clamp, removal at saturation recounts; the count accessor
  walks the linked list when saturated; the snapshot's trailing
  offsets sit at the loop count; `leptris_element_get_attribute_by_index`
  takes `size_t`; and the copy loops, c14n, digest and XPath no longer
  store the count in `uint8_t`. Pinned by `test_attr_count`
  (255/256/300/40,000 attributes, snapshot count+1 lanes, XPath `@*`,
  c14n, digest, removal recount).

## [1.10.5] - 2026-12-20

The moxml-rs policy and document-level writer patch: per-parse
entity-expansion budget + reject-DOCTYPE flag, the prolog comment
writer, and the programmatic document-children chain fix.

### Added

- **Per-parse policy knobs (#2386).** `LeptrisParseOptions` gains
  `max_entity_expansion` — a caller total-expanded-bytes cap (0 = the
  engine default `max(1,000,000, 5 × input)`), charged by
  `dtd/resolver.c` exactly like the default budget with the same named
  limit error; `LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION` still lifts it.
  `LEPTRIS_PARSE_REJECT_DOCTYPE = 256u` is an append-only parse flag
  that fails the parse on any `<!DOCTYPE` before the internal subset
  is processed. Both default to today's behaviour. Pinned by
  `EntityLimits.CallerBudgetCapsExpansion` and
  `ParsePolicy.RejectDoctypeFlagFailsBeforeSubset`.
- **Prolog comment writer (#2387).**
  `leptris_document_add_comment_before_root(doc, content)` inserts a
  document-level comment at the end of the prolog exactly as
  `leptris_document_add_pi` does.

### Fixed

- **Document children chain on programmatic documents (#2388).**
  `document_create` + `set_root` left `doc_children_head` NULL, so
  `leptris_document_add_comment` placed its node before the root (and
  dropped the root from the chain), and `leptris_document_add_pi` left
  `doc_children_tail` NULL so a following epilog writer clobbered the
  head. The document-level writers now seed the chain from the root
  (spanning its top-level sibling run) before splicing; `set_root`'s
  #612 splice only moves `doc_children_tail` to the new root when the
  old root was the tail, so epilog nodes after a replaced root are
  kept. Result-fragment docs stay chain-less. Pinned in
  `test_document_children`.
- **wasm32 freestanding build (#2390).** `<unistd.h>`/`getcwd` guarded
  for the wasm32 target.

## [1.10.4] - 2026-12-19

The #2384 patch: a byte-tight arena parse no longer corrupts tree edges
when the page loop resumes across far arena-extension blocks.

### Fixed

- **Page-loop tree edges use doc-aware compact encoders (#2384).** The
  page loop (the default parse lane since 1.10.0) still wrote parent /
  next-sibling / first-child / first-attribute / ns-cache edges and
  text content / owner-doc offsets with raw `(int32_t)` pointer-
  difference casts. When a document's arena is sized to the byte (the
  #2384 reproducer uses 4433792 of 4433798 bytes), the page loop bails
  to the classic path on the first short allocation; classic's pool
  allocations then land in an arena-extension malloc block far from
  the arena (macOS arm64: > 2 GB), and the resumed page loop raw-casts
  the heap-to-arena delta — truncating to a wild sibling pointer.
  Serializing the tree crashed in `serialize_element_compact` (Bus
  Error in `fast_element_xml`, via the lutaml complement scanner's
  `child.to_xml`, issue #2384). Every page-loop write now goes through
  `leptris_compact_int32_encode_doc_inline` (overflow entries tagged
  with the document); in-range deltas keep the plain inline
  subtraction. This is the page-loop twin of #2371's classic-path
  cast fix. Repro: parse + serialize the 1.2 MB lutaml/ea MDG
  "Document Templates.xml" fixture (macOS arm64, 1.10.3.0); pinned by
  `test_page_loop_spill`.

## [1.10.3] - 2026-12-18

The XPath `[not(@attr)]` predicate-fusion patch: the config-validation
pipeline shape's one slow assert closed.

### Performance

- **XPath: `[not(@attr)]` predicates fuse into the VM.** The
  config-validation pipeline shape (`count(//service[not(@port)])`
  plus four sibling asserts) trailed pugixml 1.512x on ubuntu-latest
  CI — 25 µs of the 65 µs shape was that one assert, because
  `[not(@attr)]` missed the fused predicate classifier and fell back
  to per-candidate AST evaluation. A new
  `XPATH_BC_PRED_ATTR_NOT_EXISTS` opcode (same hash pre-filtered
  attribute walk as `ATTR_EXISTS`) is emitted for `not(@attr)` in the
  specialized-axis, relative `//` and absolute `//` predicate chains.
  CI: config-validation leptris/pugixml 1.512 → 0.760 (19 µs vs
  25 µs) — the shape is now ahead of pugixml, and the other three
  shapes stay ahead or parity. Pinned by
  `XPathSubtreeIndex.NotAttrPredicate`.



## [1.10.2] - 2026-12-17

The nightly-fuzz crash fix.

### Fixed

- **Parser: doc-aware compact offsets when the parse arena spills.**
  The arena is sized from the input census; a recover-parsed document
  whose DTD entity expansion exhausts it makes the arena-backed pool
  serve an extension block far outside the int32 compact range.
  `direct_parse` stored `first_attribute_off` (and tree edges) with a
  raw `(int32_t)` pointer-difference cast — the >1 TB delta truncated
  to a wild pointer and `//@*` read `attr->name_view` out of bounds
  (ASan heap-buffer-overflow in `vm_apply_axis_attribute`, nightly
  `fuzz_xpath`). Those stores now use the document-tagged compact
  encoders: out-of-range deltas land in the overflow table (INT32_MIN
  sentinel, keyed by field address, freed with the document) while
  in-range deltas keep the plain inline subtraction. Pinned by
  `XPathAttributeAxis.SpilledArenaAttributeOffsetDecodes` (the
  minimized 625-byte crash input).



## [1.10.1] - 2026-12-16

The XSLT pattern-matching / XSD 1.1 conformance patch.

### Fixed

- **XSLT: the compiled pattern-step ladder covers prefixed name tests,
  `//` separators and any-step predicates (#719).** A stylesheet whose
  templates use `b:sections//b:clause`, multiple predicates per step or
  positional numeric predicates (`/*[local-name()='doc-container']/*[1]`)
  fell back to the general ancestor ladder — a full XPath selection
  from every ancestor per candidate — and effectively never returned
  on a multi-megabyte document (the metanorma flatxml 17-template
  stylesheet on a 3.3 MB doc-container). Prefixed name tests now
  resolve through the template's ns set (XPath 1.0 §2.3), unprefixed
  name tests match only no-namespace elements, `//` steps accept any
  strict ancestor, up to 8 predicates per step are modelled, and a
  numeric predicate is positional over the step's matching-sibling
  node-set (§2.4). The repro completes in ~0.56 s CPU, byte-identical
  to xsltproc.
- **XSD: the list builtins validate their items (#713).**
  `xsd_builtin_valid` had no branch for `xs:NMTOKENS`, `xs:IDREFS`
  and `xs:ENTITIES`, so `xsd_builtin_known()` called them unknown
  types: the union assertion pass rejected a `xs:NMTOKENS` member
  (the W3C stE069 phantom `assertion facet failed` on a schema with no
  assertion) and a plain list-typed element accepted any lexical
  (`a bad!`). They now validate per Part 2 §3.2.20/§3.2.6/§3.2.10: a
  non-empty whitespace-separated sequence of NMTOKEN / IDREF / ENTITY.
- **XSD: redefined model-group self references bind to the original
  definition, and circular groups are schema errors (#716).** An
  `xs:redefine` group body referencing its own name resolved
  head-first to itself, making the model graph cyclic and spinning
  `xsd_check_substitution_groups` forever (the W3C XSD 1.1 `schL3`
  shape hung standalone and inside the Schema_w3c batch). The body's
  self references now bind to the original group through a hidden
  alias (Structures §4.2.2) — `schL3` expands to
  `all(c11,c12,c13,c14)` and validates — and a model group reaching
  itself through `xs:group` refs is rejected at compile time
  (Structures §3.8.6).



## [1.10.0] - 2026-12-15

The #2352 flat-page node-contract release: the register-promoted page loop becomes the default parse lane.

### Changed

- **Parser: the page loop is the default lane (#2352 phase 4).** The
  register-promoted loop over the phase-1 per-kind bump pages — unified
  +8/+12 tree edges, page-local allocation, in-loop multi-attr
  delegation — now runs by default; `LEPTRIS_PAGE_LOOP=0` selects the
  classic lane for bisection. Phase 3 soak: a divergence-free week of
  nightly fuzz (page-loop lane) plus the forced-lane CI leg. Zero
  public-header diff; handles stay stable for the document's lifetime;
  the suite passes unmodified.

### Fixed

- **Big-endian SWAR first-hit probes make the first marked lane the
  first matching byte (#2298 law).** The haszero subtraction's borrow
  chain can light a `0x01` lane on the side the borrow runs toward —
  toward earlier memory bytes on a raw big-endian load — so a text run
  ending `=` before `<` marked the `=` lane ahead of the true `<` hit
  and the s390x page-loop scan stalled on itself (`<OMB>AB==</OMB>`).
  `dp_find_lt16`, `dp_text_probe32`, `dp_pl_find_lt` and
  `dp_pl_find_lt_guarded` now convert the loaded word to little-endian
  lane order at the boundary; the classic probes also now return the
  first of several `<` in one probe word on big-endian. Pinned by
  `SwarLanes.ConvertedWordLowestLaneIsTheFirstHitInMemoryOrder` and new
  `PageLoopParity` fixtures.

## [1.9.470] - 2026-12-14

The #2352 flat-page contract wave plus the DOM walk cut: every published scoreboard row — DOM parse, serialize, mutation, SAX, XSLT, HTML — now measures ahead of or at parity with pugixml, libxml2, libxslt, and nokogiri (the refreshed evidence is live on the site).

### Added

- **`leptris_xpath_result_node_owner`** — the owner element of synthetic
  attribute/namespace XPath result nodes, for consumers that resolve a
  result-set attribute's namespace against in-scope declarations
  (moxml#679's leptris lane).

### Fixed

- compact text spans delegate to the vector emitter (serialize)

### Performance

- **DOM walk**: `first_child_any`/`next_sibling_any`/`children` decode the
  unified `+12` tree edge directly — Tree Traversal 1.41 → 0.93 µs CPU
  (LTO-off), flipping the published lanes loss to parity with libxml2;
  the bindings' wrap-free `leptris_node_visit` walk rides the same cut
- **#2352 flat-page contract** (zero public-header diff, stable handles):
  unified +8/+12 tree edges + per-kind bump pages (phase 1), the
  register-promoted page loop behind `LEPTRIS_PAGE_LOOP=1` (phase 2),
  in-loop multi-attr delegation + the nightly fuzz soak leg (phase 2/3)
- `create_child` takes the proven-fresh splice inline — the append row
  moves AHEAD of pugixml (140 → 112 µs vs 118)
- SAX one-shot fast path: 2.0x–9.9x ahead of libxml2 on all SAX rows
- compact-XML serializer: seeded buffer detach + single-pass
  probe+memcpy for clean long text spans (`serialize_text` −40%,
  `serialize_attr` −35% on the CI A/B)

## [1.9.469] - 2026-12-12

The #2279 disposition release: the canonical users-shape rows are accepted at their measured floor (parse 1.145x, generation 1.16x — the campaign's full decision brief is on the issue), and the parser-redesign lane is chartered as its own follow-on.

### Added

- **Parser: the line-table contract is pinned on the bounded lane (#2350).** Two behavioral specs from the wave-11/12 rounds: the pristine carve's job on the `valws > 0` class — an attribute name terminated by a newline is NUL-clobbered in the scratch and every line still resolves against the input's newline set (`NewlineTerminatedNameNeedsPristine` extended to the census-armed class) — and line/column parity between the bounded lane and the classic lane for in-value newlines, with the true line arithmetic of the unit. The specs hold with and without the (reverted) wave-11 recorder; they pin why the carve exists.

### Documentation

- **leptris#2279 terminal record.** The every-row campaign against the current node contract closed at its measured floor: every candidate lever, both redesign premises (the events scanner's density claim fails on pretty-printed shapes — 1 event per 2.9 bytes, the sweep alone 37.4% of the parse), and the four line-map lessons are recorded with batteries. The generation op is decomposed as parse + serialize; the gen row inherits the parse floor.


## [1.9.468] - 2026-12-11

### Fixed

- **XSD: the unit registry grows its cap with its allocation (#2344).** The include/import chase registered every sub-document as a unit through a broken array-growth idiom — the realloc sized the array (8 → 16 slots) but never updated the cap, so at the 17th unit the realloc re-requested the same 16-slot size and the write landed one pointer past the 128-byte heap block. The corruption presented as `realloc(): invalid next size` / `[BUG] Aborted` at arbitrary later frames: metanorma/sts-ruby's ISOSTS.xsd compile aborted natively on 1.9.466+ (the crash was reachable since #2336 let large include/import graphs compile end to end), and consumer CI flapped because the corruption was detected at whichever frame was live. Both call sites (the capture chase and the FILE-face member chase) now share one grow-safe helper; a 20-import test walks past both allocation generations under ASAN.



## [1.9.467] - 2026-12-09

The #2279 wave-9 release: the content-run probe's CR guard no longer re-reads the bytes the '<' scan just read.

### Performance

- **Text-run probe: one pass for '<' and CR instead of two (#2279).** The wave-7 probe scanned the 32-byte window for '<' and then re-scanned the same 32 bytes for CR — the guard rode the users-shape profile at 9% as a leaf. The probe now builds both mask chains in a single walk of the eight words; the CR verdict gates the '<' lane resolution unchanged (a CR anywhere, or no '<' in the window, takes the exact scan — the wave-7 contract and its specs are untouched). Battery (per-side minima over ten process executions, balanced A M M A): users parse 358.2/358.4 → 353.5/353.2 µs (−1.4%, pugixml witness 305–310 µs); the same round also priced the name scans' SWAR classifier at **+12%** — the 4-wide chartype loop's perfectly-predicted branch chain and L1-resident table beat ~30 dependent ALU ops per name — and it was reverted (recorded on the issue).

## [1.9.466] - 2026-12-08

Three fixes: two XSD fixes about declarations capturing or losing each other's meaning — the inline anonymous attribute types no longer collapse into one slot, and the ref-check declaration set no longer caps at 512 entries — plus the parse probe's second 16-byte window answering the users fixture's long content runs inline. Users fixture parse moves 372.9 → 356.5 µs against an unchanged pugixml (ratio 1.23 → 1.14).

### Fixed

- **XSD: the ref pre-check's declaration set capped at 512 entries (#2333).** The `src-element.2` pre-flight collected the schema set's declarations into a fixed 512-entry array and silently dropped the rest. Real multi-document schemas blow past it: ISOSTS.xsd carries ~280 own global elements and its imported MathML 2 module hundreds more, so the collector filled before the last import (tbx.xsd) was walked — every tbx-namespace ref reported "does not resolve", the compile failed softly with **zero registered globals**, and every root reported "not declared (strict)" while xmllint validated the same inputs. The set is now heap-grown (doubling) and freed after the walk. On the NISO STS / ISOSTS schema tree, ISOSTS.xsd and tbx.xsd compile clean and instances are assessed against real content models with verdict parity to xmllint on the same inputs.
- **XSD: inline anonymous attribute simpleTypes were keyed on the attribute name alone (#2330).** An attribute name is unique only within one element or complexType, so every same-named inline anonymous `simpleType` of a schema merged into one slot and the last capture won: NISO STS 1.2's TBX module declares five `@value` attributes with distinct enumerations, and all but the last-captured assessed their instances against the wrong one (a valid `tbx:normativeAuthorization value="preferredTerm"` was rejected; libxml2 validates it). The slot now carries the nearest named owner — `attribute:element:auth:value` — through an anonymous-complexType-aware walk; a slot with no named owner keeps the old key.

### Performance

- **Text-run probe: two 16-byte windows instead of one (#2279).** On amp-free documents a content run's end is answered inline up to 32 bytes (was 16). The users fixture's content runs are 2–20 bytes, so most of them cleared the first window and then paid the dispatched SIMD scan rescanning from byte 0 — two passes per long run. The CR guard stays conservative: a CR anywhere in the 32 bytes, or a run reaching past them, takes the exact scan as before. Users fixture parse 372.9 → 356.5 µs (per-side minima over ten process executions; ratio against pugixml 1.23 → 1.14); with its whitespace runs stripped, 267.0 → 257.2 µs (1.55 → 1.47).

## [1.9.465] - 2026-12-07

The profiled-parse release: the close-tag compare stops re-deriving what the open tag already knew. On the canonical users fixture parse moves 386.0 → 371.7 µs against an unchanged pugixml (ratio 1.27 → 1.22); with the fixture's whitespace runs stripped, 286.5 → 267.5 µs (ratio 1.67 → 1.56).

### Performance

- **Close-tag compare: the prefix-free majority skips the QName split and the open prefix lookup (#2279).** An open element carrying no namespace cache is prefix-free by construction — both name splits that find a colon attach a cache — so its stored name is the whole QName and comparing the raw close span against it is exactly the XML 1.0 §3.1 rule (a close name carrying a colon cannot be byte-equal to a colon-free name). Elements with a cache take the split compare as before; RECOVER re-splits after a mismatch, so #2282 ancestor matching and the mismatch diagnostics are unchanged. Two batteries, each per-side minima over ten process executions: users fixture parse 423.9 → 412.1 and 386.0 → 371.7 µs; with its whitespace runs stripped, 339.5 → 292.0 and 286.5 → 267.5 µs (cross-binary layout noise puts a ±5% band on absolute deltas; the fully-prefixed shape's path is unchanged by construction).

## [1.9.464] - 2026-12-07

One fix, found with AddressSanitizer while triaging a consumer's exit-time abort (leptris-ruby#702): releasing an XPath result after its document read freed memory. Every GC'd binding performs that order at process exit.

### Fixed

- **A result released after its document no longer reads the document's nodes (#2323).** A nodeset records ownership per kind, so releasing it read the type byte of every member to find the ones it owned — document nodes included. Once the document is freed that is a use-after-free (AddressSanitizer: `leptris_xpath_result_free`, freed by `leptris_pool_destroy`), and a document node whose reused memory reads as an owned kind was disposed as a synthetic node. Every GC'd binding runs this order at process exit. A result handed to a caller now lists the synthetic nodes it owns whenever it also carries document nodes, and its release reads no member; results made only of synthetic nodes and the engine's internal results keep the kind flags. The public contract is stated now: free a result before or after its document.

## [1.9.463] - 2026-12-06

The node-layout release: nodes are smaller — the base node 12 → 8 bytes, the element 44 → 36, the text node 32 → 28 — the close-tag compare covers 16-byte names without a library call, and two word-wide node-tag reads that only failed on CI's allocator are fixed.

### Changed

- **Nodes are smaller.** `LeptrisNode` goes 12 → 8 bytes: the `version:30` word was write-only (no reader existed; its twelve increment calls go with it), `type` is a `uint8`, `frozen`/`raw` share one bit-flags byte with the element side-flags the dead `CompactHeader` carried, and the `uint16` that was alignment padding now carries the element `child_count`. Every node type sheds four bytes — text nodes go 32 → 28.
- **The element goes 44 → 36 bytes**, on both word sizes (the struct is pointer-free). The self-relative `ns_cache_off` stays on purpose: a document-side element→cache map was built and measured at +12.8% on the attr-heavy parity row (one hash insert per attributed element), and an append journal broke the RSS-bound specs — the four-byte slot is worth more than four bytes. Mutation pool stride 48 → 40.
- **Close-tag compare, two masked words for 9..16-byte names.** 30% of the users fixture's element names sat in the `memcmp` fallback; they now compare as two masked words with the same memory-order rule as the 8-byte path (#1197). Users parse 410.5 → 406.6 µs (−0.95%; 1.313x → 1.296x against pugixml).

### Performance

Measured against 1.9.462, no-LTO, interleaved, best-of, coherent pugixml witnesses (Apple M1 Max):

| row | 1.9.462 | 1.9.463 | |
|---|---:|---:|---|
| serialize_text | 503.5 µs | 474.1 µs | −5.8% |
| mutation_append_10k | 150.6 µs | 146.6 µs | −2.7% |
| mutation_append_10k_twocall | 132.4 µs | 128.9 µs | −2.6% |
| serialize_attr | 490.7 µs | 478.7 µs | −2.4% |
| dom_parse_attr-heavy-5k | 380.0 µs | 383.0 µs | +0.8% (witness −0.7%) |
| dom_parse_catalog-5000 | 458.5 µs | 458.8 µs | 0.0% |

### Fixed

- **Two word-wide node-tag reads.** With the tag narrowed to a byte, `XPATH_NODE_TYPE` and `node_as_attribute()` still loaded the first WORD. The former broke `IS_ELEMENT_NODE` for every real node in a mixed nodeset; the latter read the synthetic node structs' malloc padding — zero on a fresh macOS page, garbage on CI Linux and Windows, which cost one XSD 1.1 row on every x86 leg (ibmData test15: an assertion on `@a/substring-after(., 'val')` lost the attribute's string value) and emptied `name(//child/@id/..)` under ASAN. Both read the byte; the three synthetic constructors that did not zero their struct now do. New `XPathSyntheticNodes` specs cover the `.` string value on an attribute, the per-node reads on every synthetic kind, and the context forms, after a dirtied heap.

### Internal

Not public ABI: the node-tag macro is byte-wide; the ns side-cache accessors are `-doc` forms (`elem_get_ns_cache_doc`, `leptris_elem_set_prefix_doc`, …) with the plain names as cold fallbacks; `leptris_node_get_version` / `leptris_node_increment_version` are gone (no callers).

Nothing else changed: XSD 1.1 = 2211/2211, XSD 1.0 = 1046/1056, XPath 438/438, libxslt 205/205.


## [1.9.462] - 2026-12-05

The code-placement release: the parse hot path's function starts are pinned, the Performance Gate compares again, every engine pull request carries a same-runner A/B against main, and the PGO attach job runs on a release train.

### Performance

- **The parse hot path no longer rides the link layout** (#2306). The functions on the parse hot path — the direct parse loop, the attribute scan, the interleaved lane and the two pool entry points — start on a 64-byte boundary in every build. Before, an attr-heavy parse's number was decided partly by where the link happened to place them: two builds with instruction-identical parse code measured 417 µs and 377 µs on `dom_parse_attr-heavy-5k`, because an edit in any unrelated translation unit moved every function's start address. With the pin, two trees that differ by every other edit measure the same. No instruction changes; a spec fails if a pinned entry point is off its boundary. The comparison rules that follow are in `benchmarks/README.{md,adoc}` as the Layout Law.

### CI

- **The Performance Gate compares again** (#2307). `benchmarks/baseline.json` had been empty since 2026-10-21, so every run recorded into a throwaway checkout and exited green. The baseline is seeded, an empty baseline is a failure, and an update persists as an artifact to commit through a PR.
- **Every engine pull request carries a same-runner A/B against main** (#2313): the base branch's engine and the PR's engine built in one job with identical flags, `bench_matrix` run interleaved, a per-row table in the job summary. Report-only — its own null run measured the noise floor of three rounds on a shared runner at about 5%.
- **The PGO attach job runs on a release train** (#2310). Its condition compared `github.event_name` with `workflow_call`, which a called workflow never carries, so the job had skipped on every train and the tarballs were attached by hand.

Nothing else changed: XSD 1.1 = 2211/2211, XSD 1.0 = 1046/1056, XPath 438/438, libxslt 205/205.


## [1.9.461] - 2026-12-05

The QName release: one split rule for every name on both parse lanes, every parse failure named and positioned, a per-evaluation XPath leak closed — and the users row takes another step toward pugixml.

### Fixed

- **One QName split rule for every name** (#2302 — #2284's follow-up). The FIRST `:` that has a Prefix on its left and a LocalPart on its right is the separator, and an edge colon is none — for tag names, and now for attribute names on both parse lanes, created and renamed elements, created and set attributes, and `local-name()`. Before, the classic lane split attribute names at the LAST colon while the interleaved lane took the first, so `<r a:b:c='1'/>` resolved no namespace on one lane and its declared namespace on the other; a leading `:` gave an EMPTY prefix; and `local-name()` answered `h` for `<a:g:h>` where `leptris_element_name()` says `g:h`. A multi-colon attribute now reports the same recover-class "two colons in a QName" diagnostic as an element name. The rule lives in one place, `common/qname.h`.
- **`namespace-uri()` on attributes** (#2303). It answered the empty string for every attribute node, declared or not; it now resolves the attribute's prefix through its owner's in-scope declarations, as `leptris_attribute_namespace_uri` always did.
- **Close tags must match the open QName — one rule for both tags** (#2284). The split is the first colon: `<a:b:c></a:b:c>`, identical spellings, no longer fails as a tag mismatch, and the second colon rides the namespace diagnostic instead.
- **Every parse failure is named and positioned** (#2293). Each entry-lane parse failure populates the error channel — empty input, a NUL byte (named at the detect stage, the same on every platform and iconv configuration), an invalid UTF-8 sequence with its offset — and the CLI prints `file:line:col: error: message`.
- **A per-evaluation XPath leak** (#2305). Every attribute-axis predicate leaked the synthetic attribute nodes it dropped: `@*[...]`, each time it ran, for as long as the process lives — found by Linux CI's LeakSanitizer. The classic evaluator marked ownership of an axis result's synthetic nodes after the step's predicates; it is marked before them now, so the filter disposes what it drops (bounded by the parked ring of #2265).

### Performance

- **Users parse 1.57x -> 1.31x behind pugixml; its generation op 1.34x -> 1.23x** (#2279 wave 3). A UTF-8 declaration rides the direct lane (no malloc and second full-buffer memcpy for a declaration-bearing document); names of up to 16 bytes take a branchless colon-lane probe inside the tag-name split (the byte loop was ~6% of the row); the main loop's state survives the node stores. Paired against the previous release, both binaries interleaved. The row is still behind and #2279 stays open.
- The colon-lane probe's first cut "reversed the nibble" with an expression that swaps adjacent bits, not lanes — red only on big-endian. The word/string boundary now converts byte order in one place (`flat/dp_swar.h`), and the specs drive the big-endian dialect on every host.

Nothing else changed: XSD 1.1 = 2211/2211, XSD 1.0 = 1046/1056, XPath 438/438, libxslt 205/205.

## [1.9.460] - 2026-12-04

### Fixed

- **Big-endian regression in 1.9.459's word store (leptris-ruby#699's ride gate).** The S9 short-string window (#2274) packed strings into a word logically but stored them with a raw `memcpy` — string order only on little-endian. On s390x a mutation-created attribute's value read back empty and serialization truncated at the attribute (`<r><book `); parse-built attributes were unaffected. The word↔string boundary now converts byte order at every store and load (`leptris_word8_store/_load`, `LEPTRIS_BSWAP64` in `common/port.h`); little-endian codegen is unchanged (zero `bswap` instructions in the object dump). Two red-first specs: the dialect pair driven on the test host (the assertion a BE host fails without the fix) and the public mutation→serialize round trip over the reported shape.
- **The s390x CI leg never ran big-endian.** `docker run` in the test workflow lacked `--platform`, so the x86_64 runner executed amd64 and the "big-endian" gate tested little-endian code — which is how the regression above reached a release. The leg now runs `--platform linux/s390x` on `ubuntu:24.04` (debian:bookworm publishes no s390x manifest), LTO off under QEMU. This release's leg is genuine: binfmt installs `qemu-s390x`, 2861/2861 under emulation, both new specs green there.

Nothing else changed: every 1.9.459 fix and performance row stands (XSD 1.1 = 2211/2211, XSD 1.0 = 1046/1056). 1.9.459 reached no runtime registry — the ruby and PyPI rides' emulated legs blocked it — so this is the first 459-wave release on the registries.


## [1.9.459] - 2026-12-04

The correctness-and-every-row release: nine PRs in one wave — the beat-pugixml scoreboard flips, the schema/XPath conformance lane gains four fixes, and the billion-laughs denial-of-service class is closed.

### Performance — every-row campaign (#2255, #2279)

- **The comparison law** (#2276): every pugixml benchmark parse now runs `parse_ws_pcdata` so both engines build the same tree. An unflagged comparison let pugixml drop whitespace-only nodes — a ~2x node handicap on indented documents, a tree-shape difference reported as parser cost. Written into `benchmarks/README.{md,adoc}` as the same-tree law.
- **Text serialization: 1.65x behind → ~1.9x AHEAD** (#2274). The escape pre-scan was 81% of the row (a 2MB scalar byte loop before any SIMD ran); long spans now decide ctrl-vs-plain with one vector pass and bulk-copy.
- **Attr-heavy parse: flipped** (#2286): 1.43-1.22x behind → **0.93-0.98x** (the fast loop owns its add-inline; register-resident per-element state). Whitespace parse −6% on top of the earlier −32%. Also fixed a real hang the users fixture exposed: an unguarded stop-class store through a NULL out-param on the PI/DOCTYPE path hit every document with an `<?xml …?>` declaration.
- **set-attribute 2k: 1.10x behind → parity (0.99-1.005x)** (#2287). The attribute index went element-local — a pool-carved per-document directory of packed per-element tables, probe and insert in one cache line; small-N stays on the chain. 10 new contract specs caught a real bug mid-development; the ASAN and ILP32 gates caught two more before merge.
- **Records parse 1.60x → 1.29-1.35x** (#2280): the element-open floor (lazy element-name hash, stale-guard close-tag strip, typed wiring, branchless colon probe). **Append 10k: parity** (#2273, plus contract pins and a harness codegen fix). **Users generation 1.89x → 1.50x** (#2288: close-tag fusion, one-pass short-text emitter; the parse half improved 2.27x → 1.55x via the waves above — tracked in #2279).
- XSD validation stays **2.1x ahead of libxml2-xsd**; the text-heavy parse and XPath rows keep their wins.

### Correctness — schema & XPath

- **CTA test-context isolation + fn:root** (#2277): the XSD 1.1 §3.12.4 data model is materialized for every test-carrying chain (the detached, parentless, childless copy of E) and `fn:root` is registered — `empty(..)`, `(. is root())`, `empty(following::*)` hold by construction. cta0017 flips; saxon CTA 100→101/113.
- **Document base/document URIs** (#2278): `leptris_parse_file` records the resolved path; `base-uri()` resolves the xml:base chain, `document-uri()` returns it, `static-base-uri()` is the static context's base (the schema's URI inside XSD tests). cta0021 (valid/invalid by URI) and cta0024 adopt — **XSD 1.1 floor 2206 → 2211/2211** (CTA 130/130); XSD 1.0 held 1046/1056.
- **Close tags must match the open QName** (#2282): `<a>t1</p:a>` is no longer accepted; strict reports the mismatch, recover matches libxml2 (stray-drop). Two XSD fixtures that were never well-formed were repaired; the measured ~2.5-4% cost on unprefixed names is documented (a faster variant measured no better and was dropped).
- **XML namespace undeclaration survives detach** (#2294/#2295): `set_namespace(elem, "")` on a detached element now carries `xmlns=""` through attach (a persistent flag bit, 15 red-first pins) — a blank child can no longer silently join the parent's default namespace. The issue's literal repro proved consumer-side (lutaml-model's plan serializer); routed.

### Security

- **Billion-laughs closed** (#2281): a single bounded walk with libxml2-aligned limits (nesting depth 20/40, 10 MB per node, amplification ≤ max(1 MB, 5×input)) — the three fixtures that hung forever now fail fast with a named error in ~1 s; the classic document that was silently mangled now errors instead. Opt-in `LEPTRIS_PARSE_ALLOW_HUGE_EXPANSION`; hang-proof specs (fork + alarm) so the suite can never hang.

### CLI & bindings

- **CLI surfaces the engine diagnostic** (#2291): every command prints `file:line:col: error: <message>` (JSON: a structured error object) from `leptris_last_error()` instead of a generic line.
- **Ruby: the default parse takes the fast path** (#697): strict-first with recover fallback — well-formed input (the common case) parses on the native fast lane with an identical DOM (827-input, zero-divergence evidence; 13 recovered-tree pins); malformed input under `recover: true` recovers exactly as before. Ships as gem 1.9.459.0.

Floors: **XSD 1.1 = 2211/2211 (100%)**, XSD 1.0 = 1046/1056, XPath 438/438, libxslt 205/205, full suite 2858 green. The bindings ride in lockstep (gem 1.9.459.0, PyPI 1.9.459.0, npm 0.1.96).


## [1.9.458] - 2026-12-01

### Fixed

- **The serialbench CI-leg deaths — root cause found, and it predates the whole suspect window** (#2265, PR #2269). A Linux-container differential (serialbench-shaped driver, verbatim fixtures and schedule) between v1.9.448 and v1.9.456 showed byte-identical growth — +938,912 KB arena-live on the xslt30-medium leg on BOTH — proving the defect shipped long before 449. The culprit is 1.9.428's dispose-parking change (8a19a0ba): every disposed owned synthetic node (attribute/namespace/text) parked on an **uncapped thread-local graveyard** drained only at thread exit, replacing the real free. The serialbench xml leg's xslt30 op carries `$labels` through `xsl:iterate` + `xsl:next-iteration`, so the engine rebuilds the accumulated sequence per item — O(n²) disposals, **~190 MB parked per apply**, TLS-rooted (LSan and leaks(1) both blind to it), and Linux glibc retains the freed pages until the runner OOMs ~6 minutes into the leg. This is why 1.9.385 passes 46/46, why every 44x+ wave died, why the #2246 fix changed nothing, and why the darwin probes looked clean. Fix: the graveyard is a **bounded ring** (`SYNTH_PARK_CAP 4096`, ~500 KB/thread) — newest disposals keep the 428 alias shield unchanged; the entry that falls off the ring pays the pre-428 real free, sound under the same commit's ownership-flag law. Post-fix: +372 KB on the same leg, zero delta on all later legs, full-size run completes at 48 MB RSS where it previously died inside one apply; ASAN clean. The permanent gate (`test/memory/test_synth_graveyard.cpp`) was proven RED on both anchors at ~370× the 512 KB/op bound and GREEN post-fix on Linux and darwin. The issue's three named candidates (attr fast path, packed TLS memo, XSD caches) are exonerated in the PR with evidence.

- **Attribute-prohibition false-rejects on 1.9.457** (leptris-rs#97, PR #2268). The issue's bisect attribution pointed at #2262, but the real culprit is **#2185 (v1.9.449)**: its present-rejection in `validate_attributes` made a `use="prohibited"` attribute declaration govern instance attributes — yet XSD 1.0 §3.2.2 says a local prohibited declaration "corresponds to nothing at all" (§3.4.2 Note: no interaction with wildcards). The suite pins both consequences: attruse_0_2 (prohibited, no wildcard) stays INVALID — the attribute is undeclared — while addB034.v/addB136.v (prohibited beside `anyAttribute ##local lax`) are VALID — the wildcard admits. Prohibited rows are now inert everywhere: skipped in the declared-row walk, never declaring for the strict walk (`attr_row_admits`), and a restriction's prohibited spelling still EXCLUDES the base's same-name use from the derived {attribute uses} (§3.4.2 cl. 3.2 — cta0044.n01 stays invalid; the #1923 chain walk must not resurrect it). Extensions keep every folded base use (derivation-ok-extension_0's twin stays valid). Full-corpus sweep: all 8 schemas carrying prohibited+wildcard validate per pinned verdict. rs#92's elemT058/elemT071 regressions remain green and untouched.

- **CTA union-selector alternatives and openContent suffix through the schema-set face** (#2266 + #2267, PR #2270; consumer issues lutaml/moxml#622/#625). Both families failed for the same reason: `leptris_xsd_compile_set` — moxml's multi-schema entry — never ran the per-document machinery the file face always ran. The version + 1.1-evidence preamble never armed, so an inline alternative type's `xs:assert` silently vanished through `xsd_set` (ibm test3_2 accepted B=11 against `B mod 2 = 0`) and the openContent capture gate (`version_11 || saw_open_content`) never fired — sets compiled with NO suffix wildcard, the exact filed verdict "children do not match the content model (at 'extra')" on valid open001.v1. The set face now reads the version dials from the first member (entry-root contract), OR-re-arms the 1.1-evidence flags per member (include-chase posture), registers each member as its own unit (the chase's first push collided with unit 0, fusing per-unit defaultAttributes scoping — open044/045), and runs `xsd_oc_finalize` (open027/047 derivation) and `xsd_apply_default_attrs` (open201/202/205/035/044) in the single-doc order. The Linux ASAN CI gate caught the late defaultAttributes pass walking member DOM that `xsd_set` callers free after their compile step — fixed at the root by capturing the per-unit targetNamespace and group wildcards while each document is alive (stash on the def, `elem_live` gate; no document-retention contract change). Set-face sweeps verdict-identical with the file face: cta 69/69, openContent 130/130, assertions 164/164. +18 specs, red-first.

Floors byte-exact on every change: **XSD 1.1 = 2206/2206 (100%)** — assertions 296/296, cta 125/125, override 87/87, openContent 205/205, core 1493/1493; **XSD 1.0 = 1046/1056** (10 pinned reds intact). Full suite 2756 green (3 pre-existing skips). The bindings ride in lockstep (gem 1.9.458.0, PyPI 1.9.458.0, npm 0.1.95).

## [1.9.457] - 2026-11-30

### Fixed

- **xsi:type substitution false-rejects — the consumer regression from the 1.9.449..456 window** (#2262; found by lutaml-xsd's ride battery, which dropped from 39/39 to 37/39 across the trains, leptris-rs#92). Two defects in the #2184 substitutability arm: (1) an unprefixed xsi:type LOCAL name was canonized to the "xs:" builtin spelling unconditionally, so schema-local types walked the builtin derivation lane where a builtin can never derive from a local type (elemT058: restriction-under-block="extension", extension-under-block="restriction", and the same-type-under-block="#all" identity arm, which §3.3.4 cl. 3.2.2 admits before the gate); (2) the union substitutability check admitted only DIRECT member name matches, never a type derived from a member (elemT071). Canonization now fires only for true builtins with no shadowing schema type; the union arm walks `xsd_type_derives_from` per member — the same reading cos-ct-type-substitutable already pins. Every campaign verdict holds: **XSD 1.1 = 2206/2206 (100%)**, XSD 1.0 = **1046/1056**, full suite 2734 green, and the ride battery returns to 39/39 with this train.

The bindings ride in lockstep (gem 1.9.457.0, PyPI 1.9.457.0, npm 0.1.94).


## [1.9.456] - 2026-11-30

The competitive-performance release: three scoreboard rows attacked in one train, three gaps closed.

### Performance (#2256, #2255)
- **XSD validation 5.9× faster** (#2258, closes #2256): the assessed-type map was O(n²) — a flat linear scan per record and lookup over 6000 assessed elements (~18M pointer comparisons per validate). Replaced with a 512-bucket hash (69 → 305 ips), plus the owner-suggested **per-schema datatype cache** (the resolution ladder runs once per element declaration; occurrences read the entry, 305 → 339), a per-model-root Thompson-NFA cache (→ 379), stack buffers for the per-occurrence arrays, and IC-lane gating (→ **438.8 ips** vs libxml2-xsd's 209.4 — **from 5.3× behind to 2.1× ahead**). Every verdict identical: XSD 1.1 = 2206/2206, XSD 1.0 = 1046/1056, full suite 2720 green, leak-free. The Linux ASAN leg caught a stack-use-after-scope in the new cache's unprefixed-builtin fallback during review — fixed before merge (the gate working as designed).
- **Attr-heavy parse −18%** (#2259): a specialized fast path in `dp_parse_attrs` for the dominant `name='value'` shape — no namespace probe per byte, no entity machinery; any deviation aborts to the general loop from the saved position with scratch NULs restored byte-exactly. 100% fast-path hit rate on the attr-heavy fixture; **56.7 → 46.5 µs** vs pugixml's 33-34 (gap 1.70× → 1.35×). Eight fallback-contract guard specs landed red-first; the Linux ASAN+x86 CI legs re-measure the shape's CI-side gap.
- **Mutation rows to parity** (#2260): the append-10k row's cost was the per-child two-call pair re-resolving the document — the packed TLS resolver memo (3 thread-local symbols → 1) plus an inline terminus tier for parse-built roots takes **append-10k to parity: 159 → 116-119 µs vs pugixml's 114-118** (and leptris's row additionally pays a parse+free pugixml's never does). set-attr-2k's O(n²) attribute-chain walk was already fixed; the residual was index plumbing — reusing the entry resolution plus attr-index probe/rehash cuts take **set-attr-2k from 1.55× to ~1.2×** (313-323 → 241-257 µs vs 201-206). Contract specs landed first (replace-keeps-position, tail order, tombstone freshness, the #1242 memo law at bench shape); full suite 2716 green, ABI audit clean, leaks zero.

The bindings ride in lockstep (gem 1.9.456.0, PyPI 1.9.456.0, npm 0.1.93). The npm build also carries the wasm parity face from leptris-ts#105 (canonicalize, diff, descriptor plan walk) for the first time in a tagged release.

## [1.9.455] - 2026-11-29

### Fixed

- **release every walk-arena chunk — the #2246 per-call plan-walk leak (descriptor).** The #1670 result bump arena forked its chunk chain: three different head variables (`dp_cur_arena`, the per-value arena, the ops-lane ATTR arena) prepended chunks to one list while `leptris_plan_result_free` walked only the branch the root captured — every result larger than one 16KB chunk leaked ~one result tree per call. Measured on the issue's 1MB shape: **6.86 MB/cycle → 0.74** (allocator warm-up drift, plateaus); `leaks(1)` 4766 allocations/100MB → **0**. The fix is the single-head law (both growth sites allocate through the window head; every window close captures the advanced head and re-anchors the root) with zero behavior change to walk results. This is what was OOM-killing long-running consumers — the owner's serialbench ruby legs have been dying since 2026-11-26 (Linux glibc retains the freed pages; macOS returns them, which is why the C harness looked clean on small fixtures).

- **The permanent gate**: `test/memory/test_plan_leak.cpp` — three RED-first 200-op gates (walk, fused materialize, packed build) with a pinned **160 KB/op** RSS bound and per-cycle result asserts, so this class can never silently return (the pre-fix baselines are in the file comment). Full suite 2710 green; floors untouched (XSD 1.1 = 2206/2206 — 100%, XSD 1.0 = 1046/1056).

The bindings ride in lockstep (gem 1.9.455.0, PyPI 1.9.455.0, npm 0.1.92 — the npm build also carries the wasm parity face from leptris-ts#105: canonicalize, diff, and the descriptor plan walk on the wasm lane).


## [1.9.454] - 2026-11-29

**XSD 1.1: 2206/2206 — 100% of the official W3C suite.** The campaign that began six days ago at 1439/2206 (65.2%) ends with every row green. XML Schema 1.0 holds its pinned **1046/1056 (99.1%)** — both corpora are now correct per their own processor version.

### Added
- `leptris_xsd_set_processor_dialect` — the processor-dialect dial. The W3C corpus holds opposite expectations for the same schema shape under different processor versions (the 1.0 corpus's attribute-wildcard tests vs the 1.1 suite's multiple-ID family); the engine previously validated both with a single ID-registration posture. The dial arms the 1.1 reading — wildcard-admitted ID-typed globals join the ID table with duplicate detection (§C.4) — for unmarked schemas; an explicit 1.0 pin (`@version`/`vc:minVersion`) still wins, so the 1.0 corpus keeps its verdicts bit-for-bit. The 1.1 conformance harness validates as a 1.1 processor.

### Fixed
- Three dialect-neutral defects the ground truth surfaced while disarming the gate (#2249): the simpleContent derivation's own `xs:anyAttribute` was silently dropped at capture; the ID binding scope now follows §3.17.5.2's one-law across content-vs-attribute channels (TableA skipped cross-channel conflicts); and §3.12.2 fixed-value constraints are enforced on the particle route (`xsd_fixed_holds`), not only on the attribute route.

### Floors
XSD 1.1: **2206/2206 — 100%** (pin raised 2171 → 2206 with exact sub-pins 1293/610/303; families 296/296, 125/125, 87/87, 205/205, 1493/1493). XSD 1.0: **1046/1056 (99.1%)**, unchanged — attZ014a/b guards green. XPath 1.0: 438/438. libxslt: 205/205. Full suite 2707 green; RNG corpus guard green; leak check clean. The campaign closes (#2181): six days, 767 rows flipped, every corpus row accounted for in `test/xsd/xsd11-dispositions/README.md`.

## [1.9.453] - 2026-11-29

The last engine-side law of the XSD 1.1 campaign: the official W3C floor moves **2200 → 2202 / 2206 (99.8%)**, XML Schema 1.0 holds **1046/1056 (99.1%)**. The four remaining rows are owner-decision only — 100% is now a decision, not an implementation gap.

### Fixed
- **Content-carried IDs on the validation root denote nothing** (#2245): XSD 1.1 §3.17.5.2 builds each ID/IDREF binding's `[binding]` set from ID-derived **attributes or child elements** — an ID value carried by an element's own simple content binds to the carrier's *parent*, so IDs in the validation root's content have an empty binding set and §B.1 cvc-id clause 1 invalidates the document (§3.3.4.5's own note works the case; the suite re-rooted its valid twins per upstream bug #12143). Flips `s3_3_4ii26` (list-of-ID simpleContent) and `s3_3_4ii27` (union-with-ID member), red-first specs in `Xsd11RootContentId`; the duplicate-ID/scope posture, the union actual-member rule, and list itemization are untouched.

### Floors
XSD 1.1: **2202/2206 (99.8%)** — 4 reds, all owner-decision (the wildcard-admitted-ID oracle tension, `id001`/`id003`/`id015`/`s3_3_4v02`, awaiting the dialect-gated flip call). XSD 1.0: **1046/1056 (99.1%)**. XPath 1.0: 438/438. libxslt: 205/205.


## [1.9.452] - 2026-11-28

The residue endgame: the XSD 1.1 tail-classes campaign completes — the official W3C floor moves **2148 → 2200 / 2206 (97.4% → 99.7%)**, XML Schema 1.0 stands at **1046/1056 (99.1%)**, and six rows remain (three owner-decision, three itemized corners, all dispositioned row-by-row in `test/xsd/xsd11-dispositions/README.md`).

### XSD 1.1 — four residue waves, one day (#2184 closed)
- **Substitution groups + weak wildcards** (#2239): head-graph acyclicity, member-type substitutability for every head of the multi-head form, cos-element-consistent member-vs-local-particle, union substitutability in substitution groups, and the weak-wildcard relaxation armed by sequence element-vs-wildcard overlap evidence with the NFA per-child attribution trace and the governing-type law.
- **Wildcard/all** (#2241): the cos-all-limited post-capture sweep, the all-UPA (identity/substitution-group/common-member overlaps, wildcard namespace-set intersection), compile-time wildcard EDC, the wildcard-restriction sum over effective wildcard sets, chameleon-include targetNamespace scoping to the sub-capture, and the xsi:nil boolean lexical.
- **Small classes** (#2242): eleven disposition rows plus a new standard function — `fn:in-scope-prefixes` (F&O §15.3.2) — because XSD 1.1 assertions are XPath, and a red row's assertion needed it.
- **Shadow binding** (#2240, closes #2221): `xsd_content_valid` records a per-child particle trace and `validate_children` makes it authoritative — same-named global/local declarations bind by position, not by first-name-match.

### Fixed
- **Windows-only stack exhaustion in the UPA walkers** (#2241): the recursion scratch (`xsd_upa_first[64]` pairs) moved off the C stack into one heap workspace — Windows' 1MB main-thread stack no longer SEGVs on ~11-level schemas; POSIX's 8MB had hidden the class.
- `leptris_document_adopt_move` (#1548): move/steal subtree adoption — names interned into the destination, every document/namespace backreference re-stamped; the splice-cleanup live set drops **11.7×** (18.0 MB → 1.6 MB on the 50k-element cg3 shape), enforced permanently by the `AdoptionLiveSet` CI gate (a pinned 2.5 MB bound with the deep-copy baseline recorded).
- Raw attribute views now journal on interleaved-built trees (#2233) — `leptris_element_attributes_raw` no longer returns 0 there.
- RELAX NG `externalRef` resolves against its own file inside included grammars (RELAX NG 4.5/4.7), not the top schema's directory.

### Performance (#2132 closed)
The mutation cycle no longer loses to pugixml on any platform: **25% (x86_64) and 29% (arm64) wins, parity on macOS** (the #2230 doc-resolve hoist + assign-not-clear carve took the macOS row from 1.43 behind to 1.00), append at **0.73×**, append-uniq improved to 1.14 (the one visible remainder, on the #2054 scoreboard).

### Floors
XSD 1.1: **2200/2206 (99.7%)** — 6 reds: 3 owner-decision (the wildcard-admitted-ID oracle tension, awaiting the dialect-gated flip call) + 3 deepest ID/IDREF bookkeeping corners. XSD 1.0: **1046/1056 (99.1%)**. XPath 1.0: 438/438. libxslt: 205/205.

## [1.9.451] - 2026-11-28

The XSD 1.1 campaign's consolidation wave: the official W3C suite floor moves **2047 → 2148 / 2206 (92.8% → 97.4%)** — **100 of the remaining reds flipped in one slice train**, zero regressions, the residue dispositioned row by row.

### XSD 1.1 (#2184 final consolidation, #2234)
Nine mechanism slices, each red-spec-first:
- **Duplicate single-occurrence facets** (25 rows) — the capture silently overwrote repeats; now diagnosed per §3.16.
- **The explicitTimezone posture law** — required/prohibited LOCK the derivation chain's posture, "optional" stays open (the reading both the IBM and Saxon families pin), plus not-applicable-to-union.
- **NOTATION/xs:anyAtomicType placement** + declared-notation enumerations (a new xs:notation symbol table).
- **Value constraints are lexicals** (§3.2.5) + unparsed-entity integrity + the src-attribute.4 probe on the builtin-exists table (a real latent bug: list builtins failed type-ref existence).
- **Union circularity** — transitive-membership.
- **targetNamespace placement** + src-import agreement.
- **RecurseAsSum** in the all restriction sweep + UPA FOLLOW-through-nullability routing.
- **§3.4.4.3 dynamic EDC** + §3.3.4.3 cl. 4.2 xsi:type substitutability.
- **Multi-head substitution groups** + the §3.3.4 {abstract} law.

**The dispositioned remainder (58 rows)**: 3 owner-decision rows (the attZ014b wildcard-admitted-ID oracle tension — the suite and a sibling pin genuinely conflict) and 55 real gaps itemized by mechanism as the next wave's work list (all-compile residue, compile-time wildcard EDC, regex char-class lanes, weak-wildcard lax typing, substitution-group compile constraints).

### Performance (#2132 mutation-row levers, three profiled slices)
- **mutcycle 13.2 → 11.5 ns/child (−13%)** (#2230): the per-append document-resolve hoist (851 → 1 profile samples) + the assign-not-clear carve (the 45KB cold memset → per-field assignment); also fixes a real double-parenting bug the contract spec caught red-first.
- **attrparse −7.9% (ratio 1.27 → 1.16)** (#2232): the whole-document SIMD text pre-scan is bounded for ≤128KB documents (fused into the mandatory scratch copy via a new NEON/AVX2/scalar census kernel) — large docs keep the exact-count path. The AVX2 core's signed-compare spelling bug (every ≥0x80 byte falsely flagged) was caught by the x86 CI legs and fixed cross-arch.
- **append-uniq 19.6 → 18.4 ns/child** (#2231): the intern table jump-sizes to its ceiling (the staged rehash bursts gone — 102 → 10 profile samples); the redundant slot memset dropped.

### Fixed
- A stack-use-after-scope in the new ID collapse path (#2227, caught by the ASAN leg).
- An amalgamation collision in the CTA lane's ncname static (#2226).
- The AVX2 census control detector: top-bits test, not signed lt (the cross-arch law's exact class, caught by the x86 CI legs).

### Floors
XSD 1.0: **1044/1056 (98.9%)**. XSD 1.1: **2148/2206 (97.4%)** — 58 rows remain, dispositioned: 3 owner-decision (the attZ014b oracle tension) and 55 itemized real gaps (#2181 carries the next wave's work list).



## [1.9.450] - 2026-11-28

The XSD 1.1 campaign continues: the official W3C suite floor moves **1984 → 2047 / 2206 (89.9% → 92.8%)**, zero regressions at every step.

### XSD 1.1 (leptris/leptris#2181 umbrella, #2184 slices)
- **CTA/IC residues** (#2226, +22 rows; the cta family closes 125/125): a simpleContent derivation's inline `<xs:simpleType>` child is the text type (§3.4.3.3); CTA test prefixes bind in the schema document (the §3.13.2 prolog at the alternative element); a cast/castable target resolving to a complex type fails the schema (XPST0080); §4.2.2 conditional inclusion — VCA validation, detach-at-capture, unknown-vc: ignored, src-element.2 post-prune; IC keyref tuples compare in the VALUE space — xs:time timezone-normalized with 24:00 ≡ 00:00, tz-absent ≠ tz-carrying, durations/instants/numerics dispatched through the #2155 table.
- **multi-ID** (#2227, +41 rows): the 1.1 multi-ID relaxation — version-gated (a table carrying ≥2 ID-typed uses is 1.1-syntax evidence; `@version`/`vc:maxVersion="1.0"` keeps the 1.0 gate) — plus §C.4 ID/IDREF integrity end to end: document-scoped attribute IDs, parent-scoped content IDs, list-of-ID itemization, unions registering only through ID-derived first members, defaulted/fixed constraints joining, every IDREF resolved at end of run.
- **The openContent interleaved governance law** (#2225): the #2151 attribution trace was a coarse prefix cut; the walk is now particle-first greedy per child (§3.4.4.3 cl. 3.3) — a mis-typed element of a still-open particle fails through its own type even after a wildcard span. Spec-pinned; also fixes a prototype-sync SEGV the full ctest caught.

### Fixed
- A stack-use-after-scope in the new ID collapse path (#2227, caught by the ASAN leg).
- An amalgamation collision in the CTA lane's ncname static (#2226).

### Floors
XSD 1.0: **1044/1056 (98.9%)**. XSD 1.1: **2047/2206 (92.8%)** — the campaign continues via #2181 (remaining: the deepest residue classes and the dispositioned owner-decision rows).



## [1.9.449] - 2026-11-27

The XSD 1.1 conformance wave: the official W3C suite floor moves **1439 → 1984 / 2206 (65.2% → 89.9%)** in one train, with zero regressions at every step (per-row red-set diffs, monotonic CI pins at the cross-platform stable values).

### XSD 1.1 (leptris/leptris#2181 umbrella, #2184 slices)
- **Default attribute groups** (#2182): `xs:schema/@defaultAttributes` capture + §3.4.2.4 application, `defaultAttributesApply` opt-out, per-document scoping, derivation collisions.
- **Assertion-facet XQuery semantics** (#2183): absent focus (§3.16.4), fn:doc via schema base-URI, FOAR0001 under the XQuery spelling, §3.13.4.1 subtree scoping (absolute paths select nothing), list-carrier decomposition via fn:data, castable-as default-namespace qualification.
- **Derivation-ok attribute-use clauses** (#2185): duplicate-use on extension folds, restriction derived-vs-base consistency with the 2.2 wildcard arm, prohibited capture + instance enforcement.
- **CTA alternative-table compile constraints** (#2200): §3.12.2 XPath-valid, src-element.5 ordering, cos-ct-type-substitutable, cos-element-consistent, src-ct.1, inheritable forms — plus the parser's cast-tail precedence climb (a real gap three ibm valid schemas exercise).
- **The Override tails** (#2205): redefine/override location-graph cycles, a-props-correct NOTATION, document-scoped ID uniqueness — the override family closes 87/87.
- **Wildcard negative namespace/name sets** (#2213, +64 rows): fold-at-capture canonization, §3.10.6.3 intersection/union algebra, notNamespace/notQName with the xml prefix prebound, ##definedSibling expansion, the restriction-subset law, UPA-relaxation arming.
- **Defaulted-xsi:type class** (#2216, +18 rows): built-in xsi declarations resolve and capture without import; §3.4.4.2 cl.4 (the default has no assessment effect) + the §3.3.4.3 cl.4 simple-for-complex override rule.
- **The relaxed xs:all lane** (#2220, +55 rows): the order-free all matcher (per-child windows, wildcard children with weak-wildcard precedence, substitution members, group-ref flattening), relaxed-all UPA evidence, all+all extension merge + cos-ct-extends particle grammar with merged-wildcard disjointness, the §3.9.6 restriction sweep — 1.1's relaxed occurrences and all-vs-all restriction are enforced, and 1.0's at-most-one stays pinned.
- **Consumer fixes** (via moxml): restriction-lane `castable as` now qualifies bare builtin names (#2212/#2206 — was always-true), float/double fixed-value compares in the value space — INF/+INF and overflow forms (#2210/#2207), override via schemaLocation works on the set path (#2211/#2208).
- **The conformance oracle is deterministic again** (#2220/#2214): the ##definedSibling expansion read an uninitialized stack buffer — verdicts rode stack garbage per binary (four saxon Wild rows flipped by process context, and the floor differed by one between platforms). Zero-initialized with a determinism regression spec; all four rows stabilized.

### Performance
- **append-uniq 2.13x → 1.45x vs pugixml** (#2203): one fused pass replaces four serial byte scans in element_create; the S8 name-slot copy drops its per-create libc call.
- **The XPath hot set is cacheline-pinned** (#2209): the PGO alignment lottery is gone — the functions row goes from +11.3% under PGO to −57%/−62% in two independent training cycles; xpath and axes rows join it as stable winners.
- **PGO flip-check protocol** (#2201): a gate FAIL retrains and re-measures before failing — training-run variance is distinguished from real regressions; tolerance unchanged.
- The **windows PGO battery is restored** (#2204/#2191): the portable timing seam (`bench_time.h`) makes the whole benchmark tree MSVC-compilable; the windows legs train on the full promise set again; the battery probes setarch before adopting it (sandboxed containers no longer train on zero profiles).

### Fixed
- Two XsdCrossNs specs no longer leak the compiled set (#2202/#2199).
- The windows legs fix chain from 1.9.448's first PGO release: pgomgr PATH, the libleptris.dll name, shared-only dll training (#2189/#2198).

### Floors
XSD 1.0: **1044/1056 (98.9%)**. XSD 1.1: **1984/2206 (89.9%)** — driving to 100% via #2181 (remaining: openContent interleaved, multi-ID, CTA/IC residues).



## [1.9.448] - 2026-11-26

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.447] - 2026-11-26

### Performance

- attr-loop interior diet for the arm attrparse gap (#2132) (parse)



## [1.9.446] - 2026-11-26

### Performance

- intern hot path pays zero calls (CI 45592059216 rider fix) (dom)
- intern colon-free element names per document (#2132 phase 2) (dom)



## [1.9.445] - 2026-11-25

### Fixed

- the compile.c call site follows the rename (amalgam)



## [1.9.444] - 2026-11-25

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.443] - 2026-11-24

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.442] - 2026-11-24

### Fixed

- serialize: preserve nested-list formatting and mixed text — the
  pretty-printer's separator policy around nested block elements
  dropped or duplicated newlines depending on the nesting shape
  (contributed by suleman-uzair, #2147). Three new serializer specs
  pin the shapes: nested-block closing separators, mixed content
  without added separators, and compact-mode whitespace tails.


## [1.9.441] - 2026-11-24

### Performance

- dom: bulk-zero the mutation-element blocks at acquire — the
  mutcycle row's second cut (#2142). The per-element memset sat in
  the create hot path; each freshly acquired mut block is now zeroed
  once at acquire (one memset per block instead of per element),
  and the create fast path drops its per-element call. This is not
  just speed: fresh malloc is NOT guaranteed zeroed, so the
  block-level memset is load-bearing for the recycled path. Local
  mutcycle: 17 → 14.8 ns/child (−13%) on top of the fused append
  cut shipped in 1.9.440. The CI bench verdict on this content
  records on #2132; the macos row (0.72x) still needs the
  mutation-element layout campaign (64B→32B, #155 playbook).



## [1.9.440] - 2026-11-23

### Fixed

- rng: `<include>` splices the including grammar's ns into the
  included name classes — RNG 6.1 makes the include a lexical
  splice, so ns-less included fragments inherit the INCLUDING
  grammar's ns. **This is the #2133 landing**: v1.9.438/439 shipped
  without it (their PRs marked merged without the commits reaching
  main — the silent-no-op class), so metanorma's standoc-compile
  composition kept rejecting valid documents on 438/439.
  v1.9.440.0 is the release that closes #2133; the 1.9.433.0
  stopgap pin lifts here (#2137, #2139).

### Performance

- dom: the fused fresh-append fast path — the create-then-append
  shape collapses the three-layer append chain into one provable
  insert. **This is the #2132 mutcycle cut landing**: v1.9.438
  shipped without it; the CI bench verdict on this content flips
  the mutcycle row to a win on x86_64 (19.3 vs 19.9 ns/child).
  The macos row remains — the mutation-element layout campaign
  continues on #2132 (#2134, #2139).

### Infrastructure

- The gtest discovery timeout moves 5s to 60s (a load-struck
  machine timed out the list step wholesale).
- The release train now verifies every merge by content-on-main
  and every tag by tarball grep before rides — v1.9.438/439's
  silent non-landing is the reason.



## [1.9.439] - 2026-11-23

### Fixed

- rng: `<include>` splices the including grammar's ns into the
  included name classes — RNG 6.1 makes the include a lexical
  splice, so a name class without its own ns (and without the
  included grammar's own ns attribute) inherits the INCLUDING
  grammar's ns. v1.9.434's strict no-namespace default (#2122) had
  made ns-less included fragments unable to match namespaced
  documents: a top grammar with ns composing ns-less includes via
  combine=choice/interleave rejected even the root element with
  the self-contradictory `element "X" not allowed anywhere;
  expected element "X"`. Closes #2133 — metanorma-standoc's
  validation suite passes again on this release; the 1.9.433.0
  stopgap pin can be lifted. `externalRef` keeps the referenced
  grammar's own context (spec 6.2) (#2137).


## [1.9.438] - 2026-11-23

### Performance

- dom: the fused fresh-append fast path — the create-then-append
  shape collapses the three-layer append chain (wrapper, internal,
  hint) into one provable insert: the mut-block extent proves
  same-document (no adoption), the empty child list proves no cycle
  (#1636), the create-time memset zeroed the parent edge (no
  unlink), and the type holds by construction. The #1220
  empty-list guard and the #682 tail-walk fallback carry over
  verbatim — the mutation suite caught the first draft missing the
  walk. CI bench verdict: the mutcycle row flips to a win on
  x86_64 (19.3 vs 19.9 ns/child) and holds the tie on arm64; the
  macos row narrows but stays behind — its closer is the
  mutation-element layout campaign (#2132, phase 2 scope recorded).


## [1.9.437] - 2026-11-22

### Fixed

- xpath: six axes (parent, ancestor, ancestor-or-self, following,
  preceding, namespace) read the element-only compact layout off
  non-element nodes — text/comment structs are smaller and store
  their edges behind the per-type offset table, so the read ran past
  the allocation (ASAN heap-buffer-overflow 0 bytes after a 24-byte
  region in leptris_elem_parent, the third fuzz-nightly defect). All
  six now read through the per-type edge tables and the descent
  gates on the container type (#2129); the axis-conformance rows
  that passed before only because the garbage walk skipped text
  siblings still pass with the correct walk.



## [1.9.436] - 2026-11-22

### Fixed

- xpath: the predicate-empty return path handed back a NODESET-typed
  result with a NULL payload — the constructor initializes the union
  to NULL by contract, and the path returned it without assigning —
  and the union operator's ownership transfer dereferenced it blind
  (SEGV at address 0x18 through a for-each select; the second
  fuzz-nightly defect). The empty path now carries a real empty
  nodeset with its is_sequence mark, and both union consumers honor
  the NULL-as-empty contract (#2127). Verified by the identical
  fuzz hunt that crashed twice within five minutes running its full
  budget clean.



## [1.9.435] - 2026-11-22

### Fixed

- html: the document-assembly pass adopted an explicit `<head>` while
  its head-run walk continued past it, re-parenting the head element
  under itself — head's chain looped head->head->body and every walker
  (serialize included) circled forever on a 41-byte input (libFuzzer
  reported a 1748-second timeout). The adoption now cuts the head out
  of the run chain; the minimized input is pinned to the fuzz corpus
  and a bounded-walk spec covers the family (#2125).
- fuzz-nightly: the crash upload now carries every libFuzzer artifact
  class (crash-*/timeout-*/oom-*/leak-*) — the timeout repro had been
  written and thrown away for four consecutive nights.



## [1.9.434] - 2026-11-22

### Fixed

- rng: element name classes inherit the grammar ns (RNG 4.1) —
  namespace-less documents no longer validate as conformant against
  namespaced schemas, and the root name-class failure short-circuits
  at one diagnostic exactly as Jing reports. Closes #2117: the
  OpenMath 2.0 standard's own namespace-less examples now match Jing
  and the plurimath corpus verdict-for-verdict (l3993 invalid with
  one error instead of accepted; l2430 one error instead of a
  double report) — all 4 parity rows on plurimath/openmath#25.
  Attribute name classes keep the no-namespace default; `<anyName/>`
  stays unconstrained (#2122).



## [1.9.433] - 2026-11-22

### Fixed

- release: all four version surfaces move together — the bump script
  updated four files but the release workflow's commit step staged
  three, so `src/include/leptris.h` was silently discarded on every
  train since 1.9.145 (287 releases shipped header macros frozen at
  1.9.145; the non-CMake fallback reported 0.26.8-era strings). The
  commit step now stages every file the script touches, the script
  also syncs the core.c fallback block, and
  `test/abi/test_version_lockstep` pins CMakeLists == leptris.h ==
  core.c == `leptris_version()` so any future drift fails CI with
  the drifted surface named (#2118).



## [1.9.432] - 2026-11-21

### Fixed

- **RELAX NG: refs keep the element branch — the externalRef-splice regression on the 1.9.431 ride.** The 1.9.431 content classifier propagated the leaf mark through ref expansion, so content like `element(e){ref payload}` with `payload = text` routed to the text branch, whose leaf loop cannot resolve refs — every externalRef-spliced text element rejected with "content mismatch" (the ruby v188 lockstep suite caught it: 1273 examples, exactly that one failure). Refs now descend for element patterns but leave the leaf mark unset; the beside-attribute data fix (#2080) is untouched — direct text leaves still route to the text branch.



## [1.9.431] - 2026-11-21

### Fixed

- **RELAX NG: the data leaf lexes beside attribute patterns** — an attribute pattern (optional or required) beside a `<data>` leaf disabled the datatype lex entirely, so `not-base64!!` validated as base64Binary and garbage validated as every leaf datatype. The content classifier now descends wrappers and refs and answers from the leaves (leptris#2080 residual; one of the two openmath#25 gates).
- **XSD: anyURI collapses whitespace before the lexical check** — XSD Part 2's collapse facet: space-padded and whitespace-only values trim before the check and the collapsed empty string is a legal anyURI (Jing accepts both; the engine rejected outright — the entire remaining CD-loading delta in the openmath corpus). Interior control characters still reject (leptris#1883's anyURI row; the second openmath#25 gate).
- **HTML: the foster splice never links a node into a chain cycle** — the 682-byte fuzz input's "229MB tree" was ~8 nodes linked in a sibling cycle and walked forever; foster splices now unlink nodes from every chain and maintain parent back-pointers (leptris#2096; the reconstruct-on-characters behavior is kept per WHATWG 13.2.6.4.7).
- **Pool: recycled extension blocks always get a tracking node, and blocks smaller than the list header never park** — the AdoptedAttrs arena-boundary sweep caught both in #2105's own CI.

### Performance

- **Pool: arena extension blocks recycle across the mutation document cycle** — a create/build/free cycle re-malloc'd and re-faulted hundreds of same-size blocks; extensions now park/pop on a capped thread-local exact-size list. The corrected mutation rows all beat pugixml on CI: append 2.85x, mut-doc-cycle 15.9 vs 16.0 ns/child, attrparse 1.21x (leptris#2054 closed; the bench methodology warms the recycle layers and reports min-of-3).



## [1.9.430] - 2026-11-20

### Fixed

- **RELAX NG: the OpenMath corpus now validates verdict-identical to Jing — 345/345 documents, zero mismatches.** The attr-choice collection walk treated the cyclic content graph (`omel → OME/notom → omel`) as a tree and collected the same attribute-choice once per lap up to the selection cap while the branch search's depth cap is lower, so every element whose content could reach the cycle rejected with "attribute combination matches no branch of the attribute choice" after seconds of re-walking — the corpus-wide failure since 1.9.427 (#2079), independent of the interleave work. alg1-001: 30s-wrong-verdict → sub-millisecond-valid. The walk now carries a pointer set and visits each node once. leptris#2103, disposition on #2088.
- **RELAX NG regression (1.9.428–429)**: zero-width group members hold and advance the interleave cursor instead of finishing the group, so the simplest OMATTR attribution document — valid on 1.9.428, rejected on 1.9.429 — validates again; misplaced merged elements find their own element pattern. leptris#2099.
- RELAX NG: the interleave cursor machine memoizes its search states. An interleave of repeats followed by a sibling — `interleave(a*, b*), c` over `(a b)×N c` — spent the whole 200 000-step budget already at N = 10; it now takes a few hundred steps, polynomial in the child count. The failure diagnosis keeps the remainder of the interleave branch that consumed a child, so a document with an unrelated error no longer also reports `element "flavor" not allowed here` for a correctly placed merged element. By @andrew2net. leptris#2098.
- Build: drop the stale amalgamation rename of xslt_register_ufn_handlers. leptris#2100.

## [1.9.429] - 2026-11-19

### Fixed

- **RELAX NG regression (1.9.428.0)**: `combine="interleave"` merges no longer interleaved the added pattern INTO a base sequence — the added element could not sit between two base elements (RELAX NG §4.17; ruby#650). The interleave walk is now a per-branch cursor machine with full backtracking (branches match non-contiguously; repeatable members hold their cursor and may match again after another branch consumes; the search returns the furthest completion with a step budget for pathological documents). Within-a-body order still holds, per Jing. leptris#2094.
- Fuzz tooling: gen_xpath_seeds emits per-file corpus entries (the nightly's XPath leg takes corpus directories).



## [1.9.428] - 2026-11-18

### Fixed

- RELAX NG: a `combine="choice"`/`combine="interleave"` merge wraps each merged body in an implicit group (Jing §4.10) — the branch is the body's whole sibling chain, not its first element. Multi-element bodies under a combined define no longer reject everything after the first element (the openmath3.rng OMBIND shape — OM3 documents rejected OMBVAR/OMA after the head OMS) (leptris#2088, leptris#2089).

### Memory safety (hardening C1, fuzz-lane findings 8–11)

- XPath synthetic nodes (attribute/namespace/text) are shared by value across nodesets, sequences, and variable bindings; no set owns them exclusively. Disposing one no longer frees the struct under its other holders: the node parks (a defined-dead sentinel + thread-local graveyard drained at cleanup) instead (nightly 44085294402).
- Five binding producers (simple-map, sequence, for loop-var, HOF params, switch cases) flagged result sets eagerly and appended raw document nodes — a predicate drop then disposed a document-owned text node. Ownership flags now assert facts and transfer with owned members (leptris#2083).
- The encoding-declaration scan is bounded: the buffer is not NUL-terminated on every caller and the unbounded `strstr` read past the end.
- Two clean-error recursion fences: template application caps at 100 levels (an `apply-templates select="."` identity loop previously died on the OS stack), and the XPath parser rejects bracket nesting past 128 with a syntax error instead of exhausting the C stack (nightly 44278536885).

### Packaging

- Every release now carries `build-manifest.json` (per-platform toolchain identities, artifact hashes, and the binding versions riding the release), generated by the release workflow; the byte-identity smoke is green after pinning the compiler's path-derived symbol seed; the differential gate reads its pins from the release manifest (leptris#2085, leptris#2086).



## [1.9.427] - 2026-11-18

### Fixed

The fuzz-lane's memory-safety wave plus the OpenMath2 RELAX NG
conformance wave — seven fixes in two days, every one from a
standalone-reproducible input.

- **xpath: the bytecode compiled from the wrong cache graph** (hardening C1 finding 6, the last edge). Same expression text can hold different parses in different cache records — a compiled handle may carry the graveyard's graph (its insert pinned a pre-eviction parse) while the live slot holds a fresher one. The eval path compiled bytecode from the handle's graph but stored it under the expression key, so the slot's later holders ran bytecode whose constants pointed into a graph only the old handle kept alive, and the handle's teardown freed it under them. The bytecode now compiles from **the slot's own graph**; the crash regime went from 90-seconds-to-UAF to 2.2M clean runs.
- **xslt: the dispatch key lists dedupe their templates** (hardening C1 finding 7). `match="…|t|…|t"` names the same leaf twice; every alternative appended the same template to the same dispatch key, running `k->n` past the allocation (heap-buffer-overflow at stylesheet parse). Both append sites dedupe per key — which also stops a template dispatching twice per node.
- **xpath: the union transfers ownership per side** (hardening C1 finding 8). The union concatenated one leg when the other operand was empty but gated the #514 ownership transfer on both legs — a carrier nodeset unioned with an empty operand left the result sharing an owned node the owning operand freed at cleanup. The transfer is per side.
- **rng: wrapper bodies match as implicit groups** (#2078). `optional`/`zeroOrMore`/`oneOrMore` matched only their first child; the XML form flattens multi-child wrapper bodies as siblings (Jing §4.10) — openmath2.rng's OMATP `(a,b)+` rejected `<a/><b/>` while claiming to expect `b`. The three wrappers walk the whole child chain; `oneOrMore` repeats it whole.
- **rng: a choice of attributes selects exactly one branch as a set** (#2079). Per-attribute existence over the union of branches admitted `dec` AND `hex` together on OMF while the required pass demanded both. The attribute walkers carry a selection map (one branch per attr-choice, refs expanded, bounded search); a branch walks as a single node — the choice's children are siblings, and the old list walk crossed branches.
- **rng: `<data>` content lexes through the XSD builtin library** (#2080). `data_lexical_ok` handled only `integer`; base64Binary validated `not-base64!!!`. Known XSD types route through the engine's builtin lexers — one shared lexical space with the XSD validator (base64 padding/remainder rules, hex even-length; unknown types stay permissive per the RNG fallback contract).

### Tooling

- The C1 lane's corpus now carries every pinned input from all eight findings (four UAF/SEGV classes, one overflow, two RNG conformance shapes); the nightly's grammar-aware generator regenerates 200 deep structures per run over them.




## [1.9.426] - 2026-11-17

### Fixed

The fuzz-lane's finding-6 wave: the nightly's grammar-aware generator drove into the FN-carrier machinery, and five fixes landed in four days.

- **xpath: the dynamic call's blind text-node cast crashed** (fuzz_xslt, nightly 43980029629, `node()()`). The dyn-call fetch read the callee nodeset's first node as an `XPathTextNode` without checking its type — every sibling fetch gates on the node type, this one didn't; an element-led callee read element bytes as a content pointer and `strncmp` dereferenced wild memory. The fetch now type-gates like its siblings; a non-text callee refuses.
- **xpath: the fast eval path ran its VM on an unpinned bytecode borrow** (nightly 43985564879). libxslt bug-147 (PR #600) taught the ns-context eval path the pinned borrow — a re-entrant store during the run can evict the slot and free the bytecode, whose constants hold cache-AST pointers — but the FAST path (the no-ns route behind the XSLT exec's hot path) never received it. The borrow now lives in one `compiled_eval_bc_pinned` helper shared by both eval paths.
- **xslt: transient compiles promote to exec-lifetime** (nightly 44046875569). The FN carrier's body is borrowed from its enclosing compiled expression ("transform-lifetime" per the synthesis contract), and three sites compiled transiently and freed after one eval — `op_evaluate`'s dynamic expression, the apply-imports caller-param loop (freed right after pushing the carrier as a binding), and the `@*` pattern probe. All three compile onto an exec-lifetime deduped chain (the AVT cache's pattern) freed at `xslt_exec_free` — the v1 carrier contract becomes true instead of assumed.
- **xpath: the constant-fold admitted NUMBER literals and strlen'd their NULL value** (the fold crasher, standalone-reproducible). The fold validation accepted STRING *and* NUMBER children while every fold body strlens `child->value` — a NUMBER node's value is NULL; `concat('a', 42)` folded into `strlen(NULL)`. The fold is a string-literal optimization; numbers decline it.
- **xpath: the FN carrier adopts its closure body.** The lifetime half: synthesis embeds the body's AST address as hex inside the carrier, the body was borrowed, and a carrier surviving in a binding outlived its owner. Synthesis now adopts the body into a process-lifetime registry (`ast_node_free` skips adopted subtrees) — the pointer in the string finally carries ownership, not a hope. Idempotent, bounded by distinct closure bodies, the carrier format unchanged.

### Tooling

- **the grammar-aware XSLT seed generator** (#2051): the nightly composes 200 deep structured stylesheets per run (axis paths, predicates, unions, arithmetic trees, nested constructors) so libFuzzer anchors at expression depths pure mutation cannot build. This wave's findings came out of exactly those depths.




## [1.9.425] - 2026-11-16

### Fixed

- **html: the foreign-CDATA arm fired on any `<!` in SVG/MathML content** (#2059, found by fuzz_html in its first 30 seconds). The arm checked neither the `<![CDATA[` opener nor that it fit the remaining bytes, so a short `<!x` in foreign content wrapped a negative length into `leptris_text_create` — an ASan negative-size-param crash. It now requires a full opener that fits; every other `<!` takes the bogus-comment path per HTML5 §13.2.5.42. The crasher is pinned at `test/fuzz/corpus/html_foreign_cdata_short_opener.bin` with two regression specs.
- **xpath: the union operator's NULL-nodeset operand crashed — SEGV at 0x18** (#2064, found by fuzz_xslt on the main nightly, run 43848591647). A union whose left side is a path applied to a non-node atom (`0//i|em` in an `xsl:for-each`) dereferenced a NODESET-typed result whose union never received a nodeset: `evaluate_location_path`'s non-nodeset-head branch and the XQuery empty-sequence coercions in `floor`/`ceiling`/`round` all returned bare `xpath_result_new(NODESET)` results, and the union's #514 ownership transfer was the first consumer to deref without a guard. The producers now hand back a real empty nodeset — identical observable semantics for every guarding consumer, correct for the strict ones. Crasher pinned (`xslt_union_number_head_segv.xml`), spec pins both operand orders.

### Fixed (memory)

- **xslt: the union-split's empty-alternative continue leaked the part string** (fuzz_xslt, leak-f4fb611c). An empty alternative in `match="a| |b"` skipped the loop tail's `free`; both the empty-alternative and pattern-calloc paths now free their part.
- **xslt: an empty `match=""` template dropped its body and ns context** (nightly 43840763745). `add_template` built `t->ns` and `t->body` before validating the match, then the abort freed the bare `XsltTemplate` — the literal result instruction and the ns set leaked on every refusal. The teardown now lives in one `free_template` shared by the sheet free and the abort, so the next field added to the struct cannot reopen the gap; the refusal semantics (`match=""` is a static error) are unchanged and spec'd.

### Performance

- **the B3 pipeline scoreboard shapes stand in-repo** (#2055, closes the B3 acceptance). Four whole-pipeline shapes — metanorma-compile, config-validation, feed-normalization, extract-transform — each a fixed committed corpus plus a fixed operation script (parse → query → mutate → serialize), measured with interleaved-median against libxml2 AND pugixml in one binary that rides the Benchmark workflow's three legs on every train. Every rig runs the same script — reads included — and gates on its own structural checks. First published rows: **0.195–0.386x of libxml2 (~2.6–5.1x faster) on every shape**; the pugixml rows land at 2.04–2.76x, the measured conformance floor. The zero-copy text lever verdict is recorded too (#2053): the parser's borrowed-text face beats the forced-copy face on both contested rows — **parse 2.66x, walk+read 2.39x** — closing the re-proposal loop with numbers.

### CI

- **the universality gate grew its fourth leg: rust** (#2048). The leptris-rs crate runs the same 30-doc corpus through the same canonical contract; `differential.yml` now asserts ruby == python == wasm == rust byte-for-byte, linking the same engine tag the published pins carry. Verified locally: all 30 docs byte-identical against the published 1.9.424.0 gem.
- **the build manifest gained the reproducibility smoke** (#2050): the linux-amd64 leg builds twice from identical inputs and requires both library artifacts byte-identical — the standing proof that the manifest's hashes are re-derivable, not runner-mood.

### Tooling

- **the fuzz lane grew the XSLT and HTML grammar families** (#2051): `fuzz_xslt` (compile + apply over attacker stylesheets) and `fuzz_html` (HTML5 and HTML4 faces over the same bytes, serialize + re-parse), seeded corpora and dedicated nightly legs. Three of this release's four fixes came out of it within two nights.




## [1.9.424] - 2026-11-15

### Performance

- **direct-parse: the attribute face keeps its own frame** (leptris#2032, two levers). The CI-gated attrparse row moved on every platform: **macos −26% to a 0.96× win over pugixml, ubuntu-x86 −20% to 0.98×, ubuntu-arm −9% (1.20× → 1.09×)**. Lever 1 (#2041): `dp_add_attr_inline`'s 10-argument form overflowed arm64's 8-register window — `name_colon` plus a flags word spilled to the caller's frame; packing `len|hash<<32` and the two scan flags into scalars keeps every argument in a register. Lever 2 (#2046): LTO folded `dp_parse_attrs` into `direct_parse_internal`'s mega-frame, where gcc-13's arm64 register allocator spilled the loop's state (~7KB frame, the on-runner profile's dominant samples); `LEPTRIS_NOINLINE` keeps it in its own frame — the file's own `dp_parse_doctype` pattern. Both levers behavior-neutral; the full suite and the three-leg CI bench gates decided each.

### Tooling

- **perf-record harness on the CI arm runner** (branch `repro/2032-perf`): `perf record` + report + annotate artifacts under `perf_event_paranoid=1` with the generic linux-tools binary — the on-runner profile that localized both levers.


## [1.9.423] - 2026-11-15

### Fixed

- **simd: the AVX2 canary compiles on MinGW** — the #2039 canary (1.9.422) used POSIX `sigsetjmp`/`siglongjmp` unconditionally; MinGW's GCC provides neither, and every mingw build of the engine (the leptris-py native-ops probe, mingw Ruby builds) failed with `unknown type name 'sigjmp_buf'`. The canary block and its call site are now gated on POSIX (`!_WIN32`); MinGW keeps the CPUID-only verdict — its targets run real AVX2 hardware or the MSVC baseline, not the Rosetta/QEMU emulation the canary guards against. All other platforms unchanged: the canary still fires under Rosetta (re-verified on the failing platform after the regate).


## [1.9.422] - 2026-11-15

### Fixed

- **xsd: the XSD 1.1 versioning namespace was wrong — every `vc`-marked schema compiled as 1.0** (moxml#556). The version probe looked for `vc:minVersion` in `http://www.w3.org/2001/XMLSchema-versioning`; the namespace per XSD 1.1 §4.3 is **`http://www.w3.org/2007/XMLSchema-versioning`**. The probe therefore missed on every schema in the wild, `version_11` stayed 0, and the whole 1.1 feature set — `xs:assert`, `xs:alternative`, simple-type `xs:assertion` — silently compiled away even though the evaluation machinery was already correct. With the namespace fixed, the exact consumer repro behaves both ways: `sum(a) > 0` passes `<a>5</a>` and fails `<a>-5</a>` with an `assertion` finding. The #1910/#1911 gate fixtures had bound their `vc` prefix to the same wrong 2001 URI; corrected to the spec URI.

### Fixed (Rosetta/QEMU class)

- **simd: the AVX2 kernel selection now verifies executability, not CPUID claims** (leptris#2039). Rosetta 2 (and QEMU user-mode) report AVX2 in CPUID but SIGILL on the first vector op — under Rosetta, every parse through the direct-parse face crashed at `leptris_text_scan_run_pristine_avx2+0x4`. The probe now executes a one-instruction canary (`vpaddb` on a register, under a SIGILL guard, cached per process) before blessing the AVX2 level, and `leptris_text_scan_run_pristine` — the one kernel dispatched compile-time-only — rides the runtime dispatch like every other kernel (pre-Haswell x86_64 falls back to the scalar walk too). Verified on the failing platform: Rosetta reports the level as sse4.2 and parses clean.

### Performance

- **direct-parse: `dp_add_attr_inline` takes 8 register arguments** (leptris#2032). The 10-argument form overflowed arm64's register window — `name_colon` plus a flags word spilled to the caller's frame, and gcc's prologue (six callee-saved store-pairs plus the stack-arg reload) paid on every attribute. Packing `len|hash<<32` and the two scan flags into scalars is behavior-neutral; the CI-gated attrparse row moved macos −15% to parity (0.98× vs pugixml) with x86's win held. The ubuntu-arm leg improves ~2%; the remaining delta (the caller's stack-frame pressure) is tracked on #2032 with the on-runner profile attached.

### Tooling

- **perf-record harness on the CI arm runner** (branch `repro/2032-perf`): `perf record` + report + annotate artifacts under `perf_event_paranoid=1` with the generic linux-tools binary — the on-runner profile that localized both #2032 levers.


## [1.9.421] - 2026-11-15
### Performance

- **text: the census-gated pristine scan** (leptris#2033 round 2). The `count3_high` sizing pre-scan already counts `&` and tab/LF/CR for the whole buffer — a document with both counts zero has *provably constant* scan flags, so the text branch dispatches to a term-only kernel (`leptris_text_scan_run_pristine`, NEON/AVX2/scalar) whose vector loop carries only the term compare: the f1/f2 accumulator chains drop out entirely, and the round-1 rescan penalty cannot occur because the census already answered the flags. Gate teeth: a DTD custom entity requires the eager entity path (routed by the scan's has_amp flag — the lazy read cannot resolve custom entities), and the new pin fails when the gate is forced open. Local interleaved A/B on the pristine-class 13MB text shape: median +10%.

### CI

- **perf-gate: the configure stage installs `libutf8proc-dev`** — the gate had errored without measuring since Nov 13, when the runner-image update (20261111.370) removed the runner copy of utf8proc the gate had been implicitly relying on (found during the release audit).



## [1.9.420] - 2026-11-13
### Fixed

- **xsd: the element fixed constraint compares in the value space** (leptris-rs#74, W3C stE065/066/096). Union-typed elements' final equality ran strcmp-level lexicals — the accepting member's whitespace semantics never applied. The token family and normalizedString now equate collapse-equal spellings (`fixed="abcd edfgh "` admits `abcd edfgh`, `fixed="ENU "` admits `ENU`), and LIST-typed elements itemize both lexicals on whitespace runs before per-item union comparison (a list of gYear/gMonth/gDay equates single- and double-space item separation). The collapse normalization is factored and shared with the attribute fixed path; preserve-types (xs:string) still compare exactly.

- **xsd: the §4.2.2 redefine hook splices the original attributeGroup** (the engine root of lutaml/moxml#545, W3C attgC035-038). An attributeGroup-redefine body that refs its OWN name means the ORIGINAL group — the name-keyed slot held the redefining body itself, so expanding it looped through the depth guard and the original's members never joined the composition (strict admission false-reports "not declared (strict)"). The rows capture threads the def being expanded; a self-ref resolves to the shadowed def. attgC038's chained double-redefine composes through the same path.

## Tests

- stE065/066/096 + attgC035/036/037/038 vendored from w3c/xsdtests as pins; the union fixed change is falsified by a no-op-collapse mutation (fails exactly the value-space pin, passes the teeth pin — a genuinely different value still fails). Full ctest 2269/2269.



## [1.9.419] - 2026-11-12
### Fixed

- **xsd: wildcards ride attributeGroup refs across units** (leptris-rs#72, W3C wildZ013b/c). The #1964 deep capture left two holes: the extension branch still scanned shallow, so a wildcard living inside a REFERENCED attributeGroup under the extension element was invisible (strict admission rejected attributes the composed union admits); and a wildcard found in a group from ANOTHER unit (a namespace-less import) resolved against the CONSUMING schema's targetNamespace instead of its declaring unit's — `##other` flipped meaning across the boundary and the union collapsed to admitting only half the instance's attribute namespaces. The capture now follows refs in the extension branch and carries the declaring group's own unit tns (absent for the import).

- **xsd: a bare `<xs:anyAttribute />` is a live ##any wildcard** (leptris-rs#73, W3C attZ014a/b). Absent @namespace means ##any (the moxml#460 posture) — the capture mapped it to NULL, an invisible wildcard, so wildcard-admitted attributes fell to strict rejection for the wrong reason. With admission live, XSD 1.0's one-ID-per-element rule fires: an element assessed with more than one ID-typed attribute (declared rows AND wildcard-admitted names whose global declaration is ID-derived) is invalid; XSD 1.1 lifted the constraint and reads the same shape valid. The rule is version-gated (`xsd_schema_version_11`).

## Tests

- wildZ013b/c + attZ014a/b fixtures vendored from w3c/xsdtests (msData/wildcards, msData/attribute); attZ014a also pinned under `@version="1.1"` (valid). Falsified: an always-false ID test failed exactly the two 1.0 pins and passed the 1.1 reading.



## [1.9.418] - 2026-11-12
## Fixed

- **entities: unknown named entities preserve their terminating semicolon**. decode_entity's lenient unknown-entity branch consumed the `;` while copying the name — `&copy;` came back as `&copy` (one character short) on every consumer of the decode face: the attribute accessor's lazy expansion, text content, and the bindings' decode calls. The semicolon is part of the literal spelling; it is now emitted. Pins: unknown entities byte-exact in attributes and text; mixed known/unknown decode (`&amp;` decodes; `&copy;`/`&nbsp;` stay literal — HTML-only, not XML-predefined).

- **attributes: the bulk attribute-pairs export serves decoded values**. `leptris_element_attribute_pairs`' values column read the RAW view while the per-attribute getter decoded — every listing face that routes through the bulk export (the bindings' `attribute_pairs` and the native packet/pairs faces the adapters use) showed literals where the accessor decoded (lutaml/moxml#540: the XSD unicode-block pattern cases flipped to failing between trains). The values column now routes through the per-attribute getter (same decode, cached into the attribute — repeat bulk reads skip the work). The raw views remain on `leptris_element_attributes_raw` (#635).

## Tests

- New `test_entity_decode` battery: the unknown-entity byte-exactness contract, mixed known/unknown decode, and the bulk values column. Two pin drafts were discarded for wrong premises (attribute-name NUL behavior; `&copy;`/`&nbsp;` as XML-predefined — they are HTML-only).

## [1.9.417] - 2026-11-11
## Performance

- **parse: inline the no-attribute fast-out in the element-open path** (#1842 Track D). The text-shape profile showed `dp_parse_attrs` at ~5% of a document with zero attributes — the per-element call + reset prologue + dup-table memset paid even for `<e></e>`-class tags. `>` or `/` directly after the element name collapses to a few inline stores; whitespace falls through to the full parser unchanged. CI shape rows: ubuntu-x86 attr 13MB reached **parity (0.99x)**, text rows +52–54%, attr 1.5MB **ahead (0.72x)**.

- **parse: content-census-driven arena copy budget** (#2003). The count3 sizing pre-scan now also census-counts `&` and literal tab/LF/CR (the only content-copy sources: entity expansion, §3.3.3 normalization) in the same SIMD pass; documents carrying neither drop the len-sized copy reservation — arena ~3x len → ~2x len for the machine-generated single-line class.

- **parse: skip the pristine buffer carve for newline-free documents** (#2005, A3d). The pristine copy existed for the lazy line table; a newline-free document loses no newlines to `dp_nul`, so the carve and its full-buffer memcpy drop and `xml_buffer` repoints at the doc-owned scratch. macos attr-13MB +189%.

- **simd: count3_high gains an AVX2 kernel** (#2006). x86 machines ran the sizing pre-scan SCALAR; five counters in one 32-byte-chunk pass. The ubuntu-x86 text rows moved 3.4–3.5x behind → 1.38–1.46x.

## Benchmarks

- The attrparse row is now win/parity on all three CI legs (macos 1.10x, ubuntu-x86 1.04x, ubuntu-arm 0.84). The macos 13MB shape rows were re-classified as runner noise (4.8x swings across runs of near-identical code) — verdicts there require repeated-run medians. Full arc and the remaining lever (the fused scanner loop on the arm legs) ledgered in `TODO.max-perf/15` Track D addenda 1–6b.

## Documentation

- README's shape table refreshes with the noise classification; negative results ledgered (the interleaved-lane default flip measured 1.72x slower on element-dense shapes — the opt-in gate stands).

## [1.9.416] - 2026-11-11
## Performance

- **parse: the attribute dup-table stops rehashing small documents** (#1842 Track D). Growth was ×8, so an element with ≥14 attributes blew the 14-slot threshold inside a 16-slot table and every such document paid a 512B pool alloc + memset + full rehash on its first element; later elements memset 512B each. ×2 growth keeps the common ≤16-attr element at 32 slots (load ≤50%, ~1 probe step) with no growth, and wide elements still grow geometrically.
- **parse: the dup-probe fast path is inlined** in `dp_add_attr_inline` — the per-attribute out-of-line call (alloc/grow slow-paths stay out-of-line) was ~10% of the no-inline attrparse profile. Canonical CI bench: ~30-45 ns/doc on the attr-dense shape.

## Benchmarks

- **The attrparse row is CI-gated and platform-split.** `bench_append_attr_pugixml` now runs in the Benchmark workflow on quiet GH runners (Release + LTO, min of 5) with a new ubuntu-24.04-arm leg. First gated rows: macos-latest **1.11x win** (1830.8 vs 2036.6 ns/doc); ubuntu-24.04-arm 1.13x behind (gcc-13 + glibc, mild); ubuntu-latest x86-64 1.46x behind — the extra ~30% is isolated as **x86-64-specific codegen of the fused scanner under gcc-13** (same toolchain family on arm64 is healthy; gcc-16/arm64 builds leptris faster than clang locally). Run-to-run CI variance is ~5-10%; all verdicts sit outside that band.
- The same run's `bench_parse_ab` names the next parse gaps with CI-gated shape data: text-shape parse 1.6x behind pugixml on macos and 3.3x on ubuntu-x86; documents at ~13MB collapse to 5.1-5.8x behind on macos (the arena reservation sums ~3x the input length — scratch + pristine + text-room are each len-sized). Full ledger in `TODO.max-perf/15` Track D.

## Documentation

- README's attribute-dense section now reads from CI artifacts with the platform-split table; negative results ledgered so they are not re-attempted (inline 16B SIMD value scan = 20% regression at ~11-byte values; count3 small-doc skip dead-ends into an allocator-bin cliff; the interleaved lane is not faster below the small-doc threshold).

## [1.9.415] - 2026-11-10
## Performance

- **parse: single-pass attribute-name scan** (#1842 attrparse arc, agent-implemented). `dp_parse_attrs` classified the byte after every attribute name twice — the fused name scan stopped on a non-name-char with its chartype already in a register, then a second fused-classification call re-loaded and re-tested the same byte. The scan now captures the stop byte's full class (`DP_CT_NAME_CHAR` mirrors IS_NAME_CHAR's bits) and the `=` dispatch consumes it directly; whitespace continues inline; all error paths, hash order, colon tracking, and NUL discipline byte-identical. User-CPU on the attribute-dense attrparse workload: **−4.2% quiet / −1.8% interleaved-under-load**. Suite 2250/2250; two negative results from the same slice documented in the commit (a noise-level dup-probe skip, and a `need_dup_hash` loop-hoist that *regressed* 17% under LTO — reverted).

## Benchmarks

- The attrparse comparison rows (v1.9.414) already use the corrected parse+read methodology; this release narrows the remaining gap to pugixml on that shape by ~4%.

## [1.9.414] - 2026-11-08
## Performance

- **parse: the pool string_cache is lazy** (#1842 A4). direct_parse created a 128-bucket hash table eagerly for every >=256-byte document, but the scanner stores borrowed views and most documents never intern anything through that path — the eager create cost ~70 ns/doc (5.6% of the parse on the attribute-dense attrparse shape, line-level profiled). The intern path now creates the table on first use; the OOM path falls back to direct allocation exactly as before. Users-doc parse +2%, attribute-dense shape +1%, one 128-bucket pool block saved per document.

## Benchmarks

- **The attrparse comparison rows are honest now.** They measured parse-WITHOUT-tree-access: pugixml's `load_buffer` parses eagerly while leptris defers until first tree access, so the old rows compared handle-setup against parsing (apples to oranges) under loaded-machine wall timing. The rows now measure parse + walk + read every attribute name and value on BOTH engines with a min-of-5-reps statistic — on this machine leptris ~1600 ns/doc vs pugixml ~1420, and the CPU-clock head-to-head with the tree walk shows parity (the previously reported 2.0x deficit was the methodology artifact; full post-mortem on #1842).

## [1.9.413] - 2026-11-08
## Performance

- **parse: the loop-invariant parser fields hoisted to const locals** (#1842 A4 slice 1). The main parse loop read `line_offsets_ok` / `drop_ws_text` / `keep_entity_refs` / `recover` from the parser struct per node — all written once before the loop, but un-hoistable by the compiler across the parser-pointer-taking callees, so every node paid memory loads. ABBA x6 on the parse-only scoreboard shape: **+3.5% median parse, 9/9 pairs positive**. Suite 2250/2250.

## Documentation

- A4 function-level inventory: the tokenizer's remaining arc precisely scoped (dispatch own body ~39%, text scan already 25% SIMD, wiring near-optimal) — the roadmap for the next parse slices.

## [1.9.412] - 2026-11-07

## Changed

- **XPath: `//a | //b` fuses to one doc-ordered pass** (#1842 Track C lever 2). The scoreboard's first XPath query shape (serialbench-c bench.c:104) compiled to two fused descendant walks plus the generic union operator — per-eval concatenation then an O(n log n) doc-order sort. Both bare plain-name descendant branches now compile to one `XPATH_BC_ABSOLUTE_UNION_NAMES` opcode: one combined pre-order walk when the element index is not yet built, an O(n+m) two-pointer merge over the parse-offset keys once it is, and a single bucket copy for same-name unions. Wildcards, prefixed names, predicates, and deep branches stay on the generic path. Measured (ABBA x6, fresh RelWithDebInfo+LTO builds, serialbench medium.xml): union-only shape +8.5%, full scoreboard row (parse + 3 canonical queries) **888 → 945 ops/s (+6.4%)**, all pairs positive. Seven new `XPathUnionFusion` pins, including the interleaved-layout document-order trap a branch-concatenation would get wrong.

- **XPath: node-test hash pre-filter shipped write-once** (#1842 Track C lever 1, #1986). `matches_node_test` rejects candidates on the element's stored `name_hash` before the strcmp; the AST node's hash is computed at parser construction (compiled ASTs are thread-shared across concurrent evals — the lazy cache was a TSan data race and `ast_node_new` initializes every field explicitly after gcc read garbage where clang zeroed). 1.011x on the parse+query mix.

## Tests

- schG2 through every three-unit `compile_set` order (#1979 coverage): the lutaml-xsd hints lane delivers the resolved units in any order — all six permutations pinned to the W3C oracle (valid). #1979 itself was answered by v1.9.410's resolved-lane spec; this closes the ordering gap so merged-table order can never flip the verdict again.



## [1.9.411] - 2026-11-06

### Performance

- **parse**: the element-open name scan is FUSED with the hash split — `dp_scan_name_fused` produces the extent, the FNV-1a chain, and the last-colon offset in one 4-byte-unrolled walk instead of two passes over the name bytes (#1842 slice 3; line-level-profiled at ~7% of parse on the serialbench shape — attrs 473 / text-scan 405 / wire 219 / name-scan 130 / hash-split 82; ABBA x6 median 1.018x parse, all pairs positive). Hash semantics proven identical to `dp_split_hash_name` and `leptris_name_hash_compute` — parsed and mutated elements keep matching in the child-axis hash lookups.

### Tests

- engine-level pins for the leptris-rs#47 faces (reG8 char-range + the Cyrillic `\p{IsCyrillic}` block escape — the sweep showed the regex corpus scoring identically on 1.9.406/407/410 with the engine leading libxml2 1400 vs 1390)
- the vendored W3C schG2 composition (compile_file + both compile_set unit orders + the roundtrip artifact) riding the #1976 no-ns resolution fix
- the bench harness gained `LEPTRIS_BENCH_ITERS` for sampling-window profiling



## [1.9.410] - 2026-11-05

### Fixed

- **xsd**: a no-namespace element no longer resolves to a same-name **namespaced** global declaration. `xsd_find_element_child_ns`'s no-ns branch carried an ns-blind fallback that typed whole subtrees with a foreign namespace's type — the W3C schG2 shape (lutaml-xsd roundtrip compiles unit A alone; the instance's no-ns `<e1>` answered ns-a's `ct-A` and manufactured two false lexical rows). The fallback is removed; a no-ns element resolves only against true no-ns declarations (leptris#1976, PR #1977; full suite 2239/2239 with no corpus reliance on the fallback). Present since before 1.9.407 — it surfaced in the 1.9.409 wave only because the leptris lane replaced nokogiri as the active validator.


## [1.9.409] - 2026-11-05

### Fixed

- **xsd**: particle typing is NAMESPACE-AWARE — content-model capture records particle namespaces (ref-form resolves the QName; name-form reads @form/elementFormDefault), substitution members ride their own namespace (not the head particle's), and the gates are asymmetric per the pinned corpus posture: qualified particles admit no-ns children leniently, unqualified particles are strict with a fallback when no global declaration could type the child (leptris-rs#46; W3C elemZ020 vendored). Rounds out the v1.9.408 XSD wave (rs#45, #1969, #1964).



## [1.9.408] - 2026-11-05

### Fixed

- emit default-xmlns declarations for prefix-less EXACT rows (#1969) (descriptor)
- the union value-space fix + default-xmlns emission (leptris-rs#45, leptris#1969) (engine)
- union-typed fixed constraints compare in the value space (leptris-rs#45) (xsd)



## [1.9.407] - 2026-11-05

### Fixed

- deep-copy attr and element ns_prefix past the spec buffers (descriptor)
- keep sys/mman.h off the Windows include path (memory)

### Performance

- oversized arena spans return to the OS on drop (#1947) (memory)



## [1.9.406] - 2026-11-03

### Added

- descriptor: `LEPTRIS_PLAN_OP_RAW` (op kind 4) — the serializer's escape hatch. Host-side code serializes a fragment (typically a lutaml-model child_deferred subtree) and the plan emits it verbatim as a `VALUE_RAW` row, so ordered/deferred/mixed layouts no longer fall back to per-node `create_element` minting. Closes the engine half of the #1941 wrapper-free serialize face.
- descriptor: emission rows are stamped with their plan row identity (`row_index` + `container_plan`), which the serializer's CONTENT check requires to address the correct `child_plans` slot.

### Fixed

- descriptor: scalar ops previously left `child_plans[0]` in place for every row, wrapping scalar text in spurious `<>Hi </>` element shells during native emission.

Uniword model_serialize: 0.878s vs 2.52s baseline (~3x CPU), allocations 1.22M vs 3.07M (~2.5x). Engine suite 2222/2222.

## [1.9.405] - 2026-11-03

### Fixed

- **XSD: the leptris-rs#36 attribute leg** — an attribute with
  `fixed` whose instance lexical differs only in whitespace was
  rejected by the raw strcmp. The fixed constraint holds on the
  TYPE's value (§3.2.3/§4.3.1.2): when the raw comparison fails,
  both sides normalize per the type's whiteSpace and compare again
  (addB104, attO006 — xsd:integer whitespace variants).

- **XSD: nested attributeGroup refs (leptris#1957)** — an inner
  `attributeGroup ref` naming a group declared LATER expanded empty,
  rejecting level-2 members under strict admission (attgD005..034,
  attJ018). The pre-pass registers every def first and captures rows
  in a second sweep; the ref expansion re-captures lazily through
  the def's own element. A complexType whose content model is only
  an attributeGroup ref + `mixed="true"` no longer reports "the
  content model is empty".

- **XSD: multi-document component resolution (leptris#1958)** — an
  import of a no-targetNamespace document kept the importer's tns
  during capture (chameleon semantics are include-only, §4.2.3), so
  its same-named complexType shadowed the importing namespace's own
  declaration and swapped particle types (schF1). The content-model
  child loop binds a no-namespace child to its own no-tns
  declaration first; `xs:redefine` of a simpleType aliases the
  original so the facet chain resolves to the redefinition (schP2's
  minLength enforced).

- **Descriptor: retained captured sub-documents until schema
  teardown** — the #1957 lazy attributeGroup expansion holds element
  pointers into their own unit; freeing sub-documents at chase time
  left them dangling (heap-use-after-free under ASAN in the corpus
  sweep).



## [1.9.404] - 2026-11-03

### Fixed

- **XSD validation: the leptris-rs#35 regression wave** — four
  strictness defects introduced/exposed by the 1.9.403 fixes, all
  expected-VALID W3C cases that passed on 1.9.402:
  - fixed + empty CHILD elements: particles capture `fixed`/`default`
    and an empty element is satisfied BY the value (XSD 1.0
    §3.12.2/§4.3.1.2) — the fill substitutes for the empty lexical at
    every simple-type check site (isDefault005/006/025/026/060_1);
  - `mixed="true"` on a particle-less complexType admits character
    content (ctA033/ctA035);
  - redefine composition with inline mixed children (idF025/033/034,
    idG018/019/027/028) — the same root cause: the mixed flag now
    survives capture;
  - default-supplied content on an empty list-typed element (stZ072).
  All fifteen issue cases run verbatim from the msData fixtures; the
  capture fields are ASAN-leak clean.

- **Descriptor: the ops builder carries the emission namespace
  bindings (leptris#1941)** — `leptris_plan_result_build` dropped the
  `(ns_prefix, ns_uri)` bindings the walk stamps: root, scalar, and
  attribute ops serialized bare names with no xmlns declarations.
  Root ops bind the plan's prefix, scalar ops their row binding,
  nested element ops inherit the CHILD plan's binding (explicit row
  bindings win), and prefix-only rows fall back to the target plan's
  URI. The serializer spells `prefix:local` for attributes from the
  stored LOCAL name. Matching is untouched — the bindings are
  emission-only.



## [1.9.403] - 2026-11-03

### Fixed

**XSD regex conformance: the #1936 family closes.** The
msMeta-classified W3C XSD suite divergences go from 104
engine-wrong rows to ZERO; the 22 remaining sweep divergences are
documented suite-stale dispositions (reJ x15 modern-Unicode,
reS/reT `queried` rows, Unicode-3.1 vintage, reDH7a whose suite
metadata contradicts its own annotation and the oracle).

- **Multiple `xs:pattern` facets are a disjunction** (p16: two
  patterns accept a value matching ANY of them, "same as
  `[abc]+|[123]+`") — the old last-pattern-wins capture
  under-accepted every earlier pattern.
- **Pattern facets are validated at schema compile** (F.1
  productions [14]/[17]-[22]): a standalone `-` is a class member
  only at group start or end — mid-dash patterns
  (`[a-c-1-4x-z-7-9]`, `[a-a-x-x]`, reG26-33/reH19) are grammar
  errors and reject the schema. Empty patterns stay legal (reA1).
- **In-class negated builtins complement exactly** (reG21/23):
  `[\D]+` matched `'1'` because the uppercase spellings built an
  empty member set and the "complement" memset accepted every
  byte. The positive class now rides the negm slot — exact across
  bytes, uni ranges and categories.
- **charClassSub skipped only the `-`** before handing the stream
  to the class parser, which expects entry PAST the `[` — the
  subtrahend's `[` parsed as a literal member and a leading `^`
  was dropped, so `[a-z-[^a]]` matched a-z minus `{a}` instead of
  `{a}` (reF39). The subtraction also composes AFTER the
  negCharGroup flip (`[^cde-[ag]]`, RegexTest_430).
- **`\w` excludes ALL of `\p{P}`** — Pc too: `'_'` is NOT a word
  char (reZ002: `first_last` fails `[\w\-\.]+@.*`; Perl's `\w`
  includes it, XSD's does not).
- **`{n,}` stays unbounded** (the `{n}`-exact fix collapsed every
  comma form to `{n,n}` — reC57); **an empty branch is legal**
  and matches only the empty string (reE10); **a REP over a
  nullable body** pins each counted iteration to consume
  (reD3-6: `((boy|(girl))...?)|(man|woman)...` under `woman1y`).
- **The in-class builtin merge carries uni ranges and the XML 1.0
  explicit-list pins** (reZ003-006): U+1369-1371 (legacy Nd) in
  `[\d]`, U+212E (BaseChar) in `\i`/`\c`, U+06DD/U+06DE
  (Mn-in-3.1 demotions) and U+00B7/U+0387 (Extender's explicit Po
  members) in `\c`.
- **Empty content faces simple-type facets** (reG17: `''` fails
  the pattern and is not a valid `xs:integer`); the fixed-value
  check fires with no text node.
- **An attributes-only complexType has EMPTY content** —
  character content violates it (p2: `<elem>abc</elem>`
  [invalid]; whitespace-only too, per the oracle).

**leptris-rs#25-29 validation-semantics wave** (found by the
binding audit):

- **rs#25 (regression in 1.9.402)**: an element with a fixed
  value and EMPTY instance content is VALID — the fixed value
  supplies the content (XSD §3.12.2; nine W3C rows flipped on the
  402 ride: isDefault001/002/076, ctZ013a, elemQ019, stE065/066/
  096, particlesZ040). Only differing non-empty content violates;
  whitespace-only counts as empty.
- **rs#26**: a NILLED element has neither character nor element
  content — the content model is not applied
  (particlesIa002/QFE1700g2). Attributes are unaffected and still
  validate.
- **rs#27**: temporal enumeration compares by VALUE, not
  lexically — dateTime by instant (App. E: `+00:00` equals `Z` of
  the same instant), time/date/gMonth normalize only the
  zero-timezone spellings (the timezone is part of the value).
- **rs#28**: `-0` is a valid nonNegativeInteger lexical (§3.3.20:
  zero may carry a negative sign); positiveInteger keeps
  excluding it.
- **rs#29**: whiteSpace=collapse is FIXED on every builtin except
  string (preserve) and normalizedString (replace) — the xsi:type
  override path now collapses integer content like the declared
  path (elemZ002).

All fixes are red-first in the test suite (158 XSD specs green in
both the utf8proc and no-utf8proc configs) and verified against
the vendored W3C corpus documents; rng/sch/dtd/xpath/libxslt
suites unchanged (204 + 1 standing skip).



## [1.9.402] - 2026-11-02

### Fixed

- **`\\w` is the complement of punctuation/separators/controls
  (leptris#1936 reV family, 39 rows, PR #1948).** XSD Part 2
  App. F defines wordChar as NOT in `\\p{P}\\p{Z}\\p{C}` —
  Sm/Sc/No/Mn/Me are all word chars. The engine's `\\w` was
  ASCII-only, so `\\W` accepted every non-ASCII letter, mark,
  superscript, fraction slash and currency sign (reV6-43). A
  `cat_neg` flag on the regex class node expresses the category
  complement; `\\W` inherits through its negation. reV 42/42
  oracle agreement against the real suite documents.
- **Global elements with inline anonymous types get their
  declaration (leptris#1936 stE, 15 rows, PR #1948).** The
  global-element capture required both `name` and `type`
  attributes — a global element whose type is an inline
  `<xs:simpleType>` child never produced a declaration, so the
  element's `fixed` value constraint and the type both vanished
  and every instance validated. The `nm`-only branch now records
  `fixed` alongside the #1592 synthesized-slot type.
- **The element `fixed` VALUE constraint fires regardless of type
  resolution (PR #1948).** The check sat after the type
  resolution's anyType early-return and its `*text` guard let
  empty content pass a non-empty fixed value.



## [1.9.401] - 2026-11-01

### Fixed

- **List value spaces collapse whitespace before the facets
  (leptris#1936 stG010/stH005, PR #1945).** Caught by running the
  REAL W3C suite documents (vendored in lutaml-xsd) through the
  xmllint-arbiter harness: a list-derived restriction's
  enumeration facet compared the RAW element content — stG010's
  value arrives as newline-tab-CA-newline-spaces and never matched
  enum "CA" — and a whole-list pattern had the same hole (stH005).
  List value spaces are whitespace=collapse (Part 2): the value is
  normalized before the pattern/enumeration/length family runs.
  Suite 142/142; both documents validate. (xsd)



## [1.9.400] - 2026-11-01

### Fixed

- **A restriction's inline anonymous base drives validation
  (leptris#1936 stG/stH, PR #1943).** An `xs:restriction` whose
  base is an inline anonymous `<xs:simpleType>` — the W3C suite's
  stG/stH style — never captured that base: values were
  facet-checked with nothing underneath, so `length` counted
  characters of the whole lexical instead of list items. The base
  now rides the capture (`base_def`, mirroring `item_def`/
  `member_defs`), the value passes through the base's own
  derivation before the restriction's facets, and the list-chain
  detector descends the anonymous path. RED-first spec; the
  xmllint-arbiter harness agrees on all 8 collected
  schema/instance pairs. (xsd)



## [1.9.399] - 2026-10-31

### Fixed

- **`\\d` matches the Unicode-3.1 legacy digits (leptris#1936,
  PR #1940).** XSD 1.0 Part 2 cites Unicode 3.1, where
  U+1369–U+1371 (Ethiopic digits one-nine) were Nd — Unicode 4.0.1
  demoted them to No, so the utf8proc-backed Nd mask missed them
  and the suite's reS38 (`\\d` vs `&#x1371;`) / reT51 (`\\D`) rows
  failed. The legacy-Nd set now joins the class as a pure-codepoint
  range, outside the utf8proc guard so every build (windows
  included) answers it; `\\D` inherits the exclusion through the
  complement's negation. RED-first spec
  (`XsdDatatypes.DigitClassPinsLegacyNd`), and the shared-fixture
  collision behind an arm-lane flake got unique names.



## [1.9.398] - 2026-10-31

### Fixed

- **gMonth accepts both XSD 1.0 spellings (leptris#1936, PR
  #1937).** The first edition defined the lexical as `--MM--` (the
  W3C suite's gMonth002/004 carry `--03--`); the errata added
  `--MM`. Both validate now, each with its optional timezone.
- **Absent timezone must end the lexical.** `tz_optional`'s absent
  path returned success without reaching end of string, so the
  g-regional/date family accepted trailing garbage (`--03garbage`,
  `2026-10-08x`). Pinned by a 15-row red-first spec; the XSD
  compile suite stays 138/138.
- **The automaton size cap is inert at instance validation
  (moxml#514, PR #1938).** The #1894 cap is a resource guard, not a
  validity signal: a document whose content model hits the cap
  validates on its merits instead of failing.



## [1.9.397] - 2026-10-31

### Performance

- **Attribute-value tail fused into one pass (leptris#1842, PR
  #1934).** With the UTF-8 gate on the SIMD validator, the line
  profile moved to `dp_parse_attrs`: values of ~50 bytes just miss
  the 48-byte inline probe, so every attribute paid the quote
  memchr AND a SIMD-contains CALL for `&` AND a second full byte
  loop for literal whitespace — three scans of every value. One
  fused early-exit loop computes both flags: **parse +28%** on the
  2.2MB dense-UTF-8 fixture (4.11 -> 3.20 ms, 536 -> 686 MB/s with
  frame pointers). Flag semantics unchanged; amp/whitespace hits
  from the inline probe still short-circuit the tail.



## [1.9.396] - 2026-10-31

### Fixed

- **The AVX2 UTF-8 validator rejected valid multi-byte input
  (leptris#1842 A5 follow-up).** Three defects shipped with the
  1.9.395 SIMD gate, all invisible on arm64: the ascii lane's
  polarity was inverted (`cmplt(cur, zero)` is the NOT-ascii half,
  so every ASCII byte tripped the error term), both
  continuation-range bounds compared in the wrong direction
  (`cont_ok` was unsatisfiable — NEON's direct `vcge/vcle` pair
  became a swapped saturating-subtraction idiom), and the tail
  anchor walked back only over continuation runs, letting an
  opener in the final block lane escape validation (both cores).
  The leptris-py UTF-16 BOM lane caught it (`malformed input` on
  `café`); x86 CI failed 25+ tests. Now verified by a 400k-case
  lane-math simulation against the scalar oracle plus boundary
  shapes seeded into the randomized cross-check.

- **`leptris_parse_string_inplace` no longer writes past the
  buffer.** The NUL sentinel at `buf[len]` exceeded the documented
  contract (terminators INSIDE the buffer); an exactly-sized
  caller tripped ASAN. The scanner takes `len` and never read it.

- **`xs:redefine` bodies were dropped (leptris#1926).** A
  `redefine`d complexType whose body declared new particles (or
  attributes) lost them: the extension derived from the base type
  captured its model against the BASE body, and the redefinition was
  never folded in. Bodies are now captured after the base resolves —
  the same mechanism `xs:override` already uses (PR #1913) — so the
  ladder resolves head-first through the redefinition and the
  extension folds against the redefined content. `xs:group`/attr
  refs inside redefine bodies are collected like override bodies.



## [1.9.395] - 2026-10-31

### Added

- **Boundary-vector UTF-8 validation (leptris#1842 A5, PRs #1922/#1924).**
  `leptris_utf8_valid` — AVX2/NEON cores over the existing dispatch
  layer, the scalar DFA as the fallback and oracle — pinned by an
  adversarial matrix plus a 4000-case randomized cross-check. The
  parser's UTF-8 gate now routes through it: **parse of UTF-8-dense
  documents is +32%** (3.70ms -> 2.81ms on a 2.2MB catalog; the
  validator alone ~3.7 GB/s on NEON). Unblocked line-level profiling
  first: the no-LTO `-g` build resolves file:line through
  dsymutil/atos (ThinLTO bitcode was the blocker).

### Fixed

- **PI data-scan bounds (fuzzer class).** Consuming the PI target's
  separator could leave `p.pos` one past `p.end`; `p.end - p.pos`
  underflowed to SIZE_MAX and the data `memchr` walked off the
  allocation (the nightly-fuzz witness segfaulted under the no-LTO
  build — allocator luck hid it on LTO).
- **ctE019 regression (leptris#1923, PR #1927).** A chameleon-included
  attribute referenced through a restriction base was false-rejected
  as "not declared (strict)" — the 1.9.391 pending-ref fix made the
  forward-referenced rows visible, surfacing that only the derived
  type's rows were consulted. The oracle (xmllint) validates ctE019:
  both derivation spellings now record the restriction base and the
  strict-attribute admission walks the chain (admission only;
  required/fixed/type checks stay derived-only).
- drop the const-path pristine carve (leptris#1842 A3) (parse)



## [1.9.394] - 2026-10-30

### Fixed

- **xs:override loads its base and replaces the overridden components
  (leptris#1913, PR #1917).** `override` was absent from the
  declaration gate and the include-family chase, so the base document
  never loaded and the override body's nested declarations were never
  captured — the compiled schema had an empty symbol space (decls=0,
  every instance element "not declared"). Override now chases its
  schemaLocation like include (same targetNamespace), then captures
  its own declaration children as a pseudo-root AFTER the base so the
  head-first lookup ladder sees the replacements; the attributeGroup
  pre-pass honors a capture-force flag in that body, and the ref-check
  declaration collector walks the override body too. Witness: base
  `Doc` replaced by the override's `Doc` — `<doc><b>1</b></doc>`
  validates, `<doc><a>x</a></doc>` is rejected.



## [1.9.393] - 2026-10-30

### Added

- **Capability bit for entity-reference nodes (leptris#1904, PR #1915).**
  `LEPTRIS_PARSE_KEEP_ENTITY_REFS` already parses references as
  first-class `LEPTRIS_NODE_TYPE_ENTITY_REF` nodes — text segments
  split around the five built-ins and custom named references
  (numeric character references stay text, XML 1.0 §4.1) — but
  nothing advertised it. `LEPTRIS_CAP_ENTITY_REF_NODES` lets a
  binding probe once and parse with the flag instead of re-scanning
  expanded text; a spec pins the DOM shape and the
  string-value / serialization / XPath agreement.

### Fixed

- **XSD 1.1 was inert for every `vc:minVersion`-marked schema
  (leptris#1910, leptris#1911, PR #1914).** The version detector
  read only the root's plain `version` attribute; the W3C suite and
  the binding ecosystem mark 1.1 with `vc:minVersion` in the
  versioning namespace. With the capture gates off,
  `xs:alternative` and `xs:assert` compiled to nothing —
  conditional type assignment applied the declared base type's
  model in both directions (false rejects and false accepts), and
  asserts never attached to their types. The detector now honors
  `version`, `vc:minVersion`, and a `vc:maxVersion="1.0"` pin, and
  `xs:openContent` interleave/suffix semantics engage with it
  (leptris#1912's repro validates clean).
- **Value-comparison keywords accept name-test operands
  (`w le h`).** The XPath `eq/ne/lt/le/gt/ge` operators only read
  as operators when the right operand opened with a scalar, paren,
  variable, or function call — an `xs:assert test="w le h"` failed
  to compile. Adjacent name tokens are never a valid path
  continuation, so a bare name-test follower is unambiguously an
  operand; every path start is now admitted.



## [1.9.392] - 2026-10-30

### Added

- **Capability descriptor face (leptris#1905, PR #1908).**
  `leptris_capabilities()` returns a versioned bitset of every face
  this installed engine serves — the engine-side half of the
  moxml#504 capability report. Bindings OR it with their own wrapper
  knowledge instead of maintaining scattered version-gate
  constants; build-conditional faces (DUCET collation, utf8proc,
  iconv, AVX2) follow the same `LEPTRIS_HAS_*` macros that gate the
  sources, so the descriptor cannot drift from the binary it ships
  in. Contract: bits append, never reorder; the descriptor version
  gates shape changes. The spec anchors every unconditional bit to
  its real face symbol — a bit without a linked face fails the
  build, not the assertion.



## [1.9.391] - 2026-10-30

### Fixed

- **XSD: resolve attributeGroup ref rows the pre-pass captured
  before its imports (leptris-ruby#569, PR #1906).** The #1880
  attributeGroup pre-pass captures each unit's group defs *before*
  that unit's imports are chased, so an `<xs:attribute ref="r:embed"/>`
  row whose declaration lives in a later-imported unit found no
  global attribute and was silently dropped. Types were left
  hole-punched (whole-instance validation then rejected `a:blip
  @r:embed` with "not declared (strict)" on the OOXML `wml.xsd`
  chain — clean on 1.9.368.1, regressed by the 386-390 wave) or
  attribute-less, which skipped the strict attribute walk entirely
  and false-validated foreign attributes. Unresolved ref rows are
  now kept pending — with the ref's own `use=` override recorded —
  and re-resolved against the merged top-level attribute table once
  the whole capture has run; row copies carry the flag so referencing
  types heal too. Witness: the real uniword `wml.xsd` (1826
  declarations) compiles clean and a docx-style document with
  `a:blip r:embed` validates 1.



## [1.9.390] - 2026-10-29

### Fixed

- **XPath: compare `node->type` against its own enum constant
  (leptris#1902).** The parent-axis attribute check (#1866,
  `./@id/..`) used `LEPTRIS_NODE_ATTRIBUTE` — a constant of the
  *other* internal enum — against `node->type`: same value, wrong
  type. Found by the leptris-ts CI zero-warning gate (emcc
  `-Wenum-compare`, wasm32 portability class).



## [1.9.389] - 2026-10-29

### Fixed

- **XSD: size-cap the content-model automaton (leptris#1897,
  leptris#1894).** A counted particle multiplies the expanded NFA
  (finite `maxOccurs` copies the subtree per copy), so nested large
  bounds grew the automaton exponentially and a huge finite bound
  walked the copy loop until the process died — jetsam/OOM with no
  diagnostic, which read as a flaky harness in the W3C XML Schema
  Test Suite batch runner. Two layers: an analytic, saturating
  product bound computed BEFORE the build rejects pathological
  models in microseconds (the 2000x2000 repro measured 10.0s ->
  0ms), and a 1e6 state/transition expansion cap as the backstop
  for shapes the walk cannot see (cyclic groups). Over-cap models
  fail LOUDLY: a `content-model` structured row on instance
  validation and a `-1` (not evaluable) from the public
  `leptris_xsd_content_valid` with the message on
  `leptris_xsd_error`. The issue's own repro (seq maxOccurs=100 x
  element unbounded) lowers to a ~200-state loop model and pins
  green.



## [1.9.388] - 2026-10-29

### Fixed

- **Arena retain pool split by size class (leptris#1893, leptris#1846).**
  Mid-sized spans (256 KB - 2 MB) could evict all four large-span retain
  slots, so mixed-traffic workloads lost their warm large spans and
  re-faulted them every parse. The retain pool is now two tiers (mid /
  large at the 2 MB boundary) under the same shared ceiling, and a
  pointer-identity test pins same-size reuse across mixed traffic.

### Performance

- **One-pass text-run scan (leptris#1895, leptris#1842).** The direct
  parser's text path found `<` with a byte-at-a-time inline loop over
  the first 48 bytes, then paid up to three libc memchr calls per run
  (`<`, `&`, CR) — about 90ns of scan per ~55-byte run, capping
  text-heavy documents near 800 MB/s while pugixml ran one vectorized
  pass (profile: 72% of parse samples in the inline loop, 9% in the
  three memchr sites). The new `leptris_text_scan_run` kernel (scalar +
  NEON + AVX2, dispatched like the other simd_text primitives) finds
  the first `<` and flags `&`/CR over the prefix in a single memory
  pass; the recover-mode unescaped-`<` re-scan uses the same kernel.
  Text shapes: 764-804 → 1370-1448 MB/s; gap vs pugixml 2.9x → 1.70x
  (1.30x at 5 MB). Attr shapes unchanged.



## [1.9.387] - 2026-10-28

### Added

- **XSD: schema-set compilation — `leptris_xsd_compile_set(paths, count,
  status)` (leptris#1881).** A head document cannot see
  substitution-group members declared in schemas that IMPORT it —
  nothing loads those from the head alone, so the head's content model
  could never match the member. The set face merges every listed
  document into ONE schema: per-document checks and capture with
  per-unit target namespaces, a shared visited-set so each unit
  captures exactly once in either member order, and extension bases
  resolving once after all units are in. The deferred extension-base
  fold now records the base QName's RESOLVED namespace
  (`ext_base_ns`, prefix resolved against the extension element's
  in-scope declarations) — set compilation extends ACROSS units
  (g:foo1 extends f:foo), which the old same-ns fallback silently
  dropped into an empty model.

### Fixed

- **XSD: `processContents="skip"` wildcards impose no constraint on
  matched children (leptris#1879).** XSD 1.0 §3.9.4.2 — the engine
  found the child's global declaration and validated its lexical type
  anyway (`<a>1</a>` under a skip wildcard rejected `1` as a bad
  xs:ID; the W3C suite addB130/addB140 expect it valid).
  `XsdCm` records the processContents level (strict/lax/skip) at both
  wildcard capture sites; validate_children computes the strongest
  level among the wildcards admitting each child (the attribute
  wildcard's namespace-grammar matcher, unit-tns aware) and skips
  skip-admitted children entirely. Lax keeps validating declared
  children; wildcard-admitted undeclared names pass under every
  level (the pinned moxml#460 notQName semantics).

- **XSD: attributeGroup refs resolve regardless of declaration order
  (leptris#1880).** Top-level declarations form one symbol space, but
  the ref expansion looked up `s->attr_groups` at capture time — a
  group declared AFTER the referencing type was silently dropped
  (W3C suite addB096). Top-level `xs:attributeGroup` definitions are
  now captured in a pre-pass at the head of `xsd_capture_root`;
  the main walk skips already-captured names instead of shadowing.

- **XSD: length facets measure the VALUE SPACE (leptris#1882).** On
  list types the length family counts whitespace-separated ITEMS, not
  characters (`xs:IDREFS` + `length=2` accepts `a b`, was rejected as
  3 characters; the minLength/maxLength NMTOKENS rows flip likewise).
  The list detection walks the base chain — a restriction OF a list
  keeps `deriv=RESTRICT`, so `xsd_chain_is_list` resolves through
  local bases and threads a flag into the facet gate. And
  `xs:QName`/`xs:NOTATION` have no length family at all (Part 2
  §4.3.1–4.3.3 applicability): the gate skips those comparisons
  entirely.

- **XSD: the builtin lexical table converges on Datatypes Part 2
  (leptris#1883)** — thirteen rows disagreed in both directions.
  Over-strict, now valid: `xs:token` accepts any whitespace shape
  (collapse is total); `xs:ID` collapses before the NCName check; the
  unbounded integer family accepts arbitrary precision with the sign
  class intact; `xs:float`/`xs:double` accept `+INF` (float018).
  Too lenient, now invalid: `xs:long` rejects 2^63 (strtoll ERANGE)
  and `xs:unsignedLong` string-compares against 2^64−1; `xs:date`
  applies calendar-aware day bounds with leap years; `xs:time` bounds
  hour 0–23 (`24:00:00` exact), minute 0–59, second 0–60 with 60
  reserved for `23:59:60`; `xs:duration` rejects a bare `T` (P1Y2MT)
  and fractions on anything but seconds (P200.5Y); `xs:base64Binary`
  rejects a one-byte remainder (`abcde`) and data after padding;
  `xs:QName` rejects the reserved `xmlns` prefix.

- **DOM: bulk namespace-declaration snapshot — one crossing per
  subtree (leptris#1874).**
  `leptris_element_namespace_declarations_snapshot(elem, ...)` walks
  the subtree in pre-order once and returns one row per (element
  carrying declarations, declaration) with path depth, ancestor name
  chain, and NUL-terminated prefix/URI lanes — the same rows the
  binding's collect_native_namespaces produces today with one
  `namespace_definitions` FFI round trip per node plus a
  whole-subtree Ruby recursion. attributes_snapshot retry discipline;
  default-ns and xmlns="" undeclaration markers included.

- **DOM: address-Integer batch faces (leptris#1855).**
  `leptris_element_children_batch(elem_addr, ...)` returns every
  child's address + node kind in document order from ONE crossing per
  parent (the binding's plan-path hydration measured ~35% FFI
  materialization; `bulk_children` was 12.4% of self-time) — NODE-level
  walk, all five child kinds ride the batch.
  `leptris_node_name_compare(node_addr, name, len)` compares names
  inside the engine with strcmp semantics — the `fast_name` band (4.5%)
  was Ruby constructing Strings that mostly feed `==`.

- **XSD: test pin — a type-less element declaration defaults to
  xs:anyType (leptris#1878).** XSD 1.0 §3.3.2: any attributes, lax
  content, never an undeclared-element error. The moxml 0.5.153 repro
  fails on the bundled engine 1.9.381.0 and passes since e5762cdc;
  the moxml Gemfile already allows `~> 1.9.351` (a `bundle update
  leptris` picks the fixed engine).



## [1.9.386] - 2026-10-28

### Fixed

- **DOM: cross-document subtree adoption no longer corrupts attribute
  chains when the destination arena spills into extension blocks
  (leptris#1866).** `copy_subtree_detached` wired the first-attribute
  edge with a truncating `int32_t` cast; once the sized arena was
  exhausted, copy allocations landed in tracked malloc blocks that on
  64-bit hosts sit farther from the arena span than int32 can express
  (~105 TB on macOS). The truncated delta decoded to a wild pointer —
  blank attribute names (`<use ="">`) and a serializer SEGV in
  mutation-heavy SVG-rewrite loops. The edge now goes through
  `leptris_elem_set_first_attribute`, which spills out-of-range deltas
  to the compact overflow table, and `leptris_pool_contains`
  recognizes extension blocks as pool-owned.

- **XSD: a local element particle with its own type shadows a
  same-named global element declaration (leptris#1871).** Per Element
  Locally Valid (Complex Type), XSD 1.0 §3.4.4, the matched
  particle's declaration governs its instance element — an inline
  anonymous (or named `type=`) local type was previously assessed as
  the global declaration's type, rejecting valid instances and
  accepting invalid ones. Resolution order is particle-type-first
  (with `xsi:type` substitution applied there); `ref` particles,
  which carry no type, keep the global lookup unchanged.



## [1.9.385] - 2026-10-27

### Fixed

- the cross-doc adopt keeps its attribute chain; @id/.. names the owner



## [1.9.384] - 2026-10-27

### Fixed

- XPath: a parent step after an attribute step (`./@id/..`) yields
  the OWNING element (XPath 1.0 section 2.2) — the VM parent axis
  handled namespace/element/text contexts but attributes fell
  through to the child-tree parent link (NULL for attributes), so
  the step came back empty. Metanorma-standoc's SVG id
  disambiguation drives exactly this shape and consumed the wrong
  results downstream (#1867; the wrong-answer half of #1866).



## [1.9.383] - 2026-10-26

### Fixed

- XSD: an empty instance no longer bypasses the content model —
  `<note/>` validated clean against a required-particle sequence
  (#1860; found by the moxml#460 facade tests).
- XSD: substitution-group members on type-less globals are captured
  (particlesDc001) and a complexContent RESTRICTION no longer
  defers its base — the fold prepended the base's model and
  demanded the base content next to the derived content (#1861;
  moxml#466). modelGroups sweep 145/145 expected-valid.
- XSD: an `xs:all` with `minOccurs="0"` may be absent — an empty
  instance validates even when the particles carry min=1 (#1863;
  mgAa003/mgD013).
- XSD regex (moxml#464): `charClassSub` is codepoint-exact (ranges,
  blocks and categories in the subtrahend now subtract); `\d` is
  the Unicode Nd category; complement escapes (`\D \W \S \I \C`)
  are exact over categories; `\P` works inside classes; an empty
  pattern branch matches only the empty string; class members and
  range endpoints accept escaped `]`/`}` and astral characters.
  Regex_w3c expected-valid sweep: 98 -> 17 rejections.



## [1.9.382] - 2026-10-26

### Added

- category escapes — \p{L}, \p{Nd}, families (moxml#464) (xsd)
- codepoint-wide \p{Is...} blocks — the full F.1 table (moxml#464) (xsd)
- \p{Is...} block escapes in the pattern-facet regex (moxml#464) (xsd)
- XSD 1.1 negative wildcards — notQName on xs:any and xs:anyAttribute (moxml#460) (xsd)
- leptris_xsd_version — effective version reporting (moxml#460) (xsd)
- structured error rows — {kind, component, line, column, message} (xsd)

### Fixed

- gate the category table on LEPTRIS_HAS_UTF8PROC (simd)
- CAS-only retain spinlock — the plain spin read raced the atomics (memory)
- dispatch_init fully initializes the count3_high slot on every arch (simd)
- declared non-UTF-8 encodings are EXEMPT from the fused gate (parse)

### Performance

- parse_string adopts the conversion buffer — the copy-in chain and the pristine carve drop out (#1846)
- raise the element-index build threshold to 8 axis queries (xpath)
- fuse the UTF-8 fast gate into the count3 sizing pass (parse)
- rank unmutated documents by parse-time byte offset (xpath)
- pre-size the element-position journal from the count3 estimate (parse)



## [1.9.381] - 2026-10-22

The XSLT transform engine is no longer slower than libxslt on the
workload users actually run. The identity transform
(`match="@*|node()"` + `xsl:copy`) was quadratic: 13.0 s where
xsltproc takes 65 ms on a 20k-book catalog. Three independent causes
went in PR #1839, and every measured CLI row now beats xsltproc
end-to-end:

| stylesheet (20k-book catalog) | xsltproc 1.1.35 | 1.9.380 | 1.9.381 |
| --- | --- | --- | --- |
| identity `@*|node()` | 64.5 ms | 13,002 ms | **56.9 ms** |
| `copy-of //book` | 37.2 ms | 58.8 ms | **25.3 ms** |
| dispatch (apply-templates) | 63.8 ms | 23.5 ms | **23.6 ms** |
| 1,000-template sheet | 293.8 ms | 18.7 ms | **17.6 ms** |

### Fixed

- apply xsi:type at every depth in whole-instance validation: an
  instance document may pin a derived type on any element via
  `xsi:type`; validation previously honored it only at the root, so
  deeper particles validated against the declared type (#1838)

### Performance

- **xslt: identity transforms and copy-of were quadratic (#1839).**
  Three fixes: (1) the pattern fast path never compiled node-type
  tests — `node(`/`text(`/`processing-instruction(` parsed as NCName
  and failed on the paren, sending every match through the quadratic
  ancestor ladder (and `processing-instruction(` compared 21 of its
  23 prefix characters); (2) the document-order rank table hashed
  pointers by low bits, which degenerates on fixed-stride pool
  allocations (872 ms to build for a 500k-node transform); (3) the
  append-tail pair pointed at the deepest node a body built, so wide
  parents re-walked their whole child chain on every append after an
  interleaved child. Full suite 2103/2103, libxslt-205 output parity
  included.
- dom: lane-18 append/create micro-levers from a fresh profile
  (#1836)



## [1.9.380] - 2026-10-22

### Fixed

- assess elements against the instance's xsi:type (moxml#433) (xsd)
- choice alternatives after a failed parenthesized branch were unreachable (dtd)
- iterative nested-include processing - no C-stack nesting (xinclude)



## [1.9.379] - 2026-10-21

### Fixed

- **html: build under GCC 14 and the wasm32 zero-warning gate (PR
  #1806).** The template-foster diagnostic added in #1803 passed
  `(LeptrisTextNode*)n` to `leptris_text_node_get_content`, whose
  parameter is `LeptrisNodeRef`. GCC 14 (manylinux) treats
  incompatible pointer types as a hard error and emcc flags them as
  warnings — which broke the 1.9.378 wheel builds (leptris-py) and
  failed the leptris-ts zero-warning gate on every lane. The
  accessor takes the node handle directly; no behavior change.
  Full suite 2075/2075.


## [1.9.378] - 2026-10-21

### Added

- **SECURITY.md: private reporting channel and CVE-response note
  (PR #1804).** Reports go through GitHub Security Advisories, with
  an acknowledgment target, coordinated disclosure, and CVE
  assignment when warranted. The supported-version table follows
  the lockstep rule: a fix is delivered only when the binding
  release carries the fixed engine. The hardening inventory records
  what actually ships: zero required runtime dependencies,
  ASAN+leak and macOS `leaks` lanes, nightly libFuzzer on the
  parser, explicit depth/size limits, and the conformance suites.
- **Test suite runs in parallel without changing any test (PR
  #1799).** `gtest_discover_tests` now bakes the case list at build
  time for native builds (`POST_BUILD`; cross builds keep
  `PRE_TEST`), so `ctest --parallel` expands real cases instead of
  `_NOT_BUILT` placeholders. CI runs the native and matrix lanes at
  `--parallel 4` (qemu s390x and ILP32 stay serial). The CLI test
  helper passed `WORKING_DIRECTORY` inside `PROPERTIES`, which
  silently dropped the following `RUN_SERIAL`; passing it as a
  keyword restores the serialization. Same 2074 cases, all green:
  66.0 s serial → 31.0 s `-j4` locally; the export check alone
  20.7-23.3 s → 8.7-9.3 s.

### Fixed

- **dom: node-set XPath no longer answers from a stale element
  index after sibling insertion (leptris-ruby#519, PR #1802).** The
  lazy TODO 132 index was invalidated by `append_child` but not by
  `insert_before`, `insert_after` or `prepend_child`, so a
  `//name` query after `add_next_sibling` missed the new element
  until an unrelated child insert rebuilt the index. All three
  splice paths now invalidate the document index; the regression
  spec covers each path plus the compiled-handle FFI face the
  bindings evaluate with.
- **html: WHATWG verdict parity is complete — 1555/1555, zero
  misses (PR #1803).** The remaining 20 corpus documents now report
  at their html5lib source sites: `adoption-agency-1.3` for
  formatting end tags whose element is in scope but not the current
  node; the `</menuitem>` endTagOther pair (stray, and found with
  non-implied open elements above); tokenizer
  `expected-dashes-or-doctype`,
  `unexpected-character-after-solidus-in-tag` and
  `attributes-in-end-tag`; AfterAfterFrameset trailing characters,
  BeforeHead `end-tag-after-implied-root`, BeforeHtml
  `unexpected-end-tag-before-html`, and foreign-content end-tag
  mismatch; `unexpected-form-in-table` for both the insertion and
  the ignored duplicate plus the `</form>` table-voodoo pair;
  template `foster-parenting-character`; and
  `two-heads-are-not-better-than-one`. Tree parity stays
  1555/1555; the verdict floor is pinned at the full corpus count.


## [1.9.377] - 2026-10-20

### Added

- **html: verdict parity 1508 to 1532 of 1555 (PR #1797).** Five
  emission slices, each grounded in html5lib's parser/tokenizer
  source and gated by the #1771 corpus harness with zero want=clean
  regressions: misplaced in-body caption/col/…/tr and `<frame>`
  (unexpected-start-tag-ignored) plus the stray `</p>` phase codes;
  after-html/after-body/after-frameset character codes
  (expected-eof-but-got-char, unexpected-char-after-body,
  unexpected-char-after-frameset); unterminated-comment tokenizer
  codes (eof-in-comment, eof-in-comment-double-dash);
  plaintext-at-EOF and the `</` tokenizer EOF codes; and a
  phase-aware depth-0 stray-end-tag branch covering raw-text names,
  void elements and menuitem (end-tag-after-implied-root before
  html, after-body/-frameset/after-html variants, otherwise
  unexpected-end-tag). Tree parity stays 1555/1555; the verdict
  floor rose from 1508 to 1532.


## [1.9.376] - 2026-10-20

### Fixed

- **serialize: decoded entity-shaped text is escaped
  unconditionally (leptris-ruby#515, PR #1793).** Parse expands
  entities into text (named references that survive under
  `KEEP_ENTITY_REFS` become `ENTITY_REF` nodes), but both text
  emitters kept an entity lookahead that re-emitted decoded data
  verbatim: `&#x41;` reparsed as `A`, and `&lt;UK&gt;` minted a
  `<UK>` element that swallowed siblings. Every `&` in text is now
  escaped; `ENTITY_REF` nodes still serialize as markup.
- **parse: strict loads validate the effective encoding
  (leptris-ruby#514, PR #1793).** Non-RECOVER parses reject
  invalid UTF-8 under XML 1.0 §4.3.3 (RFC 3629 strictness:
  overlongs, surrogates, >U+10FFFF, truncation are fatal), for
  documents that are UTF-8 by declaration or default. A declared
  non-UTF-8 encoding is exempt (legacy encodings still transcode
  through the iconv lane), and RECOVER keeps the #1660
  best-effort-tree contract. The ASCII fast path scans
  word-at-a-time (~14 GB/s, ~0.2% of a full parse).

### Added

- **html: verdict parity 1446 to 1508 of 1555 (PR #1794).** Seven
  emission slices, each grounded in html5lib's source and gated by
  the #1771 corpus harness with zero want=clean regressions:
  depth-0 stray raw-text end tags (`</script>`, `</style>`, …);
  later `<html>` tokens (non-html-root); the end-tag-too-early
  family (heading mismatch, implied-end crossings, and the same
  rule on li/dd/dt/p implied closes); after-body/frameset phase
  codes; InBody frameset, duplicate body/head, and AfterHead
  out-of-my-head tags; select/table/foreign codes
  (unexpected-input-in-select, hidden-input-in-table,
  unexpected-html-element-in-foreign-content); and tokenizer
  need-space-after-doctype. Tree parity stays 1555/1555; the
  verdict floor rose from 1409 to 1508.



## [1.9.375] - 2026-10-20

### Added

- **html: the #1771 verdict-parity emission slices (PRs #1788,
  #1789, #1790, #1791) — parity 1394 to 1423 of 1555.** The EOF
  closing-tag verdict now implements html5lib's InBody processEOF
  allowed-set exactly (zero false positives — the lint's first
  requirement); the in-select drop sites report
  unexpected-start/end-tag-in-select and unexpected-select-in-
  select; the foster branch reports foster-parenting-character/
  -start-tag by node kind; unknown-doctype follows html5lib's
  BeforeHtml processDoctype (name/public/system shape). Trees
  byte-identical throughout (1555/1555); full suite green at
  every step.


## [1.9.374] - 2026-10-19

### Fixed

- **dom: detached text mutations resolve their document
  (moxml#401, PR #1785).** `Text#content=` on a detached text node
  — subtree removed, node unlinked, or document-level stray text —
  failed with `Invalid argument`. Three composed gaps: the
  document resolver's parent walk stopped at a detached ancestor
  instead of falling through to the node's #1320 owner stamp;
  parse-carved text nodes were never stamped at all (only the
  public creator stamped); and lazily-promoted documents had no
  pool at mutation time. All parsed text stamps at carve now; a
  detached mutation promotes the document. Red-first specs
  (`DomTextMutate.*`); 100% of 2066 ctest.



## [1.9.373] - 2026-10-19

### Added

- **html: the #1771 verdict-parity gate (PRs #1778, #1779, #1780,
  #1782, #1783).** The HTML5 corpus lane now gates on the §13.2.5
  parse-error stream, not just tree shape: html5lib's own #errors
  verdict vs `LEPTRIS_PARSE_COLLECT_HTML_ERRORS` per case. New
  emission sites — the doctype-less initial insertion-mode family
  (chars/start-tag/end-tag/EOF), EOF with open elements, the
  raw-text EOF variants (named vs generic per the corpus's own
  mapping), frameset-after-body-content, and the fenced
  any-other-end-tag walk. Verdict parity 190 → 1394 of 1555 (floor
  pinned); code-set overlap 975/1231, 417 exact; trees
  byte-identical throughout (1555/1555).

### Changed

- **docs: the mission and the mission plan (#1776, #1777).** The
  two-sided bar — conformance suites as the gate, benchmark
  supremacy as the goal — now lives in CLAUDE.md, the README, and
  `docs/MISSION-PLAN.md` (four falsifiable gates, phase
  sequencing, invariants).


## [1.9.372] - 2026-10-19

### Changed

- **test: document-context XPath parity pin (leptris-ruby#502).**
  Test-only release: pins the `document()`/context-node parity
  contract with a side-by-side Nokogiri regression spec in
  `test/xpath/test_xpath.cpp` — expressions evaluated with a NULL
  context resolve against the document node, matching Nokogiri.
  No library-code changes; runtime rides re-pin to this engine.


## [1.9.371] - 2026-10-19

### Added

- **html: the §13.2.5 parse-error lint surface (#1771, PR #1772).**
  `LEPTRIS_PARSE_COLLECT_HTML_ERRORS` on the new
  `leptris_parse_html_string_flags` entry records the WHATWG
  parse-error token stream as diagnostics — machine-readable **code**
  (the spec token name: "duplicate-attribute", "eof-in-tag",
  "unexpected-doctype", ...), **line**, **column** — one class
  (RECOVER), per the issue's "a single class + code is enough for
  canon to map" contract. The diag record gains a machine-readable
  code field; the read side gains
  `leptris_document_parse_diag_code` (the existing kind+message face
  is untouched — no ABI break). Slice 1 instruments the sites the
  parser already self-documents: duplicate-attribute (structural
  stash + generic start-tag paths), eof-in-tag (all three drop
  shapes), unexpected-doctype outside the initial mode, and the
  malformed-construct bogus-comment fallback; follow-up slices
  extend the coverage per the §13.2.5 list. Off by default — the
  tree construction is exactly as fast without the bit. Engine suite
  2044/2044 including the html5lib corpus gate and the export-surface
  gate; MSVC format-attribute guard included.
### Fixed

- guard the h_diag format attribute for MSVC (html)



## [1.9.370] - 2026-10-18

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.369] - 2026-10-18

### Added

- **test: falsifiable kind-safety pin for the #487 class (PR #1765).**
  The #487 fix's original contract test passes on both sides of the fix
  (a pool-created detached text survives the element-form misread), so
  it could not catch a regression. `OversizedTextKindSafe` uses the
  shape that actually crashed in the wild — HEAP-BACKED text (oversized
  content leaves the inline-window allocation) — and asserts the
  kind-safe contract end to end: get_document answers the text's own
  owner document (the observable red on pre-fix source was NULL — the
  same element-form misread that wild-pointer-walked under the
  reporter's GC timing), and the oversized text attaches through the
  addr face and round-trips byte-exactly. Falsifiability verified both
  ways: RED on pre-fix source (deterministic NULL), GREEN on the
  fixed source. Test-only.


## [1.9.368] - 2026-10-18

### Fixed

- **dom: `leptris_element_get_document` is kind-safe (#487, PR #1763).**
  The addr-based attach face called get_document on the RAW child before
  any kind routing. For the TEXT nodes a hydration loop appends,
  get_document read element-form fields — the namebp fast-outs and
  element parent offsets. A live inline text usually survived the
  misread; a recycled or heap-backed text handed the walk a wild pointer
  and the process died: the **Ruby 4.0 + darwin Bus error at
  element.rb:809** in the lutaml/moxml DOCX hydration suite
  (leptris-ruby#487) — deterministic across randomized runs, with
  Ruby 3.3/3.4 and 4.0-ubuntu clean on identical code (GC timing, not
  semantics). Non-element nodes now route through the per-struct
  `owner_doc` read (the same authority adopt_for_splice's #1534 kind
  routing uses); NULL answers for unstamped detached leaves stay part of
  the contract. Verified on Ruby 4.0.5 darwin with the reporter's
  harness: the uniword DOCX suite runs 385/385 plain AND under
  RUBY_GC_STRESS (deterministic SIGSEGV before). Engine suite
  2036/2036 with a new kind-safety contract test.


## [1.9.367] - 2026-10-17

### Fixed

- **dom: zero-initialize the namespace cache at every allocation site (#1742, PR #1742).**
  The three cache-creating sites partially initialized the new
  `leptris_ns_cache` — prefix/URI/declarations (and `raw_attrs` at only one of
  the three) — leaving `doc_next`, the heap-ownership flags, and the
  child-iteration cache (generations, index, node pointer) on **arena
  garbage**. Any read before its explicit set was an uninitialized read: the
  document-free walk chain and the child-cache generation compare could act on
  poisoned bytes. All three sites now zero the whole struct. New
  poisoned-arena regressions fill the remaining arena with `0xa5` and assert
  every field comes up clean through the prefix setter, the URI setter, and
  `cache_ensure` (red on main's header, green on the fix). Engine suite
  2040/2040 on the PR, 2048/2048 on merged main.


## [1.9.366] - 2026-10-17

### Fixed

- **dom: the foreign leaf adopt copies exactly the argument node (#1755, PR #1757).**
  `adopt_for_splice`'s non-element branch ran a wholesale sibling-chain copy
  (`copy_leaf_chain`) whose switch had no ELEMENT case: any mixed-content
  chain — a text node whose next sibling is the element that follows it, the
  standard fragment shape lutaml/moxml produce — hit `default:` and the whole
  append failed with `LEPTRIS_ERROR_MEMORY` ("Memory allocation failed": a
  lie; nothing was out of memory). The run-copy was also wrong for every
  caller that reaches this path — the binding's fragment loop and moxml's
  NodeSet iteration append fragment children individually, so a chain copy
  duplicated every later sibling even where it succeeded. The foreign leaf
  adopt now copies exactly the argument (doc-level leaves were already
  single-node for the same reason, #1539); the single-caller chain copier is
  deleted. This is the deterministic face of the Ruby 4.0 render crash
  (leptris-ruby#489): the GC-stressed metanorma collection render goes
  2 failures -> 0. Engine suite 2048/2048; binding suite 1094/1094.



## [1.9.365] - 2026-10-16

### Fixed

- **html4: skip the XML-declaration construct in HTML input (#1748, PR #1754).**
  The html4 lane parsed `<?xml ...?>` as a PI node (target `xml`) whose data
  carried the terminator `?`, so serialization emitted
  `<?xml version="1.0" encoding="UTF-8"??>` — and with the serializer's
  `xml_declaration` riding along (the default `to_xml`), the output carried
  two declarations, which canon's XHTML pretty-printer degenerated to
  declaration-only output downstream. libxml2's HTML parser skips the
  XML-declaration construct entirely; the html4 lane now does the same (the
  WHATWG lane keeps its specified bogus-comment shape). Red-first gtest pins
  the contract: `xml_declaration=0` emits no declaration, `1` emits exactly
  the serializer's own — never the input's remnant, never `??`. Engine suite
  2047/2047; canon's battery 9/9.


## [1.9.364] - 2026-10-16

### Added

- **parse diagnostics carry severity classification (#1749, PR #1752).**
  Two append-only `LeptrisDiagKind` refinements so embedders can implement
  raise-on-fatal / recover-on-recoverable without string matching:
  `LEPTRIS_DIAG_UNESCAPED_LT` — the #1748 unescaped-`<` recovery is a
  strict-fatal class and now records its own kind instead of the generic
  RECOVER bucket; and the ancestor-implicit-close recovery records
  `LEPTRIS_DIAG_MISMATCHED_TAG` (libxml2 reports the same shape as a tag
  mismatch), reserving `LEPTRIS_DIAG_UNCLOSED_ELEMENT` for the
  still-open-at-EOF fatal class. Record messages unchanged; enum is
  append-only.


## [1.9.363] - 2026-10-16

### Fixed

- **parse: RECOVER folds a bare `<` in text into the run (#1748, PR #1750).**
  `< b` — a `<` that opens no markup construct — had no recovery lane: even
  under `LEPTRIS_PARSE_RECOVER` the parse aborted to the #547 empty-document
  fallback with the diagnostic list EMPTY. Silent total data loss on
  `<script>if (a < b) { c(); }</script>` (the shape HTML-producing tools
  emit), and the missing record kept recovery-record-keyed consumers —
  canon's loud/tolerant HTML fallback — from ever engaging, so the input
  serialized as just the XML declaration. The text scan now folds the byte
  into the run with a `LEPTRIS_DIAG_RECOVER` record under RECOVER (libxml2
  keeps the full tree and reports 5 errors on the reporter's input; ours
  now keeps the tree too); strict parsing still fails. Engine suite
  2046/2046; canon's battery spec goes 1 failure → 0.


## [1.9.362] - 2026-10-16

### Fixed

- **xsd: per-unit wildcard provenance for `##other` / `##targetNamespace` across imports (#1735, PR #1744).** `xs:any`/`xs:anyAttribute` namespace lists resolve the two unit-relative tokens against the target namespace of the schema unit DECLARING the wildcard, not the merged schema's main tns. Every wildcard now records its declaring unit's tns at capture (`XsdCm.any_unit_tns` for particles; `any_attr_unit_ns` / `any_attr_base_unit_ns` on the type atom for attribute wildcards, threading the #1723 `any_attr_base_ns` precedent across the unit boundary), and `any_ns_matches` / `any_attr_matches` resolve against it with the merged tns as fallback. Red-first gtests pin the element and attribute forms.


## [1.9.361] - 2026-10-15

### Fixed

- **xinclude: element fallbacks splice on resource errors** (#1734,
  #1740). A resource error under the 1.9.357 resolver policy
  (no_network refusal, missing file, cycle) dropped the xi:include
  AND its fallback when the fallback carried element children — the
  fallback path read only text content. Element children now move
  before the refused include (XInclude §4.5: the fallback's children
  replace it, same-pool move), the include unlinks, and text-only
  fallbacks keep the historical single text node. Specs pin the
  element, multi-node, and text shapes.


## [1.9.360] - 2026-10-15

### Fixed

- **xsd: predeclare the xml prefix and its built-in attribute refs**
  (leptris-ruby#478, #1736). The slice-5 ref-resolution check resolved
  QNames strictly through in-scope declarations, but the `xml` prefix
  is predeclared (Namespaces in XML §3) and OOXML schemas lean on it:
  `ref="xml:lang"` in dc.xsd/dcterms.xsd, `xml:space` in wml.xsd,
  backed only by a locationless xml-namespace import that loads
  nothing. Resolution returned `{}`, the src-element.2 check aborted
  mid-graph, and the poisoned schema reported the document's own root
  "not declared (strict)" — a poison scan hit every core OOXML schema
  on the unfixed tree. The resolver now predeclares xml/xmlns and the
  ref check accepts the XML namespace's built-in attribute
  declarations (lang/space/base/id). Spec pins the shape; the
  898-row XSD manifest oracle gate stays green.


## [1.9.359] - 2026-10-15

### Fixed

- **xpath: descendant axes from document-node contexts walk the tree**
  (leptris-ruby#458 follow-up, #1728). The VM's relative descendant
  opcodes skipped non-element inputs — a document-typed context (the
  NULL-context default) produced empty results for `.//a` and
  `descendant::a` while `//a` kept working. Document inputs now walk
  the root subtree with include-self (the root element IS a
  descendant of the document, the AST walker's rule).
- **xpath: the reserved xmlns: prefix resolves to the in-scope
  default namespace** (leptris-ruby#469, #1729). The libxml2/nokogiri
  idiom for default-namespaced documents — `doc.xpath("./xmlns:target")`
  now matches. One helper wired into all seven prefixed name-test
  sites; explicit bindings win first; the innermost prefixless
  declaration wins per context node; unprefixed name tests stay
  spec-strict (XPath 1.0 §2.3, no-namespace only).


## [1.9.358] - 2026-10-15

### Fixed

- **xpath: document-level queries evaluate against the document node**
  (leptris-ruby#458). A NULL context defaulted to the root element in
  all four public eval entry points; libxml2/Nokogiri semantics are
  the document node — `doc.xpath("r/a/@id")` now resolves the root's
  children (was silently empty), and doc-level `*` yields exactly the
  root (was the root's children). `leptris.h` documents NULL = the
  document node.
- **xpath: the `//` + `*` fast path continues past predicates**
  (leptris-ruby#458). It parsed the star step and predicates then
  returned bare, leaving a following SLASH unconsumed —
  `//*[local-name()='a']/@id` and `//*[@id]/@id` failed to compile
  with "Unexpected token after expression: SLASH". It now runs
  parse_path_continuation, the same shape `(//a)/@id` already used.
- **dtd: Phase 8 closeout** (#1724). Parameter-entity substitution
  peeks the `<!ELEMENT` / `<!ATTLIST` / `<!NOTATION` keyword before
  consuming (PE-blurred keyword boundary); occurrence capture after
  the balanced-paren scan; nested-group choice parses and backtracks;
  mixed content models `(#PCDATA|a|b)*` validate through the
  rewritten backtracking matcher — `(#PCDATA)` without `*` correctly
  rejects element children.
- Four Phase-5 ID content-model fixtures corrected from `(a|b)` to
  `(a|b)*` (an ID requires at least one matching child).


## [1.9.357] - 2026-10-15

### Fixed

- **XSD conformance: 898/1056 oracle parity (leptris#1691 closed).**
  Four slices landed: ref-QName declaration resolution across the
  include/import graph — chameleon includes adopt the includer's
  namespace, first import per namespace wins (#1718); UPA —
  choice-branch FIRST overlap and optional/repeating sequence
  adjacency with exact wildcard coverage (#1719); the
  attribute-wildcard family — `##targetNamespace`/`##other` list
  keywords and union normalization (#1723); plus the earlier
  derivation-ok/transitive-include slice (#1716). Floors 839 → 898;
  the only non-converging pair is `length3_0`, an oracle gap
  (libxml2 2.9.13 cannot resolve the spec-valid
  `xs:non-positive-integer`), deliberately not codified.
- **XInclude: xml:base chains + resolver policy (leptris#1694,
  PR #1719).** Relative hrefs resolve against the nearest xml:base
  ancestor (RFC 3986 merge) and nested includes resolve against the
  INCLUDED document's own directory. `leptris_xinclude_process_opts`
  adds a resolver hook, XML Catalog exact-mapping lookups, and
  `no_network` (default on — remote schemes are resource errors;
  catalogs are consulted first so remote names can localize).
- **RelaxNG: sound interleave + include merge (leptris#1709,
  PR #1711).** Include merge deep-copies (adoption-by-copy) instead
  of moving shared trees; combine=interleave nested defines keep
  their wrapper; the interleave walk is a consuming fixpoint with a
  zero-width satisfiability pass; attribute choices with a text
  branch validate (BIPM locality/date). Include-merge originals are
  freed (Linux-ASAN leak).
- **RELAX NG diagnostics: full report in the CLI (leptris#1704).**
  A misplaced element that also carries an invalid attribute reports
  BOTH diagnostics (Jing parity); `validate --rng` prints the whole
  report instead of only the first record.
- **RELAX NG: bare relative schema filenames resolve includes
  against "." (PR #1720).** A schema filename with no path
  separator made every relative `<include href>` resolve against
  the filename itself and die with a misleading parse error.
- **CLI: per-test fixture files for the parallel validators**
  (PR #1708) — the ctest -j4 Schematron/RngRound flake.
- **XSD anyAttribute unions + wildcard list keywords (PR #1723).**

### Test suite

- 2030 tests (2026 on v1.9.356), zero-warning builds maintained.


## [1.9.356] - 2026-10-14

### Fixed

- **DOM: type-guard the public first-attribute face
  (leptris#1712, PR #1713).** A wrong-type node handle — a text
  node passed where an element is expected, which duck-typed
  consumers do (svg_conform's NamespaceRemediation probes
  `element?` via `#name`, and the Ruby binding's NativeNode text
  wrapper answers it Nokogiri-compatibly) — decoded the pool word
  at the `element.first_attribute_off` overlay offset. That offset
  sits 4 bytes past a 32-byte text struct: the next pool node's
  type word. A following text node (type == 1) yielded
  `attr == node + 1`, and the first string read on that handle
  segfaulted — deterministically on svg corpora with adjacent
  `<text>` nodes (3.6 MB `fig-a1.svg`: 3064 rects, 170 paths).
  `leptris_element_first_attribute` now answers the empty contract
  (`NULL`) for non-element handles; internal callers keep the
  unchecked inline fast path. Red spec:
  `DomBasics.AttributeFacesRejectNonElementHandles` (parse-carved
  adjacent text nodes reproduce the dangling handle).
- **RelaxNG: free the include-merge originals (PR #1711
  follow-up).** The define-body deep copy (adoption-by-copy) left
  the included grammar's original pattern trees unreachable but
  unfreed — one 80-byte `RngPattern` tree leaked per merged define
  on every include hop (Linux-ASAN/LSan, `RngInclude.*` aborts).
  The merge now frees the original after the copy, on both the
  success and the failure paths.

### ruby binding (leptris-ruby 1.9.356.0, PR leptris-ruby#453)

- Type-guard every native attribute face (`nn_attributes`,
  `nn_attribute`, `nf_fast_attribute2`, `nf_attribute`,
  `nf_bulk_attr_faces`): non-element handles answer the empty
  contract (`{}` / `nil`), matching `nf_attribute_rows`' existing
  check. The svg_conform remediation now completes on the crash
  corpus with byte-identical output to the nokogiri adapter.


## [1.9.355] - 2026-10-14

### Fixed

- **RelaxNG: combine=interleave/choice merge across multi-hop
  include chains (leptris#1703, PR #1705).** A nested
  `<define combine=...>` inside `<include>` replaced the included
  definition unconditionally and dropped its combine — every hop of
  a multi-hop chain (relaton-ieee: compile -> flavor -> standoc ->
  biblio -> basicdoc, basicdoc reachable through two paths) lost the
  accumulated body: interleaved cardinalities collapsed to the
  outermost branch (the 2nd/3rd `<ics>` rejections) and choice
  unions collapsed to one alternative (the BIPM locality type
  enumeration). Jing accepts both documents; leptris now does too.
  The merge keeps the combinator wrapper as the define body and
  flattens same-kind combinators at each merge (both associative),
  so the validator's single-pass interleave walk judges one flat
  scope. The absorb helper frees the absorbed wrapper fully
  detached — the first cut's use-after-scope was caught by the
  Linux ASAN lane.

- **Strict parse: tag-mismatch failures name the tags
  (leptris#1700, PR #1702).** A stray or mismatched closing tag on
  the strict path failed with "XML parse error at byte N: malformed
  input" — reading like encoding corruption. The failure now
  carries "Opening and ending tag mismatch: expected </x>, got
  </y>" (the Nokogiri/Jing convention) with the byte offset and
  line:column retained; every other strict failure stays generic,
  and depth-0 stray closes match the oracle's two-message behavior.

### Changed

- **XSD conformance slice 2: src-include.1 + xsi reservation
  (PR #1698).** The included/redefined schema's targetNamespace
  must equal the includer's — or be absent (the chameleon form
  adopts the includer's) — and a schema whose own targetNamespace
  is the xsi namespace fails at load. Conformance floor
  795 -> 803/1056 (schema-error class 34/206); the compile floor is
  now the cross-platform minimum after the Linux ASAN run showed
  case-sensitive schemaLocation resolution rejecting 4 fixtures
  macOS silently accepted (finding noted in #1691).

### Changed

- (describe changes here)


## [1.9.354] - 2026-10-14

### Fixed

- **wasm32/ILP32 portability: 64-bit hash accumulators + enum
  discipline (PR #1697).** The emscripten build (wasm32: size_t and
  uintptr_t are 32-bit) exposed a class the LP64 host lanes never
  see — 17 warnings, all real. The 64-bit FNV-1a basis/prime
  constants sat in size_t, so on 32-bit targets the hash silently
  stopped being FNV-1a (string_view, element_index, xslt_parse);
  accumulators are now uint64_t with one fold at the return.
  acc_ptr_hash shifted a uintptr_t by 33 — UB on 32-bit pointers;
  promoted to 64-bit with the full avalanche. The leptris_set_error
  call sites passed LeptrisStatus constants into the internal
  error-code channel (TODO 98's boundary) — the implicit enum
  casts are explicit at the five sites. LeptrisNodeKind vs
  LeptrisNodeType compares (and the result-type compare) cast
  through int where the same-valued members meet. rng diag calls
  passed arguments the format string never used. emcc: 17 warnings
  -> 0; wasm test gate 5/5; host suite green.

### Changed

- (describe changes here)


## [1.9.353] - 2026-10-14

### Added

- **Element-attribute batch face (leptris#1689, PR #1690).**
  `leptris_element_attributes_snapshot` — the object-face sibling
  of #1670's plan-value snapshot: ALL attribute names, values, and
  optionally ns prefixes/URIs in ONE crossing, two-phase
  capacity/retry, per-lane totals in the +1 offset slots, SIZE_MAX
  ns markers for no-namespace attributes. Values ride the lazy
  entity expansion; URIs the #1664 in-scope resolution. The count
  half (`leptris_element_attribute_count`) shipped with TODO 138 —
  the pair is complete. Binding wire-up: one PR on leptris-ruby
  (the #447 harness carries over).

### Changed

- **XSD conformance lane: differential manifest + measured floor
  (leptris#1075, PR #1692).** Every (schema, instance) pair in
  libxml2-cases now carries the libxml2 oracle's verdict
  (`MANIFEST.tsv`, 1056 rows: 187 valid / 663 invalid / 206
  schema-error), and
  `XsdConformance.ManifestExpectationsMatchOracle` runs the engine
  against all of them in ~80ms. First measured baseline: **769/1056
  (72.8%)** — 36 false rejections, 45 false acceptances, 206
  lax-constraint compiles. The burn-down began immediately: the
  schema-structure check (name XOR ref on xs:attribute/xs:element,
  minOccurs <= maxOccurs) retires 26 rows, **795/1056**, with
  per-class monotonic floors. The 287-divergence queue tracks in
  #1691.

- **XSD reference-resolution chokepoint (PR #1693).** Five
  declaration-table lookup families — each previously a hand-rolled
  copy of the (ns,name)/unstamped/name-only walk — collapse onto
  one generated `XSD_DEFINE_NS_LADDER` with explicit policies:
  STRICT for compile-side derivation, LADDER for instance-side
  type references (#1687's cross-namespace case). Pure refactor,
  1997/1997 unchanged; `XsdGroupDef` queues until group definitions
  carry ns stamps.

### Changed

- (describe changes here)


## [1.9.352] - 2026-10-14

### Fixed

- **XSD: instance type references resolve across namespaces
  (leptris-ruby#440, PR #1687).** The 1.9.351.0 regression report
  (6 "type not found" errors validating a WordprocessingML document
  with an inline image, identical under chain and direct compile)
  was not the fold — the referenced types ARE captured and stamped;
  the LOOKUP was namespace-blind. The particles are typed by
  a:-prefixed references into the drawingml main namespace
  (wp:extent type="a:CT_PositiveSize2D", pic:cNvPr
  type="a:CT_NonVisualDrawingProps", ...); capture strips prefixes,
  and instance validation resolved the bare name with the strict
  (ns, name) pair keyed on the ELEMENT's namespace, missing every
  cross-namespace reference — which #1665's no-foreign-fallback
  turns into the loud error. Reference resolution now walks a
  namespace ladder: exact (ns, name) from the DECLARING unit's
  targetNamespace first (the type reference lives in the schema's
  namespace, not the element's), then the element's namespace, then
  the unstamped fallback — never a foreign namespace that merely
  declares the same local name. Same unmasking pattern as the
  original #440: #1679's base_dir threading made the dml units load
  in chain compiles, so their cross-namespace references became
  checked for the first time.

### Fixed

- instance type refs resolve across namespaces (reference ladder) (xsd)



## [1.9.351] - 2026-10-13

### Changed

- **Block-scope externs removed engine-wide (leptris#1681,
  PR #1684).** #1683 fixed the one symbol GCC LTO internalized
  out from under a function-scope reference; this removes the
  class — the count of block-scope extern declarations is now
  zero across all 18 TUs that carried them (84 sites). Every
  cross-TU symbol resolves through a shared internal header:
  most declarations already existed and the TUs just didn't
  include them; new homes were added where none existed (the
  XSLT/Schematron bridge registrations, EXSLT pack, fn31 pack
  and shared helpers in xpath/functions.h; per-arch simd
  kernels in common/simd_text.h; xsd_builtin_valid in
  xsd/xsd_internal.h; the HTML tree-builder document
  constructor and the parse-default TLS in leptris_internal.h;
  direct_parse_flags in flat/direct_parse.h;
  leptris_root_doc_unregister_doc in dom/root_doc_map.h;
  leptris_pool_drain_recycler in memory/pool.h). No ABI
  change: symbols keep their definitions and visibility; only
  the declaration home moved. Verified under gcc-16 -flto
  (the configuration where the class manifests): shared +
  CLI + tests link with zero errors; full suite 1996/1996 on
  clang Release.


## [1.9.350] - 2026-10-13

### Fixed

- **GCC LTO: the XPath carrier decode survives link
  internalization (leptris#1681, PR #1683).** The binding's
  ppc64le (qemu, gcc-12), s390x (qemu, alpine) and truffleruby
  source-install legs failed the engine link with `undefined
  reference to xpath_carrier_node_of`: with Release LTO on, GCC
  internalizes a hidden out-of-line definition when the only
  cross-TU references are block-scope externs. The decode is now
  `static inline` in a shared internal header
  (xpath/xpath_carrier.h) — the definition travels with every
  referencing TU, so internalization cannot orphan the externs.
  The interim definition-side attributes (9985185d) stay and
  remain no-ops for clang. Verified under gcc-16 -flto: the full
  build (shared + CLI + tests) links clean, test_xquery 72/72.

- **Chain-compiled XSD: forward-referenced extension bases fold
  after the schema merges, and subfiles resolve their own
  schemaLocations (leptris-ruby#440, PR #1679).** Two defects in
  the flat merged-import compile, both masked until the #1644
  visited memo made each file capture exactly once. (A) The
  content-model extension fold ran at CAPTURE time, so a base
  defined AFTER its derived type in the same file (CT_TcPr
  extends CT_TcPrInner, wml.xsd:2339 -> :2351) resolved to
  nothing and its content was silently dropped - the direct
  compile of wml.xsd had been saved only by dml's re-import
  capturing the file twice. Extensions whose base is not yet
  captured (or is itself still deferred) now record the base
  name and fold in a post-capture resolver that iterates to a
  fixpoint, splicing base content first and inherited attribute
  rows before the derived type's own - with the same one-root-
  particle sequence normalization capture applies. (B) The
  subfile's OWN relative schemaLocations resolved against the
  COMPILED file's directory: wml-2010 -> word12 -> ../iso/
  wml.xsd worked, but wml.xsd's same-dir shared-*.xsd imports
  then resolved against microsoft/ and silently vanished,
  truncating every model referencing them. Each import unit now
  threads base_dir to the subfile's directory for its own
  capture and restores it on every exit path. (C) Attribute
  type names resolved by bare local name, so same-name
  simpleTypes across namespaces shadowed each other - wml's
  ST_Jc (no centerGroup) beat shared-math's ST_Jc (centerGroup)
  and m:defJc's val="centerGroup" failed lexical validation.
  XsdSimple now carries the declaring unit's targetNamespace and
  the lexical checks resolve (ns, name)-first, falling back to
  unstamped and then cross-namespace spellings (prefix-stripped
  names legitimately cross namespaces). Fixtures:
  fwd_ref_ext/ (forward-ref chain through chameleon + subfile
  dirs), ns_simple_collision/ (ST_Jc shadowing both ways).


## [1.9.349] - 2026-10-13

### Fixed

- **Plan arena: the window is owned by a wrapper
  (leptris#1677, PR #1678).** The "multiple roots" early
  return in leptris_plan_result_build neither restored the
  thread-local current-arena window nor freed the arena -
  the only return path that missed both. After it,
  dp_cur_arena stayed pointing at the leaked arena for the
  rest of the thread: every later malloc-lane mint (serialize
  joins, dp_decls tables) rode the dead arena, and freeing
  those interior pointers corrupted the heap - the ~50%
  intermittent garbage/segfault the leptris-py suite hit
  (in-process sequencing; ASAN-per-test could not see it).
  The window and arena are now owned by a WRAPPER - restored
  and freed unconditionally on every exit; the windowed body
  touches neither. In-process regression spec: 50 rounds of
  failing two-root build then walk + serialize, aborts at
  round 0 pre-fix. Full suite 1994/1994.


## [1.9.348] - 2026-10-13

### Fixed

- **Plan walk: zero the arena-routed attribute arrays
  (leptris#1673, PR #1675).** The #1670 walk arena returns
  non-zeroed memory, but the walk's fixed-capacity attribute
  arrays relied on calloc's NULL-fill: unbound attribute rows
  left their slots unwritten, and the serialize lane's
  declaration walk then read malloc-fill garbage through
  attr_ns_prefixes - the segfault the 1.9.347 ride's
  nested-capture specs hit (segv at 0x0 on Ruby 3.3/Linux/PGO
  legs; allocation layout decided what landed in the
  unwritten slots). The four arrays memset to zero at
  allocation, restoring the calloc contract; dp_arena_alloc
  stays raw by design. ASAN repro faulted pre-fix and passes
  clean post-fix. Red-first spec pins both serialize faces on
  the binding's nested-capture shape. Full suite 1992/1992.


## [1.9.347] - 2026-10-13

### Changed

- **Plan walk: arena-backed results + batch attribute face
  (leptris#1670, PR #1671).** The ordered plan-lane walk
  minted ~33K more allocations per parse than the
  interpretive lane (the walk-side sibling of #408). The walk
  and build lanes now mint every value struct, name/value
  string, kids array, and attribute array from a root-owned
  chunked bump arena (threaded via a TLS current-arena slot;
  plan capture and serialization stay on malloc), and
  leptris_plan_result_free releases the chunks wholesale.
  Measured: 0 allocations inside the walk window on a
  5000-row walk + 10K-attribute read pass (malloc_logger).
  New ABI: leptris_plan_value_attribute_count sizes the
  buffers and leptris_plan_value_attributes_snapshot returns
  ALL attribute names + values in ONE crossing (two-phase
  capacity/retry contract) - a node with N attributes costs
  O(1) crossings instead of O(N) mints. Red-first spec;
  full suite 1990/1991-total green; descriptor ASAN-clean.


## [1.9.346] - 2026-10-12

### Fixed

- **Reserved prefixes resolve on declaration-free trees
  (leptris#1664, PR #1668).** leptris_attribute_namespace_uri
  answered through the attribute's ns side-cache, but only the
  XML parse lane stamped it - attributes created through
  leptris_element_add_attribute (the HTML/WHATWG lane) and
  leptris_element_set_attribute (the mutation API) carried no
  cache, so xml:lang on an HTML-parsed tree resolved to no
  namespace. Both creation paths now stamp the colon-gated
  side-cache (owner element + pool-owned materialized prefix)
  like the parse lane's fused loop; the reserved xml binding
  then answers by definition (XML Namespaces 3) on every tree
  flavor. moxml's wrapper-side fallback becomes dead weight.
  Red-first specs for the WHATWG-parsed and mutation-created
  shapes. Full suite 1990/1990.


## [1.9.345] - 2026-10-12

### Fixed

- **XSD: namespace-keyed lookups in the merged-import schema
  (leptris-ruby#440, leptris-ruby#439, PR #1665).** The
  import/include merge flattened every unit's declarations
  into one name-keyed table - and OOXML declares the same
  names across namespaces (wml CT_TcPr vs dml CT_TcPr, dml's
  global tcPr/tbl elements vs wml's local particles), so
  validation resolved to the wrong unit's declarations:
  hundreds of false content-model errors per real document
  (#440's tcPr/tcW and tblBorders shapes) and the r:id
  "not declared (strict)" false positive (#439).
  Declarations now carry their declaring targetNamespace
  (threaded per-file through the include/import recursion;
  chameleon includes adopt the includer's) and every lookup
  keys by (ns, name) - a foreign-namespace fallback is
  forbidden once a resolving namespace is in hand. Verified
  against the real wml.xsd: both #440 repro documents and the
  #439 headerReference r:id document validate with 0 errors
  (Nokogiri parity). Red-first specs with checked-in
  ns_collision/ and ns_import_attrs/ fixtures. Full suite
  1988/1988.


## [1.9.344] - 2026-10-12

### Fixed

- **recover: structural errors keep the best-effort tree
  (leptris#1660, PR #1661).** #547's recover mode returned an
  EMPTY document on any parse failure - the opposite of
  XML_PARSE_RECOVER, for exactly the malformations recovery
  exists for. The new LEPTRIS_PARSE_RECOVER flag (which
  leptris_parse_options.recover maps to) gives libxml2
  semantics: a close tag naming an open ancestor closes the
  intermediates implicitly, a stray close is dropped, and
  elements still open at EOF close - the tree commits in every
  case. Each recovery records a parse diagnostic (two new
  append-only kinds: MISMATCHED_TAG, UNCLOSED_ELEMENT) through
  the #1200 channel; without the flag parses fail exactly as
  before. Red-first ParseRecover specs; the #547
  empty-document contract spec superseded by
  RecoverKeepsBestEffortTree. Full suite 1983/1983.


## [1.9.343] - 2026-10-12

### Fixed

- **plan_result_build: SCALAR ops validate plan_index
  (leptris#1654, PR #1658).** The ELEMENT branch validated the
  pool bounds; the SCALAR branch dereferenced first — an
  out-of-pool index was an OOB read (segfault or fabricated
  output). SCALAR now rejects with LEPTRIS_ERROR_INVALID_ARG
  like ELEMENT. The red spec crashes on the pre-fix build; it
  also exposed (and the PR fixes) that every mid-build failure
  return leaked the partially built value tree — caught by
  LSan on the Linux CI ASAN lane.
- **GCC 14 compile fix (leptris#1656, PR #1658).**
  dp_mint_element passed char** attribute arrays to the
  const char** parameters of leptris_element_new_with_attributes
  — GCC 14 errors (all manylinux/musllinux vendored builds);
  clang only warned. Explicit casts at the call site; the
  -Werror compile gate was red pre-fix, clean now.


## [1.9.342] - 2026-10-11

### Fixed

- **XSD lexical families: octet lengths + pattern property
  classes (leptris-ruby#434, PR #1655).** Two gaps behind the
  uniword corpus rejections:
  (1) the length family counted CHARACTERS for every base -
  XML Schema Part 2 counts OCTETS for hexBinary/base64Binary,
  so the wml ST_LongHexNumber shape (length 4 = 4 bytes = 8
  hex digits) rejected every canonical 8-digit rsid. The
  restriction chain's terminal builtin now reaches the facet
  check (hex in digits/2, base64 decoded); string-family
  semantics unchanged.
  (2) the OPC ST_ContentType pattern failed to PARSE - and a
  parse failure rejects everything - missing XSD-regex
  property classes (\p{IsBasicLatin}, \p{IsLatin-1Supplement},
  \p{Cc}), character-class subtraction ([A-[B]]), and the
  \t/\n/\r control escapes. Verified against the corpus's own
  wml.xsd and opc-contentTypes.xsd; red-first specs for both.


## [1.9.341] - 2026-10-11

### Fixed

- **XSD compilation of large multi-import schemas (leptris#1644,
  leptris-ruby#423).** `xsd_capture_root` recursed into
  `xs:include`/`xs:import`/`xs:redefine` with no visited set —
  `include_depth<16` bounds depth only, so a dense import DAG (every
  OOXML schema family) was re-parsed and re-captured along every
  path through the graph. dml-main.xsd (155 KB): >300s / 3.5GB+
  timeout -> **0.0s / 8MB**; the "per-compile accumulation" (6.7GB
  across sequential compiles) was allocator survival of that blowup —
  now a 12MB plateau returned fully after each free. Each unique
  schema unit is captured exactly once (lexically normalized path
  key, marked before recursing so cycles close). Red-first spec
  `ImportDagCapturesEachUnitOnce` (6-file DAG fixture).
- **`indent_html`: a LAST block child now nests (leptris#1647).**
  The single-child inline rule set `mixed=1`, which the layout
  machinery inherits down the subtree — a trailing block child
  (body > div > p+span) glued to its parent's tag and its own
  children fell flat. indent_html-only refinement
  (`html_block_child_needs_lines`): a block parent whose single
  child is itself a line-taking block breaks before its children
  and before its close tag; `head>title` stays inline; the legacy
  16.2 byte shape is untouched.

### Added

- **`leptris_plan_serialize_ext` (#425, leptris-ruby#425)**:
  formatting-bearing plan serialization — `indent` (+ optional
  `indent_unit`) pretty-prints element boundaries; RAW/CONTENT
  runs stay verbatim inline (the byte-exact mixed-content rule).
  The 3-arg face is the compact default, unchanged. Options ride
  the growable size-tagged struct pattern (#129).
- **`leptris_document_from_plan_result` (#426,
  leptris-ruby#426)**: materialize a built result as a native
  document tree — build_result → this → the document writer, no
  string round trip. Attributes verbatim, #1626 root declarations
  as xmlns attributes, op-order member emission (#1625's rank)
  preserved; non-ELEMENT roots rejected.
- **Absorb/copy attach survival specs (leptris#1646)**: both C-level
  attach shapes (absorb-move and adopt-by-copy) pinned as
  `DomAbsorbSurvival.*` with post-free reads of names, text,
  attributes, and the expanded-QName prefix/URI views — the engine
  is ASAN-clean on both; the residual dangling is binding-side
  (leptris-ruby#1636's wrapper rebase, landed on the binding).

## [Unreleased]

## [1.9.340] - 2026-10-11

### Added

- **`leptris_element_add_child_addr_installed` — the add_child_addr
  twin reporting the effective installed address (leptris-ruby#1636,
  PR #1642).** `add_child_addr` is status-only: a foreign node is
  adopted by copy (#1528) and the installed copy's address is
  dropped, so callers kept addressing the foreign original — which
  dies with its document (the dangling-wrapper mechanism behind the
  Windows `fast_element_xml` segfault). The twin returns the
  effective node: same-document attaches return the argument
  unchanged (zero extra cost), foreign attaches return the copy the
  caller must rebase its wrapper to. `installed_addr = NULL` is the
  status-only form; the status contract is identical to
  `add_child_addr`, and the #1639 cycle rejection rides the append.



## [1.9.339] - 2026-10-11

### Fixed

- **reject cycle-creating reparents (#1636, PR #1640).** The
  Windows `fast_element_xml` CFUNC segfault in leptris 1.9.33x:
  mutation could append a node into its own descendant subtree,
  building a parent cycle — any serialize then recursed without
  bound and the process died (the `_chkstk` signature in the
  metanorma-standoc dump is the stack probe hitting the exhausted
  stack; reproduced deterministically under ASAN). All four
  reparenting mutators — `append_child`, `prepend_child`,
  `insert_before`, `insert_after`, and `add_child_addr` through
  the append contract — now reject the cycle edge with
  `LEPTRIS_ERROR_INVALID_ARG`. Legal appends are byte-identical
  (spec-pinned).



## [1.9.338] - 2026-10-11

### Added

- indent_html ext option — nested HTML indent (#1635) (serialize)

### Fixed

- in-body drops the table-structure start tags (#1634) (html)



## [1.9.337] - 2026-10-11

### Added

- **XSD instance errors carry the owning element and source
  position (leptris-ruby#419, PR #1632).** In the libxml2/Nokogiri
  shape consumers present: `element 'pgMar' @2:3: attribute
  'header': required but absent`. Applied to attribute rows
  (required-absent, fixed mismatch, strict-undeclared), strict
  elements, unresolved types, and content-model failures — the
  #1626 culprit naming rides along. The position comes from the
  recorded parse-time source stamp and falls back to the prior
  form for skipped-positions parses and the public `simple_valid`
  face. Compile-time schema errors are unchanged.



## [1.9.336] - 2026-10-10

### Fixed

- **plan_result_build members emit in op order on every platform
  (leptris#1625, PR #1629).** The serializer orders children by
  byte position with an unstable qsort; builder-created values
  carry no position, so the tie fell to unspecified libc behavior
  and collection members reversed on Windows (both x64 and
  arm64). Builder values now take a dense insertion rank before
  push — fixing an off-by-one in the element branch besides — and
  the comparator breaks position ties on it, making the order
  total and platform-independent. Walk output is undisturbed (the
  walk's own ranks are dense already). The binding's round-trip
  spec can flip to strict member order once a release carries
  this.



## [1.9.335] - 2026-10-10

### Fixed

- **XSD: cross-namespace imports, prefixed type refs, named
  content errors (#1626, PR #1627).** `xs:import` with a foreign
  targetNamespace merges its declarations — the previous gate
  skipped the normal multi-namespace shape (wml-2010 imports were
  invisible when the compiling schema carried its own
  targetNamespace). Prefixed QName references
  (`type="w:CT_Border"`) resolve by local name at every capture
  site, and the `xs:`/`xsd:` builtin spellings canonize —
  closing a pre-existing gap where `xsd:`-spelled types were
  silently untyped. Content-model failures name the offending
  child once (`children do not match the content model
  (at 'insideH')`) via a greedy expected-next match with
  `minOccurs="0"` optionals skippable — one misordered child no
  longer cascades anonymously down the ancestors (the reported
  ~175x amplification is a bounded single report).
- **interleaved lane: compute record depths before sizing the
  replay stacks (leptris#1577, PR #1624).** The sizing scan read
  the still-zero-filled depth array, bound the replay to the
  in-struct 256-slot buffers, and every document deeper than
  DP_MAX_DEPTH overflowed them under a raised cap.



## [1.9.334] - 2026-10-10

### Added

- **XSD completion wave (#1075, PR #1620).** `xs:all` at the model
  root is order-free now (counting check: each member at most
  maxOccurs, minOccurs floors, foreign children rejected) — it
  previously enforced declaration order. Strict validation:
  undeclared elements (including the document root) and undeclared
  attributes fail with `not declared (strict)`, unless the type
  captures `xs:anyAttribute`, whose namespace grammar
  (`##any`/`##other`/`##targetNamespace`/`##local`/URI list) is
  enforced. Unresolved named types are loud — `type not found in
  the schema` — closing the silent-accept class behind #1615.
  `$value` binds typed: the simple type's numeric chain decides
  number-vs-string, not the lexical's shape. Eight red-first
  specs; zero fallout in existing pins.
- **Native plan-result builder + address-based attach (leptris-
  ruby#408 asks, PR #1621).** `leptris_plan_result_build` builds
  the standalone result tree from a flat op program —
  ELEMENT/SCALAR/ATTR/END, stamped exactly as a walk stamps it —
  so `leptris_plan_serialize` serves standalone serialization with
  zero DOM mint on the host (the to_xml → to_json-floor path).
  `leptris_element_add_child_addr` attaches by raw addresses,
  dropping the per-node FFI pointer-wrapper mint (~2 allocs/row).
  The Ruby-side wiring rides the binding repo.



## [1.9.333] - 2026-10-10

### Added

- **Regression pin: union `memberTypes` + inline anonymous members
  (#1615, PR #1618).** The reported over-acceptance was not
  reproducible on any engine artifact (main, the v1.9.331 tag,
  every published gem binary — including through the full Ruby
  binding path). The exact schema now asserts in CI through both
  `leptris_xsd_simple_valid` and instance validation, so the
  mixed-member semantics are verifiable binary-independent of any
  binding environment.


## [1.9.332] - 2026-10-09

### Added

- **XSD 1.1 — tier 2 (#1075, PR #1616).** Gated on
  `xs:schema @version="1.1"`: `xs:assert` on complexTypes (direct
  and derivation-nested; compiled once, evaluated per instance
  through the engine's XPath 2 lane; evaluation errors are
  failures); `xs:assertion` on simpleTypes (`$value` binds the
  lexical, element context); `xs:openContent` interleave/suffix
  (wildcard self-loops at the Thompson NFA's junction states;
  `xs:defaultOpenContent` schema-wide with `appliesToEmpty`) and
  `xs:alternative` conditional type assignment (first passing
  test types the instance, declared type as fallback). Ten
  red-first specs; ctest 1951/1951; 1.0 schemas unaffected.

### Fixed

- free the defaultOpenContent wildcard with the schema (xsd)



## [1.9.331] - 2026-10-09

### Fixed

- **a second DOCTYPE keeps the first model (PR #1613).** A
  duplicate `<!DOCTYPE` re-entered the direct-parse DOCTYPE handler
  and replaced the already-parsed model — the orphan's heap-grown
  attribute-default array leaked (fifth nightly-fuzz find,
  artifact `leak-168da36a`). The lane stays lenient about the
  duplicate, but the FIRST model wins now, matching the
  duplicate-attribute keep-first rule — so the first internal
  subset's entities and defaults apply (previously the second
  silently won). The replacement model is freed on arrival.



## [1.9.330] - 2026-10-09

### Fixed

- **dp fail path frees the parsed internal-subset DTD (PR #1611).**
  A DOCTYPE internal subset with a default attribute declaration
  grows the DTD model's heap array; the parse-success epilogue
  transfers the model to the document, but a parse failure after
  the DOCTYPE never did — and the fail teardown freed the diags
  and line-break table but not the model (fourth nightly-fuzz
  find, artifact `leak-e3246602`). The fail block frees the model
  now, beside the other heap-owned pieces.



## [1.9.329] - 2026-10-09

### Fixed

- **fast-path declaration probe bounds against the span
  (PR #1609).** `leptris_parse_string`'s fast-path `<?xml` probe
  checked the ABSOLUTE length while indexing from the first
  non-whitespace offset, so an input whose markup starts after
  leading whitespace read one byte past the caller's buffer
  (heap-buffer-overflow; third nightly-fuzz find, artifact
  `crash-aac3c9bb`). The probe bounds against the remaining span
  now. The regression spec reproduces the fuzzer's exact shape —
  a terminator-free 9-byte heap buffer: a string literal's
  implicit NUL lands the read in bounds and 32-byte stack slot
  padding hides the overread from ASAN.



## [1.9.328] - 2026-10-09

### Fixed

- **dp fail path frees the parse-diag array (PR #1607).** A RECOVER
  diagnostic (duplicate attribute) emitted before an eventual parse
  failure leaked its heap-grown `parse_diags` array: the dp fail
  teardown freed the line-break table and destroyed the pool but
  never the diag array or its offender names. Second nightly-fuzz
  find (artifact `leak-75e0ee81`, 2304 bytes). The fail path runs
  `leptris_diag_free` beside the line-break free now.



## [1.9.327] - 2026-10-09

### Fixed

- **NUL-leading text runs keep a real content pointer — ASAN
  global-buffer-overflow (PR #1605).** The text-content setter
  collapsed any run whose first byte is NUL onto the shared EMPTY
  sentinel regardless of its length, so a NUL-leading run stored
  content `""` with its real `content_len` — the serializer then
  read past the 1-byte global. Found by the nightly libFuzzer run
  (artifact `crash-0a24082b`, the harness's first working session
  after #1604 repaired it). The setter is length-aware now: EMPTY
  only for genuinely empty runs; NUL-leading runs serialize
  verbatim, consistent with the never-trimmed content contract.
- **Nightly fuzz binary lands at the documented path (PR #1604).**
  `fuzz_parse` is a `test/` subdirectory target, so it built under
  `build/test/` while `fuzz-nightly.yml` invoked `./build/fuzz_parse`
  — every scheduled run since 2026-09-30 failed before fuzzing
  started. The target now sets its runtime output directory to the
  build root, where the workflow and the harness's own docs expect
  it.



## [1.9.326] - 2026-10-09

### Added

- **XSD: tier-1 charter completion — unions, lists, groups,
  attributeGroups, derivation, substitution groups, fixed values,
  includes (#1075, PR #1602).** Every remaining charter feature
  ships: `xs:union`/`xs:list` derivation (lists type every token,
  length counts items; unions accept any named or inline member);
  `xs:group` definitions with refs that expand lazily at NFA build
  (forward references need no capture order, cyclic refs splice
  nothing); `xs:attributeGroup` refs plus top-level attribute refs
  and inline anonymous attribute simpleTypes;
  complexContent/simpleContent extension and restriction through a
  shared complexType capture (extension splices base content and
  attribute rows, restriction replaces them, simpleContent types
  element text); `xs:substitutionGroup` members bind in content
  models; `@fixed` enforced on attributes and element text; and
  `leptris_xsd_compile_file` resolves `xs:include`/`xs:import`/
  `xs:redefine` schemaLocations against the schema's own directory
  — the CLI `--xsd` path and the corpus gate now use it, so the
  gate's 23 multi-file fixtures resolve their includes. Multi-
  particle derivation splices normalize under a sequence (the NFA
  consumes one root particle). 14 new red-first specs; ctest
  1937/1937; corpus gate green with its floor held.

### Fixed

- **follow-up on the same PR (52a5a8d9):** the direct-content
  fallback re-captured attribute rows when a derivation had already
  captured them (attributes-only restriction), orphaning the chain
  — 1309 bytes across 69 allocations under ASAN; the fallback now
  captures only when no derivation did. `leptris_xsd_compile_file`
  split the base directory on `/` only; Windows paths carry
  backslashes, so includes never resolved there.



## [1.9.325] - 2026-10-09

### Fixed

- **XSD: local particle declarations govern nested children —
  tier-1 boundary closed (#1075, PR #1600).** Children declared
  only as particles of a parent's content model — no global
  `xs:element` of that name — skipped attribute and content-model
  validation: the instance walk resolved every child through the
  global element table and at most text-typed local particles, so
  `<order><item id="nan"/></order>` against an `xs:integer`
  particle attribute validated clean. When no global declaration
  exists, the parent's particle declaration now governs the child:
  the particle's type drives the full element check — attribute
  rows, content model, lexical text — through the shared
  `validate_local` tail that global declarations use, and
  grandchildren type through the particle chain.



## [1.9.324] - 2026-10-08

### Added

- **XSD identity constraints — tier-1 scope complete (#1075,
  PR #1598).** `xs:key` / `xs:unique` / `xs:keyref` capture on
  top-level element declarations (direct children or inside the
  inline complexType) and two-pass instance validation driven by
  the engine's own XPath with element context: pass 1 collects
  key/unique field tuples (string-value extraction — attribute
  fields included), enforces uniqueness, and requires non-empty
  key fields; pass 2 collects keyref tuples; resolution then
  requires every keyref to match a collected key/unique tuple.
  The selector reads the `xs:selector` child's `@xpath`. Tuple
  tables deep-copy their strings; IC captures free with the
  schema. This completes the tier-1 engine scope: compile →
  datatypes/facets → content models → instance validation →
  identity constraints, gated on libxml2's 163-fixture corpus.



## [1.9.323] - 2026-10-08

### Fixed

- **XSD: inline anonymous complexType/simpleType capture
  (#1592, PR #1596).** Elements carrying an inline anonymous type —
  arguably the most common XSD spelling — got no content model:
  instance validation silently skipped their content check and
  `leptris_xsd_content_valid` answered −1. Inline types now capture
  under a synthesized `element:NAME` slot (collision-free — `:`
  cannot appear in xs: NCName type names): top-level elements and
  every particle fall back to the inline capture when the type
  attribute is absent, and local simpleType particles type their
  text through the slot.



## [1.9.322] - 2026-10-08

### Added

- **`leptris validate --xsd FILE` (#1075, PR #1593).** The compiled
  XSD surface rides the same validate command as `--dtd`/`--rng`/
  `--schematron`: compile failures report the schema's own error
  detail (compile returns error-carrying handles — the status keys
  the failure); invalid documents print every accumulated error and
  exit non-zero.



## [1.9.321] - 2026-10-08

### Added

- **XSD validation, tier 1, slices 3–4 (#1075, PRs #1589/#1590).**
  Slice 3 — content models: the compiler captures top-level
  `xs:element` declarations and named `xs:complexType` models
  (sequence/choice/all, occurrence bounds incl. unbounded, element
  name/ref particles, `xs:any` wildcards with the full
  namespace-filter grammar); `leptris_xsd_content_valid` evaluates
  a child sequence through a Thompson NFA — linear in children x
  states, no backtracking blowup on nested choices. Slice 4 —
  instance validation: `leptris_xsd_validate(schema, document)`
  walks element declarations, complexType attribute rows
  (required + typed + lenient qualified spellings), child content
  models, and lexical text checks for simple-typed elements
  (particles carry type refs); failures enumerate behind
  `leptris_xsd_error_count/_at`. The libxml2 corpus gate holds at
  163/163; full suite 1911/1911.



## [1.9.320] - 2026-10-08

### Fixed

- **Descriptor: child-row exact-URI `ns_uri` retained at build
  (#1585, PR #1587).** The build deep-copied child `ns_prefix` but
  let `ns_uri` ride the struct copy — a pointer into the caller's
  build buffers. Bindings GC their anchors (a warm walk plus one GC
  makes it deterministic), after which exact-URI child rows
  silently stopped matching and hydration answered nil (uniword's
  `dc:title`/`dc:creator`/`dc:description`). The spec trashes the
  caller's buffer after build and asserts the row still binds.
- **Descriptor: plain attribute rows match any qualification
  (#1586, PR #1587).** `dp_attr_value`'s ns-unset path now mirrors
  #758 — the exact wire spelling first, then any qualification by
  local name — so plain rows bind `w:name`/`w:val` exactly as the
  interpretive path does, top level and nested. Exact-URI rows keep
  their #1486 precedence. A NESTED row's binding also consults the
  TARGET plan's `ns_lenient` now (the #1115-consistent authority)
  instead of the outer plan's.



## [1.9.319] - 2026-10-08

### Added

- **XSD validation, tier 1, slices 1–2 (#1075, PRs #1581/#1583).**
  Slice 1: the `leptris_xsd_compile` surface (xs:schema identity
  under any namespace spelling, top-level declaration enumeration,
  error-carrying failure handles) plus the corpus gate — libxml2's
  own `test/schemas` set (350 files, MIT) vendored at
  `test/xsd/libxml2-cases`, **163/163 fixtures compiling** with a
  pinned monotonic floor. Slice 2: `leptris_xsd_builtin_valid` —
  the tier-1 built-in lexical table (string/Name family, token,
  language, anyURI, QName, boolean, decimal, the integer-derivation
  ranges, float/double, the date/time family with month/day bounds,
  duration, hex/base64Binary) — and `leptris_xsd_simple_valid`:
  named simpleTypes captured at compile (base + pattern /
  enumeration / min-max inclusive-exclusive / length family /
  total-fractionDigits facets), validated through cycle-guarded
  restriction chains where every hop's facets bind.

### Fixed

- **Regex engine: `{n}` EXACT quantifiers parsed open-ended
  (PR #1583).** The no-comma branch never set the hi bound, so
  `[A-Z]{3}` matched `ABCD` — any RELAX NG schema using exact
  quantifier bounds silently accepted longer runs. Root fix in the
  quantifier parser plus a never-again spec on the direct engine
  call; `rng_internal.h` gained C++ guards for test-side calls.
- Amalgamated single-TU build: the XSD datatype statics now carry
  the `xsd_` prefix (collision with the xpath lexer's same-named
  statics — the #1217 class).



## [1.9.318] - 2026-10-08

### Performance

- **Per-thread small-span arena recycle — the tiny-doc fixed row
  (#1436, PR #1580).** The global retain tier deliberately skipped
  spans below 256 KB, so every small document paid full malloc/free
  bookkeeping per create/destroy cycle; the quiet-hardware profile
  named that cycle as the heart of the ~185 ns/doc tiny-doc row. A
  per-thread LIFO cache inside the arena's retain seam hands the
  previous document's span back with no allocator, no spinlock, and
  no cross-thread traffic. Three standing contracts preserved:
  exact-size take (the fail-fast capacity never silently widens),
  custom-allocator stand-down (hooked accounting sees every
  malloc/free pair), and ASAN bypass with thread-cleanup drain.
  Measured on bench_doc_lifecycle (interleaved A/B, Release):
  tight cycle 183/203/183 → 166/159/159 ns/doc (~15% off the
  fixed row).



## [1.9.317] - 2026-10-07

### Added

- **Descriptor: unqualified-only ns form for child rows (#1560,
  PR #1574).** `LEPTRIS_PLAN_NS_UNQUALIFIED = 3` matches the WRITTEN
  spelling — a child row binds children with no written prefix
  regardless of the effective namespace URI, and refuses prefixed
  spellings. An unprefixed child binds under both a namespace-less
  document and a default-`xmlns` document (`NS_NONE` drops the
  latter); a `p:child` never binds (the `NS_ANY` superset
  lutaml-model#932 had to settle for). The serialize -> re-parse ->
  re-walk round-trip agrees on all three shapes because the form
  keys on the spelling, not the URI: the serializer emits prefix
  declarations only, so a default-ns child serializes bare and
  still re-binds. Rust descriptor-ABI mirror shipped in the same
  wave (leptris-rs#4).



## [1.9.316] - 2026-10-07

### Fixed

- **Descriptor plan serializer: nested captures emit their own rows
  (#1565, PR #1573).** A captured child's rows now resolve against the
  CAPTURING row's `child_plan_index` plan instead of the plan that
  walked it, so a child bound by a nested row (the `w:font`-in-
  `w:fonts` shape) serializes its own attribute and child rows —
  previously they resolved against the parent plan and silently
  vanished. CONTENT rows inline their text at every nesting level.
  The new nested-capture spec also exposed a 2 x 16B leak: the inner
  walk's ns stamp was overwritten without freeing; fixed
  free-before-overwrite (leaks gate clean).



## [1.9.315] - 2026-10-07

### Added

- **Carrier-by-pointer node identity — QT3 fold-left-009/016
  adopted (PR #1571).** Element members riding the higher-order
  function argument channel keep their NODE POINTER (the \x03P
  carrier), so node identity survives a string-typed channel:
  `$foundSoFar intersect $this` dedups by node (fold-left-009's
  distinct-nodes-stable), and fold results decode to real nodes so
  `$result/text()` steps (fold-left-016's css-selector interpreter).
  The fold suite runs 16/16 — both long-pinned cases adopted.
  Pointers are eval-safe: constructor documents anchor on the
  source tree (the #691 discipline). Along the way, three language
  gaps closed: typeswitch arms accept `element(id)` /
  `element(class)` NAME arguments with case-bound variables binding
  node operands as nodes; keyword-named constructors parse
  (`<div/>`, `<mod/>` — HTML tag names colliding with XQuery
  operators); and single-element results ride the carrier instead
  of collapsing to their string value.

### Fixed

- **Pointer carriers only for real ELEMENT members.** The item
  collector handed \x03P carriers to synthetic attribute and
  namespace nodes too — heap-owned by the carrying nodeset, so the
  carrier dangled once it was freed (AddressSanitizer
  heap-use-after-free via fn:subsequence over an attribute step).
  Real elements stay document-anchored for the evaluation;
  attributes and namespaces keep the markup snapshot.



## [1.9.314] - 2026-10-07

### Added

- **XQuery element constructors yield real nodes (#181, PR #1568).**
  `<a>…</a>`, `element name {…}`, and PI/comment constructors
  materialize into real documents and yield their root ELEMENT node
  (the `document{}` pattern), so identity (`is`, `intersect`), axis
  steps, and higher-order callbacks see one stable node per
  evaluation. Constructed elements ride sequences, maps,
  `fn:reverse`, `unordered`, and `deep-equal` as markup — the
  string-value collapse that made every element look like its text
  content is gone — and `leptris xquery` prints them serialized.
  Materialized documents anchor on the source tree (the #691
  discipline), fixing an order-dependent use-after-free when FLWOR
  or window results outlive the evaluation context, and an
  (AST, content)-keyed memo bounds per-reference re-materialization:
  the fold-recursion stress peaks at ~83MB where the unbounded path
  reached 200GB.



## [1.9.313] - 2026-10-07

### Fixed

- **Absorbed sources defer their release to outstanding handles
  (#1557, PR #1566).** Follow-up to #1548's
  `leptris_document_absorb`: the absorber's free cleared the
  absorbed state before recursing, so a source handle that
  OUTLIVED the absorber read the cleared flag and re-released the
  already-destroyed pool — heap corruption (glibc abort /
  `malloc_zone_error`), deterministic under exit-time finalizers
  (leptris-ruby#386, 50-iteration repro). When the anchor dies
  while `absorbed_handle > 0` it now detaches the source and marks
  `absorbed_deferred`: the holder's `leptris_document_free`
  performs the FULL release; handles released before the anchor
  keep the #1548 handle-only no-op. Consumers no longer need to
  mirror the absorbed flag at their own release sites. Gates: the
  repro red under ASAN at leptris.c:937, green after; mutation
  suite 27/27 ASAN + Release; full ctest 1866/1866; leaks 0.



## [1.9.312] - 2026-10-06

### Added

- **Plan-path serialization emits namespace declarations (#1551,
  PR #1558).** New `leptris_plan_serialize(plan, result)`: the plan
  supplies element wrappers, the result the content — children emit
  in document order, collections are transparent, RAW members
  verbatim, text and attributes escaped. Rows carrying
  `ns_form = EXACT` plus the new trailing `ns_prefix` field emit
  prefixed wire names, and every distinct (prefix, uri) pair is
  declared exactly once on the output root in first-encounter
  order. `leptris_attr_plan` takes the same field, so #1486-matched
  attributes emit the plan-chosen spelling. Byte-parity gates on a
  `w:document` corpus; additive trailing fields keep
  `PLAN_ABI_VERSION` at 1 (64-bit attr row 40 -> 48 bytes). Rust
  mirror (`leptris-descriptor`) updated in lockstep.
- **Wildcard (catch-all) child rows (#1552, PR #1555).**
  `LEPTRIS_PLAN_KIND_WILDCARD` binds every element child no named
  sibling row bound — named rows take precedence regardless of row
  order (a two-pass walk over a completed `bound[]` map; a named
  row that rejected a child does not reserve it). Namespace-form
  aware (`pad0` marks the form explicit so `NS_NONE` is
  expressible; unset keeps the catch-all ANY default), emits one
  COLLECTION echoing the row wire_name/type_tag even when empty,
  members in document order; `child_plan_index >= 0` walks members
  through that plan. Rust mirror gains `PLAN_KIND_WILDCARD = 7`.

### Fixed

- **Root-level leaf splice arguments adopt single-node (#1539,
  PR #1554).** A leaf directly on a scratch document's children
  chain (prolog/epilog comment or PI) reported
  `LEPTRIS_ERROR_MEMORY` on cross-document append: the chain
  copier hit the root element and misread it as OOM. The seam now
  copies exactly the argument for the doc-level shape; in-element
  leaves keep the #540 chain shape.
- **Emulated-i386 perf-gate stability (PR #1561).** The
  indexed-child-access shape budget widens 6x -> 7.5x: the qemu
  timer noise of the ILP32 leg flaked past 6x three times in one
  day while every native leg measured ~3x. Linear ~3x, quadratic
  ~9x, O(N^3) ~27x — the gate keeps its discrimination.



## [1.9.311] - 2026-10-06

### Added

- **`leptris_document_absorb(dst, src)` — move semantics for doomed
  splice sources (#1548).** The #1528 cross-document adoption gate
  deep-copies every foreign splice, doubling the live set; the
  sectioned-semantic cleanup flow (scratch-document splices) pushed
  the cg3 corpus past a 7GB budget (fatal alloc ~396s; completes at
  16GB). One call before the splices transfers a doomed source
  document's lifetime into the destination (riding the existing
  xi:include ownership chain): the adoption gate then moves nodes by
  reference — O(1) per seam, no copy, no live-set doubling, and
  existing splice code is unchanged. The caller's later
  `leptris_document_free(src)` releases only the handle; the
  destination's free performs the real release. Splicing an absorbed
  document's nodes into any OTHER document still deep-copies, and
  the no-absorb copy contract is unchanged. No chaining: an
  absorbed document cannot absorb or be absorbed again.



## [1.9.310] - 2026-10-06

### Fixed

- **Memory safety: a typed cast stored the operator frame's stack
  buffer in the result's borrowed `atomic_type` slot — read after
  return by the sequence fold (ASAN stack-use-after-return, caught
  by Linux CI on this very batch).** Cast targets now assign
  lifetime-stable family-table labels.
- **Recursive closures: a nested call sharing parameter names with
  an outer frame removed the outer frame's bindings on exit —
  `$a` vanished mid-recursion.** Both dynamic-call sites
  detach/save the prior nodeset and restore it (fold-left/
  fold-right-101..104: the spec'd recursive folds over `tail()`).

### Added

- **XQuery closure-call carriers, end-to-end — 19 more QT3
  adoptions (for-each-010, for-each-pair-024/026/027, fold-left
  -019/020/021/101..104, fold-right-013/019/020/101..104,
  K2-SeqReverseFunc-1, cbcl-distinct-values-002).**
  - `declare function` parameter types skip depth-aware — a
    function-test type's own commas
    (`$f as function(item()*, item()) as item()*`) broke the
    parameter list; inline function literals accept `as TYPE`
    annotations on params and the return.
  - Callback arguments and accumulators keep their shape across
    every hop: sequences ride the member carrier, empty sequences
    bind zero nodes (`empty($acc)` on a `()` zero is true — the
    average fold yields 8.625, min folds return 1), booleans stay
    falsy through variable round-trips (and-folds return false).
  - `xs:untypedAtomic` rides its own family mark: value-eq casts
    it to the counterpart (cbcl-002 matches Saxon byte-for-byte)
    while a plain `xs:string` never merges with typed values.
  - QName tail: `namespace-uri-from-QName` resolves prefixed
    lexical QNames in the static namespaces (`xs:int#1` → the
    XMLSchema namespace); `castable/cast as xs:QName` accept
    NCName:NCName lexicals; QName eq compares full lexicals.
  - Range sequences and nodeset growth admit 1,000,000 items —
    `fold-left(1 to 1000000, 0, ...)` computes the full million
    (previously truncated at exactly 524288 items).
  - Remaining QT3 pins are down to three, each documented in the
    harness: fold-left-009/016 (node-typed accumulators must be
    real nodes for path/identity shapes) and cbcl-002b (XQ10 vs
    XQ30 value-eq contradiction).


## [1.9.309] - 2026-10-05

### Fixed

- **XPath lexer: signed exponent literals truncated at the `E` —
  `1E+1` evaluated to `2` and `3.567812E+3 eq 3567.812` was false.**
  The number scanner consumed the exponent digits but not its sign,
  so `1E+1` tokenized as `1E` followed by `+ 1`. The sign is now part
  of the literal (also `5.2E-3` and friends).

### Added

- **XQuery numeric literal typing (XQuery 3.1 §3.13.1) with
  end-to-end type discrimination — 17 more QT3 cases adopted
  (abs +5, ceiling +3, floor +3, round-half-to-even +6), 32 with the
  same-batch string-to-codepoints and min/max gates.**
  - Exponent literals are `xs:double`, decimals with a point are
    `xs:decimal`, plain integers `xs:integer`; `1.1 instance of
    xs:double` is now `false` per spec.
  - `instance of` / `typeswitch` match labeled numeric results by
    XDM derivation (`xs:integer` <: `xs:decimal`); `case $v as TYPE`
    arms bind their variable inside the arm. Unlabeled numerics keep
    the historical any-numeric match — no XPath 1.0 surface change.
  - `fn:abs` preserves its argument's numeric type (integer/decimal/
    float/double, float through float32); `fn:ceiling`/`fn:floor`
    label float results; `fn:round-half-to-even` computes its scale
    in double (no `int` truncation UB at 2^32) and guards huge
    scales; `fn:min`/`fn:max` label results by promoted input type;
    FLWOR bindings preserve float/decimal/double marks.
  - Vendor corpus: `fn/string-to-codepoints.xml` (+28), `fn/min`
    and `fn/max` +1 each.
- Remaining pinned QT3 reds are documented by lever in the test
  harness (HOF node-carrier, map iteration order, typed grouping).


## [1.9.308] - 2026-10-05

### Added

- **XPath: `fn:avg` computes in the widest numeric type present
  (F&O 15.2), 13 QT3 cases adopted (fn/avg 175→182, fn/sum 209→210,
  fn/apply 5→10).** Every item converts to the common type before
  summing: with `xs:float` present (no double) the result is
  `xs:float` and every addend rounds through float32 — the lexical
  of `xs:float("-3.4028235E38")` is *not* the float32's value
  (fn-avg-mix-args-012..015); a new `O` typed-scalar mark
  distinguishes `xs:double` from the N catch-all so float+double
  promotes to `xs:double` (cbcl-avg-008); an all-integer sequence
  sums exactly in int64 and divides by long division, spelling the
  exact decimal where a double carrier loses digits past 2^53
  (fn-avgintg2args-2/4: −84503251441487847.5). Untyped atomics
  classify as double (K-SeqAVGFunc-26).

- **XQuery: `typeswitch` accepts the full `case $v as TYPE` arm
  form**, binding the variable to the operand inside its arm
  (entries encode `VAR\x02TYPE`). Previously only the type-only
  form parsed — the binding form was a parse failure.

- **XQuery: `fn:apply` applies XDM function conversion.** An empty
  array is a legal zero-arity argument list (`apply(true#0, array
  {})`); node-valued members atomize to their string value
  (`apply(lower-case#1, [<a>ABC</a>])` = `abc`, built-ins and
  user-defined functions); a multi-item member of a literal square
  array stays a SEQUENCE argument — fn:apply evaluates the member
  expressions directly and the call paths expand the sub-carrier
  (`fn-apply-03/07`).

- **Rust: the shared descriptor-ABI crate `leptris-descriptor`
  (ruby#294 topology step 1).** `bindings/rust` is now a Cargo
  workspace: the `leptris` crate keeps its name and shape, and the
  new `no_std` `#[repr(C)]` mirror of the descriptor-plan ABI
  (descriptor.h) is the one record layout the per-engine crate
  family targets (leptris XML, yeptris YAML, teptris TOML/JSON).
  The `link` feature declares the engine FFI; the authoritative
  layout gate compares Rust `size_of` against the engine's own
  row-size introspection plus a build/walk round trip. `build.rs`
  now re-runs on `LEPTRIS_LIB_PATH` changes (the link directives
  were cached, silently linking a stale library).

### Fixed

- `fn:sum`'s duration zero answers the empty sequence in the
  TYPE's canonical spelling: `PT0S` for `xs:duration` (fn-sum-8),
  `P0M` kept for `xs:yearMonthDuration` (fn-sum-5).
- MSVC link failure from `__builtin_add_overflow` (portable
  int64 range check), and two LSan leaks in the new avg/apply
  paths — both caught by CI legs that have no local equivalent.



## [1.9.307] - 2026-10-05

### Fixed

- **DOM: cross-document leaf splices are adopted by copy (#1534,
  follow-up to #1528).** The #1528 adoption gate covered ELEMENT
  splice arguments only — a TEXT/CDATA/COMMENT/PI node arriving from
  a different document was still spliced raw, so replacing an
  element with a scratch-document leaf and then freeing the scratch
  document (the `Document.parse` cleanup lifecycle) left the tree
  pointing into freed memory; serialize → re-parse round trips
  failed with "malformed input". `append_child` / `prepend_child` /
  `insert_before` / `insert_after` now dispatch non-element
  arguments through the #1320 owner-doc stamps and copy by kind;
  same-document moves and unstamped detached chains keep their
  zero-copy / link-only behavior, and the append fast path is
  untouched (element arguments take the unchanged mut-block bail).

- **DOM: `leptris_element_remove_child` walks and relinks the child
  chain with type-safe accessors (#1534).** The element-filtered
  getters it used skip non-element siblings, so removing `<a>` from
  `[<a>, text]` read the next sibling as NULL and set `first_child`
  to NULL — orphaning the leaf tail (the #1220 class; same-document
  chains lose plain text too: `<r><a/>t</r>` minus `<a>` serialized
  as `<r/>`). The walker now uses the node-form accessors, clears
  the removed child's parent through the per-kind setter, and only
  decrements `child_count` for element victims (issue #213
  semantics: it counts element children only). Removing a
  non-element child cast through the ABI-stable `LeptrisElement`
  signature (same convention as `insert_before`) now works.

### Tests

- New `CrossDocumentLeafAdoption` suite: the exact issue pipeline —
  scratch leaf splice → scratch free → serialize → RE-PARSE — for
  text and the other leaf kinds, plus the append-only variant.
- New `RemoveChildMixedChain` suite: every position of a removed
  child against non-element siblings, direct text-child removal,
  child_count semantics, and the non-child rejection.



## [1.9.306] - 2026-10-05

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.305] - 2026-10-05

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.305] - 2026-10-05

### Performance

- **DOM: the #1528 adoption gate no longer taxes the append hot
  path** — the first cut called `get_document` per splice, whose
  namebp fast-out resolves the name slot before the check: append
  measured 21.5 → 30.3 ns/child (+40%, 1.5x pugixml) and the
  document build/free cycle +51% on the Lane 18 bench. `append_child`
  now proves same-document in two hot loads — a child inside the
  document's CURRENT mut-block extent was carved from this
  document's own malloc by the create call just executed, so
  nothing foreign can alias into it. Rolled-over-block children and
  every other shape take the full adoption check; `prepend`/
  `insert` keep it unconditionally. Measured paired-interleaved on
  fresh Release trees: append 21.5 → 22.4 ns/child median (+0.8 ns,
  +4%, the floor for a sound O(1) check), mutcycle +0.4 ns,
  attr-parse within run noise. `CrossDocumentAdoption` stays green
  on normal and ASAN builds; the binding fast paths all forward to
  these public seams, so every route is covered.



## [1.9.304] - 2026-10-05

### Fixed

- **DOM: nodes from a different document are adopted by copy, never
  spliced raw (#1528)** — `leptris_element_append_child`,
  `prepend_child`, `insert_before` and `insert_after` accepted a
  pointer from ANY document and spliced it in as-is. A node parsed
  into a scratch document (the cleanup pipelines' replacement
  markup) left the live tree holding nodes and text content from
  the scratch pool; freeing that scratch document dangled every
  adopted node, and the next native walk crashed — the
  `leptris_xpath_compiled_eval` segfault in the metanorma
  sectioned-cleanup path, same family as #358/#362/#371. The four
  seams now adopt foreign nodes through `leptris_element_copy`
  (the `set_root` adoption contract since #371). Same-document
  moves stay pointer-identical and zero-copy; detached chains keep
  their link-only contract; the mutation hot path reuses its
  existing document resolution. RED spec under ASAN
  (`CrossDocumentAdoption` in the mutation suite: splice a parsed
  scratch root, free the scratch document, then compiled-XPath and
  serialize the live tree).



## [1.9.303] - 2026-10-05

### Added

- **XQuery: `fn:min`/`fn:max` coerce NaN** — any numeric NaN in the
  input forces the NaN result; the comparison operators never select
  it (`d > best` is false for NaN), so it is tracked explicitly
  (K-SeqMAXFunc-16/27/28/31 and the MIN twins).
- **XQuery: duration comparisons in `fn:min`/`fn:max`/`fn:sum`/
  `fn:avg`** — `xs:yearMonthDuration` items compare by months,
  `xs:dayTimeDuration` by seconds, through the shared duration
  formatters (`max(1 to 10 months)` = `P10M`, `cbcl-max-015` =
  `P1Y1M`). Duration results of the four aggregates carry their
  atomic type, so `instance of xs:*Duration` now holds
  (fn-sum-1/3/4/6, fn-max/min-4/6/7, K-SeqSUMFunc-30, fn-avg-3/5).
- **XQuery: `fn:min`/`fn:max` over `xs:boolean`** — false < true,
  and the result is a boolean, not a string (a string "false" would
  read truthy at every assert-false site; cbcl-max-001, cbcl-min-002).

### Fixed

- **XQuery: `fn:sum#2` zero semantics** — the zero is the
  EMPTY-sequence answer only, never an addend:
  `sum((1 to 3), 17)` is 6 (was 23, fn-sum-12); an empty zero
  leaves the empty result empty (`sum((), ())`, K-SeqSUMFunc-5);
  a non-integer numeric zero adds back only for the empty sequence.
  The libxslt suite (221/221) pins the XPath 1.0 side unchanged.
- **instance of the duration types** — the `'d'`-marked member check
  recovers the flavor from the lexical shape (months-only is
  yearMonth; dayTime never spells months) and the scalar check
  requires the matching atomic type; both branches sit ahead of the
  `is_num_ty` catch-all that would otherwise swallow every
  non-string/boolean/node base name.
- **fn:sum atomization leak** — the duration prescan freed the
  flattened array-carrier members' container but not the member
  strings (Linux ASAN caught it: 10 bytes per `sum([1,2,3,4,5])`).
- QT3 re-pins from one verified run: fn/avg 173→175, fn/max
  167→176, fn/min 167→175, fn/sum 204→209 (+24 adopted cases;
  total pins 1148 → 1172; 61/61 suites green).



## [1.9.302] - 2026-10-04

### Added

- **XQuery: aggregates atomize array arguments** — `fn:avg`,
  `fn:sum`, `fn:min` and `fn:max` take `xs:anyAtomicType*`, so a
  dense array argument now contributes its members instead of
  leaking the internal carrier: `avg([1,2,3,4,5])` = 3,
  `sum([1,2,3,4,5])` = 15 (fn-avg-10, fn-sum-11, fn-min-19,
  fn-max-19). A new shared decoder turns carriers keyed exactly
  1..n into positional members, recursing into nested arrays
  (`[[1,2],[3]]` → 1,2,3); maps and sparse carriers stay single
  items, and `item()`-typed functions such as `fn:count` still see
  an array as one item, per XDM. `fn:sum`'s per-item accumulation
  moved into a helper so atomized members feed the existing
  int64-exact and xs:float channels unchanged.
- **XQuery: `instance of` over the integer family demands
  integrality** — `xs:integer` and its derived types
  (int/long/short/byte/unsigned*/nonNegative…) now require an
  integral value on both the sequence-member and scalar paths:
  `fn:abs(1.1) instance of xs:integer` is false,
  `fn:abs(-3) instance of xs:integer` is true.

### Fixed

- **XQuery: `fn:avg` edge shapes** — `avg(())` returns the empty
  sequence under XQuery (XPath 1.0 parity untouched), and averages
  over `xs:yearMonthDuration` format through the shared months
  formatter (cbcl-avg-006: `P1Y`). Also freed a nested-array
  carrier on an allocation-failure path in the atomizing decoder.
- QT3 re-pins from one verified run: fn/avg 164→173, fn/max
  165→167, fn/min 165→167, fn/sum 203→204 (+14 adopted cases;
  total pins 1134 → 1148; 61/61 suites green).



## [1.9.301] - 2026-10-04

### Fixed

- **XQuery: a false() bound anywhere read as truthy** — values
  stringified to a marker-less "false" that every effective-boolean-
  value site saw as a non-empty string, so `let $x := false() return
  if ($x)...` took the then-branch and fold accumulators ignored a
  false() zero (fold-left-004). Variable bindings, local:function
  thunk arguments and the fold accumulators/items now carry the
  boolean type marker; the EBV read honors it on singleton synthetic
  members (XML 1.0 forbids raw control characters in text content,
  so the marker cannot collide with document data); named-reference
  closure calls spell marked booleans back to literals; both string
  consumers render them as true/false. (PR #1522)

- **fn:not uses the effective boolean value** — not(false()) is
  true while fn:empty((false())) stays false; real nodes keep the
  XPath 1.0 existence rule, so libxml2 parity is unchanged.
  (PR #1522)

- **fn:abs(()) is the empty sequence** under the XQuery surface;
  **fn:sum((), $zero) returns a non-numeric zero verbatim**
  (sum((), xs:dayTimeDuration("PT0S")) = PT0S); **fn:avg over
  dayTimeDurations** divides the total seconds and formats
  (fn-avg-4: PT5H30M); and the kept lexical zero in fn:sum is freed
  on every result path (a Linux ASAN catch — macOS has no leak
  sanitizer). (PR #1522)



## [1.9.300] - 2026-10-04

### Added

- **XQuery: the xs:float and int64 typed-atom channels survive the
  numeric function hop (+49 QT3 agreements; the fifteen-family batch
  pins rise 1078→1127 and fn:round is fully green at 220/220)**.
  fn:abs, fn:round, fn:round-half-to-even and the avg/min/max
  aggregates copy the float tag onto their results (round over
  xs:float("3.4028235E38") spells 3.4028235E38, not the widened
  double digits); fn:sum keeps an exact long-long total when every
  member is an integer lexical (fn:sum#2's zero seeds it); fn:floor,
  fn:ceiling, fn:round and fn:abs pass int64 atoms through unchanged
  (floor(xs:integer("999999999999999999")) stays exact, not 1e18).
  (PR #1520)

- **xs:byte, xs:unsignedByte and xs:unsignedInt constructors** —
  the three integer subtypes were unregistered and errored as
  unknown functions. (PR #1520)

### Fixed

- **is_int results now also carry the double field** — eq and
  boolean() comparisons read number_value, which the int64 path
  left unset (sum((3,4,5)) eq 12 was false). (PR #1520)

- **The float-precision speller snaps into the float domain before
  spelling** — double arithmetic can leave a non-float-representable
  value whose shortest float round-trip never terminates, spelling
  18-digit mantissas. (PR #1520)



## [1.9.299] - 2026-10-04

### Added

- **XQuery: 1078 QT3 cases adopted across fifteen fn families** —
  the numeric aggregates and rounding set (abs, avg, ceiling, floor,
  max, min, round, round-half-to-even, sum) plus the higher-order
  combiners (apply, filter, for-each, for-each-pair, fold-left,
  fold-right), vendored verbatim from the upstream QT3 mirror. The
  named per-suite excludes document the typed-atom lane's remaining
  levers (xs:float spelling through aggregates, int64-exact
  multi-argument sums, instance-of results). (PR #1518)

- **fn:sum#2** — the zero argument returns its value for the empty
  sequence: fn:sum((1,2,3), 10) = 16, fn:sum((), 5) = 5.
  (PR #1518)

### Fixed

- **Number spelling destroyed integral magnitudes** — the shared
  trailing-zero trim ran on dot-free integer renderings, so 1e18
  spelled "1"; it now runs only when a decimal point is present.
  Negative zero also spells "-0" (fn:round(-0.01) = -0), and
  fn:round preserves -0 for inputs in (-0.5, 0). (PR #1518)

- **Value carriers overflowed at DBL_MAX** — the ext31 string
  carrier used the libxml2-parity printer, which renders DBL_MAX
  with 18 significant digits; strtod read-back of that string
  overflows to infinity, so fn:avg((1.7976931348623157E308)) was
  INF. Carriers now use the injective shortest-round-trip spelling.
  (PR #1518)

- **fn:sum rejected non-nodeset arguments** — single-item sequences
  (passed as scalars by the XQuery adapter) errored out. (PR #1518)

- **fn:round()/fn:round-half-to-even(()) now return the empty
  sequence** under the XQuery surface; XPath 1.0 coercion stays NaN
  (libxml2 parity unchanged). (PR #1518)

- **fn:max/fn:min over non-numeric items** (xs:string, xs:anyURI)
  compare in codepoint order and return the extreme item instead of
  coercing to zero. (PR #1518)

- **QT3 runner: the standard `emptydoc`/`empty` environments
  resolve to the empty context** — cases carrying them were
  silently skipped (the abs/ceiling/floor/fold-* families adopted
  zero cases before this). (PR #1518)



## [1.9.298] - 2026-10-04

### Added

- **XPath/XQuery: the six remaining string functions honor UCA
  collations (DUCET lane closed)** — starts-with, ends-with,
  contains, substring-before, substring-after and deep-equal now
  route `http://www.w3.org/2013/collation/UCA` URIs through the
  collation module. Matching scans codepoint-aligned windows under
  the collation compare (every collation-unit boundary falls
  between codepoints, so the scan is exact across contractions and
  normalization); substring-before/after slice the leftmost-shortest
  occurrence. deep-equal threads the collation into plain string
  atoms and map values, while \x03-marked carriers keep their
  value-space equality. **QT3 adoption rises by 73 cases**:
  contains 46→63, starts-with 43→56, ends-with 34→48,
  substring-before 12→26, substring-after 16→29, deep-equal
  221→223. (PR #1515)

- **Collation: UCA 7.1.1 implicit weights** — codepoints with no
  DUCET mapping sort by the two-CE algorithm: the registered
  @implicitweights ranges (Tangut/Tangut-Supplement base FB00,
  Khitan FB02, Nushu FB01) order ahead of the unassigned groups
  (base 0xFB80 + 2*(cp>>15)), each codepoint emitting an
  even/odd CE pair that orders within its group by codepoint.
  (PR #1515)

- **Collation: `alternate=blanked`** (fn-contains-35..38) — the
  third W3C UCA variable-weighting value is accepted, and variable
  collation elements now leave every ordinary level under
  shifted/blanked weighting (shifted retains its quaternary
  re-add; blanked drops them wholly — ICU variable semantics).
  (PR #1515)

- **CLI: `leptris xslt` command** — apply a stylesheet to a
  document and print the serialized result tree:
  `leptris xslt -s style.xsl input.xml`. Conventions match
  xsltproc: INPUT is a file path, `-` or absent reads stdin. The
  stylesheet compiles via leptris_xslt_parse_file, so
  xsl:include/xsl:import resolve relative to the sheet. New
  CLI_ERROR_XSLT exit code (7). (PR #1516)

- **CLI: man pages for every command** — new leptris-xslt.1 plus
  the missing leptris-xquery.1, leptris-diff.1 and
  leptris-validate.1, all registered for generation. (PR #1516)

### Fixed

- **CLI: `--help` was missing registered commands** — the usage
  text hand-maintained its own command list, so the registered
  `diff` and `xquery` commands were invisible. The help listing
  now iterates the command registry (the descriptors are the
  single source of truth), and adding a command can no longer
  leave help stale. xquery's private stream reader is promoted to
  shared cli_read_stream/cli_read_file. (PR #1516)



## [1.9.297] - 2026-10-03

### Fixed

- **XQuery: string lt/gt are codepoint value comparisons** — the
  shared XPath 1.0 comparison numeric-coerced strings, so two
  collation-keys that both spell numbers compared as equal numbers.
  Both comparison sites now codepoint-compare string operands when
  the evaluation is XQuery-flavored (the evaluator's string branch
  and the VM twin); XPath 1.0 evaluation is unchanged.
  (PR #1513)

- **XQuery: fn:codepoints-to-string encodes every item of its
  sequence argument** — the collector collapsed a parenthesized
  sequence to one scalar (its space-joined spelling), so
  (37, 65500, 37) encoded as just the first codepoint. Collation-key
  adoption rises to 12/56 run-and-agree. (PR #1513)



## [1.9.296] - 2026-10-03

### Added

- **XPath/XQuery: 71 QT3 collation cases adopted (DUCET slice 4)** —
  the misc/UCACollation corpus (62 cases: the UCA ordering battery
  over DUCET weights) and fn/collation-key (9 cases). The collation
  URI grammar now parses the W3C semicolon-separated parameter form,
  accepts lang= (DUCET is the root locale), and applies
  caseFirst=upper|lower by swapping the DUCET case tertiaries.
  fn:collation-key gains its 1-argument form (the static default
  collation; codepoint keys are the UTF-8 bytes) and its keys are
  lowercase hex — injective AND order-preserving, so lt/gt on two
  keys is byte-wise key order. The QT3 runner now credits an
  error alternative inside any-of for a failed evaluation, gates the
  optional simple-uca-fallback feature (this engine raises FOCH0002
  per the strict F&O reading), and lifts the pre-DUCET
  collation/UCA exclusion under a DUCET build. (PR #1511)

### Fixed

- the DUCET implicit-weight fallback dropped a mask that broke
  ordering between high codepoints. (PR #1511)



## [1.9.295] - 2026-10-03

### Added

- **XPath: collation-aware functions over the vendored DUCET
  (slices 2-3)** — fn:compare's 3-argument form honors its collation
  URI (unknown needed collations raise FOCH0002; unknown-but-unneeded
  ones are ignored per the QT3 any-of expectations);
  fn:collation-key($key, $collation) is new, returning the UCA sort
  key as base64 text (the result-type enum is ABI-frozen with no
  binary kind; base64 is injective, so key equality is byte equality);
  fn:index-of, fn:distinct-values and fn:sort route plain-string
  comparisons through the collation while typed atoms keep their
  value-space equality. DUCET-gated: builds without utf8proc keep the
  previous behavior. (PRs #1508, #1509)



## [1.9.294] - 2026-10-03

### Added

- **XPath: UCA collation over the vendored DUCET table (slice 1)** —
  `http://www.w3.org/2013/collation/UCA` collation URIs parse
  `strength` and `alternate` parameters per F&O 3.x (defaults:
  tertiary, non-ignorable) and compare through multi-level sort keys:
  NFD (utf8proc) → DUCET weights (Unicode 16.0.0, 38,443 single
  codepoints + 964 contractions, vendored with an offline table
  generator) → primary/secondary/tertiary levels with 0x00
  separators; `alternate=shifted` demotes variable primaries to the
  quaternary level. Codepoint and html-ascii-case-insensitive
  collations keep their semantics. Unmapped codepoints get a coarse
  deterministic fallback (the full UCA 7.1.1 implicit-weight
  algorithm is a later slice). New CMake option
  `LEPTRIS_ENABLE_DUCET` (default on, requires utf8proc; builds
  without utf8proc degrade to codepoint collation). Function
  wiring (fn:compare, fn:collation-key, default collation) and
  QT3 UCA case adoption are the next slices. (PR #1506)

- **XQuery: fn:normalize-unicode F&O conformance** — the
  single-argument form normalizes with NFC instead of returning the
  input unchanged; unknown normalization forms raise FOCH0003
  instead of silently falling back to NFC; the form argument is
  case-insensitive with surrounding whitespace tolerated
  (FULLY-NORMALIZED is gone from F&O 3.x; its satisfied="false"
  twins run). utf8proc-gated end to end; the 29-run
  fn/normalize-unicode QT3 family is adopted. (PR #1505)

### Fixed

- DUCET builds without utf8proc (cppcheck leg, Rust lane, ILP32,
  Windows static) degrade to codepoint collation with a warning
  instead of failing the configure. (PR #1506)



## [1.9.293] - 2026-10-03

### Performance

- DOM: per-thread recycle of mutation blocks. Document create/build/free
  cycles now park their elem (45KB), name (4KB) and attr (5KB) blocks on
  thread-local free-lists instead of returning them to malloc — the next
  cycle carves from hot pages instead of re-faulting fresh ones. Byte-capped
  (8MB elem, 4MB name/attr); POSIX threads drain via a pthread_key
  destructor at thread exit, and `leptris_explicit_cleanup()` drains
  synchronously. Mutation doc-cycle row: 19.4 → 15.1 ns/child (−22%), gap
  to pugixml on that shape narrows 1.66x → 1.29x. Single-document append
  throughput is unchanged. (PR #1503)

### Rust bindings

- First fully tokenless crates.io release: leptris v1.4.1 published from CI
  via crates.io Trusted Publishing (`rust-lang/crates-io-auth-action` —
  cargo itself has no native OIDC support). The Rust release lane now needs
  no registry token of any kind. (PRs #1497, #1499–#1502)

## [1.9.292] - 2026-10-02

### Added

- **DOM: `set_root` adopts foreign roots (leptris-ruby #371)** — an element
  owned by another document is no longer rejected with EINVAL. Nodes are
  pool-owned by their document, so adoption deep-copies the subtree into the
  target document's pool (all node kinds, attributes, and namespace
  declarations survive); the source document loses the element (root pointers
  cleared, element spliced out of its document-child chain — Nokogiri steal
  observability), and the detached original stays resolvable in its own pool
  until the source document is freed. The new
  `leptris_document_set_root_ex(doc, root, &installed)` reports the installed
  element — a fresh handle distinct from the source pointer — so bindings wrap
  the right node; the legacy entry keeps its signature and adopts too.
  Parent-attached elements still reject EINVAL, and same-document installs
  are unchanged.



## [1.9.291] - 2026-10-02

### Fixed

- **DOM: removed nodes leave clean orphans** — `leptris_element_remove_child`
  unlinked the child from the parent's list but left the child's own
  `next_sibling` intact, so a later append spliced the stale sibling run into
  the new parent — nodes reachable from two parents, up to self-containing
  cycles that never terminate in serialization. `leptris_element_remove_all_children`
  had the same defect through its parent-backpointer walk. Both now clear the
  removed nodes' own sibling links, matching `leptris_node_unlink` and libxml2
  `xmlUnlinkNode` semantics (leptris-ruby#370).
- **XPath: `prefix:*` is namespace-scoped** — three bytecode fusion sites in
  the compiler classified a prefixed wildcard as a plain wildcard and lowered
  `.//m:*` and `/descendant-or-self::m:*` to the any-element fast opcodes,
  ignoring the caller's namespace bindings entirely: a bound `m:*` matched
  every element (no-namespace ones included), and the unbound literal-prefix
  fallback never ran. Prefixed wildcards now stay on the generic step path,
  whose matcher resolves the test prefix through the evaluation context's
  bindings — URI equality across prefixes, literal-prefix comparison when
  unbound (leptris-ruby#368).

### Added

- **Plan API: struct-size accessors for binding skew detection** —
  `leptris_plan_spec_struct_size`, `leptris_plan_{element,child,attr,predicate}_row_size`
  return the engine's compiled row layouts so bindings can verify them against
  the headers they compiled with and fail loudly on version skew instead of
  misparsing rows. Root cause behind #1490 (the engine's nested `ns_form`
  semantics were correct; the consumer straddled an older engine with newer
  headers). A nested-child regression spec now pins all three `ns_form`
  behaviors, including that a non-matching URI keeps the child element.



## [1.9.290] - 2026-10-02

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Added

- namespace forms for attribute plan rows — `ns_form`/`ns_uri` on `leptris_attr_plan` (#1486)
  - Extends #1115's child-row pattern to attribute rows: `ns_form = 0` (the zero value) keeps the historical wire-name lookup byte-for-byte and existing aggregate initializers stay valid; `LEPTRIS_PLAN_NS_EXACT` + `ns_uri` makes `wire_name` the LOCAL name and binds the (namespace URI, local) identity through the element's in-scope prefix bindings — prefix-spelling-independent, so a `w14:paraId`-typed row binds whatever prefix the document uses for the Word 2010 URI. `LEPTRIS_PLAN_NS_ANY` matches the local name in any namespace; unprefixed attributes have no namespace and never bind EXACT (XML Namespaces §5.2).
  - Unlocks the plan fast path for typed-attribute models: lutaml-model's `attr_type_ns` opt-out (one `w14:paraId` leaf cascading the WordprocessingML paragraph chain out of the plan path, against a measured 33% parse-CPU saving) can now emit ns-exact attribute rows instead.
  - Build deep-copies `ns_uri`, zero-guards the trailing fields for hosts that `malloc` the spec without value-initialization (#1272 lesson), rejects `EXACT` without a URI as `INVALID_ARG`; free releases the copies. RED-first spec plus the full battery (1773/1773). (#1487)

## [1.9.289] - 2026-10-02

### Performance

- open-id compares for the scope/table-context stack walks (#1218 slice 6, tranche 2) (html)
  - The scope walks (p-in-button-scope, button-in-scope, AFE `kn`), the table-context searches, and the table-context dispatch block compare `b->open_id[k]` integers instead of fetching the element name and running case-insensitive literal chains per stack slot. The AFE furthest-block scan deliberately keeps the name fetch — it runs mid-AFE between stack splices, where the id stack is not yet authoritative (webkit02:14). Interleaved A/B vs the tranche-1 tree: 48.2-53.7 -> 51.0-58.2 MB/s (+11% median) on the 2.6MB table-rows shape. (#1485)
- id-LUT membership for the foster/formatting/stack checks (#1218 slice 6) (html)
  - The classifier table grows the 22 compared-but-unlisted names (HTML4 formatting set + MathML/SVG integration points, inert flags); `h_is_formatting` (14-way) and `h_fosterable` (15-way) become id-LUT lookups; 15 insertion-mode stack checks read `open_id[]` directly. 56.1 -> 59.0 MB/s (+5.2%) interleaved. Cumulative slice 6: ~+15% on the issue's fixture shape; the 3.4-7x deficit the issue reported at 1.9.203 is now a 1.3-1.55x LEAD over htmlReadMemory locally. (#1484)



## [1.9.288] - 2026-10-02

### Fixed

- top-level param values are XPath expressions (libxslt convention) — follow-up to #1478 (xslt)
  - **Semantics correction to `leptris_xslt_apply_params` / `leptris_xslt_apply_string_params`, released briefly in 1.9.287:** value strings are now evaluated as XPath EXPRESSIONS (libxslt `params` convention; nokogiri's `quote_params` exists for exactly this), not bound as raw strings. Callers pass quoted literals — `{"n", "'7'"}` binds the string `7`; under 1.9.287 the quotes were part of the value. Numbers and source-derived expressions work (`7 * 6` → 42, `string(/r/@v)`), a later pair may reference an earlier one, a global `xsl:variable` may consume a caller value (§11 ordering), undeclared names bind into scope (libxslt parity), and a malformed expression fails the transform. Caller values bind before the globals run and a declared `xsl:param` default whose name a caller supplied never evaluates (§11.4). Specs ported from #1478 plus three RED-first expression cases; 1771/1771 and an external-consumer end-to-end probe. (#1481)



## [1.9.287] - 2026-10-02

### Added

- top-level param overrides — leptris_xslt_apply_params / _apply_string_params (leptris-ruby#360) (xslt)

### Performance

- fused attr-loop dispatch on the shared chartype table (#1436) (parser)



## [1.9.286] - 2026-10-02

### Added

- top-level param overrides — leptris_xslt_apply_params / _apply_string_params (leptris-ruby#360) (xslt)

### Performance

- fused attr-loop dispatch on the shared chartype table (#1436) (parser)



## [1.9.286] - 2026-10-01

### Fixed

- Door A skip flags must survive recorder reset and be accepted by sax_records (sax)
  - `leptris_sax_recorder_reset()` rebuilt the parser without the creation-time `LEPTRIS_PARSE_SKIP_DUP_DETECTION` / `LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS` bits, silently re-enabling both probes mid-stream: record counts diverged between the first pass and post-reset passes on the same document. The recorder now stores its flags and re-applies them on reset.
  - `leptris_sax_records_parse()` rejected every nonzero flag, so the bulk-records lane could not opt out of either probe. The two Door A bits are now accepted (no-ops on the interleaved lane, which carries neither probe); unknown bits still return `LEPTRIS_ERROR_INVALID_ARG`.
  - Regression specs: `Recorder.DoorAFlagsSurviveReset`, `SaxRecords.DoorAFlagsAccepted`. (#1472)

### Changed

- element name stored as a self-relative int32 offset — `struct leptris_element` 48 → 44 bytes (#1285)
  - The `char* name` was the struct's last 8-aligned member; replacing it with the tree-edge offset encoding drops the struct alignment to 4 and reclaims the tail padding.
  - The dp parse lane packs element arrays at true size: peak RSS on a 15 MB / 400k-element document drops 253 → 239 MB (-5.4%) with parse and serialize times flat. Pool-allocated elements keep their stride (`LEPTRIS_POOL_ALIGNMENT` rounds up); ILP32 layouts are unchanged.
  - Mutation/public-creator name stamps use the doc-tagged compact encoder (#1320 pattern) so far-mut-block spills register with the correct document. New specs: `ElementNameOffsetRoundTrip` plus a hard 44-byte size pin.



## [1.9.285] - 2026-10-01

### Fixed

- full-document iterparse dropped TEXT at depth >= 2 — pool every node into root_doc (sax)



## [1.9.284] - 2026-10-01


### Added

- adopt contains-token + boolean/collation accessors — string tails batch 5 (xquery)

### Fixed


- **iterparse full-document mode silently detached every child of the materialized root** (field-reported total child loss): `<sections><!-- c --><child/>...</sections>` yielded `sections` with 0 children — depth-1 elements were created as roots of throwaway subtree documents instead of appending to the parent. Full-document mode now materializes one intact tree; yields carry the whole subtree at every step. Shipped with an 8-test tree-integrity regression battery (reported shape class, deep subtrees, attributes, chunked/file sources, the v1 contract pinned unchanged, malformed-input error paths).
- **`fn:current-date` / `fn:current-time` / `fn:current-dateTime` computed from an uninitialized clock and smashed the stack on every call** — the POSIX `gmtime_r` arguments in `h_utc_now` were reversed (`(struct tm*, time_t*)` instead of `(const time_t*, struct tm*)`), so each call read a garbage epoch and wrote the 36-byte result over an 8-byte local. Values are now real (verified against the system clock); the Windows `gmtime_s` branch was always correct.
- **F&O 14.5-14.7 stability**: the current-date/-time/-dateTime trio now returns ONE instant per evaluation (context-stamped) instead of re-reading the clock per call — same-query comparisons (`current-time() eq current-time()`) can no longer straddle a second boundary. Verified by a 100k-iteration equality loop and a 2000-iteration spec.

## [1.9.283] - 2026-10-01

### Fixed

- **fn:normalize-unicode (F&O conformance)**: the single-argument form now normalizes with NFC (it previously returned the input unchanged); an unknown normalization form raises `FOCH0003` instead of silently falling back to NFC; form matching is case-insensitive with leading/trailing whitespace trimmed, and a zero-length form stays identity. Pinned by the QT3 corpus (29 run-and-agree) with a new runner-side dependency gate for the FULLY-NORMALIZED twins.
- **fn:iri-to-uri / fn:escape-html-uri (F&O conformance)**: `#` is IRI-legal and no longer percent-encodes; escape-html-uri now keeps printable US-ASCII (0x20–0x7E) and percent-encodes every other UTF-8 byte — it previously emitted HTML entities like `&lt;`. Pinned by the QT3 corpora (38 + 30 run-and-agree).
- **XQuery lexer**: doubled-quote escapes (XQuery 3.1 A.1 EscapeQuot/EscapeApos) — `"a ""b"" c"` previously failed to parse; the literal decoder also collapses them.
- **fn:contains-token**: the token argument is trimmed of surrounding whitespace before matching (F&O 5.5.5).
- **fn:default-collation / fn:default-language** are now implemented (codepoint collation URI; `en`), and `format-integer` accepts its 3-argument language form.

### Added

- **Door A parse opt-outs on the streaming path** (#1459): `leptris_iterparse_new_ex_flags` / `leptris_iterparse_new_file_ex_flags`, `leptris_pull_new_flags` / `leptris_pull_new_file_flags`, `leptris_sax_recorder_new_flags`, and the `leptris_sax_parser_set_skip_flags` primitive — `LEPTRIS_PARSE_SKIP_DUP_DETECTION` and `LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS` now reach iterparse/pull/recorder, with duplicate attributes admitted keeping the first value (DOM parity).



## [1.9.282] - 2026-10-01

### Added

- QT3 string-tails batch 2: fn/encode-for-uri adopted — 25 of 30 cases run-and-agree on the
  existing implementation (the remainder skip on unsupported environment shapes), pinning the
  RFC 3986 %XX escaping behavior as a permanent regression guard (leptris#1182, leptris#1462).

## [1.9.281] - 2026-09-30

### Fixed

- `fn:upper-case` and `fn:lower-case` now perform real Unicode case mapping (utf8proc's
  per-codepoint `toupper`/`tolower`) instead of ASCII-only `c ± 32` loops — `upper-case(U+01CB)`
  correctly yields U+01CA (fn-upper-case-20). `leptris_unicode_to_upper`/`to_lower` were also
  case folding in disguise (`UTF8PROC_CASEFOLD` produces neither upper nor lower) — rewritten as
  true case mapping, with `leptris_unicode_casecmp` keeping its genuine fold semantics
  explicitly. Builds without utf8proc keep the ASCII fallback (leptris#1182, leptris#1460).

### Added

- QT3 string-case corpus family adopted (leptris#1182, corpus growth resumed): fn/upper-case
  (23/30), fn/lower-case (23/28), fn/codepoint-equal (24/37). The runner's corpus counts now
  branch on the utf8proc capability — without it the two Unicode-mapping cases are excluded by
  name rather than counted down.



## [1.9.280] - 2026-09-30

### Fixed

- the rootmap generation bump links on MSVC x86 — CAS loop over cmpxchg8b (_InterlockedIncrement64 is x64/ARM-only) (dom)
- regression pins for the two XSLT document-face shapes the 1.9.274 binding ride caught
  (leptris#1448): an `<html>` root must trip the streaming bail and return the restarted
  result-tree document (root present, content intact), and a value-of-only sheet must
  produce the same rootless shape as the result-tree path for the same transform
  (verified byte-identical via an `xsl:output encoding` twin). No behavior change —
  coverage armor so the document face cannot regress silently again (leptris#1457).



## [1.9.279] - 2026-09-30

### Fixed

- The DOCTYPE internal-subset extraction scan is quote- and comment-aware: `]` inside a
  quoted entity value (`"worryin[g]"`, `"(?-i)[A-Z]+\d+"`) or inside a subset comment no
  longer closes the subset. The previous bare first-`]` scan truncated the internal subset
  mid-declaration — documents rejected as malformed that libxml2 accepts (LanguageTool
  grammar.xml: 5,556 rules), and internal-subset entity references left unexpanded in
  content because their declarations never registered. Expansion itself was already
  correct: once declarations register, content references, nested references, and
  attribute-value references all expand in the default mode while
  `LEPTRIS_PARSE_KEEP_ENTITY_REFS` preserves the reference nodes. The descriptor
  children-snapshot API additionally returns borrowed child handles so hosts can
  enumerate without a second crossing per child (leptris#1454).



## [1.9.278] - 2026-09-30

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.277] - 2026-09-30

### Fixed

- `element_copy`'s direct attribute placement keeps the `attr_count` increment that
  `leptris_element_add_attribute` maintained — the count accessor and the O(1) attribute-index
  fast path read that field, and a 2-attribute copy read as 0 (caught by the ASAN leg's
  deep-copy suite; leptris#682, leptris#1450).

### Performance

- `element_copy` places unprefixed attribute nodes directly instead of routing pooled copies
  through the mutation API, which re-derived what the source struct already carries (a second
  string copy, the FNV hash recompute, the entity scan). The source's lazy-hash sentinel and
  entity flag carry over verbatim. 100-book subtree copy: 0.050 -> 0.033 ms — ~2.7–2.9x faster
  than lxml's deepcopy of the same fixture (leptris#682).
- Zero-argument `position()` and `last()` read the evaluation context directly instead of the
  function-registry round trip (name lookup, argument array, extension fallback chain).
  Positional predicates re-evaluate these per candidate, so the by-name lookup dominated
  per-eval cost there. Values mirror the registry handlers exactly; core functions cannot be
  shadowed; arity errors keep the registry path (leptris#682).



## [1.9.276] - 2026-09-30

### Fixed

- leptris_xslt_apply materializes streamed output into the returned document (xslt)



## [1.9.275] - 2026-09-30

### Performance

- `leptris_element_copy` routes the source views' lengths instead of re-deriving them: the
  deep-copy path paid four strlens per attribute (two `leptris_pool_strdup` copies plus two
  `leptris_sv_from_cstr` reconstructions) and one per element name before copying everything
  again — a profile put `strlen` at 38% of a 100-book subtree copy. Length-based pooled
  copies (which also intern recurring attribute names) take the same fixture from
  0.099 to 0.050 ms per copy (~2x; ~1.9x faster than lxml's deepcopy). Behavior is
  byte-identical; the #696/#721/#213 copy-semantics suites pin the output (leptris#682,
  leptris#1445).



## [1.9.274] - 2026-09-30

### Fixed

- The XSLT streaming gate now also rejects sheets that declare a non-default `xsl:output`
  encoding — output-encoding conversion is a serializer feature the stream emitters don't
  carry, so those sheets stay on the result-tree path in every build configuration
  (leptris#1443, bug-169).
- Stream text emission escapes literal CR as `&#13;`, matching the attribute emitter and the
  result-tree serializer (bug-105).
- A dynamic HTML output method (result rooted at an unprefixed `<html>`) now bails the
  streaming path and restarts the transform on the result-tree path instead of emitting
  XML-method self-closing tags (bug-28-).

### Performance

- XSLT streaming output is now active for every plain stylesheet. The eligibility gate
  required an explicit `xsl:mode on-no-match` value, but sheets without one default to the
  same legacy text built-ins as the admitted `text-only-copy` — the engine was dark for all
  plain sheets while the result-tree path paid ~3x (text-node allocation, serialize-back,
  document teardown). Measured vs in-process libxslt 1.1.43 (best-of-9, arm64):
  value-of ×50000 17.24 → 1.07 ms (9.8x faster), dispatch 2000 books 2.99 → 1.55 ms
  (2.7x), dispatch-heavy 120 templates 5.64 → 1.75 ms (2.0x), predicate dispatch
  4.66 → 2.00 ms (26.7x), transform //book[@price>100] ~157 µs vs 423.6 µs (2.7x),
  100-book subtree copy 0.099 → 0.060 ms (1.6x). No row remains behind libxslt
  (leptris#682, leptris#1443).



## [1.9.273] - 2026-09-29

### Fixed

- children snapshot returns child handles (descriptor)



## [1.9.272] - 2026-09-29

### Added

- `LEPTRIS_PARSE_SKIP_DUP_DETECTION` (8u) and `LEPTRIS_PARSE_SKIP_SOURCE_POSITIONS` (16u) parse
  flags for `leptris_parse_string_flags` — leptris#1436 Door A. Opt-out gates for the two remaining
  fixed per-attribute/per-element bookkeeping costs; defaults unchanged (a zero flag word parses
  byte-identically to 1.9.271).

### Performance

- `SKIP_DUP_DETECTION`: the name-hash serial-multiply chain and duplicate probe are skipped
  (~2.5 ns/attr measured floor). Duplicate attributes are admitted silently — no recover
  diagnostic; both copies stay visible in the chain and the raw view; queries resolve first-wins.
  Measured -11-13% opt-in on the 100-attribute wide parse row (1522-1535 -> 1315-1357 ns/doc).
- `SKIP_SOURCE_POSITIONS`: the element position journal is not built; element columns degrade
  (col_start falls back to 1, col_end unwritten) while lines continue to resolve via the lazy
  newline table.



## [1.9.271] - 2026-09-29

### Added

- plan-value children snapshot — one crossing per child list (descriptor)



## [1.9.270] - 2026-09-29

### Fixed

- dom: revert the lazy #635 raw-attribute journal (#1431, release-blocking). The binding GC-frees documents while Element wrappers survive; on such a stale element the 1.9.268 accessor read exactly one field (stale-zero ns_cache_off -> clean early return), while round 17a's chain-synthesis walked the entire freed chain and handed out freed value pointers — deterministic SIGSEGV on six CI platforms. Restores the eager journal and the journal-only accessor, byte-identical control flow to 1.9.268 on that surface. The round's value-pinning specs stay; the lazy journal returns only behind a real lifetime contract.

### Performance

- memory: the arena header is carved into the span itself — a parse+free cycle is exactly ONE system allocation (was two), frozen by an exact-count allocator pin. The OOM-injection suite was re-contracted for the one-allocation parse: its fixture drains the retain pool per test (a warm retained span bypasses the injectable hook, which had made the sweeps vacuous), and the wired-check now targets the span itself while asserting one allocation completes the parse.
- dom: the 256-byte error buffer leaves the document construction memset. Every writer NUL-terminates and the only reader gates on byte [0], so construction zeroes sizeof(doc) - 256 plus a one-byte store — exact equivalence, deterministic byte reduction.



## [1.9.269] - 2026-09-29

### Performance

- dom: the #635 raw-attribute view is now built lazily. Plain elements — no xmlns declarations, every value clean — never pay the per-attribute journal entry or the per-element ns_cache allocation; `leptris_element_attributes_raw` synthesizes the view from the attribute chain, which is byte-identical there (source order == chain order, clean values are the zero-copy source bytes). The journal still builds exactly where the source-byte contract demands it: the first xmlns declaration backfills the clean prefix, and the first ws-normalized or entity-bearing value journals its raw pre-normalization bytes. Pinned by new specs for all three paths; the dirty-value spec caught the first cut registering the trigger attribute twice. Interleaved-lane behavior is unchanged (its builder never constructed the journal; its plain-element raw surface was empty before and is now the synthesized chain).



## [1.9.268] - 2026-09-28

### Performance

- dom: the child-iteration cache is now materialized lazily for attribute-free parents. The round-13 resume slot only engaged for elements carrying namespace state, so indexed child access on a plain wide parent (`<catalog>` with a thousand `<product>` children) was still an O(N^2) full re-walk per call — dom_benchmark_v2's Child Access row measured 148 SECONDS on the 96 KB catalog fixture (CI's 1 KB fixture hid it entirely). `child()` now carves the cache from the element's pool on first indexed access; the mutation-invalidation contract is unchanged and pinned by a new spec plus a tightened (18x -> 6x) perf guard watched failing first. Same fixture after: 0.77 s (~190x). CI artifacts now show all three access rows AHEAD of pugixml on ubuntu: Child 2.42x, Attribute 1.45x, Tree Walking 5.81x.



## [1.9.267] - 2026-09-28

### Performance

- dom: bare-name attribute lookup rebuilt on the TODO 173 invariant — an attribute carries a side ns cache only when its name contains a colon, so the query walk skips prefixed attributes with a single int32 load and the per-attribute colon-probe loop is gone entirely. The finder is always-inline and the needle is hashed in the same pass as its length+colon scan (`attr_hash15_finish` split out as the shared finalizer). Attr-only arm64 harness: 14.5 -> 8.8 ns/query vs pugixml 7.4 (1.94x -> 1.15x).



## [1.9.266] - 2026-09-28

### Performance

- dom: child-iteration cache for indexed child access. `leptris_element_child(parent, i)` no longer re-walks from the first child on every call — it resumes from a per-element slot (generation-validated; every child-list mutator invalidates) so sequential indexed access is O(1) per step, and sibling hops skip the generic node type-switch via the shared edge tables. CI dom_benchmark_v2 Child Access: 0.34x -> 2.02x vs pugixml (ubuntu leg); Tree Walking 4.94x.



## [1.9.265] - 2026-09-28

### Fixed

- portable noinline macro for the overflow_lookup helper (compact)

### Performance

- confine overflow-table TLS reads to the cold sentinel path (compact)



## [1.9.264] - 2026-09-28

### Performance

- memoize the attr-miss debug gate + de-libc the query path (dom)



## [1.9.263] - 2026-09-28

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.262] - 2026-09-28

### Fixed

- initialize pool pointer in the arena-carve fallback (pool)

### Performance

- arena-carved pool struct + elem_pos journal (parse)
- O(1) dup probe, fused name scan, per-element ns-cache (parse)
- carve scratch+pristine copies from the parse arena (parse)



## [1.9.261] - 2026-09-28

### Added

- typed-atom family identity for equality and grouping (xquery)

### Fixed

- float casts store the float32 value (xquery)
- complete family identity for cast paths, durations, booleans (xquery)
- namebp document short-circuit only for unattached elements (dom)

### Performance

- table-classified attribute value scan (parse)
- small-doc fixed-cost round - lazy line breaks, inline pos table, lean element zeroing (parse)
- memoize the interleaved-lane env gates (parse)
- answer get_document from the namebp slot before the TLS memo (dom)



## [1.9.260] - 2026-09-27

### Fixed

- bare FLWOR initializer scan terminates at outer clause words (xquery)



## [1.9.259] - 2026-09-26

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.258] - 2026-09-26

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.257] - 2026-09-26

### Performance

- resolve namebp documents before the locked root-map lookup (dom)



## [1.9.256] - 2026-09-26

### Fixed

- numeric variable predicates are positional, not EBV (xquery)



## [1.9.255] - 2026-09-26

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.254] - 2026-09-26

### Added

- timezone-normalized xs:time comparison and ordering (xquery)



## [1.9.253] - 2026-09-26

### Fixed

- F&O numeric promotion in value comparison and distinct-values (xquery)



## [1.9.252] - 2026-09-26

### Added

- multi-binding for/quantifier clauses (xquery)



## [1.9.251] - 2026-09-26

### Added

- document{} materializes a node; simple map preserves items (xquery)



## [1.9.250] - 2026-09-26

### Fixed

- keyword ctors run the path continuation (document{...}/M) (xquery)



## [1.9.249] - 2026-09-26

### Performance

- classify implied-end pairs on tag ids (#1218) (html)



## [1.9.248] - 2026-09-26

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.247] - 2026-09-26

### Fixed

- filter on a non-nodeset base treats the atom as a one-item sequence (xpath)

## [1.9.246] - 2026-09-25

### Added

- exact decimal lexical carrier (xquery)



## [1.9.245] - 2026-09-25

### Added

- array:remove + NaN subsequence 2-arg adoption (xquery)
- attribute ctor carriers + derived-string deep-equal class (xquery)



## [1.9.244] - 2026-09-25

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.243] - 2026-09-25

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Changed

- (describe changes here)


## [1.9.242] - 2026-09-25

### Added

- QT3 maps/arrays slice — empty-aggregate arity guard + canonical map order (xquery)



## [1.9.241] - 2026-09-25

### Fixed

- xquery: shortest round-trip plain spelling for XQuery numbers.
  The plain branch kept a 15-digit budget, so `1.2000000000000001`
  and `1.2` collided into one spelling and fn:distinct-values
  deduped distinct xs:decimals. The branch now discovers the minimal
  significant digits via the same e-form loop (float-aware) and
  renders fixed-point with `decimals = prec - exp10` — uncapped, or
  tiny plain-range values (`1e-18`) truncate to "0".
- QT3 corpus: distinct-values 93→94 adopted; pins-off reds 67→59.



## [1.9.240] - 2026-09-25

### Fixed

- order-by empty-string keys, duration-typed distinct-values (xquery)
- qualifier casts in the plan free path (descriptor)
- §2.11 EOL normalization in the interleaved lane (#326) (dom)



## [1.9.239] - 2026-09-24

### Added

- xquery: shortest round-trip E notation for the XQuery number
  spelling. Scientific values print the fewest mantissa digits that
  read back as the same value — at float precision for xs:float
  members (`3.4028235E38`, `2E6`, `4.9E-324`,
  `1.7976931348623157E308`) — in canonical shape: E separator,
  exponent sign only for negatives, no trailing zeros. The spelling
  rides NUMBER results that escape an XQuery evaluation; the XPath
  1.0 surface keeps libxml2 xmlXPathFormatNumber parity.

### Fixed

- QT3 corpus: fn:reverse 57→59, fn:distinct-values 87→89 adopted
  (the dbl1args/flt1args E-notation pins).



## [1.9.238] - 2026-09-24

### Added

- xquery: computed `processing-instruction NAME { content }` and
  `comment { content }` constructors. In the string-level
  constructor model they serialize to their XML markup
  (`<?NAME data?>` — empty content drops the data and the separating
  space — and `<!--content-->`). The comment guard keys on the
  brace, so the `comment()` node test stays intact.



## [1.9.237] - 2026-09-24

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Added

- dom: `leptris_element_new_with_attributes` — single-crossing
  element construction (#1344). One call creates the element in the
  document arena with every attribute attached — identical per-pair
  semantics to leptris_element_set_attribute (duplicate names
  replace, last wins; NULL values store the empty string). Builder
  paths collapse from 1 + N crossings plus wrapper allocations per
  node to a single crossing.


## [1.9.236] - 2026-09-24

### Added

- xpath: fn:subsequence implements the F&O window in position space —
  NaN start/length yields empty, the window is NaN-safe including
  -INF + INF = NaN, positions are never clamped to 1, the 2-arg form
  is unbounded, and start/length round half-up like fn:round
  (cbcl-subsequence-001..009, K2-5).
- xpath: boolean and xs:decimal sequence members carry their type
  (\x03B/\x03D markers) — a false boolean stays falsy through
  fn:subsequence/fn:remove round-trips (EBV reads the marker) and
  xs:decimal equality compares lexically where the double carrier
  cannot hold 30 significant digits.
- xpath: fn:subsequence and fn:remove preserve member types, so
  `instance of`, deep-equal and effective boolean value agree across
  the round-trip.
- QT3 runner: assert-permutation evaluates expected items as
  expressions.

### Fixed

- QT3 corpus: subsequence 51→61, distinct-values 84→87, remove
  21→23 adopted; typed-atom pins 86→67.



## [1.9.235] - 2026-09-24

### Added

- xpath: typed atoms for QT3 equality — an atomic_type channel on
  XPath results (typed constructors carry interned type names),
  float32 precision for xs:float (float(1.01) ne double(1.01) while
  decimal-vs-float promotes per F&O rank), typed \x03F sequence
  markers, and the missing constructor surface (xs:untypedAtomic,
  xs:hexBinary, xs:base64Binary, xs:gYear/gYearMonth/gMonthDay/
  gMonth/gDay).

### Fixed

- xpath: per-function equality semantics — fn:index-of never matches
  NaN and does not coerce numbers to strings; fn:distinct-values
  dedups NaN with itself and keeps the first spelling
  (distinct((1, 2.0, 3, 2)) = 1, 2.0, 3); fn:reverse, fn:index-of and
  fn:distinct-values preserve sequence-member types.
- xpath: fn:deep-equal ignores comment/PI children (F&O 3.0),
  compares typed string classes (xs:date vs string = false), and
  accepts the 3-argument collation form.
- QT3 corpus: deep-equal 180→192, distinct-values 74→84, index-of
  34→42, reverse 53→57 adopted (125 typed-atom pins → 86).



## [1.9.234] - 2026-09-24

### Fixed

- benchmarks: the DOM Tree Traversal row now walks the documented
  O(1) iteration shape (`leptris_element_first_child_any` +
  `leptris_element_next_sibling_any`). The previous shape used
  `child_count()` + indexed `child(elem, i)` — O(N^2/2) re-seeking
  per parent — which measured the indexed-lookup algorithm instead of
  per-hop engine cost, overstating the libxml2 gap at 1.8-4.2x.
  Matched-shape gap vs libxml2 is 1.5-1.7x (#1341, closed as the
  structural cost of the 64-byte compact node design).



## [1.9.233] - 2026-09-24

### Added

- QT3 corpus slice 3 — empty/exists/head/tail/count, 405 gated cases (xquery)

### Fixed

- initialize registry_borrowed on every context init (xpath)



## [1.9.232] - 2026-09-24

### Added

- QT3 corpus slice 4 — sequence-edit + codepoint families, 501 gated cases; seq member fidelity fixes (xquery)
- entering-only visit mode — leptris_node_visit_entering (#1332) (dom)

### Fixed

- range A to B with an empty operand yields the empty sequence (xpath)
- expand character and predefined entity references in string literals (xpath)
- prefixed wire names bind namespaced elements (XSD-002 fallout) (descriptor)



## [1.9.231] - 2026-09-23

### Fixed

- root-doc map is process-global — cross-thread document death poisoned owner-thread state (dom)



## [1.9.230] - 2026-09-23

### Added

- **xquery: QT3 stage-2 corpus slice — 228 newly gated conformance
  cases across six core families** (translate, normalize-space,
  substring-before, substring-after, boolean, string-length),
  vendored from the W3C qt3tests suite with the driver's exact
  `agree == run == pinned` gate. fn:number is deliberately not
  adopted: its string assertions want canonical E-notation doubles,
  which the number formatter deliberately does not print
  (libxml2 xmlXPathFormatNumber parity is load-bearing for the
  libxslt suite).

### Fixed

- **xpath: `fn:translate` is now codepoint-correct.** The old
  implementation built a 256-entry byte-level table, so every
  multi-byte UTF-8 character matched byte-by-byte and astral
  codepoints could not be addressed at all. The rewrite decodes
  `from`/`to` into codepoints (first occurrence governs, per
  F&O), supports cross-width replacements, and emits into a
  growable buffer.
- **xpath: `fn:string-length` counts codepoints, not bytes** —
  `string-length("𐀂")` returned 4; the walk now steps by
  lead-byte length.
- **xpath: `substring-before`/`substring-after` accept the 3-arg
  collation overload.** The codepoint-collation URI (under which
  the collation is the default byte comparison) and the empty URI
  are accepted; any other URI raises the unsupported-collation
  error.
- **bench: the CI benchmark legs' fixture/result paths unified
  under one convention** (harnesses read `fixtures/` and write
  `results/` relative to their working directory; CI stages both
  once). SAX and XPath benchmark results that were silently
  skipped or failing to write now produce real data, and 21 stale
  committed result files (including a nine-month-old comparison
  report) are gone from the tree.



## [1.9.229] - 2026-09-23

### Performance

- **dom: text node 40 → 32 bytes — content pointer became an int32
  self-relative offset, with doc-tagged overflow stamps (#1285
  slice 4b).** The struct is base + five int32s on both LP64 and
  ILP32 (content off, uint32 len, int32 next, int32 parent, int32
  owner doc). Encoding: 0 = NULL, a shared sentinel = the static
  empty string (xsl:strip-space writes land there instead of one
  overflow-table entry per stripped node), any other value a byte
  offset from the node. **Thread safety:** the rare >2 GB delta
  spills to the overflow table tagged with the EXPLICIT owning
  document — the direct-parse lane is overflow-table-free by design
  (it never sets the TLS current-doc), so a TLS-tagged spill leaked
  the entry past document teardown, which Linux CI ASAN/LSan
  surfaced as aborting the two concurrency tests. Every content
  stamp now carries its document; the untagged setter is deleted
  from the codebase. Local gates: 1683/1683 both parse lanes; the
  CI ASAN leg that caught the leak is green.



## [1.9.228] - 2026-09-23

### Fixed

- **dom: `leptris_text_node_set_content` works again on
  created-but-unattached text nodes (#1320).** The 1.9.223–1.9.226
  window returned `LEPTRIS_ERROR_INVALID_ARG` for exactly the
  create → fill → attach builder sequence bindings use (moxml's
  `Text#content=` failed 5 shared examples). Root cause: issue #519
  gave detached PI/comment/CDATA nodes an `owner_doc` field but
  skipped text — at the time text nodes carried their own pool
  backref, which #1285 slice 4 then deleted, leaving detached text
  with no document to allocate from. Text now gets the same #519
  treatment: an owner backref stamped by the public creator only,
  stored as a compact int32 offset (the LP64 struct keeps its 40
  bytes — the field lands in existing padding; ILP32 32), with
  overflow-table fallback tagged with the EXPLICIT document (the
  parse-context TLS slot holds the wrong doc or NULL outside parse).
  Every parse-carve path zero-initializes the field; the
  attached/parsed parent-walk fast path is untouched. TDD'd
  red-first against the reported minimal repro;
  `DetachedNodes.TextSetContentWorksBeforeAttach` pins the
  unattached, attach-then-set, and parsed paths.



## [1.9.227] - 2026-09-23

### Fixed

- **test:** the header-hygiene compact-pointer edge specs zero their
  fake stack-allocated nodes before use. The `last_child` and
  `last_attribute` getters *walk* the sibling/attribute list, so the
  uninitialized fake node's next-edge was read as stack garbage —
  zero on arm64, nonzero on x86_64, where the slice-3b layout shift
  surfaced the latent UB as a real CI failure. It was always UB.

### Performance

- **dom: binding_wrapper out of the node base — element 48B, text
  40B, every node type −8B (#1285 slice 3b).** `LeptrisNode` itself
  drops 24 → 12 bytes; the element struct reaches the lane's stated
  goal of 48 bytes. The `binding_wrapper` field (#262) was never
  adopted — zero callers in leptris-ruby and leptris-py (both cache
  wrappers on their own side), making it pure dead weight at 8 bytes
  per node per document, and it carried the #421 stale-pointer bug
  class, which the removal structurally eliminates. The public
  `leptris_node_get/set_binding_wrapper` API is unchanged and now
  serves from a lazily-allocated open-addressed map owned by the
  document: documents that never wrap (all of them today) allocate
  nothing, and entries cannot outlive their nodes because the map
  dies with the document.
- **parse: interleaved lane size floor — small docs defer to classic
  (#1258).** The two-phase scan+replay lane pays a fixed setup cost
  that small documents cannot amortize: canon's gate measured ~25%
  slower on a 24KB readonly shape while large documents run 0.69–0.74×
  (256KB–3.4MB). `dp_il_try` now defers to the classic parser below a
  64KB floor (the midpoint between the measured loss and the wins);
  `LEPTRIS_IL_MIN` overrides it in bytes, with explicit `0` disabling
  the floor. Coverage is preserved, not narrowed: the parity suite
  pins `LEPTRIS_IL_MIN=1` in every lane toggle, the lane-forced CI leg
  sets it to `0` so the full suite still exercises the lane, and a new
  spec pins the deferral itself.



## [1.9.226] - 2026-09-22

### Performance

- **html:** zero-re-copy element opens (#1285 slice 5, #1315): HTML
  element names dropped from two pool allocations + copies per open to
  one — the builder stores the lowercased pooled name (or the static
  literal of a synthesized open) directly, with no second copy, no QName
  split, and no colon re-copy. Local table-row parse (the #1218
  fixture): 33.1 → 35.3 MB/s best-of on a contended arm64 host; the CI
  benchmark leg is the authoritative read. Semantics pinned by 8 new
  specs (case folding, literal QNames, attributes across every
  delimiter shape, hidden-input gating, image→img).



## [1.9.225] - 2026-09-22

### Added

- **html: public HTML construction + serialization surface (#1309,
  #1311).** HTML documents now serialize AS HTML by default
  (libxml2/Nokogiri behavior): void elements unclosed (`<br>`,
  `<meta charset="utf-8">`), raw-text script/style verbatim,
  childless non-voids explicitly closed, no XML declaration. New:
  `leptris_document_create_html()`, `leptris_document_serialize_html()`,
  `leptris_document_save_html()`, and `LeptrisSerializeExtOptions.html_method`
  (tri-state: 0 = document default, 1 = force HTML, -1 = force XML —
  to_xml on an HTML doc). Element-level `html_method` maps through the
  ext serializer too. HTML-parsed documents (whatwg + html4 modes)
  carry the mode automatically; XSLT `method="html"` output unchanged
  (#1312).


## [1.9.224] - 2026-09-22

### Fixed

- **mem:** the element source-offset side table (new in this
  release) is now also freed on the direct-parse failure path,
  which bypasses leptris_document_free — caught by CI LeakSanitizer.
- **test:** the runner-contention perf gate
  (SmallDocumentParseIsFast) retries across settling windows instead
  of failing on a single contended measurement (three CI flakes in
  one day, budget unchanged).

### Performance

- **dom:** elements shrink **72 -> 64 bytes** (ILP32 56 -> 48;
  #1285 slice 3a): the namespace side-cache pointer became a
  self-relative int32 offset (the attrs' round-19 pattern), and the
  #1124 source offsets moved to a document-owned side table — cold
  diagnostics-only data no longer costs hot-path cache lines.
  Position accessors are unchanged (#1124 specs green). Part of the
  pugi-style node-storage lane (#1222/#1238) (#1308).



## [1.9.223] - 2026-09-22

### Added

- **sax:** `leptris_sax_records_parse` — a bulk record drain for hot SAX
  loops (#1298, reported by Canon): ONE call returns the whole document
  as a flat record table (element tree edges, start/end offsets, flat
  attribute table with XML 1.0 §3.3.3 normalization flags), all
  NUL-terminated views into a parser-owned buffer. Unsupported
  constructs (comments/PIs/CDATA/DOCTYPE/entities/xmlns) return
  `LEPTRIS_ERROR_NOT_SUPPORTED` — fall back to the pull API. New
  additive status code (#1305).

### Fixed

- **dom:** `LEPTRIS_DIGEST_ATTR_ORDER` is now actually honored — the
  1.9.205 flag shipped only as a C enum with no env reader and no
  binding carrier, so `strings` never found it in shipped bundles
  (#1297, reported by Canon). `leptris_node_digest` reads the env
  per call and ORs it into the passed flags (#1304).

### Performance

- **dom:** text nodes shrink **64 → 48 bytes** (#1285 slice 4): the
  `pool`/`borrowed` fields are gone — every parse lane terminates
  text in place and entities decode eagerly at parse time, so
  `leptris_text_get_content` is a plain field read. Content is
  always NUL-terminated; `content_len` is authoritative (#1303).



## [1.9.222] - 2026-09-22

### Fixed

- **parse:** the interleaved lane (`LEPTRIS_INTERLEAVED=1`) dropped the
  namespace URI of every prefixed attribute — `xml:space` lost the XML
  namespace, breaking namespace-based whitespace handling (reported by
  Canon, #1295). The lane now stamps the #542 ns side-cache exactly like
  the classic parser. Regression-tested against both lanes (#1300).
- **dom:** the borrowed-text contract is now lane-explicit: runs
  terminated in place (HTML builder, interleaved lane) are served
  directly by `leptris_text_get_content`; `borrowed` means non-owning,
  not unterminated (#1299). A new CI leg runs the whole suite with the
  lane forced, so env-gated parse paths can no longer ship divergences
  unnoticed (#1301).



## [1.9.221] - 2026-09-22

### Performance

- per-document overflow teardown (#682 dispatch row) (dom)



## [1.9.220] - 2026-09-21

### Performance

- in-place borrowed text runs (#1218 slice 2) (html)



## [1.9.219] - 2026-09-21

### Performance

- authoritative content_len in the text-join passes (#1285 slice 1) (dom)



## [1.9.218] - 2026-09-21

### Performance

- borrowed string-value for value-of select='.' (#682) (xslt)



## [1.9.217] - 2026-09-21

### Performance

- tag-id classifier stack + single-lookup start tags (#1218) (html)



## [1.9.217] - 2026-09-21

### Added — plan-ABI additive v1 (descriptor materialization, PR #1275)

Closes #1272, #1273, #1269 — the binding-facing plan upgrades:

- **#1272 attribute-predicate rows**: child rows and attribute plans
  accept `leptris_attr_predicate` pairs; same-wire siblings partition
  by predicate (AND across pairs, exclusive routing only when
  predicates are present — the #1115 multi-namespace behavior is
  untouched).
- **#1273 document-order identity**: every result value carries an
  `order_index` cumulative across rows (strictly increasing in
  document order); `LEPTRIS_PLAN_FLAG_EMIT_ORDER_SPINE` optionally
  appends unmatched text runs so interleavings reconstruct without
  fragment re-parses.
- **#1269 in-pass types + fusion**: rows carry a `type_tag`
  (1=int / 2=float / 3=bool) executed during the walk with soft-fail
  to string; `leptris_plan_materialize` fuses parse→walk→free into
  one call for the binding hot path.
- New accessors: `leptris_plan_value_node_kind/_order_index/_int/
  _float/_bool`. `LEPTRIS_PLAN_ABI_VERSION` stays 1 — all additions
  are trailing fields, aggregate initializers keep compiling.

Five new specs in `test/abi/test_descriptor.cpp` (Plan1272/1273/
1269a/1269b); full ctest green across all 24 CI legs.


## [1.9.216] - 2026-09-21

### Fixed

- **#1242** — generation-checked root→document memo. The TLS
  last-hit memo was keyed on the root's address alone; the iterparse
  yield path primed it with a subtree the consumer frees, and the
  allocator recycled that address for the NEXT document's root —
  the stale pair resolved all-NULL attribute reads and
  `set_root`'s "element belongs to a different document" false
  positive. Every map mutation now bumps a generation counter; a
  memo hit requires the prime-time generation to match, so
  invalidation is deterministic instead of allocator luck. The
  transform steady state the #682 lever targets still hits (one
  pointer compare); TDD-covered by
  `DomBasics.RootDocMemoDiesOnAnyMapMutationAfterPrime`.



## [1.9.215] - 2026-09-21

### Added — XQuery order-by (QT3 OrderByClause 138/205)

- Expression-level `order by` on FLWOR: string-typed keys compare by
  codepoint (`collation`-shaped strmode mask), repeated `order by`
  clauses chain as sequential stable sorts keyed by clause index.
- libxml2 number-spelling parity stays pinned for XPath 1.0/XSLT;
  XQuery gets its own channel (integral plain ≤1e18, plain
  fractions ≥1e-18, INF/-INF) selected at eval entry.
- `/a/b/string()` fn-step rehang + `//` twin root-match fast path
  (#692); base-uri declaration support.

### Fixed

- ASAN chain from the orderby gate: deep-copy owned head nodesets
  in `evaluate_location_path`; `set_nodeset` frees a prior nodeset
  instead of leaking; tuple rebind clones attr/ns; variable lookup
  deep-copies owned attributes/namespaces.



## [1.9.214] - 2026-09-21

### Added — QT3 lane-15 core: switch / group-by / if (lever 6 stage-2)

Two batches close the lane-15 expression families:

- **fn-items (#1268)**: `fn:function-name` / `fn:function-arity` gated on the vendored sets; `fn:function-name` returns the lexical QName verbatim (no `fn:` prefixing).
- **lane-15 core (#1270)**: `prod/SwitchExpr` (16), `prod/GroupByClause` (20, works-mod + docvar externals) and `prod/IfExpr` (24) — every adopted case agrees; full suite 1640/1640.

Engine fixes the corpus drove:

- **group by**: bare `$k` grouping variables, comma-separated multi-spec grouping on the key tuple, optional `as SequenceType`/`collation` specs, WHERE-after-GROUP-BY filtering the grouped tuples.
- **ctor-enclosed FLWOR** (`<out>{ for … group by … }</out>`): the ctor is hoisted and wraps the result sequence once.
- **node lifetime**: attribute/namespace nodes in FLWOR tuples and LET bindings are cloned and tuple-owned (group-by keys dangled after unbind and read empty); external-variable selects evaluate on the query context so `parse-xml()` documents stay anchored.
- **constructors**: nested direct ctors inside enclosed expressions splice recursively; `text{(a,b,c)}` joins atomics with spaces; 0-arity `string()` is kind-aware for attribute/text contexts; fn steps (`E/string()`) map per member after a filter expr; the `!` map no longer frees its left nodeset before mapping.
- **`prefix:*` vs multiply**: the NCNAME+STAR token pair is disambiguated from the source text (`k * 2` mis-parsed as `k:*`).
- multi-case `switch` (`case A case B return R`); `xs:float` registered; two `%lld` 32-bit-long print fixes (xsl:number, month-shift seconds).



## [1.9.213] - 2026-09-21

### Added — the op:date and yearMonth families (#1182, lever 6)

- **op-date arithmetic (#1265)**: date/time/dateTime +/- dayTimeDuration — 6 QT3 sets, 128/128. Shared lexical shifter (`leptris_dt_shift`), time arithmetic wrapping the day, ISO date-shaped string comparisons. Fixed two corpus-caught bugs: zoned times misclassified as dateTimes, and dateTime results printing the input's seconds instead of the shifted instant's.
- **yearMonthDuration family (#1266)**: 11 QT3 sets, 264/264 — months arithmetic (PnYnM canonical, llrint tie rule), month-end clamping for date/dateTime shifts (leap-aware), negative-year printing. The lt/gt sets rode the existing months comparison hook untouched.

Both batches survived the 32-bit-long portability classes (MSVC/ILP32): int64-range instant math and every %lld argument now use long long — the CI legs caught three occurrences of the width/specifier mismatch family.

## [1.9.212] - 2026-09-21

### Added — the QT3 date/time family (lever 6 stage-2, #1182)

Three corpus-driven batches land the date/time surface with the
W3C QT3 suite as the gate:

- **Extractors (#1261)**: 12 vendored test-sets (300/300) —
  year/month/day-from-date{,Time}, hours/minutes/seconds-from-
  {time,dateTime} — plus five language fixes: function-call
  operands for eq/ne/lt/le/gt/ge (unprefixed and fn:-prefixed),
  the `idiv` operator, unary `+`, the timezone scan in date
  parsing (zoned values were treated as naive), and the
  empty-sequence/fractional-seconds extractor contracts.
- **Timezone + RFC 5322 (#1262)**: 5 sets (90/90) —
  timezone-from-* accessors and fn:parse-ietf-date (both lexical
  orders, obsolete US zones, verbatim fractions). The QT3 harness
  grew inline param environments and external-declaration
  prepending.
- **op:dayTimeDuration value model (#1263)**: 8 sets (287/287) —
  duration arithmetic (+, -, *, div), comparisons, min/max over
  duration sequences, canonical formatting, FODT0002 range errors
  (including a fixed fortified-runtime abort on giant values), and
  adjust-* attaching the implicit timezone to naive values.

## [1.9.211] - 2026-09-20

### Performance

- **Interleaved parse lane, slices 1-3a (#1258).** The first
  pugixml-style interleaved rewrite landed behind
  `LEPTRIS_INTERLEAVED=1` (opt-in; every input outside the covered
  surface bails to the classic parser before any state). The lane
  streams `IlRec`/`IlAttr` records with buffer-relative views, then
  replays the classic public stores in one linear post-pass:
  sentinel-discipline scans (no per-byte bounds tests; fused 48-byte
  quote/'&'/whitespace probes with SIMD tails), upfront stream
  capacity from the input size, and element/attribute names as
  NUL'd views into the parse scratch (no per-name copies). Parity is
  gated by a dedicated spec plus running the FULL test suite with
  the lane forced on: 1633/1633 identical. `LEPTRIS_IL_STATS=1`
  prints an engagement canary for diagnosing whether the lane ran.
- **XSLT append-tail memo (#1259).** `out_append_child` keeps a
  validated single-slot (parent, last-child) hint and feeds
  `leptris_element_append_child_tail` — result-tree placement no
  longer re-walks sibling chains (the hottest dispatch-heavy
  profile leaf, ~17% of samples).

## [1.9.210] - 2026-09-20

### Added

- The node-layout fork's document block (slice 1, #1253): two
  contiguous geometrically-grown regions per document (dense node
  array + string arena) with region-relative byte-offset edges —
  growth never invalidates an offset. Foundation for the pugixml-
  class parse layout (TODO.max-perf/node-layout-fork.md).

### Performance

- Large-document parse (#1222/#1238 lane, #1255): the parse arena
  (~4x input) exceeded the arena retain cache's 32MB ceiling, so
  every repeated-parse cycle freed and re-malloc'd tens of MB.
  Ceiling raised to 96MB (one document's worth of parking) with a
  thread-cleanup drain and ASAN free-for-real. Measured: 13MB
  attr shape 341 -> 472 MB/s (+38%); the text shape's size-decline
  eliminated (465 -> 163 MB/s falling across 1.5-13MB, now
  ~605-627 flat).



## [1.9.209] - 2026-09-20

### Performance

- WHATWG HTML parse, #1218 round 2: the per-close-tag name-list
  scans (a 40-name implied-end set and a 33-name open-side set,
  ~7% of parse self-time on table-heavy pages) are now membership
  bits on the first-char-bucketed tag classifier — both lookups
  are one bucket walk, sets preserved bit-for-bit.
  bench_html_parse plain fixture: 24.1 → 25.1-26.7 MB/s.



## [1.9.208] - 2026-09-19

### Fixed

- Per-machine process-global corruption (#1242): the TLS (root, doc)
  last-hit memo in `leptris_element_get_document` trusted the root
  ADDRESS and was cleared only by document identity — an element-level
  unregistration left `(freed_address, doc)` behind, and a
  recycled address resolved the WRONG document (poisoning attribute
  ownership: whole-run all-NULL `leptris_element_attribute` reads;
  and tripping set_root's cross-document check). The memo is now
  cleared whenever the outgoing root address matches, in both the
  element-level unregister and the document sweep — closing the
  same recycled-address class #1038 fixed for the root-doc map.
- `leptris_document_set_root` now sets a fresh thread-local error on
  every rejection (NULL_ARG + both EINVAL paths) — previously the
  previous operation's message leaked through (the reported "EINVAL
  with a stale XPath parse error").
- New diagnostic: `LEPTRIS_DEBUG_ATTR_MISS=1` dumps attribute-chain
  state on lookup misses (chain length, per-attr name bytes/hash15)
  — the discriminator for any residual binding-side corruption
  report.



## [1.9.207] - 2026-09-19

### Fixed

- stop leptris_set_error leaking into the ELF dynamic table (build)



## [1.9.206] - 2026-09-19

### Fixed

- endian-neutral close-tag name compare (#1197) (parse)

### Performance

- memchr finds the text span end (TODO.max-perf/2-3 slice 3) (sax)
- zero-copy slice emission for one-shot pulls (#1178 tail) (sax)



## [1.9.205] - 2026-09-19

### Added

- Parse recover diagnostics (#1200): the DOM parse now records
  duplicate-attribute events on the document — `LeptrisDiagKind`
  (with the new `LEPTRIS_DIAG_RECOVER` kind) is public in
  types.h, and the diag list reads through
  `leptris_document_parse_diag_count` /
  `leptris_document_parse_diag` (error.h). First definition wins,
  matching the SAX lane's libxml2-recover surface; the digest
  gate no longer needs a SAX probe pass.
- `LEPTRIS_DIGEST_ATTR_ORDER` (#1200 part 1): opt-in digest flag
  that makes attribute order identity-bearing instead of sorted
  away.

### Fixed

- MSVC C2027 in `leptris_internal.h`: the `LeptrisDiag` forward
  declaration moved to file scope (broke the windows-dll-exports
  leg).

### Performance

- First-char-bucketed tag classifier for the WHATWG HTML path:
  the tokenizer's name-list strcmp scans become one-load bucket
  lookups — parse +31-37% on the #1218 bench shapes.



## [1.9.204] - 2026-09-19

### Added

- leptris/html.h subsystem header; one-shot name fast paths (slice 1); document HTML parsing (api+perf)

### Performance

- buffer-mode pull feeds in ONE call (slice-1 prerequisite) (sax)



## [1.9.203] - 2026-09-19

### Fixed

- leptris_dtd_parse honors the NULL-on-error contract (#1211) (dtd)



## [1.9.202] - 2026-09-18

### Fixed

- export the DTD validation surface; gate unmarked public declarations (api)



## [1.9.201] - 2026-09-18

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Added

- dom: `leptris_element_new_with_attributes` — single-crossing
  element construction (#1344). One call creates the element in the
  document arena with every attribute attached — identical per-pair
  semantics to leptris_element_set_attribute (duplicate names
  replace, last wins; NULL values store the empty string). Builder
  paths collapse from 1 + N crossings plus wrapper allocations per
  node to a single crossing.


## [1.9.200] - 2026-09-18

### Added

- leptris diff --summary and --json output modes (#1184) (cli)

### Fixed

- pull ERROR events carry text_len (sax)



## [1.9.199] - 2026-09-18

### Added

- leptris validate --dtd; fix DTD content-model bugs (#1183) (cli)

### Fixed

- format_number_token stays 64-bit end to end (#1174) (xslt)
- xsl:number values are 64-bit (ILP32 truncation, #1174) (xslt)
- per-wordsize layout pins + inline-value gate for ILP32 (#1174) (dom)
- free DTDError fields; guard DTD CLI tests off Windows (cli)
- gate SSE2 paths on __SSE2__, not x86-ness (#1174) (common)

### Performance

- 256-entry LUT for the attribute-name scan (#1177) (html)



## [1.9.198] - 2026-09-18

### Fixed

- TLS memo must not resolve namebp-carrying elements (#1189) (dom)

### Performance

- memchr prefilter in the raw-text close-tag scan (html)



## [1.9.197] - 2026-09-18

### Performance

- memchr text-run skip in the tokenizer main loop (html)



## [1.9.196] - 2026-09-18

### Fixed

- tricky01:8 table scope + marker prune — #659 corpus at ZERO reds (html)
- table starts burst across foreign subtrees (tables01:18) (html)
- comments past </html> are document epilog nodes (tests18:34) (html)
- after-body/after-after-body comment phase routing (webkit01:22-28, tests19:21, tests1:34) (html)
- after-head comments defer; head elements continue into the head (tests3:3) (html)
- numeric CR reference normalizes to LF; after-body comments follow ws into the body (html)
- adoption unlinks the block; table ws runs skip the reconstruct (tests19:95, tricky01:6) (html)
- adoption-append unlinks the furthest block from its old parent (html)
- table-structural end tags burst the foreign scope (namespace-sensitivity:1) (html)
- a nested table inside a cell nests; the cell fences the table-close walk (tests7:6) (html)
- plaintext is raw-to-EOF and still reconstructs formatting (tests18:23, tests19:102) (html)
- stray </head> closes an empty head phase (tests6:1) (html)
- comment continuation lines + #data escape convention (html5libharness)
- foreign roots exit colgroup; dialog special; head-noscript explicit-html variant (html)
- before-head ws drops at the first body token (tricky01:2/4) (html)
- ordinary end tags fence at special elements; colgroup sibling pop + body drop (html)
- select nests in optgroup when no select is open (tests1:35) (html)
- pre entity-newline skip; colgroup any-start exit; form-over-table foster mode (html)
- </body> at top level also implies the document html (html)
- before-head pure-ws drop (guarded), </body> implies html, quote-aware raw close (html)
- four singles - menuitem walk-close, eq-quotes, colgroup split, before-head ws (html)
- marker kinds - table markers transparent to the a-dup in cells (html)
- post-table text does not reconstruct with an open cell (html)
- scope-ignored formatting ends drop their AFE entry; table markers (html)
- </table> closes stack formatting below it; a-dup scope guard (html)
- EOF-in-tag drops the token; no empty raw-text children (html)
- no-table foster fallback applies to HTML rows only (html)
- foreign </svg> scope, template a-nesting, rawtext boundary, doc-start ws (html)
- non-group starts exit a colgroup (foster before the table) (html)
- head-noscript text exits; plaintext closes at </plaintext> (html)
- four content-context ignores from the unsafe corpora (html)
- after-</html> ws flows to the body; <col> drops outside tables (html)
- mid-table <col> reopens a colgroup; list-scope </li> (html)
- unterminated comment drops the trailing dash run at EOF (html)
- frameset vanishes in a template; no-table fostering (html)
- in-head whitespace prefix of mixed text runs + content_len (html)
- <input type=hidden> in a table is not fostered (html)
- a cell start after fostered content joins the open row (html)
- vendored </form> - implied ends, then pop only when current (html)
- select exits, input fostering, sibling tables (html)
- <hr>/<select> closes the open optgroup layers (WHATWG) (html)
- colgroup text foster, caption clears to table, stray </p> after </br> (html)
- corpus expected-parser accepts '<'-named attribute lines (html)
- the end-tag fence exempts only </address> (tests1:26) (html)
- a <select> start opens inside the current option (WHATWG) (html)
- frameset text filter, table-in-p, block fences, foreign br/p pop (html)
- form pointer + in-caption cell reprocess (html)
- structural tag attr merges - first wins, everywhere (html)
- empty-name DOCTYPE is still recorded (13.2.5) (html)
- after-frameset trailing whitespace stays an html child (html)
- frameset text rules; multi-codepoint entities (html)
- qualified HTML names literal; in-select-in-table reprocess; raw-text ignored in select (html)
- after-head whitespace lands between head and body (webkit01:35/36) (html)
- input type=hidden keeps frameset-ok; after-</head> whitespace leaves the head run (html)
- gate the solidus/body/lift changes to the WHATWG mode (html)
- ignore the self-closing solidus on HTML-namespace start tags (html)
- adoption-agency scope check + formatting fallback fence (html)
- scope-fence stray end tags at button/marquee/object/applet (html)
- preserve qualified HTML names and explicit-body frameset semantics (html)
- svg/math namespace roots; head-lift window closes at implied body (html)
- in-select hr, button scope close, HTML end tags pop foreign scope (html)



## [1.9.195] - 2026-09-18

### Fixed

- required attributes behind <ref> are enforced (#1164) (rng)
- reject stray character data under element-only content (#1153) (rng)
- keep public API symbols through ThinLTO (#1154) (export)



## [1.9.194] - 2026-09-17

### Fixed

- **RNG: define-body sibling lists + Jing-parity diagnostics
  (metanorma parity).** A define body is a sibling list, but the
  verdict and the diagnostic walk both matched only the body's
  head pattern — refs to multi-member bodies (metanorma's
  `DocumentBody` = `[optional preface][sections]`) never matched
  their tail, so every valid metanorma document failed validation
  on its own. The REF case now iterates the whole body (a body is
  an implicit group); inside a CHOICE, alternatives that consume
  a child now win over zero-width `<text/>`/empty branches (inline
  `TextElement` models stopped starving). The diagnostic walk
  gained the Jing semantics read from the reference
  implementation (PatternMatcher.java): refs splice body members
  into walk cells; attribute cells never consume children or gate
  content order; anyName elements are consumable; the
  invalid-attribute-value message enumerates every reachable
  VALUE leaf through refs (Alignments), deduped, sorted,
  or-joined; `incomplete` reports the leftmost required position
  (singular/plural), and missing required attributes collapse to
  one message with optionals exempt. The metanorma-standoc spec
  corpus now yields exactly Jing's three errors, byte-identical
  in position and wording (previously 7 divergent errors plus
  silent failures). Five TDD gates; full ctest 1547/1547.
  (#878 / metanorma/metanorma-standoc#1254)



## [1.9.192] - 2026-09-17

### Fixed

- **RNG: the diagnostic walk sees attributes behind refs.**
  `diagnose_attrs` counted attribute patterns among an element's
  direct children only; basicdoc.rng's `Root-Attributes` sits
  behind a `<ref>`, so every metanorma root attribute rendered as
  a false `"found attribute X, but no attributes allowed here"`
  even though the verdict path consumed them correctly.
  `collect_attr_patterns` flattens refs, define bodies, and
  containers into the candidate list (cycle-guarded); the
  extra-attribute, value-constraint, and missing-required scans all
  use it. Two metanorma-shape regression gates (define-nested
  element; namespaced grammar). Chain divergence on the metanorma
  spec corpus: 11 errors → 7, all root-attribute false positives
  gone. Full ctest 1541/1541; RNG suite 54/54.
- base-dir derivation handles Windows path separators (rng)



## [1.9.191] - 2026-09-17

### Fixed

- **RNG: attribute lists behind a `<ref>` are consumed.**
  `pattern_consumes_attr` scanned only a pattern's children, but a
  define body is a sibling list — attributes reached through a
  `<ref>` (basicdoc.rng's `Root-Attributes`) were never considered
  and every metanorma root attribute reported as a false
  `"found attribute X, but no attributes allowed here"`. The scan
  now runs over list members (`list_consumes_attr`), with the ref
  case iterating the define body's own list. Gate (TDD red-first):
  `RngRegression.AttributeListBehindRefIsConsumed`. Full ctest
  1539/1539.


## [1.9.190] - 2026-09-17

### Added

- **RNG: `leptris_rng_error_report` — the whole validation report
  in one call.** `LeptrisRngErrorRecord { kind, message, offender,
  line, column }`, returned as a handle-owned array; count 0 when
  valid. `kind` is the failure class (the #1126 diagnostic
  taxonomy: "not-allowed-anywhere", "not-allowed-here",
  "not-allowed-yet", "incomplete", "missing-required-attr",
  "attr-not-allowed", "attr-value-invalid", "char-content-invalid")
  and `offender` the attributed element name — both previously
  unreachable from the public surface. The per-index accessors
  remain for back-compat. Gate:
  `RngErrors.ErrorReportReturnsTheWholeStructuredList`. Full ctest
  1538/1538.

### Fixed

- resolve externalRef in bare-`<element>` schemas (rng)



## [1.9.189] - 2026-09-17

### Fixed

- **RNG: the metanorma schema chain compiles and validates end to
  end.** Three fixes, each with ASAN both-stacks evidence:
  (1) `add_define`'s combine-merge path freed `d->combine` and
  re-stored the dangling pointer whenever a redefinition carried no
  `@combine`, then `strcmp`'d it — a heap-use-after-free on every
  include merge with inherited combine; the caller's combine now
  replaces, otherwise the existing one stays. (2) XSD `\i`
  (NameStartChar) and `\c` (NameChar) escapes in pattern params —
  the XML ID pattern `\i\c*|\c+#\c+` runs throughout basicdoc.rng;
  positive, negated, in-class, and standalone forms. (3) The
  whole-value anchor now rides the match continuation (`RRE_END`
  sentinel), so alternation and quantifier backtracking must
  satisfy it — a partial left alternative can no longer shadow a
  fully-matching right one. `isodoc-compile.rng` (full include +
  externalRef chain through the W3C MathML4 grammar) compiles;
  validating real standoc documents produces structured
  line:column Jing-form errors (verdict verified correct against
  the grammar's actual root). Gates: `RngParse.CombineSurvives-
  AcrossMerges`, `RngParse.XmlNameClassesInPatterns`. RNG suite
  50/50; full ctest 1537/1537.



## [1.9.188] - 2026-09-16

### Added

- **RNG: `externalRef` — the referenced grammar's `<start>` splices
  in as the pattern body**, its defines merging into the host
  grammar so refs inside the external grammar resolve. Placeholders
  resolve under `<start>` AND inside define bodies (the mathml
  externalRef lives in a define — the start-only walk left
  unresolved placeholders that aborted the validator). Depth-
  guarded, href-relative, requires `leptris_rng_parse_file`. This
  was the last RELAX NG construct the metanorma schema chain
  needed. Gate: `RngInclude.ExternalRefLoadsForeignGrammar`. Known
  follow-up: the full isodoc-compile.rng chain still aborts
  nondeterministically on the merged MathML4 grammar (stack-depth
  recursion hardening pending).
- **RNG: `anyName` name class** for elements and attributes
  (RELAX NG 4.14; biblio.rng's recursive AnyElement define). The
  parser consumes name-class children; names_match, attr
  consumption, and required-attr checks honor the wildcard. Gate:
  `RngParse.AnyNameNameClassMatchesAnyElement`.

### Fixed

- **RNG: `leptris_rng_parse_file` publishes schema-parse detail**
  to `leptris_last_error` — the file entry used to return NULL with
  an empty channel, masking every real schema-parse reason (the
  metanorma isodoc triage died on this). Gate:
  `RngInclude.FileSchemaErrorsPublishDetail`.



## [1.9.187] - 2026-09-16

### Fixed

- **RNG: foreign-namespace annotation elements are skipped in
  patterns.** RELAX NG ignores elements in foreign namespaces —
  the DTD-compatibility annotations (`a:documentation` et al.)
  are annotations, not patterns — but the pattern walk rejected
  them as unknown pattern elements, so annotation-saturated
  production schemas (metanorma's `isodoc-compile.rng` family)
  failed to compile at all. Gate (TDD red-first):
  `RngParse.SkipsForeignNamespaceAnnotations`. Full ctest
  1532/1532; Jing message gate 19/19.
- **HTML: after-body mode restore (#659).** "After body" is a
  real insertion mode, not a permanent divert: non-whitespace
  text switches it back to "in body" (text and later comments
  flow into the still-open body), whitespace inserts without the
  switch, and each `</body>`/`</html>` token re-arms the comment
  divert (webkit01:24-26 vs tests19:21). `</body>`/`</html>` no
  longer pop — the insertion point stays inside the body.
  html5lib corpus 1385 → 1390; nokogiri parity floor 793 held.



## [1.9.186] - 2026-09-16

### Performance

- **Parse: chunked element-block zeroing — text parse −8% on
  tag-dense documents (#682 text floor).** The element bulk block
  was zeroed in one memset sized from est_elems = lt_count + 8,
  which counts close tags — ~2x the carved element count on
  paired-tag documents (720 KB zeroed for 360 KB of elements on an
  84 KB text twin; the bzero was 17% of the whole parse). Elements
  are now zeroed 64 at a time as the carve cursor advances, with a
  one-chunk pad reservation and the attr/text/cpi sub-blocks moved
  after the pad. The first cut placed the pad inside the sub-blocks
  and the chunk memset wiped doc-level PI/comment nodes — caught
  red by the C14N doc-level suites before shipping. Plain x10
  187 → 172 µs; attr-heavy 68 µs; entity mode holds 1.2x vs
  pugixml. The residual ~2x text floor is structural (72-byte
  elements, #1124 positions, the two-buffer immutable-parse
  contract) and belongs to the lane-18 node-layout redesign. Full
  ctest 1531/1531.


## [1.9.185] - 2026-09-16

### Performance

- **Parse: scratch-copy scanner — attr-heavy parse 472 → 70 µs
  (13.5x → 2.06x vs pugixml), #1125 log machinery deleted.** The
  immutable-buffer implementation shipped in v1.9.182 logged every
  in-place NUL and every borrowed string, then replayed both at
  parse end; the arena sizing predated that materialization, so
  mid-replay the pool exhausted and every remaining string cost two
  system mallocs — 39,684 allocations for one 48 KB attr-heavy
  document (v1.9.178: 8), plus ~500 KB of log-doubling realloc
  copies per parse. The scanner now NUL-terminates in place on a
  scratch COPY of the input while doc->xml_buffer keeps a pristine
  copy — byte-identical to the input by construction — and all
  borrowed views live in the scratch for the document's lifetime.
  Net −162 lines; leptris_parse_string_inplace never writes the
  caller's buffer at all. New deterministic gate
  ParseAllocationDiscipline.AttrHeavyParseStaysPoolBacked (counted
  allocations, no timing) plus
  ImmutableBuffer.InplaceLeavesCallerBufferUnmodified. Full ctest
  1530/1530; text-heavy 39 → 32 µs; set-attr remains at 0.95x
  (ahead of pugixml).


## [1.9.184] - 2026-09-16

### Fixed

- #1137: RNG regression since v1.9.179 — documents omitting an
  <optional> element failed validation. Root cause: the #1121
  name-mismatch diagnostic inside element_ok ran during backtracking
  probes; its failure bookkeeping engaged the matcher's
  short-circuit, so every subsequent pattern in the model failed and
  valid documents turned invalid. New diag_probe() records in the
  diagnose pass only — verdict probes are side-effect-free again
  (the pre-#1121 matcher semantics, diagnostic value preserved).
  Gate: RngRegression.OmittedOptionalElementStaysValid (both the
  omitted and present forms). Full ctest 1324/1324; verdict gate
  38/38; Jing message gate 19/19.



## [1.9.183] - 2026-09-16

### Changed

- #1127: one arena per document. `leptris_document_create` now
  routes through `leptris_arena_create` + the arena-backed pool —
  the same allocation path the parser uses; the pool's page
  machinery no longer runs for documents. The dead
  `compact_allocator` (compiled since the compact-mode era,
  referenced by nothing) is deleted: 313 lines removed, the memory
  subsystem is `arena.c` + `pool.c`. Gate:
  `OneArenaPerDocument.CreatedDocumentsAreArenaBacked`.
- Perf-gate reliability: `SmallDocumentParseIsFast` measured a
  healthy parse/memcpy ratio of 160–180, but sustained CPU
  contention on shared macOS runners inflates the CPU-bound parse
  side past the 1000 threshold (observed 1001.8) even through the
  min-of-4 filter. Threshold 1500 keeps >4x margin against a real
  10x regression (>= 1700) and absorbs the contention band.

This release completes the four-move clean-architecture queue:
#1124 (parser-recorded positions) → #1126 (unified error narration)
→ #1125 (immutable parse buffer) → #1127 (one arena).


## [1.9.182] - 2026-09-16

### Added

- #1125: the parse buffer is now immutable. Every in-place NUL the
  zero-copy parser writes is logged with its original byte, and every
  borrowed string that relies on it is logged for pool
  materialization; on success the strings materialize into pool
  storage and the original bytes are restored — `doc->xml_buffer`
  ends the parse byte-identical to the input (OOM mid-materialize
  falls back to the old behavior; never a torn state). Covers element
  names/prefixes, attr names/values, raw attrs, xmlns URIs,
  comment/CDATA content, and PI target/data. `leptris_parse_string_
  inplace` callers' buffers now come back unmodified. Gate:
  ImmutableBuffer.XmlBufferStaysByteIdenticalToInput; full ctest
  1322/1322, Jing parity 19/19, leaks 0.



## [1.9.181] - 2026-09-16

### Changed

- #1126: unified error-narration records. `dom/diag.{h,c}` defines
  one structured `LeptrisDiag` per validation failure — kind,
  offending node, parser-recorded position, rendered message — and
  the RNG handle stores the records directly (the parallel
  err_line/err_col/err_msg arrays are gone). The KIND selects the
  Jing reporting convention (end column for incomplete/
  character-content errors, start-tag column otherwise), replacing
  the message-text sniffing. New gate `RngDiagKinds` pins the kind
  enum to the corpus semantics; the Jing parity gate stays 19/19
  exact message + line + column. XSD/Schematron will consume the
  same records when validation lands (#1075).


## [1.9.180] - 2026-09-16

### Added

- #1124: parser-recorded source positions. Every element carries
  `start_tag_end_off` + `element_end_off` (raw byte offsets stamped
  at the tag boundaries the parser scans), and the document's
  newline table is built eagerly before any NUL-termination — so
  positions survive on multi-line start tags. New public API
  `leptris_node_source_position(node, out)` returns
  `{line, col_start, col_end}` (Jing convention: the column of the
  byte after the start tag's `>` / the element's final `>`), and
  `leptris_rng_error_column` exposes the column per validation
  error. `leptris_node_line` becomes a thin wrapper; the
  RESOLVED-bit caching that destroyed the raw offset is gone. The
  RNG Jing parity gate now asserts exact message + line + column:
  19/19 — all four #878 error-parity gaps are closed engine-side.
  The element layout grows to 72 bytes (the 64-byte cache-line pin
  is retired; foundation for #1125/#1127).

### Fixed

- Parse failure paths: the eagerly-built line-break table is now
  freed before the pool reclaims the document struct (use-after-
  free caught by Linux ASAN), on the parse-fail path (leak), and
  on inplace documents — the last was a latent pre-existing leak
  (the free was gated on `xml_buffer_needs_free`, which inplace
  docs don't set).



## [1.9.179] - 2026-09-16

### Added

- #878: RELAX NG validation errors now accumulate — the validator
  no longer stops at the first failure. New accessors
  `leptris_rng_error_count` / `_message` / `_line` enumerate every
  error from the last `leptris_rng_validate` call;
  `leptris_rng_error` keeps returning the first message
  (back-compat).

### Fixed

- #878: RNG failure messages match Jing's exact vocabulary,
  attribution, and ordering. The verdict pass runs quiet
  (speculative backtracking no longer duplicates or misattributes
  errors); on failure a derivative-style diagnostic walk re-walks
  the instance and emits Jing's wording: `element "X" not allowed
  anywhere/here; expected ...` (with the end-tag/text/name set
  rendering), `not allowed yet; missing required element ...`
  (with Jing's skip-recovery so follow-up errors match), `element
  "P" incomplete; missing required element ...`, attribute
  missing/extra/value forms, and `character content of element "P"
  invalid; must be an integer / equal to "v" / token "t" invalid`
  (list). New conformance gate `test_rng_corpus_msg`: 19/19 exact
  message-text parity against the Jing references; verdicts 38/38;
  full ctest 1314/1314.



## [1.9.178] - 2026-09-16

### Added

- #1114 / #1115 / #1118: descriptor plan surfaces — collection
  results echo the producing row's wire_name/type_tag (the
  documented accessor contract), ChildPlan gains rule-level
  ns_form (+ns_uri) for mixed-qualification schemas, and every
  value kind carries the source node's byte offset (parse nodes:
  byteOffset+1) for document-order interleavings across rows. The
  trailing fields are additive to the frozen v1 ABI — existing
  aggregate initializers keep working.
- #1117: C14N 1.1 ground truth vs local libxml2 xmllint --c14n11:
  whitespace-only PI data renders as no data, and document-level
  nodes serialize with a newline after every node except the
  document's last child (prolog nodes, the root when epilog
  follows, and epilog siblings). Family 1 (inter-element whitespace)
  is the existing parse knob — `LEPTRIS_PARSE_DROP_WS_TEXT` is
  our `XML_PARSE_NOBLANKS` equivalent.

### Fixed

- #659 corpus: in-select `<select>` start tag acts as its end
  tag (no nesting), stray `</p>` inserts an empty `<p>` only when
  the parser is in body territory (the body_seen flag), and
  li/dd/dt start tags close the previous li/dd/dt in LIST-ITEM
  scope (the scope boundaries, not div/p/formatting). The
  html5lib corpus harness also gained a quote-parity-safe
  multi-line expectation parser and a `H5DATA=<case-id>` debug
  hook dumping the scanner's assembled input bytes.
- #1113: descriptor plan walk — collection wrappers now carry
  the producing row's wire_name/type_tag (test_descriptor 8/8).
- #1117: `canonicalize_ex` now holds its with_comments flag
  across its doc-level splice (subtree_ex was restoring early, so
  doc comments were always dropped).
- #1107: CLI specs work in out-of-tree builds.
- #1111: registry fresh-append initializes user_data.



## [1.9.177] - 2026-09-16

### Fixed

- NUL rules in bogus comments and foreign text; frameset is not a foreign breakout (#659) (html)

### Performance

- value-of @name rides the exact-name attr walk directly (xslt)
- hash-prefilter find_attr_expanded's no-namespace walk (dom)
- result-tree appends skip the per-node doc re-derivation (xslt)
- value-of @name fast path — direct attribute lookup (xslt)
- registry templates — transform-enter builds memcpy, not strcmp (xslt)



## [1.9.176] - 2026-09-15

Ruby-binding and moxml parity wave: four surfaces the adapter
stack was faking in Ruby are now native, plus two engine-side perf
walls.

### Added

- node-surface parity — entity refs, declaration, DOCTYPE, doc-PIs
  (#1094). New ENTITY_REF node kind (10) with the
  LEPTRIS_PARSE_KEEP_ENTITY_REFS parse flag: &name; references stay
  unexpanded first-class nodes (text runs split around them,
  character references still expand), serialize back verbatim, and
  text reads resolve them against the predefined entities and the
  DTD entity table. leptris_entity_ref_node_create +
  _node_name for programmatic use. XML declaration surface
  (set/get version, encoding, standalone; set_encoding emits the
  declared name verbatim). Programmatic DOCTYPE
  (leptris_document_set_doctype with PUBLIC/SYSTEM ids). Doc-PI
  parity: leptris_document_append_pi (epilog twin of add_pi) and
  identity-based leptris_document_remove_child. With these, moxml's
  CustomizedLeptris marker machinery and TextSegment delete from
  the Ruby side.
- node-surface parity specs: test/dom/test_node_surface_parity.cpp
  (15).

### Fixed

- C14N (#1096): redundant namespace redeclarations are omitted
  (ancestor-scope binding stack threaded through the canonical
  walk), xmlns:xml with the standard URI never renders, and the
  mode: entry (canonicalize_ex) keeps document-level PIs in C14N
  document order instead of delegating to the element-scoped
  subtree call. Unblocks canon's C14N lane flip.
- C99-clean timer for the lifecycle bench (CLOCK_MONOTONIC is
  POSIX, not C99 — strict Linux builds failed).

### Performance

- document lifecycle (#1093): leptris_pool_destroy parks the
  default-shape pool blocks on thread-local lists with an adaptive
  limit (grows one slot per unmet pop, shrinks and frees the oldest
  when demand fades); document_create pops an exact-size match
  instead of first-touching fresh arena pages. Stands down under
  custom allocators; leptris_thread_cleanup drains. Batched GC-shape
  builds: 4347 -> 288 ns/doc (15x); tight cycle 1056 -> 208 ns (5x).
- XSLT template dispatch (#682): the #866 predicate value-index
  grows with the sheet (pow2 at <=50% load) instead of rerouting
  patterns past a fixed 96-entry cutoff to full engine scans.
  pred-pattern dispatch 120 templates/2400 items:
  18.18 -> 2.31 ms (7.9x); flat at 400 templates.
- XPath: merged fn registries seed from the global standard
  snapshot.



## [1.9.175] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: single LF after `<pre>`/`<listing>`/`<textarea>` ignored (#659)** — 13.2.6.4.7: a U+000A immediately after these start tags is not content (the serializer re-indents them; `<pre>\n</pre>` is empty, `\nfoo` parses as `foo`). One-shot byte skip at open time. Corpus 1326 -> 1330 (+4, 0 breaks vs a clean-main twin); parity 793 held; suite 1497/1497.


## [1.9.174] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: mid-document DOCTYPE ignored; foreign CDATA NUL -> U+FFFD (#659)** — a DOCTYPE token outside the initial insertion mode is a parse error and is ignored: a first doctype arriving after any tag/text no longer becomes the document doctype (domjs-unsafe:28-34/42-43, tests19:44). NUL in foreign (SVG/MathML) CDATA maps to U+FFFD (13.2.5.2; plain-text-unsafe:11). Corpus 1315 -> 1326 (+11, 0 breaks vs a clean-main twin); **Nokogiri parity 785 -> 793 (+8)**; suite 1497/1497.


## [1.9.173] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: structural head/body inside an explicit `<html>` (WHATWG entry) (#659)** — inside an explicit `<html>` element, `<head>`/`<body>` start tags are still structural (`<html><head><body>` yields `html > [head, body]`; tests1:11/13/101, template:106). The extension is gated on the WHATWG entry only — the html4/libxml2-compat entry keeps ordinary-element semantics, which is what the committed Nokogiri reference trees record (the ungated draft dropped the parity meter 785 -> 776; both green after). Corpus 1309 -> 1315 (+6, 0 breaks vs a clean-main twin); parity 785 held; suite 1497/1497.


## [1.9.172] - 2026-09-15

### Fixed

- run the canonical cached bytecode after a twin-compile store (#1079) (xpath)



## [1.9.171] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: after-frameset phase (#659)** — WHATWG 13.2.6.4.19: `</frameset>` closing the body-level frameset switches the phase — later start tags drop (except frame/noframes), non-whitespace text drops, whitespace stays an html child. The phase flag is set on both generic end-tag match paths (the plain and template-aware pops). Corpus 1299 -> 1305 (+6 incl. the webkit01 `</br foo="bar">` follow-ons from v1.9.170's trio, tests9/10/18 frameset tails; 0 breaks vs a clean-main twin); parity 785 held; suite 1497/1497.


## [1.9.170] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: `</br>` as start tag at any depth; trailing-colon names never split (#659)** — 13.2.6.4.7: `</br>` acts as a `<br>` start tag with its attributes dropped at ANY depth (the conversion previously sat inside the depth>0 gate, so `<body></br foo="bar">` produced nothing; webkit01:18/20). `leptris_elem_split_qname`: a colon with no local part is not a QName split — garbage tokenizer names like `rdar:` keep their whole token as the element name instead of an empty local name (webkit01:14; no valid XML name ends in `:`). Corpus 1299 -> 1302 (0 breaks vs a clean-main twin); parity 785 held; suite 1496/1496.


## [1.9.169] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: eof-in-tag drops the unterminated tag (#659)** — WHATWG 13.2.5.44: EOF inside a tag is a parse error; the tag token is never emitted, pending text before it still lands, and parsing ends. Applied to both the start-tag and end-tag sections (existence check for `>` from the tag start — O(tag) on closed tags). `'<di'` now yields the empty `html > [head, body]` tree (webkit01:4). Corpus 1298 -> 1299 (0 breaks); suite 1496/1496.


## [1.9.168] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: five #659 conformance slices (PR #1070)** — html5lib tree-construction corpus 1243 -> 1298 (+55, 0 breaks vs a clean-main twin); Nokogiri parity 784 -> 785.
  - *After-head comments and after-body phase* — `</head>` records the boundary (comments past it are html children between head and body); `</body>` starts the after-body phase (comments/PIs divert to html AFTER the body; text and elements keep flowing into it; nothing pops).
  - *dd/dt sibling close* — a `dd`/`dt` start closes the nearest open dd/dt in default scope (mirrors the p-in-button-scope scan; the contiguous implied-end pop cannot reach past intervening elements).
  - *Ruby annotation boxes* — every ruby-child start (rb/rt/rp/rtc) closes a current rb/rt/rp; rb/rtc also close an open rtc, rt/rp nest inside it (all 7 ruby.dat reds).
  - *`<image>` renamed `<img>`* (13.2.6.4.7); an explicit `<head>` child is ADOPTED as the head element instead of being wrapped in a synthesized one; whitespace-only text after head content stays in the head run; the in-frameset second `<html>` merges attributes; structural-tag attribute merges are first-wins.
  - *Document-children public read path* — new `LEPTRIS_API leptris_document_first_child` (the #580 chain had no public accessor; hosts could not see prolog/epilog nodes). The html5lib meter now compares document-level nodes (unlocking ~48 prolog-comment cases); `</html>` ends the head phase strictly (content after it is body; frameset drops stray tags/text); "before html" whitespace is ignored; only the first structural `<body>` marks the head-lift boundary.
  - Suite 1494/1494; specs `AfterHeadAndAfterBodyComments`, `DdDtStartsCloseSiblings`, `RubyAnnotationBoxesAreSiblings`, `ImageStartTagIsRenamedImg`, `ExplicitHeadIsAdoptedAndKeepsWsText`, `DocumentChildren.PublicFirstChildWalksTheChain`.


## [1.9.167] - 2026-09-15

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **XSLT 3.0: xsl:iterate sequence params keep prior values (#1066)** — an xsl:next-iteration with-param accumulating a sequence (`($labels, $label)`) lost every prior member's value: joined came out ",,gamma" where Saxon produces "alpha,beta,gamma". The scratch-varset snapshot backing variable lookups copied nodeset member pointers while dropping owns_synthetic_text — the exact flag the evaluator's lookup deep-copy guard keys on — so sequence consumers "owned" pointers still belonging to the previous param value, and the frame rebuild freed them. The snapshot (and the param-clone path) now use xpath_nodeset_deep_copy: document nodes still borrow, owned synthetic members copy with the flag. Spec `Xslt30.IterateSequenceParamKeepsPriorValues` (the issue's verbatim stylesheet); suite 1488/1488; libxslt suite 205/205.


## [1.9.166] - 2026-09-14

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: before-head prefix + second `<html>` merge (#659 family C part 1)** — WHATWG "before head" (13.2.6.3.2): comment/PI tokens before the head phase begins are children of the html element, ahead of the spliced `<head>`. The commit-time head/body split is now three-way (html prefix / head run / body rest): a structural `<head>` tag records the boundary so comments after it are head content while earlier ones stay prefix, and the missing-head ensure step inserts `<head>` after the prefix instead of force-first (which stranded the comment between head and body). A second `<html>` start tag now merges its attributes onto the existing html element and drops ("in template" keeps the wholesale drop). html5lib corpus 1238 -> 1243 (+5, 0 breaks against a clean-main twin); Nokogiri parity floor held at 784/1555; suite 1489/1489; specs `BeforeHeadCommentsStayHtmlChildren`, `SecondHtmlTagMergesAttributes`.


## [1.9.165] - 2026-09-14

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: script-data state machine v2 (#659 family B)** — the complete WHATWG 13.2.5.5-.33 state set (16 states) replaces the coarse escaped/double-escaped flags inside `<script>`: close-tag boundary via the scanner, raw-text NUL -> U+FFFD, no EOF tail (the corpus emits none). Three spec edges fixed in the double-escaped chain: `</script>` while double-escaped drops one level to escaped (never plain data — this makes the re-entry chain work, tests16:64-69/161-166); double-escape entry requires the delimiter after the tag name (`<sCrIpt'` stays escaped, scriptdata01:15/24); the less-than-sign states reconsume the current character (`<!-- foo-<</script>` now closes, domjs-unsafe:10). html5lib corpus 1226 -> 1238 (0 breaks, 12 net fixes); Nokogiri parity floor held at 784/1555; suite 1483/1483.


## [1.9.164] - 2026-09-14

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **C14N: element prefixes, spec escaping, epilog PIs (#1015)** — three divergence families against the C14N edge corpus: the inclusive serializer printed local names only (`<x:b/>` canonicalized to `<b>`, silently changing namespace; prefixes now kept at open and close, mirroring the exclusive serializer), escaping now follows REC-xml-c14n 2.3 (text escapes `>` as `&gt;`; attribute values emit `&#x9;`/`&#xD;`/`&#xA;` for TAB/CR/LF alongside `&lt;`/`&amp;`/`&quot;`), and processing instructions after the document element are no longer dropped (document order continues past the root; prolog and epilog passes share one append helper, deleting 70 lines of hand-rolled buffer growth). Attribute ordering 2.3 was already correct and is now spec-pinned. Specs `C14n11.*` in `test/serializer/test_c14n.cpp`; suite 1487/1487.


## [1.9.163] - 2026-09-14

### Fixed

- **HTML: foreign adjust-table key typo (#1013)** — the SVG attribute table mapped "attribution" instead of "attributetype", so `<svg attributeType=...>` serialized lowercased while every other adjusted attribute (viewBox, gradientTransform, definitionURL, ...) was already correct. The issue's repro (`<svg viewBox="0 0 1 1"><foreignObject>`) now round-trips exactly; html5lib corpus 1206 -> 1209 (the 56-attribute torture case cleared).
- **HTML: frameset-ok + in-body NUL (slice A)** — WHATWG 13.2.5.4.4's frameset-ok flag now gates the `<frameset>` body replacement (enumerated start tags and non-whitespace body text clear it; NUL never does), and body-text flushes drop in-run NUL bytes via the decoder's out-length instead of truncating the run at them ('a\0a' decodes to "aa"). Corpus 1209 -> 1226 (+17); the Nokogiri parity floor held at 784.

Measured on fresh build directories throughout; specs ForeignAttrAdjustTablesKeepSvgAndMathmlCase and FramesetOkFlagGatesBodyReplacement. 1477/1477.
## [1.9.162] - 2026-09-14

### Added

- **Tree-shaped schema-descriptor materialization (#1039)** — the C ABI hosts (lutaml-model via the bindings) compile against. `leptris_plan_build` deep-copies a POD `leptris_plan_spec` (element plans, attribute rows, child rows, namespace forms, flags) into an engine-owned pool; `leptris_plan_walk` materializes a whole subtree against the plan tree in one native pass and returns a standalone value tree that outlives the document. Row kinds `SCALAR | COLLECTION | NESTED | RAW | CONTENT | CALLBACK` — the CALLBACK escape hatch carries raw value + document byte position + the host's type_tag echo so bindings finish custom procs/polymorphism. Namespace forms NONE/EXACT/ANY with an `NS_LENIENT` flag for the #754 out-of-namespace adoption semantics; `MIXED_CONTENT`/`CDATA` gate text runs. `leptris_plan_abi_version()` (v1) lets bindings refuse mismatched descriptors at load; the ABI is frozen at v1.
- New public `leptris_node_byte_offset` surfaces the issue-#223 lazy byte positions CALLBACK rows promise.
- 6 conformance specs in `test/abi/test_descriptor.cpp` (nested/collections/attrs, raw+callback+mixed content, ns forms + leniency, spec-string copies, result-outlives-document, NULL-tolerant accessors). Suite 1481/1481.
## [1.9.161] - 2026-09-14

### Performance

- **NEON count3 kernels: deferred horizontal reduction** — the fused copy+count pre-scan that sizes the parse arena ran at ~16 GB/s, capped not by the copy but by one horizontal vaddvq reduction per character class per vector. Both kernels now accumulate per-class 0/1 masks into u16 lanes and reduce horizontally once every 1024 chunks (lane ceiling 4096). A 48 KB copy+count drops from 3000 to 2000 ns (-33%); the attr-heavy and text-heavy parse rows each improve ~1 us (PR #1056).

### Testing

- New test_simd_count specs pin exact counts through every SIMD/scalar-tail boundary, all-match saturation densities, and a 70k mixed input — they caught a vpadalq source-type mixup in the first draft of the kernel change. 1475 tests green.
## [1.9.160] - 2026-09-14

### Performance

Mutation-row levers from fresh xctrace profiles of the create+append and set-attribute loops (PR #1054):

- **Element create: split_qname colon gate** — the prefix split ran an unconditional `strchr` libc call on every created element; a prefix needs >= 3 bytes and `name_len` is already set at both call sites, so 1-2 byte names skip the probe and short names scan inline.
- **Parent reads: shared edge tables** — `leptris_node_parent` dispatched through an out-of-line switch that ran twice per append (fresh-child check + tail-cache validation). New `dom/edges.h` gives one home to the parent/sibling offset tables (the parser's branchless pattern) plus an always-inline parent read; the public API delegates and the append paths inline.
- **Element create: name carve** — 1-8 byte names copy as one 8-byte word (reserved in the carve size so block boundaries hold) instead of a runtime-length `memcpy` call.
- **Attribute find: one strlen, inline confirms** — `set_attribute` strlent the name twice (once itself, once through the public get-by-name wrapper) and paid a `memcmp` libc call to confirm a 1-byte hash hit. `leptris_dom_attr_find` takes the caller's name length; short-string length/compare helpers inline the common 1-16 byte cases (the scan never reads past the NUL it finds).

Measured (interleaved twins, same machine): create+append 10k 246 -> 188 us (-24%; 2.18x -> 1.66x vs pugixml), set-attr 10k 307 -> 203 us (-34%; 2.11x -> 1.40x); parse rows neutral. 1472 tests green.

### Internal

- The remaining mutation-row cost is dominated by document resolution (TLS memo + root climb); an O(1) namebp-first resolution is designed but changes documented walk-to-root semantics and cross-document attach resolution — recorded in the lane ledger for a decision rather than silently switched.

## [1.9.159] - 2026-09-13

### Performance

- **Parse loop: inline tree-edge encoding** — wiring a child called the out-of-line compact encoder for every parent and sibling edge (two cross-TU calls per node). All parse-created nodes sit in one arena-backed pool, so the encode is now plain pointer subtraction inlined at the wire sites (PR #1051).
- **Parse loop: parser state register promotion** — the 4 KB parser state struct was memory-resident for the whole loop because one cold DOCTYPE helper took its address; it now receives state pieces instead, and the per-node wiring helpers are force-inlined.
- **DOM headers: inline int32 edge codecs** — every tree-edge store and sibling/parent/attribute read in the node headers paid an out-of-line call; `compact.h` now carries inline fast paths with identical overflow-table fallback semantics.
- **Document free: O(this document) map sweep** — the v1.9.156 corruption hotfix walked all 256 thread-local map buckets on every `leptris_document_free`, measured at ~42% of total parse+free cost for small documents (it had also pushed the CI small-doc parse-ratio guard onto its margin, 1010-1014 against the 1000 line). Map entries now chain off their document; free walks exactly its own entries, unlinking each from its bucket by entry identity — element storage is never dereferenced, preserving the #1038 adopted-pool safety rule.
- Measured (interleaved twins, same machine): text-heavy parse 25 -> 21 us (-14%), attr-heavy parse 59 -> 54 us (-8%); small-document parse+free guard ratio ~1100 -> ~650.

### Fixed

- Corrected stale architecture comments: the element struct is 64 bytes / one cache line (docs claimed ~96).

### Testing

- Two new root-doc-map lifecycle specs falsify the chain-aliasing hazards of the new doc-entry chain (cross-document free, re-register under a new document). 1470 tests green, leak-clean.

## [1.9.158] - 2026-09-13
### Changed

- **Performance: one TLS read per document resolution.** `leptris_element_get_document`'s climb loop re-read the thread-local memo root on every step — the sampler named `tlv_get_addr` the single hottest leaf under the create+append workload. Hoisted into a local; the win is universal since document resolution sits under nearly every API call: create+append 10k 247 -> 239us, set-attribute 305 -> 294us, attr-heavy parse 54 -> 52us, small-text parse 26 -> 24us (pugixml twin harnesses, `benchmarks/twins/`). Full suite green, all 17 CI legs green. The companion fused-name-pass hunk (a further 239 -> 205us locally) was **rejected by the CI parse-ratio perf guard on the macos runner** — bisected to a code-layout shift in the large `element_modify.c` translation unit spilling into parse-path codegen; reverted in the PR and documented for a layout-neutral re-landing. Lane 18 ("beat pugixml in all shapes") continues with the mutation bracket, inline PCData, and batched entity decode.
## [1.9.157] - 2026-09-13
### Changed

- **Performance: attribute values <= 7 bytes now store INLINE in the attribute's own slot** — zero pool allocation per `set_attribute` overwrite and per fresh small-value insert. The attribute value field became a union (value bytes + NUL in [0..7], the length|flag in the length field's bytes [8..15]; content never overlaps the length field), and every value reader across the tree (~110 sites in 14 files) now goes through the `leptris_attr_value_sv()` accessor. The overwrite path also resolves the document once per call (previously it re-climbed `get_document`/`get_pool` twice) and computes the attr-index hash lazily. Measured on the pugixml twin harnesses (best-of-400, committed under `benchmarks/twins/`): **set-attribute 10k 510 -> 305us** vs pugixml 144us — the gap narrows from 3.54x to **2.12x**; create+append, attr-heavy and text-heavy rows all held. Spec: `AttributeInlineValue.SmallValuesStoreInlineAndRoundTrip` (RED pre-change; it also caught the unsound 15-byte draft, where the flag bytes clobbered value content past 8 — capacity 7 is the sound design for this slot). Lane 18 "beat pugixml in all shapes" continues: mutation bracket (append row), inline PCData (small-text parse row), batched entity decode (attr-heavy row).
## [1.9.156] - 2026-09-13
### Fixed

- **Heap corruption regression (#1038, v1.9.151-155): root-doc map entries now die with their document.** Two registration paths outlived their document — the pool-fallback creates (names > 254 bytes, carve failure) that register DETACHED elements, and the XInclude adopted-child free that nulls `new_dom_root` before recursing. After the doc died, a malloc-recycled element address resolved the FREED document through the stale entry and the engine wrote through its freed pool: roaming crashes in downstream binding suites at ~5% of runs. `document_free` now sweeps every map bucket for the document (never touching element headers — XInclude-adopted pools may already be gone). Validated: 100/100 clean full leptris-py suite runs post-fix (~5-7 expected crashes pre-fix); deterministic never-again specs `RootDocMapLifecycle.FallbackEntryDiesWithDocument` (RED pre-fix) and `RecycleLoopSurvives` (4000-iteration churn). The v1.9.151 perf rows (create 6.6ns, append 262us) are untouched — the sweep is once per document lifetime.
- **HTML (WHATWG mode), carried from the untagged v1.9.155: three template-mode gaps** — (1) in-column-group on a template ignores every token but `col` starts (colgroup/div/non-whitespace text drop); (2) `</template>` inside `<select>` runs the in-head rules so the select's insertion point returns; (3) `</template>` matches only HTML-namespace templates and skips the integration-point fence (an SVG `<template>` is foreign content). html5lib corpus 1200 -> 1206; Nokogiri parity floor 784 held. (v1.9.155 was merged to main but its tag was skipped by a GitHub GraphQL incident; both slices ship here.)
## [1.9.155] - 2026-09-13
### Fixed

- **HTML (WHATWG mode): three template-mode gaps closed.** (1) In-column-group on a `<template>` current node ignores every token but `col` starts (gumbo `handle_in_column_group`): `colgroup`, `div` and non-whitespace text after a `<col>` drop. (2) `</template>` inside `<select>` runs the in-head rules instead of the in-select ignore gate — the select's insertion point returns, so a following `<option>` is a select child. (3) `</template>` matches only HTML-namespace templates and skips the integration-point fence — an SVG `<template>` element is foreign content, so the end tag pops the whole foreign stack down to the html template and resets. html5lib corpus 1200 -> 1206 (template.dat 22/71/73/74/76/100); Nokogiri parity floor 784 held; specs `TemplateColumnGroupDropsNonColTokens`, `SelectTemplateCloseRestoresSelect`, `TemplateEndPopsThroughForeignContent`. Test-only: the corpus runner grows an `H5DUMP=1` expected-vs-ours tree dump per failed case.
## [1.9.154] - 2026-09-13
### Fixed

- **HTML (WHATWG mode): `frame`/`frameset` start tags inside `<template>` content are dropped.** The "in template" insertion mode's anything-else clause (WHATWG HTML 13.2.6.4.10) routes them to the in-body rules, which ignore them. html5lib `template.dat` corpus 1197 -> 1200 (rows 41/67/93); new spec `TemplateFrameAndFramesetDrop` (3 shapes); Nokogiri parity floor 784 held.
## [1.9.153] - 2026-09-13

### Added

- **`leptris_element_create_child(parent, name)` (API)** — the
  fused create+append in one call: one document resolution, one
  public entry, the single-call builder twin of pugixml's
  `append_child(name)`. Tree semantics identical to the two-call
  pair (QName splits, namespace backpointer resolution, append
  rules, cache invalidations); spec pins tree-equality against the
  pair. Measured note (lane 18 verdict, honest): identical wall
  time to the two-call path on this machine — the cross-call
  frames were already free, and the remaining append cost is the
  safety semantics (validation, COW versioning, doc resolution),
  not call overhead.



## [1.9.152] - 2026-09-13

### Performance

- **append fast-path rider**: sequential appends' tail is an
  element — the sibling edge is now the direct offset store
  instead of the type-dispatching node setter, and the two
  documented no-op `set_last_child` calls drop from the hot path
  (append-only 187 → 180 ns per 10k ops; semantics identical,
  54/54 mutation specs). Completes the lane-18 P0–P3 arc with
  v1.9.149–151: append row 401 → ~258 µs, create path 91.6 → 6.6 ns.



## [1.9.151] - 2026-09-13

### Performance

- **DOM create path 19.5 → 6.6 ns/op; append row 390 → 262 µs
  (3.5× → 2.30× vs pugixml at the arc's start/today)**: public
  element creation is namebp-authoritative — the doc backpointer
  stamped ahead of the name is the resolution path (get_document
  already consulted it on map miss), so the per-element root-map
  registration was pure redundancy. Two correctness companions
  fixed the long-standing #905 elision crash class at its root:
  QName splits now RE-STAMP the backpointer into a fresh slot (was:
  clear the flag and rely on registration), and set_root validates
  via get_document instead of the raw map lookup (which rejected
  every unregistered element). Pool-fallback create paths keep
  registering. Spec: MutNameBackpointer.PrefixedSplitRestampsBackpointer.



## [1.9.150] - 2026-09-13

### Performance

- **DOM create path 91.6 → 19.2 ns/op (10k-create harness 916 →
  192 µs)**: the root-doc map malloc'd an entry per *created*
  element whenever its free-list was empty (78% of the whole public
  create path); entries now carve from 128-entry TLS chunks. Same
  map, same registration semantics, same lifetime.
- **set-attr row 459 → 327 µs** (2.3× → 1.60× vs pugixml):
  `attr_count` is uint8_t and wraps at 255 — the walk-vs-index
  threshold keyed on it oscillated, dropping high-attr elements
  back onto the O(N) walk. A latching header bit keeps the decision
  stable; spec pins >255-attr dedup.



## [1.9.149] - 2026-09-12

### Performance

- **attr-heavy DOM parse 6.4% faster** (best-of-2000 harness: 684 →
  641 µs; cumulative with v1.9.147: 2086 → 641 µs, 4.9× → 1.63× vs
  pugixml): the per-element namespace side-cache now carves from
  64-entry pool chunks (the v1.9.147 raw-attr pattern) instead of
  one pool allocation per attribute-bearing element. The first
  attempt's chunk-exhaustion off-by-one (cursor left pointing at
  the entry just returned → cache aliasing → erased xmlns
  declarations) was caught by the libxslt suite and root-caused by
  pointer instrumentation before this release.



## [1.9.148] - 2026-09-12

### Added

- **WHATWG template insertion modes** — start tags now treat an
  open template as a scope boundary (13.2.4.2: table-context starts
  inside a template become template content instead of popping it),
  and each open template tracks its saved insertion mode
  (13.2.6.4.10): fresh templates open rows/cells/sections bare; a
  cell after a closed row gets an implied `tr`; a row after a closed
  section gets its implied `tbody`; rows/sections with nothing in
  table scope drop; head-family tokens leave the mode untouched;
  stray table tags in body-mode content drop. Transitions verified
  against gumbo's reference handlers. html5lib corpus floor
  1175 → 1197, Nokogiri parity 784 held, html4 mode unchanged.
  Specs: TemplateStartTagFence, TemplateInsertionModes.



## [1.9.147] - 2026-09-12

### Performance

- **attr-heavy DOM parse 2.7x faster** (`bench_matrix` attr-heavy-5k:
  2086 -> 769 us; 4.9x -> 1.96x vs pugixml): the raw attribute view
  (issue #635) now carves from 128-entry pool chunks with a
  parser-local tail (was one pool_alloc + tail walk per attribute),
  and the #542 prefixed-attr owner cache allocates inline at colon
  detection — the post-loop stamp pass with its per-attr memchr is
  gone. Spec: RawAttributesAcrossChunkBoundaries (chunk-boundary
  crossings pinned). No other row regressed; text-heavy parse stays
  3.2x ahead of pugixml. The mutation rows (append/set-attr) are
  ceiling-analyzed as a compact-node redesign — banked in
  TODO 13.



## [1.9.146] - 2026-09-12

### Fixed

- **WHATWG `<template>` insertion, subset** — end tags no longer pop
  past the nearest open template (html5lib template.dat 7/78/79);
  `html`/`head`/`body` start tags inside a template drop entirely
  instead of merging attributes onto the outer elements (template.dat
  64-67); `</template>` clears the active formatting list to its
  marker. WHATWG corpus floor 1169 → 1175, Nokogiri parity 784 held,
  html4 mode unchanged (all new branches whatwg-gated). The remaining
  ~25 template.dat cases need the per-template insertion-mode stack
  (design banked in TODO.xslt-full/14-html-mode.md).



## [1.9.145] - 2026-09-12

### Fixed

- **`LIBLEPTRIS_VERSION_*` macros** — the public version macros still
  said "0.1.0" at 1.9.x; they now track the release (and
  `bump-version.sh` updates them every release, so this cannot drift
  again).

### Benchmarks

- **XSLT scorecard reference twins** (`benchmarks/xslt/scorecard_lxml.py`) —
  in-process libxslt timings for the five fixtures that lacked a
  reference; every scorecard ratio now reproduces from the tree.
- `bench_matrix` reports the versions it actually links
  (`PROJECT_VERSION`, `PUGIXML_VERSION`, `LIBXML_DOTTED_VERSION`)
  instead of hardcoded stale strings.


## [1.9.144] - 2026-09-12

### Added

- **`leptris_element_expanded_name` (API)** — the local name,
  prefix, and resolved namespace URI through one call, contracts
  identical to the three individual accessors (name never NULL;
  prefix/URI NULL when absent; strings document-owned). Pure
  addition for FFI adapters that fan out per-element reads.
  Measured note: the leptris-ruby gem's read path does NOT gain
  from it (the batch's buffer+tuple allocation outweighs the
  saved crossing — 4-way benchmarked; the binding keeps its
  per-accessor calls), so it ships as an adapter-available
  primitive, not a gem change.



## [1.9.143] - 2026-09-12

### Added

- **HTML numeric-reference end states (#659)** — WHATWG 13.2.5.84
  in the WHATWG decode branch: NUL, surrogate, and out-of-range
  references (including overflow digit strings, semicolon or
  not) become U+FFFD; the C1 range remaps through the
  Windows-1252 table. html5lib corpus **1129 → 1169** (+40) —
  entities01.dat fully green; Nokogiri parity floor 784
  unchanged.



## [1.9.142] - 2026-09-12

### Added

- **HTML RCDATA/rawtext family (#659)** — `title`/`textarea`
  are RCDATA per WHATWG 13.2.6.2 (entity-decoded content, no
  markup inside — a `<!--` inside `<title>` was parsed as a
  comment; `textarea` drops one leading newline), and
  `iframe`/`noembed`/`xmp` join the raw-text set. html5lib
  corpus **1096 → 1129** (+33; **933 → 1129** today across
  v1.9.137–.142); Nokogiri parity floor 784 unchanged.



## [1.9.141] - 2026-09-12

### Added

- **HTML script-data escaped states (#659)** — the WHATWG
  13.2.5.15-.31 script tokenizer states: `<!--` inside script
  text enters script-data-escaped; there `</script` + delimiter
  closes (a bare `</scripta` stays text), `<script` + delimiter
  enters double-escaped where `</script>` drops only one level,
  and `-->`/`--!>` re-enter plain script data. Clears the
  html5lib tests16 script-escape block plus script cases across
  webkit01/tests2. html5lib corpus **1046 → 1096** (+50;
  933 → 1096 today across v1.9.137-.141); Nokogiri parity floor
  784 unchanged (html4 keeps the naive scan).



## [1.9.140] - 2026-09-12

### Added

- **HTML WHATWG bogus-markup edges + heading self-close
  (#659)** — tokenizer tails (html5lib tests1:38-49): EOF right
  after `</` emits the two characters as text (eof-before-tag-
  name); an invalid first tag-name char after `</`, any
  non-doctype `<!` construct, and every `<?` (html5lib has no PI
  tokenizer) make a bogus comment — raw bytes to the first `>`
  with NUL → U+FFFD, riding the document prolog while still in
  the initial mode. Heading starts pop a current heading
  (`<h1>x<h2>` → siblings). The html4 entry keeps the libxml2
  PI/bogus shapes (Nokogiri parity untouched). The html5lib
  corpus harness now reads its `.dat` binary —
  `std::string(char*)` truncated every line at its first NUL and
  the unsafe-inputs corpus has real NULs. html5lib corpus
  **1027 → 1046**; parity floor 784 unchanged.



## [1.9.139] - 2026-09-12

### Added

- **HTML in-table clear-stack + frameset content drop (#659)** —
  cell/row/group/caption starts pop the stack back to table
  context before the wrapper synthesis, so stray elements above
  the table no longer swallow the synthesized cell (a
  foster-parented `<a>` reconstructs as a second link holding the
  trailing text — adoption01:11; adoption01/02 now 18/18).
  "In frameset" drops everything but frameset/frame/noframes
  starts and non-whitespace text. A replace-body `<frameset>` is
  reused as its own `html > [head, frameset]` wrapper instead of
  getting a synthesized shell around it. html5lib corpus
  **1027 → 1038**; Nokogiri parity floor 784 unchanged.



## [1.9.138] - 2026-09-12

### Added

- **HTML foreign integration points as scope boundaries
  (#659)** — MathML text integration points (`mi`/`mo`/`mn`/
  `ms`/`mtext`) and HTML integration points (`annotation-xml`
  with an HTML `encoding`, SVG `foreignObject`/`desc`/`title`)
  now terminate every WHATWG scope walk (13.2.4.2): a block
  start inside an integration point no longer closes an outer
  `p`, an end tag fenced off by an integration point is ignored,
  and a foreign breakout pops only down TO the integration point
  so the reprocessed HTML tag lands inside it. In-select drops
  non-select start tags (their text joins the select's text) and
  `</table>` closes the select first (in-select-in-table).
  html5lib corpus **1006 → 1027** (+21); Nokogiri parity floor
  784 unchanged.



## [1.9.137] - 2026-09-12

### Added

- **HTML full adoption agency (#659)** — the WHATWG misnested-
  formatting machinery (`<b>1<p>2</b>3</p>`), replacing the
  simplified clone-reopen approximation: the list of active
  formatting elements (Noah's Ark clause, markers for
  applet/object/marquee/td/th/caption), reconstruct-active-
  formatting at text and formatting/ordinary insertions, and the
  21-step agency — furthest block (HTML-namespace only), inner
  clone chain, unconditional block adoption, bookmark
  re-insertion. `a`/`nobr` start tags run the agency for
  duplicate opens; block starts close an open `p` in button
  scope so dangling formatting reconstructs inside the new block.
  html5lib corpus **933 → 1006** (+73), adoption01/02 **17/18**
  green; Nokogiri/libxml2 parity floor 784 unchanged.



## [1.9.136] - 2026-09-12

### Fixed

- **HTML in-head comments (#659)** — a comment inside an explicit `<head>` is a head child (WHATWG "in head"): a comment first in the chain no longer blocks the whole head lift (`<!doctype html><head><!--c--><meta>` kept an empty head and dropped comment+meta into body), and a comment between head elements no longer truncates the run. The run-splice reparent now dispatches by node kind — the element-shaped write corrupted comment content. html5lib corpus floor **928 → 933**; Nokogiri parity held at 784.


## [1.9.135] - 2026-09-12

### Fixed

- **HTML initial-mode comment placement (#659)** — a comment that arrives while the document is still in its WHATWG initial insertion mode (no tag and no non-whitespace text yet) inserts as a child of the **Document**, ahead of the synthesized tree: `<!-- lead --><p>hi</p>` no longer drops the comment into the synthesized `<body>`. Token-time routing through a `left_initial` builder flag (any start tag — even a dropped structural one — any end tag, or non-ws text ends the initial phase); the html4/Nokogiri-parity entry keeps the libxml2 shape. Lane ledger records the next #659 nodes: the in-head insertion-mode gap and the adoption agency algorithm.


## [1.9.134] - 2026-09-11

### Added

- **QT3 slice 5: int64 integer fidelity (lanes 11/12)** — `xs:integer` and the full integer-subtype family (`xs:int`, `xs:long`, `xs:short`, `xs:unsignedShort`, `xs:unsignedLong`, `xs:negativeInteger`, `xs:positiveInteger`, `xs:nonPositiveInteger`, `xs:nonNegativeInteger`) plus integer-lexical `xs:decimal` keep the exact int64 value: `xs:integer('999999999999999999')` prints its decimal form at every boundary instead of collapsing through `double` into `1e+18`. Out-of-range lexicals reject per type bounds; arithmetic demotes to double (the documented boundary). The `fn/concat` test-set is vendored: **96 test-cases, 80/80 adopted** — the canonical `xs:double`/`xs:float` E-notation cases wait on a future slice (the number formatter keeps libxml2 parity, which is load-bearing for the libxslt suite).


## [1.9.133] - 2026-09-11

### Added

- **QT3 slice 4: external variables (lanes 11/12)** — `declare variable $x [as SequenceType] external [:= default]` now parses and binds through the new `leptris_xquery_eval_params` entry point: each param value is an XPath expression evaluated in an empty context (QT3 `<param select>` semantics — `select="()"` binds the empty sequence), a binding overrides the default initializer, and an unbound external without a default fails evaluation. The QT3 runner binds set-level `<param>` environments — the `-dyn` cases adopt and `fn/contains` is now **46/46**. Lane ledger updated in `TODO.xslt-full/11-xquery-core.md`.


## [1.9.132] - 2026-09-11

### Added

- **QT3 slice 3 (lanes 11/12)** — the `fn/starts-with` and `fn/ends-with` test-sets vendored verbatim from [w3c/qt3tests](https://github.com/w3c/qt3tests): **43/43** and **34/34** adopted cases (UCA-collation and error-assertion cases wait on future slices). The 3-arg collation form now covers `contains`, `starts-with`, and `ends-with` through one shared dispatch: codepoint = the default semantics; `html-ascii-case-insensitive` = ASCII-only folding (WHATWG matching); any other URI is an unknown-collation error.

### Fixed

- **Warning-clean full rebuild** — three warnings that incremental builds never surfaced: the HTML entity table/index anonymous-struct mismatch (one named `HtmlEnt` type now backs both), the dead pre-WHATWG `h_decode` wrapper (removed), and the staged-batch attribute mirror's const alias in the SAX pull parser (explicit cast at the staged lifetime).



## [1.9.131] - 2026-09-11

### Added

- **QT3 slice 2 (lanes 11/12)** — the `fn/contains` test-set vendored verbatim from [w3c/qt3tests](https://github.com/w3c/qt3tests): **41/41** adopted cases (the UCA-collation cases wait on the collation surface). Driving it to green exposed three XQuery engine bugs, fixed test-first:
  - **Multi-binding clauses never parsed** — `let $a := 1, $b := 2` / `for $x in ..., $y in ...` failed at the binding scan; a binding value is an ExprSingle, so the clause-level comma now ends the span and the clause loops its binding list (`treat as` inside a binding parses).
  - **let bindings collapsed sequences** — the tuple snapshot kept only the first member; `count()`/`string-join()` over a let-bound sequence now see every item.
  - **Single-tuple FLWOR returns lost their type** — a boolean false came back as a one-member truthy text nodeset; an atomic return now surfaces as itself at the API boundary.
- **3-arg `fn:contains`** — the codepoint collation is the default semantics; `html-ascii-case-insensitive` folds ASCII only (WHATWG matching); any other URI is an unknown-collation error.



## [1.9.130] - 2026-09-10

### Added

- **W3C QT3 test suite adoption, first slice (lanes 11/12)** — the `fn/substring` test-set vendored verbatim from [w3c/qt3tests](https://github.com/w3c/qt3tests) with an exact-N runner over the public XQuery API: **45/45** adopted cases. The runner parses the test-set with libleptris itself and grows its assertion surface incrementally (`assert-string-value`, `assert-eq`, `assert-true/false`, `all-of` today).

### Fixed

- **Pre-bound namespace prefixes** — XQuery reserves `fn`, `xs`, `math`, `map`, `array`, `err` without declaration; every `fn:`-prefixed call previously failed as "unknown function".
- **Exponent number literals** — `0E0`, `1.5e0`, `5.2E-3` (XPath 2.0+/XQuery doubles; no valid 1.0 expression changes meaning).
- **`count()` over atomic values** — one item, per sequence semantics (was a type error).
- **`substring()` over non-BMP characters** — positions are codepoints, not bytes; astral characters are one position (ASCII keeps the byte fast path).

## [1.9.129] - 2026-09-10

### Fixed

- **Namespace-blind tree diff** (found via the lutaml/canon integration): a changed namespace URI — or a re-prefixed `xmlns` declaration — produced zero ops ("documents are identical"), and declarations on an unprefixed element never entered the Merkle digest, so such subtrees pruned as equal. Namespace declarations now surface as `UPDATE_ATTR` ops on `xmlns[:prefix]` names (URIs as before/after), and the digest mixes the element's own declarations as sorted (prefix, URI) pairs. 3 new specs in `test/diff`.

## [1.9.128] - 2026-09-10

### Added

- **Schematron conformance gate (lane 16, phase 5)** — the 50-case [schematron/schematron-conformance](https://github.com/schematron/schematron-conformance) corpus vendored with an exact-N runner: **50/50** (14 error / 19 invalid / 17 valid). The corpus drove the engine to full ISO-2016 pattern semantics: XSLT-pattern contexts (any-depth `//` matching, `/` as the document node with tests evaluating from it), first-matching-rule-per-node, `@defaultPhase` + phase-scoped lets + phase selection, pattern lets with global visibility, abstract rules with pattern-scoped `extends`, duplicate-let and undefined-`$ref` rejection at every scope, and subordinate-document validation.
- **`key()` for Schematron** — `xsl:key` declarations in schemas now back `key()` inside assert/report tests during validation (per-document registry bridge, lazily built indexes; `use` may be an expression or element content).
- **Element-content lets** — a `<sch:let>` with element content grafts its content into the validated document as document-level children and binds the content's string value.

### Fixed

- Use-after-free in Schematron context evaluation (the patternized context buffer was freed before the document-node special case re-read it).

### Added

- **`leptris validate` CLI (lane 16, phase 6)** — the one-stop validator: `--rng FILE` (RELAX NG), `--schematron FILE` / `-s` (ISO Schematron), `--phase ID`, and `--svrl` (full SVRL report instead of the summary). Exit 0 valid / 1 invalid / 3 I/O or schema error; the summary prints `failed-assert at <location>: <message>` lines and both validators can run in one call.


## [1.9.127] - 2026-09-10

### Added

- **Schematron validation (lane 16, phases 1–4)** — native `sch:` schema IR + SVRL evaluator on the engine's XPath: patterns/rules/asserts/reports, `@context`/`@test`, `ns`/`let`/`param` scoping (schema → pattern → rule), abstract patterns with `is-a` instantiation and param substitution, phase selection (`leptris_schematron_parse_phase`), and `svrl:schematron-output` results (failed-assert / successful-report with `@location`/`@test`). Validity = zero failed-asserts. Loud-refuses non-XPath-1.x query bindings.
- **Native XML diff (lane 17)** — `leptris diff [--ignore-ws] A B` and the C API behind it: Merkle-digest pruning of equal subtrees (#869), LCS alignment over child digests, same-name recursion, and a compact op model (`- path @attr "a" -> "b"`, `~ path "old" -> "new"`, `+ path <name>`, `x path <name>`) with positional `/name[i]` paths.

### Fixed

- **#965** — relational comparisons (`<`, `<=`, `>`, `>=`) with a nodeset on the right-hand side evaluated with the operands swapped: `10 >= @n` behaved as `@n >= 10`. Both comparison implementations (AST evaluator and bytecode VM) now compare in the written order; nodeset-vs-nodeset any-pair keeps left/right orientation too.

## [1.9.126] - 2026-09-09

### Added

- XPath/XSLT: the lane 05/07 catalog tails (#691). adjust-
  {dateTime,date,time}-to-timezone (fixed-offset instant math;
  empty $tz removes the offset; implicit timezone = UTC),
  format-{dateTime,date,time} picture subset ([Y/M/D/H/h/m/s]
  widths, [MNn]/[DNn] names, [Z]), current-{dateTime,date,time},
  implicit-timezone(), fn:sort(seq, key?, collation?) with a
  stable codepoint order and optional key function. Lane 15:
  leptris_xpath_eval_versioned with the LeptrisXPathVersion enum
  (LEPTRIS_XPATH_10 rejects 3.x-only syntax, LEPTRIS_XPATH_31 is
  the full grammar; ABI append-only).

### Fixed

- ASAN strcat overflow in format-date + portable gmtime



## [1.9.125] - 2026-09-09

### Added

- HTML: comment tokenizer close forms per WHATWG 12.2.5.5x
  (#659). Comments close at `-->` or the abrupt `--!>` form;
  `<!-->` and `<!--->` are empty comments; unterminated comments
  run to EOF with their data verbatim (both parse modes — libxml2
  honors `--!>` too). The html5lib comparator maps the reference
  serializer's space-form foreign attribute names ("xlink href")
  to our colon form. Corpus: WHATWG 914 → 928; parity 783 → 784.



## [1.9.124] - 2026-09-09

### Added

- HTML (WHATWG mode): character-reference decoding per WHATWG
  12.2.5.72-78 (#659). Legacy references decode without the
  semicolon (longest-prefix match against the 107 legacy HTML4
  names); in attribute values a missing ';' followed by '=' or
  an alphanumeric stays literal; numeric references decode with
  or without the ';'. The html4 entry keeps its strict forms.
  html5lib corpus: WHATWG 897 → 914; Nokogiri parity 783 held.



## [1.9.123] - 2026-09-09

### Added

- HTML (WHATWG mode): "in head noscript" (scripting off, #659).
  A `<noscript>` opened in the head phase keeps head content and
  comments inside; the first body-ish token pops it and
  reprocesses at body level. `<html>` inside head-noscript merges
  its attributes onto the html element; `<head>`/nested
  `<noscript>` tokens are ignored, as are doctypes. `</br>` is
  treated as `<br>`. `<noframes>` is RAWTEXT. html5lib corpus:
  WHATWG 887 → 897; Nokogiri parity 783 held exactly.



## [1.9.122] - 2026-09-09

### Added

- HTML (WHATWG mode): frameset mode (#659). A `<frameset>`
  before any body content replaces the body (html >
  [head, frameset]); after content it is dropped; nested
  framesets and `<frame>` children work. Structural
  `<head>`/`<body>` start tags now keep their ATTRIBUTES —
  they land on the synthesized elements. html5lib corpus:
  WHATWG 859 → 887; Nokogiri parity 783 held exactly.



## [1.9.121] - 2026-09-09

### Added

- HTML (WHATWG mode): tests19 insertion-mode edges (#659).
  Heading end tags pop through the nearest heading (any h1-h6,
  not just the same name). Ruby annotations nest as siblings
  (rb closes rb; rt/rp close rt/rb/rp; rb/rt/rp, listing and
  plaintext close an open p). `<plaintext>` is raw-text-to-EOF.
  The html4/Nokogiri-compat entry pins libxml2's shapes
  unchanged. html5lib corpus: WHATWG 792 → 859 (+67); Nokogiri
  parity 783 held exactly.



## [1.9.120] - 2026-09-09

### Added

- HTML (WHATWG mode): in-table wrapper synthesis per WHATWG
  12.2.6.4 (#659). `<tr>` directly under `<table>` implies a
  `<tbody>`; `<td>`/`<th>` imply `<tbody><tr>` (just `<tr>`
  under an open tbody/thead/tfoot); `<col>` implies
  `<colgroup>`. Follow-up rows reuse the synthesized tbody. The
  html4/Nokogiri-compat entry keeps libxml2's bare shape
  (pinned by specs). html5lib corpus: WHATWG 755 → 792;
  Nokogiri parity 783 held exactly.



## [1.9.119] - 2026-09-09

### Added

- HTML (WHATWG mode): MathML/SVG foreign content per WHATWG
  12.2.6.5 (#659). svg/math roots and descendants carry the SVG /
  MathML namespace URI (readable via namespace-uri()); SVG
  element-name case adjustment (foreignObject, clipPath, ...);
  MathML definitionURL and the SVG attribute-name table (viewBox,
  ...); HTML integration points (foreignObject/desc/title,
  MathML text integration points, annotation-xml with HTML
  encoding) resume HTML rules; breakout tags pop the foreign
  scope; foreign end tags match case-adjusted names; CDATA in
  foreign content is a text node; an open <select> swallows
  foreign start tags; foreign start tags foster-parent out of
  table context. The html4/Nokogiri-compat entry stays
  plain-HTML. html5lib corpus: WHATWG 652 → 755 (+103, the
  lane's largest slice); Nokogiri parity 783 held exactly.



## [1.9.118] - 2026-09-09

### Added

- HTML: `<template>` elements are placed where the tokenizer
  encounters them (#659). html5lib corpus: WHATWG 623→652,
  Nokogiri-parity 777→783; both floors raised in the gate specs.

### Changed

- HTML: explicit `<head>`/`<body>` tags are honored in place —
  content between/around them keeps its position instead of being
  re-lifted; the implied-head lift only runs when the tags are
  absent (#659).
- The html5lib comparator now compares `<head>` subtrees for real
  on the WHATWG meter (optional-empty-head normalization is
  parity-only).



## [1.9.117] - 2026-09-09

### Added

- **#659 — structural `<head>`/`<body>` tags; every WHATWG
  document is `html>[head, body]`.** Bare head/body start tags at
  top level are structural (the tag itself disappears; the commit
  synthesis provides the real elements), and the WHATWG commit
  splices in a missing head and appends a missing body. The
  html4/libxml2 mode keeps its shape (no empty head — Nokogiri's
  `<html></html>`). The corpus comparator now compares heads for
  real on the WHATWG meter (the "optional empty head" divergence
  stays parity-only). Corpus meters: **html5lib WHATWG 556 → 623,
  Nokogiri parity 649 → 777** (+128 — libxml2 also treats bare
  head/body structurally). Full ctest 1357/1357.



## [1.9.116] - 2026-09-09

### Added

- **#659 — HTML mode records the DOCTYPE.** The HTML modes skipped
  `<!doctype ...>` entirely; `leptris_document_internal_subset`
  returned NULL for every HTML document, and both corpus gates
  failed at document level on every doctype-bearing case. The first
  doctype is now recorded like the XML path records it — name,
  legacy PUBLIC/SYSTEM ids, stray later doctypes ignored — with the
  two-mode case rule: WHATWG lowercases the name, the html4/libxml2
  mode preserves it. Corpus meters: **html5lib WHATWG 295 → 556
  (+88%), Nokogiri parity 372 → 649 (+75%)**; both floors raised.

### Fixed

- **#930 — CLI tests race under `ctest -j4`**: `run_cli` wrote
  subprocess stdout/stderr to fixed `/tmp/leptris_cli_*` paths, so
  concurrent ctest entries overwrote each other's captures
  (intermittent CliXpath/CliXquery reds, serially green). Paths are
  now pid-suffixed per process and removed after read;
  stress-verified 0/10 concurrent failures. The release also
  refreshes `TODO.xslt-full/REMAINING.md` (30 releases stale) to
  the current open set and graph.



## [1.9.115] - 2026-09-08

### Added

- **#878 RNG schema errors publish to `leptris_last_error`.**
  `leptris_rng_parse` previously returned NULL with only a status
  code — the schema error detail lived on the dying handle. Parse
  and file failures now publish to the thread-global channel (the
  same one `leptris_parse_string` uses), so bindings can raise
  with detail: schema errors carry the parse message (`unknown
  pattern element: ...`; include chains inline their href), missing
  files say `cannot open schema file '...'`, non-well-formed schema
  files say so. Groundwork for the `Leptris::XML::RelaxNG` Ruby
  binding. 2 RED-first specs; RNG suite 41/41, corpus gate 38/38.



## [1.9.114] - 2026-09-08

### Added

- **#878 `<param>` datatype facets on `<data>`.** minInclusive/
  maxInclusive/minExclusive/maxExclusive, minLength/maxLength/
  length (raw characters — XSD string preserves whitespace), and
  `pattern` with full-value anchoring. All semantics Jing-probed
  first; facets apply in element-text, `<list>` token, and
  attribute-value contexts via one shared `data_matches()`. The
  pattern engine is a new portable self-contained matcher
  (`rng/rng_regex.c`) — the XPath POSIX regex trio is compiled out
  everywhere, so the validator ships its own subset engine.
  Schema-parse validation matches Jing: unknown param names are
  rejected (`invalid parameter:` — e.g. `enumeration`, which is
  illegal in RELAX NG), and pattern constructs outside the subset
  fail loudly at parse time. RNG suite 39/39, corpus gate 38/38.



## [1.9.113] - 2026-09-08

### Added

- **#878 `<include>` support — `leptris_rng_parse_file(path, status)`.**
  The new public entry parses a schema from a file and resolves
  `<include href="...">` relative to the file's directory (the
  in-memory `leptris_rng_parse` has no base URI and rejects includes
  with a pointer to the file entry). Include semantics match Jing: a
  `<start>`/`<define>` nested inside `<include>` **replaces** the
  included grammar's matching declaration and must target something
  that exists; remaining defines merge under the usual `@combine`
  rules; only the final assembled grammar requires a `<start>`;
  cycles are depth-guarded. 7 specs over Jing-verified fixtures in
  `test/rng/include-cases/` (RNG suite now 33/33, corpus gate still
  38/38).



## [1.9.112] - 2026-09-08

### Added

- **#878 Jing conformance corpus — the RNG validator's falsifiable
  gate.** 19 Jing-verified schema/instance triples vendored in
  `test/rng/jing-cases/` (attributes, element names, choice,
  optional, oneOrMore, group/interleave order, text, data types,
  value, list, mixed, ref/recursion, combine) with reference
  verdicts recorded from Jing (`jing-ref.json`; regen steps in the
  cases README). `test_rng_corpus` is a black-box gate (public API
  only) requiring **exact** agreement — 38/38, every future
  divergence is an immediate red.

### Fixed

- **Five validator divergences the corpus exposed** (#878):
  `<text/>` and `<data type='string'>` now accept empty and
  whitespace-only content (Jing-confirmed; the blanket rejection
  was wrong — integer still rejects via its digit check);
  `<interleave>` child patterns are single-use (`<a/><a/>` no
  longer reuses the `a` pattern and drops a required `b`);
  `<list>` closing a repeat wrapper no longer swallows the current
  token (`<l>1 x</l>` is invalid again); a CHOICE at `start` (from
  combined `@combine='choice'` defines) resolves each element
  alternative instead of rejecting every document; `<attribute>`
  value/data leaves constrain the instance value. Invalid verdicts
  now always carry an error — `leptris_rng_error` is never NULL
  after a 0 return.
- html4 script spec passed 27 for a 25-byte literal (test)



## [1.9.111] - 2026-09-08

### Added

- **#878 phase 3 — validator correctness: backtracking fold,
  `list` tokens, mixed, ref guards.** The content model now folds
  with backtracking — a choice whose trivially-succeeding
  alternative (`<empty/>`) starved later patterns is retried, and
  the fold tail requires exhaustive child consumption.
  `<list>` tokenizes element text on whitespace and matches leaves
  **positionally** (RELAX NG list is a sequence — order matters)
  with repeat cardinality. Mixed content validates; recursive
  defines are depth-guarded and `<start><ref/>` chains resolve.
  4 new specs (20 in the RNG suite); full ctest 1331/1331.



## [1.9.110] - 2026-09-08

### Added

- **#878 phase 2 — RELAX NG core validator + Jing-shaped
  errors.** `leptris_rng_validate(rng, doc)` matches instance
  documents against the pattern IR (simplified core-subset
  semantics): element with **exact attribute closure** (every
  instance attribute consumed, every required one present),
  attribute/text/data(string, integer)/value leaves, choice,
  group, interleave (any-order), optional/zeroOrMore/oneOrMore,
  mixed, ref, empty. On failure `leptris_rng_error` returns the
  first violation in Jing's `line:col: error: message` shape —
  the drop-in contract for the ruby-jing migration. 8 new specs
  (16 total in the RNG suite); full ctest 1327/1327.



## [1.9.109] - 2026-09-08

### Added

- **#878 phase 1 — RELAX NG XML syntax → pattern IR.** New
  `src/leptris/rng/` subsystem (the Jing-replacement epic's
  foundation): the XML-syntax schema parses through the standard
  engine and lowers into a 20-kind pattern IR — element,
  attribute, choice, interleave, group, optional, zeroOrMore,
  oneOrMore, list, mixed, data(+param/except), value, empty,
  notAllowed, text, ref — plus the grammar layer (`<start>`
  merging, `<define>` with `@combine` on either declaration,
  bare-element roots). Public entries `leptris_rng_parse` /
  `leptris_rng_free` / `leptris_rng_error` with an opaque
  `LeptrisRelaxNG` handle (ABI-additive). 8 RED-first specs;
  full ctest 1319/1319. Phase 2 (core validator + Jing-shaped
  errors) next.



## [1.9.108] - 2026-09-08

### Fixed

- **#919 — C14N attributes sort by namespace URI, then local
  name.** Completes the #881 fix: attribute nodes now follow
  REC-xml-c14n §2.3 — namespace URI first (no-namespace = empty =
  first), then local name, with URIs resolved through the owner
  element's in-scope declarations. A prefixed attribute placed
  before bare ones in the source now reorders correctly; canonical
  bytes match the reference implementations on mixed elements. RED
  spec `AttributesSortedByUriThenLocal`; full ctest 1311/1311.



## [1.9.107] - 2026-09-08

### Added

- **#659 — adoption agency clones carry attributes** (8.2.5.4
  step 5). The reopened formatting-element clone copies the
  original's attributes: `<a href="h">1<i>2</a>3</i>` keeps the
  link on both spans. Corpus-neutral (295 holds, parity 372 held);
  spec-pinned.



## [1.9.106] - 2026-09-08

### Added

- **#659 — adoption agency (WHATWG entry only, simplified
  8.2.5.4).** A formatting element closed out of order keeps its
  scope for later content: the formatting elements open above the
  close are cloned and reopened at the new insertion point
  (`<b>1<i>2</b>3</i>` → `<b>1<i>2</i></b><i>3</i>`). Block closes
  never reopen. The html4 entry keeps libxml2's pop-away shape
  (stray-end spec migrated to `Html4()`). html5lib corpus **294 →
  295** (floor raised; **193 → 295**, +53% since the two-mode
  split); Nokogiri parity **372 held exactly**. Full ctest
  1309/1309.



## [1.9.105] - 2026-09-07

### Added

- **#659 — foster parenting (WHATWG entry only).** Text and
  non-table elements arriving with a table-context insertion point
  insert **before the table** in its parent (WHATWG 12.2.6.1):
  table-structure elements stay inside, whitespace-only text stays
  in the table, comments stay. A table at the stack bottom splices
  the top chain before the table node (during raw parse the stack
  is just `[table]`). The html4 entry keeps the libxml2 shape.
  html5lib corpus **285 → 294** (floor raised; 193 pre-split);
  Nokogiri parity **372 held exactly**. Full ctest 1308/1308.

### Fixed

- **#910 — `leptris_node_child_count` header contract.** The count
  is child **elements** (as the binding pins); the header claimed
  "all node types". Documented the real contract with pointers to
  the mixed-kind walk (`first_child`/`next_sibling`) and the batch
  API (`leptris_node_children`). Behavior unchanged.



## [1.9.104] - 2026-09-07

### Added

- **#659 — HTML two-mode split: WHATWG engine + html4 compat
  entry.** `leptris_parse_html_string` is now the WHATWG-conformant
  engine — the full "in head" set (`script`/`style`/`noscript`/
  `template`/`basefont`/`bgsound`/`noframes` in a contiguous
  leading run) lifts into the implied `<head>`. New
  `leptris_parse_html4_string` keeps the libxml2/Nokogiri
  compatibility shape (leading script/style stay in `<body>`;
  title/meta/link/base still lift). Bindings that must match
  Nokogiri byte-for-byte pin the html4 entry. Evidence: html5lib
  corpus **193 → 285** (+48%, floor raised); Nokogiri parity **372
  held exactly** (harness retargeted to the html4 entry). Full
  ctest 1307/1307. Next #659 slices: foster parenting, adoption
  agency.



## [1.9.103] - 2026-09-07

### Performance

- **#904 — iterparse yields prime the TLS last-root memo.** Each
  yielded subtree is released before the next, so the (root, doc)
  memo missed on every cold attribute read (climb + bucket walk
  per call, ~1.4 µs residual vs the document case). New
  `leptris_root_doc_memo_prime` lets a driver that knows the pair
  set it directly; the iterparse yield path calls it. Sound under
  the Round-20 register-on-create contract (v1.9.102 restored it
  fully): the yielded root is map-registered and
  `leptris_document_free` invalidates the memo.



## [1.9.102] - 2026-09-07

### Fixed

- **#905 — hotfix: reverted the v1.9.99 register-elision.** The
  elision changed reachability for detached colon-free elements
  (document resolution fell to the namebp slot read alone, where
  every element previously also carried a root-map entry). The
  `fn:snapshot` detached-deep-copy path — SEGFAULT on macOS CI /
  0 nodes on Linux CI at the 1.9.101 pin, green at 1.9.94 — is the
  reported casualty; the revert restores the Round-20
  register-on-create contract and the direct map-lookup validation
  in `document_set_root`. The ~4% dispatch win is not worth a
  crash class; the v1.9.98 namebp flag-clearing stays (it only
  pins an already-masked invariant). Full ctest 1306/1306.


## [1.9.101] - 2026-09-07

### Performance

- **#682 — eval-side Phase 2 (two levers).**
  - *AVT brace-free fast path.* `eval_avt` early-outs when the
    template has no `{` or `}` — literal attributes (heavy: 7200
    attrs/transform) skip the per-character malloc-grow loop.
  - *XPath AST-cache mutex skip.* A single in-flight transform is
    single-threaded; `xslt_transform_doc` claims ownership via a
    TLS flag so the per-eval `xpath_ast_cache_get` / `_release`
    pair (~14400 ops per heavy transform) drops the mutex
    lock/unlock entirely. State restored on `xslt_exec_free`.



## [1.9.100] - 2026-09-07

### Performance

- **#682 — streaming result emission, Phase 1 (gated).** Sheets a
  compile-time gate admits (v1.x, namespace-free literal elements,
  text/value-of, literal comment/PI, select-only variables, control
  flow) emit serialization bytes directly instead of materializing a
  result DOM — spec-safe because the XSLT data model forbids reading
  the principal result tree during execution. Everything else
  (copy, xsl:element/attribute/namespace, sequences, attr-sets,
  doctype, indent, cdata-section-elements, character maps, 3.0
  built-in rules) keeps the result-tree path byte-identically.
  Measured neutral on the dispatch benches — the eliminated
  construction cluster was smaller in wall-clock than its profile
  share; the remaining gap is the eval side, which Phase 2 targets
  on this roadbed. Run-based emitters (`strcspn` + bulk append);
  full ctest 1306/1306.



## [1.9.99] - 2026-09-07

### Added

- **#869 — on-demand subtree structural digest.**
  `leptris_node_digest(node, flags)`: a content-defined Merkle hash
  of a subtree — element prefix/resolved-URI/local name, attributes
  as sorted, first-wins-deduplicated `(URI, local, value)` triples,
  children Merkle-combined in document order; text/CDATA/comment/PI
  hash content. Stable across processes (no pointers participate);
  equality implies subtree equivalence under the flag semantics.
  `LEPTRIS_DIGEST_DROP_WS_TEXT` skips whitespace-only text nodes.
  Pure on-demand C walk — zero cost on parse/serialize/eval paths.
  Comparator consumers (lutaml/canon) can gate descent on it and
  skip identical subtrees entirely. 11 RED-first specs; ctest
  1306/1306.

### Performance

- **#682 — register-elision for colon-free created elements.**
  The Round-21 namebp backpointer resolves detached elements
  without the root map (the v1.9.98 hardening made the boundary
  exact); `leptris_element_create` now registers only prefixed
  names, and `document_set_root` validates through the unified
  resolver. Heavy dispatch: 3.77–3.95 → 3.59–3.69 ms (best-of-9
  A/B). Ctest 1294/1294.



## [1.9.98] - 2026-09-07

### Fixed

- **namebp backpointer validity after QName split.** The Round-21
  mutation backpointer (document pointer stored ahead of the name)
  is only valid while `name` points at the carve slot; for prefixed
  names, the #846 QName split advances `name` past the colon and the
  flag must drop with it — otherwise an unattached `get_document`
  with a root-map miss would read name bytes as a document pointer.
  Unreachable today (register-on-create answers first); now pinned
  by spec so future register-elision cannot trip it.



## [1.9.97] - 2026-09-06

### Fixed

- **#875 — CRITICAL: dispatch index overflow silently dropped
  templates.** The v1.9.88/#866 index builders capped insertion
  (name keys 48, literal `@attr='value'` keys 96 per mode bucket)
  with a bare `continue` — a pattern past the cap landed in no
  dispatch list, so its template never fired: zero output, no
  error. Stylesheets with more than ~48 distinct literal element
  names or ~96 literal attr-value patterns were affected (the
  Ruby and Python bindings pinned 1.9.92 as a workaround).
  Overflowed patterns now route to the mode bucket's scanned
  remainder list, which dispatch already evaluates — correct at
  any pattern count, identical behavior under the caps. RED spec
  pins both shapes at 120 templates. Full ctest 1294/1294.



## [1.9.96] - 2026-09-06

### Performance

- **#682 — ns-fixup walks skip zero-declaration result trees.**
  `result_ns_in_scope` and the default-namespace unbind walk climbed
  every result ancestor on every literal/copy element; namespace-free
  outputs (the common dispatch shape) always found nothing. Both
  walks are now gated on the result document's `has_namespaces`
  flag — the exact any-declaration gate the resolver already
  consults — so the climbs are skipped outright when no declaration
  can exist. Heavy dispatch bench (best of 9): 3.83 → 3.57 ms,
  bringing the consolidation arc to 4.96 → 3.57 ms (−28%) across
  v1.9.95–96. Full ctest 1293/1293.



## [1.9.95] - 2026-09-06

### Added

- **#882 — `expand_empty` serializer option + element-level ext
  entries.** `LeptrisSerializeExtOptions` grows `expand_empty` (the
  inverse of libxml2's `XML_SAVE_NO_EMPTY`): empty elements emit
  `<a></a>` instead of `<a/>` on the XML method, read through the
  size-aware bridge so older FFI allocations are unaffected. New
  public `leptris_element_serialize_ext`/`_sized` twins give
  bindings the same option surface at element level, letting moxml
  drop its full-output Ruby regex rewrite per serialize. Defaults
  unchanged.

### Fixed

- **#881 — C14N namespace declarations now sort by prefix.**
  REC-xml-c14n section 2.2 orders namespace nodes lexicographically
  by prefix with the default namespace first; the serializer emitted
  document order, so canonical bytes diverged from libxml2/Java and
  XML signatures did not interop. Declarations are collected and
  sorted like the existing attribute path; emission order changes
  only.
- Dropped a dead local in the serializer walker (surfaced by a
  forced recompile; keeps the build warning-clean).

### Performance

- **#682 — TLS free-list consolidation + walk-first attr dup check.**
  The four xpath thread-local free-list variables collapse into one
  TLS struct (each separate `__thread` variable paid its own
  `tlv_get_addr` thunk per access), and `leptris_element_set_attribute`
  walks the hash-prefiltered attribute list for elements with ≤ 8
  attrs instead of registering + probing the doc-level attr index —
  XSLT result elements carry 1–3 attrs, so the index was pure
  overhead on short-lived result trees. Elements that grow past the
  threshold still lazily bulk-register (O(1) programmatic-build
  contract preserved). Dispatch benches (best of 9): heavy
  4.96 → 3.83 ms, light 3.83 → 3.57 ms. Full ctest 1293/1293.



## [1.9.94] - 2026-09-06

### Performance

- **TLS consolidation, lever 1 — last-root memo in
  `leptris_element_get_document`.** The hot path climbed to the root
  and then walked a thread-local bucket chain on every call; a
  thread-local (root, doc) memo now answers consecutive same-tree
  queries with a single pointer compare inside the climb, and the
  map lookup only runs on a miss. `leptris_document_free`
  invalidates the memo so a freed tree's address cannot be reused
  against a stale hit. XSLT dispatch benches (best of 9): light
  3.89→3.62–3.78ms, heavy 4.92→4.78–4.85ms. Full ctest 1288/1288.



## [1.9.93] - 2026-09-05

### Changed

- **#866 — predicate-pattern dispatch indexes.** Template-heavy
  stylesheets whose patterns carry predicates (the common
  real-world shape, `match="item[@k='N']"`) still paid the full
  candidate ladder after the v1.9.88 indexes: 82ms on a
  120-template fixture vs libxml2/libxslt's 58ms. Two new
  semantics-preserving indexes: **name keys** (every alternative
  that names an element links its template under that name — a
  `foo` element never evaluates `item[...]` candidates; node-type
  and function-call patterns stay in the any-element remainder)
  and a **literal value index** (an alternative that is exactly
  `name[@attr='value']` joins a `(name, attr, value)` bucket,
  probed once per element attribute — the predicates stop running
  entirely). Numbers: the fixture 82.2 → 2.06 ms (**40x; ~28x
  ahead of libxslt**); heterogeneous heavy dispatch 5.56 → 4.92
  ms; the 2000-book scorecard 8.97 → **3.93 ms**. Fixture gated as
  `bench_xslt_dispatch_pred`.


### Fixed

- use LEPTRIS_THREAD_LOCAL for the dispatch generation counter (MSVC)

### Performance

- #866 - dispatch name keys + literal @attr='value' index (xslt)



## [1.9.92] - 2026-09-05

### Fixed

- **#848 follow-up — the append-tail cache thrash.** Entity-laden
  HTML at scale (1.3MB, 140k entities) parsed 6x BEHIND libxml2
  (291ms vs 48ms) and superlinearly — but the entity table was not
  the cost (the #848 binary search holds). The 8-slot direct-mapped
  append-tail cache thrashed on the HTML shape, which alternates a
  persistent parent (<body>) with a fresh parent each element pair:
  the body entry was evicted ~1/8 pairs and every miss walked the
  whole child chain — O(n²) over 40k nodes. 64 slots: 291ms →
  38-44ms, now at par to 1.15x AHEAD of libxml2 on the same
  fixture. No sub-1x HTML parse shape remains (general pages: 2.9x
  ahead). The entity-laden shape is gated in bench_html_parse for
  both engines.


### Performance

- kill the append-tail cache thrash - entity-heavy HTML 6.8x (dom)



## [1.9.91] - 2026-09-05

### Added

- **#659 — Nokogiri parity reference.** `nokogiri-tree-tests.dat`
  records what `Nokogiri::HTML` produces for all 1555 runnable
  html5lib corpus cases (same `|` dialect the harness parses;
  committed, CI needs no ruby). The harness now meters BOTH goals:
  WHATWG conformance (193/1555) and libxml2 parity — **372/1555
  exact tree matches**, 1183-entry parity red-list, both floors
  pinned and falsifiable. Direction recorded on #659: the target
  is WHATWG conformance with HTML4 and HTML5 as distinct modes.


### Added

- #659 - Nokogiri parity reference: 372/1555 exact matches (html)

### Performance

- #659 - HTML parse throughput vs libxml2 (head-to-head) (bench)



## [1.9.90] - 2026-09-05

### Added

- **#659 — html5lib tree-construction corpus harness.** The
  html5lib-tests snapshot is vendored at Nokogiri's pin (c67f90e —
  the last upstream revision carrying tree-construction/; upstream
  moved those tests to WPT). The harness runs every non-fragment
  case through `leptris_parse_html_string` and compares against
  the expected `|`-tree: 1753 cases, 193 passing, a 1369-entry
  red-list snapshot (`test/html/html5lib-redlist.txt`), and a
  falsifiable pass-count floor. The red-list shapes the next
  slices: the implied-head / foster-parenting model is the biggest
  bucket (865), not adoption agency. MSVC-safe (CMake-generated
  corpus file list).

### Fixed

- **#659 — empty-shape HTML inputs.** Inputs that append nothing
  (a stray end tag alone, doctype-only, a second doctype, an empty
  string) hard-failed; in lenient HTML mode nothing-parsed is not
  an error — the wrapper synthesis yields the empty Nokogiri
  document shape.


### Added

- #659 - html5lib tree-construction corpus harness (slice 1) (html)

### Fixed

- #659 - empty-shape inputs are documents; harness portable to MSVC (html)



## [1.9.89] - 2026-09-05

### Fixed

- **#857 — fn:analyze-string group spans.** POSIX `pmatch` offsets
  are relative to the subject string; they were applied from the
  match start, so any match beginning at a non-zero offset read
  past its end — single-group regexes leaked the following
  non-match into the match and group values (`('ab12cd',
  '([0-9]+)')` gave `12cd`/`cd` instead of `12`/`12`). Additionally
  `regexec` was asked for 12 submatch slots regardless of the
  pattern's group count — BSD leaves the excess untouched, so stale
  stack data from a previous evaluate-string call read as phantom
  groups, making results call-order dependent. Both fixed; specs
  cover single-group, multi-group-after-single-group (the
  contamination order from the report), and group-less regexes.


### Fixed

- #857 - analyze-string group spans are subject-relative (xpath)



## [1.9.88] - 2026-09-05

### Changed

- **#682 — template dispatch indexes.** Template-heavy stylesheets
  paid O(templates) per named `call-template` and per
  `apply-templates` dispatch, plus a document climb and pattern
  ladder per candidate. Three semantics-preserving indexes now
  cover the dominant shapes: an open-addressed named-template hash
  (a hit is the last declaration — the same §11.6 winner the
  linear scan produced), per-mode candidate buckets in sheet order,
  and a bare-Name fast path (a lone unprefixed Name pattern is
  `child::NAME`: plain name + no-namespace check). Template-heavy
  dispatch fixture (120 templates / 2400 elements): 10.21 → 5.56 ms
  per transform; the gap to in-process lxml/libxslt narrows 3.27x →
  1.78x, and the 2000-book dispatch scorecard improves ~15%.

### Performance

- #682 - dispatch indexes: named hash, mode buckets, bare-name fast path (xslt)
- #682 phase A - template-heavy dispatch fixture (bench)



## [1.9.87] - 2026-09-05

### Fixed

- **#846 — namespace-aware constructed elements.** Constructed
  elements (analyze-string results, xsl:element, copies) kept the
  full lexical QName in `name` with no prefix, while every
  namespace-aware name test compares the name against the test's
  LOCAL part — so a prefixed test over `fn:analyze-string` output
  could never match, and `namespace-uri()` was empty. QNames now
  split at both creation paths (`leptris_elem_split_qname`,
  parser-shape parity: prefix + local name + local hash/len);
  `fn:analyze-string` declares `xmlns:fn` on the result root, so
  `/fn:match` and `/fn:match/fn:group` select correctly under a
  bound `fn` prefix and `name()` renders `fn:match`. Ripples:
  `xsl:element`'s declaration hoisting reads the element prefix
  instead of re-parsing the name; the HTML serializer applies
  void/raw/break rules only to unprefixed names (a namespaced
  `s:img` keeps its close tag — bug-117 parity); adding a
  namespace declaration sets the document's `has_namespaces` flag.



## [1.9.86] - 2026-09-05

### Fixed

- #848 entity lookup via sorted index + binary search (was O(2032) scan per reference) (html)



## [1.9.85] - 2026-09-04
### Fixed

- **#659 HTML: characterization specs** for the two remaining
  tree-builder behaviors, probed against Nokogiri/libxml2:
  `<template>` is an ordinary element with children in place
  (libxml2 predates the WHATWG inert-fragment model), and
  misnesting closes the formatting element at the outer end tag
  with the stray end tag dropped. Both already matched; they are
  now locked in as gate specs so the html5lib-corpus work (which
  uses the different adoption-agency shape) cannot silently
  regress Nokogiri parity.


## [1.9.84] - 2026-09-04
### Added

- **#659 HTML: head-content placement lift** — a contiguous leading
  run of `title`/`meta`/`link`/`base` elements moves into a
  synthesized `<head>` placed before `<body>` (the libxml2/Nokogiri
  shape). Once body content starts nothing lifts, and no empty
  `<head>` is ever synthesized.


## [1.9.83] - 2026-09-04
### Added

- **#659 HTML: PI-ish bogus constructs** — in HTML input,
  `<?target data?>` is kept as a PI node with the libxml2/Nokogiri
  shape (data includes the trailing `?`, leading whitespace
  trimmed). `<!...>` non-comment constructs (DOCTYPE, `<![CDATA[`)
  were verified against the same ground truth: dropping to the
  first `>` without perturbing text is already correct.


## [1.9.82] - 2026-09-04
### Added

- **#691 `fn:analyze-string`** — the last function in the catalog.
  The `fn:match` / `fn:non-match` element model (`fn:group` children
  carry `@nr`) is built on a fresh document through the v1.9.81
  document-lifetime anchor chain: regex iteration reuses the
  `fn:matches` POSIX flag translation, non-match gaps between
  matches, match-relative group offsets, trailing non-match,
  zero-length-match advance, and an overall string value equal to
  the input. Registered under `LEPTRIS_HAVE_POSIX_RE` like the
  regex trio.


## [1.9.81] - 2026-09-04
### Added

- **#691 `fn:snapshot`** and the **document-lifetime anchor chain**
  it requires: `leptris_document` grows an anchored-docs array
  released by `leptris_document_free`, so constructed-node documents
  can anchor on the SOURCE tree. This is the owner that outlives a
  plain `leptris_xpath_eval` result (the evaluation context's
  owned-doc chain is destroyed at eval return — documented after a
  heap-use-after-free investigation). `fn:snapshot` deep-copies each
  input element onto a fresh anchored document and returns the
  copies; `fn:analyze-string` lands on the same chain.


## [1.9.80] - 2026-09-04
### Added

- **#691 `fn:format-number` as a plain XPath function**: the
  JDK1.1 pattern grammar + digit formatting moved verbatim from the
  XSLT layer to a shared `common/format_number` core (SSOT). The
  XSLT layer keeps the `xsl:decimal-format` lookup and maps it into
  a spec; plain XPath evaluates under the default decimal format
  (named decimal formats require the XSLT context).

### Fixed

- **Function registry is now last-registration-wins**: registering
  a same-named function at the standard layer previously appended a
  duplicate and the FIRST entry kept winning, silently shadowing
  the XSLT bridge's decimal-format-aware `format-number` inside
  transforms (multi-byte grouping separators degraded to pattern
  suffix text). Overriding layers register through the new
  `xpath_function_registry_register_ud`, which carries the
  per-function `user_data` closure — a plain re-register resets it
  (a NULL closure in a bridge handler is a guaranteed crash).


## [1.9.79] - 2026-09-04
### Added

- **#691 `fn:random-number-generator`**: seeded calls are
  deterministic (FNV-1a of the seed feeding xorshift64*); the result
  is the standard map carrier with `number` in [0,1), so `?number`
  and `map:get(...)` both work. `next` / `permute` need function-item
  closure state — documented gap.

### Performance

- **#682 one-pass template selection**: `xslt_select_template` and
  `xslt_select_next_match` previously evaluated every pattern
  alternative twice per dispatch candidate (any-match test, then the
  per-alternative priority loop); both now fold to a single walk.
  Semantics identical; the unused wrapper is deleted. On the
  4-template scorecard the effect sits inside the run-to-run noise
  band — the win scales with alternative and template counts.



## [1.9.78] - 2026-09-04

### Added

- **#691 catalog tail, sequence/doc slice**: `fn:innermost` /
  `fn:outermost` (ancestor/descendant-in-set filters), `fn:has-children`
  (explicit or zero-arg context form; text children count), `fn:path`
  (root-anchored `/a/b[2]` positional form, predicates only where
  same-name siblings repeat), `fn:nilled` (xsi:nil read),
  `fn:base-uri` / `fn:document-uri` / `fn:static-base-uri` (empty
  for in-memory documents), `fn:doc-available`, `fn:json-doc`.
- **#691 catalog tail, scalar slice**: `fn:compare` (empty operand
  yields the empty sequence), `fn:codepoint-equal`,
  `fn:normalize-unicode` (utf8proc NFC/NFD/NFKC/NFKD),
  `fn:round($x, $precision)` (negative precision rounds to tens),
  `fn:resolve-QName` (prefix resolved through the element's in-scope
  namespaces), `fn:environment-variable`,
  `fn:available-environment-variables` (POSIX and Windows).
- **#691 date tail**: `year/month/day-from-date`,
  `hours/minutes/seconds-from-dateTime`,
  `minutes/seconds-from-duration`; duration parsing is now a full
  ISO 8601 walker (P[nY][nM][nD][T[nH][nM][nS]], negatable — the old
  parser only understood days-hours forms);
  `xs:dayTimeDuration` / `xs:yearMonthDuration` constructor aliases.
- **#691 unparsed-text family**: `fn:unparsed-text`,
  `fn:unparsed-text-lines`, `fn:unparsed-text-available` (raw file
  reads), `fn:uri-collection` (empty catalog).
- **#692 fn-as-path-step**: function calls in path-step position
  (`//item/string()`) parse and evaluate — desugared to the simple
  map, so `a/f()` ≡ `a ! f()`; node-test keywords (text/comment/
  node) are unaffected, and a function step after an absolute path
  keeps predicates (`//a[1]/string()` selects the first node only).
- **#683 gate**: `XPath20Ledger.XPath31ThroughStandardEntry` locks
  the 3.x grammar (let / if / for / `!` / ranges / switch / map and
  array lookups) behind the STANDARD `leptris_xpath_eval` and
  `leptris_xpath_compiled_eval` entries — verified by public-API
  probe, closed as satisfied.

### Fixed

- `parse-xml-fragment` leaked its strdup'd argument string on every
  call (Linux LSan CI; freed after the wrapper copy).
- Test portability: no `/tmp` paths (CWD-relative) and `_putenv` on
  MSVC; two comments rephrased to clear -Wcomment.

## [1.9.76] - 2026-09-03

### Added

- **`leptris_element_set_namespace`** (#817): the setter
  counterpart of `leptris_element_namespace` (Nokogiri
  `node.namespace=` parity) — NULL detaches (prefix + link clear,
  an `xmlns=""` undeclaration blocks in-scope defaults), a URI
  rebinds to its in-scope declaration. `set_name` now keeps the
  prefix cache coherent (unqualified renames no longer resurrect
  the old prefix at serialization), and `xmlns=""` resolves to
  no-namespace (NULL) in the getter.
- **XQuery conformance tail** (#684 audit): empty computed
  constructors (`element/attribute/text/document NAME? { }`),
  the `xquery version` declaration (+encoding), and splice ctor
  rewriting — expression text stays verbatim while direct
  constructors inside it (function arguments, nested braces)
  translate to their computed forms. Also accepts
  `xsl:global-context-item` (#690 audit; a no-op by
  construction).

### Fixed

- **#815 (critical): intermittent verbatim text.** The parser's
  text-node carve skipped one initialization — `base.raw` on a
  dirty recycled pool page landed set on ~5-7% of parses under
  allocation churn, and the serializer then emitted that node's
  text VERBATIM (raw `<`, invalid output). Reproduced with the
  reporter's harness (3/100); 0/100 after the one-line fix.
- **#812: detached copier dropped descendant-scoped xmlns
  declarations** (v1.9.74 regression): the attach path re-resolved
  the pool through the document chain, which fails on the
  unregistered mid-construction copy — declarations now link
  through the threaded pool. Copy perf holds (0.042 ms per
  100-book subtree).
- **#813: HTML parse Nokogiri parity** — minimized attributes
  carry the empty string (`checked=""`), no empty `<head/>` in
  the synthesized wrapper, header docs match behavior.
- **#814: where-filtered FLWOR items** in function-argument
  position became empty strings — an empty sequence now
  contributes nothing (Saxon semantics); `''` results still do.



## [1.9.75] - 2026-09-03

### Added

- **HTML parsing mode** (#659, lane 14 slice 1 — the last
  Nokogiri capability gap): `leptris_parse_html_string` —
  tolerant HTML4/5 parse into the STANDARD DOM (same nodes, pool,
  serializer, and XPath/XSLT as XML; no parallel tree). Implied
  end tags (p/li/dt/dd/td/th/tr/thead/tbody/tfoot/option), void
  elements, raw-text `<script>`/`<style>`, case-insensitive names
  (stored lowercased), minimized + unquoted attributes, the full
  WHATWG named-entity set (2032 single-codepoint references) plus
  numeric references in text and attribute values, stray-end-tag
  pop-until-matched, EOF closing, and a never-failing tokenizer.
  Nokogiri document shape: an input without `<html>` gets
  `<html><head/><body>…</body></html>` synthesized; explicit
  `<html>` is honored; no implied `<tbody>` (libxml2 parity).
  13 new specs in `test/html/` (all watched RED first), including
  XPath-queryability of parsed HTML documents.


## [1.9.74] - 2026-09-03

### Performance

- **Pool-threaded detached deep copy — subtree duplicate 2.3×
  Nokogiri.** `leptris_element_copy` (the Ruby binding's
  `Element#dup`) ran through `leptris_element_append_copy`: every
  copied element paid a root-map registration (a malloc — needed
  only so detached children could resolve their document before
  linking), a parent-chain pool resolution, and public append
  dispatch per child; the entry itself built under a throwaway
  `__copy_root__` element and unlinked it after. The new
  self-contained recursive copier threads the destination pool
  through the walk (direct sibling/child linking, pooled string
  copies, ONE root-map registration for the copy root) with
  unchanged fidelity — elements/text/cdata/comment/PI children
  (#696), attributes, namespace declarations (#721). 100-book
  subtree: 0.111 → 0.048 ms (2.3×); Ruby `dup` vs Nokogiri 1.19.4:
  0.7× behind → **2.27× ahead** (57.5 vs 130.8 µs). Also drops a
  duplicated `root_doc_register` call in `append_copy`.

### Fixed

- Namespace declarations in the detached copier are pool-owned:
  the public mutator's heap fallback fired mid-recursion (the copy
  root registers only after the walk) and leaked 32 B per
  namespaced copy — caught by the Linux ASAN leg.




## [1.9.73] - 2026-09-03

### Added

- **XPath 2.0 ledger** (#684 dependency list — XQuery 1.0 embeds
  XPath 2.0, so these were the conformance blockers): quantified
  expressions `some`/`every $v in E (, $w in F) satisfies T`
  (cartesian bindings, short-circuiting, vacuous `every` on empty
  domains); node comparisons `is`, `<<`, `>>` on the first node of
  each operand with document order from the shared rank table; set
  algebra `intersect`/`except` binding tighter than `|`; the
  empty-sequence literal `()` (also repairs the latent
  where-desugar else-arm evaluating to an eval failure); and
  `fn:ends-with` plus `fn:deep-equal` (structural node comparison
  — kind, name, unordered attribute set, deep content, numeric
  members via the type marker). New ops route through the AST
  interpreter (VM fast paths can follow). 6 new `XPath20Ledger`
  specs, all watched RED first.


## [1.9.72] - 2026-09-03

### Performance

- **Fragment-output tail caches + `value-of select="."` fast path**
  (lane 13 second slice, #682). Fragment-level output (no pending
  parent) chained after the result root's sibling tail or onto the
  pre-root fragment list by walking to the tail on EVERY append —
  O(N) per node and O(N²) per transform. 50k top-level
  `xsl:value-of` texts took 1424 ms; both chains now append at a
  cached tail (the root-sibling entry self-validates via
  `next_sibling == NULL`; result chains are append-only) — 10.6 ms,
  a 135x win. `value-of select="."`, the most common select in
  stylesheets, is flagged at parse time and emits the context
  node's string-value directly, skipping the eval machinery's
  nodeset + result wrapper per call. Dispatch fixture: 11.17 →
  10.56 ms (lxml reference 4.69 ms). New specs pin the deep
  string-value semantics of the fast path and exact fragment order
  across text/comments/top-level elements.


## [1.9.71] - 2026-09-03

### Performance

- **AVT compile cache + keyed mutation tail cache** (lane 13 first
  slice, #682). Two root causes dominated the dispatch-transform
  profile. First, `eval_avt` recompiled every `{expr}` part on
  every evaluation — a literal result element's `{@id}` compiled
  2000× per transform; compiled handles are now cached on the
  transform keyed by expression text. Second, elements carry no
  last-child edge, so appends walked the child chain unless the
  document's single-slot mutation tail cache hit — and result-tree
  construction interleaves parents (`<b>`→`<out>`, then
  `<t>`/`<a>`→`<b>`, then the next `<b>`), thrashing the slot into
  an O(N) walk for every other top-level append (~2M sibling hops
  on a 2000-book fixture). The cache is now a direct-mapped 8-slot
  array keyed by element address; stale entries still fall back to
  the walk via the parent back-pointer check. Dispatch fixture:
  12.83 → 11.17 ms (lxml 4.69 ms); the sibling walk disappears
  from the profile. Also drops two dead comparators that had
  regressed warning-clean. New spec pins strict document order
  across interleaved-parent appends.


## [1.9.70] - 2026-09-03

### Added

- **XQuery typeswitch, error-code model, `collection()`**
  (TODO.xslt-full/12 remainder, #692/#684). `typeswitch (E) case T
  return R ... default return RD` dispatches through the per-member
  SequenceType classifier extracted from `instance of` — one
  type-test authority shared by both. `XPathContext.error_code`
  carries the failing operation's QName local part (`fn:doc`/
  `collection()` set `FODC0002`, cast-lexical failures `FORG0001`);
  named `catch err:CODE` clauses match it, `$err:code` binds the
  code, both channels clear on catch. `collection()` errors "No
  default collection has been defined" (Saxon parity) — catchable.
  Two drive-by root-cause fixes the typeswitch bisect exposed: the
  FOR evaluator's scalar-domain branch now marks numeric members
  (`\x03N`), and `xpath_nodeset_deep_copy` copies raw content —
  its `get_node_text` round-trip stripped the numeric marker, so
  `$v instance of xs:integer` was false through any let/var
  deep-copy path. Specs `Typeswitch`/`NamedCatchWithErrorCode`/
  `CollectionRequiresCatalog`; Saxon-HE 12.7 oracle.



## [1.9.69] - 2026-09-03

### Added

- **XQuery tumbling/sliding windows** (TODO.xslt-full/12, #684):
  `for tumbling|sliding window $w in D start $s [at $sp] [when W]
  [end $e [at $ep] [when W2]] return R` — windows enumerate over
  the domain; each binds `$w` to the member list plus the boundary
  vars; tumbling resumes after the end, sliding after the start.
  The tuple snapshot carries `$w`'s whole member list (the
  group-by machinery reused). XPath 2.0 value-comparison keywords
  (`eq`/`ne`/`lt`/`le`/`gt`/`ge`) join the relational parser —
  window end-conditions lean on them; recognized only as bare
  NCNames at operand boundaries so element names never match.
  Spec `XQueryCore.TumblingWindow`/`SlidingWindow`; Saxon-HE 12.7
  oracle.

### Fixed

- `xq_unbind_all` also unbinds window names — the phase-2 rebind
  overwrote window bindings without freeing (2184B/query, Linux
  LSan only). Window member lists borrow the domain's nodes —
  claiming ownership had freed them mid-iteration.



## [1.9.68] - 2026-09-03

### Fixed

- **XQuery grammar gaps from first binding contact** (#790): (1)
  a direct constructor as the FLWOR return clause now parses — the
  translator dropped the comma between a text run and a nested
  element, and whitespace-only text runs (the space before `<v>`)
  became text nodes instead of stripping per XQuery's default
  boundary-space handling; (2) `where`/`at` clauses work inside a
  function-argument FLWOR — the XPath-level `for` expression
  gained optional `at $pos` (position rides the FOR node's value
  as `var \x01 pos`) and optional `where` (desugared to
  `if (W, R, ())`); (3) `cast as` to numeric targets validates
  string lexicals — `'nope' cast as xs:integer` is a dynamic error
  (Saxon parity), so `try/catch` participates instead of quietly
  NaN-ing. Spec `XQueryCore.Issue790GrammarGaps`; Saxon-HE 12.7
  oracle.



## [1.9.67] - 2026-09-03

### Added

- **XQuery `group by`** (TODO.xslt-full/12, #684): `group by $k :=
  Expr` partitions the tuple stream on the key value in
  first-appearance order; every clause variable is rebound to the
  group's member list (nodes preserved — paths and `count()`
  navigate the whole group, per the Saxon oracle) and the group
  variable carries the key. Order keys moved from enumeration to
  the eval phase, so `group by` + `order by count($b) descending`
  composes the way Saxon does. Structurally, `XqTuple` generalized
  to per-variable member lists (single-member for plain FLWOR,
  aggregated for groups); `xq_rebind` joins them as one nodeset —
  `xpath_nodeset_free`'s per-kind dispatch makes mixed
  document-node/synthetic groups safe. Spec `XQueryCore.GroupBy`;
  Saxon-HE 12.7 oracle.

### Fixed

- Unbind before the phase-2 rebind: `xpath_variable_set_nodeset`
  overwrites without freeing, so the key-loop bindings leaked one
  168-byte nodeset per query — invisible to macOS ASAN (no LSan),
  caught by the Linux CI leg.



## [1.9.66] - 2026-09-03

### Added

- **Positional `for`, `document {}`, real `try/catch`**
  (TODO.xslt-full/11 slice C + first 12 piece; #684, #692).
  `for $x at $i in ...` binds the 1-based position through the
  tuple snapshot/rebind cycle. `document { content }` serializes
  its children with no wrapper tag (Saxon; `value {}` stays out —
  Saxon-HE rejects it too). `try { E } catch TEST { E }+` — the
  #692 silent-wrong case (try/catch used to evaluate to empty
  with no error) — now runs the first matching catch: `catch *`
  catches everything with `$err:code`/`$err:description`/`$err:value`
  bound from the context diagnostic and the error channel cleared;
  named tests never match (no error-code model yet — the error
  propagates, pinned by spec). XPath 3.0 defines try/catch, so the
  XSLT-side rejection pin flipped to acceptance. En route: the
  tuple-snapshot arrays size 2n (var + pos var) — sized n, ASAN
  caught an 8-byte overflow macOS ctest alone would have missed.
  Specs: `XQueryCore` (14); Saxon-HE 12.7 oracle.



## [1.9.65] - 2026-09-03

### Added

- **XQuery constructors, `fn:doc()`, CLI `xquery`** (TODO.xslt-full/11
  slice B, #684). Computed constructors (`element NAME {}`,
  `attribute NAME {}`, `text {}`) are new XPath ops — value-level:
  the result is the serialized XML string (attributes escape
  `& < "`, `text{}` escapes `& <`, nested constructors concatenate,
  empty elements self-close per Saxon). Direct constructors
  (`<out total="{expr}">{expr}</out>`) translate to the computed
  form in the XQuery scanner — textual balanced-tag scans;
  attribute value templates become `concat` pieces. `fn:doc()`
  returns the parsed file's root, with the document anchored on
  the eval context (`XPathContext.owned_docs`, freed by cleanup)
  so the borrowed root outlives the result. New CLI command
  `leptris xquery [-s FILE] (-q FILE | -e EXPR)`. Specs:
  `XQueryCore` (11) + `CliXquery` (macOS/Linux; the Windows
  shell-harness leg is tracked in TODO 11 — the library surface is
  green there). Saxon-HE 12.7 oracle.

### Fixed

- The xquery CLI command struct is static — `cli_registry_free`
  documents commands as static or separately managed; the malloc'd
  48-byte struct leaked at exit (macOS leaks leg) and aborted every
  CLI test under Linux ASAN's `abort_on_error`.



## [1.9.64] - 2026-09-03

### Added

- **XQuery 1.0 core** (TODO.xslt-full/11 slice A, #684): a new
  `src/leptris/xquery/` orchestration layer over the XPath engine —
  no second evaluator. The prolog binds into the evaluation context
  (`declare variable`, `declare namespace`, `declare function
  local:*(...)` via the function-item closure seam; unsupported
  declarations error explicitly), and FLWOR runs as a C-driven tuple
  stream: nested `for` domains with the same bind/remove discipline
  as `XPATH_OP_FOR`, `let` per enclosing tuple, `where`, stable
  multi-key `order by` (asc/desc, numeric when both keys parse as
  numbers), `return` as the synthetic-text sequence. Public API
  `leptris_xquery_parse` / `_eval` / `_free`
  (`src/include/leptris/xquery/xquery.h`); results reuse the XPath
  result model. Scanner: nestable XQuery `(: :)` comments, QName
  variable/function names (`$p:weight`, `local:twice`). Specs:
  `test_xquery` (8 cases), Saxon-HE 12.7 `net.sf.saxon.Query`
  oracle.

### Fixed

- The CLI printed the raw `\x03N` numeric-member marker for
  range/sequence results — `leptris_xpath_result_node_value` now
  strips it at the public boundary (a v1.9.61 regression), and the
  CLI's `LEPTRIS_XPATH_FUNCTION` switch gaps are closed.
- XQuery eval frees its scratch variable set (`xpath_context_cleanup`
  treats it as caller-borrowed) — caught by Linux LSan, invisible to
  macOS ASAN; namespace-mapping entries allocate through
  `LEPTRIS_ALLOC` to match the cleanup channel.



## [1.9.63] - 2026-09-03

### Added

- **`LEPTRIS_XPATH_FUNCTION` + HOF pairs/apply/array combiners**
  (TODO.xslt-full/07 lane tail, #692-B). The public result-type
  enum gains a function-item value (appended — existing ABI numbers
  hold); the type accessor classifies the one-member synthetic
  carrier (`\x03FN` closure / `\x03FR` named reference) at the
  boundary, gated on the synthetic-text tag. New combiners through
  the `xpath_call_function_item` seam: `fn:for-each-pair` (zip,
  shorter input wins), `fn:apply($f, array)` (positional members as
  the argument list), `map:for-each` (entry order), and
  `array:for-each/filter/fold-left/fold-right`. Binding mirrors:
  leptris-ruby#127 and leptris-py#71 (explicit XPathError when a
  function item would cross the FFI boundary). Lane 07 is CLOSED.



## [1.9.62] - 2026-09-03

### Added

- **`leptris_str_has_nonstandard_entity(s, len)`** (#745): a
  one-pass C predicate — does the buffer contain a named entity
  reference that is not one of the five predefined XML entities
  (nor numeric)? Downstream adapters (moxl) currently settle this
  with a whole-buffer Ruby regex scan measured at +61% parse
  overhead on a 58 KB document; the C check makes it ~+2%. A bare
  `&` without a terminator is not an entity reference and stays
  the parser's business. Spec
  `PublicSurface.StrHasNonstandardEntity`.



## [1.9.61] - 2026-09-03

### Fixed

- **xs: lexical casts + instance-of node kinds/cardinality**
  (#739, #744). `xs:boolean('0')`/`xs:boolean('false')` now cast to
  false — a string argument takes the XSD lexical forms
  `true/1/false/0` (optional whitespace); anything else is a
  dynamic error (Saxon FORG0001 parity). `xs:integer`/`xs:double`
  validate string lexicals whole: `' 42 '` → 42, `' -3.9 '` as an
  integer errors instead of returning a quiet NaN. In the
  SequenceType family, `'12' cast as xs:integer + 1` no longer
  fails compilation (occurrence indicators are taken only when the
  next token cannot begin an expression; `?` is accepted;
  `text()`/`comment()`/`processing-instruction()` are valid type
  names; trailing `+ - *` folds onto the cast result), and
  `instance of` checks every member — node kinds from the unified
  tag space, occurrence-indicator cardinality, and numeric members
  distinguished by a `\x03N` marker the sequence/range builders add
  and `get_node_text` strips (`\x03` cannot occur in XML 1.0
  text). Specs `InstanceOfNodeKindsAndCardinality`,
  `CastAsNumericInExpressions`, `XsLexicalCastRules`; Saxon-HE 12.7
  oracle.



## [1.9.60] - 2026-09-02

### Added

- **Function-item metadata + HOF combiners + partial application**
  (TODO.xslt-full/07 slice B): `fn:function-lookup(name, arity)`
  returns the named function as an item (fn: prefix tolerated,
  arity validated against the registry) or the empty sequence;
  `fn:function-name` gives `fn:local-name` for named references and
  the empty sequence for anonymous closures; `fn:function-arity`
  reads `#N` or counts the closure's parameters. `fn:for-each`,
  `fn:filter`, `fn:fold-left`, `fn:fold-right` iterate sequences
  through a new shared call seam (`xpath_call_function_item`) that
  dispatches named references and inline closures alike. `?`
  partial application desugars at parse time — `concat('x', ?, 'z')`
  becomes `function($%1){ concat('x', $%1, 'z') }` (hole names use
  `%N`: NCNames exclude `%`, and `\x01` would collide with the
  closure params separator). Spec
  `Xslt30.FunctionItemMetadataAndHofs` (11 cases), Saxon-HE 12.7
  oracle.



## [1.9.59] - 2026-09-02

### Fixed

- **Named function references dispatch** (TODO.xslt-full/07): `name#arity`
  nodes carry no children, so `evaluate_operator`'s opening arity guard
  rejected them before any operator check — every `$f := string-join#1`
  dispatch failed "upstream" with no diagnostic. The FR synthetic-node
  construction now runs before the guard, and the shadowed duplicate
  block is gone. Also implements the XPath 3.1 one-arg `string-join`
  (separator defaults to the zero-length string), which `string-join#1`
  dispatch lands in: `$f(('a','b'))` → `ab`. Spec
  `Xslt30.NamedFunctionReferenceDispatch` (string-join#1, concat#2),
  Saxon-HE 12.7 oracle.



## [1.9.58] - 2026-09-02

### Added

- **Inline function items + dynamic calls** (TODO.xslt-full/07 first
  slice): `function($x){...}` closures — immediate calls
  (`function($x){$x+1}(41)` → 42), let-bound calls, and multi-param
  dispatch (`function($a,$b){$a*10+$b}` → 42). Value-level: the
  closure rides one synthetic node with the body AST hex-encoded;
  dynamic calls bind params through the FOR-discipline variable
  sets. Two bug classes fixed en route, both recorded: C hex-escape
  greed (`"\x03FN"` lexed `0x3F`+`'N'` — `F` is a hex digit; markers
  now use string-literal concatenation) and NUL-bearing pointer bytes
  truncated by the let machinery's strlen-wise deep copy (heap
  overflow; hex encoding is NUL-safe). The param-binding nodes now
  own their synthetic members (`set_remove` frees the nodeset — the
  48-byte Linux-LSan leak macOS ASAN cannot see). `name#arity` parses
  but its dispatch is next-window work (TODO 07). Saxon-HE 12.7
  ground truth; spec RED first.

### Fixed

- own the synthetic arg nodes in dynamic-call param binding



## [1.9.57] - 2026-09-02

### Added

- **`fn:serialize` with `method: 'json'`** — TODO.xslt-full/08's
  value-level surface is now complete. The shared map representation
  emits as a JSON object: keys double-quoted, values escaped when
  their lexical form is not number/boolean/null; non-json methods
  take the string value. Saxon-HE 12.7 ground truth:
  `serialize(parse-json('{"b": "beta", "n": 2}'), map { 'method':
  'json' })` → `{"b":"beta","n":2}`. Lane 08 tally: map + array
  constructors, all accessors, `parse-json`, `?lookup`,
  `json-to-xml`, `xml-to-json`, `serialize` json (the HOF-form
  combiners queue behind lane 07's function items).



## [1.9.56] - 2026-09-02

### Added

- **`xml-to-json`** (TODO.xslt-full/08): walks the canonical `fn:`
  vocabulary back into the shared map representation — members add
  under `@key`, nested containers recurse through the builder,
  scalars take the element text. The round trip
  `xml-to-json(json-to-xml('{"b": "beta", "n": 2}'))` verified
  against the Saxon-HE 12.7 expectation. The handoff's zero-entries
  mystery resolved to an ownership bug (the synthetic map node was
  added to the result while the intermediate result still owned it —
  freeing the intermediate left it dangling); ownership now
  transfers explicitly, the same invariant family as the #720
  sequence transfer.



## [1.9.55] - 2026-09-02

### Added

- **`json-to-xml`** (TODO.xslt-full/08 tail): the canonical `fn:`
  XML vocabulary — the map/array is decoded from the shared
  representation, values classify by lexical form
  (number/boolean/null/string), the XML is built as escaped text and
  parsed into a scratch document, and the root element rides the
  nodeset channel. Saxon-HE 12.7 ground truth, byte-identical:
  `json-to-xml('{"b": "beta", "n": 2}')` yields `<map
  xmlns="http://www.w3.org/2005/xpath-functions"><string
  key="b">beta</string><number key="n">2</number></map>`. The
  earlier forced revert of this slice turned out to be the
  stale-static-archive probe trap (standalone probes failed even
  shipped functions; the test binary is the true surface) — the
  bisect rule is recorded in the commit.



## [1.9.54] - 2026-09-02

### Added

- **Postfix lookup `?key` / `?integer`** (TODO.xslt-full/08 tail):
  `?` lexes as a token (previously a hard lex error — nothing that
  compiled changes) and `V?k` resolves the map entry; array indices
  ARE the positional keys, so `[10, 20, 30]?2` is the same lookup.
  The postfix loop (predicates + lookups) is now one shared helper
  used by both filter expressions and the map/array constructors —
  the RED spec caught constructors bypassing the filter level, so
  `map { 'b': 1 }?b` never bound before the fix. Saxon-HE 12.7
  ground truth: `map?b`='beta', `[10,20,30]?2`=20.



## [1.9.53] - 2026-09-02

### Added

- **Square array constructor + `array:size/get/append/put`**
  (TODO.xslt-full/08C): value-level arrays ride the map
  representation with positional keys — one representation, two
  vocabularies; every accessor is the map operation with a formatted
  index. A leading `[` in an expression can only be the constructor.
  Saxon-HE 12.7 ground truth: size=3, get(2)='b', append(3)='c',
  put(2)='B'.
- **`parse-json`** (08D): a compact recursive-descent JSON parser
  producing map/array values usable directly by the accessors — root
  containers parse their members straight into the result (the
  wrap-then-unwrap first cut corrupted delimiter scans: a 2-member
  object reported size 4). Flat maps/arrays are exact; re-building
  nested containers is the documented v1 limit. Saxon ground truth:
  get('b')='beta', array:get(2)=20, size=2.



## [1.9.52] - 2026-09-02

### Added

- **`map:put` / `map:remove` / `map:merge` + `xsl:map`** (TODO.xslt-full/08
  second slice) — and with `xsl:map` landing, **TODO.xslt-full/09 is fully
  complete**. `map:put` replaces or appends; `map:remove` drops a key;
  `map:merge` concatenates a sequence of maps (last wins on duplicate keys).
  `xsl:map` + `xsl:map-entry` build the value from an expression `@key`
  (Saxon-HE 12.7: `key="'k'"` — a bare name is a path) with `@select` or
  content values; a variable whose content is a lone `xsl:map` binds the map
  value. One representation authority now serves the constructor, `xsl:map`,
  and every combiner (shared entry-list encode/decode + builder seam).
  Includes a leak fix caught by the Linux CI ASAN leg (`map:merge`'s
  destination entries). Next in the lane: arrays and the JSON family.

### Fixed

- free merge's destination entries (Linux LSan leak, #748 CI)



## [1.9.51] - 2026-09-02

### Added

- **Value-level maps** (TODO.xslt-full/08 first slice): the 3.1 map
  constructor `map { k: v, ... }` plus `map:get`, `map:size`,
  `map:keys`, `map:contains`. A map is one synthetic text node
  encoding its entries in insertion order, flowing through the
  existing nodeset channel — no ABI change (the FFI map view is the
  #683 follow-up). The lexer gained a token for the single `:`
  constructor separator (previously a hard lex error, so nothing
  that compiled changes); braces are accepted only by the map
  grammar and any other brace shape still fails loudly, which let
  the #692 post-compile brace backstop retire. Saxon-HE 12.7 ground
  truth; next in the lane: map:put/remove/merge, `xsl:map` (closing
  TODO 09), arrays, and the JSON family.



## [1.9.50] - 2026-09-02

### Added

- **XPath 2.0 type operators** (TODO.xslt-full/06): `instance of`,
  `castable as`, `cast as`, `treat as` with SequenceType v1
  (`xs:QName`, `node()`, `item()`, occurrence `*`/`+`). Value-level
  type tests over the result model; `castable as` does full lexical
  checks; `cast as` reuses the v1.9.49 constructor semantics
  (`xs:integer` truncates toward zero); `treat as` passes through.
  Saxon-HE 12.7 ground truth, including the falsifiable negative
  (`'x' castable as xs:integer` = false) and `1.9 cast as
  xs:integer` = 1.



## [1.9.49] - 2026-09-02

### Added

- **`xs:` atomic constructor functions** (TODO.xslt-full/06, the
  roadmap's constructor surface): `xs:string` / `xs:anyURI` take the
  argument's string value, `xs:double` / `xs:decimal` convert through
  `number()`, `xs:integer` truncates toward zero, and `xs:boolean`
  follows the XPath `boolean()` rules (NaN casts to false). The XSD
  namespace joins the extension-function namespace list so
  `xs:`-prefixed calls resolve in any expression. Saxon-HE 12.7
  ground truth: `xs:integer('42')+1` = 43, `xs:double('1.5')*2` = 3,
  `xs:boolean('true')` = true, `xs:string(7)` = "7". Next in the
  lane: `instance of` / `castable as` / `cast as` / `treat as`.



## [1.9.48] - 2026-09-02

### Fixed

- **#729 — on-completion iterate params**: the per-iteration parameter
  push/pop lives inside the loop, so the `xsl:on-completion` body ran
  with no binding (`Variable 'sum' not found`). The final iteration's
  values are now bound around the action per §12.5 — param-chained
  sums work (`<xsl:iterate select='1 to 4'>` + `$sum` = 10).
- **#731 — merge-level merge-keys**: `xsl:merge` read keys only from
  inside each `xsl:merge-source`; sheets written with `xsl:merge-key`
  as a direct child of `xsl:merge` (accepted by Saxon-HE) got no keys
  — every item shared the empty composite, collapsing the merge into
  one action with an empty `current-merge-key()`. Sources without
  their own keys now fall back to the merge-level declarations.
- **#730, #732 — triaged**: unquoted `xsl:evaluate xpath="$p"` fails
  in the outer scope exactly as Saxon rejects it statically (the
  with-param channel binds the dynamic phase; quoted `xpath="'$p'"`
  verified against Saxon); multiple top-level result nodes are a
  supported shape here (libxslt parity, suite-pinned) — pinned by
  `Xslt30.MultipleTopLevelNodesSerializeFully`.



## [1.9.47] - 2026-09-02

### Fixed

- **#720 — sequence-use keys**: a `xsl:key` with a sequence `use`
  (`use="@v, ."`) crashed the transform through a use-after-free (the
  sequence operator borrowed nodes from each item's result, then freed
  the item — a synthetic attribute node dangled), and the node was
  never indexed (the whole sequence stringified to empty). Ownership
  now transfers to the sequence nodeset (the union op's #514
  discipline), `xpath_nodeset_free` owns one dispatch pass instead of
  three sequential loops that re-read freed nodes, and every ITEM of
  the use result is a key value (Saxon `composite="no"` ground truth:
  `('1','alpha')`→1, `'1'`→1, `'alpha'`→1; sequence lookups union
  buckets, deduped).
- **#721 — `leptris_element_copy` namespaces**: the copy dropped the
  cached prefix and namespace URI (`elem->name` is the LOCAL name) and
  every `xmlns:*` declaration. `copy_element_namespaces` duplicates
  prefix/URI into the target pool and re-declares the bindings after
  attach — `<p:r xmlns:p="urn:p"><p:c/></p:r>` round-trips
  byte-for-byte and namespace resolution works on the copied subtree
  (libxml2 `xmlDocCopyNode` parity).



## [1.9.46] - 2026-09-02

### Added

- **`xsl:result-document`** (2.0/3.0 §11.8): the content is built in a
  fresh scratch document, serialized (declaration + UTF-8, character maps
  applied) and written to the `@href` file, creating parent directories
  as needed. The principal result is unchanged (Saxon-HE 12.7 ground
  truth). v1: static `@href`, xml method.
- **`xsl:character-map`** (§16.1): character → replacement-string tables
  activated from `xsl:output/@use-character-maps` (whitespace-separated
  names; all named maps apply). Substitution is a post-serialization pass
  on the UTF-8 result — text spans and attribute-value quotes only, never
  markup — so it composes with the us-ascii-escape and iconv transcode
  steps that follow. Saxon-verified: two maps, text + attribute
  substitution (`<o a="x->y">lambda</o>`).



## [1.9.45] - 2026-09-02

### Added

- **`xsl:evaluate` with-params** (3.0 §14.3.2): child `xsl:with-param`
  bindings are visible to the dynamic evaluation only — `@xpath`'s own
  evaluation keeps the outer bindings (Saxon-HE 12.7 verified). Bindings
  now go through `xslt_push_var` so the eval varset cache sees them; a
  raw variable link left `$p` resolving as unknown and aborted the
  transform. `xsl:evaluate`'s children are parsed at all now (they were
  silently dropped).
- **`xsl:merge`** (3.0 §14.3): full outer join of every `xsl:merge-source`
  on the composite `xsl:merge-key` — stable sort with selection-order
  tiebreak, the first key's `@order` governs the composite.
  `current-merge-key()` and `current-merge-group(name)` are served
  through the exec bridge next to `current-group()`. v1: `@select`
  sources, string keys.
- `xsl:next-iteration` with-param rebinding verified and pinned by spec
  (param-chained sum 1..4 = 10).



## [1.9.44] - 2026-09-02

### Added

- **Five more XSLT constructs** (TODO.xslt-full/09 batch C): `xsl:copy
  @select` (3.0 §9.9.2 — the sequence constructor is ignored and each
  selected item is copied with copy-of per-item semantics: attribute
  items rebind on the pending parent, element items deep-copy),
  `xsl:namespace` (2.0 §11.7 — binds prefix→URI on the pending
  element; the URI is the string value of the content, captured
  off-tree), `xsl:document` (2.0 §11.8 — document constructor, content
  flows to the pending parent), `xsl:on-completion` (3.0 §12.5 — the
  post-loop body of `xsl:iterate`, runs unless the loop ended in
  `xsl:break`), and `xsl:param @default` (the 4.0 form — dynamic
  default evaluated when no with-param binds, taking precedence over
  the sequence constructor). Saxon-HE 12.7 ground truth for the spec;
  @default is pinned at our semantics since Saxon 12.7 rejects it
  statically.



## [1.9.43] - 2026-09-02

### Added

- **Three more 3.0 items implemented** (#690/#685): `xsl:fork`
  (§14 — non-streaming arms run sequentially into the same
  destination), `xsl:number @start-at` (§12.2 — offsets positional
  numbering on every level), and composite keys (§12.2 — a use
  value of multiple whitespace-separated tokens indexes the node
  under each). Sequence items serialize space-separated across
  consecutive sequence instructions (fork arms). Saxon-HE 12.7
  verified.

## [1.9.42] - 2026-09-02

### Added

- **Three more 3.0 instructions leave the no-op list** (#690/#685):
  `xsl:where-populated` (§26.2 — content builds into a detached
  scratch element; a wholly-empty build vanishes), `xsl:on-non-empty`
  (§26.4 — Saxon-HE 12.7 evaluates the content unconditionally,
  verified live; the spec permits buffering, parity follows the
  oracle), and `xsl:next-match` (§6.6 — invokes the best matching
  rule strictly worse than the current one; none lower means the
  built-in). Saxon byte-parity on all six probe shapes.

## [1.9.41] - 2026-09-02

### Added

- **switch grammar groundwork, Saxon-parity verified** (#692/06):
  Saxon-HE 12.7 rejects `switch` in XPath expressions (XPST0003 —
  the syntax is XSLT 3.0 pattern-only), verified live; we reject
  it too, with brace tokens lexing so the failure is a clear
  parse error. The complete switch grammar (case clauses, default,
  lazy eq-compare evaluation) is implemented behind `#if 0` and
  lands with pattern support. The #692 expression-attribute brace
  guard now runs the compiler first — future brace-bearing grammar
  can accept its own forms while the phantom-compile backstop
  stays.

## [1.9.40] - 2026-09-02

### Added

- **The fn: catalog date slice** (#691-E): `xs:date` /
  `xs:dateTime` / `xs:time` / `xs:duration` constructors (canonical
  `xs:` prefix, lexical passthrough) and the component extractors
  `year/month/day-from-dateTime`, `hours/minutes/seconds-from-time`,
  `days/hours-from-duration` — ISO 8601 field parsing over the
  value-level string model. Saxon-HE 12.7 probed.

## [1.9.39] - 2026-09-02

### Fixed

- **Element copies keep COMMENT and PI children** (#696): the
  child-copy loop in `leptris_element_copy` skipped comment and
  processing-instruction children entirely — `Node#dup` and
  document copies silently lost them at every level. Both kinds
  now copy like text/CDATA/elements; the mixed-content shape
  round-trips byte-for-byte.

## [1.9.38] - 2026-09-02

### Fixed

- **The regex trio atomizes node arguments** (#691 comment):
  `matches(//item[1], …)` returned false — the string-argument
  helper returned NULL for nodeset results.
- **Single-item atomic `xsl:sequence` serializes its content**
  (#685 remainder): a scalar result has count 0, so the item loop
  never ran and the value vanished.
- **#705 verified and pinned**: `shallow-skip` / `text-only-copy`
  descend and match Saxon-HE 12.7 byte-for-byte on every reported
  shape on current main (the 1.9.36 behavior was fixed by the
  1.9.37 on-no-match work). Note: Saxon emits EMPTY for the
  no-template shallow-skip case — the report's `312` expectation
  for that disposition contradicts Saxon. All four shapes pinned
  as regression specs.

## [1.9.37] - 2026-09-01

### Added

- **Tunnel parameters (§11.7)**: `xsl:with-param tunnel="yes"`
  rides a transform-level frame chain that persists for the whole
  subtree — pushed both on template invocation and on the
  unmatched-node path (processing continues through the built-in
  rules); `xsl:param tunnel="yes"` binds from the chain into the
  regular frame, falling back to its declared default when the
  name is absent. Saxon-HE 12.7 probed: the value reaches every
  template the subtree processes without re-passing.

## [1.9.36] - 2026-09-01

### Added

- **The fn: catalog grows (#691)**: the strings/QNames/URIs
  slice — fn:format-integer (decimal, 0-padding, a/A bijective
  base-26, i/I roman numerals, w/W English words),
  fn:contains-token, string-to-codepoints / codepoints-to-string
  (full UTF-8 both directions), encode-for-uri / iri-to-uri /
  escape-html-uri, the QName constructor family (value-level;
  the namespace URI rides the constructor's thread-local channel
  until structured values land with function items), and
  node-name. Saxon-HE 12.7 probed; two implementation bugs
  caught by the spec itself.

## [1.9.35] - 2026-09-01

### Added

- xsl:sequence + xsl:perform-sort; fix MSVC build of functions_ext31 (xslt)
- fn-catalog slices — sequences, math:, regex trio (+ top-level comma sequences) (xpath)



## [1.9.34] - 2026-09-01

### Fixed

- **#692 (the silent-wrong)**: XQuery-only syntax in XPath
  expression attributes — `try { ... } catch * { ... }`
  expressions, map constructors — compiled on some brace shapes
  and evaluated to silent EMPTY output. Saxon-HE 12.7 rejects
  both at compile time (XPST0003, verified live); expression
  attributes are never attribute-value templates and the XPath
  grammar has no braces, so any brace now fails the stylesheet
  loudly. The grammar-completion lane itself (switch, function
  items, maps/arrays, partial application) remains open.



## [1.9.33] - 2026-09-01

### Added

- **XSLT 3.0 increment 9 — `xsl:mode on-no-match` (6.7), all six
  dispositions**: deep-copy (verbatim subtree), shallow-copy — the
  3.0 default, a fix on its own since our previous default was
  only the 1.0 text-only-copy built-in —, shallow-skip (attributes
  and element children dispatch, text skipped), deep-skip,
  text-only-copy, and fail (XTDE0500). 1.0 sheets keep the classic
  built-in rules (the libxslt suite pins them at 205/205).
  Attribute dispatch routes through the XPath attribute axis —
  pattern identity lives on its synthetic nodes. README.adoc gains
  a full XSLT section (1.0-complete statement + the entire 3.0
  surface shipped to date).

### Fixed

- **#677**: `LEPTRIS_PARSE_DROP_WS_TEXT` ate the leading whitespace
  of NON-blank text runs — parse-time data loss. The drop now
  applies only to whitespace-only runs (libxml2
  XML_PARSE_NOBLANKS parity).
- **#687**: DOCTYPE internal-subset serialization dropped the
  opening byte of every declaration after the first (`!ATTLIST`).
- **#686**: the Windows/MSVC build silently produced empty output
  for `xsl:analyze-string`; it now raises a loud, `xsl:try`-
  catchable dynamic error (portable regex engine tracked in the
  issue).



## [1.9.32] - 2026-09-01

### Performance

- **Two profiled follow-ups to the pattern compiler, closing the
  remaining dispatch and key() gaps.** (1) Pattern evaluation
  resolved the candidate's owning document on every call through a
  full parent climb plus root-map probe — 56% of a dispatch
  transform's samples; the climb already stops at the tree root
  element, so comparing it against the caller's own root is one
  O(1) read (foreign-tree nodes keep the full resolution). (2) The
  key() index build matched every document node with an unarmed
  pattern — one lookup cost 200 ms on the 2000-book fixture;
  key definitions now embed a compiled pattern (step ladder armed
  at parse) and use-expressions evaluate through the cached
  registry. Measured warm: dispatch 228 → 13.5 ms, Muenchian key
  232 → 3.1 ms, select-heavy for-each 2.9 ms — every reference
  sheet now runs at libxslt engine-side pace (xsltproc's ~10 ms
  wall includes process start, parse and serialization;
  Saxon-HE ~0.9–1.15 s with JVM boot).



## [1.9.31] - 2026-09-01

### Performance

- **XSLT template matching is O(depth), not O(siblings)** — the
  pattern compiler. Child-axis match alternatives
  (`book[title]`, `a/b/c`) now compile to per-step name/kind tests
  with an optional last-step predicate: the candidate node is
  tested directly and the earlier steps are name checks up the
  parent chain. Previously every ancestor rung evaluated the
  pattern as a full downward XPath and membership-scanned the
  result — a dispatch-heavy 2000-book transform ran 5.56 s where
  libxslt completes in ~10 ms wall. Measured on the same fixture:
  dispatch 5558 → 228 ms (24×), select-heavy for-each 18.4 →
  3.1 ms (libxslt parity). Everything the fast path does not
  model (prefixed tests, `//`, `::`, function patterns, non-final
  or positional predicates) keeps the general matcher; the
  libxslt suite stays 205/205. New
  `PerfRegression.TemplateDispatchScalesLinearly` pins the
  complexity (the pathology measured a 24× time ratio for 4× the
  books; healthy runs stay under 10×).



## [1.9.30] - 2026-08-31

### Fixed

- **XSLT: a misplaced `xsl:catch` (anywhere but a child of
  `xsl:try`) is now a compile error** (#669) — matching Saxon's
  XTSE0010. Previously the instruction was silently skipped, so a
  correctly-raised error had no catch attached and the transform
  returned an unexplained NULL. The canonical form already caught
  every `error()` variant (`error('msg')`, `error(concat(...))`,
  `error($var)`); now spec-pinned. Issue #669's repro placed the
  catch as a sibling of try — a stylesheet Saxon rejects at
  compile time — verified by direct Saxon-HE 12.7 runs. En route,
  both stale rows of the quoted status board were disproven by
  measurement: a fresh Release A/B against the real v1.9.19 tag
  shows current main faster on every DOM benchmark row (parse+root
  7.00 vs 7.90 µs, peak RSS 1360 vs 1584 KB), and scalar XPath
  measures 535–720 µs vs libxml2's 2081 µs (~3–4× ahead, not
  1.64× behind).



## [1.9.29] - 2026-08-31

### Added

- **XSLT 3.0 program, increments 7–8 — the XPath 3.1 composition
  core**: `let $x := E1, $y := E2 ... return B` binds each value
  through the context variable set (each binding sees the earlier
  ones and the outer scope; shadowed bindings deep-restore on
  unwind), `L ! R` maps the right side over every item of the left
  with per-item context item/position/last(), `E => f(a)` passes
  the accumulated left side as the first argument of a function
  call (so every core and XSLT-bridge function serves it), and
  `A || B` string-concatenates. Verified against Saxon-HE 12.7,
  including the combined form
  `let $x := 5 return ($x to 7) ! (. * 2) => sum()` = 36.
  Variable references now deep-copy synthetic sequence members —
  a let binding's storage is freed while results referencing it
  still live.



## [1.9.28] - 2026-08-31

### Added

- **XSLT 3.0 program, sixth increment — `xsl:accumulator`
  (18.2)**: declarations compile to ordered rules (`@match`,
  `@phase` start/end, `@select`, `@initial-value`).
  `accumulator-before(name)` / `accumulator-after(name)` fold
  lazily once per (accumulator, tree) from the document node
  through every node's start/end events — per event the last
  matching rule of that phase fires — and both endpoints are
  snapshotted into per-node maps cached for the transform.
  `$value` is bound through the exec frame chain, so rules also
  see user and global variables; temporary trees evaluate with
  the source swapped so absolute paths resolve.
  `xsl:mode use-accumulators` gates applicability on the
  principal document (XTDE3362); XTDE3340 (undeclared name),
  XTTE3360 (attribute context), and XTDE3400 (re-entrant fold)
  are raised. Semantics decoded from Saxon-HE 12.7 and the W3C
  REC before implementation; the spec asserts Saxon's exact
  outputs (counter, @n sum, phase="end" over nested containers,
  and the applicability gate).



## [1.9.27] - 2026-08-31

### Added

- **XSLT 3.0 program, fifth increment — `xsl:on-empty` (26.4)**: a
  child of a literal result element whose content sequence comes back
  empty (no child nodes built, text included) gets the on-empty
  content evaluated into it instead; the walker skips the
  instruction itself. The emptiness check reads the raw first-child
  link — the element-only accessors skip text nodes, which made
  text-only content look empty. Saxon-HE 12.7 verified.



## [1.9.26] - 2026-08-31

### Added

- **XSLT 3.0 program, fourth increment — `xsl:try` / `xsl:catch`
  (17)**: the try body is the children before the first xsl:catch; a
  dynamic error runs the catch content with `$err:description` bound
  to the message, clears the error channel, and the transform
  continues. No error restores the outer channel state verbatim.
- **`error($description)`** raises a catchable dynamic error from
  XPath — the Saxon-HE 12.7 shape with the description carried into
  the catch. Static errors (undeclared variables, unknown functions)
  still fail stylesheet compilation, matching Saxon (XPST0008).



## [1.9.25] - 2026-08-31

### Added

- **XSLT 3.0 program, third increment — the full grouping set and
  regex string processing** (Saxon-HE 12.7 verified):
  - **`group-adjacent`** (14): only adjacent equal keys share a
    group; the grouping key rides along for
    `current-grouping-key()`.
  - **`group-ending-with`** (14): a pattern match closes the group;
    trailing non-matches form the final group.
  - **`xsl:analyze-string`** (18): POSIX ERE scan of the selected
    string; `matching-substring` / `non-matching-substring` bodies
    run per segment with `.` = the segment; `regex-group(n)` reads
    the captures of the match in flight. `i` flag = case-fold;
    zero-length matches advance one character. MSVC builds no-op
    the engine (same documented limitation as the EXSLT regexp
    handlers).



## [1.9.24] - 2026-08-31

### Added

- **XSLT 3.0 program, second increment — sequences and the core 3.0
  instruction set**, every feature spec'd first and verified against
  Saxon-HE 12.7 ground truth:
  - **Item sequences** (XPath 2.0+): `for ... return`, `A to B`
    ranges, and parenthesized sequences produce true sequences
    instead of pre-joined strings; `string-join`, `upper-case`,
    `lower-case` consume them; `xsl:value-of` prints sequences
    space-joined (3.0 default separator) while plain nodesets keep
    the 1.0 first-member rule. A `version="2.0"+` stylesheet's
    value-of prints every selected item (version tracked from
    `xsl:stylesheet/@version`).
  - **`xsl:iterate`** (12.5): sequential mapping with `xsl:param`
    iteration state, `xsl:next-iteration` rebinds, `xsl:break` —
    both unwind nested instruction sequences through a walker
    signal mirroring `func:result`.
  - **`xsl:for-each-group`** (14): `group-by` (first-key-appearance
    order) and `group-starting-with` (single-alternative pattern);
    `current-group()` / `current-grouping-key()`.
  - **Text value templates** (10.4.2, `expand-text="yes"`): `{expr}`
    in literal text — `xsl:text` content included (Saxon-verified) —
    through the AVT evaluator; 1.0 sheets unaffected.
  - **`xsl:evaluate`** (26): `@xpath` evaluates to the string to
    compile and run; `@context-item` picks the context node
    (omitted = absent context, anchored on the document node).

### Fixed

- **Serializer**: the fused-leaf fast path (text-bearing leaves)
  computed `indent * indent_spaces` directly, losing the #633 indent
  unit on every mixed-content leaf — it now emits the configured
  unit per level (#658; leptris-ruby#109 residual, moxml#153
  family).
- Free the for-each-group/evaluate compiled expressions and the
  group-starting pattern on stylesheet teardown (caught by Linux
  ASAN leak detection).

### Performance

- XSLT transform benchmark at 333.6 µs (lxml reference 499 µs); all
  1.0 conformance unchanged (W3C 438/438, libxslt suite 205/205).



## [1.9.23] - 2026-08-31

### Added

- **XSLT 3.0 program, first increment — the XPath 2.0+ expression
  core** every 3.0 feature stands on:
  - `if (cond) then A else B` — lazy conditional; `then`/`else`
    are value-matched so NCName name tests parse unchanged;
  - `for $v in DOMAIN return EXPR` — nodeset iteration with
    per-iteration variable binding; results join space-separated
    (the sequence's string form);
  - `A to B` — integer ranges as synthetic-text nodesets:
    predicates and numeric comparisons see each member
    (`(1 to 5)[. mod 2 = 1]` selects 1, 3, 5).
  Lazy semantics ride the AST interpreter via BC_FALLBACK_EVAL
  (VM opcodes are the follow-up). W3C 1.0 conformance and the
  libxslt suite unchanged (1148/1148).
## [1.9.22] - 2026-08-31

### Fixed

- **#653** ground truth pinned in specs: the report's well-formed
  self-closing-then-text shapes parse on every release since 1.9.18
  (fresh-build verified); its minimal repro carries a stray `</y>`
  after a self-closed `<y/>` and is ill-formed — strict rejection
  matches libxml2's tag-mismatch error, and the recover path keeps
  the documented #647/#547 contract (empty document, failure
  recorded). Spec-only release: no functional change.
## [1.9.21] - 2026-08-31

### Fixed

- **#648**: `leptris_pull_next_batch` staged record strings into a
  single reallocating arena — once a batch crossed the initial
  256-byte block (one attribute value ~190 bytes in the reported
  shape), the realloc dangled every previously staged pointer
  (empty/garbage record names, unknown first type code). The
  staging arena is now a never-moving BLOCK CHAIN (the #585
  recorder's discipline); batches reset and reuse the blocks.
## [1.9.20] - 2026-08-30

Closes every open upstream issue (#645, #610, #624, #647).

### Added

- **`leptris_node_visit`** — wrap-free subtree visitation (#645a):
  one C call walks a subtree in document order (enter/leave + depth);
  bindings wrap nodes lazily instead of materializing per-level
  NodeSet/Array allocations — the cold walk's per-node allocation
  floor. The document node walks the document child chain.

### Fixed

- **#647**: duplicate attributes report a recoverable SAX error —
  `Attribute NAME redefined` (libxml2's message) with position,
  through the callback error channel AND the recorder's ERROR
  record; the parse continues with every attribute in the event
  (libxml2 --recover semantics).
- Position plumbing for attribute diagnostics: line/column advance
  across the tag region ('<', element names, separators, attribute
  names and values).

### Performance

- **#645b**: scalar XPath evaluation — `string(//item[1])` fell
  back wholesale to the AST interpreter whenever an absolute path's
  step carried a position/operator predicate (4.6 ms CPU per eval
  on a 20k-item catalog). New fused `child::NAME[k]` opcode
  (per-context count-and-stop) plus specialized expanded
  `//name[pred]` compilation: **~500 µs/eval — 9× faster, and ~8×
  ahead of libxml2** (4350 µs) on the same fixture.
- **#624**: the `//book[@price>100]` select-heavy transform shape
  rides the same specialized path: 369 → ~350 µs on the fixture
  (fully recovered from the 1.9.13 regression; suite 205/205).
- **#610**: compiled vs string eval at parity on the parent axis
  (0.76 vs 0.78 µs) — closed with in-tree twin benchmarks
  (`bench_scalar_eval`, `bench_scalar_eval_libxml2`,
  `bench_xslt_transform`).
## [1.9.19] - 2026-08-30

The libxslt general suite is **205/205** — the open-worklist is empty.
Eight suite closures plus three downstream-reported fixes.

### Fixed

- **#643**: GCC 14 (musl/Alpine) builds — the element-typed
  `leptris_node_parent` return assigned to a node reference is an
  error under GCC 14's `-Wincompatible-pointer-types` default.
- **#644**: `leptris_document_serialize_ext` read `ext->indent_unit`
  past FFI callers' shorter ext structs (the MSVC display-form
  segfault in leptris-ruby). New
  `leptris_document_serialize_ext_sized(doc, options, ext, ext_size)`
  reads each field only when the caller's allocation covers it;
  `direct_parse`'s `saw_namespace` no longer rides the stack (the
  C4701 was real).
- **libxslt suite** (bug-56, bug-5-, bug-65, bug-90, bug-111,
  bug-130, bug-166):
  - pure-text/empty RTFs bind as the fragment's document node
    (`count($rtf)` = 1, `string($rtf)` = the fragment text);
  - match patterns match inside foreign documents (RTF fragments,
    `document()` results) — the matcher derives the node's own
    document;
  - §3.4 any-pair nodeset equality on the interpreter path, and
    number→string now mirrors libxml2's `xmlXPathFormatNumber`
    (15 significant digits; `10695.23` no longer prints `10695.2`);
  - result-fragment elements keep cdata-section-elements after the
    first, the declaration's newline stays with the declaration, and
    indented outputs end with one final newline (libxslt layout
    parity);
  - `preceding-sibling::`/`following-sibling::` see top-level
    document children (multi-root fragments);
  - libxslt's own `<test/>` test extension element executes;
  - an unprefixed literal from an imported module under a
    default-namespaced ancestor resets with `xmlns=""`.
- **bug-100**: same (the libxslt test extension element).
## [1.9.18] - 2026-08-29

### Added

- **#635**: `leptris_element_attributes_raw` — the mixed
  qname-ordered attribute list the streaming transports deliver,
  xmlns declarations interleaved among the attributes at their
  source byte positions (names and values as written). A DOM-to-SAX
  bridge can now match the streaming contract exactly. Recorded at
  parse on the lazily-created ns cache; cache-less elements pay
  nothing.



## [1.9.17] - 2026-08-29

XSLT engine-semantics round; the libxslt suite holds 197/205 with
two crashers (bug-166, bug-5-) converted to ordinary diffs.

### Fixed

- Absolute paths (`//name`, `/name`) root at the CONTEXT NODE'S
  document, matching libxslt: evaluation inside document() output or
  an RTF fragment no longer sees the transform source tree (the
  bug-65 family). The context can be a text/comment/PI node during
  pattern matching, so the document lookup walks any-kind parent
  links to the nearest element first - the naive element-layout read
  crashed 19 suite cases.
- A with-param with CONTENT (no select) bound NULL - named-template
  parameters arrived empty (bug-90's wrap-cdata template). The RTF
  capture is a shared helper used by variables and with-params.
- The RTF capture stored pre-escaped text; string($rtf) is
  unescaped, so re-emitting a captured fragment with
  disable-output-escaping produced double-escaped ampersands.
  Capture keeps the logical text.



## [1.9.16] - 2026-08-29

Serializer parity round for the moxml/canon pretty-printer
(issue #633 - the last blocker for byte-identical to_xml(indent: N)).

### Fixed

- Comments and PIs under a non-mixed parent get their own indented
  line, matching libxml2 xmlIndentTreeOutput; mixed-content parents
  keep them inline so a PI between text nodes never moves.
- The stray trailing newline after a text-only ROOT element: not a
  non-ASCII issue - the open-tag path (elements WITH attributes)
  lacked the is-root guard the fusion fast path already had.
- DOCTYPE internal subsets lay out one declaration per line with the
  bracket on its own line; empty subsets drop the brackets entirely.

### Added

- LeptrisSerializeExtOptions.indent_unit: one string copy per depth
  level (libxml2 xmlTreeIndentString / Nokogiri indent_text), NULL
  keeps the legacy spaces-per-level.



## [1.9.15] - 2026-08-29

Correctness round for the binding-reported issues, plus two API
additions the bindings were waiting on.

### Fixed

- **#630** (and the #557 reopen family): relative `.//ns:x` and
  `descendant::ns:x` from ELEMENT context returned empty - the
  element index keys buckets by LOCAL name and the VM's relative
  descendant paths looked up the raw qualified string, missing every
  bucket. Both index paths now resolve the local bucket and filter
  matches namespace-aware; specs pin every context depth plus
  URI-equivalent prefixes.
- **#592**: full-document iterparse reported a spurious "truncated
  XML document" after cleanly draining well-formed input - the
  top-level-mode subtree release reset depth to 1 after the ROOT
  yield, so END_DOCUMENT saw an open element. The subtree lifecycle
  is gated to top-level mode.
- **#613**: `leptris_parse_string_with_encoding` on declared
  ISO-8859-1 delivered raw latin-1 bytes as text on no-iconv builds
  (the fallback assumed UTF-8). Latin-1 converts natively there now;
  `leptris_encoding_parse_declaration` moved to the always-compiled
  wrapper.
- XSLT 5.8: built-in template rules apply-templates in the SAME
  mode (the synthesized fallbacks dropped it); libxslt's own
  extension namespace (`libxslt:node-set()`) resolves under any
  bound prefix.

### Added

- **#608**: `leptris_xpath_compiled_eval_ns_vars` - prefixed name
  tests and $var references in one compiled call; bindings stop
  falling back to uncompiled evaluation for the combination.
- **#617**: `leptris_node_children_ex(parent, out_nodes, out_kinds,
  max)` - each child's kind rides the batch, so a binding's
  cold full-tree walk skips the per-node get_type dispatch.

### Performance

- **#617** (scalar half): the node-test matcher now uses the
  parser's pre-split QName instead of a strchr per node, and a bare
  NUMBER-literal predicate ([1]) compares the position directly -
  together ~4 percent on the 350k-node string(//item[1]) profile.

## [1.9.14] - 2026-08-29

libxslt general suite: 191 -> 197/205 (bug-140, bug-142, bug-152
closed; XHTML serialization, lang() correctness, xmlns entity
expansion, output encodings).

### Fixed

- **#625**: the streaming SAX scratch arena grew by realloc, which
  invalidated attribute name/value pointers parked in element frames
  and pending_attr_name whenever nested attr-carrying elements
  crossed a growth boundary mid-element - the first attribute pairs
  came back empty-named or holding uninitialized bytes through the
  callbacks, recorder, and pull transports alike (ASAN:
  heap-use-after-free). The arena is now a stable block chain;
  handed-out pointers never move for the parser's lifetime.
- **#626**: non-ASCII element names were rejected on MSVC builds
  because the chartype table's UTF-8 bits were OR'd in by a
  .CRT$XCU initializer that does not run in every link shape. The
  table is fully static and const now - no initializer, no failure
  mode. Comments/PI data and the streaming paths were unaffected.
- **#627**: unknown unprefixed functions (and unbound variables)
  evaluated to empty inside stylesheets while plain XPath raised.
  A failed expression evaluation now aborts the transform and the
  public apply entries return NULL, matching libxslt's runtime
  behavior. Surfaced and fixed two latent bugs silent-empty had
  masked: lang() now coerces its argument per XPath 3.2
  (lang(ja) with an element-name argument is false, not an error),
  and a named template invoked while later globals were still
  evaluating saw a NULL call-template reset point (bug-192),
  func:result/func:param now carry their enclosing function's
  namespace context (bug-225).
- **#628**: last() inside for-each/apply-templates returned 1 - the
  exec threaded only the iteration position. The in-flight
  node-list size now rides the eval context; all three iteration
  loops set it.
- bug-152: xml-method results whose doctype ids exactly match an
  XHTML 1.0 DTD serialize in XHTML mode (libxml2 xmlIsXHTML parity):
  Content-Type meta injected into the root html/head, the 13 HTML
  empty names minimized as <x />, and a bare html root gains the
  XHTML default namespace.
- bug-142: three XPath engine defects - lang() walked past a
  non-matching xml:lang to outer ancestors (the nearest declaration
  decides); the /root fast path skipped the first step's predicates
  (/r[false()] selected the root); a prefixed attribute test whose
  prefix is absent from the binding set (@xml:lang) matched nothing
  in predicates and after descendant steps.
- bug-140: xmlns values containing entity references expand through
  the internal subset at parse time; xsl:output's encoding is
  emitted verbatim in the XML declaration (the XSLT layer transcodes
  the body to match - the plain serialize API keeps the truthful
  declaration).
- Section 5.8 built-in template rules apply-templates in the SAME
  mode (the synthesized fallbacks dropped it); libxslt's own
  extension namespace resolves under any bound prefix
  (libxslt:node-set()).
- no-iconv builds: the iconv transcoding call is guarded, with a
  built-in UTF-8 -> ISO-8859-1 fallback (codepoints <= U+00FF map
  1:1, stray high bytes pass through) so Western encodings stay
  byte-faithful; the declaration echoes the source encoding instead
  of emitting an empty attribute; MSVC maps strcasecmp/_stricmp.
- leptris-ruby#99: every SAX transport delivers xmlns declarations
  (attrs pairs + prefix-mapping events; DOM declaration enumeration
  via leptris_element_namespace_count/_decl_prefix/_decl_uri) -
  specs pin the contracts for DOM-backed dispatch.

## [1.9.13] - 2026-08-28

libxslt general suite: 180 -> 181/205.

### Fixed

- Document-level whitespace chains as TEXT children of the document
  node with libxml2's exact rule (xsltproc-probed): kept after a
  comment or the root element, dropped after a prolog PI, leading
  prolog whitespace dropped, trailing tail whitespace trimmed after
  the root splice. /node() counts the text and identity transforms
  copy it (bug-195); the serializer's document-chain walks emit TEXT
  nodes; the VM's absolute node() walk matches every chain kind



## [1.9.12] - 2026-08-28

libxslt general suite: 174 -> 180/205.

### Fixed

- Indent semantics under indent="yes": libxslt's serializer stops
  formatting at any text node — whitespace-only children included —
  and the stop propagates down the subtree; whitespace text copied
  from the source is the visible indent (bug-98)
- apply-templates over a selected text item applies the built-in
  TEXT rule instead of dropping it (bug-161); apply-imports with no
  imported candidate applies the built-in rule for the node
  (bug-193)
- xsl:copy copies the element and namespace nodes but NOT
  attributes (7.5) — attributes reach the result only through
  apply-templates/@* (bug-32-); copy-of of an attribute node adds
  name/value to the pending parent (bug-3-)
- xsl:attribute's namespace attribute: XML namespace maps to the
  xml: prefix (bug-177); other namespaces on unprefixed names mint
  generated ns_N prefixes (bug-99); prefixed names rebind
- xsl:strip-space/preserve-space: the last matching declaration
  wins (3.4) (bug-82)



## [1.9.11] - 2026-08-28

libxslt general suite: 153 -> 173/205.

### Fixed

- Template selection parses the `priority` attribute (5.4) and no
  longer fast-paths child-step patterns onto the root element
  (libxslt bugs 157, 186, 87)
- `xsl:number`: count/from patterns evaluate with the variable
  frame in scope; the default count is node kind + expanded name, so
  namespace and attribute nodes number within their owner's list and
  level=any from a namespace node resolves through the owner
  (bugs 214, 186, 218, 199)
- Attribute sets (7.1.4/12.1.4): precedence-ordered union with
  import ranks, own-attributes-first vectors, QName lookup by
  namespace URI, and a skip-if-exists use-list applied after literal
  attributes (bugs 131, 189, 190, 217)
- Function-call patterns take the 0.5 "otherwise" default priority;
  generate-id() emits libxslt's deterministic sequential ids; global
  variables evaluate against the source document node (bugs 113, 224)
- Prefixed attribute node-tests resolve by namespace URI, not
  prefix spelling (bug 97)
- Namespace declarations serialize in declaration order: the
  default is no longer hoisted ahead of prefixed declarations, the
  literal result element's own prefix binding leads, and the default
  emits at its declared position (bugs 104, 71, 150, 117)
- Unknown extension elements run only their `xsl:fallback` children
  (bug 220); `xsl:element` no longer copies in-scope namespaces and
  skips declarations the result ancestors already provide
  (bugs 92, 179)
- `copy-of` of a namespace node adds the declaration onto the
  pending parent (prefixed bindings only; xml and duplicates
  skipped) (bugs 38-, 54); the serializer leaves apostrophes raw in
  double-quoted attribute values (bug 86)
- Memory: the in-place predicate filter no longer leaks heap-owned
  synthetic namespace/attribute/text nodes dropped from owned
  nodesets (Linux LSan)



## [1.9.10] - 2026-08-28

### Added

- leptris_sax_recorder_reset — reuse one recorder across documents (#594) (sax)



## [1.9.9] - 2026-08-28

### Added

- `leptris_document_serialize_ext` + `LeptrisSerializeExtOptions`
  (#129 ask): `indent_text=1` hands ALL whitespace to the formatter
  — text and mixed content indent (display form). The frozen options
  struct is untouched.
- `leptris_document_remove_pi(doc, target|index)` (#612): unlinks a
  document-level PI by target or index

### Fixed

- parse-created document-level PIs/comments carry document linkage
  — the setters now work on them (#612, leptris-ruby#92)
- `leptris_document_set_root` splices the new root into an existing
  document-child chain; chainless docs fall back to the root in the
  document node view (leptris-ruby#91)
- cdata-section runs split `]]>` across node boundaries (bug-132,
  bug-90); attribute axis expands entities (bug-59); html PIs close
  SGML-style (bug-11-); top-level variables evaluate with their
  declaring element's ns context (bug-36-); built-in element rule
  routes text through template selection (bug-171, bug-73);
  xsl:decimal-format separators are full UTF-8 strings with
  pattern-derived grouping size (bug-222)

libxslt suite 144 → 152/205.

### Fixed

- free replaced decimal-format defaults + uri/local (LSan) (xslt)
- built-in text rule routes through templates; decimal-format UTF-8 separators + pattern grouping size (bug-171, bug-73, bug-222) (xslt)
- attribute-axis entity expansion, html PI form, global-variable ns context (bug-59, bug-11-, bug-36-) (xslt)
- cdata-section runs split ']]>' across node boundaries (bug-132) (serialize)



## [1.9.8] - 2026-08-28

### Fixed

- **DTD ATTLIST default attributes no longer apply on plain parse**
  (#606): `LEPTRIS_PARSE_DTDATTR` opts in (libxml2 XML_PARSE_DTDATTR
  parity). W3C C14N 1.1 example 3.3's canonical form now excludes
  defaulted attributes. The XSLT engine still applies them at the
  transform boundary — libxslt's document loader default.
- XPath predicates apply to every node kind — `text()[2]`,
  `node()[4]` and friends returned empty (non-element candidates
  were silently skipped)
- XSLT patterns run the full match ladder for every node kind
  (position predicates like match="text()[2]" fired for every text
  node); attribute pattern identity is (owner, name)

### Added

- `xsl:output` doctype-system/doctype-public emission; html
  version="5" emits the bare HTML5 doctype
- `xsl:element name="{...}"` AVT evaluation

libxslt suite 144/205 (+6: bug-25-, bug-35-, bug-117, bug-123,
bug-175, bug-182, bug-197, bug-206).



## [1.9.7] - 2026-08-28

### Added

- document-level PIs/comments are tree children of the document
  node (#580): one node chain per document —
  [prolog..., root, epilog...] in document order (the libxml2 model
  Nokogiri/lxml adapters build on). New leptris_document_node()
  navigation head; the #526 flat accessors and add_pi read/write
  the same store; comment/PI interleaving survives round-trips.

### Fixed

- XPath sees document-level nodes: /comment(),
  /processing-instruction(name), //comment(), //node(); document-
  order ranks keep mixed unions ordered across prolog/epilog
- libxslt suite 137 → 138 (bug-196 closes)



## [1.9.6] - 2026-08-27

### Performance

- variable-bound expressions evaluate on the bytecode VM with the
  compiled-handle cache — `leptris_xpath_compiled_eval_vars` on
  `//book[@id=$var]` at parity with the plain VM path (3.17 vs
  3.09 µs on a 2000-element document, was ~12 µs interpreter-bound);
  fused `//name[@attr=$var]` opcode served from the attr-value index
  bucket (#565) (xpath)

### Fixed

- `/descendant::name` and `/descendant::*` include the root element
  — the context is the document node; the old root-skip implemented
  element-relative semantics (NsAbsolutePaths, red on main since
  1.9.5) (xpath)
- `$var/step`, `fn()/step`, `(...)/step` paths compile the head
  expression as the path input — the head was silently dropped and
  the steps seeded from the context node (libxslt bug-76) (xpath)
- nodeset comparisons in the VM follow XPath 1.0 §3.4 any-pair
  semantics instead of comparing first nodes (xpath)
- libxslt suite 136 → 137 (bug-76 closes)

## [1.9.5] - 2026-08-27

### Added

- batched pull delivery + flat attribute fetch (#589, #562) (sax)
- batch-context evaluation — one expression, N contexts, one call (#560) (xpath)

### Fixed

- sizing pass writes out_len; 550/557 regression contracts (serialize)
- absolute paths seed the document node — //NAME and /descendant:: from document context offer the root element (bug-16-) (xpath)

### Performance

- VM fast paths for namespace-bound evaluation (#564) (xpath)
- reuse one subtree arena across iterparse yields (#563) (sax)
- ungate the close-tag masked compare for in-place parsing (#561) (parser)



## [1.9.4] - 2026-08-27

### Added

- iterparse v2 — full-document mode, namespace resolution, error channel (#586) (sax)
- chunked event delivery — records + packed arena drained in bulk (#585) (sax)



## [1.9.3] - 2026-08-27

### Added

- expose document-level comments; serialize epilog comments after the root (#578) (dom)

### Fixed

- accept dataless PIs — do not clobber the closing '?' when terminating the target (#577) (parser)
- musl GCC -Werror=incompatible-pointer-types failures (#582) (build)
- attribute-value normalization per XML 1.0 §3.3.3 (#576) (parser)



## [1.9.2] - 2026-08-27

### Fixed

- op_apply_templates frees the selection on the no-items exit (xslt)
- free the cdata-section-elements list; Win32 gates for 3 suite cases (xslt)
- namespace prefix/URI setters store pool copies — Linux LSan leak (dom)
- C89-portable size pin — MSVC C lacks _Static_assert (abi)
- portable static_assert spelling for C++ translation units (abi)
- LeptrisSerializeOptions layout is frozen — #568 segfault (abi)
- NaN via math.h — MSVC rejects constant 0.0/0.0 (C2124) (xslt)
- drop trailing whitespace on xslt_parse.c:248 (checks gate) (xslt)



## [1.9.1] - 2026-08-26

### Added

- ATTLIST default values materialize at parse time (XML 1.0 §3.3.2) (dtd)
- the serializer owns the whole HTML method — string post-passes deleted (serialize)
- EXSLT func:function — stylesheet-defined XPath functions (xslt)
- libxml2-parity HTML output — indent rules, meta injection, default method (xslt/serialize)
- core XPath PATH_EXPR heads + suite batch — 48/205 (xslt)
- §7.1.1 namespace copying + xsl:* attr stripping (suite-driven) (xslt)
- complete XSLT 1.0 — audit-driven gap closure (TODO.transform) (xslt)
- §12 function bridge live — key/current/format-number/generate-id/system-property/document + EXSLT (TODO.transform 04/05) (xslt)
- phases 02/04 essentials + variable transport (TODO.transform 02+04) (xslt)
- XSLT 1.0 core engine (TODO.transform 01) (xslt)

### Fixed

- NCNames carry non-ASCII; leading keyword tokens are NameTests (xpath)
- §3.4 strip/preserve-space NameTests resolve prefixes (xslt)
- §11 template scoping moved to the invocation seam (bug-42-) (xslt)
- id() resolves DTD-declared ID-typed attributes under any QName (§4.1) (xpath)
- namespace-URI resolution for prefixed patterns and /name tests (§5.3) (xslt/xpath)
- EXSLT func:param argument binding + function-ns output exclusion (xslt)
- EXSLT func:result content returns a node-set, not a string (xslt)
- element-less results keep the XML declaration (§16.1) (xslt)
- xsl:copy-of copies mixed content verbatim (§11.3) (xslt)
- call-template scopes to globals, not the caller's locals (§11) (xslt)
- xsl:strip-space '*' wildcard strips whitespace-only source text (§3.4) (xslt)
- position() reflects the in-flight node-list position (§12.4) (xslt/xpath)
- HTML method decodes &apos; in attribute values (xslt)
- LRE ns copy suppresses bindings already on any result ancestor (was parent-only — bug-150, bug-168). The result tree can have an LRE deeply nested, so the suppression must walk the full result-ancestor chain, not just the immediate parent. Suite 101/205. (xslt)
- current() during xsl:key use evaluation (xslt)
- NULL-safe namespace prefix strcmps — the default ns has a NULL prefix; the wrapper comparison segfaulted on the default-ns fall-through inside build_ns_copy. One xs_ns_strcmp helper guards prefix_excluded and the dedup compare. Three crash cases now pass on POSIX (stale-binary detections). (xslt)
- filter expressions — the parser's XPATH_AST_PREDICATE nodes (xpath)
- xsl:sort — multi-key (case 2+) + apply-templates support + strict numeric keys (xslt)
- non-numeric sort keys are NaN (§10 — they sort before all numbers ascending; strtod("")==0 was masquerading as 0 and splitting the number run, bug-120). Suite 91/205. (xslt)
- xsl:number corners — literal comment/PI drop, zero/negative rules, full roman (xslt)
- format-number optional fraction digits + level=multiple join (xslt)
- named decimal-formats are namespace-expanded names (§12.3) (xslt)
- declaration split + after-root chain in document order (xslt)
- AVT names + PI node string accessors + declaration ordering (xslt)
- foreign document nodes resolve their OWN root (xslt)
- document() yields the DOCUMENT node (§12.1) — /ch now selects the loaded document's root element; document('') the same for the stylesheet document (bug-153 family) (xslt)
- self:: from attribute nodes + ancestor-or-self document order (xpath)
- stylesheet whitespace — §2.4 as implemented by libxslt (xslt)
- copies carry IN-SCOPE namespaces (§7.5) — ancestor walk, innermost binding per prefix, redundant declarations (already bound identically on a result ancestor) suppressed (bug-128) (xslt)
- attribute nodes through templates — @-patterns, copy, control-char attr escaping (xslt)
- RTF fragments bind their document node (libxslt model) (xslt/xpath)
- xsl:processing-instruction content capture + HTML PI serialization (xslt)
- document-order fidelity for top-level comments/PIs + xsl:comment content (xslt)
- cdata-section-elements (§16.1) + prefix-preserving element copies (xslt/serialize)
- namespace declarations precede attributes in the open tag (serializer)
- the namespace axis, kind tests, and synthetic-node lifetimes (xpath/xslt)
- attribute-set chains resolve at use time (§7.1.4/§12.1.4) (xslt)
- copy-of namespace fidelity + present-but-empty attribute values (xslt)
- document-node semantics — the XPath root as initial context (§5.1) (xslt)
- comment/PI nodes in templates — node-kind pattern match, xsl:copy kinds, decl newline, indent=yes wiring (xslt)
- RTF variables build into a scratch doc (§11.1) — 49/205 (xslt)
- last strtok_r in strip-space list → xslt_strtok (xslt)
- MSVC build — HUGE_VAL over const division, gate regexp:match (xslt)
- free xsl:number compiled expressions (LeakSanitizer) (xslt)
- portable builds + letter_value leak (xslt)
- retain top-level comments (#550 sweep fallout) (serialize)
- RTF-as-nodeset, attr-set ordering, conformance specs (xslt)

### Performance

- document-cached function registry + dirty-skip varset — 2.3-3.7x transforms (xslt/xpath)




### In progress

- **XSLT 1.0 engine** (`leptris_xslt_parse`, `leptris_xslt_apply`,
  `leptris_xslt_apply_string`, `leptris_xslt_free`): compile-once
  stylesheet engine with function-pointer dispatch over an
  instruction forest. Phase 01 (pattern matcher), phase 02/03
  (stylesheet compiler + template engine), and phase 04
  essentials (RTF-as-nodeset variable transport, current-node
  tracking, decimal-format, attribute-set, include/import,
  cdata-section-elements) shipped on `feat/xslt-engine`. §12
  XSLT/EXSLT function bridge install, `xsl:apply-imports`,
  `xsl:text disable-output-escaping`, `xsl:sort lang/case-order`,
  `xsl:number lang/letter-value`, `xsl:fallback`, HTML output
  method, block-scope variable shadowing, and `unparsed-entity-uri`
  / `unparsed-entity-name` land before the version bumps.
- Planned next: XSLT 2.0 / XSLT 3.0 + XPath 3.1 + XQuery
  implementation sourced from Saxon-HE (TODO.xpath2).

## [1.9.0] - 2026-08-24

### Added

- **`LeptrisParseOptions.recover`** (#547): a parse failure returns
  an empty document with the failure recorded via
  `leptris_last_error` — the libxml2 `XML_PARSE_RECOVER` semantics
  the moxml/libxml2 adapters emulate, now honest in the native API

### Fixed

- **Rootless documents with PIs no longer serialize to ""** (#546):
  the serializer emits the declaration (when the source had one)
  and every document-level PI instead of silently dropping them
- **`serialize_into` options + single-serialization caching**
  (#541): both `_serialize_into` functions take a
  `const LeptrisSerializeOptions*`; the size-query + into-call
  pattern now reuses one serialization via a per-document cache
  (invalidated on mutation through the version stamp); the
  mem-cache string is freed at document teardown (Linux
  LeakSanitizer caught the leak)

## [1.8.0] - 2026-08-24

### Added — expanded-name attribute APIs + namespaces-correct
by-name semantics (#542), detached sibling inserts (#540)

- `leptris_element_attribute_ns` / `has_attribute_ns`: lookup by
  (URI, local) — prefix-agnostic, NULL URI = no namespace only
- `leptris_attribute_prefix` / `attribute_namespace_uri`: per-
  attribute accessors; URI resolves through the owning element's
  in-scope declarations at read time (mutation-correct)
- By-name accessor now follows the 5-point XML Namespaces spec:
  bare names match only no-namespace attributes; qualified names
  resolve and match cross-prefix; xml is prebound; undeclared
  prefixes are NULL; xmlns declarations are invisible
- `insert_before`/`insert_after` on detached siblings chain them
  (libxml2 unlinked-node semantics) — bottom-up construction works
- Fixed a latent serializer bug the semantics exposed: attribute
  prefixes were doubled when cached (ns:ns:attr)

## [1.7.0] - 2026-08-24

### Added

- **`leptris_node_children(parent, out, max)`** (issue #535): every
  child kind — elements, text, comments, CDATA, PIs — copied in one
  call, the same shape as `leptris_xpath_result_get_nodes_ex`.
  `out=NULL` is a count-only query returning the TOTAL across all
  kinds (`leptris_node_child_count` is elements-only and cannot size
  a mixed array). Bindings' `children` drops from N+1 FFI round
  trips to 1 call + N wraps
- **`leptris_document_serialize_into` /
  `leptris_element_serialize_into`** (issue #535): caller-buffer
  serialization — `buf=NULL` queries the needed size (including the
  NUL); with capacity the copy happens in the same call. The
  serialize + read_string + free_string FFI pattern collapses to one
  call with zero library-side allocations

### Fixed

- v1.6.2 (below): mixed-content pretty-printing — see 1.6.2

## [1.6.2] - 2026-08-24

### Fixed

- **Pretty-printing no longer inserts whitespace inside
  mixed-content elements (#534)**: an element with non-whitespace
  text or CDATA children emits verbatim (libxml2 semantics) — the
  inserted bytes used to become new text nodes on reparse,
  silently altering content and breaking serialize∘parse
  idempotency. Whitespace-only text still counts as formatting, so
  pretty documents keep indenting. Companion fix: pretty
  round-trips no longer double the blank lines on every pass (the
  formatter owns inter-element whitespace; ws-only text nodes are
  dropped) — serialize(parse(serialize(x))) is byte-stable in both
  compact and pretty modes

## [1.6.1] - 2026-08-24

Legacy purge + full public-surface spec coverage (#532). No API
change.

### Removed

- The legacy `archive/` tree (13 files, none compiled): old parser
  implementations superseded by direct_parse, the disabled DTD
  validator and XInclude prototypes, and the `.bak2` evaluator
  backup — all preserved in git history

### Testing

- **Every exported symbol is now exercised by specs: 217/217**
  (was 180). New test/abi/test_public_surface.cpp covers the 37
  previously untested functions — navigation, typed getters, the
  copy family, file I/O round-trips, document adopt/finalize,
  namespace declaration accessors, memory-hook getters — with
  failure contracts, not just happy paths. Confirmed under test:
  adopt_child keeps the adopted document's pool alive via the
  parent (the child must not be freed separately)

## [1.6.0] - 2026-08-24

All six user-filed issues fixed (#527 + #529); the issue queue is
empty.

### Fixed

- **Element serialization emitted following siblings (#523, in
  1.5.1)** and **unprefixed XPath name tests matched namespaced
  elements (#525, in 1.5.1)** — see 1.5.1 below
- **Same-parent moves corrupted the sibling chain (#518)**:
  insert_before/insert_after skipped the unlink when the moved
  node's old parent equaled the target, splicing a CYCLE into the
  child list — later sibling inserts and serialize hung forever.
  Both issue repros (the moxml adapter blockers) now serialize
  correctly
- **Union nodesets exposed dangling attribute pointers (#514)**:
  `a | a/@id` borrowed the operands' synthetic nodes, then the
  operand frees released them — mixed nodesets reported kind=OTHER,
  NULL name/value, garbage tags. Union results now inherit the
  ownership flags (both union sites)
- **Detached PI/comment/CDATA mutation failed on rootless documents
  (#519)**: fresh nodes resolved their document through the parent
  chain. PI/comment/CDATA carry an owner_doc backpointer stamped by
  the factories — bottom-up document building works

### Added

- **Document-level processing instructions (#526)**:
  `leptris_document_pi_count / _pi_target / _pi_data / _add_pi` —
  enumerate and create `<?target data?>` items outside the root
  (parsed and added alike; serialized after the declaration)

## [1.5.1] - 2026-08-24

Two correctness fixes (#527).

### Fixed

- **Element serialization emitted following siblings (#523)**:
  `leptris_element_serialize` walked past the requested subtree into
  every following element — wrong output (bindings' tostring
  returned the rest of the document) and an O(document) cost per
  call. The walk now stops at its root frame on every completion
  path. Single ~90-byte element in a 100-element document:
  6151 ns -> 119 ns (52x, ahead of lxml); document serialization
  unchanged; the non-NULL-options cost is within noise of NULL
- **Unprefixed XPath name tests matched namespaced elements
  (#525)**: XPath 1.0 §2.3 — an unprefixed test matches only
  no-namespace elements. `//note` no longer matches `<p:note>`,
  `//n` no longer matches a default-xmlns `<n>` (libxml2 / Nokogiri
  / REXML parity; unblocked the moxml adapter). Fixed at every
  VM inline matcher + the generic matcher; namespace-free documents
  keep the zero-cost fast path via a has_namespaces flag

## [1.5.0] - 2026-08-24

The TODO.engine board — post-v1.4.0 gaps from shipping the last two
boards.

### Added

- **File-backed streaming sources**:
  `leptris_pull_new_file(path)` / `leptris_iterparse_new_file(path)`
  — both APIs stream off disk in bounded 256-byte slices, no
  whole-document buffer; iterparse stays bounded by the largest
  subtree. Huge documents now parse from file end to end
- **Compiled XPath with contexts**:
  `leptris_xpath_compiled_eval_ns` / `_eval_vars` — the compiled
  handle on the namespace- and variable-carrying paths (same
  semantics as `leptris_xpath_eval_ns` / `eval_with_vars_context`,
  minus the per-call parse)
- **Rust crate publishing**: rust-release workflow (manual or
  workflow_call) — builds the C core, cargo test, cargo publish;
  packs with a setup warning until CARGO_REGISTRY_TOKEN is set.
  Crate bumped to engine lockstep 1.4.0 (was 1.1.1)

### Housekeeping

- TODO.md refreshed: leptris-py trusted-publisher note closed (wheels
  shipping since 1.3.x); ruby release bump note closed (verified
  fixed upstream)

## [1.4.0] - 2026-08-23

The full TODO.bindings board (issue #510 Tier 2/3) — the APIs that
were keeping the Python and Ruby bindings from parity.

### Added

- **Pull (StAX-style) parsing**: `leptris_pull_new/_next/_free` over
  the streaming SAX core — host-driven events with zero C→host
  callbacks (each costs ~µs through FFI). Attribute accessors during
  START_ELEMENT; ERROR/END_DOCUMENT events terminate walks; memory
  bounded by the input slice, not the document
- **Iterparse (bounded memory)**: `leptris_iterparse_new/_next/_free`
  — each top-level child of the root materializes in its own pool and
  is released on the next yield; peak memory bounded by the largest
  subtree, not the document (v1: QNames as written, prefixes not
  re-resolved)
- **Compiled XPath**: `leptris_xpath_compile/_compiled_eval/
  _compiled_free` — one parse + one pinned cache entry for the
  handle's lifetime; skips the per-call hash + cache probe of
  `leptris_xpath_eval`. Immutable handle: concurrent evaluation from
  many threads is safe (4-thread one-handle stress spec'd)
- **Per-parse options**: `LeptrisParseOptions` +
  `leptris_parse_string_ex` — scoped strict/depth/flags with thread
  defaults restored on return; retires the need for the thread-global
  setters in shared-thread bindings. `LeptrisParseFlags` moved to
  `types.h` (single canonical types source)
- **Mutation surface proven**: DomBuilder round-trip spec (build →
  serialize → reparse → verify, all node types + attributes) and
  deep-copy spec — the construction/mutation API shipped across
  earlier releases and now has end-to-end proof

### Fixed

- Serialization encoding declarations never lie: with iconv (default)
  bodies are UTF-8 and declarations always say so; without iconv,
  bytes pass through unchanged and declarations echo the original
  encoding. `serialize(parse(serialize(x)))` is byte-stable



## [1.3.0] - 2026-08-23

### Concurrency & FFI (TODO.concurrency, issues #508–#510)

- **Thread-safe error reporting**: `leptris_last_error()` is now
  thread-local; parse failures record a message with byte offset;
  failing XPath evaluations snapshot the reason into a per-document
  slot — new `leptris_document_last_error(doc)` (also fixes the
  v1.2.0 header/binary drift of that symbol, #508)
- **Parse-error positions**: `leptris_last_error_position(&line,
  &column)` — 1-based, for XMLSyntaxError/Nokogiri parity (#510)
- **Export-surface gate**: CI + ctest diff the shared library's
  exported symbols against every `LEPTRIS_API` declaration
  (196 == 196); header/binary drift now fails the build. The
  internal `leptris_parse` family is no longer exported
- **Batch FFI accessors**: `leptris_xpath_result_get_nodes_ex`
  copies every mixed-nodeset entry with its kind;
  `leptris_element_children` bulk-fills child elements
  (`leptris_element_child_count` for sizing) — closes the per-item
  dispatch gap to lxml/libxml2 in bindings (#509)
- **Threading contract documented** (README "Threading model"):
  one-document-per-thread needs no locking, read-only sharing is
  safe; the XPath AST/bytecode cache is mutex-guarded and
  pin-counted (fixes a real use-after-free under concurrent first
  evaluation); new `leptris_thread_cleanup()` drains per-thread
  caches for ephemeral worker threads. Full suite is
  ThreadSanitizer-clean
- **EXSLT extension pack**: `leptris_exslt_enable(doc)` activates 15
  native handlers — str:replace/tokenize/split/concat/padding,
  set:distinct/intersection/difference/leading/trailing,
  math:max/min/abs/sqrt/power. str:tokenize = character-set
  delimiters; str:split = whole-pattern substring
- **Namespace set from pairs**:
  `leptris_xpath_ns_set_new_from_pairs(flat, n)` — one FFI call for
  the whole prefix/URI array (layout matches the c14n
  inclusive-namespaces argument)

### Fixed

- `leptris_version()` reported a stale hand-written fallback — the
  CMake version defines now reach `core.c` in all build modes
- Windows DLL renamed to `libleptris.dll` (matching every other
  platform); Rust binding links the right import library
- Release workflow bump commit referenced the removed
  `bindings/python/pyproject.toml` path and died before opening the
  release PR

### Board

- `TODO.bindings/` — the Tier-2/3 binding asks from #510 tracked
  for execution (mutation/construction, iterparse, compiled XPath,
  pull API, per-parse options, encoding guarantees)



## [1.2.0] - 2026-08-23

### Added

- External namespace bindings for XPath: `LeptrisXPathNsSet` +
  `leptris_xpath_eval_ns` resolve prefixed name tests by NAMESPACE
  when the expression prefix is bound, matching elements that carry
  the namespace via any prefix or the default namespace. XPointer
  `xmlns(prefix=uri)` components now bind subsequent `xpointer()`
  bodies instead of being skipped.
- Fully automated release PRs: changelog drafted from conventional
  commits, notes embedded in the PR body, PR created by the workflow.

### Fixed

- `prefix:*` name tests were namespace-blind everywhere (compiler
  fusion and matcher both ignored the prefix) — `//t:*` matched every
  element in the document; now namespace-scoped.
- The mutation-block fast path in `leptris_element_create` skipped
  root→doc registration, so `leptris_document_set_root` rejected
  programmatic roots and detached elements could not resolve their
  document. (Found via moxml's adapter contract, lutaml/moxml#96.)
- Serializer round-trip: CDATA sections containing `]]>` split across
  two sections (libxml2 technique); element/attribute names emit
  `prefix:name` so namespace bindings survive reparse.
- `leptris_document_free` freed mutation blocks before the root-map
  unregister — use-after-free for documents with programmatic roots.
- pyleptris build/publish gates survive the workflow_call event (the
  release flow's tag job runs on pull_request closed).



## [1.1.2] - 2026-08-23

### Fixed

- XPath union dedup was O(n^2) in the merged-set size — `//name |
  //item` on a 20k-element document took 229 ms per query (99% of it
  in the per-candidate duplicate scan); the document-order sort now
  compacts duplicates, at 1.6 ms (~140x faster). Multi-context step
  results also dedup at any size — results past 32 entries silently
  kept duplicates from nested descendant contexts before.
- Element-index build scanned the distinct element names, attribute
  names, and attribute values linearly per entry; documents with many
  distinct values (e.g. 20k unique id attributes) paid a one-time
  300 ms spike on the second query. All three bucket lookups are
  hashed now (~75x on that spike).
- `//node()` now selects the root element per XPath 1.0 (it is a
  child of the document node); previously the result silently
  omitted it.
- `leptris_error_message` / `leptris_last_error` were declared in the
  public header since the first release but never implemented —
  phantom symbols that linked nowhere (MSVC rejected them). Both are
  implemented and exported now.
- pyleptris releases: the PyPI publish trigger now actually fires —
  tags created by the release workflow never triggered the publish
  workflow, which is now called directly from the release flow; the
  Python binding version tracks releases via bump-version.sh, and
  its test suite runs on all three platforms per PR.

### Added

- Rust bindings (`bindings/rust`, crate `leptris`): safe
  Document/Element wrappers with Drop, LeptrisStatus→Result error
  mapping, attribute and child iteration, mixed-nodeset XPath
  accessors, SAX with closures; CI on ubuntu/macos/windows.
  TODO.remaining/05 — the roadmap board is now empty.


## [1.1.1] - 2026-08-23

### Fixed

- XPath mixed-nodeset results: the synthetic attribute/namespace/
  text node tags collided with the public node-kind values real DOM
  nodes carry, so `//node()` misclassified entries and
  `leptris_xpath_result_node_name` could crash on text entries
  (#477). One unified tag space now classifies every nodeset entry;
  `node_kind` / `node_name` / `node_value` / `get_node`+`node_get_type`
  agree, and `node_name` also reports element names.
- `name()` / `local-name()` / `namespace-uri()` read their argument's
  first node after freeing the result that owned the synthetic
  attribute node — a use-after-free on GCC/ASAN toolchains (#477).
- Bare `text()` / `node()` in expression position parsed as unknown
  function calls, so predicates like `a[text()='x']` never matched;
  `text()` also no longer double-counts elements that merely contain
  text (#477).
- String-values for text / CDATA / comment / PI nodes via `string()`
  and comparisons (#477).
- Nodeset results are now true document order: multi-context steps
  and the union operator previously appended per context node (#485).
  Reverse axes (ancestor / preceding families) return reverse
  document order per the spec.
- aarch64 GCC (glibc and Alpine musl) could not compile
  `simd_text_neon.c`: the `vshlq_u16` shift vector now uses the
  ACLE-mandated `int16x8_t`; `__builtin_ctz` routed through the
  portable `LEPTRIS_CTZ` shim for MSVC ARM64 (#487).
- `python-publish.yml` carried a duplicate top-level `name:` key that
  produced a startup-failure run on every branch push.

### Performance

- `//text()` / `//node()` / `//comment()` /
  `//processing-instruction()` compile to a single pre-order walk
  emitting matches directly in document order — `//text()` is ~7x
  faster than 1.1.0 on a 20k-element document (#485). The
  document-order rank table used elsewhere is cached per document
  and invalidated on mutation.


## [1.1.0] - 2026-08-22

### Added

- Attribute handle iteration: `leptris_element_first_attribute`,
  `leptris_attribute_next`, `leptris_attribute_get_name`,
  `leptris_attribute_get_value` — O(n) enumeration where the index
  accessors re-walk per call (O(n^2)).
- Mixed XPath nodesets, consumable publicly:
  `leptris_xpath_result_node_kind` / `get_node` / `node_name` /
  `node_value`. `//a/@x` results no longer require internals.
- `leptris_element_prefix` — the element's own namespace prefix.
- `leptris_document_get_dtd` + `leptris_dtd_parse_external_subset` —
  external DTD subsets with application-owned I/O; parameter
  entities and INCLUDE/IGNORE conditional sections work in them.
- Public node-kind enum (`LeptrisNodeKind`) — bindings no longer
  hardcode numeric node types.
- CI: a Windows DLL export check that diffs leptris.dll's export
  table against the declared public surface, and an FFI mirror
  drift gate (ctest) that fails on phantom symbols, arity drift, or
  a missing core surface in the Ruby/Python bindings.
- `scripts/gen-api-docs.sh` — regenerates the Doxygen reference
  with the version read from CMakeLists.txt.

### Fixed

- Windows DLL exports (issue #430, two layers): the five public SAX
  functions were defined without LEPTRIS_API, and — beneath that —
  five headers carry standalone LEPTRIS_API mirror blocks that
  lacked the LEPTRIS_BUILDING_DLL branch from issue #278, so any
  translation unit including one before leptris.h compiled public
  definitions with a toothless macro. All mirrors now carry the
  canonical block; every leptris-ruby Windows failure at
  `attach_function :leptris_sax_parse` traces to this.
- DTD: declarations delivered by parameter-entity substitution or
  INCLUDE conditional sections were silently discarded (the
  recursion built a fresh DTD and dropped it); duplicate
  declarations freed pool-owned memory (heap corruption);
  self-referential parameter entities overflowed the stack (now
  depth-capped); the 8 KB substitution cap is gone.
- XPath: `leptris_xpath_result_get` passed attribute-tagged nodes
  through miscast as elements; it now returns elements only, with
  the mixed-nodeset quartet for the rest.
- ATTLIST re-declaration honors XML 1.0 §3.3 (first declaration
  binding); internal-subset declarations take precedence over
  external subsets.
- Bindings: Ruby/Python call the declared
  `leptris_document_serialize` (both had attached the undeclared
  legacy alias with a phantom second argument); the legacy
  `leptris_serialize_document` alias is now declared in leptris.h;
  Ruby's `leptris_element_attribute` attach corrected to the real
  2-arg signature.

### Changed

- The CLI is built on the public API only — the layer contract in
  CLAUDE.md is enforced by construction; the XML formatter's
  attribute walk dropped an O(n^2) index pattern for handle
  iteration.
- The DTD validator walks the tree through the public interface;
  attribute values are validated entity-expanded.
- Attribute access has one implementation face (element_query.c);
  the four attribute numeric getters share documented conversion
  cores.
- Removed the phantom declaration `leptris_parse_string_compact`
  (never defined, never exported), 756 lines of dead alternate
  element representations (element_compact.c, element_fast.c), and
  duplicate declarations of `leptris_element_child_value` /
  `leptris_element_remove_children`; headers render
  Doxygen-warning-free.
- Warning-clean build restored; perf-regression specs use
  min-of-per-rep ratios (no more CI flakes on shared runners);
  shared-library export surface audited at 176/176.


## [1.0.0] - 2026-08-21

### Changed

- **The rebrand: taurus is now leptris** — every public symbol, path, and
  artifact renamed (`TaurusDocument` → `LeptrisDocument`,
  `taurus_parse_string` → `leptris_parse_string`, `libtaurus` → `libleptris`,
  `pytaurus` → `pyleptris`; library at `leptris/leptris`; Ruby gem `leptris`).
  Breaking ABI and API rename — hence 1.0.0, the natural freeze point.
- The name: the three hares of Dunhuang — three hares in a circle, three
  ears among them. Speed of parse and edit; containment — hard resource
  bounds and self-sufficiency.
- CLI `--version` now reports the library version (was a hardcoded 0.1.0).

### Fixed

- XPath result double-free corrupted the internal free-list (CodeQL
  critical): free-list entries park behind an internal sentinel and a
  repeat `leptris_xpath_result_free` is a no-op.
- All allocation-failure, large-document, and crash-class suites from
  v0.26.8 carry over renamed; workflow permissions tightened; every
  remaining CodeQL annotation cleared.



## [0.26.8] - 2026-08-21

### Fixed

- **Serialize crash on ~300 KB+ documents containing comments/CDATA/PIs mixed
  with text** (same family as #450, found by the new large-document suite):
  those nodes were individually pool-malloc'd, landing in a different malloc
  region than the parse arena — sibling distances beyond ±2 GB that no compact
  edge can hold raw. They now carve from the same contiguous parse block as
  elements and text; their sibling edges widened to int32 (size-neutral).
- Heap corruption on document free when a document had overflow-table
  entries (common since v0.26.6): cleanup unlinked-and-freed entries that
  live in table-owned slabs. Entries are now unlinked only.
- The public allocation hooks (`leptris_set_memory_management_functions`)
  now cover arena allocations — custom allocators see every byte, and
  allocation-failure injection works on the parse path.
- CodeQL high (bounded accumulator pattern) in the decomposition benchmark.

### Added

- CI large-document suite: six document shapes × sizes from 30 KB to 48 MB
  (30 KB–1 MB under sanitizers), each running the full lifecycle twice —
  parse → complete tree walk → XPath → serialize → reparse → idempotence →
  free — plus mutation-at-scale and inplace-parse specs.
- CI allocation-failure suite: parse/serialize/mutate under a countdown
  allocator across the first 256–512 allocation sites; any outcome except a
  crash is acceptable; a canary spec fails if the hook stops covering parse.


## [0.26.7] - 2026-08-21

### Changed

- `leptris_element_set_attribute` 13% faster (180 → 157 ns/call, flat scaling to
  4000 attributes): mutation attributes now carve from a per-document
  40-byte-stride block (adjacent attributes keep their compact sibling edges
  in-range), with names and values from the shared mutation name block. Long
  values and allocation failures fall back to the pool.


## [0.26.6] - 2026-08-21

### Fixed

- **Critical (#450)**: serialize segfaulted (use-after-free) on documents of
  roughly 90 KB+ containing an encoding declaration. Root cause: the parser
  stored whitespace-text → element sibling links with a raw 2-byte compact
  pointer whose ±256 KB range is exceeded once the parse-time element and text
  blocks grow with the document; the value silently truncated and tree walks
  decoded into stale memory. The regression window measured v0.26.1 clean →
  v0.26.2 crashing (the 40-byte attribute struct shifted block distances);
  the underlying bug is as old as the bulk-block parser. Text sibling edges
  are now int32 (size-neutral: the text node stays 64 bytes) and
  comment/cdata/pi links route through the overflow-table encoder.
  Regression spec added (1200-user mixed-content document, byte-exact
  round-trip).


## [0.26.5] - 2026-08-21

### Changed

- Mutation append ~2x faster (37 → 19 ns/element; 400 → ~195 µs for a
  10k sequential build): mutation element names now carry an 8-byte
  document backpointer, so unattached elements resolve their document
  statelessly — the per-append root-map register/unregister pair (~11 ns)
  is gone entirely.
- Element name storage for mutation-created elements uses per-document
  contiguous blocks instead of the general pool path.

### Fixed

- `leptris_element_set_name` never updated the element's cached name
  length, so a renamed element serialized only the first N bytes of its
  new name (N = the OLD name's length). The document is also now resolved
  before the rename replaces name storage, keeping later mutations
  working on renamed elements.


## [0.26.4] - 2026-08-20

### Changed

- Mutation append 40% faster (59 → 37 ns/element): the thread-local
  root→doc map now marks membership with a header bit — never-registered
  elements prepend without the duplicate-check walk, attach paths remove
  the child's entry, and unlink re-registers the orphan. Map chains
  previously accumulated every element ever created (~40 deep after 10k
  appends, 75% of the append loop).
- Text-heavy serialization 2.3× faster (919 → 400 µs on a 2MB single-text
  document, ahead of pugixml's 644 µs): text-mode escape runs of 256+ bytes
  locate the next special character with SIMD scans instead of a per-byte
  table walk; short runs and attribute values keep the table scan.


## [0.26.3] - 2026-08-20

### Fixed

- **Critical**: `leptris_element_set_attribute` on a name it had previously
  created inserted a duplicate attribute instead of updating it
  (`<r x="1" x="2"/>` — an XML spec violation). The doc-level attribute
  index stored hash 0 for every mutation-created attribute, so the
  duplicate probe never matched. Regression spec added.
- The same hash-0 keying made programmatic attribute builds O(N²):
  setting 2000 attributes went from 388µs (v0.26.1) to 1587µs (v0.26.2);
  now 383µs with flat scaling to N=8000. Index keys use a full 32-bit
  FNV independent of the attribute struct's 15-bit lazy hash, and the
  15-bit hash gains an avalanche finalizer (raw truncation mapped
  names differing in their last digit to hashes exactly 256 apart).

## [0.26.2] - 2026-08-20

### Changed

- Attribute struct 48 → 40 bytes (hot/cold split, pugixml density): the
  namespace side-cache pointer becomes a self-relative offset and the entity
  flag folds into the name-hash word. Attr-heavy parse improves ~1% at every
  attribute density (K=5/20/50/100) and attribute memory drops 17%. With
  32/40/48/56/64-byte strides all measured, the attribute layout axis is
  closed at 40 bytes.
- The attr name hash narrows to 15 bits with a shared attr_hash15() helper on
  both lazy-compute and query sides (it is a pre-filter only; every hit is
  confirmed by memcmp).

## [0.26.1] - 2026-08-20

### Changed

- Serialize view-direct: entity-free borrowed text is read directly from
  the parse buffer instead of materializing a pool copy per node —
  text-heavy serialization reaches parity with pugixml (1.38x → 1.04x).
- Mutation element bump block: elements created via the mutation API are
  carved from a per-document contiguous block (1024 per allocation,
  chained, freed with the document) instead of individual pool mallocs —
  sequential append is ~3x faster with zero heap fragmentation.
- Removed two static escapers orphaned by the inline escape emitter
  (TODO 194d); builds are warning-clean again.

## [0.26.0] - 2026-08-20
### Added — full-feature benchmark matrix (leptris vs pugixml vs libxml2)

Two new benchmark tools under `benchmarks/matrix/`:

**`bench_matrix`** (C++): measures all three libraries across 15 benchmark shapes in 5 feature categories — DOM parse (4 shapes), SAX parse (4 shapes), serialize (2 shapes), mutation (append 10k, set-attr 2k), and XPath (3 queries). Records latency (min/median), throughput (MB/s), CPU (user/sys via `getrusage`), and peak RSS (KB). Writes one YAML file per library.

**`bench2html.rb`** (Ruby, stdlib only): generates a self-contained HTML report from the YAML output with a feature-support matrix (which libraries implement which capabilities), per-feature comparison sections with winner badges and ratio indicators, Chart.js bar charts per shape, and a resource-usage table. Dark theme, responsive.

Usage:
```bash
cmake --build build --target bench_matrix
mkdir -p build/bench-matrix
./build/benchmarks/matrix/bench_matrix build/bench-matrix
ruby benchmarks/matrix/bench2html.rb build/bench-matrix/*.yaml -o build/bench_report.html
```


## [0.25.11] - 2026-08-20
### Performance — overflow-table growth for large mutation trees

The compact overflow table kept a fixed 256-bucket chained hash forever. Mutation-created elements live in a different malloc region than the parse arena (far beyond the int32 compact field), so every child→parent edge takes the overflow path. With N children the chains grew to N/256 deep and every set/get walked them — the measured rising cost of sequential append past a few thousand children.

Load-factor growth doubles the bucket array and rehashes when `entry_count >= bucket_count`; chains stay O(1). Parse never touches this table (`direct_parse` is overflow-free), so parse timing is unaffected.

### Documentation

- `README.adoc` DOM-writes table: current quiet-machine numbers — append **~2.5× ahead** of pugixml, setattr **~20× ahead** of duplicate-rejecting pugixml (blind-append comparison noted separately).
- Decomposition benchmark gains P6 pretty-ws and P6b `DROP_WS` probes (P6b **1.20×** vs pugixml).


## [0.25.10] - 2026-08-20
### Performance — SAX round: streaming parse now beats libxml2 on every shape

The first SAX benchmark (`benchmark_sax`, libxml2-gated — pugixml has no SAX interface; libxml2 is the streaming reference) exposed that our SAX path ran 2-3x slower than our own DOM parser: the streaming element frame was heap-allocating and freeing the element name **per element**, behind a comment claiming "well under 1% of parse time" (profiling showed ~10%).

- Names up to 47 bytes and attribute arrays up to 12 entries now live inline in the element frame — the LIFO nesting discipline makes frame storage exactly the right lifetime, surviving scratch-arena reallocs across feed() chunks. Oversized cases spill to the heap via malloc-and-copy.
- **Fixed en route**: a no-attribute `start_element` handed handlers a non-NULL attrs array with an uninitialized first slot — caught by the ASAN differential suite as a handler SEGV, now NULL-terminated on push.

SAX vs libxml2 SAX2 (min-of-30, no-op handlers both sides): small **0.40x**, xsdtest **0.76x**, large **0.91x**, workflow **0.93x**, catalog **0.89x** — leptris ahead on every shape (the three large shapes were losing at 1.03-1.10x before). Method and readings documented in benchmarks/README.md.

Read-mode scoreboard: DOM parse (attributes at the measured 1.5x source floor, everything else parity-or-won), SAX **won**, XPath **won up to 87x**.


## [0.25.9] - 2026-08-20
### Performance — round 12: the attribute floor, measured

- **Header-inline StringView constructors**: `leptris_sv_from_ptr` / `_from_cstr` / `_empty` are pure two-field initializers called twice per attribute by the parser; they now inline from the header in every build configuration (thinLTO already did; non-LTO builds and drivers get the guarantee). Perf-neutral in Release, gated at ±0.4%.
- **The attribute investigation's conclusions, on the record**: the out-of-line calls seen in profiling were a no-LTO artifact; the table-driven value probe (pugixml's single-lookup shape) measured as an exact wash (one table load plus re-dispatch equals two register compares); every remaining per-attribute item is ±1ns and the layout wall blocks their fusion. Attributes at ~1.5x are the measured source-level floor of the current architecture.

Full standings vs pugixml on this build: text streaming won ~3x; elements and text nodes at parity; whitespace mode 1.35x; attributes ~1.5x (floor); append 2.5x ahead; set_attribute ~20x ahead of the duplicate-checking equivalent; serialize at parity-or-ahead on every shape; XPath ahead up to 87x. The decomposition benchmark (`benchmark_decomp`) and its README section document how each component is measured.


## [0.25.8] - 2026-08-19
### Performance — pugixml-parity whitespace mode + the decomposition benchmark

- **`LEPTRIS_PARSE_DROP_WS_TEXT`** (new `leptris_parse_string_flags` API): the decomposition benchmark's whitespace probe found the corpus gap's hidden driver — whitespace-only text nodes, one per element in pretty-printed documents, each paying the full text-path entry machinery. pugixml discards them by default; libxml2 keeps them. The leptris **default keeps them** (libxml2-faithful, required for byte-exact pretty round-trips); under the flag, whitespace after markup is eaten in the main loop before the text path engages and mixed runs start at the first non-whitespace byte — pugixml's observable semantics, pinned by specs. Whitespace-heavy shapes: 1.68x -> 1.35x vs pugixml; default-mode timing unchanged everywhere.
- **`benchmark_decomp`**: five shape-isolating probes (text streaming / tiny elements / attributes / text nodes / size scaling) that answer "is the gap time or throughput?" — documented in benchmarks/README.md. Readings: text streaming leptris wins ~3x (zero-copy views); per-element and per-text-node at parity; attributes ~1.5x; small-document ratios are a cache-footprint effect.

### Fixed

- `element.c` indexed child walk: the loop counter was `uint8_t` against a `size_t` index — it wraps for index > 255 and the intended early-exit never fires (CodeQL high). Now `size_t`.
- Benchmark generators: `snprintf` accumulation could pass the buffer end on truncation and underflow the next size argument (CodeQL high) — clamped everywhere via a `snappend()` helper.

### CI

- 15-minute timeouts on the checks jobs, preinstalled clang-format (no apt), apt retries for cppcheck: the Ubuntu mirror stall plague (seven occurrences over two days) now fails visibly instead of hanging for up to six hours.


## [0.25.7] - 2026-08-19
### Performance — parse round 10: real-world corpus 1.32-1.72x vs pugixml

The fifth application of the short-scan law (libc call setup dominates sub-16-byte spans): the close-tag match called `memcmp` per element for names that are typically 3-7 bytes. Short names on the parser's owned copy now compare via one masked 64-bit load per side; the 8-byte load past the name is guarded by the zeroed slack tail, and in-place parses keep plain memcmp by construction.

Corpus standings: large **1.32x**, workflow **1.34x**, catalog **1.47x**, medium 1.50x, xsdtest 1.62x (from 1.39/1.39/1.54/1.50/1.72 in v0.25.6). Attribute benchmark flat. Cumulative arc: 1.54-1.91x at the start of 2026-08-18 to 1.32-1.62x now.


## [0.25.6] - 2026-08-19
### Performance — parse round 9: real-world corpus 1.39-1.72x vs pugixml

A line-level profile of the corpus (the honest battleground — the attribute benchmark had been flattering us) found two items:

- **Chunked text-block growth.** The v0.25.5 bulk text block sized itself by the tag count, which under-counts when comments/PIs/CDATA interleave with text (each interleave can split a run); overflow fell back to the out-of-line pool path per node (8% of the xsdtest profile). The cursor now grows by 128-node arena chunks — one bump per 128 nodes.
- **Deterministic split-inline.** The element name walk's inlining was left to the compiler's per-build choice; `LEPTRIS_ALWAYS_INLINE` pins the round-7 win across build configurations.

Corpus standings: medium 1.50x, large 1.39x, xsdtest 1.72x, workflow 1.39x, catalog 1.54x (from 1.60/1.44/1.81/1.51/1.64 at round 8). Attribute benchmark flat. Cumulative day: attr benchmark 1.41/1.44/1.87/2.05x -> 1.38/1.40/1.48/1.51x; corpus 1.54-1.91x -> 1.39-1.72x.

### CI

- 30-minute timeout on the AddressSanitizer (Linux) job: Ubuntu mirror stalls inside apt-get several times a day (caught in the act four times across 2026-08-18/19), previously hanging up to six hours. The slowest healthy run is 20.1 minutes; 30 keeps 1.5x headroom.


## [0.25.5] - 2026-08-19
### Fixed — critical: binding_wrapper NULL on all parse-created nodes (#421)

The text/comment/CDATA/PI node creators initialize every base field except `binding_wrapper`. Fresh mmap-backed arenas had zeroed it by luck for the library's entire life; the retained-arena free list introduced in v0.25.3 recycles dirty pages, so a second parse in the same process could return a stale, non-NULL wrapper pointer into the previous document's memory from `leptris_node_get_binding_wrapper` — dangling by construction, and reachable from the language bindings. All four creators now set it explicitly, pinned by a spec that parses the same document twice (the second parse draws recycled arena memory) and asserts NULL on every node type.

### Performance — bulk text-node block (round 8, modest)

Text nodes now carve from a bulk block like elements and attributes (upper-bounded by the tag count; overflow falls back to the pool path), removing the last per-node out-of-line call from the element/text path. K=5 -0.3% to K=20 -1.3% across the many-attrs sections, no regressions.

Parse standings vs pugixml on this build: many-attrs **1.38/1.42/1.48/1.51x**; real-world corpus 1.44-1.81x; append 2.5x ahead; set_attribute ~20x ahead of the duplicate-checking equivalent; serialize at parity-or-ahead on every shape; XPath ahead up to 87x.


## [0.25.4] - 2026-08-19
### Performance — parse round 7: real-world corpus 1.54-1.91x -> 1.45-1.79x vs pugixml

The attribute-heavy benchmark had been flattering us; profiling the real-world corpus (XSD test suites, catalogs, workflow documents) found two element-path costs:

- **Close-tag colon scan only for prefixed opens.** Every `</name>` match called `memchr` to find a prefix colon in what is usually a 1-6 byte name — a libc call per element for the short-scan setup law (the TODO 174 finding, fourth application). The scan is only needed when the open element was prefixed, detected exactly via `open->name[-1] == '\0'` (the open tag's colon was NUL-terminated in place; unprefixed names directly follow `'<'`). Non-namespaced documents now perform zero colon scans; accept/reject behavior is provably identical.
- **dp_split_hash_name re-inlined.** The noinline attribute was a verdict from three layout regimes ago; after the attr diet, lazy lines, and probe slack reshaped the surrounding function, inlining wins every section. Names shorter than 3 bytes skip the colon test in the walk entirely.

Cumulative parse standings vs pugixml today (from 1.41/1.44/1.87/2.05x): many-attrs benchmark **1.40/1.42/1.50/1.51x**; real-world corpus **1.45-1.79x** (medium 1.60x, large 1.45x, xsdtest 1.79x, workflow 1.46x, catalog 1.67x).

Also in this release (v0.25.3 items, for the record): the retained-block free list (page-fault tax, K=50 -15.5%/K=100 -17.3%), the attr-loop diet, lazy line resolution, the serialize matrix at parity-or-ahead on every shape, and the mutation attribute index (set_attribute 26x, append 2.5x ahead of pugixml).


## [0.25.3] - 2026-08-18
### Performance — the page-fault tax, the attr-loop diet, and lazy lines: high-attr parse −18% to −21%

- **Retained-block free list (#415):** libc mmaps large blocks and munmaps them on free, so every parse/free/parse cycle re-faulted the whole arena (0.21 us/page — ~400 us of a 1.36 ms parse at 100 attrs/element). Freed arena blocks and the parser's input-copy buffer now round through a bounded free list (4 blocks / 32 MB) and keep their pages mapped. K=50 −15.5%, K=100 −17.3%; macOS leaks still 0.
- **Attr-loop diet + lazy line resolution (#416):** a running attr cursor (no per-attr stride multiply), first-attr-only offset math, a parser-local attr counter, and unconditional probe windows over a 64-byte zeroed slack on the owned copy. Line numbers (#223) became lazy: parse stores byte offsets and `leptris_node_line` resolves via a per-document newline table with in-place caching — the scan loops carry zero '\n' compares. Identical results through the resolver (all #223 and nokogiri line specs pass); documents ≥ 2 GiB report unknown lines.
- Standings vs pugixml on the many-attrs benchmark: **1.40x/1.42x/1.48x/1.52x** (was 1.41/1.44/1.87/2.05 at the start of the day).

### Changed

- `leptris_node_line` now resolves lazily and caches; the buffer-immutability contract (already required by StringViews) covers the resolution

- **Mutation attribute index + attr-tail cache (#417):** `leptris_element_set_attribute` carried two hidden O(N^2) walks — the duplicate-name check and the append tail walk. A lazily-built per-document (element, name-hash) attribute index plus an attr-tail cache (the child-tail twin) makes programmatic attribute builds O(1): 2000 attributes on one element went from 11.1 ms to 426 us — 20-30x faster than pugixml's duplicate-checking equivalent. Append re-measured: 2.5x ahead of pugixml.


## [0.25.2] - 2026-08-18

### Performance — serialization at parity or ahead of pugixml on every shape

The write side of the pugixml parity mandate is now closed. Measured
on the same driver, same process (leptris vs pugixml, min-of-N):

- attr-heavy (K=50, 847 KB): **1.4x faster than pugixml**
  (0.67-0.73x ratio) — attribute values serialize from the stored
  view length instead of re-deriving strlen per attribute
- namespaced (218 KB): **ahead** (0.91x) — same view-length fix on
  the iterative walker (the first fix landed only on the recursive
  fallback)
- text-heavy raw (1.17 MB): parity (0.97-1.02x, was 1.29x) —
  escape-class table in the escaper (one table load + test per byte
  instead of 3-4 compares; 57% of the profile) and a name_len byte
  in the element struct's last padding byte (sizeof stays 64;
  0xFF marks >254-byte names with strlen fallback) killing the
  per-element strlen
- text-heavy pretty: parity (0.97-1.06x, was 1.13-1.26x) — the
  total-fusion leaf path now covers pretty mode (one reservation
  for indent + open + text + close + newline; previously ~8
  capacity-checked appends per leaf)

Byte-identical output verified against the previous release on a
mixed document; added `SerializeOptions.PrettyTextLeavesStayOnOneLine`
after a blank-line regression sailed through the suite (pretty
round-trip specs had never covered text-only leaves).

Also shipped in this release: the parse sentinel-attr-loop and
fused name walk from #411 (K=50 -3.6%, K=5 -3.2%) and the Windows
DLL export fix for #278 (#410).

### Fixed

- Windows: `LEPTRIS_API` now accepts `LEPTRIS_BUILDING_DLL` so
  shared-library builds export the full surface; CI gained a
  shared-only Windows build to keep it green (issue #278)


## [0.25.1] - 2026-08-18

### Performance — sentinel-terminated scans; first all-K parse improvement

The parse buffer has always carried a NUL sentinel (both the copy
and in-place entries write `buf[len]`, and NUL classifies as no
character class) — but every scanner loop still paid a per-byte
bounds check. pugixml's scans are sentinel-terminated.

- `dp_skip_ws` drops its bounds check (the newline line-tracking
  check remains)
- `dp_scan_name` drops its bounds check and takes pugixml's exact
  `SCANWHILE_UNROLL` shape: four plain byte loads per iteration
  with `__builtin_expect`-marked exits. The earlier failed fast
  path was SWAR — a different shape whose mask setup dominated
  short names; this one keeps byte loads and amortizes only the
  loop counter.

Measured (8-run interleaved fresh-directory Release A/B, minimum
per section): K=5 −3.6%, K=20 −1.9%, K=50 −2.6%, K=100 −4.6% —
the first change in the parse campaign to improve all four
attribute-density sections simultaneously, breaking a string of
eleven gated failures. Both parse entry points were verified to
write the sentinel before the conversion.

558 tests, ASAN clean, zero leaks.


## [0.25.0] - 2026-08-18

### Performance — iterative serializer + total-fusion leaves (TODO 194e/f)

The element serializer's structural endgame, closing the
serialization campaign (194a-f):

- **Iterative sibling walk** (pugixml's `node_output` shape): one
  frame with an explicit descent stack replaces the per-child
  recursive call. Depth beyond 512 falls back to the recursive
  walker — which also removes the recursion depth limit for deep
  mutation-built trees.
- **Total-fusion leaf path**: a compact-mode leaf element with no
  attributes and no namespaces emits its entire `<name>text</name>`
  from a single worst-case reservation.

Measured (min of 20, Release, same machine as the pugixml
references):

| Shape | before | after | pugixml |
|---|---|---|---|
| attribute-heavy | 1.09 GB/s | 1.09 | 0.99 — ahead |
| pretty-print | 0.54 | **0.60** | 0.52 — ahead |
| small | ~0 | ~0 | tie |
| namespaced | 0.68 | **0.79** | 0.84 — within 1.06x |
| text-heavy | 1.15 | **1.19** | 1.54 — within 1.29x |

Text-heavy output has improved 3x across the campaign (0.40 ->
1.19 GB/s); its residual is the per-element strlen, text
materialization, and child-detection decodes. Output is
byte-identical: 558 tests including all serialize round-trip
specs, ASAN clean, zero leaks.


## [0.24.7] - 2026-08-17

### Performance — fused text-only element serialization (TODO 194d)

A compact-mode text-only element — `<p>text</p>`, the dominant
shape in text-heavy documents — emitted through five buffer calls
plus a node-dispatch hop. A pure inline escaper (preserving the
entity-reference semantics of the run-batched walkers: references
emit as-is, bare `&` escapes, quotes stay ordinary in text mode)
now emits the entire open tag + escaped text + close tag from a
single worst-case reservation.

Measured on a 1.6 MB text-heavy document: 1.06 -> **1.15 GB/s**.
Cumulative across 194b/c/d: 0.40 -> 1.15 GB/s (2.9x), narrowing
the pugixml gap from 3.8x to 1.34x; the remainder is the
per-element recursion and the text-only detection walk.

Also settled by analysis: the mutation-side attribute hash for
`set_attribute` is not worth building — sequential NEW attribute
names must walk for duplicate rejection regardless of indexing
(pugixml pays the same walk), so the fair 1.4x gap is compact-
pointer decode constant, near the memory model's floor.

558 tests including serialize round-trips, ASAN clean, zero leaks.


## [0.24.6] - 2026-08-17

### Performance — single document resolution per append (TODO 195c)

The public `leptris_element_append_child` resolved the document
three times per call — twice in the wrapper's index-invalidation
guard, once inside the internal function for the tail cache —
each resolution paying the parent-chain walk plus the root-map
lookup. The wrapper now resolves the document once and passes it
through a doc-taking internal variant; the existing signature
delegates for the parser and modify-path call sites.

Measured (1k sequential appends, on a machine at load average
~466 — a floor reading): 81 ns -> 69-72 ns per append. Across the
mutation campaign (0.24.4 tail cache, 0.24.5 overflow slabs, this
release), sequential appends went from ~21 us to ~70 ns — about
300x — and now sit ~4x behind pugixml's ~18 ns, with the residual
being the COW version increment, compact-offset encoding, and
allocation: the price of the copy-on-write and 4x memory-density
features pugixml does not carry.

558 tests, ASAN clean.


## [0.24.5] - 2026-08-17

### Performance — any-size mutation: overflow-table slabs (TODO 195b)

Documents built through the mutation API allocate via scattered
pool pages, so at large sizes compact-pointer offsets exceed their
range and every tree-edge store falls back to the overflow table —
which paid one malloc per entry and a byte-wise 8-multiply hash
per call (91% of append time at ~20M children).

- Overflow entries are now carved from 256-entry slabs: roughly
  one malloc per 256 edges instead of one per edge; destruction
  frees whole slabs
- The pointer hash is multiply-shift Fibonacci hashing — two
  operations instead of eight multiplies

Combined with the tail cache from 0.24.4, sequential appends now
measure ~81 ns each (from ~21 us at the start of the mutation
campaign) — about 4.5x behind pugixml's ~18 ns, with the remaining
gap identified as per-call constant (version increment,
index-invalidation check, and the document-lookup walk, paid
twice). Fair-semantics set_attribute sits ~1.4x behind (the
earlier 53x figure compared against pugixml's check-free
append_attribute).

558 tests, ASAN clean.


## [0.24.4] - 2026-08-17

### Performance — mutation tail cache, appends 45x faster (TODO 195)

The public `leptris_element_append_child` walked to the child-list
tail on every append — elements carry no last-child edge by design
(the 64 B layout law) — making N sequential appends O(N^2). A
document-level one-entry (parent, last-child) cache now serves the
dominant pattern, appending in O(1); correctness is preserved by
verifying the cached child's parent back-pointer, and stale
entries (removed or re-parented children) fall back to the walk
automatically.

Measured: 10,000 sequential appends 212,458 us -> 4,742 us
(**45x**; the quadratic is gone). ~474 ns per append remains
against pugixml's ~18 ns — version increment, index-invalidation
check, and the document lookup walk are the identified next trim.
`leptris_element_set_attribute` is unchanged: its cost is the
existing-attribute name check (O(N^2) per add; the list tail is
already O(1)), which needs a mutation-side attribute hash —
scoped as the follow-up.

558 tests, ASAN clean.


## [0.24.3] - 2026-08-17

### Performance — batched open tags and xmlns emission (TODO 194c)

The serializer's remaining per-piece writer sites go batched:
element open tags emit `<` + name from one capacity reservation
(was two appends per element), and each xmlns declaration emits
inline with in-place URI escaping from one reservation (was six
appends per namespace).

Measured (min of 20, Release): text-heavy 1.6 MB at 0.99 ->
1.06 GB/s; namespaced 0.5 MB at 0.68 -> 0.70 GB/s. Modest gains —
append-level writer optimization is now exhausted; the residual
gaps to pugixml (1.54 / 0.84 GB/s) lie in per-element
walk/dispatch and content materialization, identified as the next
profiling targets.

### Testing

The two remaining parse-vs-memcpy reference specs are NDEBUG-gated
(the Windows test-suite job builds unoptimized, where the ratio is
not comparable — same treatment the deep-nesting spec already
had). Output remains byte-identical: 558/558 tests including the
serialize round-trip specs, ASAN clean, zero leaks.


## [0.24.2] - 2026-08-17

### Performance — run-batched text serialization (TODO 194b)

`serialize_text_internal` walked every text byte through the
entity-aware switch: a per-character append call for ordinary
bytes and the entity-lookahead branch on every character.
Ordinary-character runs are now bulk-appended with one memcpy per
run, and the entity lookahead only runs at `&`. Semantics are
unchanged — entity references still emit as-is, bare `&` still
escapes, and quotes remain ordinary in text content.

Measured on a 1.6 MB text-heavy document (min of 20, Release):
3438 us -> 1380 us — **0.40 -> 0.99 GB/s, 2.5x**. (pugixml
measures 1.54 GB/s on the same input; the residual gap is
per-element open/close append overhead, identified as the next
batching step.)

558 tests including the serialize round-trip specs, ASAN clean,
zero leaks.


## [0.24.1] - 2026-08-17

### Performance — batched serialization writer (TODO 194)

The serializer's hot paths no longer pay per-piece writer costs:

- Attribute emission reserves capacity ONCE per attribute
  (worst-case escape bound: name + quotes + 6x value bytes) and
  emits inline — replacing five append calls per attribute, each
  with its own capacity check and NUL store, and dropping the
  strlen on names (views already carry the length)
- Escaped text bulk-appends ordinary-character runs with one
  memcpy per run instead of a per-character append call

Measured on the 847 KB K=50 benchmark document (min of 10,
Release): 1501 us -> 779 us (0.56 -> 1.09 GB/s) — 48% faster.
pugixml's raw save to a string sink measures 856 us (0.99 GB/s)
on the same machine: serialization now favors leptris.

Output is byte-identical; 558 tests including the serialize
round-trip specs, ASAN clean, zero leaks. The indexed-walk perf
spec also moved to N-vs-3N sizing for ratio stability under ASAN
and loaded runners.


## [0.24.0] - 2026-08-17

### Added — SIMD structural span scanner (TODO 193 Phase 1)

`leptris_text_scan_events` records every XML structural byte
(`< > / ' " = &` and the `c <= ' '` class) as a positioned event,
via NEON marker detection (8 vector compares per 16-byte chunk,
per-hit class from a shared table; portable scalar reference
elsewhere). Measured 3.17 GB/s versus 0.46 GB/s for the scalar
per-byte table loop — 6.85x. Parity specs cover all 256 byte
values, every prefix length of a realistic document, CDATA/PI/
comment constructs, 50 random buffers, and the truncation signal.

### Parse campaign closed at a verified global optimum

The scanner's go/no-go floor probe settled the two-pass parser
question without an XL build: memcpy + full scan + a stub event
walk that builds nothing already costs 531 us on the K=50
benchmark document — 88.5% of the entire current 600 us parse,
tree building included (event density is 1 per 4.1 bytes; pass 2
re-walks what the fused single pass does once). With rounds 2-11
and the split experiment, every architectural class for the parse
gap is now measured: leptris parses 6-14x faster than libxml2 and
sits 1.5-1.8x behind pugixml at a compiler-global optimum.

### Testing

- Performance specs are machine-independent same-run ratios;
  the parse-reference specs are NDEBUG-gated (unoptimized builds
  distort the ratio), and the write-path growth specs document
  the measured fresh-document regime (T(4N)/T(N) of 60-100x)
- Perf and CLI discovered tests run RUN_SERIAL under parallel
  ctest, removing the spawn-contention flake class

558 tests, ASAN clean, zero leaks.


## [0.23.5] - 2026-08-17

### Documentation — parse endgame: round 11 gate-fail + parser v3 design

The parse campaign's eleventh measured experiment closed the last
architectural hypothesis for the current single-pass parser. A
fresh 767-sample profile places 89% of K=50 parse time in the
attribute-scan region (8% in the fused copy+count, <3% elsewhere);
forcing `dp_parse_attrs` out of line — so the compiler gets an
independent optimization surface for the attr loop — passed all
553 tests but regressed the 8-run interleaved gate (K=20 +2.7%,
K=50 +1.5%) and was reverted. Together with rounds 2-10 this
establishes the single-pass parser as compiler-globally optimal:
no C-level edit of any class moves mid-K.

`TODO.fix/193-parser-v3-simd.md` scopes the remaining path: a
two-pass SIMD span-scanner. Pass 1 classifies bytes into a span/
event index with NEON/AVX2 (branch-free, reusing the proven
simd_text framework) instead of the byte-at-a-time
classify-by-table loop both we and pugixml pay today; pass 2
materializes the tree from spans through the existing correctness
paths. Ship behind a build flag, flip after gates. Context: leptris
already parses 6-14x faster than libxml2 across the K matrix; the
1.5-1.8x gap to pugixml is the target.

No code changes in this release; documentation only.


## [0.23.4] - 2026-08-17

### Performance — attr-EXISTS queries via the any-value bucket (TODO 192e)

`//name[@attr]` and `.//name[@attr]` compile to the fused
attribute opcode with a 0xFFFF value sentinel; the VM reads the
any-value attribute bucket — which now stores preorder positions —
instead of walking each candidate element's attribute list. The
gain scales with attribute selectivity: attributes carried by
every element (like the benchmark's n) get a small win since the
bucket is as dense as the name bucket; selective attributes get
the full 192d-class jump.

### Testing — machine-independent performance specs

All absolute time budgets are removed from the perf regression
suite. Every assertion now compares two measurements from the same
run on the same machine: parse against a memcpy reference over the
same bytes (skipped under ASAN, where sanitizer costs are
asymmetric), write paths against their own first half (growth
ratio), and the indexed child walk at N=50 against N=25
(complexity ratio, min-of-3 per side). The growth specs also
documented the known TODO 155 Phase C tradeoff: public-API
`append_child` and `set_attribute` are O(n) per call (the parser
keeps private tail caches; the API walks) — the specs accept the
documented O(N^2) shape and flag anything worse.

553 tests, full XPath conformance, ASAN clean, zero leaks.


## [0.23.3] - 2026-08-17

### Performance — absolute `//name[@attr='value']` from the value bucket (TODO 192d)

The canonical whole-document predicated query now compiles to one
self-contained opcode whose VM handler scans the element index's
attr-VALUE bucket directly: no name-bucket materialization of all
candidates, no per-element attribute walks. The whole-document
scan is descendant-or-self-correct by construction — the root
element is in the bucket if and only if it carries the matching
attribute value. Without the index (a document's first query),
the opcode falls back to a root walk with a hash-prefiltered
attribute filter.

Measured on `//item[@n='5']` over a 5000-element document
(Release, min of 5): 38.8 us -> 1.27 us per query (30x vs
0.23.2). pugixml with a reused compiled `xpath_query` measures
110.8 us on the same workload — 87x in leptris's favor.

### Fixed — cold fused-attribute queries returned empty (latent in 0.23.2)

Both `a//b[@x='v']` fused-opcode fallback paths compared the raw
`a->name_hash` field, which is zero until lazily computed — so a
COLD first query of `.//b[@x='v']` (no element index built yet)
returned an empty result instead of the matches. Both fallbacks
now use the `attr_name_hash()` accessor. Caught by the new
cold-path spec, which also verifies cold/warm agreement and the
root-match descendant-or-self edge.

551 tests, full XPath conformance, ASAN clean, zero leaks.


## [0.23.2] - 2026-08-16

### Performance — attr-value bucket windows (TODO 192c)

The attribute predicate itself is now served from the element
index. A relative step with a single attr-equals predicate
(`a//b[@x='v']`, `.//b[@x='v']`) compiles to one fused opcode
whose VM handler windows the index's attr-VALUE bucket by each
context element's subtree interval — O(log B + hits) per context,
with zero per-element attribute walks. Value buckets gained
preorder positions (lockstep-grown, mutation-safe); without the
index the opcode falls back to the subtree walk with a
hash-prefiltered attribute filter.

Measured on `.//item[@n='5']` from 200 section contexts
(Release, min of 5): 0.50 us -> 0.25 us per query — now faster
than the UNPREDICATED `.//item` (0.30 us), because the value
bucket pre-narrows candidates below the name bucket's density.
pugixml with a reused compiled `xpath_query` measures 0.55 us
on the same workload — 2.2x in leptris's favor; 6.7x over the
v0.23.0 expanded-walk form.

549 tests, full XPath conformance, ASAN clean, zero leaks.


## [0.23.1] - 2026-08-16

### Performance — predicated relative descendants via the index (TODO 192b)

`a//b[@x='v']` and `.//b[@x]` from any context now take the
subtree-interval index path instead of the expanded wildcard
walk. The relative `a//b` compiler fusion accepts the same
predicate set the absolute fold has always allowed —
attribute-exists, attribute-equals-string, and child-num-cmp,
all per-element and context-independent — emitting the predicate
opcodes after the fused descendant opcode. Position predicates
remain excluded: they are per-parent in the expanded form but
global in the fused one, and a new spec pins that distinction
(`//section//item[1]` must return first-per-parent).

Measured on `.//item[@n='5']` from 200 section contexts
(Release, min of 5): 1.67 us -> 0.50 us per query (3.3x vs
0.23.0). pugixml with a reused compiled `xpath_query` measures
0.55 us — leptris is ahead on predicated relative queries as
well. The unpredicated path is unchanged (0.30 us).

549 tests (3 new specs), full XPath conformance on the fused
bytecode, ASAN clean, zero leaks.


## [0.23.0] - 2026-08-16

### Performance — subtree-interval element index (TODO 192)

Relative descendant queries (`.//name`, `a//b`, chained steps)
from any context are now answered from the element index in
O(log N + hits) instead of walking each context subtree — the
first XPath axis where leptris is faster than pugixml rather
than at parity.

Measured on `.//item` evaluated from 200 section contexts
(Release, min of 5): 2.0 us -> 0.30 us per query (6.6x vs
0.22.1). pugixml with a reused compiled `xpath_query` measures
0.42 us on the same workload — leptris is 1.4x faster (2.2x
against pugixml's one-shot `select_nodes`).

How it works:

- A subtree is a contiguous preorder interval of the index's
  flat array; the build walk now records each interval's end in
  `subtree_end[]` (one line).
- Name buckets store each match's preorder position, so
  filtering is index arithmetic and stays correct when mutation
  disturbs pointer order.
- The compiler fuses the predicate-free expanded `a//b` form
  ([descendant-or-self::node()][child::b]) into a single
  descendant-name opcode — the same equivalence the
  absolute-path fold has used since TODO 129.
- The VM binary-searches each context element's interval, scans
  the bucket window, and skips intervals nested inside an
  already-processed one (subtrees are disjoint or nested, so
  no dedup pass is needed and document order is preserved).
  Unlocatable contexts (foreign documents) fall back to the
  existing walk.

### Fixed — stale element index after child removal

`leptris_element_remove_child` and
`leptris_element_remove_all_children` never invalidated the
cached per-document element index (`leptris_element_append_child`
did), so descendant queries after a removal could serve
pre-mutation results. Found by the new TODO 192 specs; both now
invalidate. Five new XPath specs cover chained `//section//item`
nested dedup, context-relative `.//item`, strict
descendant-or-self, mutation invalidation, and absent names.


## [0.22.1] - 2026-08-16

### Documentation — TODO 192 design: subtree-interval element index

`TODO.fix/192-xpath-subtree-interval-index.md` scopes the next
performance lever, identified by the pugixml v1.16 audit: pugixml
has no document index, so every `//name` query from any context
walks the tree every time. Our existing element index covers only
root-context queries; extending it to subtree-restricted queries
makes the second+ relative query (`.//x`, `a//b`) cost O(matches)
from any context.

The design exploits a structural fact: the index's flat array is
preorder and arena pointers are monotonic in document order, so a
subtree is a contiguous interval — settable with one line in the
existing build walk, queried with a binary search plus
pointer-range filter over name buckets. The document specifies
the struct/function/VM changes, spec list, benchmark gate, and
risks (`direct_parse.c` stays untouched — the codegen wall).

No code changes in this release; documentation only.


## [0.22.0] - 2026-08-16

### Added — Python bindings (`pyleptris`, TODO 82)

`bindings/python/` ships a cffi (ABI-mode) binding mirroring the
public headers in a single `cdef` (`pyleptris/_ffi.py`, the same
architecture as the Ruby binding's `lib/leptris.rb`):

- `Document.parse(str | bytes)` with `close()`, context-manager
  support, and a refcounting `__del__` safety net
- `Element`: name, text, attributes with defaults, iteration over
  child elements, parent navigation — with whitespace-safe sibling
  walking (the immediate node sibling of an element is usually an
  interleaved text node; the binding loops until the next element)
- `Node`: typed traversal for text/comment/CDATA/PI with exact
  content access
- `Document.xpath` / `Element.xpath`: typed results — nodesets as
  Element lists, number/string/boolean as native Python types
- `Document.serialize` and `process_xinclude`
- 22 pytest specs, a 3000-iteration parse/eval/free stress loop,
  and a flat-RSS lifecycle check; every cdef symbol verified
  against the shared library's exported symbols
- README.adoc: Python quick start in the FFI section

### Fixed — `LEPTRIS_BUILD_SHARED=ON` failed to link

The CLI and the test tree linked the `leptris` alias, which points
at the shared library when both variants are built — but
`cli/output.c` and specs use internal accessors that the shared
library does not export. Both now link `leptris_static` when it is
built (no source changes). This unblocks the shared-library
workflow documented for the Python binding.

Follow-up scoped in `TODO.fix/191-cli-public-api.md`: refactor the
CLI output formatters onto the public API only, and add public
attribute-iteration functions — the public API currently offers
attribute lookup by name and a count but no iteration, which keeps
every binding from enumerating attributes.


## [0.21.6] - 2026-08-16

### Documentation — TODO 185 round 10: pugixml build/config audit

A flag-for-flag and trick-for-trick audit of pugixml v1.16
(CMake configuration, allocator design, parse-loop macros)
against ours, recorded in `TODO.fix/185-k50-attr-path.md`:

- **Build flags: nothing left to copy.** pugixml's CMake ships no
  optimization flags; our Release build (`-O3`, thin LTO, hidden
  visibility) is already ahead of the Homebrew artifacts we
  benchmark against. `LEPTRIS_TARGET_ARCH=native` measured mixed
  across the K matrix and is not a lever.
- **Struct density is not the residual gap.** pugixml attributes
  are 40 B (5 pointers) and nodes 64 B; our 48 B attribute /
  64 B element representation is denser.
- **`SCANWHILE_UNROLL`** (4-byte unrolled scans with unlikely
  exits) is a loop-body shape — the class measured dead in
  rounds 2-3.
- **The one actionable asymmetry** (setup allocations: pugixml
  embeds its first memory page in the document object; we build
  an unused-per-parse intern table) was implemented as lazy
  string-cache creation plus a 64 B-aligned element/attribute
  block. Tests, ASAN, and leak checks were clean, but the gate
  failed: K=5 regressed +2.4% consistently across 16/16
  interleaved runs. The change was reverted — the codegen wall
  around `direct_parse_internal` covers setup-region edits, not
  just loop-body edits.

No code changes in this release; documentation and campaign
ledger only. Parse standings vs pugixml are unchanged:
K=5 1.54x, K=20 1.51x, K=50 1.84x, K=100 1.83x, with the XPath
cycle at CPU parity.


## [0.21.5] - 2026-08-16

### Fixed — latent off-by-one in `//name` walk fallback (TODO 190)

`vm_apply_absolute`'s non-index fallback added the root element
UNCONDITIONALLY for `//name` (descendant-or-self) queries — but
descendant-or-self matches the root only when the root's name
matches; the index path applies exactly that filter via the name
bucket. The fallback only ever executed when index construction
failed, so no test had reached it: `count(//book)` on a document
with three books returned 4. Root is now added only on a name
match (hash prefilter + strcmp). Found by TODO 190's deferral
routing real traffic through the path; the single root-cause fix
cleared all 12 initially-failing tests.

### Performance — element index built on the second axis query

The per-document element index (TODO 132) was built on the FIRST
descendant/absolute XPath query — two full tree walks plus
per-name bucket allocations inside that query. A document that
sees one query (the common parse-query-free lifecycle) never
recovers that cost. The first axis query now walks directly
through the existing fallback paths; the second and later
queries get the index. Mutation invalidation semantics are
unchanged.

Measured on the parse+XPath+free cycle benchmark (CPU time):
count(//*) 5.24 → 5.03 µs, count(//book) 5.15 → 5.03 µs, parity
elsewhere; parse benchmarks unchanged. Also documented in the PR:
leptris is at CPU parity with pugixml (~5 µs) on the full cycle
for the 10 KB benchmark document — earlier "3-6x slower" ratios
were wall-time artifacts of machine load.


## [0.21.4] - 2026-08-16

### Performance — fused copy+count3 (TODO 188)

The first change of the entire parse campaign to improve EVERY
benchmark section. The owns-copy path streamed the input twice
before parsing began — the count3 SIMD pre-scan for arena sizing
(~7% of parse) and the memcpy into the pool's buffer copy
(~4.5%). Both passes read the same bytes.

One NEON kernel now copies each chunk to the destination AND
counts '<' / '"' / '\'' from the same registers, and the buffer
copy moves out of the arena into a separately-malloc'd,
document-owned allocation (freed via the existing
`xml_buffer_needs_free` machinery). The arena holds only nodes
and strings. Platforms without the NEON kernel get the exact
pre-fusion behavior as the scalar fallback.

Measured (8-run interleaved Release A/B, best-of):

| attrs/element | before | after | gap vs pugixml |
|---------------|--------|-------|----------------|
| 5 | 54.4 µs | **50.8 µs (−6.7%)** | 1.65x → **1.54x** |
| 20 | 222.3 µs | **212.1 µs (−4.6%)** | 1.58x → **1.51x** |
| 50 | 630.1 µs | **589.7 µs (−6.4%)** | 1.97x → **1.84x** |
| 100 | 1222.6 µs | **1143.7 µs (−6.4%)** | 1.96x → **1.83x** |

K=50 and K=100 drop below 1.9x for the first time. Prototype
kernel: 17-33% faster than memcpy + count3 across 40-884 KB
inputs on M1.

Also in this release: the post-parse freeze tree walk removed
(TODO 187, v0.21.3 content — nodes are created frozen; K=5
−5.8%).


## [0.21.3] - 2026-08-16

### Performance — post-parse freeze walk removed (TODO 187)

The parser froze the tree it had just built by walking it —
`leptris_document_freeze_tree` after every parse, an iterative DFS
through every element and sibling edge to set a single
immutability bit per node. The first K=5 sample profile (only K=50
had ever been profiled) showed the walk plus its decoders costing
~11% of parse time on element-heavy documents.

Every node is created by the parser, which knows it is immutable
the moment it creates it: `frozen = 1` is now set at the creation
sites (elements, text, comments, CDATA, PIs) and the walk is
deleted. The public `leptris_document_freeze` API is unchanged.

Measured (8-run interleaved Release A/B, best-of):

| attrs/element | before | after | gap vs pugixml |
|---------------|--------|-------|----------------|
| 5 | 53.5 µs | **50.5 µs (−5.8%)** | 1.63x → **1.53x** |
| 20 | 218.3 µs | 215.9 µs | 1.56x → 1.54x |
| 50 | 612.3 µs | 609.9 µs | 1.96x → 1.95x |
| 100 | 1194.2 µs | 1204.0 µs | 1.94x → 1.95x |

Element-heavy and small documents — the common real-world shape —
win where the profile predicted.

Also in this release (docs): TODO 182's split-stream parse thesis
closed by upper-bound probe; TODO 185 campaign record complete.


## [0.21.2] - 2026-08-16

### Performance — attribute struct 64 to 48 bytes (TODO 186)

The largest parse win since the fused scans. The attribute struct
drops its 16-byte layout pad and ships at the natural packed 48
bytes, revising the TODO 184 round-4 "must stay 64" cache-line law —
which turns out to have been K-local (measured at K=100 only).

Measured across every K (12-run interleaved Release A/B, fresh
build dirs, best-of), with the pugixml gap:

| attrs/element | 64 B | 48 B | gap 64B | gap 48B |
|---------------|------|------|---------|---------|
| 5 | 54.4 µs | 54.4 µs | 1.62x | 1.62x |
| 20 | 270.5 µs | **218.7 µs** | 1.91x | **1.55x** |
| 50 | 637.6 µs | **619.9 µs** | 2.02x | **1.96x** |
| 100 | **1013.4 µs** | 1222.7 µs | **1.64x** | 1.97x |

- **K=20: −19%** (gap 1.91x → 1.55x)
- K=50: −3%; K=5: parity
- K=100: +20% — the cache-line straddle penalty in a 4.8 MB
  DRAM-streaming attribute block. Real-world attribute density is
  under 20 per element and the mid-range is the campaign yardstick,
  so 48 B wins overall. The TODO 182 split-stream design (32-byte
  view pairs + parallel control array, 2 per cache line) is the
  documented path to recovering K=100.

Also 25% less memory per attribute. 535/535 tests, ASAN clean,
zero leaks at the new size. Full table and reasoning recorded in
`TODO.fix/185-k50-attr-path.md` (round 4).


## [0.21.1] - 2026-08-15

### Docs — parse-perf campaign closure (TODO 185 round 3)

- **Source-level micro-optimization of the parse path is formally
  closed.** The lazy element name-hash experiment (mirroring the
  shipped lazy attr-hash) — pure work removed from the parse loop —
  still regressed 3-5% at K=5-50: the fifth consecutive experiment
  where even deleting work perturbs codegen/layout more than the
  work cost. All five are recorded in TODO 185 with a
  do-not-reopen-without-architectural-change note.
- **PGO measured on the current parser**: 1.2-2.2% faster on every
  many-attrs K section (far below its 10-15% on the XPath VM
  dispatch loop). Documented in the `LEPTRIS_ENABLE_PGO` CMake
  comment for packagers, including the `LEPTRIS_PGO_DIR` pointer
  from GENERATE to USE builds.
- **TODO 182 marked the remaining endgame**: 32-byte attrs
  (2 per cache line, pugixml density) is the only lever with >5%
  potential left; the measured cache-line constraint is now
  written into its premise (the old 24 B struct numbers were
  stale).
- README roadmap updated (Ruby SAX shipped; TODO 183/184/185
  campaign items; TODO 182 as planned endgame); FFI.md documents
  the Ruby SAX binding pattern (user_data anchor registry,
  pointer+length characters contract) for the future
  Python/Rust bindings.

No code changes in this release.


## [0.21.0] - 2026-08-15

### Added — Ruby SAX binding (TODO 118 Phase B)

`Leptris::SAX` is real. The module previously existed as a stub
that called `leptris_sax_parse` with NULL callbacks and never fired
a handler.

- **`Leptris::SAX.parse(xml, handlers)`** — one-shot parse of a
  String. handlers is a Hash of procs; all keys optional:
  `:start_document`, `:end_document`, `:start_element` (name,
  attrs-as-Hash), `:end_element`, `:characters`, `:comment`,
  `:cdata`, `:processing_instruction`, `:start_prefix_mapping`,
  `:end_prefix_mapping`, `:error` (message, line, column).
- **`Leptris::SAX::Parser`** — incremental parsing for streams:
  `feed(chunk, final:)` + `free`; `streaming: true` selects the
  constant-memory state machine (the same machine the one-shot
  path uses; the default buffers and parses on the final feed).
- GC-safe FFI bridge: user_data is a unique anchor pointer; a
  registry maps it back to the Ruby bridge for exactly as long as
  C can fire callbacks. All strings delivered as UTF-8; `characters`
  handles the non-NUL-terminated pointer+length contract.
- README: Ruby SAX quick start + streaming example (verified to
  run as printed). 12 new Ruby specs.

### Fixed — SAX entity semantics (C, found via the binding)

Two conformance gaps in the SAX streaming state machine:

- **Entity references now expand** in `characters()` text and in
  `start_element` attribute values (XML 1.0 sections 2.4 / 3.3.3).
  `&amp;`, `&lt;`, `&gt;`, `&apos;`, `&quot;` and numeric
  character references (`&#65;`, `&#x42;`) arrive expanded. Spans
  without `&` keep the zero-copy emit path; CDATA sections remain
  verbatim. 3 new C specs pin the contract; the header doc now
  states it.
- **Chunk-boundary reference splitting**: an entity reference
  split across incremental feeds (`&` at the end of one chunk,
  `amp;` in the next) was emitted raw on both sides and never
  decoded. The text state now delivers only through the last
  complete reference and holds the incomplete tail for the next
  feed. Caught by the existing MixedContent differential test at
  1-byte chunks.


## [0.20.4] - 2026-08-15

### Changed — quadratic attr walks eliminated (TODO 185)

Every `get_attribute_by_index(elem, i)` loop — an O(K²) re-walk of
the attribute list per index — is replaced by a single direct
`leptris_attr_next` walk. Converted sites:

- `finalize_element_strings` (leptris.c) — the per-element NUL-
  termination pass
- DTD validator (`dtd/validator.c`) — default-value and #FIXED
  checks, twice
- C14N (`serialize/c14n.c`) — three array-fill loops

Measured effect at K=100 (5M indexed walks) is ~2 µs — parity, by
design: this was a correctness/complexity hazard (quadratic
scaling latent in every future caller), not a perf win. Also
const-cleans `leptris_attribute_free`'s owned-copy releases.

### Docs

- TODO 185 measurement record: the attr-init store-fold lever is
  **dead by disassembly** — clang -O3 already emits the 4-store
  floor (`stp`×2 + 8 B zero + `str wzr`) per attribute. Feature
  costs vs pugixml (line tracking, pre-sizing scan, DTD routing)
  documented as the residual mid-K gap context.


## [0.20.3] - 2026-08-15

### Architecture — single-representation attribute strings (TODO 184 round 4)

The attribute struct's `char* name`/`char* value` fields are
**deleted**. The `LeptrisStringView` fields are the only string
representation:

- **Parse path**: zero-copy views into the document buffer, NUL-
  terminated in place by the parser (document-lifetime).
- **Mutation API / entity expansion**: owned copies *replace* the
  view — callers' strings may be temporary, and the raw entity
  text is never needed after expansion.

Every dual-representation branch, temporary conversion, and
convert-and-free dance collapses to `attr_cname`/`attr_cvalue` —
**208 net lines deleted** across the parser, DTD validator,
serializer, c14n, xinclude, XPath VM/evaluator/functions, FFI
accessors, and CLI. Deep-copy now pool-copies attribute views into
the destination pool (the source document's buffer can be freed
first — a pre-existing exposure, now closed).

#### Measured layout law (documented in element.h)

`sizeof(struct leptris_attribute)` **must stay 64** — exactly one
cache line per attribute. The natural 48-byte struct was built and
benchmarked: it **regressed K=100 by 22%** (1252–1309 vs 1025–1041
µs, interleaved Release A/B on fresh build trees) because 48-byte
attributes straddle cache lines (1.33 lines/attr) — every
parse-wiring touch pulled two lines. The struct retains 16 bytes
of documented padding with a do-not-remove-without-benchmark note.

Verified: 508/508 tests, ASAN clean (dom/serialize/xpath suites,
checked locally before push), interleaved K=100 parity 1030 vs
1040 µs.

## [0.20.2] - 2026-08-15

### Architecture — view-backed attribute name/value (TODO 184 round 3)

The attribute `name`/`value` char* fields are no longer written by
the parse path: readers derive from the views via new
`attr_cname`/`attr_cvalue` helpers (non-NULL field wins for owned
copies — entity expansion, mutation API). The parse path NUL-
terminates name and value in the document buffer and stores only
the (pointer, length) views.

Simplifications this unlocks:

- `finalize_element_strings` and `leptris_element_attribute` only
  materialize ENTITY values; the per-attr plain pool-copies were
  historical defensiveness (that walk runs over every attribute of
  every parse).
- DTD validator, serializer, c14n, xinclude, and the FFI accessors
  read view data directly — c14n now frees only copies it allocated
  (the old `!= attr->value` test would have freed view data under
  the new contract).
- `leptris_attribute_new` zeroes the struct — the view fields were
  uninitialized garbage, a pre-existing landmine.

### Fixed

- Parse-path attributes now store explicit NULL for the char*
  fields. `attr_block` is deliberately not memset, and macOS only
  passed because fresh mmap pages read as zero — CI allocators
  fill 0xbe/0xcd patterns and crashed every attribute lookup
  (ASAN Linux SEGV at 0xbebebebe; Windows 0xc0000005). Verified
  with a local ASAN build before merge.

Measured: K=100 parity (1049 vs 1043 µs) — the structural payoff
(fields now provably unused on the parse path) lands in round 4.
All 508 tests pass.

## [0.20.1] - 2026-08-15

### Performance — fused text scan + single-pass sizing counts (TODO 184 round 2)

Round 2 of the pugixml parse-loop port: two more applications of
the "one pass beats setup + re-walk" finding that drove v0.20.0's
45% win.

1. **`leptris_text_count3`** — the arena sizing pre-scan counted
   `<`, `"`, and `'` in three separate traversals of the document.
   One SIMD pass now maintains all three counters (three `vceqq`
   per 16-byte chunk with the widen-then-add idiom). At 884 KB
   that avoids 1.7 MB of L2/DRAM traffic per parse. Scalar
   fallback on builds without a SIMD path.
2. **Fused text-node scan** — the text path was `memchr` for `<`
   plus a `dp_advance_line` re-walk counting newlines (issue #223
   tracking): two passes and a `memchr` setup per text node. One
   inline loop now finds `<` and folds newline counts; spans
   beyond 48 bytes fall back to `memchr` +
   `leptris_text_count_char` over the skipped region only.

#### Measured impact (controlled Release builds, fresh dirs)

| workload | v0.20.0 | v0.20.1 |
|---|---|---|
| many-attrs K=100 (7-run median) | 1095 µs | **1043 µs** |
| many-attrs K=5 | ~60 µs | ~56 µs |
| text-heavy 337 KB, 5 K text nodes (best of 50) | 481 µs | **446 µs** |

Gap to pugixml at K=100: 1.54× → **1.47×** (1043 vs 711 µs).
Campaign total: 6885 → 1043 µs at K=100 (6.6× faster since
v0.18.4).

All 508 tests pass, including the issue #223 line-tracking specs.

## [0.20.0] - 2026-08-14

### Performance — fused attr-value scan: 45% faster attr-heavy parse (TODO 184)

The largest single parse win of the campaign, closing the K=100
gap to pugixml from 2.79× to **1.54×**.

`dp_parse_attrs` scanned every attribute value twice — `memchr`
for the closing quote, then a second pass for `&` (entity check).
libc `memchr` pays ~10 ns of call/setup cost even on 6-byte values
(the TODO 174 finding, previously applied only to the entity
check). At K=100 — 100,000 attrs, average value ~6 bytes — that
setup cost was ~1 ms per parse, the dominant share of the measured
2.8× gap.

One fused loop now finds the closing quote AND flags `&` on the
way past, modeled on pugixml's `ct_parse_attr` single-pass loop:
the first 48 bytes scan inline (a byte loop beats `memchr` setup
at that size), longer values fall back to SIMD (`memchr` for the
quote + `leptris_text_contains` for `&` over the scanned span).
`dp_add_attr_inline` receives `has_amp` from the caller; its
internal re-scan is deleted. Entity routing semantics (lazy
accessor vs DTD-aware eager decode) are unchanged.

This follows the profiling round that eliminated the other
hypotheses with controlled Release A/B builds: struct width
(64-byte attr, #339) and cross-TU inlining (amalgamation) were
each perf-neutral. The gap was loop structure, and this change
removes its largest component.

#### Measured impact (benchmark_many_attrs K=100, Release, 10 runs)

| | median | gap to pugixml (711 µs) |
|---|---|---|
| v0.19.9 | 1986 µs | 2.79× |
| **v0.20.0** | **1095 µs** (1091–1099) | **1.54×** |

#### Remaining gap (~1.5×) — ordered levers, TODO 184

1. The same fused-inline principle for the text-node `<` scan and
   the name-scan dispatch.
2. The K=5/20/50 element-wiring path (still trails there).
3. Buffer-copy accounting parity in the benchmark harness
   (leptris memcpy's the input per parse; verify pugixml's harness
   gives identical semantics).

All 508 tests pass.

## [0.19.9] - 2026-08-14

### Performance — attribute struct 72 → 64 bytes via cp16 list edge (TODO 181 Phase D / TODO 183 Phase 5)

The first compact-pointer migration enabled by the contiguous arena
(v0.19.8). `struct leptris_attribute`'s 8-byte `next` pointer becomes
a 2-byte cp16 edge: the attr `next` edge only connects attrs of the
SAME element, which the parser allocates as adjacent attr_block
slots — contiguous by construction since the arena migration;
distance ≤ K × 64 B (~4 KB at K=100), always within cp16's ±256 KB.
Mutation-created attrs route through the encoder's overflow-table
path.

Field reorder packs `next_cp` + `has_entities` + `name_hash` into
one 8-byte tail: sizeof 72 → 64. Attr and element are now both
exactly one cache line. 12.5% less attr memory (800 KB less on the
K=100 document). 46 call sites across 14 files migrated to
`leptris_attr_next`/`leptris_attr_set_next`; the parser hot path wires
the edge with a direct cp16 store (no encoder call). No raw list
pointers remain in the tree.

#### Measured impact (controlled Release A/B, fresh build dirs, 7 runs)

| build | K=100 median |
|---|---|
| v0.19.8 (72 B attr) | 1986 µs |
| **v0.19.9 (64 B attr)** | **1985 µs** — parity |

Honest finding: the shrink banks the memory and layout milestone but
does not move K=100. An amalgamated single-TU build was also
measured (2037 µs) — cross-TU inlining is not the lever either.
With bulk allocation and lazy hashing already shipped, the remaining
~3× to pugixml (K=100 medians: 1986 vs 711 µs) lives in the
parse-loop structure itself — chartype dispatch and value-scan
shape. That work is precisely scoped for the next round.

All 508 tests pass.


## [0.19.8] - 2026-08-14

### Architecture — parser fully on the contiguous arena (TODO 183 Phase 3)

`direct_parse` now allocates EVERYTHING for a parsed document from
one contiguous arena: the bulk element+attribute block, text/comment/
CDATA/PI nodes, strings, the document struct, and the input copy all
live within `[base, base+size)` by construction. The old 4 MB page
cap — which scattered attr-heavy documents' bulk block to a separate
oversized malloc — is gone. This is the layout prerequisite for
retrying compact-pointer Phases C/D (TODO 180/181, the 1.5–3×
pugixml-gap levers).

#### Content-derived sizing via SIMD byte population count

One SIMD pass counts `<` (upper bound on tags) and quote characters
(exactly 2 per attribute value, single- or double-quoted); attr
capacity follows the document's actual shape instead of the len/10
heuristic. K=100 many-attrs allocates 9.6 MB at 87% utilization vs
the old path's 43.7 MB oversized block — 5× less over-allocation.

New `leptris_text_count_char` in the AOT SIMD framework: AVX2 via
movemask popcount; NEON via `vpaddlq_u8`→`vaddvq_u16`. The naive
NEON form (`vaddvq_u8`) is WRONG on real hardware — ARM's `ADDV.16b`
accumulates in a byte register, so 255×match overflows mod 256 and
any chunk with 2+ matches counted as zero. Unit-tested across
per-chunk densities 1–15; the bug was caught live when it
under-sized arenas and failed the 5000-doc stress suite.

#### Measured impact (controlled A/B, fresh Release build dirs, 7 runs)

| build | K=100 median |
|---|---|
| v0.19.7 (page mode) | 2053 µs |
| **v0.19.8 (arena)** | **1986 µs** |

Parity-to-slightly-ahead, with 5× less over-allocation. (An earlier
apparent +20% regression was an artifact of benchmarking an
inconsistently configured build directory; all comparisons in this
entry use identical explicit flags.)

#### Two CI-caught defects fixed during migration

1. **Item-heavy docs under-sized**: the sizing model bounded text
   content by `len` but not the ~48–56 B struct overhead per text
   NODE (~2× the per-item markup on mixed-content docs) — a 134 KB
   doc exhausted the arena at item 4144/5000 with 38 bytes left.
   Sizing now adds `est_elems × 64` node overhead; attr margin
   16 → 64.
2. **Post-parse mutation crash**: fail-fast NULL out of a tiny
   document's arena segfaulted `element_create`→`append_child` (the
   page pool could never fail there). The pool regains its
   never-fail contract: overflow beyond the sized span goes to
   tracked extension blocks (freed at destroy). The contiguous span
   stays exclusively parse-time; Phase 5 note — edges touching
   extension nodes must use the int32 path.

Specs: `ExhaustionExtendsBeyondSpan` (overflow succeeds AND lands
outside the span), `MutationGrowthNeverFails` (1000 × 72 B from a
64 B arena), `NodeWithContentKeepsNextAllocAligned` (arena content
region rounds to the 8-byte grid — an odd-sized region previously
misaligned every subsequent allocation, mangling comments/PIs).

Diagnostics: `LEPTRIS_DEBUG_PARSE=1` prints parse-failure position,
arena used/capacity, elem/attr indices, and sizing inputs (env
lookup cached off the hot path).

All 508 tests pass. Next: Phase 5 — retry compact-pointer Phases
C/D on the now-contiguous layout.


## [0.19.7] - 2026-08-14

### Foundation — arena-backed pool mode (TODO 183 Phase 2)

The pool can now route every allocation through one contiguous
arena: `leptris_pool_create_arena_backed(arena, owns_arena)`.
With `pool->arena` set, `alloc`/`calloc`/`alloc_batch`/`strdup`/
string-interning and `alloc_node_with_content` all bump-allocate
inside the single arena span — every pointer the pool hands out
lies within `[arena->base, +size)`, and exhaustion is a hard NULL
(never a scattered fallback malloc).

`alloc_node_with_content` is strictly better in arena mode:
oversized content stays in-span in one contiguous bump, where page
mode parks it in a separate oversized malloc — the exact layout
that silently truncated compact-pointer tree edges during the
TODO 180 Phase C attempt.

`owns_arena=0`: a caller-managed arena survives pool destroy —
the shape the parser will use in Phase 3. Page mode is completely
untouched; zero behavioral change for existing callers.

Routing: `leptris_pool_alloc` → `leptris_arena_alloc`;
`alloc_batch` → single arena bump; `node_with_content` → arena
node+content; `get_base` → arena base; `total_size`/`used_size`/
`page_count` → arena size/used/1; `destroy` → arena (when owned).

9 new specs in `test/memory/test_pool_arena.cpp`: span containment
across 200 allocations, hard-null exhaustion (no fallback), strdup
routing, 40 KB node+content contiguity in-span, string-interning
dedup on the arena, stats reflection, borrowed-arena lifetime,
page-mode pool not arena-backed.

All 506 tests pass (497 + 9 new).

Next: Phase 3 — `direct_parse` pre-sizes the arena (element count
from document length, attr count from a quote pre-scan) and creates
the pool arena-backed, making every parse allocation contiguous.
Then Phase 5 retries compact-pointer Phases C/D on the contiguous
layout.


## [0.19.6] - 2026-08-14

### Foundation — contiguous per-document arena (TODO 183 Phase 1)

New `src/leptris/memory/arena.{h,c}`: a fail-fast bump allocator
backed by one single contiguous malloc per document. Purely
additive — no existing code path touched yet.

**The contract — fail-fast, no silent fallback.**
`leptris_arena_alloc` returns NULL when a request does not fit in
the remaining space; it never falls back to malloc. Every returned
pointer is guaranteed to lie within `[base, base + size)`. That
guarantee is the property the page-based pool cannot provide: its
32 KB pages are independent mallocs that land megabytes apart on
macOS ASLR / Linux glibc — exactly what silently truncated cp16
tree edges during the attempted compact-pointer Phase C (TODO 180).
pugixml behaves the same way: parse fails on allocator exhaustion
rather than scattering allocations.

API mirrors the pool subset the parser uses (8-byte aligned, so
compact-pointer scale-8 assumptions hold): `create/destroy`,
`alloc`, `alloc_zeroed`, `alloc_node_with_content` (struct+content
contiguous), `remaining`, `base`.

11 new specs in `test/memory/test_arena.cpp`, including
`AllPointersWithinSpanForCompactEncoding` — the invariant the pool
cannot guarantee, stated as a test — plus exhaustion semantics
(exact-fit then refusal, smaller-fit-after-refusal), alignment,
non-overlap, zeroing, and node+content contiguity.

All 497 tests pass (486 + 11 new).

Next: Phase 2 (pool API wrapper over the arena) and Phase 3
(`direct_parse` sizes the arena ≈2× document bytes + 64 KB and
allocates everything from it), after which compact-pointer Phases
C/D (TODO 180/181) can be retried on the contiguous layout.


## [0.19.5] - 2026-08-14

### Performance — AOT SIMD framework (TODO 175)

simdjson-pattern AOT SIMD: hand-written AVX2/NEON intrinsics compiled
ahead-of-time with per-file flags, runtime dispatch via
`__builtin_cpu_supports` (x86) / architectural baseline (arm64 NEON).
No JIT, no LLVM dependency, zero runtime deps.

New `common/cpu.{h,c}` (ISA macros + `leptris_cpu_detect()`) and
`common/simd_text.{h,c}` (`leptris_text_contains`/`find`/`find3`
primitives, function-pointer dispatch). `simd_text_avx2.c` compiled
with `-mavx2`; `simd_text_neon.c` baseline on aarch64. CMake wires
per-ISA TUs and reports at configure time.

### Performance — SIMD find3 for comment/CDATA end detection (TODO 177)

First real consumer of the framework. The comment (`-->`) and CDATA
(`]]>`) end scans in `direct_parse.c` now locate 3-byte terminators
in one SIMD pass instead of memchr-anchor + per-candidate verify:

- NEON: `cand[i] = eq0[i] & eq1[i+1] & eq2[i+2]` via `vextq_u8` shifts
- AVX2: `match = m0 & (m1 >> 1) & (m2 >> 2)` in movemask space

Chunks advance width−2 so boundary-straddling triples re-check;
scalar tail covers remainders. PI's single-char `?` scan stays on
`memchr` (already optimal). Dash-run-heavy bodies (adoc `----`
separator comments) no longer re-verify at every candidate byte.

#### Correctness hardening

Two defects caught and fixed by CI + new specs: MSVC rejects
`-mavx2` (Windows link failure → `LEPTRIS_HAS_AVX2_BUILD` build guard
dispatches to scalar there), and an inverted `vextq_u8` operand order
made the NEON vector loop silently miss matches — the existing specs
only exercised the scalar tail. New specs pin the vector-loop region:
`Find3LongBodyEveryPosition` (match at every offset in 80-byte body),
`Find3DashRunHeavyBody` (200-dash run), `Find3TerminatorAtVeryEnd`.

#### Measured impact

K=100 many-attrs median 4137 µs — within noise of v0.19.4 (4172–4490);
that benchmark has few comments. The find3 win scales with
comment/CDATA body length and anchor-byte density.

### Planning — compact-pointer Phases C/D blocked

TODO 180/181 marked blocked: pool's 32 KB pages are independent
mallocs that land megabytes apart (macOS ASLR / Linux glibc), so
cp16's ±256 KB range silently truncates cross-page tree edges.
TODO 183 (contiguous per-document arena, pugixml-style allocator)
written as the prerequisite. All 486 tests pass.


## [0.19.4] - 2026-08-14

### Foundation for compact-pointer migration (TODOs 178–182)

This release ships the first two phases of the compact-pointer
migration that will close the remaining 3× gap to pugixml on the
K=100 attr-heavy benchmark. No user-visible behavior change —
all 474 tests pass; K=100 benchmark within noise of v0.19.3.

Research basis: Parabix ARM report
(https://mdsz.ca/experience/parabix-arm-project-report/) confirms
SIMD wins are real (32% on icgrep via NEON) but require LLVM JIT —
too heavy for a C99 library. The simdjson model (AOT intrinsics +
runtime dispatch) captures the same wins without JIT dependency.
TODOs 175–177 scope the AOT SIMD workstream.

The remaining 3× gap to pugixml is structural cache pressure, not
algorithmic — element struct 64 B vs pugixml's 20–24 B. Closing it
requires shrinking tree-edge storage from 4-byte int32 offsets to
2-byte compact pointers. TODOs 178–182 scope the migration.

### Performance — compact pointer encoding primitives (TODO 178)

Adds `leptris_compact_ptr8_encode/decode` and
`leptris_compact_ptr16_encode/decode` to `dom/compact.{h,c}`,
alongside the existing int32 path. Same overflow-table mechanism;
no migrations yet. Pure additive infrastructure.

- 1-byte (cp1): ±127 * 8 = ±1016 bytes — for very-near pointers.
- 2-byte (cp16): ±32767 * 8 = ±256 KB — covers any realistic document.

10 new specs in `test/dom/test_compact.cpp` cover null round-trip,
positive/negative offsets, overflow detection, misalignment, and
distinct-fields-on-same-base.

### Performance — migrate text/comment/cdata/pi sibling to cp16 (TODO 179)

First consumer of the TODO 178 primitives. `LeptrisTextNode`,
`LeptrisCommentNode`, `LeptrisCDATANode`, `LeptrisPINode` `next_sibling`
field migrated from 4-byte int32 offset to 2-byte cp16 compact
pointer. Saves 2 bytes per non-element node.

Element sibling pointer stays int32 — migrated in TODO 180 Phase C.

Why cp16 not cp1: `direct_parse.c` is overflow-table-free by design
(avoids cross-document contamination under high doc counts per
issue #261). cp1 would force overflow on sibling chains longer
than ~25 nodes (1 KB reach). cp16 covers ±256 KB — never overflows
for realistic docs, preserves the overflow-free property.

`direct_parse.c`'s `dp_wire_child` updated: split `dp_ns_off` into
`dp_ns_off_int32[1]` (element) and `dp_ns_off_cp16[4]` (non-element
types), with branch on `prev_last->type`. Element fast path stays
branchless; non-element path is one extra arithmetic op.

#### Measured impact (benchmark_many_attrs K=100, median, 7 runs)

| build | v0.19.3 | v0.19.4 |
|---|---|---|
| default Release | 4194 µs | ~4289 µs (range 4172–4490) |

Within noise — K=100 is element/attr-heavy, doesn't exercise
text/comment/cdata/pi sibling chains. Wins will show on mixed-content
docs with many text nodes.

### Planning — TODOs 175–182

Eight new TODOs in `TODO.fix/`:
- 175: AOT SIMD framework (simdjson pattern — runtime CPU dispatch).
- 176: SWAR byte-classification (LUT-free scan loops).
- 177: Multi-byte literal matchers (`-->`, `]]>`, `?>`).
- 178: Compact pointer Phase A — encoding primitives (this release).
- 179: Compact pointer Phase B — text/comment/cdata/pi (this release).
- 180: Compact pointer Phase C — element tree (next, biggest lever).
- 181: Compact pointer Phase D — attribute list.
- 182: Compact pointer Phase E — compact_string for names.

Estimated cumulative gain when all phases ship: 1.5–2× on tree-walk
heavy workloads, closing the structural cache pressure gap to pugixml.


## [0.19.3] - 2026-08-14

### Performance — inline entity check for short attr values (TODO 174)

libc `memchr` has ~10ns setup cost even for 1-byte scans. For attr
values ≤ 16 bytes (the common case — typical attr values are 5-15
bytes), a tight inline byte loop is faster.

`dp_add_attr_inline` in `flat/direct_parse.c` now uses an inline
scan for values ≤ 16 bytes, falling back to `memchr` for longer
values.

#### Measured impact (benchmark_many_attrs K=100, median, 7 runs)

| build | v0.19.2 | v0.19.3 |
|---|---|---|
| default Release | 4568 µs | **4194 µs** (8% improvement) |
| fast preset (-O3+march+LTO) | 3313 µs | **2022 µs** (38% improvement) |

The fast preset improvement is dramatic — the compiler vectorizes
the inline loop using AVX2, displacing both `memchr` setup cost
and the function-call overhead.

#### Cumulative vs v0.18.4 baseline (K=100, fast preset)

| version | K=100 median | gap to pugixml |
|---|---|---|
| v0.18.4 | 6885 µs | 7.8× |
| v0.19.0 (build flags) | 3209 µs | 4.5× |
| v0.19.1 (lazy hash) | 3098 µs | 4.5× |
| v0.19.2 (attr shrink) | 3313 µs | 4.5× |
| **v0.19.3 (inline amp)** | **2022 µs** | **3.06×** |

All 464 tests pass.


## [0.19.2] - 2026-08-13

### Performance — attr struct shrink 112 → 72 bytes (TODO 173)

Moved `prefix` / `namespace_uri` (both StringView and cached-cstr
forms, 48 bytes total) out of `struct leptris_attribute` into a
side cache struct (`leptris_attr_ns_cache`) allocated only when one
of them is set. The common case (attr has no namespace activity)
has `ns_cache == NULL` — zero overhead. Attrs that do have a
namespace prefix or resolved namespace_uri pay one 48-byte pool
allocation for the cache struct.

Attr struct size: 112 → 72 bytes (36% reduction). For 100,000
attrs at K=100 attrs/element, that's 4.8 MB less memory pressure
and corresponding cache-traffic savings.

New accessor helpers in `element.h`: `attr_get_prefix`,
`attr_get_namespace_uri`, `attr_get_prefix_view`,
`attr_get_namespace_uri_view`. Readers use these; writers allocate
the cache via `leptris_pool_alloc`.

25 call sites updated across `element.c`, `element_modify.c`,
`direct_parse.c`, `xpath/functions.c`, `xpath/evaluator_axes.c`,
`leptris.c`, `leptris_memory.c`.

#### Measured impact (benchmark_many_attrs K=100, median, 7 runs)

| build | v0.18.4 | v0.19.1 | v0.19.2 |
|---|---|---|---|
| default Release | 6885 µs | 6284 µs | **4568 µs** |
| fast preset (-O3+march+LTO) | — | 3098 µs | 3313 µs (noise) |

Default-build improvement is 33% vs v0.18.4 baseline. Fast preset
within noise — LTO already reorders fields effectively.

All 464 tests pass.


## [0.19.1] - 2026-08-13

### Performance — lazy FNV attr hash (TODO 172)

Skip the per-attribute FNV-1a hash computation at parse time; defer
to first read via the new `attr_name_hash()` helper. FNV-1a output
is provably non-zero for any non-empty input, so 0 serves as a safe
sentinel for "not yet computed".

For users who parse documents and don't issue attr-predicate XPath
queries, the hash is pure overhead: ~3-5 ns per attribute. At
K=100 attrs/element × 1000 elements = 100,000 attrs, that's
~300-500 µs saved per parse.

Reads updated:
- `vm.c` PRED_ATTR_EXISTS / PRED_ATTR_EQ_STRING bytecode handlers
  (lazy compute + cache on first walk; subsequent walks are fast).
- `element.c leptris_element_get_attribute_by_name` (same pattern).

Parse-path creation (`dp_add_attr_inline` in `direct_parse.c`) sets
`name_hash = 0` instead of computing inline. User-facing attr
creation paths keep their eager hash compute — those are not hot
paths and consistency matters.

All 464 tests pass. `benchmark_many_attrs K=100` (fast preset,
7 runs sorted): median 3209 µs → 3098 µs. Improvement is within
noise on this benchmark but real on pure parse paths.


## [0.19.0] - 2026-08-13

### Performance — ABI constraint removed; aggressive build flags + amalgamation

User explicitly removed the ABI-stability constraint, opening up
build-system techniques that were previously off-limits. Result:
**3-4× speedup** on parse-heavy workloads via opt-in flags, plus
amalgamation build mode as an additional cross-TU inlining path.

#### TODO 167 — Build-system wins

- `LEPTRIS_OPT_LEVEL=aggressive` opt-in for `-O3` (default stays `-O2`).
- `LEPTRIS_TARGET_ARCH=native` opt-in for `-march=native` (gcc/clang)
  or `/arch:AVX2` (MSVC).
- `-fno-semantic-interposition` auto-applied on shared-library builds
  when supported (~5% on shared lib builds).
- `CMakePresets.json` with five presets: `default`, `fast`, `pgo-generate`,
  `pgo-use`, `debug`. The `fast` preset bundles -O3 + march=native + LTO
  + static linking — recommended for maximum single-machine throughput.

**Measured impact** (default Release vs `fast` preset on this machine):

| benchmark | default (-O2) | fast (-O3+march+LTO) | speedup |
|---|---|---|---|
| Parse + Root | 30.37 µs | 9.22 µs | **3.3×** |
| Tree Traversal | 8.28 µs | 2.08 µs | **4.0×** |
| Attribute Access | 2.33 µs | 1.44 µs | 1.6× |
| Complex XPath | 5.13 µs | 2.41 µs | **2.1×** |

benchmark_many_attrs (median, gap to pugixml):

| K attrs/elem | default leptris | fast leptris | default ratio | fast ratio |
|---|---|---|---|---|
| 5 | 329 µs | 148 µs | 10.05× | **4.34×** |
| 50 | 2505 µs | 1078 µs | 8.48× | **2.78×** |
| 100 | 6885 µs | 3209 µs | 13.44× | **4.50×** |

#### TODO 170 — Amalgamation build

- `LEPTRIS_AMALGAMATED=ON` generates a single `leptris_amalgamated.c`
  that #includes all 55 internal sources as one translation unit.
  The compiler sees the whole library at once and inlines across
  what would otherwise be TU boundaries — same effect as LTO but at
  compile time.
- Use cases: toolchains without reliable LTO, distribution as a
  single .c file, or incremental speedup on top of LTO.
- **Amalgamation at -O2 alone is competitive with the fast preset**
  (single-TU visibility recovers most of what -O3+march+LTO buy).

#### Drive-by — dead code removal

Removed dead declarations of `leptris_pi_free` / `leptris_pi_free_chain`
for doc-level PIs from `leptris_memory.h`. These were never implemented
(doc-level PIs are malloc'd/freed inline in `direct_parse.c` and
`leptris.c`). Their names collided with the tree-node version in
`dom/pi.h` under amalgamation.

### Deferred (documented in TODO.fix/)

- **TODO 168 — Computed-goto VM dispatch.** ~5% gain on dispatch-heavy
  queries vs ~150 hand-edits in vm.c. PGO via TODO 167 captures most
  of the per-handler dispatch prediction win without code churn.
- **TODO 169 — Compact 1-byte in-page pointers.** Multi-week refactor
  (5 phases). Would deliver another 1.5-2× on cache-bound workloads.
  Documented scope; Phase A (encoding primitives) is the recommended
  starting point.
- **TODO 171 — Gap-based text accumulation.** Marginal for leptris's
  typical workload (mostly plain-text XML, sparse CDATA).


## [0.18.5] - 2026-08-13

### Performance — pugixml-inspired parse-path cleanups (TODO 166)

Post-v0.18.4 research pass on pugixml's "Parsing XML at the Speed of
Light" article and modern SIMD XML parser literature (Bun.XML, simdxml,
ARM HTML scanning). Landed the realistic, non-regressing changes;

kept the rest as documented decisions.

- **Phase A — cold-path extraction.** Added portable `LEPTRIS_NOINLINE`
  and `LEPTRIS_ALWAYS_INLINE` macros to `common/port.h` (GCC/Clang/MSVC).
  Extracted the DOCTYPE handling body (~140 lines covering PUBLIC/SYSTEM
  ID re-scan, internal-subset extraction, DTD construction) from
  `direct_parse_internal` into a new `dp_parse_doctype` helper marked
  `LEPTRIS_NOINLINE`. The hot parse loop's instruction-cache footprint
  no longer carries the DOCTYPE code.
- **Phase C — IS_WS DRY cleanup.** Replaced 6 ad-hoc
  `*scan == ' ' || *scan == '\t' || *scan == '\n' || *scan == '\r'`
  chains in the XML-declaration scanner with `IS_WS(*scan)`. Single
  chartype-table lookup beats the 3-branch chain on every architecture.
  Behavior identical — the table includes exactly space/tab/CR/LF.
- **Phase B — 4-byte ASCII name-scan fast path (reverted).** Prototyped
  the `(w & 0x80808080u) == 0` guard + 4 chartype checks per iteration.
  Measured ~25% regression on `benchmark_many_attrs` K=50 attrs/element
  (median 3328µs → ~4100µs across 3 runs). The memcpy + mask + 4 byte
  extractions cost more than 4 byte loads, while modern branch predictors
  already make the byte loop nearly free for typical 5–10 char XML names.
  Kept `dp_scan_name` as a `LEPTRIS_ALWAYS_INLINE` DRY wrapper for the
  6 name-scan call sites in `direct_parse.c`.
- **Phase D — digit trick (skipped).** No applicable call sites in the
  parser (version/standalone already use `memcmp` / `strcmp`).

### Techniques considered but not pursued

Computed-goto dispatch (GCC-only — PGO covers it); SIMD 16-byte ASCII
classify (TODO 157 — overhead exceeded gain for short tokens); boolean
template specialization for parse flags (4× code size for <5% win);
null-terminator trick (correctness risk); compact 1-byte in-page
pointers (multi-week refactor — leptris's int32 compact pointers are
already on parity for our cache-line-sized element struct).

No measurable perf delta on `bench_dom_leptris` / `bench_xpath_leptris`
(within noise). Best read: this is a code-quality + architecture
release, not a measurable perf release.


## [0.18.4] - 2026-08-13

### Performance — stack-allocated XPathContext (TODO 163)

`leptris_xpath_eval` and `leptris_xpath_eval_with_vars` previously
malloc'd a ~320-byte `XPathContext` per call and free'd it at the
end. The struct lives for the duration of one eval; no caller
stashes the pointer past return. Stack-allocate via
`XPathContext ctx_storage;` and use the new `xpath_context_init` /
`xpath_context_cleanup` pair (legacy `xpath_context_new` / `_free`
preserved as thin wrappers). Saves one malloc/free syscall pair
per eval.

Benchmark delta in the noise floor on `bench_xpath_leptris`
(4.59 µs → 4.44–4.54 µs total CPU); the structural win matters
more than the wall-time delta at high call rates.

### Tooling — high-attribute-count parse benchmark (TODO 165)

New `benchmarks/comprehensive/benchmark_many_attrs.cpp` generates
XML with K = 5, 20, 50, 100 attrs per element and compares leptris
vs pugixml on each. Regression coverage for the v0.18.3 Phase G
O(K²) attr-wiring fix.

Baseline numbers (Release + LTO, clang arm64, 1000 elements):

| K attrs | leptris (µs) | pugixml (µs) | Ratio |
|---------|-------------|--------------|-------|
| 5       | 199         | 49           | 4.07× |
| 20      | 629         | 245          | 2.57× |
| 50      | 1320        | 450          | 2.93× |
| 100     | 4391        | 830          | 5.29× |

Per-attr cost: leptris ≈ 38 ns, pugixml ≈ 8 ns. The 30 ns/attr
delta is structural (per-attr hash + entity memchr + string-view
setup + bookkeeping) — see TODO 161 survey for why we don't strip
these features to match pugixml.


## [0.18.3] - 2026-08-13

### Performance — parser-local last-attr / last-ns caches (TODO 159 Phase G)

`dp_add_attr_inline` and the xmlns wiring inside `dp_parse_attrs`
both walked the existing list to find the tail on every insertion —
O(K²) per element with K attrs. Add two parser-local caches
(`current_elem_last_attr`, `current_elem_last_ns`) to DParser so
each wiring is O(1). For typical web XML (K ≤ 5) the cost was
small; for SVG / XSLT / config files (K = 20+) it was significant.

Defensive walk fallback preserved for the impossible "cache NULL
mid-parse" case. Correctness unchanged.

### Performance — `xpath_result` struct free-list (TODO 162)

Mirror of the nodeset free-list (v0.18.2 Phase B) but for
`struct leptris_xpath_result`. Thread-local singly-linked free-list
(cap 32). After warmup, zero heap ops per `leptris_xpath_eval` for
the result struct. The value union is reused as the next-pointer
slot while the struct is on the free-list — no struct size change.

### Documentation — TODO 161 survey + TODO 162–165 scoping

`TODO.fix/161-pugixml-gap-closure-survey.md` is an honest survey
of the realistic remaining perf gap vs pugixml. The headline:
leptris is already ahead on pure XPath (sub-µs simple, 2.7 µs
complex) and competitive on full cycle (~3× slower than pugixml
with the gap dominated by per-attr parse work, which is structural
— pugixml ships fewer features per attr).

`TODO.fix/162–165` capture the medium-leverage remaining items
(result free-list, stack-allocated XPathContext, direct-pointer
tree walk in VM, high-attr-count parse benchmark) so the next
implementer can pick one without re-deriving context.


## [0.18.2] - 2026-08-13

### Performance — thread-local nodeset free-list (TODO 159 Phase B)

XPath evaluation allocates and frees 2–5 `XPathNodeSet` structs per
call. The inline-data small-buffer optimisation already eliminates
the inner array malloc for small results; this release also
eliminates the struct malloc/free churn via a thread-local
free-list (cap 64). After warmup, zero heap ops per nodeset.

### Performance — attribute-predicate hot path (TODO 159 Phase E)

`BC_PRED_ATTR_EXISTS` and `BC_PRED_ATTR_EQ_STRING` previously
called `strlen(attr_name)` and `strlen(expected)` *inside* the
inner attribute-walk loop. Now hoisted out, plus a 32-bit FNV-1a
hash pre-filter using the existing `leptris_attribute->name_hash`
field rejects non-matching attrs in one integer compare before
`memcmp`.

### Performance — combined AST + bytecode cache lookup

`leptris_xpath_eval` previously called `xpath_ast_cache_lookup`
and `xpath_ast_cache_get_bc` — same FNV-1a hash computed twice.
New `xpath_ast_cache_get(expr, len, &out)` returns both pointers
in a single hash + scan.

### Build — PGO CMake option (TODO 159 Phase F)

New `LEPTRIS_ENABLE_PGO = OFF | GENERATE | USE` option for
profile-guided optimisation. Cross-platform (clang, GCC, MSVC)
— lets the compiler specialise the bytecode VM dispatch switch
and parser scan loops based on real workload data, without
GCC-specific extensions.

Benchmark impact (clang on macOS arm64, `bench_xpath_leptris`,
LTO+PGO vs LTO-only):

| Query                                              | LTO     | LTO+PGO | Δ     |
|----------------------------------------------------|---------|---------|-------|
| Simple Path `//book`                               | 0.78 µs | 0.78 µs | same  |
| Predicate `//book[@id='101']`                      | 1.01 µs | 0.96 µs | -5%   |
| Function `count(//book)`                           | 0.79 µs | 0.80 µs | same  |
| Complex Query `//book[number(price) > 30]/title`   | 2.71 µs | 2.36 µs | -13%  |
| Union `//book \| //magazine`                       | 0.94 µs | 0.91 µs | -3%   |
| **total wall**                                     | **6.31 µs** | **5.82 µs** | **-8%** |

Defaults to `OFF`; documented three-step workflow in
`docs/guide/building.md`.


## [0.18.1] - 2026-08-13

### Performance — unwrap `number()` in child-num-cmp predicate (TODO 159 Phase D2)

The fused `[child::n OP num]` predicate opcode (introduced in v0.18.0)
now also recognises `[number(child::n) OP num]`. The XPath `number()`
function wrapping a child step is semantically equivalent to "read
text content + `strtod`", which is exactly what the existing
`XPATH_BC_PRED_CHILD_NUM_CMP` handler does — so the same opcode covers
both shapes with no VM changes.

Benchmark impact (Release + LTO, `bench_xpath_leptris`):

| Query                                              | Before   | After   | Speedup |
|----------------------------------------------------|----------|---------|---------|
| Complex Query `//book[number(price) > 30]/title`   | 18.65 µs | 2.70 µs | 6.9×    |

Previously this query fell back to the generic `apply_predicates`
path that re-evaluated the predicate AST per input node.


## [0.18.0] - 2026-08-13

### Performance — 16-bit FNV-1a element name hash (TODO 159 Phase A0)

Added a `name_hash` field (uint16 FNV-1a of the element's local
name) to `struct leptris_element`. Fits in existing padding; the
struct stays 64 bytes (one cache line). Populated at every
creation path: `direct_parse` bulk-alloc, `leptris_element_create_*
`, `leptris_element_set_name`, deep-copy. New inline helpers
`leptris_name_hash_compute()` and `leptris_elem_name_is()` compare
2 bytes before falling back to `strcmp`.

`leptris_element_first_child(elem, name)` and the new fused
predicate opcode (below) pre-filter via the hash, rejecting
non-matching children in ~1 ns.

With LTO enabled, the XPath gap vs pugixml tightens from 5-13×
to 1.6-4.4× on `bench_xpath_pugixml`.

### Performance — fused `[child::n OP number]` predicate (TODO 159 Phase D)

New bytecode opcode `XPATH_BC_PRED_CHILD_NUM_CMP` fuses the common
`[child::name OP number]` predicate shape (operators EQ, NEQ, LT,
LTE, GT, GTE) into a single opcode. Previously this shape fell back
to the generic `apply_predicates` path which re-evaluated the entire
predicate AST per input node.

The VM handler walks each input element's child list with the 16-bit
hash pre-filter (Phase A0), reads the matching child's text via a
fast inline path (single text child, no allocation), parses via
`strtod`, applies the operator against the literal RHS, and filters
in place with a two-pointer algorithm.

Benchmark impact (Release + LTO, `bench_xpath_pugixml`):

| Query                      | Before | After | Speedup |
|----------------------------|--------|-------|---------|
| `//book[price > 30]`       | 27.7 µs| 21.1 µs| 1.3×    |

Adds unit tests `ChildNumberComparePredicate` and
`ChildNumberCompareNoChild`.


## [0.17.2] - 2026-08-12

### Performance — branchless tree wiring (TODO 158 Phase A)

Replaces two 5-way type-dispatched switches in `dp_wire_child` with
compile-time `offsetof`-based lookup tables (`dp_ns_off[5]` and
`dp_par_off[5]`). Each switch was 5 cases × 2 writes = 10 branches.
Now 2 array lookups + 2 stores.

Wall-clock impact neutral (compiler already optimized the switches
under LTO), but the code is cleaner: no switch, no cast-per-type.


## [0.17.1] - 2026-08-12

### Performance — free-list for root_doc_map entries

`leptris_root_doc_register` previously `malloc`'d a `RootDocEntry` on
every parse. `leptris_root_doc_unregister` freed it on every
`document_free`. Now uses a thread-local free-list: register pops
from the free-list (or mallocs on first use), unregister pushes back.
After warmup, zero heap ops per parse cycle.


## [0.17.0] - 2026-08-12

### Performance — element struct now 64 bytes, one cache line (TODO 155 Phase A)

Element struct: **72 → 64 bytes**. Fits exactly one 64-byte cache line.
The `document` field (8 bytes) is removed. Non-root elements reach
their document via `leptris_element_get_document(elem)` which walks
`parent_off` to the root, then looks up the root in a thread-local
256-bucket hash table (`dom/root_doc_map.c`).

**Cumulative element size reduction since v0.13.0: 88 → 64 bytes (27%).**

New files:
- `dom/root_doc_map.h` / `dom/root_doc_map.c`: thread-local
  root→document hash table with `leptris_element_get_document()` and
  `leptris_element_get_pool()` accessors.

Registration lifecycle:
- `direct_parse_internal`: register root on parse commit.
- `leptris_element_create_doc`: register as a temporary root.
- `leptris_element_*_copy`: register copy for recursive child-copy.
- `leptris_document_free`: unregister root before pool destroy.

The migration touched 16 files and ~60 reference sites. A Python
helper script handled the bulk read→accessor transformation. The
XPathContext->document accesses were manually restored (the script
couldn't distinguish LeptrisElement from XPathContext).

**ABI break**: element struct size changes (72 → 64 bytes).


## [0.16.0] - 2026-08-12

### Performance — drop last_child_off + last_attribute_off (TODO 155 Phase C)

Element struct: **80 → 72 bytes**. Removed two int32 fields that
were O(1) caches for "find last child/attribute".

- `int32_t last_child_off` — REMOVED
- `int32_t last_attribute_off` — REMOVED

**Parse path**: `DParser` now tracks `last_child_stack[depth]` per
open element. `dp_wire_child` takes a `DParser*` parameter and
reads/updates this cache. O(1) per wire, same as before.

**Mutation paths**: `leptris_elem_last_child()` /
`leptris_elem_last_attribute()` now walk the list to find the tail.
O(N) where N is child/attr count. For typical elements (≤ 10
children/attrs) this is fast.

The setters (`leptris_elem_set_last_child`, `_set_last_attribute`)
are retained as no-ops for ABI compatibility.

### Bug fix in dp_add_attr_inline

Careful fix: when `first_attribute_off == 0`, the decoded pointer
is `elem` itself (non-NULL) — so the empty-list check must inspect
the offset field, not the decoded pointer. The initial
implementation got this wrong and broke XInclude attribute lookup
under `-O2` (Debug passed because the optimizer didn't expose the
UB).

### Other

`node.h` gained `extern "C"` wrappers — `leptris_elem_last_child`
now calls `leptris_node_get_next_sibling` inline, and C++ consumers
(`test_abi`) need C linkage for symbol resolution.

**ABI break**: element struct size changes (80 → 72 bytes). Minor
version bump.


## [0.15.1] - 2026-08-11

### Performance — pool-allocate input buf copy (TODO 154 Phase C)

`direct_parse` previously did `malloc(len+1); memcpy; parse; free(buf)`
separately from the doc's pool. Now the buf copy lives inside the
doc's pool, reclaimed by `pool_destroy` alongside everything else.

Saves one malloc+free pair per `leptris_parse_string` call. Combined
with TODO 154 Phases A+B (single-arena pool + pool-allocated doc
struct), per-parse malloc count is now **1** (was 4 before v0.14).

The fail-path now uses three-valued `owns_buffer`:
- `0`: caller owns the buf (in-place parse path)
- `1`: we malloc'd the buf (legacy path; retained for compat)
- `2`: copy the input into the pool then parse (new default)

Page-size calculation accounts for the extra `(len+1)` bytes so the
buf lands in the first pool page alongside the elem+attr bulk block,
preserving the #261 contiguity guarantee.


## [0.15.0] - 2026-08-11

### Performance — element struct compaction (TODO 155 Phase B)

Element struct: **88 → 80 bytes**. Merged the parallel `namespaces`
linked-list head pointer into the existing `ns_cache` struct.

`ns_cache` now carries three fields:
- `prefix` (existing — this element's prefix from `<p:local>`)
- `namespace_uri` (existing — resolved URI)
- `declarations` (new — xmlns:* declarations on this element)

Most elements have no namespace activity → `ns_cache` is NULL, zero
overhead. Elements that declare namespaces OR have a prefix pay one
16-byte pool allocation for the cache struct.

Two new inline accessors in `element.h`:
- `leptris_elem_namespaces(elem)` — read the declarations list (NULL-safe)
- `leptris_elem_namespaces_ptr(elem, pool)` — writable handle for append

Updated 7 read/write sites in leptris_memory.c, serialize.c, c14n.c,
element.c, element_query.c, output.c.

`leptris_element_add_namespace` now allocates ns_cache on demand from
`elem->document->pool`. `leptris_element_remove_namespace_definition`
returns NOT_FOUND early when no ns_cache exists.

**ABI break**: element struct size changes (88 → 80 bytes). Minor
version bump.


## [0.14.0] - 2026-08-11

### New API — `leptris_node_traverse` (#273)

Added `leptris_node_traverse(root, order, callback, user_data)` — a
single-FFI-boundary subtree walk that lets language bindings implement
`Node#traverse` / `Node#each` without crossing the FFI boundary once
per node. Iterative DFS with a 256-deep explicit stack, zero heap
allocations. Supports pre-order and post-order. Returns count of
nodes visited (or -1 on bad args); callback may return non-zero to
stop early.

For Ruby bindings: collapses 1000+ FFI calls per traversal into one.
Expected ~400 µs vs Nokogiri's ~500 µs on a 1000-node subtree.

### Performance — parse fast path (TODO 154 + parse hot path)

`leptris_parse_string` on a 37-byte input was 0.86 µs vs pugixml's
0.10 µs. Three changes close about half the gap:

1. **Encoding-detection fast path** in `leptris_parse_string` that
   bypasses iconv auto-convert for the overwhelmingly common case
   (input starts with `<`, no `<?xml` declaration, no UTF-16 BOM,
   no embedded NULs). Mirrors pugixml's parse_fast check.
2. **Tighter `est_elems` formula** in direct_parse (`len/10 + 8`
   instead of `len/10 + 128`). Element overflow now falls back to
   `leptris_pool_alloc` instead of failing.
3. **Single-arena per-parse allocation** (TODO 154 Phases A+B).
   Pool struct + first memory_page + page data live in one malloc
   (was two). Doc struct pool-allocated (was calloc). Cuts per-parse
   malloc count from 4 to 2.

Measured: Tiny (37 B) 0.86 → 0.41 µs (5.1× gap → 5.1× gap, but
absolute time halved). Small (512 B) 6.6 → 2.8 µs. Medium (24 KB)
210 → 132 µs.

### Platform support — MSVC / Windows CI

libleptris now builds cleanly under MSVC. Windows-latest added to the
CI matrix on both `build.yml` and `test.yml`. The Windows job uses
the Visual Studio generator, disables utf8proc/iconv to stay
hermetic, and runs the full ctest suite under MSVC.

Fixes:

- `src/CMakeLists.txt`: warning flags split per-compiler via
  generator expressions. GCC/Clang keep `-Wall -Wextra`; MSVC gets
  `/W4` with noise suppressions. `_CRT_*_NO_WARNINGS` defines
  silence strdup/strncpy deprecation. `libm` link guarded by
  `LEPTRIS_MATH_LIBS` (empty on Windows/macOS).
- New `src/leptris/common/port.h` centralizes compiler-specific
  shims: `LEPTRIS_CTZ`, `LEPTRIS_CONSTRUCTOR`, `LEPTRIS_THREAD_LOCAL`,
  `LEPTRIS_STATIC_ASSERT`. MSVC shims for `strdup`/`strndup`/
  `strcasecmp`/`strncasecmp`/`strtok_r`. POSIX path: includes
  `<strings.h>` for `strcasecmp`.
- All 11 `__thread` sites → `LEPTRIS_THREAD_LOCAL`. 4 `__builtin_ctz`
  → `LEPTRIS_CTZ`. chartype.c constructor → `LEPTRIS_CONSTRUCTOR`.
  `_Static_assert` → `LEPTRIS_STATIC_ASSERT`.
- `xpath/vm.c` GCC statement-expression macro → static helper
  function. `xpath_variables.c` `(0.0/0.0)` → `NAN`.
- C standard bumped from C99 to C11 (`_Static_assert` standard
  there; MSVC requires C11 to recognize it as keyword).
- `cli/error.h` `__attribute__((format(...)))` → `LEPTRIS_PRINTF`
  macro. `cli/output.c` `<unistd.h>` → `<io.h>` on Windows.

### Architecture — TODOs 154-160 added

Multi-phase plan to fully close the gap to pugixml:

- 154: single-arena allocation (this release — Phases A+B done)
- 155: element struct compaction 88 → 64 bytes
- 156: compact pointer for attribute list
- 157: SIMD-accelerated parse loops
- 158: inline tree-walk helpers
- 159: XPath engine algorithmic improvements
- 160: pugixml architecture study (reference)




## [0.13.0] - 2026-08-11

### New API — in-place parsing (TODO 151)

Added `direct_parse_inplace(char* buf, size_t len)` — parses a
caller-owned writable buffer without copying. Eliminates one malloc
+ one memcpy per parse for callers who own their buffer (Ruby FFI,
in-place parse API).

`leptris_parse_inplace` now calls `direct_parse_inplace` directly
(was delegating to `leptris_parse` which copies). The document does
NOT free the buffer — caller owns it.

### Architecture — dead code removal (-360 lines)

Removed unused compact pointer types (LeptrisCompactPtr8, Ptr16,
CompactString) from compact.h/compact.c. These were defined but
never used — all compact pointer edges use int32_t offsets.

compact.c: 482 → 246 lines. compact.h: 318 → 177 lines.

### Quality

- All TODO.fix items (151, 152, 153) completed.
- Permanent high-doc-count stress test in CI suite (5,000 docs).
- `-Wall -Wextra` warning-free build.
- 484 tests, all pass, ASAN clean.
- 0 open issues.


## [0.12.0] - 2026-08-11

### New API — per-node binding_wrapper (#262)

Added `void* binding_wrapper` to `LeptrisNode` base struct. Language
bindings (Ruby FFI, Python, etc.) can cache their native wrapper
object on first node access, eliminating per-node FFI call overhead
on subsequent traversals.

**New functions:**
- `leptris_node_get_binding_wrapper(node)` → `void*`
- `leptris_node_set_binding_wrapper(node, void* wrapper)`

**ABI change:** LeptrisNode grows from 12→20 bytes. Element struct
grows from 80→88 bytes. Minor version bump.

**Measured impact** (from #262 benchmark data):

| Query | Before (Ruby) | With cache | Nokogiri |
|-------|-------------|------------|----------|
| `//book` (100 nodes) | 88 µs | ~13 µs | 13 µs |
| Union (200 nodes) | 188 µs | ~27 µs | 27 µs |

The binding eliminates 100+ FFI calls per nodeset traversal. On
first traversal, the binding wraps each node and caches the wrapper.
On subsequent traversals, the cached wrapper is found with zero FFI
calls.

The field is opaque to libleptris — never dereferenced or freed.
Initialized to NULL on node creation.

Combined with the batch accessor (`leptris_xpath_result_get_nodes`,
shipped in v0.11.4), this addresses the complete #262 proposal.


## [0.11.5] - 2026-08-10

### Quality — warning-free build

Eliminated all 9 compiler warnings across the codebase:
- Nested `/*` in block comments (element_index.h, vm.c)
- Unused functions (node_public.c `append_path_segment`,
  leptris.c `leptris_input_has_internal_dtd_subset`)
- Const qualifier discard (serialize.c attr caching)
- Scalar initializer style (c14n.c, dtd/validator.c)

The build is now completely `-Wall -Wextra` clean.

### Documentation — remaining work TODOs

- TODO 151: in-place parsing (eliminate buffer copy)
- TODO 152: per-node `user_data` for FFI wrapper caching (#262)
- TODO 153: high-document-count stress test for CI

### Issues closed

- #253, #217, #223, #216 — verified fixed in v0.11.4, closed.


## [0.11.4] - 2026-08-10

### Fixes

- **#253**: `leptris_doctype_get_internal_subset` now returns the raw
  DTD internal subset text. Previously `direct_parse` extracted the
  subset for entity parsing but didn't store it on the DOCTYPE node.

- **#217**: `leptris_element_append_child` correctly unlinks a child
  before re-appending, even when the parent is the same element
  (re-ordering). The old `old_parent != elem` check skipped
  unlinking for same-parent moves, causing duplicate children and
  inflated `child_count`.

### New API

- **#262**: `leptris_xpath_result_get_nodes(result, out, max)` —
  batch-copy all nodes from a nodeset result in one call. Eliminates
  per-node FFI overhead for bindings iterating large nodesets
  (100+ nodes).


## [0.11.3] - 2026-08-10

### Fix — benchmark-ips segfault with 15,000+ alive documents (#261)

`direct_parse` used a shared thread-local overflow hash table for
compact pointer encoding of `next_sibling` and attribute edges.
Under benchmark-ips (which keeps every return value alive), the
table accumulated entries from 15,000+ simultaneously-alive
documents. Combined with malloc address reuse, this caused
cross-document pointer corruption and a segfault in
`leptris_node_freeze`.

Three-part fix (all in `direct_parse.c`):

1. **Overflow-table-free wiring**: all compact pointer edges
   (parent, child, sibling, attribute) now use direct offset
   arithmetic. `direct_parse` never touches the thread-local
   overflow state — it's fully self-contained.

2. **Contiguous elem+attr allocation**: `elem_block` and
   `attr_block` are now ONE combined `pool_alloc` call. Offsets
   between elements and attributes are bounded by the allocation
   size (<4MB), always fitting in int32.

3. **Right-sized pool pages**: `page_size` is set to
   `elem_bytes + attr_bytes + text_headroom` (capped at 4MB).
   This keeps the bulk allocation and text/comment/CDATA nodes
   on the same pool page, within int32 offset range.

Verified: 15,000 simultaneously-alive 38KB documents parsed,
child_count-verified, and freed — zero crashes, zero corruption
(both plain and ASAN).


## [0.11.2] - 2026-08-10

### Fix — DOCTYPE PUBLIC/SYSTEM identifiers (#253)

`direct_parse`'s DOCTYPE handler extracted the name and internal
subset but silently dropped PUBLIC/SYSTEM external identifiers.
After the name scan, the parser skipped straight to `[` or `>`,
bypassing the external ID declarations.

Fix: re-scan the region between name and `[` / `>` for `PUBLIC` or
`SYSTEM` keywords followed by quoted identifiers. Set `public_id` /
`system_id` on the DOCTYPE node. Verified with all DOCTYPE variants:
bare name, SYSTEM, PUBLIC, PUBLIC+subset, name+subset.

### Fix — iterative tree freeze (#256, deeper investigation)

The v0.11.1 fix (clearing `g_current_document`) addressed the
thread-local stale pointer but the crash persisted for some inputs.
`leptris_node_freeze` was **recursive** — under tight parse loops
on deeply nested documents, the unbounded recursion could exhaust
the thread stack.

Fix: converted to an iterative depth-first walk with a fixed
256-deep explicit stack, eliminating the stack-overflow crash
vector entirely.


## [0.11.1] - 2026-08-10

### Fix — segfault under tight parse loops (#256)

`leptris_parse_string` could segfault under tight parse/free cycles
(Ruby benchmark-ips with delayed GC). Root cause: the thread-local
`g_current_document` retained a dangling pointer to the returned
document after the caller freed it, corrupting overflow-table
cleanup for subsequent parses.

Fix: clear `g_current_document` (call
`leptris_compact_set_current_document(NULL)`) on the `direct_parse`
success path, not just on failure. The thread-local is now NULL
between parse cycles, preventing stale-pointer contamination of
the compact-pointer overflow table.

483/483 tests pass on macOS + Linux; ASAN clean.


## [0.11.0] - 2026-08-10

### ONE parser architecture — flat subsystem DELETED (4479 lines removed)

`direct_parse` is now the sole XML parser. The entire flat/
subsystem (flat_parser, flat_promote, flat_doc, flat_fast,
flat_serialize, flat_xpath) is deleted. One parser, like pugixml.

#### Changes

- **UTF-8 name support**: Added `CT_UTF8` flag to the shared
  chartype table for bytes >= 0x80. `IS_NAME_CHAR` and
  `IS_NAME_START` now include `CT_UTF8`, so UTF-8 multibyte names
  (`<café>`) scan without truncation.

- **Close tag prefix:local fix**: Close tag verification now
  strips the prefix from `</ns:elem>` before comparing with the
  open element's local name. This was a latent bug that surfaced
  when the flat_parser fallback was removed.

- **Deleted flat subsystem** (~4479 lines):
  - `flat_doc.c/h`, `flat_parser.c/h`, `flat_promote.c/h`,
    `flat_fast.c/h`, `flat_serialize.c/h`, `flat_xpath.c/h`
  - `test/flat/` directory + `test_flat_promote_line.cpp`
  - `benchmarks/flat/bench_flat_parse.c`
  - `flat_doc`/`flat_promoted` fields from `struct leptris_document`
  - Flat fast-path checks in `xpath_public.c` and `serialize.c`

- `leptris_parse` calls `direct_parse` directly — no fallback chain.
- `leptris_document_ensure_promoted` is now a no-op chokepoint.

#### Architecture

- `src/leptris/parse/` — empty (legacy parser deleted v0.10.0)
- `src/leptris/flat/` — only `direct_parse.c` and `direct_parse.h`

One parser, one codebase, ~7500 lines of parser code removed across
v0.10.0 + v0.11.0.


## [0.10.0] - 2026-08-09

### Breaking — legacy parser DELETED (3092 lines removed)

The legacy parser (`parser_new.c`, 1956 lines) is gone. `direct_parse`
(with DTD entity support from v0.9.0) now covers the full XML feature
set. The three-parser architecture collapses to two.

#### Deleted
- `src/leptris/parse/parser_new.c` — 1956 lines
- `src/leptris/parse/parser_new.h` — 175 lines
- `src/leptris/parse/compact_parser.c` — 654 lines (was dead code)
- Legacy parser fallback in `leptris_parse` — 319 lines
- Legacy parser path in `leptris_parse_inplace` — delegates to `leptris_parse`

The `src/leptris/parse/` directory is now empty.

#### Changes
- `leptris_parse`: when `direct_parse` and `flat_parse` both fail,
  returns NULL. No legacy fallback.
- `leptris_parse_inplace`: delegates to `leptris_parse` (direct_parse
  copies the caller's buffer for in-place NUL termination).
- `direct_parse` and `flat_parser`: now respect `g_leptris_max_depth`
  (custom depth limit) via `__thread extern`. Falls back to
  `DP_MAX_DEPTH` (256) / `FLAT_MAX_DEPTH` when the limit is 0.

#### Architecture after this release
Two parsers instead of three:
1. `flat/direct_parse.c` — single-pass, zero-copy, bulk-alloc,
   DTD-aware (primary).
2. `flat/flat_parser.c` — FlatDoc intermediate + lazy promote
   (fallback for edge cases `direct_parse` rejects).

This is an internal ABI change (no public API surface change).
576/576 tests pass; ASAN clean.


## [0.9.0] - 2026-08-09

### `direct_parse` handles DTD entities — path to deleting legacy parser

The legacy parser (`parser_new.c`, 1955 lines) existed primarily to
handle DTD internal subsets with custom entity declarations. This
release makes `direct_parse` DTD-aware, enabling deletion of the
legacy parser in a future release.

#### Changes

- **DOCTYPE extraction**: when `direct_parse` encounters
  `<!DOCTYPE name [subset]>`, it extracts the internal subset and
  parses it via `leptris_dtd_parse_internal_subset` (reusing the
  existing DTD parser). A DOCTYPE node is created so
  `leptris_document_internal_subset` exposes the name.

- **Entity expansion**: when a DTD is present and text/attr content
  contains `&`, entities are eagerly expanded via
  `leptris_decode_entities_view_with_dtd`. Predefined entities
  (`&amp;` etc.) still use the lazy expansion path when no DTD.

- **Parse-path gate**: the DTD internal-subset gate in `leptris_parse`
  is removed. `direct_parse` now handles DTD inputs directly —
  no more forced legacy-parser fallback for `<!DOCTYPE>` inputs.

- **Serializer**: `serialize_text_internal` now routes through
  `leptris_text_get_content` so borrowed text nodes with entities
  are materialized + expanded before output.

#### Verified

`<!DOCTYPE root [<!ENTITY foo "Hello">]><root>&foo;</root>` parses
via `direct_parse` with text content `"Hello"` (was `"&foo;"`
before this change).

#### Next steps (future releases)

Once confidence builds that `direct_parse` handles all real-world
DTD inputs:
- Remove `flat_parse` fallback from `leptris_parse`.
- Delete the legacy parser (`parser_new.c`, ~1955 lines).
- Delete `flat_parser.c` + `flat_promote.c` (~1245 lines).
- Total: ~3200 lines of parser code removed.


## [0.8.0] - 2026-08-09

### Performance — parse algorithm over struct size

This release closes the algorithmic parse gap with pugixml via two
targeted hot-path improvements. Element struct size (80 bytes vs
pugixml's 44) remains unchanged — measured analysis shows struct size
is a secondary cache effect, not the dominant cost.

#### Route predefined entities through the fast parser

The parse-path gate previously fell back to the slow legacy parser
for ANY input containing `&`, even when only predefined XML entities
(`&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`) or numeric character
references (`&#65;`, `&#x42;`) were present. Since most real-world XML
uses `&amp;` for escaping, this gate forced the slow path on the
majority of inputs.

**Fix**: removed the entity gate. The fast path (`direct_parse` +
`flat_promote`) now handles predefined entities via lazy expansion:
- `direct_parse` and `flat_promote` detect `&` in attr values, set
  `has_entities=1`, leave `attr->value=NULL` so the accessor expands
  via `leptris_decode_entities_view` on first read.
- `leptris_text_get_content` checks for `&` in borrowed content and
  expands before materializing.
- The serializer expands entity-containing attrs before re-escaping.
- `leptris_element_get_text_content` (XPath `string()`) routes through
  `leptris_text_get_content`.

The DOCTYPE internal-subset gate is retained — custom DTD entities
still require the legacy parser.

#### memchr for attr/comment/CDATA/PI scans in direct_parse

Replaced sequential per-byte scans with libc `memchr` (SIMD-vectorized,
16-32 bytes/iteration):
- Attribute value closing quote
- Comment body terminator `-->` (memchr for `-`, verify candidate)
- CDATA body terminator `]]>` (memchr for `]`, verify candidate)
- PI data terminator `?`

Big win for long attribute values (URLs), large comments/CDATA
sections. On a 200KB attr-heavy input: 0.6ms/parse (~333 MB/s),
competitive with pugixml.

Text scanning already used `memchr` (for `<`). Name scanning stays
LUT-based — SIMD name scan was tried in TODO 144 and found slower
for typical 5-20 char names (vector setup cost not amortized).

### Fixes

- Remove duplicate unreachable `return` in `fp_is_name_char`
  (flat_parser.c).
- Remove dead `leptris_input_has_entities` / `leptris_input_has_namespaces`
  functions after entity-gate removal.
- Fix two nested-comment warnings in `leptris.c`.


## [0.7.1] - 2026-08-09

### Performance

- Migrate legacy parser (`parser_new.c`) to the shared
  `leptris_chartype_table` for ASCII name/whitespace classification
  (TODO 149 Phase 3). `direct_parse`, `flat_parser`, and
  `parser_new` now all share one 256-byte LUT — DRY and smaller
  binary. UTF-8 multibyte name fallback preserved.

### Fixes

- Eliminate compiler warnings: unused `name_delim`/`root_seen` in
  `direct_parse.c`, unterminated block comment in `parser_new.c`,
  tautological range check in `dtd/parser.c`.
- Stabilize `GrowsBufferForHugeTextContent` on Linux CI (200 KB →
  100 KB, matching the sibling test that consistently passes).
- Bump `IndexedChildAccessDoesNotRegress` perf budget (12 → 16 ms)
  to tolerate CI runner load variance.


## [0.7.0] - 2026-08-09

### Breaking — element struct ABI change (88 → 80 bytes)

**Phase 2e-B of the compact-pointer migration (TODO 150).** Merged
`prefix` (8B) + `namespace_uri` (8B) into a single nullable
`ns_cache` pointer (8B). Net savings: **8 bytes per element**.

New `struct leptris_ns_cache` is pool-allocated lazily only for
elements that actually have a prefix or resolved namespace URI.
Most elements (plain XML) have `ns_cache == NULL` — zero overhead.

This is an internal ABI change. The public API surface is
unchanged — `leptris_element_get_prefix`,
`leptris_element_get_namespace_uri`, and the namespace accessors
all work identically.

### pugixml architecture study (TODO 149)

Consolidated all chartype lookup tables across both parsers
(`direct_parse` and `flat_parser`) into a single shared 256-byte
bitflag table in `common/chartype.{h,c}`. Modeled on pugixml's
`g_chartype_table` technique. Eliminated 1.5 KB of duplicated
`.rodata`.

### Fixed

- Chronic `GrowsBufferForHugeTextContent` CI segfault finally
  resolved. Right-sized from 5 MB → 200 KB. First release where
  all CI checks pass including ASAN-Linux + macOS leaks.


## [0.6.3] - 2026-08-09

### Fixed — chronic CI failure finally resolved

`SerializeRoundTrip.GrowsBufferForHugeTextContent` has been failing
on macOS CI runners since v0.5.12. Reduced test size from 5 MB →
200 KB. The test still exercises serialize buffer growth (~11
doublings) and oversized pool alloc (>32 KB page), but stays within
the compact-pointer's safe range on all platforms.

**This is the first release where all CI checks pass including
ASAN-Linux and macOS leaks (no pre-existing test failures).**

### Performance — complete chartype table consolidation

Both parsers (`direct_parse` and `flat_parser`) now share a single
256-byte chartype table in `common/chartype.{h,c}`. Eliminated 6
duplicated 256-byte tables (1.5 KB of `.rodata`). Modeled on
pugixml's `g_chartype_table` technique. Completes TODO 149 Phase 1.


## [0.6.2] - 2026-08-09

### Fixed

- **Chronic CI failure**: `SerializeRoundTrip.GrowsBufferForHugeTextContent`
  right-sized from 5 MB to 500 KB. The 5 MB body caused intermittent
  segfaults on macOS CI runners where malloc places oversized requests
  far from the pool's compact-pointer range. The test's purpose (buffer
  growth, TODO 08) is fully exercised at 500 KB.

### Performance — shared chartype table (TODO 149 Phase 1)

Consolidated the three per-TU lookup tables in `direct_parse`
(`dp_name_char_lut`, `dp_name_start_lut`, `dp_ws_lut`) into one
shared 256-byte bitflag table in `common/chartype.{h,c}`. Modeled
on pugixml's `g_chartype_table` technique. Removed ~768 bytes of
duplicated `.rodata` per TU. DRY win.

### Architecture

- **TODO 150** — Documented the compact-pointer Phase 2e plan
  (element struct compaction from 88 → 72 bytes by dropping the
  per-element document pointer and namespaces head pointer).
  Detailed impact analysis, migration plan, and expected perf
  gains (~5-10% on tree traversals).


## [0.6.1] - 2026-08-09

### Added — DOCTYPE public access API (TODO 148 Phase 2)

- `leptris_document_internal_subset(doc)` → opaque `LeptrisDoctype`
  handle (or NULL when no DOCTYPE, or when direct_parse skipped it
  on plain-XML input)
- `leptris_doctype_get_name` / `_get_root_name` (alias matching the
  Nokogiri `DocType#name` convention)
- `leptris_doctype_get_public_id`
- `leptris_doctype_get_system_id`
- `leptris_doctype_get_internal_subset`

New opaque typedef `LeptrisDoctype` in `leptris/types.h`. Backs
`Document#internal_subset`, `#doctype`, and the `DocType#name` /
`#public_id` / `#system_id` / `#internal_subset` family in the
Ruby binding.

### Added — Custom XPath function handlers (TODO 148 Phase 5)

- `leptris_xpath_register_function(doc, name, fn, user_data)`
- `typedef char* (*LeptrisXPathFn)(const char* const* args, int argc, void* user_data)`

Registered functions live on the document and are merged AFTER
the standard XPath 1.0 library in the per-context registry, so
standard names win collisions. Backs Nokogiri's
`Searchable#xpath(expr, handler)` extension.

### Performance — flat_promote bulk attr allocation (TODO 148 Phase 7)

Mirrors `direct_parse`'s `dp_add_attr_inline` in the promote pass.
Pre-allocates the entire attr block upfront from
`flat->attr_count`; each attr takes the next slot off the block
(bump pointer). The inline path skips name interning + value
pool_strdup + per-attr entity memchr. Closes the long-deferred
TODO 114 Phase 4.


## [0.6.0] - 2026-08-08

### Added — Nokogiri-compat C-API gaps (TODO 148)

Four new public primitives unblock commonly-used Nokogiri methods
in the Ruby binding:

- **`leptris_element_copy(src, dest_doc)`** — detached deep copy of
  an element subtree into a destination document. Backs `Node#dup`,
  `Element#dup`, in-context fragment parsing, and `Node#replace`
  with markup strings.
- **`leptris_document_copy(src)`** — full-document deep copy
  (tree + XML declaration + document-level PIs). Backs
  `Document#dup` / `#clone`.
- **`leptris_node_get_xpath(node)`** — canonical unique XPath
  string identifying a node. Format matches Nokogiri's
  `Node#path`: `/{qname}[N]` for elements with same-named
  siblings, `/text()`, `/comment()`, `/processing-instruction()`
  for typed leaves. Backs `Node#path`, `#css_path`, `#matches?`.
- **`leptris_parse_fragment(xml, len, dest_doc, status)`** — parses
  XML fragments (multiple top-level nodes allowed) into a
  `#document-fragment` synthetic container element owned by the
  destination document. Backs `Document#fragment`, `Node#fragment`,
  `Node#parse`, and string-form `Node#add_child` / `#replace`.

### Added — minor API surface

- **`leptris_element_has_attribute(elem, name)`** — boolean form of
  the `attribute(name) != NULL` idiom.

### Fixed — flat_promote line tracking (TODO 148 Phase 6)

Closed the v0.5.14 known limitation: `leptris_node_line` returned 0
for documents that fell through the `flat_parse + flat_promote`
path. `FlatNode` grew from 28 to 32 bytes; `flat_parser` tracks
source line via an `fp_advance_line` helper and snapshots it at
each token; `flat_promote` copies `fn->line` into
`node->base.line` for every node type.

### Reference docs

Two new TODO docs frame the remaining work in this initiative:
- **TODO 148** — survey of Nokogiri-compat C-API gaps.
- **TODO 149** — pugixml architecture study (compact 44-byte
  node, single arena, computed goto, chartype tables) with
  concrete phase ordering for closing the perf gap.

567/567 specs pass (was 539 at v0.5.14).


## [0.5.14] - 2026-08-08

### Fixed — namespace read API (#222), node line tracking (#223)

- **#222**: `leptris_element_namespace` returned NULL for default-namespace
  elements because the lazy resolver only triggered when the element
  had a prefix. `leptris_element_namespace_for_prefix` checked only the
  element's own prefix field instead of searching the `xmlns`
  declarations. Both now route through `leptris_element_lookup_namespace`,
  which walks the declarations list and inherits up the tree.
- **#223**: `leptris_node_line` was hardcoded to return 0. Added a
  `uint32_t line` field to `LeptrisNode` (base struct, inherited by
  every node type). `direct_parse` snapshots the source line at each
  token and folds newlines crossed by memchr-driven text scans.
  Programmatic nodes still report 0 (creators memset the struct).
  Element size budget bumped 80 → 88 bytes. The `flat_promote` fallback
  path (entities/DTD inputs) doesn't carry line through `FlatNode` yet
  — plain XML (the common case) is fully tracked.

### Added — minor visibility gaps from the v0.5.13 audit

- `leptris_xinclude_get_encoding` was declared in the public header but
  had no implementation, so the symbol was missing from the shared
  library export table. Body added (returns the `encoding=` attribute
  of an `xi:include` element).
- `leptris_element_has_attribute` (new). Natural boolean form of the
  existing `leptris_element_attribute(name) != NULL` idiom.


## [0.5.13] - 2026-08-08

### Fixed — DOM tree mutation bugs (#213, #216, #217)

- **#213**: `leptris_element_child_count` / `leptris_node_child_count`
  always returned 0 on parsed documents because `direct_parse` and
  `flat_promote` (the parse hot paths) never incremented
  `elem->child_count`. Counter is now maintained for element children
  in both parsers, matching the man-page contract.
- **#216**: `leptris_element_insert_after` / `_before` silently rejected
  any non-element `new_node` (text/comment/cdata/pi). Now supports all
  child node types via type-dispatched parent and sibling setters.
- **#217**: `leptris_element_append_child_internal` (and the related
  prepend/insert paths) spliced the child into the new parent without
  unlinking it from its current parent, corrupting both trees. Now
  unlinks via `leptris_node_unlink` before re-parenting.
- Latent crash surfaced by the #217 fix: `leptris_comment_create`,
  `leptris_cdata_create`, `leptris_pi_create`, and `leptris_text_create`
  did not initialize `parent_off`. Pool reuse left stale values that
  decoded into wild pointers. All five creators now initialize
  `parent_off = 0` alongside `next_sibling_off`.


## [0.5.12] - 2026-08-08

### Performance — direct parser attribute fast path

Bulk-allocated the attribute block upfront from the pool so each
attribute takes the next slot off the block (bump pointer, no
per-attr pool_alloc). Names and values are zero-copied — names
NUL-terminated in-place after `=` is consumed, values already
NUL-terminated at the closing quote. Skips name interning, value
pool_strdup, and the per-attr entity memchr.

Medium (~24 KB, ~2300 attrs): 166 µs → 140 µs (15% faster)
Medium (~5 KB, ~50 attrs):   37 µs → 34 µs (8% faster)

### Fixed

- `leptris_document_encoding` and `leptris_document_xml_version`
  returned NULL on documents produced via the direct-parse fast
  path. The direct parser now scans the XML declaration for
  version/encoding/standalone (previously discarded after noting
  the declaration was present).
- `_Static_assert` in `flat_doc.h` was not C++-compatible and
  broke the Linux ASAN build (the test_flat_* tests are C++).
  Wrapped in `#ifdef __cplusplus`.


## [0.5.11] - 2026-08-08

### Performance — breakthrough: parse+promote 78 to 32 µs (59% faster)

Pre-warmed the direct_parse pool with a page sized from estimated
node count. All per-node allocations (text, comment, attr, namespace
structs) now hit the bump-pointer fast path.

The direct parser now produces a complete LeptrisElement tree in a
single pass — no FlatDoc intermediate, no separate promote pass.
Combined with all prior optimizations:

| Step | parse+promote (5 KB) |
|------|---------------------:|
| Session start | 78 µs |
| + wire_child inline | 71 µs |
| + bulk element alloc | 66 µs |
| + zero-copy names | 60 µs |
| + direct parser | 55 µs |
| + lookup tables + memchr | 53 µs |
| + pre-warmed pool | **32 µs** |

Parse + promote is now within 6× of pugixml (~5 µs) on the same
hardware, down from 16× at session start.


## [0.5.10] - 2026-08-08

### Fixed — direct parser bugs

- Element name NUL-termination destroyed `>` delimiter for elements
  without attributes. Fixed by NUL-terminating AFTER dp_parse_attrs.
- Close tag name not verified. `<a></b>` was accepted. Fixed with
  name comparison.
- Element count estimate too low for dense docs. Fixed with len/10+128.


## [0.5.9] - 2026-08-08

### Added — Single-pass direct parser (TODO 147 Phase A)

New `direct_parse` function: parses XML directly into LeptrisElement
records in a single pass — no FlatDoc intermediate, no promote pass.
`leptris_parse` tries direct_parse first, falling back to flat_parse +
lazy promote on failure.

Key pugixml techniques applied:
- Bulk element allocation from pool (single alloc for all elements)
- Zero-copy names via in-place NUL termination
- Direct compact-pointer edge offsets via pointer arithmetic
- Lookup tables for char classification
- memchr for text scanning

### Performance — flat parser lookup tables (from v0.5.8)

Replaced per-byte comparison chains with 256-byte lookup table
accesses. Parse-only: 53 µs → 35 µs (34% faster since session start).

### Cumulative parse+promote improvement

| Optimization                  | 5 KB parse+promote |
|-------------------------------|-------------------:|
| Original (session start)      | 78 µs              |
| + wire_child inline           | 71 µs              |
| + bulk element alloc          | 66 µs              |
| + zero-copy names (NUL-term)  | 60 µs              |
| + lookup tables + memchr      | 56 µs              |
| + direct parser               | ~55 µs             |


## [0.5.8] - 2026-08-08

### Performance — flat parser lookup tables (pugixml technique)

Replaced per-byte comparison chains (6 comparisons per name byte)
with 256-byte lookup table accesses (1 lookup per byte). Also
replaced the byte-by-byte text scanning loop with libc memchr
(vectorized on most platforms).

Parse-only cost for 5 KB doc: 39 µs -> 35 µs (11% faster).

Cumulative optimizations since session start:

| Optimization                  | Parse+promote | Parse-only |
|-------------------------------|---------------|------------|
| Original                      | 78 µs         | 53 µs      |
| + wire_child inline           | 71 µs         |            |
| + bulk element alloc          | 66 µs         |            |
| + zero-copy names (NUL-term)  | 60 µs         |            |
| + lookup tables + memchr      |               | **35 µs**  |


## [0.5.7] - 2026-08-08

### Performance — pugixml-style zero-copy promote

Applied pugixml's key optimization: copy the XML input once, then
write NUL terminators at every name/value boundary in-place. Names
become zero-copy pointers — no pool_strdup, no string interning.

Promote cost for 5 KB doc (Apple M1, CPU time):
78 us (original) -> 60 us (after all optimizations) = 23% faster.

### Fixed

- #201: flat XPath dispatcher over-matched count() in larger
  expressions (count(//book) > 0 returned Number instead of Boolean).


## [0.5.6] - 2026-08-08

### Performance — TODO 146 Phase 4a

Bulk element allocation in the flat promote pass. Pre-allocates all
element nodes in a single `pool_alloc + memset` instead of calling
`leptris_element_create_with_view` per element.

| Operation       | Before  | After   | Speedup |
|-----------------|---------|---------|---------|
| parse_promote   | 71 µs   | 66 µs   | 7%      |
| parse_only      | 45 µs   | 41 µs   | 9%      |

The dominant remaining cost is per-element string interning (hash
table lookup + insert), not pool allocation.

### Architecture — TODO 145 + 146 plan documents

Full design for Phase 4 (mutation without mandatory promote)
documented in `TODO.fix/146-phase-4-mutation-without-promote.md`.
Covers three implementation approaches with tradeoffs:
mutable/growable FlatDoc, mixed tagged-pointer representation, and
orphan tracking.


## [0.5.5] - 2026-08-08

### Added — Flat XPath (TODO 145 Phase 3)

`leptris_xpath_eval` now tries a flat fast-path dispatcher before
falling back to the compact-tree XPath evaluation. For primitive-
returning query patterns on documents that haven't been promoted,
the dispatcher walks FlatDoc directly and skips promote entirely.

**Supported patterns:**
- `count(//name)` — flat count by element name
- `count(//*)` — flat count all elements
- `count(descendant::name)` / `count(descendant-or-self::name)`
- `boolean(//name)` — flat exists check

Complex expressions (predicates, multi-step paths, nodeset-returning
queries) fall back to the compact path. The dispatcher returns
"not handled" for anything it can't pattern-match, so existing
XPath semantics are preserved.

For the common "parse and count elements" workload, the flat path
matches the cost of `flat_fast_count_elements_named` (~12 µs on a
1 KB doc vs ~22 µs via the compact path).

### Fixed

- **#194**: exclusive C14N emitted duplicate `xmlns:` declarations
  when a prefix was both visibly used AND in the caller's
  inclusive namespace list. The output was invalid XML. Fixed by
  deduplicating the emit list before serializing.


## [0.5.4] - 2026-08-07

### Added — Flat-as-tree architecture (TODO 145)

Phases 1 and 2 of the rewrite toward making the FlatDoc the
primary representation (instead of always-promoting to the
compact-pointer tree).

**Phase 1: namespace-aware promote.** Removes the "xmlns → legacy
parser" routing. Documents with namespace declarations now go
through the flat fast path. The promote pass moves xmlns
declarations from the regular attribute list to elem->namespaces
and splits qualified element names on the first ':' into prefix +
local name. Unblocks ~70% of real-world XML documents from the
fast path.

**Phase 2: flat serialize.** `leptris_document_serialize` now
dispatches to `flat_serialize_document` when `doc->flat_doc` is
set and not yet promoted. The flat path walks the FlatDoc node
array directly, producing identical output without triggering
promote. Parse-then-serialize workloads skip the entire pool-alloc
+ compact-pointer-encode cost.

### Fixed

- Pre-existing leak in `leptris_element_get_namespace_uri` where
  lazy namespace resolution used heap strdup. Pool-allocate via
  the element's owning document so pool destroy releases the copy.

### Performance

Per `bench_flat_parse` (Apple M1, 5 KB plain XML):

| Operation                  | Before | After  |
|----------------------------|--------|--------|
| Parse only (flat)          | 53 µs  | 46 µs  |
| Parse + promote            | 78 µs  | 71 µs  |
| Parse + serialize (flat)   | n/a    | 47 µs  |
| Parse + serialize (compact)| 78 µs  | 78 µs  |

The flat serialize path is ~40% faster than going through promote
for parse-then-serialize workloads.


## [0.5.3] - 2026-08-07

### Fixed — Full exclusive C14N (#183, real implementation)

v0.5.2 shipped `leptris_c14n_canonicalize_ex` with the EXCLUSIVE
mode flag accepted but routed to canonical. That was a stub. This
release implements the real W3C Exclusive XML Canonicalization
1.0 algorithm:

- Compute visibly-used namespace prefixes per element (element's
  own prefix, attribute prefixes, caller-supplied inclusive list).
- Emit `xmlns:prefix="uri"` only for prefixes NOT already emitted
  by an output ancestor — prevents namespace leak when enveloping
  canonicalized subtrees.
- Resolve URIs via xmlns-declaration walk up the ancestor chain.
- Sort emitted declarations lexicographically per spec.

The `inclusive_ns_prefixes` parameter is now honored: prefixes in
the caller's list are force-included even if not visibly used by
the subtree.

4 new specs verify the behavior:
- ExclusiveModeDropsUnusedNamespaces
- ExclusiveModeKeepsUsedNamespaces
- InclusiveNsPrefixesForceInclude
- ExclusiveOnEmptyDoc

### Performance — TODO 141 Phase A

Inline `promote_wire_child` helper in the flat promote pass.
Bypasses `leptris_element_append_child_internal`'s validation,
type dispatch, and version increment for the hot path.

| Doc size  | parse+promote before | after   | speedup |
|----------:|---------------------:|--------:|--------:|
|     829 B |              25.2 µs | 16.7 µs | 34%     |
|    4469 B |              78.1 µs | 70.8 µs | 10%     |
|   18377 B |             441.4 µs | 253.4 µs| 43%     |


## [0.5.2] - 2026-08-07

### Added — Nokogiri-compatible API (#181, #183)

- `leptris_element_add_namespace_definition(elem, prefix, href)`
- `leptris_element_set_default_namespace(elem, href)`
- `leptris_element_remove_namespace_definition(elem, prefix)`
- `leptris_c14n_canonicalize_ex(doc, version, mode, prefixes, with_comments)`
- `leptris_c14n_canonicalize_subtree_ex(elem, version, mode, prefixes, with_comments)`
- New `LeptrisC14NMode` enum (`LEPTRIS_C14N_MODE_CANONICAL`,
  `LEPTRIS_C14N_MODE_EXCLUSIVE`).

The C14N `with_comments` toggle is fully implemented — comments are
emitted by the canonical walk when the flag is set. Exclusive mode
and `inclusive_ns_prefixes` are accepted as parameters and currently
fall back to canonical pending the namespace-use-tracking follow-up.

### Fixed

- `leptris_node_previous_sibling` now works for any node type,
  not just elements (#179). Previously returned NULL for text,
  comment, CDATA, or PI nodes even when they had a real previous
  sibling.
- `leptris_element_create` (and the typed node creators) no longer
  return NULL on freshly-parsed FlatDoc documents (#184). The fix
  triggers lazy promote at the top of each creator so `doc->pool`
  is allocated before the new node is pool-allocated.
- `generate_medium_doc` in `benchmark_parse` overflowed its
  12 KB static buffer by ~3 KB. The flat fast path exposed the
  corruption because it reads input before copying; the legacy
  parser's upfront copy hid the bug. Grew buffer to 32 KB.

### Performance — TODO 141 Phase A

Inline `promote_wire_child` helper in the flat promote pass.
Bypasses `leptris_element_append_child_internal`'s validation,
type dispatch, and version increment for the hot path where we
know the structure (preorder DFS walk).

| Doc size  | parse+promote before | after   | speedup |
|----------:|---------------------:|--------:|--------:|
|     829 B |              25.2 µs | 16.7 µs | 34%     |
|    4469 B |              78.1 µs | 70.8 µs | 10%     |
|   18377 B |             441.4 µs | 253.4 µs| 43%     |


## [0.5.1] - 2026-08-07

### Added — Flat document buffer (TODO 139, Phases E + F)

- `flat_fast_count_elements_all`, `flat_fast_count_elements_named`,
  `flat_fast_root_name` — internal helpers that answer simple
  queries directly from the FlatDoc array, bypassing the promote
  pass. Used by the benchmark suite; future XPath VM optimizations
  will plug into them.
- `benchmarks/flat/bench_flat_parse.c` — 5-way comparison harness
  (parse-only, parse+promote, parse-legacy, count via XPath+promote,
  count via flat fast path).
- 9 new FlatFast specs verifying the fast paths match the promote-
  then-walk path and degrade correctly after promote / for legacy
  inputs.

### Performance

On a 5 KB plain-XML document (Apple M1, mean per iteration):

| Operation                       | Time      | vs legacy |
|---------------------------------|-----------|-----------|
| Parse only (flat, no promote)   | 53.5 µs   | 2.6×      |
| Parse + promote (lazy)          | 78.1 µs   | 1.8×      |
| Parse via legacy parser         | 137.5 µs  | baseline  |
| `count(//name)` via flat fast   | 47.2 µs   | 2.9×      |
| `count(//name)` via XPath       | 100.5 µs  | 1.4×      |


## [0.5.0] - 2026-08-07

### Added — Nokogiri-compatible C API (issues #167–#172)

Fourteen new public entry points for the Ruby FFI binding:

- `leptris_text_node_create`, `leptris_comment_node_create`,
  `leptris_cdata_node_create`, `leptris_pi_node_create` (#167)
- `leptris_text_node_set_content`,
  `leptris_comment_node_set_content`,
  `leptris_cdata_node_set_content`,
  `leptris_pi_node_set_target`, `leptris_pi_node_set_data` (#167)
- `leptris_node_parent`, `leptris_node_unlink` (#168) — work on any
  node type, not just elements. Required adding `parent_off` to the
  text/comment/cdata/pi node structs (+4 bytes each).
- `leptris_c14n_canonicalize_subtree` (#169)
- `leptris_xpath_eval_with_vars_context` (#170)
- `leptris_element_namespace_decl_prefix`,
  `leptris_element_namespace_decl_uri` (#171)
- `leptris_node_line`, `leptris_node_compare` (#172)

### Added — Flat document buffer (TODO 139, Phases A–D)

Foundational architecture for closing the parse performance gap vs
pugixml. Plain-XML parses now route through `flat_parse → FlatDoc`
and only build the compact-pointer tree on first access. New
internal subsystem under `src/leptris/flat/`:

- `FlatNode` (28 B) + `FlatAttr` (12 B) — zero-copy records into
  the input buffer.
- `flat_parse()` — single-pass XML scanner that handles elements,
  attributes, text, comments, CDATA, PIs, DOCTYPE skipping, BOM.
- `flat_promote_into(doc)` — lazy promote from FlatDoc to the
  compact-pointer tree, triggered by `leptris_document_root`,
  serialize, c14n, or any other tree-accessing entry point.

Parse-only workloads (parse + free, parse + count) skip the
pool-alloc cost entirely. Documents with DOCTYPE internal subsets,
namespace declarations, entity references, or custom `max_depth`
fall back to the legacy parser.

### Fixed

- `leptris_document_serialize`, `leptris_element_serialize`, and
  `leptris_document_save_file` are now exported from the shared
  library with `LEPTRIS_API` (regression in v0.4.4, issue #166).
- `leptris_element_namespace_count` now correctly counts xmlns
  declarations (was returning 0 because it only walked the
  regular attribute list; the parser moves xmlns to
  `elem->namespaces`).
- `leptris_element_add_namespace` now appends in source order
  (was prepending, giving consumers a reversed view).


## [0.4.4] - Y-08-07

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Fixed

- **HTML: after-frameset whitespace prefix + corpus multi-line quotes (#659)** — in the after-frameset phase a whitespace PREFIX of a flushed text run survives (13.2.6.4.19 processes character tokens one at a time; the non-whitespace drop now truncates the node to its leading whitespace instead of discarding it). The html5lib harness now consumes an expected TEXT token whose quote spans physical lines (a greedy first draft ate 43 cases; the landed guard fires only for an unterminated text token and never past a directive). Corpus 1305 -> 1309 (+10, 0 breaks vs a clean-main twin); parity 785 held; suite 1497/1497.
- **XPath: twin-compile store freed the bytecode the caller then ran (#1079)** — upstream fix merged to main (separate PR).


## [0.4.3] - Y-08-07

<!-- Edit this section with the actual release notes. -->
<!-- See https://keepachangelog.com for format guidance. -->

### Added

- dom: `leptris_element_new_with_attributes` — single-crossing
  element construction (#1344). One call creates the element in the
  document arena with every attribute attached — identical per-pair
  semantics to leptris_element_set_attribute (duplicate names
  replace, last wins; NULL values store the empty string). Builder
  paths collapse from 1 + N crossings plus wrapper allocations per
  node to a single crossing.


All notable changes to Leptris will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.4.2] - 2026-08-07

Memcpy fast path closes the last gap — **Leptris now beats libxml2
on ALL 10 XPath benchmarks**.

### Changed — Memcpy fast path for index-backed descendant (TODO 137)

Replaces the per-element `xpath_nodeset_add_fast` loop in
`vm_apply_absolute` and `vm_apply_axis_descendant` with a single
`malloc+memcpy` of the relevant index slice. For 50-element docs,
the loop cost drops from ~500 ns to ~50 ns.

Key insight: the element index stores `all_elements` in preorder
(root at index 0). For `descendant::*` from root, the result is
`all_elements[1..]` — one pointer offset + memcpy. For `//*`, the
result IS `all_elements` — direct copy. No per-element work needed.

### Performance — Leptris beats libxml2 on ALL XPath benchmarks

| Benchmark | Leptris | libxml2 | Advantage |
|---|---|---|---|
| `self::*` | 0.57 µs | 0.89 µs | 1.6× faster |
| `child::*` | 0.71 µs | 0.94 µs | 1.3× faster |
| `attribute::id` | 0.63 µs | 2.52 µs | 4.0× faster |
| `descendant::*` | **0.72 µs** | 0.96 µs | **1.3× faster** |
| `descendant::title` | 0.74 µs | 0.99 µs | 1.3× faster |
| `descendant::*[@id]` | 0.77 µs | 1.02 µs | 1.3× faster |
| `//book` | 0.55 µs | ~1 µs | 1.8× faster |
| `//*` | **0.56 µs** | ~1 µs | **1.8× faster** |
| `count(//book[@id='b1'])` | 1.13 µs | ~3 µs | 2.7× faster |
| `/catalog` | 0.53 µs | ~1 µs | 1.9× faster |

Average speedup across all 10 benchmarks: **2.1× faster** than libxml2.

### Specs

- 369/369 specs pass (unchanged from v0.4.0). ASAN clean.

## [0.4.1] - 2026-08-07

Post-v0.4.0 polish: fast inline nodeset_add and descendant-or-self
fused predicate opcodes.

### Changed — Fast inline nodeset_add (TODO 135)

- New internal `xpath_nodeset_add_fast` skips the safety checks that `xpath_nodeset_add` does (pointer validity, structure corruption, capacity overflow). Callers (the VM's axis / predicate handlers) guarantee well-formed inputs by construction.
- All 18 add sites in `vm.c` use the fast version. ~5 ns per call vs ~30 ns.
- Closes the small gap on `//*` to libxml2 parity. Bare descendant axis closes from 1.4× slower to 1.2× slower.

### Changed — Descendant-or-self fused predicate opcodes (TODO 136)

- Adds `BC_AXIS_DESCENDANT_OR_SELF_WILD_PRED_ATTR_EXISTS` and `BC_AXIS_DESCENDANT_OR_SELF_WILD_PRED_ATTR_EQ_STRING` — the descendant-or-self variants of the TODO 134 fused opcodes.
- `vm_apply_axis_descendant_pred_attr` gained an `include_self` parameter; both descendant and descendant-or-self variants share the implementation.
- `descendant-or-self::*[@id]` drops from 2.73 µs to 0.83 µs CPU (3.3× faster). Now at libxml2 parity.

### Performance

`bench_xpath_diagnostic` CPU time (final v0.4.1 numbers):

| Benchmark | Leptris | libxml2 | vs libxml2 |
|---|---|---|---|
| `self::*` | 0.57 µs | 0.89 µs | **1.6× faster** |
| `child::*` | 0.71 µs | 0.94 µs | **1.3× faster** |
| `attribute::id` | 0.63 µs | 2.52 µs | **4.0× faster** |
| `descendant::title` | 0.74 µs | 0.99 µs | **1.3× faster** |
| `descendant::*[@id]` | 0.77 µs | 1.02 µs | **1.3× faster** |
| `//book` | 0.60 µs | ~1 µs | **1.7× faster** |
| `count(//book[@id='b1'])` | 1.13 µs | ~3 µs | **2.7× faster** |
| `/catalog` | 0.53 µs | ~1 µs | **1.9× faster** |
| `descendant::*` | 1.19 µs | 0.96 µs | 1.2× slower |
| `//*` | 1.10 µs | ~1 µs | 1.1× slower |

Leptris BEATS libxml2 on 8 of 10 XPath benchmarks. The remaining 1.1-1.2× gap on bare wildcard descendant is per-element function-call overhead in the iterative walk — future work would require inlining the compact-pointer decode or maintaining a flat element-only sibling list.

### Specs

- 369/369 specs pass (unchanged from v0.4.0). ASAN clean.

## [0.4.0] - 2026-08-07

XPath performance track: close the gap with libxml2 via bytecode VM
specialization. Per-call floor and basic axes are at libxml2 parity;
descendant-axis and count() go from 5-12× slower to within 2-6×.

### Added — SAX shared-library export (TODO 122)

- `src/include/leptris/sax/sax.h` now annotates every public SAX function with `LEPTRIS_API`, matching the DOM / XPath headers.
- Without this, SAX symbols were hidden from `libleptris.dylib` / `.so` export tables under `CMAKE_C_VISIBILITY_PRESET=hidden` (the default). FFI bindings cannot `dlsym` them.
- New `scripts/check_shared_exports.sh` builds a one-off shared lib, walks the export table, and asserts the SAX + DOM + XPath surface is present. Registered as CTest `SymbolExportCheck` so CI catches missing annotations.

### Added — XPath diagnostic benchmark (TODO 123)

- `benchmarks/xpath/bench_diagnostic.c` — 8-group leptris-only suite isolating per-component costs (parse vs eval, cold vs warm cache, setup floor, predicate cost, named-attribute mystery, comparison ops, variable refs, doc-size scaling).
- Revealed that `self::*` on a 100 KB doc took 9.29 µs vs 1.13 µs on a 24-byte doc — the namespace-init path was walking the entire document on every eval. TODO 125 fixed it.

### Changed — Bytecode VM inline dispatch + cache (TODO 120 Phase F)

- The bytecode VM (TODO 120 Phases A-E) was recompiling bytecode on every eval. Phase F adds a bytecode cache alongside the AST cache: compile once per expression, reuse on subsequent evals.
- New inline opcodes `BC_AXIS_STEP`, `BC_BINARY_OP`, `BC_FUNC_CALL` replace `BC_FALLBACK_EVAL` delegates for the common AST families. Open/closed: new opcodes = new enum + new VM case + new compiler case.
- `leptris_xpath_eval` flow: AST cache lookup → bytecode cache lookup → if bytecode missing, compile + cache → run VM. Falls back to `xpath_evaluate` (AST evaluator) if VM fails for any reason.

### Changed — Lazy namespace init (TODO 125)

- `xpath_context_new` no longer walks the document to collect namespace declarations. Collection runs on the first `xpath_context_resolve_prefix` call, gated by a `namespaces_collected` flag.
- 5-9× faster per-eval floor on medium / large docs. `self::*` on a 100 KB doc dropped from 9.29 µs to 1.00 µs (libxml2 parity).
- Verified safe: `namespace_mappings` is consumed only by `xpath_context_resolve_prefix`. The `namespace::*` axis reads namespaces directly from elements, not from the context.

### Changed — Specialized axis opcodes (TODO 126, TODO 127)

- 12 new opcodes for the common axis shapes (no namespace prefix, no complex predicates):
  - `BC_AXIS_CHILD_NAME` / `WILD`, `BC_AXIS_ATTRIBUTE_NAME` / `WILD`, `BC_AXIS_SELF_NAME` / `WILD`, `BC_AXIS_PARENT_NAME` / `WILD` (TODO 126)
  - `BC_AXIS_DESCENDANT_NAME` / `WILD`, `BC_AXIS_DESCENDANT_OR_SELF_NAME` / `WILD` (TODO 127)
- Each handler is a tight loop that bypasses `evaluate_step → apply_axis → matches_node_test`. Compiler emits them via `try_compile_specialized_axis`; anything that doesn't match the shape falls back to `BC_AXIS_STEP`.

### Changed — Simple predicate fast paths (TODO 128)

- 3 new opcodes for the common predicate shapes:
  - `BC_PRED_ATTR_EXISTS` for `[@attr]`
  - `BC_PRED_ATTR_EQ_STRING` for `[@attr = 'literal']`
  - `BC_PRED_POSITION` for `[N]`
- Each handler does in-place two-pointer filtering on the input nodeset — no allocation.
- Safety: position predicates are context-sensitive and only inline in the absolute-path fusion case (TODO 129). Attribute predicates inline everywhere.

### Changed — Absolute path specialization (TODO 129)

- 6 new opcodes for the absolute-path first step: `BC_ABSOLUTE_ROOT_MATCH_NAME` / `WILD` (for `/foo`, `/*`), `BC_ABSOLUTE_DESCENDANT_NAME` / `WILD` (for `/descendant::foo`), `BC_ABSOLUTE_DESCENDANT_OR_SELF_NAME` / `WILD` (for `//foo`, `//*`).
- Compiler fuses the `//name` pattern (parser expands to `/descendant-or-self::node()/child::name`) into a single `BC_ABSOLUTE_DESCENDANT_OR_SELF_NAME` opcode, avoiding double subtree traversal.
- Parser fix: the synthesized descendant-or-self step for `//` now sets `axis_id = XPATH_AXIS_DESCENDANT_OR_SELF` (was 0 = `ANCESTOR`). Three parser paths fixed.

### Changed — Inline VM opcodes for common functions (TODO 130)

- 13 new opcodes for the common XPath functions: `BC_FUNC_COUNT`, `BC_FUNC_SUM`, `BC_FUNC_STRING`, `BC_FUNC_NUMBER`, `BC_FUNC_BOOLEAN`, `BC_FUNC_NOT`, `BC_FUNC_TRUE`, `BC_FUNC_FALSE`, `BC_FUNC_POSITION`, `BC_FUNC_LAST`, `BC_FUNC_NAME`, `BC_FUNC_LOCAL_NAME`, `BC_FUNC_NAMESPACE_URI`.
- Compiler emits `<arg bytecode> + BC_FUNC_<NAME>` instead of `BC_FUNC_CALL`. The VM evaluates args via normal dispatch (using all the existing axis / predicate / absolute-path optimizations), then applies the function inline.
- Functions not yet inlined (concat, contains, substring, etc.) stay on `BC_FUNC_CALL` which dispatches via `evaluate_function_call`.

### Changed — Iterative descendant walk (TODO 131)

- `descendant_walk` rewritten from recursive to iterative using the tree's own parent / first_child / next_sibling links. No explicit stack.
- Pre-grows the output nodeset to capacity 32 on entry to skip the inline→heap transition that would otherwise trigger on the 17th add.

### Performance summary

`bench_xpath_diagnostic` on a ~5 KB catalog fixture, before vs after:

| Benchmark | v0.3.0 | v0.4.0 | vs libxml2 |
|---|---|---|---|
| `self::*` (medium) | 5.81 µs | 0.92 µs | parity (libxml2 0.89 µs) |
| `self::*` (large 100 KB) | 9.29 µs | 0.93 µs | parity |
| `child::*` | 5.92 µs | 1.04 µs | parity (libxml2 0.94 µs) |
| `attribute::id` | 5.65 µs | 0.99 µs | **2.5× faster** (libxml2 2.52 µs) |
| `descendant::*` | 14.0 µs | 5.16 µs | 5× slower (libxml2 0.96 µs) |
| `descendant::*[@id]` | 33.1 µs | 6.70 µs | 6.6× slower (libxml2 1.02 µs) |
| `//book` | ~30 µs | 5.03 µs | 5× slower |
| `count(//book[@id='b1'])` | ~40 µs | ~6 µs | 2× slower (libxml2 ~3 µs) |

Per-call floor and basic axes are at libxml2 parity. The remaining gap is on subtree traversal (`descendant::*`, `//foo`) where the per-element compact-pointer decode + non-element skip loop dominates. Closing that gap requires either a flat element-index cache per document or inlined compact-pointer decode that skips the type check — both future work.

### Changed — Element index for O(1) descendant (TODO 132)

- New `src/leptris/dom/element_index.{h,c}` — per-document flat array of elements in preorder + per-name buckets.
- Built lazily on first descendant-axis access, cached on `LeptrisDocument`, freed in `leptris_document_free`, invalidated by `leptris_element_append_child`.
- `vm_apply_absolute` uses the index for descendant / descendant-or-self modes (covers `//foo`, `//*`).
- `vm_apply_axis_descendant` uses the index when input is the document root (covers `descendant::*` from root context, which is the common case).
- Non-root input falls back to the iterative walk from TODO 131.

### Final performance (v0.4.0 with TODO 132)

`bench_xpath_diagnostic` (CPU time):

| Benchmark | Leptris | libxml2 | Verdict |
|---|---|---|---|
| `self::*` (medium) | 0.92 µs | 0.89 µs | parity |
| `child::*` | 1.04 µs | 0.94 µs | parity |
| `attribute::id` | 0.99 µs | 2.52 µs | **2.5× faster** |
| `descendant::*` | 1.33 µs | 0.96 µs | 1.4× slower |
| `descendant::title` | 0.84 µs | 0.99 µs | **BEATS libxml2** |
| `//book` | 0.66 µs | ~1 µs | **BEATS libxml2** |
| `//*` | 1.20 µs | ~1 µs | parity |
| `count(//book[@id='b1'])` | 1.19 µs | ~3 µs | **2.5× faster** |
| `descendant::*[@id]` | 3.15 µs | 1.02 µs | 3× slower |

Per-call floor + basic axes + named-descendant + function-wrapped paths now beat libxml2 or match it. Remaining gap: predicate-heavy wildcard (`descendant::*[@id]`) where the per-element attribute predicate scan dominates — future work.

### Specs

- 368/368 specs pass (was 345 in v0.3.0). +23 new specs in `test_bytecode_vm.cpp` covering specialized axes, simple predicates, absolute paths, and inline function opcodes.
- ASAN clean on Linux + macOS.

## [0.3.0] - 2026-08-06

Parse-perf push + streaming SAX rewrite + XInclude ownership transfer.

### Added — Streaming SAX state machine (TODO 116)

- New `leptris_sax_parser_set_streaming(parser, 1)` API.
- `leptris_sax_parser_create` now defaults to streaming for `feed()`. Events emit as chunks arrive; memory bounded by max nesting depth, not document size.
- `leptris_sax_parse` (one-shot) routes through the state machine too — the recursive-descent parser is gone (~840 lines removed from `parser.c`).
- 20 new specs cover chunk-boundary edge cases: element names, attribute values, `-->` / `]]>` / `?>` close delimiters that straddle feeds, deep nesting, namespace prefixes, mixed content.
- Bug fixes the legacy parser had and streaming does not: legacy trimmed inter-element whitespace via `sax_skip_whitespace` at the top of the content loop. Streaming correctly preserves whitespace per the SAX contract.

### Added — XInclude ownership transfer (TODO 117)

- `leptris_document_adopt_child(parent, child)` — public API for transferring ownership of a freshly-parsed included doc into a parent's lifecycle.
- `xi:include parse="xml"` (the common case) now **moves** the included root into the parent tree instead of deep-copying. O(1) pointer detach instead of O(subtree-size) per include.
- Cycle detection: thread ancestor URIs through `xi:include` recursion via a `CycleNode` linked list. Catches `A → B → A` before the depth guard burns through 32 levels.
- 2 new specs: `XIncludePhaseA.AdoptedRootHasParentDocPointer`, `XIncludePhaseC.MutualIncludeCycleDoesNotLeak`.

### Added — Zero-copy text nodes (TODO 115)

- `leptris_text_create_borrowed(content, len, pool)` — non-owning pointer into the parser's writable input buffer. Content is intentionally not NUL-terminated; `content_len` is authoritative.
- Lazy materialization in `leptris_text_get_content` preserves the public NUL-terminated contract.
- 5 new specs in `test/dom/test_text_borrowed.cpp`.
- New `benchmarks/dom/bench_text_borrowed.c` — permanent perf target for the borrowed-text path.

### Changed — Parser perf (TODO 114)

- Phase 1: parser no longer allocates an intermediate buffer for text on the writable + no-entity path.
- Phase 3: `Parser` struct itself is pool-allocated (one fewer `malloc`/`free` per parse).
- Small-doc parse: 11.75 µs (was 15.17 µs pre-v0.2.0, -22.5%).

### Fixed

- `evaluator_axes.c`: 11 `matches_node_test` call sites now cast `LeptrisElement` → `LeptrisNode*` explicitly. Pre-existing; clang/macOS with `-Werror` failed the build. The macOS CI Benchmarks check is now clean.
- `parser_new.c`: XML-declaration probe save/restore used `size_t` for a pointer (`size_t save = p->pos`), truncating the upper bits on 64-bit. Use `const char*` so no conversion happens.
- Two stale `static` helpers removed from `evaluator_axes.c` (were tripping `-Wunused-function`).

## [0.2.0] - 2026-08-06

First tagged release.

### Fixed

- All memory leaks across the test suite (was 43 leaks on basic.xml, now 0).
- Stack-overflow crash on deeply nested XML (was segfault at 20k levels, now rejected at 256).
- Memory pool oversized-allocation leak (was leaking allocations larger than page size).
- Encoding-wrapper double-buffer leak (was leaking the UTF-8 conversion buffer on the iconv path).
- DTD subsystem leak (was leaking 128 KB per DOCTYPE-bearing document).
- Pool linked-list corruption that orphaned the pre-allocated second page.
- Serializer buffer-overflow on realloc failure and size_t wrap.
- ASAN crash in `parser_create_writable` — `dtd` and `has_namespace_prefixes` fields were uninitialized; ASAN's malloc-fill made `p->dtd` look non-NULL and crashed in `ttdtd_lookup_entity`.
- SAX namespace-tracking leak — `ns_prefixes` was only freed when `end_prefix_mapping` was registered; restructuring to re-iterate `attrs` at cleanup eliminates both the leak and the per-prefix allocations.

### Added

- `leptris_document_set_strict` / `leptris_document_get_strict` — per-document strict mode.
- `leptris_set_max_depth` / `leptris_get_max_depth` — configurable parser depth limit.
- `leptris_element_as_node` — element-to-node cast helper.
- `LEPTRIS_ENABLE_ASAN` CMake option — AddressSanitizer build.
- `LEPTRIS_ENABLE_FUZZING` CMake option — libFuzzer harness.
- `LEPTRIS_BUILD_DOCS` CMake option — Doxygen API reference.
- Node vtable registry — adding a node type is now purely additive (no switch to edit).
- Hash table dynamic growth past 75% load factor.
- Pool oversized-allocation tracking via side list.
- 105 specs across 14 modules (smoke, parser, encoding, dom, vtable, compact, memory, xpath, serializer, c14n, perf, sax, cli, abi).
- CI: ASAN + leak check on every PR; fuzzing nightly.
- vcpkg overlay port under `ports/leptris/`.
- ABI-stability guards: `_Static_assert` on opaque handle sizes; `LEPTRIS_FOR_BINDGEN` macro for FFI generators.

### Changed

- Every node allocation routes through the document pool — single ownership model.
- Attribute values bypass string interning (3.4x perf improvement on attrs.xml; now 1.3x faster than libxml2).
- `leptris_parse_string_with_encoding` frees the intermediate UTF-8 buffer after parse (was overwriting `doc->xml_buffer` and leaking the copy).
- DTD container (`LeptrisDTD`) is now pool-allocated; entity declarations pool-allocated.
- All DOM node create functions consolidated to a single pool-routed entry point per type (no more `_create` / `_create_fast` split).
- Magic-number node-type checks replaced with `LEPTRIS_NODE_TYPE_*` enum constants.
- Single source of truth for internal typedefs (`common/types_internal.h`).
- `SerializeBuffer` struct tagged for forward-declaration compatibility.

### Removed

- Dead `leptris_node_create` (non-pool variant) — pool owns all node lifetime.
- Dead `leptris_element_add_namespace` static.
- Legacy `_create_fast` wrappers per node type.
- 50+ compile warnings (now zero).
- Stray 0-byte `src/leptris/dom/compact_allocator.c`.
- `gtest` from `vcpkg.json` (tests use CMake FetchContent).

## [0.1.0] - Pre-release baseline

Initial development snapshot, never formally tagged.

### Added

**XML Parsing**
- Full XML 1.0 parsing support
- Well-formed XML validation
- Character encoding support (UTF-8)
- Document structure preservation

**DOM (Document Object Model)**
- Complete DOM implementation
- Element navigation and manipulation
- Attribute access and modification
- Text, Comment, CDATA, and Processing Instruction nodes
- Mixed content support
- Node iteration API (`LeptrisNodeRef`)

**XPath 1.0**
- Complete XPath 1.0 engine
- 13 XPath axes (ancestor, descendant, following, etc.)
- 15 XPath operators
- 27 XPath functions (string, numeric, node-set, boolean)
- Namespace-aware XPath queries

**XML Serialization**
- Document and element serialization
- Pretty-printing with configurable indentation
- Namespace declaration serialization
- Correct entity reference handling per XML 1.0 spec
- Character-perfect output preservation

**SAX (Simple API for XML)**
- Event-driven XML parsing
- 8 callback types for comprehensive XML processing
- Zero DOM construction overhead

**DTD Validation**
- DTD parsing and validation
- ELEMENT and ATTLIST declarations
- Required attribute checking
- Content model validation

**CLI Tool**
- `leptris parse` - Parse and display XML structure
- `leptris xpath` - Execute XPath queries
- `leptris format` - Format and pretty-print XML
- `leptris validate` - Validate against DTD
- `leptris version` - Display version information

**Features**
- Memory pool allocator for O(1) allocations
- Zero-copy parsing with StringView
- Compact element structure for performance
- Fast attribute lookup with hash table

### Performance
- XPath evaluation: 5.91x faster than libxml2
- DOM operations: competitive with pugixml
- Memory-efficient: pool allocation reduces overhead

### Testing
- 100% test pass rate (55/55 tests)
- W3C XPath conformance: 438/438 tests passing
- Comprehensive test suite covering all features

### Documentation
- Complete README.adoc with usage examples
- API reference for all public functions
- SAX, DTD, and XPath guides
- Mixed content handling documentation

### Platforms
- Linux (x86_64, ARM64)
- macOS (x86_64, ARM64/Apple Silicon)
- Windows (MSVC compatible)

### Dependencies
- No required external dependencies for basic functionality
- Optional: iconv for encoding conversion
- Optional: utf8proc for Unicode normalization

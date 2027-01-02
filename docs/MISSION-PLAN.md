# The Mission Plan

How the mission — *replace the libxml2 era with a clean-room,
dependency-free XML stack that is simultaneously more conformant and
faster than the incumbents, delivered natively to every language it
reaches* — is fully achieved.

"Fully achieved" is not a feeling. The mission decomposes into four
falsifiable gates. Each gate has a measurement command whose output is
the verdict. Every number below is **last-known (date)** — this file is
the single source of truth for measured numbers (issue #2049) and was
re-baselined **2026-12-18 at v1.10.2** (deep audit; supersedes the
2026-10-21 baseline); v1.10.3 refresh 2026-12-19 (#2375 and
leptris-py#424 closed). **Re-baselined again 2026-12-30 at main
83eccd34 (the v1.10.28 source tree, issue #2492)** after the #2474/#2478/#2484/#2487/
#2490 wave and the 1.10.20-1.10.27 trains — every Gate B row below is
the 2026-12-30 measurement unless it says "2026-12-18 record". The line
is **v1.10.32** (2026-12-31); the v1.10.29–1.10.32 rides, manifests
and post-baseline binding artifacts are in the scoreboard and Gate B
table.

**2027 roadmap wave (2027-01-01, post-v1.10.32 main).** The #2616 roadmap
landed its first wave on main: QT4 4.0 lane slices 1–3 (qt4tests harness
+ XPath 4.0 otherwise/string templates/GNode comparisons, literals/braced
if/brace map/mapping arrow `=!>`/focus functions `fn{}`/pipeline `->`,
17 F&O 4.0 functions + 17 vendored `fn/*` sets — PRs #2618, #2632,
#2637); the structural index mode + simdxml benchmark harness (PRs
#2619, #2621); C14N 1.1 + XInclude 1.1 (PR #2631); `LEPTRIS_PARSE_STRICT_WF`
(PR #2627); the DROP_WS_TEXT areBlanks fix (PR #2628); the XSD 1.1
23-case disposition ledger (PR #2626); the serializer HTML URI-attribute
overflow fix (PR #2623); batch subtree/tree construction (PR #2636); and
the CRA-ready release-evidence set — CycloneDX SBOM workflow, SECURITY/
SUPPORT/support policy, reproducible-build script, build-provenance +
SBOM attestations and a gating reproducible-build CI job (PRs #2624,
#2635, site #309, binding CRA PRs). The binding repos also merged the
element_children fast lane (leptris-ruby#851), small-document fixed-cost
fast lanes (leptris-ruby#853), the batch-construction face
(leptris-ruby#854) and the enforced surface-parity gate
(leptris-ruby#850 / leptris-py#477 / leptris-rs#199 / leptris-ts#170).


---

## Gate A — Conformance: no suite red anywhere

A feature isn't done until the suite says so. Conformance is the moat:
it is the one axis where "clean-room" must prove it gave up nothing to
libxml2.

| # | Suite | Exit | Last known (2026-12-18) |
|---|---|---|---|
| A1 | W3C XPath 1.0 | 438/438 pinned in CI | **done** — 438/438 |
| A2 | libxslt (XSLT 1.0) | 205/205 pinned (Linux-authoritative; macOS skips bug-169 iconv-encoding) | **done** — 204 pass + 1 macOS skip |
| A3 | XsltFull | 27/27 + full suite green; XSLT gate (v1.10.0) stays met | **done** — gate MET (#1761) |
| A4 | QT3 / XQuery 3.1 | 0 unexplained pins; every pin has a recorded disposition | **done** — 1723 pins, 62/62 DUCET + 59/59 no-utf8proc green |
| A5 | WHATWG/html5lib (#659) | 0 reds on BOTH gates — tree and error-verdict | **closed 2026-10-21** — tree 1555/1555; verdict 1555/1555 (PR #1803) |
| A6 | XSD conformance | pinned manifest green; full W3C suite measured | **manifest 2211/2211** (test/xsd/xsd11-cases/MANIFEST.tsv, pinned in CI). Full W3C XSD 1.1 via lutaml-xsd: **26248/26271 = 99.91%** — remaining 23 contested cases **dispositioned**: 18 conforming regex category escapes (W3C bug 4113), 3 Unicode-version-split harness reads, 1 gMonth intentional divergence (#1936 dual `--MM`/`--MM--`), 1 suite-metadata copy bug (`sg-abstract-upa2`) — ledger `docs/XSD11-DISPOSITIONS.md` + `test/xsd/xsd11-cases/W3C-FULL-DISPOSITIONS.tsv` (#2614, PR #2626); `test_xsd11_conformance` 2211/2211. 1.0: 24960/24987 |
| A7 | DTD phase 8 (TODO 91) | ENTITY/ENTITIES attribute resolution, parameter entities, choice-model backtracking | **done** — both halves shipped (bd21acc6/9d3b3a0e + group-alternative walker) |
| A8 | XInclude 1.0 + 1.1 (TODO 92) | spec-complete | **closed 2026-10-22** — parse="xml" splice + depth-guard fallback (PR #1815); xpointer REC-conformant (PR #1820); windows nesting fix (#1822). **XInclude 1.1 shipped 2027-01-01** (PR #2631): `fragid` (XPointer; RFC 5147 `line=`/`char=` + `;length` integrity for `parse="text"`), `set-xml-id`, `accept`/`accept-language` validation, §4.3 `xila:` attribute copying, `href` absent/empty resource error |
| A9 | RelaxNG / C14N / SAX | parity maintained, no reds | green (ctest 2946/2946 on 8ab179a3, 2026-12-17). **C14N 1.1 shipped 2027-01-01** (PR #2631): `xml:lang`/`xml:space` subset-apex inheritance, `xml:base` join-URI fixup (§2.4), `xml:id` non-inheritance, subset-apex in-scope namespace declarations; `test_c14n` 78/78 |
| A10 | QT4 4.0 (QT4CG drafts, #2612) | qt4tests harness + adopted cases, no red | **in progress (slices 1–49)**: qt4tests harness pinned (`test/qt4`, #2618); XPath 4.0 `otherwise`/string templates/`is-not`/`precedes`/`follows`, numeric literals/braced `if`/brace map/`=!>`/focus functions `fn{}`/pipeline `->`, keyword args/partial apply/EQName/`for member`/`for key-value`, P3 enum/record/choice types, `fn:element-to-map`(+plan), method-call `=?>` (slice 23), FLWOR `count`/`trace` clauses (slice 24), F&O 4.0 dateTime-record family (`parts-of-dateTime`/`build-dateTime`/`atomic-equal`) + `but with` (slice 25), F&O 4.0 CSV family `fn:parse-csv`/`fn:csv-to-xml`/`fn:csv-doc` + `array:join`/`array:subarray` (slice 26), XPath 4.0 ternary conditional `?? !!` (`prod/TernaryConditionalExpr`) + F&O 4.0 map function family (`map:build`/`map:empty`/`map:entries`/`map:filter`/`map:find`/`map:items` + `map:keys`/`map:size`/`map:remove` hardening, slice 27), XQuery `declare [default] decimal-format` declarations + F&O 4.0 `fn:format-number` properties (`prod/DecimalFormatDecl`, slice 28), XQuery 4.0 destructuring `let` bindings (`$()`/`$[]`/`${}` with `as` types) + let-clause type enforcement + the no-space `:=` spelling (`prod/LetClause`, slice 29), F&O 4.0 map family sets `map/contains`/`map/entry`/`map/for-each`/`map/get`/`map/merge`/`map/put` (slice 30), and `fn:map-to-element` (§14.6.15 inverse of `fn:element-to-map`, 233/233) + QName map-value dual carrier, `fn:serialize` XML node output, expanded-name `fn:deep-equal`, `fn:parse-json` null→empty-sequence, `fn:array:build` (slice 31), and the F&O 4.0 array utility family — 25 `array/` sets (`append`/`build`/`empty`/`filter`/`flatten`/`fold-left`/`fold-right`/`foot`/`for-each`/`for-each-pair`/`get`/`head`/`index-of`/`index-where`/`insert-before`/`items`/`join`/`put`/`remove`/`reverse`/`size`/`split`/`subarray`/`tail`/`trunk`) with pointer-carrier node identity, callback arity/sequence handling, array lookup bounds, FLWOR carrier preservation, focus zero-argument constructors, XQuery `union` keyword and strict string-argument checks (slice 32), and `fn:element-to-map-plan` (§14.6.13, 23/23) + `fn:every`/`fn:some`/`fn:expanded-QName`, nested `XPATH_OP_GROUP` group-by FLWOR, closure/function-item document-pointer and self-contained attribute argument carriers, `castable as xs:numeric` lexical validation, and synthetic-attribute `node-name()` (slice 33), and `fn/every`/`fn/some` (33/33 each) + `name()`/`local-name()`/`namespace-uri()` `node()?` argument type enforcement and internal `LEPTRIS_NODE_TEXT` carrier preservation in nested `group by` (slice 34), and `array:slice` (§15.2.24, 91/91) with shared fn:slice bounds resolution and single-member-array integer coercion (slice 35), and small F&O 4.0 fn sets `fn/collation-available`/`fn/days-in-month`/`fn/default-collation`/`fn/duration-to-seconds`/`fn/expanded-QName`/`fn/false`/`fn/head`/`fn/identity`/`fn/seconds`/`fn/tail`/`fn/true` with typed-argument evaluation, dateTime subtraction, F&O 4.0 `fn:sort` argument order + typed numeric keys, raw-item `fn:head` node identity, and `function() as R` arity tests (slice 36), and the core F&O function sets batch — component date/time/duration extractors (27 sets: date/gYearMonth/gMonth/gMonthDay/gDay forms, duration normalization, `fn/minutes-from-duration`/`fn/months-from-duration`/`fn/years-from-duration`), `fn/lower-case`, `fn/encode-for-uri`, `fn/escape-html-uri`, `fn/codepoint-equal`, `fn/current-date`/`time`/`dateTime` (time subtraction + `xs:date`/`xs:time` dateTime projection), `fn/contains-token` (3-arg collation), `fn/ends-with`, `fn/string-join` (slice 37; 27 sets / 846 adopted), and small `op/`/`prod/` sets (`anyURI`/`string` comparisons, `prod/KeywordArguments`, `prod/LambdaExpr`, `prod/ParenthesizedExpr`, slice 38; 9 sets / 99 adopted), and F&O 4.0 `fn:type-of` (node/atomic/map/array/function/sequence type strings, `xs:long` atomic stamp, `namespace-uri()` `xs:anyURI`, `data()` untypedAtomic marking in XPath 4.0 mode; slice 39; 29 adopted), and the F&O QName/function sets batch — `fn:parse-QName`, `fn:QName`/`xs:QName` validation, `local-name`/`prefix`/`namespace-uri-from-QName` canonical-carrier accessors, `fn:function-arity` validation/overflow guard, named-ref arity checks + EQName refs, inline environment prolog support (slice 40; 7 sets / 137 adopted), and the core F&O 4.0 function sets batch — `fn/upper-case` (full Unicode SpecialCasing expansions, 29/29), `op/QName-equal` (38 run; XPath 4.0 `xs:QName`-vs-non-QName `XPTY0004`), `prod/OptionDecl` (XQuery `declare option`), `fn/empty`/`fn/exists`/`fn/zero-or-one`/`fn/one-or-more`/`fn/exactly-one`/`fn/insert-before`/`fn/translate`/`fn/starts-with`, with `fn:boolean` `FORG0006` on a multi-item atomic sequence and node-identity-preserving `fn:reverse`/`fn:unordered`, and the Final_Sigma-aware unicode-case-insensitive collation key (slice 41; 11 sets / 515 adopted), and the date/time accessor + sum batch — `fn/timezone-from-dateTime`/`fn/timezone-from-date`/`fn/hours-from-dateTime`/`fn/minutes-from-dateTime`/`fn/seconds-from-dateTime` (F&O 4.0 component timezone extraction, empty-sequence time components, `adjust-*-to-timezone` offset/FODT0003), `fn/string-to-codepoints`, `fn/iri-to-uri`, `fn:sum` (XPath 4.0 FORG0006 on non-numeric/mixed-duration items + exact decimal accumulation; slice 42; 8 sets / 496 adopted), and the sequence/aggregate/boolean function batch — `fn/round-half-to-even` (strict numeric/precision `XPTY0004`, numeric-subtype preservation, infinite-scale negative precision -> 0), `fn/error` (`fn(...)` typed function tests, non-empty signatures, nested arity counting, `function-lookup` for `fn:error`), `fn/count` (lazy arithmetic count over ranges/sequences), and `fn/boolean` (F&O `FORG0006` EBV type rules; JNodes cases named-excluded; slice 43; 4 sets / 708 adopted), and the timezone/name/QName/unordered batch — `fn/adjust-date-to-timezone` (40/41 run; cbcl-004 named-excluded), `fn/adjust-time-to-timezone` (42/42), `fn/implicit-timezone` (25/25), `fn/name` (36/36; PI target + absent-context `XPDY0002`), `fn/resolve-QName` (32/32; empty sequence, `FOCA0002`, `FONS0004`), `fn/unordered` (40/40), with harness `empty` environment absent-focus support adopting one more LetClause case (slice 44; 6 sets / 215 adopted), and the date/duration operator, bang/unordered and environment-variable batch — `op/bang` (19/19), `op/divide-yearMonthDuration-by-yearMonthDuration` (25/25; Unicode `÷` and `FOAR0001`), `op/subtract-yearMonthDuration-from-dateTime`/`op/subtract-dayTimeDuration-from-date`/`op/add-yearMonthDuration-to-date` (duration-minus-date `XPTY0004`, 3 expanded-year cbcl named-excludes), `prod/UnorderedExpr` (16 run), `fn/environment-variable` (10/12 run; strict string arg, unset variable empty sequence), `fn/available-environment-variables` (11/11; harness QTTEST env vars) (slice 45; 8 sets / 153 adopted), and the F&O 4.0 math function family + xs type-kind sets — 18 `math/` sets (`acos`/`asin`/`atan`/`atan2`/`cos`/`cosh`/`e`/`exp`/`exp10`/`log`/`log10`/`pi`/`pow`/`sin`/`sinh`/`sqrt`/`tan`/`tanh`, 181/181; `math:sinh`/`cosh`/`tanh` registered, `math:pow(())` empty sequence, `function-lookup` math namespace, XPath 4.0 QName literals `#math:e`/`#local`/`#Q{uri}local`) and `xs/anyAtomicType`/`xs/notation` (slice 46; 20 sets / 185 adopted), and the xs:hexBinary / xs:base64Binary comparison sets — `op/hexBinary-equal` (36), `op/hexBinary-less-than` (31), `op/hexBinary-greater-than` (31), `op/base64Binary-equal` (39), `op/base64Binary-less-than` (36), `op/base64Binary-greater-than` (35) with octet value comparison, cross-family equality/ordering (PR2168), `XPTY0004` string-vs-binary, `xs:untypedAtomic` cast to the binary family, canonical binary lexicals, binary family casts, binary `deep-equal`/`distinct-values`/`atomic-equal`/`min`/`max`/`sort`/`order by`, and `instance of` binary/QName typed carriers (slice 47; 6 sets / 208 adopted), and the context-item / conditional / ordering-mode / curly-array sets — `prod/ContextItemExpr` (45), `prod/IfExpr` (43/44; `reject-proposed-ternary-operator` named-excluded), `prod/OrderingModeDecl` (27/29; 2 named-excluded), `prod/CurlyArrayConstructor` (5), with `xs:boolean()` typed-carrier casting, `if` condition `FORG0006`, duplicate `declare ordering` `XQST0065`, and typed `instance of array(T)` through the XQuery 4.0 type matcher (slice 48; 4 sets / 120 adopted), and the direct-constructor/axis-step batch — `prod/ReturnClause` (21/21; element constructors hoist attribute nodes from path steps), `prod/OptionDecl.serialization` (32/40 run; serialization option static checks `XQST0109`/`XQST0110`, predeclared `output` prefix), `prod/AxisStep.unabbr` (25/26), `prod/AxisStep.following` (25/27), `prod/AxisStep.preceding-sibling` (27/29), `prod/AxisStep.following-sibling` (31/34), with atomic-context axis step `XPTY0004` (PR2627), `fn:namespace-uri()` `XPDY0002`/`XPTY0004`, and harness `normalize-space` support (slice 49; 6 sets / 161 adopted). **`test_qt4` 240 sets / 8082 vendored cases / 7652 adopted / 212 named-excluded / 218 other-skipped / 0 red**; `test_xpath40` 99/99; `test_xpath` 121/121; `test_xquery` 77/77; `test_xslt` 246/246; `test_libxslt_suite` 203 pass + 2 skip. P4 XQuery 4.0 further cases and P5 XSLT 4.0 pending; remaining gaps named record/item type declarations, `fn:jtree`/`fn:jvalue`, `fn:matching-segments`, `fn:function-annotations`, `fn:serialize` options, `prod/SequenceType`/`ForClause`, the `array/sort*` / `array/members` sets, and the large `fn/serialize` / `fn/deep-equal` / `fn/parse-json` suites |
| A11 | Strict XML 1.0/1.1 + Namespaces validation (#2607) | C-side well-formedness mode | **slice 1 shipped** (PR #2627): `LEPTRIS_PARSE_STRICT_WF` flag — XML 1.0 Char, Name/QName, Namespaces 1.0 (unbound prefixes, reserved declarations, duplicate expanded-name attrs), undeclared entity refs; `test_strict_ns` 21/21. **Slice 2**: XML 1.1 restricted-char literal vs character-reference rules (`version="1.1"`), namespace attribute-value normalization (char refs / internal entities / literal whitespace) before reserved-URI and duplicate-expanded-name tests, `recover` option-struct bypass for STRICT_WF; binding exposure (leptris-ruby `strict_wf:` / `ParseOptions.strict_wf`, leptris-py `strict_wf=True`); `test_strict_ns` 28/28, `test_parser` 127/127, `test_dom` 149/149. **Slice 3**: XML 1.1 prefix undeclaration (`xmlns:p=""` shadows the outer binding under `version="1.1"`; XML 1.0 still rejects), XML 1.1 NEL/LS line-end normalization in namespace values, binding exposure in leptris-ts (`load(xml, { strictWf: true })`) and leptris-rs (`parse_flags::STRICT_WF`); `test_strict_ns` 32/32. **Slice 4**: DTD/entity WFCs — unparsed-entity references (content/attr/default/entity value, direct and indirect, char-ref-composed), external entity references in attribute values (start tags + ATTLIST defaults), No `<` in attribute values via decoded replacement text (incl. `&#60;` vs `&#38;#60;`), Entity Declared completeness (standalone="yes" with external subset, ATTLIST default declaration-before-reference, entity-value undeclared refs), parameter entity reference declaration precedence, declaration-time recursive entity rejection (char-ref-composed refs included), §4.6 predefined entity redeclaration forms, duplicate/misplaced DOCTYPE; validity constraints (root element type, NDATA notation declared, NOTATION attributes) explicitly stay with the DTD validator; `test_strict_ns` 46/46, `test_parser` 128/128, `test_dom` 152/152, `test_xsd11_conformance` 2211/2211, `test_xslt` 240/240. **Slice 5** (PR #2735): entity replacement text + DTD literals — internal general entities referenced in content validated as content in the namespace scope of the reference point (outer bindings inherited, declarations inside the replacement scoped to it, nested and character-reference-composed markup expanded recursively; QName, unbound prefixes, reserved declarations, XML 1.1 undeclaration and duplicate expanded-name attrs all enforced; attr WFCs No External Entity References / No `<` in replacement markup); WFC Legal Character for character references formed in decoded replacement text (content/attr) and in EntityValue / ATTLIST-default literals (general, parameter, duplicate declarations), with malformed / non-Name refs and uppercase-`X` hex prefixes rejected; recursive §3.3.3 namespace-value normalization through replacement text (nested/char-ref-composed entities, literal-vs-reference whitespace, XML 1.1 literal NEL/LS vs char refs); XML 1.1 restricted char refs accepted in DTD literals (parser DTD syntax reference checks now version-aware, `dp_dtd_reference`); `test_strict_ns` 62/62, `test_parser` 128/128, `test_dom` 152/152, `test_dtd` 57/57, `test_entity_limits` 17/17, `test_entity_refs` 4/4, `test_ns_decl_entity_value` 6/6, `test_xpath` 121/121. Pending: moxml StrictWF retirement |

**Working rule (proven across A1–A3):** suite-driven fixes only —
read the failing case, name the root cause, red-first spec, fix,
re-run the whole suite. The recurring root causes are already
documented (RTF binding, foreign-doc patterns, §3.4 ordering,
xmlXPathFormatNumber, define-body sibling lists, carrier-by-pointer).
Every engine fix lands with its regression spec before the next case
is opened.

**Exit:** `scripts/validate.sh` green + each suite's command in
`VALIDATION.md` green + zero pins without a disposition file. **MET.**

---

## Gate B — Performance: no published row trails

The scoreboard is published pairs — CPU-time medians, interleaved reps,
fresh build dirs, identical `CMAKE_BUILD_TYPE` on both sides. The
discipline *is* the result; phantom wins come from stale build dirs, so
the harness protocol is part of the gate.

Last-known **re-baseline 2026-12-30, main commit 83eccd34 (the v1.10.28
source tree: v1.10.27 + the #2563 test-build fix), issue #2492**. The host was under foreign load
(load average 100-240 on 10 cores), so every row below is **process CPU
time** (`CLOCK_PROCESS_CPUTIME_ID`), min of interleaved reps; the
`bench_matrix` rows are min of 3 runs x 120 iterations (wall-clock
harness, min-of-120 — reproducible run to run within 1%). Apple M1 Max
(arm64, macOS 14.1.1), Release + LTO; pugixml 1.16 (Homebrew; CI pins
1.14), libxml2 2.9.13 (SDK), libxslt 1.1.35 (SDK) / 1.1.43 (in-process
via lxml 6.0.2).

| Row | Bar | Last known (2026-12-30) |
|---|---|---|
| DOM parse (~10 KB medium, `bench_dom_leptris` vs `bench_dom_libxml2`) vs libxml2 | ahead | **9.10x** — 4.50 vs 40.94 µs CPU (min of 5 interleaved reps) |
| Tree traversal (`bench_dom_*` Tree Traversal) vs libxml2 | ahead | **1.10x** — 0.72 vs 0.79 µs CPU (#2571: `child_count == 0` leaf fast path + one-branch sibling skip; was 0.76 vs 0.79 / 1.04x; alignment-controlled probe mod/base 0.82–0.95 across 4 loop alignments; ceiling: direct name pointer / next-element-sibling edge need a 36 B element-layout change) |
| Attribute access (100x) vs libxml2 | ahead | **3.18x** — 0.85 vs 2.70 µs CPU |
| Text extraction (100x) vs libxml2 | ahead | **10.90x** — 0.63 vs 6.87 µs CPU |
| XPath 1.0 lanes (`bench_xpath_*`) vs libxml2 | ahead | **6.96–39.50x** — simple 0.42 vs 3.97, predicate 0.34 vs 13.43, count 0.40 vs 3.19, complex 2.06 vs 14.69, union 0.55 vs 3.83 µs CPU |
| SAX (`bench_sax_*`) vs libxml2 | ahead | **2.29–3.80x** — small 1.70 vs 6.46, medium 6.78 vs 15.52 µs CPU |
| `bench_matrix` DOM parse vs pugixml / libxml2 | ahead | text-heavy-2MB **131.5 vs 655 (4.98x) / 1008 (7.67x)** (2026-12-30 #2567 follow-up; was 311 vs 520 / 934); attr-heavy-5k **327.3 vs 401.8 (1.23x) / 7978.8 (24.4x)**; pretty-ws-1MB **1423.7 vs 2330.7 (1.64x) / 23647.6 (16.6x)**; catalog-5000 **276.0 vs 341.0 (1.24x) / 3639.5 (13.2x)** µs |
| `bench_matrix` SAX vs libxml2 | ahead | **2.46–10.03x** — text-heavy 86.0 vs 863.0; attr-heavy 820.0 vs 2334.0 (2.85x, #2568); pretty-ws 2076.0 vs 5986.0 (2.88x); catalog 471.0 vs 1160.0 (2.46x, #2568) µs |
| `bench_matrix` serialize vs pugixml / libxml2 | ahead | attr 336.2 vs 646.9 (1.92x) / 2541.4 (7.56x); text 197.2 vs 540.5 (2.74x) / 2663.1 (13.5x); escape 131.4 vs 330.7 (2.52x) / 802.1 (6.10x); ns 263.4 vs 514.2 (1.95x) / 2618.4 (9.94x); pretty 177.0 vs 316.1 (1.79x) / 1362.4 (7.70x) µs (#2569: paired CPU A/B mod/base attr 0.942, text 0.675, escape 0.994, ns 0.920, pretty 1.006; small-doc indent=2 penalty 1.95x → 1.33–1.48x) |
| `bench_matrix` mutation vs pugixml / libxml2 | ahead | append-10k **66.7 vs 117.4 (1.76x)** / 536.6 (8.05x) (#2570 re-probe; was 99.1); set-attr-2k 17.0 vs 36.5 (2.15x) / 8839.7 (520x); append-10k two-call **76.9** (leptris only; was 86.0) µs |
| `bench_matrix` XPath vs pugixml / libxml2 | ahead | q0 `//item[@cat='c3']` 5.0 vs 189.0 (37.8x) / 1685.0 (337x) (fixed query, #2574 — 500 matches); q1 `count(//item)` 0.6 vs 117.7 (196x) / 181.2 (302x); q2 `//item[price > 50.00]` 137.0 vs 377.6 (2.76x) / 2355.9 (17.2x) µs |
| append vs pugixml (`bench_append_attr_pugixml` twin, CPU) | ahead | **2.11x** — 7.76 vs 16.4 ns/child (append-uniq **1.32x**: 14.68 vs 19.4; #2570 re-probe: append 8.77 → 7.76, uniq 13.98 → 14.68 ceiling recorded) |
| mutation cycle vs pugixml (`bench_append_attr_pugixml` twin, CPU) | ahead | **1.58x** — 7.90 vs 12.48 ns/child (#2570 re-probe; was 8.97) |
| attr-dense parse+read vs pugixml (`bench_append_attr_pugixml` twin, CPU) | parity | **1.00x** — 1226.3 vs 1230.7 ns/doc (min of 5 reps of 20k docs; LTO) |
| XSLT scorecard (`bench_xslt_*` CPU vs lxml 6.0.2 / libxslt 1.1.43 CPU, best of 9) | ahead | dispatch **0.90 vs 2.91 ms (3.23x)**; dispatch-heavy **1.27 vs 3.23 ms (2.54x)**; predicate dispatch **1.33 vs 34.02 ms (25.6x)**; value-of x50k **0.94 vs 9.12 ms (9.69x)**; transform-predicate-fan **26.1 vs 217.6 µs (8.32x)**; subtree copy **0.025 vs 0.100 ms/copy (4.00x)** (#2572 re-probe) |
| serialbench-c xml legs (CPU-time twin of the serialbench-c ops, min of 5 interleaved reps) | ahead | parsing medium **0.196 ms** vs libxml2 2.057 (10.5x) / pugixml 0.311 (1.59x), large **2.594** vs 31.52 (12.15x) / 5.917 (2.28x) (2026-12-30 #2567 follow-up; was 3.727); generation medium **0.400** vs libxml2 3.14 (7.8x) / pugixml 0.675 (1.69x), large **6.836** vs 46.88 (6.9x) / 11.687 (1.71x); xpath medium **0.562** vs libxml2 3.17 (5.64x) / pugixml 0.812 (1.45x), large **8.494** vs 47.75 (5.62x) / 13.283 (1.56x) |
| serialbench-c small-doc levers (#2604) — XML parsing / generation / xpath / streaming | ahead | 281-byte `small.xml` (+ 306 KB / 4.38 MB regression check), CPU-time twin of the serialbench-c rows (3 warmups + min of 5 passes × 1000/3/1 iterations, interleaved base/mod process reps 5–7, M5 Max arm64, Release no-LTO both sides, `cmake -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DLEPTRIS_BUILD_CLI=OFF -DLEPTRIS_ENABLE_LTO=OFF`; harness `/tmp/sb-bench/sb_bench.cpp` mirrors `bench.c` + `bench_cpp.cpp` exactly, libxml2/pugixml unchanged <2% layout): **small** parse 209→**178 ns (1.17x; vs pugixml 213 = 1.20x)**, generation 333→**295 (1.13x; vs 412 = 1.40x)**, xpath 506→**368 (1.37x; vs 644 = 1.75x)**, streaming 253→**147 (1.72x)**; **medium** parse 119.3→**109.7 µs (1.09x)**, generation 235.3→**215.7 (1.09x)**, xpath 341.3→**252.3 (1.35x)**, streaming 190.7→**143.7 (1.33x)**; **large** parse 1631→**1605 µs (1.02x; min 1588→1579)**, generation 3179→**3010 (1.06x)**, xpath 4521→**3464 (1.31x)**, streaming 2560→**1889 (1.36x)**. Levers: SAX one-shot parser stack-resident + 16 inline frames with heap spill (100 KB malloc/free per `leptris_sax_parse`, ATTRS_INLINE unchanged), SWAR 8-byte text-run scan before SIMD, guarded frame/heap frees; XPath precomputed `VmNameTest` (length-first local-name compare — killed per-node `strchr`/`strcmp` in descendant/child walks), 4-slot TLS AST/BC memo with atomic pins (evicted entries never served; drained by `leptris_thread_cleanup`), inline standard-registry context fast path; page-loop unchecked intra-arena int32 edge encodes (gated on all endpoints inside the primary arena span — spilled parses fall back to classic), SWAR short-tail `copy_census_cr` (NEON + AVX2 + scalar), classic-lane per-element zero instead of whole-page `memset`, canonical `<?xml version="1.0" encoding="UTF-8"?>` head fast path; compact serializer SWAR 2–7 B clean-text tail + document-sized seed for parsed sub-KB docs |
| serialbench-c xslt leg (`transform.xsl`, compile+apply; 10/3/1 iterations per sample) | ahead | small **0.149 vs libxslt 0.421 ms (2.83x)**; medium **3.297 vs 11.647 ms (3.53x)**; large **16.609 vs 60.022 ms (3.61x)** (#2572 re-probe; was 0.220 / 3.722 / 17.474) |
| serialbench-c xslt30 (`transform30.xsl`, leptris parse+compile+apply; libxslt 1.1.x cannot run XSLT 3.0) | record | small **0.233 ms**, medium **6.597 ms**, large **27.491 ms** (was 0.290 / 7.97 / 32.4 before #2572; large was 8800 ms before #2475/#2490) |
| binding rows (ruby / py / ts) | ahead | 2026-12-30 CI artifacts, all registry-published campaigns: **ruby 1.10.27.0** (run 52695774817, nokogiri 1.20.0, x86_64-linux Ruby 3.4.13): all 9 rows win — parse-small 6.52 vs 14.35 µs (2.20x), parse-medium 14.29 vs 207.4 (14.51x), traverse 288.1 vs 486.97 (1.69x), serialize 13.68 vs 79.24 (5.79x), xpath 3.27–16.69x; **python 1.10.28.0** (site `xml-python-2026-12-30`, ubuntu-latest Python 3.15.3): parse-small 1.43 vs 6.48 lxml (4.53x), parse-medium 13.75 vs 110.05 (8.0x), traversal 2.85 vs 23.23 (8.15x), serialize 7.69 vs 51.40 (6.68x), xpath 2.07–13.75x, c14n 37.69 vs 76.39 (2.03x), html parse 62.12 vs 183.81 (2.96x) — every row win, also ahead of ElementTree/minidom on every row they support; **ts 0.1.137 on libleptris 1.10.30** (run 52789396136, site `xml-ts-2026-12-30`, Node 22.24.0): parse 2.82–171.07 µs vs fast-xml-parser (13.79–19.99x) and libxmljs (1.30–9.99x), serialize 31.95 µs (10.24x / 1.26x), walk+read 58.6 vs 273.73 libxmljs (4.67x) but **0.24x vs fast-xml-parser** (plain JS objects vs DOM wrapper — structural loss recorded in the table and frontier), xpath 16.37x `//book`, 24.32x `@id`, 34.25x union, 1.09x parity `//book[price > 50]` (`count(//book)` 1.36 µs; no comparator) |
| shape-fair parse (`bench_parse_ab`) vs pugixml | ahead | 2026-12-18 CI record (not re-measured 2026-12-30: wall-clock harness unusable under the 2026-12-30 host load) — attr 713.6/662.7/448.9 vs 388.3/330.6/326.3 MB/s; text 2429.1/2347.3/1488.1 vs 1603.3/1584.1/592.8 MB/s |
| pipeline shapes vs libxml2 / pugixml | ahead / parity | 2026-12-18 CI record — leptris/libxml2 0.130–0.289; pugixml metanorma 0.667, feed 0.620, extract 0.968 parity, config-validation 0.760 ahead (v1.10.3, #2380) |
| structural index mode vs simdxml harness (`benchmarks/simdxml`, `index` mode; PRs #2619, #2621, #2736 + phases 10–12) | ≥ 16 B/tag index; beat simdxml targets | **2027-01-02 M5 Max, phases 10–11 (phase 10 Release + thin LTO, shared host load ~7–18; phase 11 Release, LTO off)**: index **16.00 B/tag** core (`_Static_assert`). Phase-10 single-thread (base = origin/main, interleaved): pubmed_like_195mb copy 64.0 / borrow 60.8 ms, dblp_like_256mb copy 115.8 / borrow 111.6 ms, attrheavy_1mb borrow 0.320 ms, tiger 19.4 µs, patent_1mb borrow 0.119 ms. **Parallel phase 10 (pre-scan-free fragment chunks + inherited-stack parallel merge)**: pubmed 195 MB 4-thread wall **20.6 ms** (borrow 18.6, 8T 12.5, 2T 36.5) vs 73.3 old / 64.0 single; dblp 256 MB 4T **37.8 ms** (borrow 35.4, 8T 22.4) vs 143.7 old / 115.8 single; attrheavy_10mb 4T 1.46 ms (8T 0.91, single 3.38); attrheavy_1mb 4T **0.204 ms** (borrow 0.195, ≤210 µs target). Query e2e unchanged: pubmed `//MeshHeading` 67.0 ms, `count` stream 49.0 ms; dblp `//article` 123.8 ms, stream count 84.7 ms; attrheavy_10mb `//record` 3.38 ms. **4.03 GB synthetic DBLP (phase 10, mmap borrow, warm cache)**: `//article` e2e single 2.22–2.32 s, 4T **0.79–0.83 s**; `count(//article)` stream 1.75 s / 4T index 0.71 s. **Phase 11 segmented > 4 GiB (canonical 256 MiB segments, segment-relative uint32 offsets + ~2.0 B/tag side bytes, direct-write single-thread append scan, one-part-per-segment parallel merge, 64-bit offset accessors, stream wide twin)**: narrow path neutral (interleaved A/B ±~1–2 % noise; stream count pubmed 0.0 % / dblp −0.9 %). **5.1 GB synthetic DBLP (5,100,278,905 B, 158.97M tags, 15.14M `<article>`, mmap borrow, warm cache)**: `//article` e2e single **2.84–2.93 s** (min 2.69; fresh parse 2.60 s, 10.6 GB RSS, 6.32 GB index) and 4T **0.95–1.12 s** (parse 0.88–1.02 s, 17.1 GB RSS); `count(//article)` stream 1.89–2.01 s (min 1.69), single index 2.72–2.81 s, 4T 0.90–1.49 s (clean 0.90, min 0.83) — all under the ≤3.1 s target. Segmented total tables 38.6 B/tag (16 B/tag core unchanged + ~2.0 B/tag side). Sparse tests: 4,294,967,041-byte boundary, 5.1 GB >2^32 offsets, ambiguous-boundary retry, >255-segment rejection; `test_index` 37/37. **Phase 12 (2027-01-02, Release LTO off, interleaved base origin/main `014f3c75`, 5 cycles)**: uniform 16-byte attribute-row path (+ 2-char `="` template, register-word quote confirm, long-value `idx_scan_quoted` continuation) → attrheavy_1mb **0.133 ms borrow / 0.149 copy** (7.5 / 6.7 GB/s; **−55.9 % / −52.7 %**, well under the ≤210 µs / 4.7 GB/s target; attrheavy_10mb 1.386 ms borrow, −54.1 %), tiger_69kb **16.6 µs borrow / 17.9 copy** (−9.7 % / −9.5 %, under ≤19 µs), patent 0.113 ms borrow (−0.3 %), textheavy neutral, pubmed 195 MB 58.53 ms borrow / 4T wall 16.80 ms (+1.6 % / −0.4 %), dblp 256 MB 101.81 ms borrow / 4T wall 33.66 ms (−1.9 % / −1.1 %). Parallel peak RSS on 5.1 GB: mmap-backed part tables + chunked `munmap` of consumed source prefixes for inputs ≥ 1 GiB → 4T **10.48 GiB (11.25 GB)** vs 15.87 GiB (17.04 GB) base (**−34 %**, ≈ input + 1× tables); single direct path unchanged 9.89 GiB (10.62 GB). 5.1 GB `//article` bigquery (rounds 1): single **2.60–2.63 s**, 4T **1.03–1.11 s** (base 2.70–2.75 / 1.01–1.04 s), all ≤3.1 s, `nodeset:15135666`. `test_index` **40/40**, parser 128/128, abi 18/18, xpath 121/121, `CliXpath.*` 12/12; arm64/x86_64/x86_64-mavx2 + ASAN compile warning-clean. Remaining: real 5.1 GB DBLP + M4/x86_64 AVX2 hardware timing (cross-compile only), medium (<1 GiB) parallel RSS still malloc 2× by design (page reuse), direct-write parallel merge, CLI mmap row |
| zero-copy text (#2053) | adopt if it wins any row | **adopted 2026-11-16** — borrowed beats forced-copy: parse 2.66x, walk+read 2.39x |
| site standing frontier | ≥ 1.00x | refreshed 2026-12-30 (#2492 + the #2567–#2577 campaigns): the C C14N/DOM/SAX/serialize/mutation/XSLT campaigns have no loss row — every published C row is ahead or parity. The JavaScript campaign carries one structural loss (walk+read 0.24x vs fast-xml-parser: plain JS objects vs the DOM wrapper) and one parity row (`//book[price > 50]` 1.09x vs libxmljs); the 2026-09-12 ruby ledger rows (moxml expanded-name 0.69x, Ox native-loop 0.50x) remain recorded and #722 is closed as dispositioned |

Residual issues re-checked against the 2026-12-30 baseline: **#2485
closed** — the traversal walk-name row is now **1.10x ahead** (0.72 vs
0.79 µs CPU; the pinned harness + decode/name fast path landed in
v1.10.25/#2543, and #2571 widened it with the `child_count == 0` leaf
fast path — child_count now saturates at 65535 instead of wrapping to 0
— plus a one-branch sibling decode; the alignment-controlled probe puts
mod/base at 0.82–0.95 across four loop-entry shifts while the baseline
swings 0.46–0.56 µs on the layout lottery; remaining gap is the
name-overflow guard + whitespace-sibling hops, which need an element
layout change). **#2486 closed** — both rows clear the 2x bar
(predicate-fan **7.58x**, dispatch-2000 **2.04x**). **#2572** lifted the
XSLT dispatch rows to **3.23x / 2.54x** (dispatch-2000 / dispatch-heavy),
serialbench xslt small to **2.83x**, and cut xslt30 large 31.9 → 27.5 ms.
The two SAX rows
that sat below 2x — attr-heavy 1.85x and catalog 1.99x — cleared the bar
in #2568 (**2.85x** / **2.46x**; see the SAX row above). The serialize
rows moved in #2569: text cleared the 2x bar (295.1 → 197.2 µs,
**2.74x** vs pugixml) and escape is **2.52x**; attr (1.92x), ns (1.95x)
and pretty (1.79x) remain wins below 2x (paired CPU-time A/B mod/base:
attr 0.942, ns 0.920, text 0.675, escape 0.994, pretty 1.006 neutral;
the indent=2 fixed-overhead penalty on small documents fell from 1.95x
to 1.33–1.48x). **#2570** lifted the mutation rows: append-10k
**1.18x → 1.76x** (99.8 → 66.7 µs; memo-fast create, inline carve,
shared call-free fresh splice, lazy name hash), two-call 86.8 → 76.9 µs,
twin append **2.11x** (8.77 → 7.76 ns/child), mutcycle **1.58x**
(8.79 → 7.90); append-uniq 13.98 → 14.68 ns/child (0.95x, recorded
ceiling — the repeated-name memo does not apply to distinct names).
Rows still
between 1.0x and 2.0x (all wins, none a deficit): Tree Traversal vs
libxml2 (1.10x, #2571), `bench_matrix` DOM
parse vs pugixml (attr-heavy 1.23x, catalog 1.24x, pretty-ws 1.64x —
text-heavy moved out of the band to 4.98x with the #2567 8 MB
bounded-lane ceiling),
serialize vs pugixml (attr 1.92x, ns 1.95x, pretty 1.79x),
xpath q2 vs pugixml (2.76x — above 2x), `bench_append_attr_pugixml`
append-uniq/mutcycle (1.32x/1.58x; append 2.11x now above 2x) and
attr-dense parse+read (1.00x parity), serialbench parsing/generation/xpath vs
pugixml (1.45–1.71x). The
only sub-1.0x measurement in this refresh is the noisy wall-clock
`bench_parse_ab` 13 MB text row, which the 2026-12-18 CI artifact
recorded ahead (1488.1 vs 592.8 MB/s) and the loaded-host re-run could
not settle; no CPU-time row trails.

### Memory scorecard (#2536)

`bench_matrix` publishes a memory row per shape next to the latency
rows. The metric is the **isolated-process peak-RSS delta** (KiB): the
growth of the process RSS high-water over the baseline taken just before
the row's first call, measured in a fresh child process per row (three
runs, median). The Benchmark workflow runs it on every leg and uploads
`benchmarks/results/bench-matrix/*.yaml` plus `bench_matrix.txt` in the
`benchmark-results-<os>` artifact — **refresh this table from those
artifacts**. Local Apple M1 Max measurement (2026-12-30, Release, no
LTO; local pugixml 1.16 vs CI-pinned 1.14; competitor parse rows carry
±30% allocator/pool variance). KiB; lower is better:

| Row | leptris | pugixml | libxml2 |
|---|---|---|---|
| DOM parse text-heavy-2MB | **2096** | 2096 | 4384 |
| DOM parse attr-heavy-5k | **4016** | 2912 | 17680 |
| DOM parse pretty-ws-1MB | **13840** | 25184 | 43408 |
| DOM parse catalog-5000 | **2112** | 3536 | 10064 |
| SAX parse (4 shapes) | **80–144** | — | 576–4368 |
| serialize attr / text / escape / ns / pretty | **624 / 2112 / 848 / 1120 / 416** | 1632 / 4176 / 1168 / 2112 / 912 | 624 / 2128 / 336 / 1152 / 432 |
| mutation append-10k / set-attr-2k | **576 / 288** | 784 / 208 | 1440 / 544 |
| XPath q0 / q1 / q2 | **1008 / 656 / 528** | 864 / 320 / 352 | 688 / 64 / 448 |

The `xpath_q0` memory row is re-measured with the fixed `@cat='c3'`
query (#2574, Release + LTO; it now matches 500 items — the pre-fix
zero-match probe read 528 KiB).

**#2575 re-probe (2026-12-30, main 3f613ec2, Release+LTO, three
isolated children per cell):** the peak-RSS probe is bimodal on the
small rows (allocator page reuse flips the high-water between two
states), so the single-value table above should be read with the
per-cell ranges:

| Row | leptris (3 runs) | pugixml (3 runs) | libxml2 (3 runs) |
|---|---|---|---|
| DOM parse attr-heavy-5k | 4048–4064 | 2832 | 17040–17712 |
| mutation set-attr-2k | 288–320 | 160–208 | 512–720 |
| serialize escape | 496–528 | 880 | 352–752 |
| XPath q0 | 576–592 | 352–688 | 464–976 |
| XPath q1 | 512–592 | 352–672 | 96–160 |
| XPath q2 | 512 | 384–432 | 464–1072 |

Ceiling analysis (levers tried recorded):

- `dom_parse_attr-heavy-5k`: the ~1.2 MB gap over pugixml is the eager
  raw-attribute journal (#635/#1431 contract: one 24 B
  `leptris_raw_attr` per attribute = 1.2 MB for 50,000 attrs) plus the
  40 B `leptris_attribute` slot (already a 16 B name view + 16 B inline
  value union + 8 B tail; #2536 removed the 64 B ns_cache). The arena
  reservation terms are untouched address space and do not count in
  RSS. Dropping or lazifying the raw journal is a contract decision
  (#1431), not a free cut.
- XPath q0/q1/q2: leptris sits 80–224 KiB over pugixml on the
  transient result working set; the per-thread XPath caches (bounded
  nodeset/result free-lists and the synthetic-node graveyard ring —
  `SYNTH_PARK_CAP` 4096 slots x 16 B = 64 KiB ring plus the parked
  attribute/text payload, allocated on first eval and retained per
  thread) are the candidate allocation; lowering the ring cap trades
  the #2265 alias shield for memory (an owner call). Measured within
  the probe's bimodal spread; no code change made.
- `mutation set-attr-2k`: 288–320 vs 160–208 KiB — within the
  mutation allocator noise band (#2536's ±30% note).
- `serialize escape`: 496–528 vs libxml2 352–752 KiB — at/inside the
  libxml2 range (the 2026-12-30 single sample read 336 KiB); the
  escape-heavy output buffer is the transient allocation.

No safe code cut was available on these rows without a contract
decision (raw-journal eagerness #1431; XPath graveyard cap #2265);
latency rows are unchanged and stay at or ahead of the baseline.

Cold-parse footprint audit and cut (#2536): the arena reservation terms
(`text_room` / `node_overhead`, up to ~30 MB on a 13 MB document) are
untouched address space — zeroing them moved peak RSS by 0 KiB, since
RSS counts only faulted pages. A3d (pristine skip for newline-free
docs) already shipped; a census-time clobbered-newline recorder to drop
the pristine copy for newline docs measured +7.2% (#2279 wave 11,
reverted) and `doc->xml_buffer` byte-identity is pinned. The shipped
cut removes the 64-byte `ns_cache` that a plain attribute-bearing
element allocated solely for its raw-attribute journal head (the head
now rides the bit0-tagged `ns_cache_off`; a full cache is allocated
only where namespace state exists and migrates the chain). On the
`bench_parse_ab` shapes: attr 13 MB **91248 → 78816 KiB (−13.6%, now
ahead of pugixml 84864)**, attr 5 MB **35984 → 31120 KiB (−13.5%)**;
text/pretty shapes unchanged (no attributes). `bench_matrix` mirrors
it: `dom_parse_attr-heavy-5k` 4336 → 4016 KiB,
`dom_parse_catalog-5000` 2432 → 2112 KiB. Interleaved same-machine
latency A/B (5 rounds each side): attr-heavy parse −9.8%, catalog
−13.7%, pretty −8.4%, 0 regressions beyond the 10% gate.

**Working rules:** algorithms before struct bytes (the attr-parse and
append rounds proved it); measure deltas, not absolutes (spill and
extension-block effects are invisible in means — count events);
one local build dir at -j4, CI is the gate; macro-benchmarks claim
nothing without interleaved A/B medians.

**Exit:** every published row ≥ 1.00x median-of-runs on the published
harnesses + chokepoint regression gates in CI (`Performance Gate`
workflow green). Config-validation closed in v1.10.3 (#2380, 0.760);
the 1.10.3 M1 re-measure leaves two parity rows (attr-heavy 0.99x,
traversal 0.88x) and the macOS mutation row (0.70x), each with its
tried levers recorded.

---

## Gate C — Safety: trust is auditable

| # | Surface | Last known (2026-12-18) |
|---|---|---|
| C1 | structure-aware fuzzing | **shipped** — libFuzzer harnesses `fuzz_parse`, `fuzz_mutate`, `fuzz_xpath`, `fuzz_xslt`, `fuzz_html` + grammar-seed generators under `test/fuzz/generators`; `fuzz` and `Nightly Fuzzing` are green on main (8ab179a3, 2026-12-18). The Dec-16 nightly `fuzz_xpath` crash (arena-spill `first_attribute_off` truncation) is fixed in v1.10.2 (#2371) with the minimized input pinned as a regression spec |
| C2 | sanitizer lanes | **green** — ASAN + Leak Check (Linux ASAN, macOS leaks), ThreadSanitizer; ILP32 x86 -m32, s390x big-endian qemu legs green |
| C3 | reproducible builds | **shipped** — `build-manifest.json` attached per release (hashes per platform + live binding pins; v1.10.32: build-manifest.json + all four PGO tarballs + SHA256SUMS attached; rubygems 1.10.32.0, pypi 1.10.32.0, npm 0.1.139, crates_io 1.10.35 registry-verified). **CRA wave (PRs #2624, #2635)**: CycloneDX 1.5 `sbom.cdx.json` generator + workflow (release.yml `sbom` job; binding repos too), `scripts/reproduce.sh`, `docs/REPRODUCIBLE-BUILDS.md`, SLSA build-provenance + SBOM attestations (`actions/attest-build-provenance@v2` / `attest-sbom@v2` in release.yml `attest` job), gating `reproducible-build` CI job (build-twice sha256 compare on ubuntu-latest) |
| C4 | security posture | **shipped 2026-10-21** — SECURITY.md (advisory channel, CVE process, hardening inventory). **CRA wave**: SECURITY.md CRA-aligned response targets (24 h / 72 h / 1 month), SUPPORT.md (≥5-year support window, patch-only cadence, EOL), docs/MEMORY-SAFETY.md, site policy links (leptris.github.io#309), all four binding repos carry SECURITY.md + SUPPORT.md + binding SBOM workflow |
| C5 | the memory story documented | **shipped** — docs/guide/memory-model.md (arena/pool model, leak gates, borrowed-slice lifetime contract); docs/MEMORY-SAFETY.md (public memory-safety statement) |

---

## Gate D — Delivery & universality

| # | Surface | Last known (2026-12-18) |
|---|---|---|
| D1 | leptris-ruby / -py / -ts rides | **green** — lockstep; v1.10.32 rides: gem 1.10.32.0, PyPI 1.10.32.0, npm 0.1.139, crates 1.10.35 (registry-verified) |
| D2 | leptris-rs descriptor crate | **published** — `leptris-descriptor` live on crates.io; crate 1.10.0 |
| D3 | cross-runtime differential CI (= A6, wired) | **green** — `differential` workflow on main 8ab179a3: ruby == python == wasm == rust byte-identical (30-doc corpus) |
| D4 | migration surface documented | **shipped** — docs/guide/migrating-from-libxml2.md + nokogiri-compat surface |
| D5 | Cargo publish lane | **shipped** — OIDC-free trusted publishing (`crates-io-auth-action@v1`) in `.github/workflows/rust-release.yml`; publishes verified |
| D6 | system packaging | **in-repo, unsubmitted** (owner): homebrew/conan/debian formulas under `packaging/` (recipes bumped to v1.10.32, 2026-12-31); vcpkg consumable at the repo root; channel submission is an owner decision; ready-to-file submission drafts + tracker in `packaging/SUBMISSIONS.md` (#2615, PR #2625) |
| D7 | binding surface-parity gate | **enforced** — `report_only: false` + committed baselines on all four binding repos (leptris-ruby#850, leptris-py#477, leptris-rs#199, leptris-ts#170; leptris/.github#37); parity job green |

Binding-face candidates: leptris-py#424 **closed** (leptris-py#426/#427
— CI traversal 3.02 µs vs ElementTree 4.52 µs = 1.50x; site
leptris.github.io#230); leptris-ruby#722 **closed** as dispositioned
(expanded-name reads 0.69x vs moxml; native-loop traversal 0.5x vs ox —
2026-09-12 ledger rows, adapter-layer cost); leptris-ts#163 **closed**
with the `xml-ts-2026-12-30` campaign published; the walk+read 0.24x
row vs fast-xml-parser stays visible as the one structural JS loss.

---

## Gate E — The seal

- E1 Gate A + B report zero reds (dated scoreboard) — Gate A met; Gate B:
  all candidates closed (2026-12-19, re-baselined 2026-12-30 #2492); the
  two M1 parity rows and the macOS mutation row are recorded with their
  tried levers, and the one JavaScript structural loss (walk+read 0.24x
  vs fast-xml-parser) is recorded in the ts campaign and frontier.
- E2 semver freeze, ABI stability policy, platform matrix doc — the
  export-surface gates (`SymbolExportCheck`, `export_surface_drift`,
  `ffi_mirror_drift`) are green on every push; the platform matrix
  (ILP32 x86 -m32, s390x big-endian qemu, arm64, macOS Intel/arm,
  windows) rides every train.
- E3 v1.0.0 through the release workflow — v1.0.0 shipped; the current
  line is **v1.10.44** (patch trains only: standing rule — never a new
  minor/major).

---

## The scoreboard of record (2026-12-18, v1.10.2; refreshed 2026-12-19, v1.10.3; Gate B re-baselined 2026-12-30, main 83eccd34, #2492; line advance v1.10.32, 2026-12-31)

| Gate | Command | Last run | Verdict |
|------|---------|----------|---------|
| ctest | `ctest --test-dir build -j4` | 2026-12-31, v1.10.32 tree (PR #2602) | **green — 3349/3349** (ASAN lane, PR #2602; +2 serializer boundary tests) |
| ASAN + Leak Check | `.github/workflows/asan.yml` | 2026-12-17 | **green** (Linux ASAN + macOS leaks) |
| ThreadSanitizer | `.github/workflows/tsan.yml` | 2026-12-17 | **green** |
| fuzz | `.github/workflows/fuzz.yml` | 2026-12-18 | **green** |
| Nightly Fuzzing | `.github/workflows/fuzz-nightly.yml` | 2026-12-18 | **green** |
| differential | `.github/workflows/differential.yml` | 2026-12-17 | **green** — byte-identical across ruby/python/wasm/rust |
| Benchmark | `.github/workflows/benchmark.yml` | 2026-12-17 | **green** — CI artifacts; latency table above + memory scorecard rows (`bench-matrix/*.yaml`) |
| Gate B scorecard re-baseline (#2492) | `bench_matrix` (3 x 120), `bench_dom_*`/`bench_sax_*`/`bench_xpath_*`, `bench_xslt_*` + lxml CPU twins, `bench_append_attr_pugixml` CPU twin, serialbench-c ops CPU twin | 2026-12-30, 83eccd34 | **every measured row ahead or parity** — Gate B table above; #2485 and #2486 closed |
| Performance Gate | `.github/workflows/perf-gate.yml` | 2026-12-17 | **green** |
| XSD 1.1 manifest | `test_xsd11_conformance` | 2026-12-17 | **green — 2211/2211** |
| WHATWG | `test_html5lib` corpus (tree + verdict) | 2026-12-17 | **green — 1555/1555 both** |
| libxslt | `LibxsltSuite` | 2027-01-01 | **203 pass + 2 skip (205 total)** — bug-175 adopted via XSLT 2.0 `xsl:function` (#2708) |
| QT3 | `test_qt3` | 2026-12-17 | **1723 pins dispositioned, green** |
| XPath 1.0 | W3C suite | 2026-12-17 | **438/438** |
| Rides v1.10.3 | rubygems / PyPI / npm / crates | 2026-12-18 | **1.10.3.0 / 1.10.3.0 / 0.1.111 / 1.10.0** (registry-verified) |
| Build manifest | `v1.10.3/build-manifest.json` | 2026-12-18 | **attached** — live binding pins recorded |
| Rides v1.10.8 | rubygems / PyPI / npm / crates | 2026-12-21 | **1.10.8.1 / 1.10.8.0 / 0.1.117 / 1.10.8** (registry-verified) |
| Build manifest | `v1.10.8/build-manifest.json` | 2026-12-21 | **attached** — live binding pins recorded |
| Rides v1.10.10 | rubygems / PyPI / npm / crates | 2026-12-23 | **1.10.10.0 / 1.10.10.0 / 0.1.119 / 1.10.10** (registry-verified) |
| Build manifest | `v1.10.10/build-manifest.json` | 2026-12-23 | **attached** — live binding pins recorded |
| Rides v1.10.11 | rubygems / PyPI / npm / crates | 2026-12-24 | **1.10.11.0 / 1.10.11.0 / 0.1.120 / 1.10.11** (registry-verified) |
| Build manifest | `v1.10.11/build-manifest.json` | 2026-12-24 | **attached** — live binding pins recorded |
| Rides v1.10.12 | rubygems / PyPI / npm / crates | 2026-12-24 | **1.10.12.0 / 1.10.12.0 / 0.1.121 / 1.10.12** (registry-verified) |
| Build manifest | `v1.10.12/build-manifest.json` | 2026-12-24 | **attached** — live binding pins recorded |
| Rides v1.10.13 | rubygems / PyPI / npm / crates | 2026-12-25 | **1.10.13.0 / 1.10.13.0 / 0.1.122 / 1.10.13** (registry-verified) |
| Build manifest | `v1.10.13/build-manifest.json` | 2026-12-25 | **attached** — live binding pins recorded |
| Rides v1.10.14 | rubygems / PyPI / npm / crates | 2026-12-25 | **1.10.14.0 / 1.10.14.0 (7 of 24 files — PyPI size cap) / 0.1.123 / 1.10.14** |
| Build manifest | `v1.10.14/build-manifest.json` | 2026-12-25 | **attached** — live binding pins recorded |
| Rides v1.10.15 | rubygems / PyPI / npm / crates | 2026-12-26 | **1.10.15.0 / held (PyPI size cap) / 0.1.124 / 1.10.15** (registry-verified) |
| Build manifest | `v1.10.15/build-manifest.json` | 2026-12-26 | **attached** — live binding pins recorded (rubygems 1.10.15.0 after the post-ride refresh) |
| Rides v1.10.16–v1.10.28 | rubygems / PyPI / npm / crates | 2026-12-29 | **1.10.27.0 / 1.10.27.0 (1.10.28.0 published after the baseline) / 0.1.135 / 1.10.31** — registry state recorded in the v1.10.28 build-manifest.json and the 2026-12-30 site campaigns |
| Rides v1.10.29 | rubygems / PyPI / npm / crates | 2026-12-30 | **— / — / 0.1.136 / 1.10.32** (ruby/py trains failed on macOS runner starvation and were superseded; ts/rs registry-verified) |
| Build manifest | `v1.10.29/build-manifest.json` | 2026-12-30 | **attached** — PGO tarballs + SHA256SUMS attached |
| Rides v1.10.30 | rubygems / PyPI / npm / crates | 2026-12-30 | **— / — / 0.1.137 / 1.10.33** (ruby/py trains cancelled as superseded; ts/rs registry-verified) |
| Build manifest | `v1.10.30` | 2026-12-30 | PGO tarballs + SHA256SUMS attached; build-manifest.json not attached (its macos-arm64 manifest leg starved, run cancelled to unblock the 1.10.31 dispatch — regenerate with `build-manifests.yml -f tag=v1.10.30`) |
| Rides v1.10.31 | rubygems / PyPI / npm / crates | 2026-12-30 | **1.10.31.0 / 1.10.31.0 / 0.1.138 / 1.10.34** (registry-verified) |
| Build manifest | `v1.10.31/build-manifest.json` | 2026-12-30 | **attached** — PGO proof green, all 4 PGO tarballs + SHA256SUMS + all manifests attached |
| Rides v1.10.32 | rubygems / PyPI / npm / crates | 2026-12-31 | **1.10.32.0 / 1.10.32.0 / 0.1.139 / 1.10.35** (registry-verified) |
| Build manifest | `v1.10.32/build-manifest.json` | 2026-12-31 | **attached** — PGO proof green, all 4 PGO tarballs + SHA256SUMS + all manifests attached |
| Issues | all repos | 2026-12-31 | every leptris-family issue closed — leptris #2601 fixed in v1.10.32 (PR #2602, serializer fast-walker NUL-terminator heap-buffer-overflow); leptris-ruby#840 closed (root cause + fix), leptris-ruby#841 fixed (PR #842, source-gem iconv build on MSVC mswin); the v1.10.31 follow-up SAX xml:space #2599 shipped in v1.10.32 |
| 2027 roadmap wave engine PRs | leptris/leptris #2618 #2621 #2623 #2624 #2625 #2626 #2627 #2628 #2631 #2632 #2635 #2636 #2637 | 2027-01-01 | all merged on main — QT4 slices 1–3 + qt4tests harness; structural index mode (16.00 B/tag); html_uri_attr overflow fix; CRA SBOM/attestation/reproducible CI; packaging drafts; XSD 1.1 disposition ledger; `LEPTRIS_PARSE_STRICT_WF`; DROP_WS_TEXT areBlanks; C14N 1.1 + XInclude 1.1; batch subtree/tree construction |
| 2027 roadmap wave binding PRs | ruby #850 #851 #852 #853 #854 · py #477 #478 · ts #170 #171 · rs #199 #200 · site #309 · leptris/.github #41 | 2027-01-01 | all merged — parity gate enforced on all four bindings; element_children fast lane; small-document fixed-cost fast lanes; batch-construction face; CRA SECURITY/SUPPORT/SBOM in all four bindings; site policy links; mswin gem shim |
| Build manifest | `v1.10.37/build-manifest.json` | 2027-01-01 | **attached** — release run 53159349692 green (19/19): PGO proof + all 4 PGO tarballs + `sbom.cdx.json` + 4 `SHA256SUMS` + build-provenance/SBOM attestations; v1.10.36 superseded (Windows UTF8PROC=OFF link fix in v1.10.37) |
| Rides v1.10.33–v1.10.37 | rubygems / PyPI / npm / crates | 2027-01-01 | **crates 1.10.40 registry-verified** (engine v1.10.37 vendor, Rust XSLT ext/schema API, wasm pthread_once fix); npm 0.1.143 / PyPI 1.10.37.0 / gem 1.10.37.0 publish trains queued behind runner starvation at record time (budget bump #178, caller-side pypi-publish fix #485) |
| Rides v1.10.38 | rubygems / PyPI / npm / crates | 2027-01-01 | **ruby #864 (1.10.38.0), py #488 (1.10.38.0), ts #179 (0.1.144), rs crate 1.10.41** — ride PRs merged on tag v1.10.38; registry verification tracked in wave log |
| 2027 roadmap wave 2 — XSLT 3.0 + QT4 engine PRs | leptris/leptris #2695 #2697 #2698 #2700 #2701 #2702 #2706 #2707 #2708 #2710–#2719 #2720–#2725 | 2027-01-01 | merged in v1.10.35–v1.10.38 — transform-scoped extension functions; streaming S0–S6 (modes + grounded checker, pull walker, accumulators, serializer completeness + CLI `--stream`, 150-case self-hosted conformance runner + 32 MiB bounded-memory test at ~4.7 MB RSS delta); schema-aware S0–S5 + `xsl:validate` + chameleon `xs:include`/`xs:import`; XML writer C API; QT4 slices 4–24 (58 sets / 2158 vendored / 1942 adopted / 0 red); XSLT 2.0 `xsl:function`; `fn:serialize` JSON; UTF8PROC=OFF collation build fix; arrolio/Metanorma variable/param/RTF/attribute-set/DOE/parent-axis fixes (#2717 #2720 #2721 #2722 #2725, tracker #2718) |
| 2027 roadmap wave 2 — binding PRs | ruby #861 #862 #863 #864 · py #484 #485 #486 #487 #488 · ts #176 #177 #178 #179 · rs #212 #213 #211 #217 #219 | 2027-01-01 | merged — XSLT ext function hooks (ruby/py), streaming XSLT Rust wrappers (`apply_stream`), `XmlWriter` + chunk-feed `SaxParser` wrappers (crate 1.10.41 / engine v1.10.38), engine rides v1.10.35–v1.10.38, wasm size budget raised to 2,397,938 B (engine 1.10.37 measured + 5%) |
| Build manifest / rides v1.10.39–v1.10.44 | rubygems / PyPI / npm / crates | 2027-01-02 | **crates 1.10.42–1.10.47 registry-verified** (engines v1.10.39–v1.10.44); **npm 0.1.150 registry-verified** (engine v1.10.44); PyPI 1.10.43.0 / RubyGems 1.10.41.0 latest verified while 1.10.42–1.10.44 publish trains queue behind runner starvation; v1.10.40–v1.10.42 build-manifests + attestations attached; **v1.10.43 build-manifest.json attached** (standalone run 53236242469; attestation run 53242663513); **v1.10.44 manifest recovery run 53241252032** (release run 53235729232 cancelled after the macos-arm64 manifest leg stranded) |
| 2027 roadmap wave 3 — engine PRs | leptris/leptris #2748 #2749 #2750 #2752 #2753 #2756 #2758 #2760 #2761 #2762 #2763 #2764 #2766 #2767 #2768 #2769 | 2027-01-02 | merged in v1.10.40–v1.10.44 + main — structural-index phase 12/13 (uniform 16 B attr row, AVX2 attr/long-value fast paths, `MAP_ANONYMOUS` glibc 2.17 fix; attrheavy_1mb 0.301→0.133 ms, tiger 16.6 µs); Xalan `xalan:evaluate` + `redirect:write`; scoped RTF fragment ownership; xsl:result-document output pipeline + virtual capture; late xsl:attribute; stylesheet base-URI; public typed result view + function introspection; injected evaluation clock; `LeptrisXPathSeq` sequence-valued external variables; XPath 2.0/3.0 versioned grammar selectors; QT4 slice 31 `fn:map-to-element` 233/233 + expanded-name `fn:deep-equal` / XML node `fn:serialize` / `fn:parse-json` null→empty / `fn:array:build`; XSLT template recursion fence 100→1000 for descending trees (same-node loops capped at 100) |

---

## Invariants (the operating system)

These laws produced every number above; the plan executes inside
them, never around it:

- Falsifiability — red-first specs; a test that passes both sides is
  not a regression test.
- Lockstep + TAG-RACE — runtime versions ride engine semver; ride
  branches push only after the tag lands.
- Release workflow owns versions and tags; humans never tag by hand.
- **Patch-only releases** — never cut a new minor/major; patch trains
  only (owner law).
- Benchmark discipline — fresh build dirs, explicit build types,
  medians of interleaved reps, or the number does not exist.
- One PR per work item; branch → tests → ASAN → benchmark →
  rebase-merge; verify content on main after every merge.
- Binding repos release only through their own automated flows.

# TODO.ROADMAP — the vision of done

The audit underneath this board: an XML stack is an **epistemic
instrument** — it decides what a document means. Its purpose is
trustworthy interpretation, made affordable everywhere. The bar is
therefore not a feeling but four provable claims, each with a
measurement command whose output is the verdict:

1. **Conformance** — we interpret every document the way the
   specifications (and the reference suites) say. *Proof: zero reds
   on every adopted suite.*
2. **Performance** — correctness is free; we are faster than every
   incumbent on every published shape. *Proof: ≥1.00x on every row,
   interleaved medians.*
3. **Safety** — trust is auditable: memory-safe under sanitizers,
   fuzz-clean, reproducibly built. *Proof: clean lanes + per-release
   build manifests.*
4. **Universality** — the same semantics in every language; a
   document means the same thing through every runtime. *Proof: a
   cross-runtime differential corpus, byte-identical.*

Everything below is the task board for those four proofs.

> **SSOT rule (2026-11-15, issue #2049):** `docs/MISSION-PLAN.md` is
> the single source of truth for every measured number. This board
> links to it and records task state only.
>
> **Re-verified 2026-12-18 at v1.10.2** (deep audit): the 2026-11-16
> board carried stale boxes (A6 differential, C1/C3/C4, the C-face
> performance rows from before the 1.10.0 page loop). **Re-verified
> 2026-12-31 at v1.10.32** (#2492 Gate B re-baseline + the #2567–#2577,
> #2591–#2602 waves): every measured number is in
> `docs/MISSION-PLAN.md`'s scoreboard of record; the packaging recipes
> are bumped to the current tag. **Updated 2027-01-01 — 2027 roadmap wave**
> (#2611–#2617, #2607, #2609, #2604): QT4 4.0 slices 1–3, C14N 1.1 +
> XInclude 1.1, `LEPTRIS_PARSE_STRICT_WF`, structural index mode, CRA
> artifacts (SBOM/attestations/support policies), batch-create API,
> parity gate on all four bindings.

---

## Gate A — Conformance: zero reds everywhere

- [x] **XPath 1.0** — 438/438 pinned in CI.
- [x] **WHATWG/html5lib** — tree 1555/1555 + verdict 1555/1555 (PR #1803).
- [x] **libxslt** — 205/205 (204 pass + 1 macOS skip); EXSLT 6/6;
      XsltFull 27/27; XSLT gate MET (#1761).
- [x] **QT3 / XQuery 3.1** — 1723 pins, every pin dispositioned; ctor
      node-yield family shipped (owned_docs transfer).
- [x] **XSD 1.1** — pinned manifest 2211/2211 (test/xsd/xsd11-cases/
      MANIFEST.tsv); full W3C suite via lutaml-xsd 26248/26271 = 99.91%;
      the 23 contested cases are **dispositioned** in
      `docs/XSD11-DISPOSITIONS.md` + `W3C-FULL-DISPOSITIONS.tsv` (#2614,
      PR #2626).
- [x] **DTD phase 8** — ENTITY/ENTITIES attribute resolution, parameter
      entities, choice-model backtracking shipped.
- [x] **XInclude** — parse="xml" splice + xpointer REC-conformant
      (closed 2026-10-22); **XInclude 1.1** (fragid, set-xml-id, accept*,
      xila attribute copying) shipped 2027-01-01 (PR #2631).
- [x] **RelaxNG / C14N / SAX** lanes — green (ctest 2946/2946,
      2026-12-17, 8ab179a3); **C14N 1.1** (xml:base/xml:lang/xml:space/
      xml:id, subset-apex in-scope namespaces) shipped 2027-01-01
      (PR #2631; `test_c14n` 78/78).
- [ ] **QT4 4.0 (#2612)** — in progress: qt4tests harness + XPath 4.0 /
      F&O 4.0 / XQuery 4.0 slices 1–29 merged (otherwise, string
      templates, GNode comparisons, numeric literals, braced if, brace
      map, mapping arrow `=!>`, focus functions `fn{}`, pipeline `->`,
      keyword args, partial apply, EQName, `for member`/`for key-value`,
      P3 enum/record/choice types, `fn:element-to-map`, method-call
      `=?>`; FLWOR `count`/`trace`; dateTime-record family + `but with`;
      F&O 4.0 CSV family `fn:parse-csv`/`fn:csv-to-xml`/`fn:csv-doc` +
      `array:join`/`array:subarray`; slice 27: XPath 4.0 ternary
      conditional `?? !!` + F&O 4.0 map family
      `map:build`/`empty`/`entries`/`filter`/`find`/`items` +
      `keys`/`size`/`remove` hardening; slice 28: XQuery
      `declare [default] decimal-format` declarations + F&O 4.0
      `fn:format-number` properties (`prod/DecimalFormatDecl`); slice 29:
      XQuery 4.0 destructuring `let` bindings (`$()`/`$[]`/`${}`
      patterns, per-variable and whole-pattern `as SequenceType`) +
      let-clause type enforcement + no-space `:=` (`prod/LetClause`);
      `test_qt4` 76 sets / 2967 vendored / 2709 adopted / 0 red;
      `test_xpath40` 97/97). Pending: P4 XQuery 4.0 further cases, P5
      XSLT 4.0; remaining gaps named record/item type declarations,
      `fn:jtree`/`fn:jvalue`, `fn:matching-segments`,
      `fn:function-annotations`, `fn:serialize` options,
      `prod/SequenceType`/`ForClause`, unvendored `map/`
      sets (`get`/`put`/`merge`/`contains`/`entry`/`for-each`).
- [ ] **Strict XML 1.0 + Namespaces validation (#2607)** — slices 1–5:
      `LEPTRIS_PARSE_STRICT_WF` (PR #2627), XML 1.1 char rules + AVN
      normalization (PR #2644), XML 1.1 prefix undeclaration + NEL/LS
      normalization; ruby/py `strict_wf`, leptris-ts `strictWf`,
      leptris-rs `parse_flags::STRICT_WF`; slice 4 DTD/entity WFCs
      (unparsed entities, external entity refs in attrs/defaults, No `<`
      in attr replacement text, Entity Declared completeness, PE
      declaration precedence, recursive entity rejection, predefined
      redeclaration forms, DOCTYPE placement); slice 5 entity replacement
      text + DTD literals (PR #2735): namespace/QName/duplicate-expanded-name
      validation of internal entity content in the reference-point scope
      (nested and char-ref-composed markup, attr WFCs in replacement
      markup), WFC Legal Character for char-refs in decoded replacement
      text and DTD EntityValue/ATTLIST-default literals (general/PE/
      duplicate), malformed and uppercase-X reference rejection, recursive
      §3.3.3 namespace-value normalization through replacement text,
      XML 1.1 restricted char-ref acceptance in DTD literals (parser DTD
      syntax reference checks version-aware); `test_strict_ns` 62/62,
      `test_parser` 128/128, `test_dom` 152/152, `test_dtd` 57/57.
      Pending: moxml StrictWF retirement.

Recent engine fixes riding the line: XSLT pattern ladder (#719 →
3ad1e6c0, v1.10.1); XSD list builtins (#713 → 6c164f68); redefined
group self-refs + circular-group schema errors (#716 → b58acd46);
arena-spill compact offsets (#2371 → 768aadff, v1.10.2). Thereafter:
page-loop compact offsets (#2384, v1.10.4); parse policy + document
writers (#2386–#2388, v1.10.5); 256-attribute saturation (#2394,
v1.10.6); WHATWG head-run whitespace (#729, v1.10.7); html4
nested-table parity (#2408, v1.10.8); XSLT positional-predicate
forward walk (#2414, v1.10.9); process-wide compact overflow table
(#2422, v1.10.10); recover-mode libxml2 parity + element-index
invalidation on rename (#2428, v1.10.11); fragment recover parity,
stray-`<` drop and extra-content record (#2435, v1.10.12); Ractor-safe
XPath AST cache, declared-only iconv encoding, truncated-tag and
valueless-attribute recover (#2442/#2443/#2444, v1.10.13). Thereafter:
process-wide XSLT dispatch generation (#2451, v1.10.14); recover-lane
entity-reference diagnostics + out-of-bounds char-ref U+FFFD (#2453,
v1.10.15). Thereafter: v1.10.16–v1.10.28 trains (XSD, RNG, HTML and
binding fixes recorded in each release manifest); v1.10.29 roadmap wave
(#2567–#2575, #2577 closed: DOM/SAX/serialize/C14N/XSLT/mutation/
traversal/iterparse levers); v1.10.30 emcc function-registry fix
(#2590); v1.10.31 `xml:space` under DROP_WS_TEXT (#2591), C14N epilog
LF (#2592), SAX DROP_WS_TEXT parity (#2593); v1.10.32 serializer
fast-walker NUL-terminator heap-buffer-overflow (#2601 — the Linux
x86_64 glibc corruption behind leptris-ruby#840) and the SAX
`xml:space` follow-up (#2599).

## Gate B — Performance: every published row ≥1.00x

- [x] **DOM parse / attribute / text / XPath / SAX vs libxml2** — ahead
      on the 2026-12-17 ubuntu-latest CI artifact (numbers in
      docs/MISSION-PLAN.md): DOM parse 10.6x, attribute access 4.64x,
      text extraction 3.19x, XPath 6.9–23.9x, SAX 2.6–2.9x.
- [x] **append / attrparse / mutcycle vs pugixml (ubuntu CI)** — ahead:
      append 3.2x (13.9 vs 44.0 ns/child), append-uniq 2.0x, mutcycle
      1.17x (13.6 vs 15.9), attrparse 1.27x (1496.2 vs 1904.9 ns/doc).
- [x] **shape-fair parse (`bench_parse_ab`) vs pugixml** — ahead on all
      six rows on ubuntu-latest CI (attr 1.38–2.00x, text 1.48–2.51x).
- [x] **zero-copy text (#2053)** — ADOPTED 2026-11-16: borrowed beats
      forced-copy on both rows (parse 2.66x, walk+read 2.39x).
- [x] **pipeline shapes vs libxml2** — 3.4–7.7x ahead (leptris/libxml2
      0.130–0.289); vs pugixml three shapes ahead/parity.
- [x] **config-validation pipeline shape vs pugixml** (#2375) — fixed
      in v1.10.3 (#2380, fused `not(@attr)` VM predicate): CI
      config-validation 1.512 → 0.760 (19 µs vs pugixml 25 µs).
- [x] **stale pugixml rows re-measure** (#2376) — closed 2026-12-19:
      attr-dense arm 1.21x and shape-fair 1.43–3.51x (CI 1.10.3); the
      macOS mutation row stays behind — PGO lever measured, 0.70x.
- [x] **parity rows → wins** (#2377) — closed 2026-12-19: append 1.07x,
      set-attr 1.01x, entity-laden HTML 2.60x (site campaigns refreshed,
      leptris.github.io#231); attr-heavy 0.99x and M1 traversal 0.88x
      measured parity (three levers tried, no gain).
- [x] **leptris-py#424** (Traversal 0.34x vs ElementTree) — fixed
      (leptris-py#426/#427): CI traversal 3.02 µs vs ET 4.52 µs =
      1.50x; site campaign refreshed (leptris.github.io#230).
- [x] **leptris-ruby#722** — closed 2026-12-19: moxml 0.69x row
      dispositioned (adapter layer, 2026-09-12 ledger); Ox traversal
      spot-check 1.35x/1.92x ahead.
- [x] **2026-12-30 roadmap wave** — all filed candidates closed:
      #2567–#2575 and #2577 (engine rows in `docs/MISSION-PLAN.md`'s
      Gate B table), leptris-py#469 (Document wrapper/serialize fast
      lanes; parse −27%, fromstring −36%, tostring −10%), leptris-ts#163
      (npm 0.1.137 campaign on the site, `xml-ts-2026-12-30`). The ts
      walk+read 0.24x vs fast-xml-parser row is recorded as the one
      structural JS loss (plain objects vs DOM wrapper); XPath
      `//book[price > 50]` is 1.09x parity.
- [ ] **2027-01-01 roadmap wave (#2611–#2617)** — landed on main: structural
      index mode (16.00 B/tag; pubmed_like parse 274 ms index vs 354 DOM
      / 224 pugixml; `//MeshHeading` 238 vs 399 DOM; `contains()` 272 vs
      741 DOM; PRs #2619/#2621) with ≥1.5 GB/s / 4-thread / pushdown
      targets pending (#2611); element_children fast lane
      (leptris-ruby#851); small-doc ruby fixed-cost lanes
      (leptris-ruby#853; parse+to_xml ~1.43× vs ox) and serialbench
      round-2 streaming/C levers in flight (#2604); batch subtree/tree
      construction API + binding face (PRs #2636, leptris-ruby#854);
      DROP_WS_TEXT areBlanks fix (PR #2628, #2605).

## Gate C — Safety: trust is auditable

- [x] **C1 structure-aware fuzzing** — `fuzz_parse`, `fuzz_mutate`,
      `fuzz_xpath`, `fuzz_xslt`, `fuzz_html` + grammar-seed generators
      (test/fuzz/generators); `fuzz` and `Nightly Fuzzing` green on
      main 8ab179a3 (2026-12-18). Dec-16 fuzz_xpath crash (arena-spill
      `first_attribute_off` truncation) fixed in v1.10.2 (#2371),
      minimized input pinned as a regression spec.
- [x] **C2 sanitizer lanes** — ASAN + Leak Check (Linux ASAN, macOS
      leaks), ThreadSanitizer; ILP32 x86 -m32 and s390x big-endian
      qemu legs all green.
- [x] **C3 reproducible builds** — `build-manifest.json` attached per
      release (platform hashes + live binding pins; v1.10.32:
      build-manifest.json + all four PGO tarballs + SHA256SUMS attached;
      rubygems 1.10.32.0, pypi 1.10.32.0, npm 0.1.139, crates_io
      1.10.35 — registry-verified). v1.10.30's build-manifest.json was
      not attached (its macos-arm64 manifest leg starved; regenerate
      with `build-manifests.yml -f tag=v1.10.30`).
- [x] **C4 SECURITY.md** — advisory channel, CVE-response process,
      hardening inventory (shipped 2026-10-21, PR #1804).
- [x] **C5 memory model documented** — docs/guide/memory-model.md;
      docs/MEMORY-SAFETY.md public memory-safety statement (PR #2624).
- [x] **C6 CRA-ready release evidence (#2613)** — CycloneDX 1.5
      `sbom.cdx.json` generator + release workflow (`sbom` job), binding
      SBOM workflows and SECURITY.md/SUPPORT.md in all four binding
      repos, `scripts/reproduce.sh`, `docs/REPRODUCIBLE-BUILDS.md`,
      build-provenance + SBOM attestations (`attest` job), gating
      `reproducible-build` CI job (PRs #2624, #2635; site #309).

## Gate D — Universality: same semantics everywhere

- [x] **D1 differential CI** — ruby == python == wasm == rust
      byte-identical (30-doc corpus); `differential` green on main
      8ab179a3 (2026-12-17).
- [x] **D2 rides** — v1.10.32: gem 1.10.32.0, PyPI 1.10.32.0, npm
      0.1.139 and crates_io 1.10.35 (registry-verified); all four
      runtimes ride the engine tag.
- [x] **D3 descriptor crate** — `leptris-descriptor` live on crates.io.
- [x] **D4 migration guide** — docs/guide/migrating-from-libxml2.md.
- [x] **D5 Cargo publish lane** — OIDC-free trusted publishing wired.
- [ ] **D6 system packaging** — homebrew / conan / debian formulas
      in-repo (packaging/, recipes bumped to v1.10.32, 2026-12-31);
      ready-to-file submission drafts + tracker in
      `packaging/SUBMISSIONS.md` (#2615, PR #2625); channel submission is
      an owner decision; vcpkg consumable at the repo root.
- [x] **D7 binding surface-parity gate** — `report_only: false` +
      committed baselines enforced on leptris-ruby/-py/-rs/-ts
      (#850/#477/#199/#170; leptris/.github#37).

## Gate E — the seal

- [x] **v1.0.0** shipped through the release workflow; current line
      **v1.10.32** — patch trains only (standing rule: never a new
      minor/major).
- [x] **export-surface gates** — SymbolExportCheck, export_surface_drift,
      ffi_mirror_drift green on every push; platform matrix green
      (ILP32, s390x BE, arm64, macOS Intel/arm, Windows).
- [x] **Gate B zero reds** — all 2026-12-18 candidates closed
      (2026-12-19): #2375, #2376, #2377, #2378, leptris-py#424,
      leptris-ruby#722. Two M1 parity rows recorded (attr-heavy 0.99x,
      traversal 0.88x) with the tried levers named. Re-baselined
      2026-12-30 (#2492): every measured campaign row is ahead or
      parity; the one structural JavaScript loss (walk+read 0.24x vs
      fast-xml-parser) is recorded in the ts campaign and frontier.

---

## Invariants (the laws the board executes inside)

- Falsifiability: red-first specs; both-directions measurement.
- Lockstep + TAG-RACE: the release workflow owns versions and tags;
  patch-only releases.
- One branch/PR per item; worktrees at wt/; never commit on main;
  never `git add -A`; verify the branch before every commit.
- Aliases before shims: unshadowed C faces upstream; consumers
  face-probe and plain-dispatch.
- Suites over opinions; the corpus is the reference.

## Definition of done

Every checkbox above carries a dated measurement command and its
recorded result; docs/MISSION-PLAN.md's scoreboard shows Gate A and
Gate B at zero reds. Gate A is met; Gate B candidates are all closed
(2026-12-19, re-baselined 2026-12-30; line v1.10.32, 2026-12-31) — the two M1 parity
rows (attr-heavy 0.99x, traversal 0.88x) and the structural JS
walk+read loss are recorded with their tried levers / cause. Gate D's
D6 channel submission is the one owner-gated item.

**2027 roadmap wave update (2027-01-01):** the open boxes above are the
active work items of #2616 — QT4 4.0 continuation (#2612), strict
validation remainder (#2607), index-mode performance targets (#2611),
serialbench round-2 levers (#2604), and the next-release verification of
SBOM + attestations (#2613). Everything merged in the wave is recorded
in docs/MISSION-PLAN.md's Gate A/B/C/D rows and the scoreboard.

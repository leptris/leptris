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
leptris-py#424 closed). The line has since advanced to **v1.10.15**
(2026-12-26) — the measurements below are the 2026-12-18/19 records;
the v1.10.8 through v1.10.15 rides and manifests are recorded in the
scoreboard.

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
| A6 | XSD conformance | pinned manifest green; full W3C suite measured | **manifest 2211/2211** (test/xsd/xsd11-cases/MANIFEST.tsv, pinned in CI). Full W3C XSD 1.1 via lutaml-xsd: **26248/26271 = 99.91%** — remaining 23 are contested: 22 disputed regex/gMonth readings + 1 suite-metadata copy bug (`sg-abstract-upa2`). 1.0: 24960/24987 |
| A7 | DTD phase 8 (TODO 91) | ENTITY/ENTITIES attribute resolution, parameter entities, choice-model backtracking | **done** — both halves shipped (bd21acc6/9d3b3a0e + group-alternative walker) |
| A8 | XInclude parse="xml" + xpointer (TODO 92) | spec-complete | **closed 2026-10-22** — parse="xml" splice + depth-guard fallback (PR #1815); xpointer REC-conformant (PR #1820); windows nesting fix (#1822) |
| A9 | RelaxNG / C14N / SAX | parity maintained, no reds | green (ctest 2946/2946 on 8ab179a3, 2026-12-17) |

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

Last-known **ubuntu-latest CI artifact, commit 8ab179a3, 2026-12-17**
(GCC 15.2, LTO on) — refresh this table from the `Benchmark` workflow
artifacts:

| Row | Bar | Last known |
|---|---|---|
| DOM parse (~10 KB) vs libxml2 | ahead | **10.6x** — 5.23 vs 55.56 µs CPU |
| Tree traversal vs libxml2 | ahead | **parity** — 0.65 vs 0.66 µs CPU (M1 1.10.0: 0.87, parity) |
| Attribute access (100x) vs libxml2 | ahead | **4.64x** — 0.50 vs 2.32 µs |
| Text extraction (100x) vs libxml2 | ahead | **3.19x** — 0.67 vs 2.14 µs |
| XPath 1.0 vs libxml2 | ahead | **6.9–23.9x** — simple 0.44 vs 3.05, predicate 0.43 vs 10.29, count 0.41 vs 3.03, complex 2.66 vs 12.69, union 0.55 vs 5.31 |
| SAX vs libxml2 | ahead | **2.6–2.9x** — 2.01 vs 5.82, 7.52 vs 19.73, 169.5 vs 435.4 µs |
| append vs pugixml | ahead | **3.2x** — 13.9 vs 44.0 ns/child (append-uniq 2.0x: 20.1 vs 40.6) |
| mutation cycle vs pugixml (ubuntu CI) | ahead | **1.17x** — 13.6 vs 15.9 ns/child |
| attr-dense parse vs pugixml (ubuntu CI) | ahead | **1.27x** — 1496.2 vs 1904.9 ns/doc |
| shape-fair parse (`bench_parse_ab`) vs pugixml | ahead | **ahead on all six** — attr 713.6/662.7/448.9 vs 388.3/330.6/326.3 MB/s; text 2429.1/2347.3/1488.1 vs 1603.3/1584.1/592.8 MB/s |
| pipeline shapes vs libxml2 | ahead | **3.4–7.7x** — leptris/libxml2 0.130–0.289 |
| pipeline shapes vs pugixml | ahead / parity | metanorma 0.667 ahead · feed 0.620 ahead · extract 0.968 parity · config-validation **0.760 ahead** (v1.10.3, #2380; was 1.512 LOSS #2375) |
| zero-copy text (#2053) | adopt if it wins any row | **adopted 2026-11-16** — borrowed beats forced-copy: parse 2.66x, walk+read 2.39x |
| site standing frontier (1.10.3 M1 campaigns) | ≥ 1.00x | parity rows remain: attr-heavy parse 0.99x, M1 traversal 0.88x (levers tried, no gain) |

All 2026-12-18 candidates are closed (2026-12-19): #2375 fixed in
v1.10.3 (#2380, 0.760); #2376/#2377 re-measured at 1.10.3 — append
1.07x, set-attr 1.01x, entity-laden HTML 2.60x flipped (site campaigns
refreshed, leptris.github.io#231), attr-heavy 0.99x and M1 traversal
0.88x parity; macOS mutation cycle stays behind (PGO lever measured:
0.70x); leptris-py#424 fixed (#426/#427); leptris-ruby#722 closed
(adapter layer; Ox traversal spot-check ahead).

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
| XPath q0 / q1 / q2 | **528 / 656 / 528** | 320 / 320 / 352 | 448 / 64 / 448 |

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
| C3 | reproducible builds | **shipped** — `build-manifest.json` attached per release (hashes per platform + live binding pins; v1.10.3: rubygems 1.10.3.0, pypi 1.10.3.0, npm 0.1.111, crates_io 1.10.0) |
| C4 | security posture | **shipped 2026-10-21** — SECURITY.md (advisory channel, CVE process, hardening inventory) |
| C5 | the memory story documented | **shipped** — docs/guide/memory-model.md (arena/pool model, leak gates, borrowed-slice lifetime contract) |

---

## Gate D — Delivery & universality

| # | Surface | Last known (2026-12-18) |
|---|---|---|
| D1 | leptris-ruby / -py / -ts rides | **green** — lockstep; v1.10.3 rides: gem 1.10.3.0, PyPI 1.10.3.0, npm 0.1.111 (registry-verified by installing the published artifacts) |
| D2 | leptris-rs descriptor crate | **published** — `leptris-descriptor` live on crates.io; crate 1.10.0 |
| D3 | cross-runtime differential CI (= A6, wired) | **green** — `differential` workflow on main 8ab179a3: ruby == python == wasm == rust byte-identical (30-doc corpus) |
| D4 | migration surface documented | **shipped** — docs/guide/migrating-from-libxml2.md + nokogiri-compat surface |
| D5 | Cargo publish lane | **shipped** — OIDC-free trusted publishing (`crates-io-auth-action@v1`) in `.github/workflows/rust-release.yml`; publishes verified |
| D6 | system packaging | **in-repo, unsubmitted** (owner): homebrew/conan/debian formulas under `packaging/`; vcpkg consumable at the repo root |

Binding-face candidates: leptris-py#424 **closed** (leptris-py#426/#427
— CI traversal 3.02 µs vs ElementTree 4.52 µs = 1.50x; site
leptris.github.io#230); leptris-ruby#722 open (expanded-name reads
0.69x vs moxml; native-loop traversal 0.5x vs ox).

---

## Gate E — The seal

- E1 Gate A + B report zero reds (dated scoreboard) — Gate A met; Gate B:
  all candidates closed (2026-12-19); the two M1 parity rows and the
  macOS mutation row are recorded with their tried levers.
- E2 semver freeze, ABI stability policy, platform matrix doc — the
  export-surface gates (`SymbolExportCheck`, `export_surface_drift`,
  `ffi_mirror_drift`) are green on every push; the platform matrix
  (ILP32 x86 -m32, s390x big-endian qemu, arm64, macOS Intel/arm,
  windows) rides every train.
- E3 v1.0.0 through the release workflow — v1.0.0 shipped; the current
  line is **v1.10.15** (patch trains only: standing rule — never a new
  minor/major).

---

## The scoreboard of record (2026-12-18, v1.10.2; refreshed 2026-12-19, v1.10.3)

| Gate | Command | Last run | Verdict |
|------|---------|----------|---------|
| ctest | `ctest --test-dir build -j4` | 2026-12-17, 8ab179a3 | **green — 2946/2946** (2 skipped: platform-gated) |
| ASAN + Leak Check | `.github/workflows/asan.yml` | 2026-12-17 | **green** (Linux ASAN + macOS leaks) |
| ThreadSanitizer | `.github/workflows/tsan.yml` | 2026-12-17 | **green** |
| fuzz | `.github/workflows/fuzz.yml` | 2026-12-18 | **green** |
| Nightly Fuzzing | `.github/workflows/fuzz-nightly.yml` | 2026-12-18 | **green** |
| differential | `.github/workflows/differential.yml` | 2026-12-17 | **green** — byte-identical across ruby/python/wasm/rust |
| Benchmark | `.github/workflows/benchmark.yml` | 2026-12-17 | **green** — CI artifacts; latency table above + memory scorecard rows (`bench-matrix/*.yaml`) |
| Performance Gate | `.github/workflows/perf-gate.yml` | 2026-12-17 | **green** |
| XSD 1.1 manifest | `test_xsd11_conformance` | 2026-12-17 | **green — 2211/2211** |
| WHATWG | `test_html5lib` corpus (tree + verdict) | 2026-12-17 | **green — 1555/1555 both** |
| libxslt | `LibxsltSuite` | 2026-12-17 | **204 pass + 1 macOS skip (205 total)** |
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
| Issues | all repos | 2026-12-26 | every user-reported issue closed — leptris-ruby#759 (recover-lane entity-ref diagnostics) fixed in v1.10.15; #2439/#2440/#757/#761 closed; leptris-ruby#764 (stable `ruby:4.1-*` docker tags) and leptris-py#442 (PyPI size cap) open |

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

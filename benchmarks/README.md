# Leptris Performance Benchmarks

This directory contains performance benchmarks comparing Leptris against industry-leading XML libraries:
- **libxml2**: De facto XPath standard (used in Chrome, Firefox, Python lxml)
- **pugixml**: Fastest C++ DOM parser (zero-copy, excellent cache locality)

## Goals

**Phase 10 Mission**: Make Leptris the fastest XML library in C
- **≥1.2x faster than pugixml** in DOM operations
- **≥1.5x faster than libxml2** in XPath queries

## Directory Structure

```
benchmarks/
├── common/          # Shared utilities
│   ├── benchmark.h  # Benchmark harness API
│   ├── benchmark.c  # Timing and statistics
│   ├── test_data.h  # Test XML data declarations
│   └── test_data.c  # Embedded XML strings
├── dom/             # DOM operation benchmarks
│   ├── bench_leptris.c    # Leptris DOM tests
│   ├── bench_pugixml.cpp # pugixml DOM tests
│   └── bench_libxml2.c   # libxml2 DOM tests
└── xpath/           # XPath query benchmarks
    ├── bench_leptris.c    # Leptris XPath tests
    └── bench_libxml2.c   # libxml2 XPath tests
```

## Test Data

Three XML files represent realistic workloads:
- **Small** (~1KB): Micro-benchmarks, simple documents
- **Medium** (~10KB): Typical XML documents
- **Large** (~100KB): Stress testing, complex documents

## Building

```bash
# Enable benchmarks during configure
cmake -B build -S .. \
  -DLEPTRIS_BUILD_BENCHMARKS=ON \
  -DCMAKE_BUILD_TYPE=Release

# Build all benchmarks
cmake --build build
```

## Running Benchmarks

```bash
cd build/benchmarks

# DOM benchmarks
./bench_dom_leptris
./bench_dom_pugixml    # if pugixml available
./bench_dom_libxml2    # if libxml2 available

# XPath benchmarks
./bench_xpath_leptris
./bench_xpath_libxml2  # if libxml2 available
```

## Benchmark Design Principles

1. **Fair Comparison**: Same XML, same operations, same iterations
2. **Same Tree Shape (THE COMPARISON LAW)**: when benchmarking against
   pugixml, ALWAYS parse with `pugi::parse_default |
   pugi::parse_ws_pcdata`. pugixml's default DISCARDS whitespace-only
   text nodes, so an unflagged comparison lets pugixml skip building
   the nodes leptris must build — the row then measures a tree-shape
   handicap, not parser efficiency (on indented documents that is a
   ~2x node-count handicap, which is not a real gap). Every pugixml
   parse in this directory carries the flag; the only exceptions are
   rows whose OUTPUT LABEL says so (e.g. `DROP_WS` diagnostics, which
   exist to show the delta explicitly, never as a scoreboard claim).
   The same principle applies to any competitor option that changes
   the DOM content: configure the competitor to build the SAME tree,
   then compare speed.
3. **Realistic Workloads**: Representative of actual usage patterns
4. **Statistical Rigor**: Multiple runs, calculate mean/stddev/min/max
5. **Apples-to-Apples**: Measure equivalent operations only
6. **MECE Structure**: Each benchmark has single, clear purpose
7. **Code Placement Is Part of the Measurement (THE LAYOUT LAW)**: a
   parse row also measures WHERE the code lands. Two binaries built
   from the same loops with whole-program LTO differed by ~10% on
   `dom_parse_attr-heavy-5k` (417 µs vs 377 µs, paired and interleaved)
   while every parse function was instruction-identical — the toolchains
   align a function to 4 bytes by default, so an edit anywhere re-rolls
   every function's start address (#2306). The engine pins its parse
   hot path to a 64-byte boundary (`LEPTRIS_HOT`, in
   `src/leptris/common/port.h`) and this directory pins the harness loop
   that drives it (`BENCH_HOT`, in `matrix/bench_matrix.cpp`). Rules:
   * A difference under ~2% between two binaries that are not both
     pinned is not evidence of anything about the source.
   * A claim that a parity row is "unchanged" or "improved" needs a
     paired, interleaved, same-machine run of both binaries built with
     identical flags — never two separate runs, never a CI median against
     a baseline from another runner class.
   * When a row moves more than ~3% and no loop of its own changed, build
     a layout-control binary — the same tree with only the hot file
     reverted — and run the pair interleaved. If the control is as fast
     as the candidate, the source is innocent and the placement moved.
   * Do not pin to a page (4096) or larger: the run-time slide randomizes
     address bits from 14 up, so page-level pins move the row from run to
     run (measured: 370 µs in some rounds, ~390 µs in others).

## Scorecard refresh — 2026-12-30, main 83eccd34 (v1.10.28 source, issue #2492)

Re-baseline after the #2474/#2478/#2484/#2487/#2490 wave and the
1.10.20-1.10.27 trains. The host was under foreign load (load average
100-240 on 10 cores), so every row is **process CPU time**
(`CLOCK_PROCESS_CPUTIME_ID`), min of interleaved reps; the
`bench_matrix` rows are min of 3 runs x 120 iterations (wall-clock
harness, min reproducible to ~1% run to run). Apple M1 Max (arm64,
macOS 14.1.1), Release + LTO; pugixml 1.16 (Homebrew; CI pins 1.14),
libxml2 2.9.13 (SDK), libxslt 1.1.35 (SDK) / 1.1.43 (in-process via
lxml 6.0.2). The SSOT table is `docs/MISSION-PLAN.md` Gate B.

**#2567 follow-up (same day):** the bounded-census lane ceiling rose
from 1 MB to 8 MB, so multi-MB text-heavy documents skip the
standalone `count3_high` pre-scan (73% of the 2 MB text-only parse
CPU). Interleaved CPU-time A/B (5 reps, Release+LTO):
`dom_parse_text-heavy-2MB` 312.3-316.2 us -> 131.5-133.1 us (2.38x);
`bench_matrix` min-of-120 leptris 131-132 us against pugixml 654-659
us (4.98x) / libxml2 991-1026 us (7.67x) in the same runs; serialbench-c
parsing large 3.525 ms -> 2.594 ms (1.36x; 2.28x vs pugixml) and
parsing medium unchanged (186.5 vs 186.3 us CPU). Same-shape
element-dense 2 MB documents are unchanged (overflow fallback covers
counts past the 256K element cap). Other rows unchanged.

### `bench_matrix` (min of 3 runs x 120 iterations, min µs)

| row | leptris | pugixml | ratio | libxml2 | ratio |
|---|---:|---:|---:|---:|---:|
| dom_parse_text-heavy-2MB | 131.5 | 655.0 | 4.98x | 1008.0 | 7.67x |
| dom_parse_attr-heavy-5k | 327.3 | 401.8 | 1.23x | 7978.8 | 24.38x |
| dom_parse_pretty-ws-1MB | 1423.7 | 2330.7 | 1.64x | 23647.6 | 16.61x |
| dom_parse_catalog-5000 | 276.0 | 341.0 | 1.24x | 3639.5 | 13.19x |
| sax_parse_text-heavy-2MB | 86.0 | — | — | 863.0 | 10.03x |
| sax_parse_attr-heavy-5k | 820.0 | — | — | 2334.0 | 2.85x |
| sax_parse_pretty-ws-1MB | 2076.0 | — | — | 5986.0 | 2.88x |
| sax_parse_catalog-5000 | 471.0 | — | — | 1160.0 | 2.46x |
| serialize_attr | 336.2 | 646.9 | 1.92x | 2541.4 | 7.56x |
| serialize_text | 197.2 | 540.5 | 2.74x | 2663.1 | 13.50x |
| serialize_escape | 131.4 | 330.7 | 2.52x | 802.1 | 6.10x |
| serialize_ns | 263.4 | 514.2 | 1.95x | 2618.4 | 9.94x |
| serialize_pretty | 177.0 | 316.1 | 1.79x | 1362.4 | 7.70x |
| mutation_append_10k | 66.7 | 117.4 | 1.76x | 536.6 | 8.05x |
| mutation_append_10k_twocall | 76.9 | — | — | — | — |
| mutation_set_attr_2k | 17.0 | 36.5 | 2.15x | 8839.7 | 519.98x |
| xpath_q0 `//item[@cat='c3']` | 5.0 | 189.0 | 37.8x | 1685.0 | 337x |
| xpath_q1 `count(//item)` | 0.6 | 117.7 | 196x | 181.2 | 302x |
| xpath_q2 `//item[price > 50.00]` | 137.0 | 377.6 | 2.76x | 2355.9 | 17.20x |

`xpath_q0` matches the 500 catalog items whose `i % 10 == 3` (the
generator emits `cat='c0'..'c9'`; before #2574 the query asked for a
bare `@cat='3'` and matched nothing). Re-measured 2026-12-30 on main
984ec986 + #2574: leptris 5.0 µs vs pugixml 189.0 and libxml2 1685.0 µs
(min of 3 runs x 120 iterations; result 500 nodes verified).

`mutation` rows re-measured 2026-12-30 on main + #2570 (memo-fast
create, inline carve, shared call-free fresh splice, lazy name hash).
Interleaved CPU-time A/B (fresh Release+LTO builds, 8 pairs, medians):
`mutation_append_10k` 99.8 -> 66.7 µs (1.50x), two-call 86.8 -> 76.9 µs
(1.13x); the twin's append 8.77 -> 7.76 ns/child (1.13x), mutcycle
8.79 -> 7.90 ns/child (1.11x), append-uniq 13.98 -> 14.68 ns/child
(0.95x, ceiling recorded).

`serialize` rows re-measured 2026-12-30 on main + #2569 (fused
clean-text copy kernel with NEON/AVX2/scalar dispatch, fused
short-attribute emitter, close-tag qualified-name reuse, ns-cache and
whitespace-table fast paths). Paired interleaved CPU-time A/B
(mod/base, 12 reps x 250 iterations, median pair ratio): attr **0.942**,
text **0.675**, escape **0.994** (neutral — already 2.49x), ns
**0.920**, pretty **1.006** (the pretty-tree row is unchanged; the
indent=2 fixed-overhead penalty on small documents fell from the 1.95x
baseline to **1.33x** on `small.xml` and **1.48x** on a 12-element doc).

### Lane benches (CPU time, min of 5 interleaved reps)

| row | leptris µs | libxml2 µs | ratio |
|---|---:|---:|---:|
| DOM Parse + Root (~10 KB medium) | 4.50 | 40.94 | 9.10x |
| Tree Traversal | 0.72 | 0.79 | 1.10x |
| Attribute Access (100x) | 0.85 | 2.70 | 3.18x |
| Text Extraction (100x) | 0.63 | 6.87 | 10.90x |
| SAX small | 1.70 | 6.46 | 3.80x |
| SAX medium | 6.78 | 15.52 | 2.29x |
| XPath simple `//book` | 0.42 | 3.97 | 9.45x |
| XPath predicate `//book[@id='101']` | 0.34 | 13.43 | 39.50x |
| XPath `count(//book)` | 0.40 | 3.19 | 7.97x |
| XPath complex | 2.06 | 14.69 | 7.13x |
| XPath union `//book \| //magazine` | 0.55 | 3.83 | 6.96x |

`Tree Traversal` re-measured 2026-12-30 on main + #2571 (process CPU,
interleaved `bench_dom_leptris`/`bench_dom_libxml2` runs, min over 40
runs x 30000 iterations, host load ~150–240): leptris **0.72** vs
libxml2 0.79 µs (**1.10x**; paired base 0.77 → mod 0.72 µs). The win is
the `child_count == 0` leaf fast path in `leptris_element_first_child_any`
(child_count saturates at 65535 instead of wrapping) plus a one-branch
`leptris_tree_node_next_sibling` decode. Alignment-controlled
walk-shape probe (loop entry pinned to 64 B with 0/16/32/48-byte nop
shifts, 8 paired reps x 30000 iterations x 7 blocks): base min
0.462–0.556 µs (the #2306 layout lottery swings it ~20%) vs mod min
0.400–0.508 µs; mod/base median pair ratio **0.82–0.95** at every
alignment. Pure-walk block probe: leptris 0.40 vs libxml2 0.49 µs
(1.22x). Ceiling: the remaining walk cost is the element-name overflow
guard plus whitespace-sibling hops; a direct name pointer or
next-element-sibling edge needs a 36 B element-layout change (owner
decision).

### Mutation / append (`bench_append_attr_pugixml` CPU-time twin, LTO)

append **7.76 vs 16.4 ns/child (2.11x)**; append-uniq **14.68 vs 19.4
(1.32x)**; mutcycle **7.90 vs 12.48 ns/child (1.58x)**; attr-dense
parse+read every attribute **1226.3 vs 1230.7 ns/doc (1.00x parity)**
(min of 5 reps of 20k docs; pugixml 1.16). #2570 re-probe: interleaved
CPU-time A/B on fresh Release+LTO builds (8 pairs) — append 8.77 ->
7.76, mutcycle 8.79 -> 7.90, append-uniq 13.98 -> 14.68 (0.95x; the
memo fast path targets repeated-name rows, distinct names stay on the
carve path — recorded ceiling).

### XSLT scorecard (CPU best of 9; libxslt 1.1.43 via lxml 6.0.2)

| row | leptris | libxslt | ratio |
|---|---:|---:|---:|
| dispatch 2000 books | 0.90 ms | 2.91 ms | 3.23x |
| dispatch-heavy 120 templates / 2400 elements | 1.27 ms | 3.23 ms | 2.54x |
| pred-pattern dispatch 120 templates / 2400 items | 1.33 ms | 34.02 ms | 25.6x |
| value-of x50000 | 0.94 ms | 9.12 ms | 9.69x |
| transform `//book[@price>100]` fan | 26.1 µs | 217.6 µs | 8.32x |
| subtree copy 100 books | 0.025 ms/copy | 0.100 ms/copy | 4.00x |

### serialbench-c xml + xslt legs (CPU-time twin, min of 5 interleaved reps)

Leptris is the static no-LTO build (matches the serialbench-c CI
configuration); libxml2 2.9.13 SDK, libxslt 1.1.35 SDK, pugixml 1.16.

| op | leptris | libxml2 | ratio | pugixml | ratio |
|---|---:|---:|---:|---:|---:|
| parsing medium | 0.196 ms | 2.057 ms | 10.5x | 0.311 ms | 1.59x |
| parsing large | 2.594 ms | 31.52 ms | 12.15x | 5.917 ms | 2.28x |
| generation medium | 0.400 ms | 3.14 ms | 7.8x | 0.675 ms | 1.69x |
| generation large | 6.836 ms | 46.88 ms | 6.9x | 11.687 ms | 1.71x |
| xpath medium (3 queries) | 0.562 ms | 3.17 ms | 5.64x | 0.812 ms | 1.45x |
| xpath large (3 queries) | 8.494 ms | 47.75 ms | 5.62x | 13.283 ms | 1.56x |

XSLT leg (`transform.xsl`, compile+apply; samples are 10/3/1
iterations): small **0.149 vs 0.421 ms (2.83x)**, medium **3.297 vs
11.647 ms (3.53x)**, large **16.609 vs 60.022 ms (3.61x)**. `xslt30`
(`transform30.xsl`, `xsl:iterate`; libxslt cannot run it): leptris
parse+compile+apply **0.233 / 6.597 / 27.491 ms** on small/medium/large
(was 0.290 / 7.97 / 32.4 before #2572; large was 8800 ms before
#2475/#2490).

### Binding rows at 1.10.27

- **Ruby** (CI artifact `ruby-benchmark-results-ubuntu-latest`, run
  52695774817, gem 1.10.27.0, x86_64-linux, Ruby 3.4.13, nokogiri
  1.20.0): all nine rows win — parse-small 6.52 vs 14.35 µs (2.20x),
  parse-medium 14.29 vs 207.4 µs (14.51x), xpath-count 5.32x,
  xpath-nodeset 3.27x, xpath-predicate 16.69x, xpath-complex 7.00x,
  xpath-union 6.52x, traverse 288.1 vs 486.97 µs (1.69x), serialize
  13.68 vs 79.24 µs (5.79x).
- **Python**: the dispatched `python-benchmark` run was still queued at
  refresh time; the local matrix run flagged itself `CONTENDED` under
  the host load and is not recorded.
- **TypeScript**: the ts benchmark workflow fails the wasm zero-warning
  gate on a `-Wcomment` warning in `src/leptris/xpath/parser.c:3433`
  (introduced in v1.10.27; fixed in #2565), so no artifact exists yet.

## DOM Benchmarks

Tests core DOM operations:
1. **Parse + Root**: `parse(xml) + get_root()`
2. **Tree Traversal**: Depth-first walk of entire tree
3. **Attribute Access**: Get attribute by name (repeated)
4. **Text Extraction**: Get text content (repeated)
5. **Child Iteration**: Iterate all children (repeated)

## Decomposition Benchmark (`benchmark_decomp`)

Isolates WHERE parse time goes by holding document size constant while
varying node density (and vice versa). This is the benchmark that
answers "is the gap time or throughput?" — run it before concluding
anything from mixed-shape numbers.

| Probe | Shape | What it isolates |
|---|---|---|
| P1 | one element, ~2MB entity-free text | pure text-streaming throughput (zero-copy views vs in-situ copying) |
| P2 | 100k tiny `<a/>` | per-element cost: scan, struct stores, wiring |
| P3 | 50k attributes (5k elements x 10) | per-attribute cost: the name/`=`/value sub-scans + struct fields |
| P4 | 25k `<i>ab</i>` | per-text-node cost |
| P5 | P2's shape scaled 117KB -> 937KB | size-scaling curve: separates fixed/setup costs and cache-footprint effects from per-node costs |
| P6 | pretty-printed (`  <a/>\n`) | whitespace-only text nodes (one per element) |
| P6b | P6 with `LEPTRIS_PARSE_DROP_WS_TEXT` | pugixml-default whitespace semantics |

Readings (2026-08-19/20, Apple Silicon, min-of-30, pugixml anchored
in-process): text streaming **leptris wins ~3x** (zero-copy views);
per-element and per-text-node **parity**; attributes **~1.5x** (the
one structural gap); the small-document ratio is ~1.6x falling to
~1.2x by ~1MB — a cache-footprint effect; P6 pretty-ws ~1.6-1.7x
default, **~1.35x with DROP_WS** (the corpus gap's hidden driver).

Method note: ratios here are only comparable within one process
run; re-run both sides together, take minima, and prefer medians
when the machine is loaded.

## SAX Benchmark (`benchmark_sax`)

SAX-mode parse: leptris events vs libxml2 SAX2 (pugixml has no SAX interface,
so libxml2 is the streaming reference). No-op handlers on both sides — the
measurement is pure scan + callback dispatch with no tree construction.

Readings (2026-08-20, Apple Silicon, min-of-30): leptris wins every corpus
shape — small 0.40x, xsdtest 0.77x, large 0.92x, workflow 0.94x, catalog
0.93x. (Before round 14 removed a per-element malloc+free from the element
frame, large/catalog ran at 1.03-1.10x — a comment claiming the allocator
was "under 1% of parse time" was off by an order of magnitude; always
measure.)

## XPath Benchmarks

Tests query performance:
1. **Simple Path**: `//book` (find all books)
2. **Predicate**: `//book[@id='1']` (find by attribute)
3. **Function**: `count(//book)` (count elements)
4. **Complex Query**: `//book[price > 30]/title` (predicate + navigation)
5. **Union**: `//book | //magazine` (union operator)

## Dependencies

**Required**:
- Leptris library (always built)

**Optional** (gracefully disabled if missing):
- libxml2 (via pkg-config)
- pugixml (via CMake find_path/find_library)

Install on macOS:
```bash
brew install libxml2 pugixml
```

Install on Ubuntu/Debian:
```bash
sudo apt-get install libxml2-dev libpugixml-dev
```

## Output Format

Each benchmark reports:
- **Mean**: Average time per iteration (microseconds)
- **Stddev**: Standard deviation
- **Min/Max**: Fastest and slowest runs
- **Speedup**: Comparison factor vs competitor

Example output:
```
Leptris DOM Benchmarks (Medium XML, 1000 iterations)
====================================================

Parse + Root:
  Mean:   12.34 µs
  Stddev:  0.56 µs
  Min:    11.80 µs
  Max:    15.20 µs

vs pugixml: 1.25x faster ✓
vs libxml2: 2.10x faster ✓
```

## Troubleshooting

**libxml2 not found**:
- Install via package manager
- Or disable with `-DLEPTRIS_BUILD_BENCHMARKS=OFF`

**pugixml not found**:
- Install via vcpkg: `vcpkg install pugixml`
- Or disable with `-DLEPTRIS_BUILD_BENCHMARKS=OFF`

**Benchmarks crash**:
- Verify XML is valid
- Check library API usage in benchmark code
- Add debug printf to isolate issue

## Performance Targets

### DOM Operations (vs pugixml)
- Parse + Root: ≥1.2x faster
- Tree Traversal: ≥1.2x faster
- Attribute Access: ≥1.2x faster
- Text Extraction: ≥1.2x faster
- Child Iteration: ≥1.2x faster

### XPath Queries (vs libxml2)
- Simple Paths: ≥1.5x faster
- Predicates: ≥1.5x faster
- Functions: ≥1.5x faster
- Complex Queries: ≥1.5x faster
- Union Operator: ≥1.5x faster

## Contributing

When adding new benchmarks:
1. Use the benchmark harness in `common/benchmark.h`
2. Follow MECE principles (one operation per test)
3. Use shared test data from `common/test_data.h`
4. Document expected performance characteristics
5. Update this README with new benchmarks

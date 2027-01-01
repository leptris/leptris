# benchmarks/simdxml — the "beat simdxml" harness

Target: beat **simdxml** (Rust, `github.com/simdxml/simdxml` 0.2.1 —
"SIMD-accelerated XML parser with full XPath 1.0 support") on its own
published shapes, while keeping leptris's conformance and breadth. This
directory is the phase-1 deliverable: shape generators, a parse/query driver
with CPU-time timing, a CLI end-to-end timer, and the measured baseline.

```
benchmarks/simdxml/
├── gen_shapes.py      deterministic shape generators (attrheavy, patent,
│                      textheavy, SVG, PubMed-like 195 MB, DBLP-like 256 MB)
├── bench_simdxml.cpp  parse-only + end-to-end query driver (leptris DOM /
│                      in-place / SAX / pull / bulk-records, pugixml, libxml2)
├── bench_cli.py       CLI end-to-end timer (leptris xpath -c vs sxq -c vs
│                      pugixml-xpath vs xmllint), child CPU time via wait4
├── run.sh             orchestrator (generates shapes under build/, runs all rows)
└── CMakeLists.txt     bench_simdxml target (pugixml + libxml2 optional)
```

## Build and run

```sh
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release -DLEPTRIS_BUILD_BENCHMARKS=ON \
      -DLEPTRIS_BUILD_CLI=ON
cmake --build build --target bench_simdxml

# fixtures go to build/simdxml-bench-data (gitignored; ~1.4 GB when complete)
./benchmarks/simdxml/run.sh                  # parse + query rows
./benchmarks/simdxml/run.sh --parse          # parse-only rows
./benchmarks/simdxml/run.sh --query          # query rows

# optional real-corpus rows (the actual simdxml benchmark files)
PUBMED_XML=/path/pubmed26n0001.xml ./benchmarks/simdxml/run.sh --query

# optional reference binaries: simdxml's sxq + pugixml-xpath shim, and an
# in-process simdxml timer (same CPU-time protocol; not committed)
SXQ=/path/sxq PUGIXML_XPATH=/path/pugixml-xpath \
SIMDXML_INPROC=/path/simdxml-parsebench \
  ./benchmarks/simdxml/run.sh --cli

# structural index (docs/STRUCTURAL-INDEX.md): the `leptris_index` parse
# and query rows ride the same run.sh invocations above; footprint stats:
./build/benchmarks/simdxml/bench_simdxml index <file> [--label L]
./build/benchmarks/simdxml/bench_simdxml sizes    # LeptrisIndexTag = 16
```

The `leptris_index` rows use the structural index parse
(`leptris_index_parse` — flat arrays, no DOM) and the index query facade
(`leptris_index_eval`: `//name`, `count(//name)`, `string(//name[1])`,
`contains(string(//name[1]), 'lit')`). The `index <file>` mode prints
`tags attrs texts miscs names` plus the measured bytes per tag
(core / side tables+buffer / total / input bytes).

Phase-3 tools ride the same commands: `leptris_index_borrow` (borrowed
input, no copy), `leptris_index_par` (`leptris_index_parse_parallel`, 4
threads) as parse rows, and `leptris_index_stream`
(`leptris_index_stream_eval` — one-scan scalar pushdown for
`count()`/`string()`/`contains()`, no index tables) as a query row. See
`docs/STRUCTURAL-INDEX.md` for their measured numbers.

Phase-10 additions:
- parse rows `leptris_index_par2`, `leptris_index_par8` (2/8 threads) and
  `leptris_index_par_borrow` (4 threads over borrowed input) — pass them
  with `--tools`, e.g.
  `./build/benchmarks/simdxml/bench_simdxml parse FILE --tools leptris_index,leptris_index_par2,leptris_index_par,leptris_index_par8,leptris_index_par_borrow`.
- `bigquery <file> <expr> [--label L] [--rounds R] [--threads N]`:
  mmap'd large-file end-to-end rows (POSIX only). Parses with
  `LEPTRIS_INDEX_BORROW_INPUT` (no input copy), times parse and eval
  separately, and reports median/min wall + CPU for `leptris_index_mmap`
  (single-thread), `leptris_index_mmap_par` (default 4 threads) and
  `leptris_index_stream` (scalar expressions). Used for the 4 GB
  synthetic DBLP measurement in `docs/STRUCTURAL-INDEX.md` phase 10
  (inputs above `0xFFFFFF00` were rejected then; the phase-11 segmented
  index below accepts them).

Phase-11 additions:
- The structural index now accepts inputs above `0xFFFFFF00` bytes
  (4 GiB − 256) through the segmented layout: canonical 256 MiB
  segments, segment-relative uint32 offsets plus small per-record
  segment side bytes (the 16-byte `LeptrisIndexTag` core is unchanged),
  and 64-bit absolute-offset accessors
  (`leptris_index_is_segmented`, `leptris_index_segment_count/base`,
  `leptris_index_tag_open_offset`/`tag_end_offset`,
  `leptris_index_attr_name_offset`/`attr_value_offset`,
  `leptris_index_text_offset`/`misc_offset`/`name_offset`). Single-
  thread segmented parse scans each segment directly into the
  destination tables; parallel parse scans one part per segment and
  merges, producing byte-identical tables. `bigquery` therefore works
  unchanged on a 5.1 GB input (about 1 TiB / 255 segments is the
  supported maximum; larger inputs, or a single token longer than a
  segment limit, report `unsupported`).
- 5.1 GB synthetic DBLP fixture: 19 copies of the `dblp_like_256mb`
  body wrapped in one `<dblp>` root (5,100,278,905 bytes, 15,135,666
  `<article>`) — generated under `build/simdxml-bench-data/`, not
  committed. Measured rows and the sparse-file boundary/wide-offset
  tests are in `docs/STRUCTURAL-INDEX.md` phase 11.

`run.sh` knobs: `ROUNDS` (default 5), `TIMEBOUND` (wall-clock seconds per
`bench_simdxml` run, default 180 — passed as `--timebox`), `CLI_TIMEOUT`
(per-subprocess timeout in `bench_cli.py`, default 60).
`bench_simdxml` itself hard-caps iterations-per-round at **200** and honours
`--timebox SECS` mid-round, so no tool can spin for hours on a loaded machine.
The external `SIMDXML_INPROC` calls are wrapped in a portable wall-clock
timebox (`tb()` in `run.sh`), so a slow simdxml evaluation cannot hang.

## Methodology

- **CPU time, not wall time.** The machine this baseline was collected on had
  a load average of ~200 across other sessions (10 cores), so wall-clock is
  dominated by descheduling. Every row reports the **median and min per-iteration
  CPU time** (`getrusage(RUSAGE_SELF)`; child `rusage` for the CLI timer), plus
  wall time for reference. Ratios between tools measured in the same session
  are meaningful; absolute times are slightly inflated vs an idle machine.
- One timed calibration iteration picks K (≈30 ms CPU per round, K ≤ 200);
  `--rounds` rounds of K iterations each; median per-iteration time reported.
- Parse-only = parse + free, nothing else. Query e2e = parse a fresh document +
  evaluate a pre-compiled expression (node-set count / scalar), free everything.
  libxml2 has no cached-compile equivalent here that changes the result; its
  `xmlXPathCompile` is hoisted the same way.
- CLI end-to-end = one subprocess per measurement: file read + parse + XPath +
  output to a temp file (byte-counted). `leptris xpath -c FILE EXPR` vs
  `sxq -c EXPR FILE` vs `pugixml-xpath EXPR FILE` vs `xmllint --xpath EXPR FILE`.
- Machine: **Apple M1 Max**, 64 GB, macOS 14, Apple clang (`/usr/bin/cc`),
  Release build. Competitor versions: **pugixml 1.16** (Homebrew),
  **libxml2** (macOS SDK), **simdxml 0.2.1** (built from source at
  github.com/simdxml/simdxml, `cargo build --release -p simdxml-cli`, plus a
  small in-process timer linked against the `simdxml` crate).

### Shapes

Two fixture sources, both measured:

1. **Our synthetic fixtures** (`gen_shapes.py`, deterministic seed) — committed
   as generators, materialised under `build/simdxml-bench-data/`:
   `tiger_69kb.svg`, `patent_1mb.xml`, `patent_10mb.xml`, `attrheavy_1mb.xml`,
   `attrheavy_10mb.xml`, `textheavy_1mb.xml`, `pubmed_like_195mb.xml` (204 MB),
   `dblp_like_256mb.xml` (268 MB).
2. **simdxml's own fixtures** (simdxml repo `testdata/`): `tiger.svg` (68.6 KB),
   `patent-us.xml` (88 KB), `attrheavy_large/xlarge` (1 MB / 10 MB),
   `patent_large/xlarge`, `textheavy_large`, `nested_large`, and the real
   **PubMed baseline `pubmed26n0001.xml` (195,452,577 bytes)** downloaded from
   NCBI FTP exactly as simdxml's `bench/download-corpora.sh` does. The real
   DBLP 5.1 GB file was not downloaded (disk headroom); `dblp_like_256mb` is
   the extrapolation shape (5.1 GB ≈ 19×).

## Baseline (Apple M1 Max, CPU-time medians)

### Parse-only (ms per parse, MB/s in parentheses)

| shape | bytes | leptris DOM | pugixml 1.16 | libxml2 | simdxml 0.2.1 | leptris vs simdxml | leptris vs pugixml |
|---|---|---|---|---|---|---|---|
| tiger.svg | 68,630 | 0.0415 (1576) | 0.0337 (1944) | 0.338 (194) | 0.0281 (2333) | 0.68× | 0.81× |
| patent-us.xml | 87,997 | 0.0820 (1023) | 0.0616 (1363) | 0.573 (147) | 0.0827 (1015) | 1.01× | 0.75× |
| attrheavy 1 MB | 1,055,679 | 0.721 (1396) | 0.739 (1362) | 13.29 (76) | 0.2986 (3371) | **0.41×** | 1.02× |
| patent 1 MB | 1,050,159 | 0.309 (3237) | 0.441 (2271) | 3.59 (279) | 0.3369 (2973) | **1.09×** | **1.43×** |
| textheavy 1 MB | 1,048,978 | 0.1537 (6507) | 0.3187 (3139) | 1.129 (886) | 0.0544 (18388) | 0.35× | **2.07×** |
| nested 1 MB | 1,060,711 | 0.426 (2372) | 0.639 (1583) | 3.30 (307) | 0.3528 (2867) | 0.83× | **1.50×** |
| attrheavy 10 MB | 10,555,759 | 9.04 (1114) | 9.83 (1024) | — | 3.71 (2717) | **0.41×** | 1.09× |
| patent 10 MB | 10,490,071 | 6.09 (1642) | 4.82 (2075) | — | 3.84 (2603) | 0.63× | 0.79× |
| PubMed real 195 MB | 195,452,577 | 389.0 (479) | 223.4 (834) | — | 230.0 (811) | 0.59× | 0.57× |
| pubmed_like 204 MB | 204,475,966 | 298.3 (654) | 243.8 (800) | — | 266.6 (732) | 0.89× | 0.82× |
| dblp_like 268 MB | 268,435,783 | 617.3 (415) | 475.1 (539) | — | 448.7 (570) | 0.73× | 0.77× |

`leptris vs X` > 1 means leptris is faster than X.

Other leptris parse surfaces (CPU ms):

| shape | DOM | in-place (memcpy + parse_inplace) | SAX (no-op handler) | pull drain | bulk SAX records |
|---|---|---|---|---|---|
| tiger.svg | 0.0415 | 0.0568 | 0.0794 | 0.136 | **unsupported** |
| patent-us.xml | 0.0820 | — | 0.0869 | 0.256 | **unsupported** |
| attrheavy 1 MB | 0.721 | 0.978 | 1.537 | 3.26 | **unsupported** |
| patent 1 MB | 0.309 | 0.623 | 0.420 | 1.56 | **unsupported** |
| attrheavy 10 MB | 9.04 | 8.96 | — | — | **unsupported** |
| PubMed real 195 MB | 389–488 | **340** | — | — | **unsupported** |

The bulk SAX records lane (`leptris_sax_records_parse`, the only flat-index
surface today) returns `LEPTRIS_ERROR_NOT_SUPPORTED` on every real-world
fixture — it rejects the XML declaration, comments, xmlns and DOCTYPE — so
there is currently **no structural-index parse path usable on real documents**.
That is the single largest architectural gap vs simdxml.

### End-to-end query (parse + evaluate, CPU-time medians, ms)

| shape | expression | leptris | pugixml | libxml2 | simdxml | leptris vs simdxml |
|---|---|---|---|---|---|---|
| attrheavy 1 MB | `//record` (7045) | 0.807 | 0.738 | 15.29 | 0.344 | 0.43× |
| attrheavy 10 MB | `//record` (69979) | 8.815 | 15.24 | 160.3 | 4.839 | 0.55× |
| patent 1 MB | `//claim` (2153) | 0.453 | 0.479 | 3.92 | 0.339 | 0.75× |
| PubMed real 195 MB | `//MeshHeading` (330054) | 423.2 | 235.1 | 1662.5 | 258.6 | 0.61× |
| PubMed real 195 MB | `count(//MeshHeading)` | 450.7 | 253.8 | 1918.9 | 372.1 | 0.83× |
| PubMed real 195 MB | `contains(string(//MeshHeading[1]), 'x')` | 570.5 | 316.2 | ✗ (nodeset limit) | 414.0 | 0.73× |
| pubmed_like 204 MB | `//MeshHeading` (346065) | 358.9 | 299.8 | — | 260.7 | 0.73× |
| dblp_like 268 MB | `//article` (796614) | 688.3 | 603.6 | — | 514.4 | 0.75× |

Query evaluation itself is cheap for leptris (e.g. PubMed: 389 ms parse →
423 ms e2e, +34 ms for 330K nodes); the gap is the parse side. simdxml's
scalar `count()` pays ~+140 ms over its parse (372 vs 230 ms) and `contains()`
~+185 ms (414 ms), so leptris's `count()` is only 1.21× behind and `contains()`
1.38× behind despite the slower parse.

### CLI end-to-end (child CPU time, median ms, 3 runs)

| shape / query | leptris `xpath -c` | sxq `-c` | pugixml-xpath | xmllint |
|---|---|---|---|---|
| attrheavy 10 MB `//record` | 20.79 | 18.52 (min 16.94) | 22.30 | 264.8 |

On the CLI the gap to `sxq` is much smaller than in-process (1.12×) because
process startup and file I/O dominate; `sxq` mmaps the file and parses
borrowed bytes, while the leptris CLI reads the file into a buffer and
`leptris_parse_string` copies it again. (PubMed CLI row timeboxed: xmllint
serialising 330K nodes did not finish within the 60 s per-run timeout on this
loaded machine — `libxml2`'s API path also hits the XPath nodeset limit on
`//MeshHeading`.)

### Against the published simdxml numbers (M4 Max) — machine caveat

simdxml's README numbers were taken on an **M4 Max**. On this **M1 Max** the
same locally-built simdxml measures: PubMed 195 MB parse 230 ms (README 136),
attrheavy 1 MB 0.299 ms (README 216 µs), tiger 69 KB 0.028 ms (README 20 µs),
`//record` 10 MB e2e 4.84 ms (README 7.8), `//MeshHeading` 195 MB 258.6 ms
(README 130). The M1 Max is roughly 1.5–1.7× slower than the M4 Max on
memory-bound parsing, so the issue's target table (defined on M4 Max numbers)
is **not** directly comparable to the M1 Max rows above; the same-machine
ratios in the tables are the actionable baseline, and the M4-class targets
should be checked on matching hardware. On same-machine ratios, leptris
already beats simdxml on **patent 1 MB** (1.09×) and pugixml on patent 1 MB
(1.43×), textheavy (2.07×) and nested (1.50×).

## Profile findings (leptris DOM parse, `sample` while looping)

### PubMed real 195 MB (389 ms, 5338 samples)

| function | samples | share | what it is |
|---|---|---|---|
| `leptris_utf8_valid_neon` | 2041 | **38%** | standalone full-buffer UTF-8 validation — triggered because PubMed contains non-ASCII bytes (`census_saw_high`); a second full pass over 195 MB |
| `direct_parse_internal` inlined scan loop | 1364 | 26% | tag/text walk, name handling, node creation |
| `_platform_memmove` (2 calls, from `direct_parse_internal`) | 1217 | **23%** | the census copy into scratch (195 MB) **and** the pristine copy (195 MB) — PubMed contains `&`/whitespace so `can_skip_pristine` is false |
| `dp_parse_attrs` | 382 | 7% | attribute parse |
| `dp_elem_refill` → `memset` | 152 | 3% | touching newly grown element-block pages |
| `leptris_text_scan_run_neon` | 120 | 2% | text-run scan |
| `leptris_decode_entities_view` + `decode_entity` | 17 | 0.3% | entity refs |

### attrheavy 10 MB (9.04 ms, 2682 samples)

| function | samples | share | what it is |
|---|---|---|---|
| `leptris_text_count3_high_neon` | 995 | **37%** | standalone whole-document count3_high pre-scan (`<`, `"`, `'`, high bytes, `&`, whitespace counts) — the 8 MB bounded-census ceiling (#2567) means 10 MB docs pay this separate pass on top of the copy |
| `dp_page_loop` → `dp_pl_multi_attr` → `dp_parse_attrs` | 763 | 28% | attribute parsing (8 attrs per record) |
| `dp_page_loop` inline | 428 | 16% | element loop / name handling |
| `_platform_memmove` | 490 | **18%** | the census copy of the input (10 MB) |

`leptris_parse_string_inplace` skips both copies and the census pre-scan (its
single pass is the copy-less parse): PubMed drops 389 → 340 ms, attrheavy 10 MB
9.04 → 8.96 ms.

## Top bottlenecks → levers → phases (effort estimates)

| # | bottleneck (evidence) | lever | phase | effort |
|---|---|---|---|---|
| 1 | No index/scan mode usable on real docs (records lane rejects xml decl/xmlns/comments; sizes 44 B/rec + 20 B/attr) | **Structural index mode** (`LEPTRIS_PARSE_INDEX`): widen the flat record table to full XML (PI/comment/DOCTYPE/xmlns/entities), shrink to ~16 B/tag (u32 off, u8 kind, u16 depth, u32 parent/next, text range, name id), evaluate XPath 1.0 over index indices (bytecode VM reuse) | Phase 2 | 3–5 days |
| 2 | UTF-8 validation is a separate 38% pass on any doc with non-ASCII bytes (PubMed) | fuse validation into the census copy / text scan (validate runs where the scan already walks); or fast-path ASCII chunks skip | Phase 3 (fuse into phase 1 of code) | 1–2 days |
| 3 | Large docs (>8 MB ceiling) pay a standalone count3_high pre-scan (37% attrheavy 10 MB) + full copy (18%) | raise/remove the 8 MB bounded-census ceiling using the capped-bounds approach; widen NEON 16 B to 32 B AVX2 / 64 B unrolled NEON for count3 and copy-census; in-place parse path for CLI/mmap | Phase 3 | 1–3 days |
| 4 | Two full-input copies on docs with `&`/valws (pristine copy, 23% PubMed) | avoid the pristine copy: copy-on-write / re-materialise only the modified views, or parse from a caller-owned mmap (in-place) | Phase 3 | 2–3 days |
| 5 | Attribute parse 28% attr-heavy; DOM materialises attr nodes | SIMD quote/value masking in `dp_parse_attrs`; in index mode store only `(off,len)` views | Phase 2/3 | 1–2 days |
| 6 | Element-block refill memset 3% (PubMed) | first-touch avoidance / block reuse | Phase 3 | 0.5 day |
| 7 | Single-threaded parse vs simdxml's 4-thread 92 ms (PubMed) | parallel chunk parse at element boundaries for index mode (and optionally DOM) | Phase 5 | 2–4 days |
| 8 | CLI: leptris reads + copies while sxq mmaps | mmap + in-place parse in `leptris xpath`; query pushdown for `-c`/scalar | Phase 6 | 1 day |
| 9 | Records lane is 44 B/record (not 16) | pack index record to 16 bytes (drop line/start_tag_end from the hot array into side tables) | Phase 2 | 0.5 day |

Expected effect (from the profile shares, same-machine): fused census +
validation + copy elimination ≈ 1.5–1.8× on PubMed-class docs and attrheavy
10 MB (389 → ~230–260 ms; 9.0 → ~5 ms); the structural index mode with SIMD
attribute skipping is what closes the remaining attrheavy / textheavy gap to
simdxml (2.4× / 2.8× today); parallel parse closes the 4-thread PubMed target.

## Next phases (recommended order)

1. **Index mode skeleton + widened records lane** — full-XML record table,
   16 B/tag packing, XPath 1.0 evaluation over index indices; benchmark against
   `//record`, `//MeshHeading`, `//article`, `count()`, `contains()`.
2. **Fused first pass** — merge count3/census/UTF-8 validation into the copy
   (and into the scan in index mode); remove the 8 MB ceiling; 32 B AVX2 +
   unrolled NEON kernel.
3. **Pristine-copy elimination + in-place/mmap CLI**.
4. **Parallel parse** (index mode first).
5. Run on x86_64 AVX2 and an M4-class machine to reproduce the issue targets.

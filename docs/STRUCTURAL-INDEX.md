# Structural index — the flat, DOM-free parse mode

Phase 2 of leptris/leptris#2611 ("beat simdxml"). The structural index scans a
whole document once and writes flat arrays instead of building DOM nodes —
the same two-pass-structural-index idea simdxml adapts from simdjson, over the
full XML 1.0 grammar and on libleptris's C99 core.

## Files

| file | role |
|---|---|
| `src/include/leptris/index/index.h` | public API (records, accessors, query facade) |
| `src/leptris/index/index.c` | scanner + accessors + string-value + eval facade |
| `test/index/test_index.cpp` | gtest suite (shape, all node kinds, DOCTYPE subset, malformed, footprint, facade) |
| `benchmarks/simdxml/` | harness: `leptris_index` parse row, `leptris_index` query row, `index <file>` stats |

## Memory layout

The index is a set of flat arrays owned by one `LeptrisIndex` handle, all
views are `(off, len)` byte ranges into one parser-owned copy of the input
(`buf`, `len + 1` bytes, NUL-terminated). No per-node pointers, no per-node
headers, no per-node allocation.

### Element record — 16 bytes (`LeptrisIndexTag`)

```c
typedef struct LeptrisIndexTag {
    uint32_t name_id;    /* interned name-table index              */
    uint32_t parent;     /* parent tag index; NONE for the root    */
    uint32_t open_off;   /* byte offset of the '<' opening the tag */
    uint32_t end_off;    /* byte offset past the closing '>'       */
} LeptrisIndexTag;       /* == 16 bytes */
```

Records are in document (pre-order) order and `open_off` is **strictly
increasing**, which is what lets every other relation be derived without a
single extra per-tag byte:

| relation | derivation |
|---|---|
| subtree of tag `i` | contiguous range `i .. subtree_end(i)-1`, where `subtree_end(i)` = first tag `j` with `open_off[j] >= end_off[i]` (binary search) |
| first child of `i` | `i + 1` when `parent[i + 1] == i` |
| next sibling of `i` | `j = subtree_end(i)` when `j < n` and `parent[j] == parent[i]` (`leptris_index_next_sibling`) |
| depth of `i` | length of the parent chain (`leptris_index_depth`) |
| element end | `end_off` (self-closing `<a/>`: `open_off + 4`; the last byte before `end_off` is `>`) |

**Core footprint: 16 bytes per element tag, exactly** (`sizeof(LeptrisIndexTag)`
has a `_Static_assert`). The DOM node is 36 bytes; simdxml claims ~16 B/tag.

### Side tables (proportional to tags / attributes / text, not per-tag headers)

| table | record | bytes |
|---|---|---|
| attributes | `LeptrisIndexAttr { owner, name_off, name_len, value_off, value_len, flags }` | 24 |
| text runs | `LeptrisIndexText { owner, off, len, kind }` (`CHARACTER` / `CDATA`) | 16 |
| misc markup | `LeptrisIndexMisc { kind, owner, off, len }` (XML decl / comment / PI / DOCTYPE) | 16 |
| names | `LeptrisIndexName { off, len }` — one per DISTINCT element qname | 8 |

- Attribute records are in document order and therefore `owner` is ascending;
  `leptris_index_element_attrs(idx, tag, &n)` binary-searches the owner.
- Text runs are in document order; `owner` is the enclosing element tag index
  (`LEPTRIS_INDEX_NONE` outside the root).
- Element names are interned once through an open-addressing hash table kept
  beside the name table (rehashed at 70 % load); `leptris_index_name_id` looks
  up by qname, `leptris_index_name_str` reads back.

## Grammar coverage

The scanner (`idx_scan` in `index.c`) accepts the full XML 1.0 document grammar:

- XML declaration (`<?xml ...?>`), optional UTF-8 BOM;
- elements with start/end/self-closing tags;
- attributes in single or double quotes (raw value ranges preserved; flags
  `HAS_ENTITY` (`&`) and `HAS_WS` (literal `\t\n\r`) recorded);
- character data runs (between markup; references left raw);
- CDATA sections (text run with `kind = CDATA`; content literal);
- comments and processing instructions (misc table; owner = enclosing element);
- `<!DOCTYPE ...>` with optional `SYSTEM` / `PUBLIC` external IDs and an
  internal subset containing markup declarations, comments, PIs and quoted
  material (including `>` inside quote values);
- entity/character references are **not** expanded in the tables; the five
  predefined entities and numeric character references are decoded on demand
  by `leptris_index_string_value`.

Namespaces are not resolved: names are the qualified names as written.
Malformed input — mismatched or missing end tag, unclosed element, unterminated
quote / comment / CDATA / PI / DOCTYPE, second root element, non-whitespace
text outside the root, malformed start tag — returns `LEPTRIS_ERROR_PARSE`.
Inputs larger than 0xFFFFFF00 bytes (4 GiB - 256) are parsed into a
segmented index (phase 11; see that section) on 64-bit builds. Inputs
above the segmented maximum (255 segments / about 1 TiB), inputs whose
single token exceeds a segment limit, and any input above the ceiling on
a 32-bit build return `LEPTRIS_ERROR_NOT_SUPPORTED`.

## Query facade (first slice)

`leptris_index_eval(idx, xpath, out_tags, out_cap, out)` evaluates a small,
documented XPath 1.0 subset directly over the arrays — no DOM:

| expression | result |
|---|---|
| `//name`, `//*` | `NODESET` — matching tag indices in document order (`out->count` total, `out->written` stored up to `out_cap`) |
| `count(//name)`, `count(//*)` | `NUMBER` || `string(//name)`, `string(//name[N])` | `STRING` — string-value of the Nth match (1-based) in document order (`""` when none) |
| `contains(string(//name[N]), 'lit')` | `BOOLEAN` — single- or double-quoted literal (`[N]` optional, default 1) |

Anything else returns `LEPTRIS_ERROR_NOT_SUPPORTED`. `leptris_index_count_name`
/ `leptris_index_find_name` are the direct name-scan entry points (linear scan
over the 16-byte records after a hash lookup of the name id).

`leptris_index_string_value(idx, tag, &len)` is the XPath string-value of an
element: all text and CDATA runs owned by the element or a descendant (the
contiguous tag range `[tag, subtree_end)`), in document order, references
decoded. Returns a malloc'd string (free with `leptris_free_string`).

## What sits on top (roadmap)

Landed in phase 3 (below): the SIMD value/tag scans, the borrowed-input
flag, the chunked parallel parser and the streaming scalar pushdown.

1. **XPath evaluator over index-backed nodes** — the bytecode VM still walks
   DOM `LeptrisNode*`; the next step is an index-backed node adapter (axes via
   the derived relations above: `descendant` = tag range, `ancestor` = parent
   chain, `following-sibling` = `next_sibling`, attributes via the attr table).
2. **Inverted name posting lists** — `count(//name)` is a linear scan in
   `leptris_index_eval` (the streaming pushdown covers the scalar forms
   without any index); per-name posting lists give O(matches) over a built
   index (and a bloom prescan can skip name misses in batch).
3. **AVX2 scanner** — the 16-byte NEON/SSE2 kernels (value scan, tag skip,
   structural prescan) have a portable scalar fallback; x86_64 rows still
   need a 32-byte AVX2 build to measure on that hardware.
4. **CLI e2e** — `leptris xpath` over the index with mmap/in-place input and
   query pushdown (`count(//x)` without building a DOM).
5. **Optional persistent index file** — evaluate only if the numbers justify
   it.

## Measured — first slice (Apple M1 Max, macOS 14, Apple clang, Release)

CPU-time medians from `bench_simdxml` (the shared machine was heavily loaded
during the run, so the same-session ratios are the meaningful figures).
Shapes generated by `benchmarks/simdxml/gen_shapes.py`.

### Footprint (`bench_simdxml index <file>`)

| shape | input bytes | tags | attrs | texts | names | core B/tag | other B/tag (side tables + copy) | total B/tag | input B/tag |
|---|---|---|---|---|---|---|---|---|---|
| tiger_69kb.svg | 71,536 | 430 | 1,785 | 494 | 3 | **16.00** | 304.63 | 320.63 | 166.36 |
| patent_1mb.xml | 1,050,307 | 5,882 | 7,198 | 11,111 | 10 | **16.00** | 262.98 | 278.98 | 178.56 |
| attrheavy_1mb.xml | 1,048,630 | 6,999 | 62,982 | 6,999 | 2 | **16.00** | 396.12 | 412.12 | 149.83 |
| attrheavy_10mb.xml | 10,485,847 | 69,517 | 625,644 | 69,517 | 2 | **16.00** | 557.19 | 573.19 | 150.84 |
| textheavy_1mb.xml | 1,048,979 | 1,237 | 103 | 2,473 | 4 | **16.00** | 914.60 | 930.60 | 848.00 |
| pubmed_like_195mb.xml | 204,475,966 | 3,320,242 | 2,214,102 | 2,662,996 | 40 | **16.00** | 116.33 | 132.33 | 61.58 |
| dblp_like_256mb.xml | 268,435,783 | 8,366,994 | 1,593,228 | 8,366,994 | 10 | **16.00** | 54.18 | 70.18 | 32.08 |

The core element array is exactly **16 bytes/tag** on every shape
(`sizeof(LeptrisIndexTag)` asserted). "Other" is the attribute/text/name side
tables (capacity-based) plus the parser-owned input copy; it is dominated by
the input copy on tag-sparse documents (textheavy, tiger) and by the
attribute table on attr-heavy ones.

### Parse-only (CPU ms; MB/s for the index lane)

| shape | leptris DOM | leptris_index | pugixml | libxml2 |
|---|---|---|---|---|
| tiger 69 KB | 0.0617 | 0.0913 | 0.0335 | 0.535 |
| patent 1 MB | 0.325 | 0.482 | 0.514 | 4.30 |
| attrheavy 1 MB | 0.922 | 1.582 | 0.727 | 14.18 |
| pubmed_like 195 MB | 354.4 | **274.0** (712 MB/s) | 223.9 | — |
| dblp_like 256 MB | 498.5 | **405.6** (631 MB/s) | 458.3 | — |

The scalar first-slice scanner is already faster than the DOM parser on the
large shapes (1.29× PubMed-like, 1.23× DBLP-like) and beats pugixml on
DBLP-like; on small and attr-heavy documents it trails the DOM parser
(per-attribute `memchr` + flag-scan overhead) — that is the SIMD attr-scan /
fused-copy lever in the roadmap.

### Query end-to-end (parse + compiled eval, CPU ms; leptris DOM / leptris_index / pugixml)

| shape, expression | matches | DOM | index | pugixml |
|---|---|---|---|---|
| patent_1mb `//claim` | 2,295 | 0.472 | 0.552 | 0.530 |
| attrheavy_1mb `//record` | 6,998 | 0.890 | 1.610 | 1.067 |
| textheavy_1mb `//p` | 1,030 | 0.329 | **0.109** | 0.337 |
| pubmed_like `//MeshHeading` | 346,065 | 398.6 | **238.2** | 279.3 |
| dblp_like_256mb `//article` | 796,614 | 764.3 | **430.0** | — |
| pubmed_like `count(//MeshHeading)` | 346,065 | 463.5 | 431.9 | 374.9 |
| pubmed_like `contains(string(//MeshHeading[1]), 'x')` | — | 741.0 | **272.2** | 691.2 |

Where the DOM+VM pays per-node work (name-select on large docs, text-heavy
selection, `contains(string(//x[1]))`) the index lane is 1.67×–3× faster and
beats pugixml; on attr-heavy parses the scanner overhead shows through the
same way as parse-only.

## Phase 3 — SIMD scanner, borrowed input, parallel parse, streaming pushdown

### Scanner fast paths (single-thread, all shapes)

- **ASCII class table** for whitespace / NameStartChar / NameChar
  (`idx_ascii_class[128]`, one load per byte; bytes ≥ 0x80 stay name bytes).
- **One-pass quoted-value scan** (`idx_scan_quoted`): a 16-byte NEON/SSE2
  block scan finds the closing quote and both `HAS_ENTITY` / `HAS_WS` flags
  in a single pass over the value, replacing the scalar first slice's
  `memchr` + per-byte flag loop.
- **Recent-name ring** in `idx_intern` (4 slots): repeated sibling names hit
  `memcmp` before paying the FNV hash + probe.

Measured on the same loaded M1 Max host as the first slice (CPU-time medians,
ms; small shapes are tight so medians move with host load — compare mins):

| shape | first slice | phase 3 | note |
|---|---|---|---|
| tiger 69 KB | 0.0907 | **0.0476** (min 0.0468) | table + value scan ≈ 1.9× |
| attrheavy 1 MB | 1.487 | **1.138** (min 1.130) | one-pass value scan ≈ 1.3× |
| attrheavy 10 MB | 15.01 | **12.56** (min 12.47) | ≈ 1.2× |
| patent 1 MB | 0.443 | 0.488 | within noise |
| textheavy 1 MB | 0.0938 | 0.097 | unchanged (memchr-bound) |
| pubmed_like 204 MB | 215.5 | 224.7–263 | within noise on this host |

### Borrowed input — `LEPTRIS_INDEX_BORROW_INPUT` (1024u)

`leptris_index_parse(xml, len, LEPTRIS_INDEX_BORROW_INPUT, &ix)` skips the
input copy: `ix->buf` is the caller's buffer (must outlive the index; every
view is a range into it; no trailing NUL is added). `leptris_index_free`
does not touch it and `leptris_index_memory_bytes` omits the buffer. Saves
the copy on large inputs (pubmed_like: 263 → 226 ms, min 216 vs 260; the
probe run measured 255 → 183 ms; the copy is 10–25 % of a large parse on
this host).

### Parallel parse — `leptris_index_parse_parallel(xml, len, flags, n_threads, &ix)`

1. **SIMD structural pre-scan** (`idx_prescan_content`): 16-byte blocks with
   a tiny state machine (in-tag / quote / open-vs-close); only the
   `<` `>` `"` `'` events of a block are iterated. Finds the document
   element's name and every offset where a depth-1 child element ends.
   Any oddity → fall back to the single-thread scan (so malformed input is
   reported by the full scanner).
2. **Split** up to `n_threads - 1` (max 16) boundaries closest to even byte
   targets. Below 64 KiB, zero boundaries, or a self-closed root the
   single-thread path runs.
3. **Chunk scans** share the scanner (`idx_scan_range`): HEAD (prolog + root
   start tag + children, root left open), MID (complete root children;
   depth-0 text/comments/CDATA are root-owned via a sentinel owner), TAIL
   (children + the root close tag checked against the pre-scan name +
   epilog; records the root's `end_off`). Each chunk builds its local
   tables; for a non-borrow parse the input copy runs on the calling thread
   **while the workers scan the caller's bytes** (same offsets), so the
   copy overlaps the chunk work.
4. **Merge** (`idx_merge_parts`): exact-size destination arrays; tag ids
   shift by chunk base, parents resolve `NONE → root` for non-HEAD chunks,
   text/misc root sentinels map to global root 0, attributes shift owners;
   names are re-interned in chunk + first-encounter order so **name ids,
   tag order and every table are byte-identical to the single-thread
   parse** for any thread count. Deterministic; verified table-for-table
   in `test_index` and against every fixture (2/3/4/8 threads).

Measured (CPU-time medians, same loaded host; `bench_simdxml` rows
`leptris_index_par`):

| shape | single | parallel(4) CPU sum |
|---|---|---|
| pubmed_like 204 MB | 245–263 ms | 411 ms |
| dblp_like 268 MB | 440–460 ms | 696 ms |

The parallel CPU figure is the sum over all threads and includes the
pre-scan + merge pass; on the shared host used for these runs (load
average 300–430 on 10 cores) a pure 4-thread CPU loop shows 20 ms of work
taking 0.75–1 s of wall time, so the wall-clock win of the chunk division
cannot be observed locally — the remaining CPU overhead is the pre-scan
plus the merge (and cache contention from the host load). The API is
landed, deterministic and tested; wall-clock numbers need an idle
multi-core host.

### Streaming scalar pushdown — `leptris_index_stream_eval(xml, len, xpath, &out)`

One scan, **no index tables allocated**, for the scalar forms:
`count(//name)` (validates the whole document), `string(//name)`,
`string(//name[N])`, `contains(string(//name[N]), 'lit')`. The string/
contains forms collect the Nth match's string-value (references decoded,
CDATA literal) and stop at the close of that subtree; no match → `""`/
false (document validated to EOF). Same grammar validation as the index
scanner, same results as `leptris_index_eval` (asserted expression by
expression in `test_index`).

End-to-end query rows (parse + evaluate, CPU-time medians, same loaded
host; `bench_simdxml` tool `leptris_index_stream`):

| shape, expression | index e2e | stream e2e | speedup |
|---|---|---|---|
| pubmed_like 204 MB `count(//MeshHeading)` | 271.0 ms | **163.6 ms** (1.25 GB/s validated scan) | 1.66× |
| pubmed_like `contains(string(//MeshHeading[1]), 'x')` | 251.5 ms | **0.0025 ms** | early stop (first subtree; result false) |
| dblp_like 268 MB `count(//article)` | 439.7 ms | **279.9 ms** (959 MB/s) | 1.57× |
| attrheavy_10mb `count(//record)` | 18.9 ms | **12.3 ms** (852 MB/s) | 1.53× |

Stream results were identical to the index facade's (count 346065 / 796614 /
69516; contains false).

### Bench tools

`bench_simdxml parse` adds `leptris_index_borrow` and
`leptris_index_par` (4 threads); `bench_simdxml query` adds
`leptris_index_stream`; the default tool list includes them.

## Phase 4 — scanner throughput: name/text/attr block scans, fused end tags, adaptive capacity

The phase-3 scanner still spent most of a parse in per-byte name/text loops,
per-check `memcmp` calls, the doubling ladder's realloc+copy events, and the
end-tag name scan + compare. Phase 4 lands those levers (all in
`src/leptris/index/index.c`; the public API is unchanged):

- **Name span classifier** (`idx_scan_name_end`): an 8-byte scalar prefix for
  short local names, then a block SIMD NameChar classification (16-byte
  NEON / SSE2, 32-byte AVX2 under `__AVX2__`) over the NameChar set
  (letters, digits, `_`, `:`, `-`, `.`, bytes ≥ 0x80). Used at every start-tag,
  end-tag-adjacent and attribute name (index and stream scanners).
- **`<` finder** (`idx_find_lt`): an 8-byte scalar prefix for the many short
  text runs, then an unrolled block loop (4 × 16-byte NEON, 2 × 16-byte SSE2,
  2 × 32-byte AVX2) replacing the per-run `memchr` call.
- **Quoted-value scan** (rewritten `idx_scan_quoted`): two mask extractions per
  block (closing quote; combined `&`/whitespace) instead of three; the
  per-flag classification runs scalar only over the span the combined mask
  flagged; adds an AVX2 32-byte branch.
- **Fused end-tag check**: the end tag is compared byte-for-byte against the
  open name (stack top, or the pre-scanned root name in the TAIL part) with an
  inline word comparison instead of scanning the name and then `memcmp`-ing
  it; the byte after the expected name must not be a name character (a longer
  close name is a mismatch). Same grammar acceptance, including `S?` before
  `>`.
- **Inline short-span equality** (`idx_memeq`, word loads at both ends) at the
  intern cache, the hash-probe compare and the close-tag compare.
- **Word-mix name hash** (first + last 8 bytes for names ≥ 8, FNV only for
  shorter) replacing the per-byte FNV loop.
- **Direct-mapped 32-slot name cache** keyed by (first byte, length) — sits
  before the name hash/probe. It hits ~71 % on the PubMed-like name stream
  (the phase-3 4-slot linear ring hit 32 %).
- **Adaptive capacity projection** (`idx_project` / `idx_grow_proj`): when a
  growing table first fills, its final record count is projected from the
  bytes consumed so far (once ≥ 1/16 of the part is scanned, +3 % slack), so a
  large scan pays one realloc instead of the doubling ladder; small scans keep
  plain doubling. Record arrays also check their inline capacity before
  calling the grow helper, and the open-element stack check is inline.
- **AVX2**: every block kernel has an `__AVX2__` branch (runtime dispatch is
  the compiler's `-mavx2` build selection of the translation unit; SSE2 and
  NEON branches stay the defaults elsewhere). The x86_64 SSE2 and AVX2
  branches were cross-compiled on this arm64 host (`cc -arch x86_64
  [-mavx2] -O2 -c`) and are warning-clean; they have not been timed on x86
  hardware here.

### Measure — parse-only (CPU-time medians and mins, ms; same loaded M1 Max host, base = phase-3 HEAD vs phase 4, interleaved base/new runs, `bench_simdxml parse`, rounds 3–4)

| shape | base copy med / min | phase-4 copy med / min | base borrow med / min | phase-4 borrow med / min | copy med change |
|---|---|---|---|---|---|
| tiger_69kb.svg | 0.0606 / 0.0594 | **0.0588 / 0.0551** | 0.0651 / 0.0595 | **0.0588 / 0.0494** | −3 % (borrow −10 %) |
| patent_1mb.xml | 0.5455 / 0.5202 | **0.3494 / 0.3368** | 0.5563 / 0.4810 | **0.3924 / 0.3595** | −36 % |
| attrheavy_1mb.xml | 1.7858 / 1.7444 | **1.4762 / 1.3850** | 1.5990 / 1.5750 | **1.4688 / 1.3039** | −17 % |
| textheavy_1mb.xml | 0.0997 / 0.0899 | **0.0788 / 0.0742** | 0.0845 / 0.0751 | **0.0536 / 0.0503** | −21 % |
| attrheavy_10mb.xml | 17.841 / 16.818 | **13.368 / 12.820** | 18.155 / 17.618 | **14.023 / 12.985** | −25 % |
| pubmed_like_195mb.xml | 283.33 / 277.84 | **196.84 / 191.55** | 263.72 / 261.45 | **176.92 / 173.69** | −31 % |
| dblp_like_256mb.xml | 515.66 / 499.69 | **344.20 / 337.95** | 474.46 / 467.15 | **326.49 / 317.50** | −33 % |

Throughput: pubmed_like copy 721 → **1,039 MB/s**, borrow 1,177 MB/s
(min 1,177); dblp_like copy 521 → **780 MB/s**, borrow 822 MB/s. Still below
the #2611 targets (PubMed ≤ 130 ms / 1.5 GB/s; attr-heavy 1 MB ≤ 210 µs):
the remaining cost is the per-attribute loop (attr-heavy sits at ~745 MB/s —
SIMD attribute-run classification is the next lever) and per-token dispatch
in the general scan loop.

### Measure — query end-to-end (parse + evaluate, CPU ms; base vs phase 4)

| shape, expression | tool | base med / min | phase-4 med / min | change |
|---|---|---|---|---|
| pubmed_like `count(//MeshHeading)` | `leptris_index` | 283.54 / 274.92 | **198.29 / 191.66** | −30 % |
| pubmed_like `count(//MeshHeading)` | `leptris_index_stream` | 184.84 / 181.36 | **148.03 / 147.08** | −20 % (1,317 MB/s min) |
| attrheavy_1mb `count(//record)` | `leptris_index_stream` | 1.405 / 1.394 | **1.252 / 1.210** | −11 % |
| patent_1mb `count(//claim)` | `leptris_index_stream` | 0.416 / 0.413 | **0.321 / 0.298** | −23 % |

### Footprint after phase 4 (`bench_simdxml index`, core still 16.00 B/tag)

The capacity projection also lowers the side-table bytes: the doubling
ladder's next power of two is avoided on large tables.

| shape | phase-1 other B/tag | phase-4 other B/tag | phase-4 total B/tag |
|---|---|---|---|
| tiger_69kb.svg | 304.63 | 297.21 | 313.21 |
| patent_1mb.xml | 262.98 | 268.82 | 284.82 |
| attrheavy_1mb.xml | 396.12 | 391.41 | 407.41 |
| attrheavy_10mb.xml | 557.19 | **392.00** | **408.00** |
| textheavy_1mb.xml | 914.60 | 885.97 | 901.97 |
| pubmed_like_195mb.xml | 116.33 | **91.80** | **107.80** |
| dblp_like_256mb.xml | 54.18 | 53.86 | 69.86 |

### Measured but not pursued in this slice

- **Inverted name posting lists** — `leptris_index_eval`'s linear
  name scan was measured at **1.4 ms** (`count(//MeshHeading)`) and **1.8 ms**
  (`//MeshHeading` nodeset) on the 3.32 M-tag PubMed-like index, i.e. under 1 %
  of the 190–200 ms e2e query row (parse dominates). Posting lists would not
  move any #2611 row; they remain a convenience for repeated queries on a
  long-lived index.
- **Direct-write parallel merge** and **CLI `leptris xpath` over the index /
  mmap** — not started here; the parallel CPU-sum overhead measured in phase 3
  is pre-scan + merge, and the CLI still goes through the DOM path.

### Tests added (phase 4, `test/index/test_index.cpp`, 19 → 24)

`CloseTagMustMatchOpenNameExactly` (mismatched/longer/shorter/empty close
names rejected in both index and stream scanners; `S?` before `>` accepted),
`LongNameBoundaries` (names of length 1..40 over the full NameChar ASCII set
and UTF-8 name bytes across the prefix/block boundaries), `TextRunBoundaries`
(run lengths 1..80 across the 8/64/16-byte scan boundaries; index and stream),
`AttributeValueScanBoundaries` (value lengths 0..70 and `&`/tab placements at
every block boundary, both quote characters), `ManyDistinctNamesParallelDeterminism`
(41 distinct names across chunks; parallel 2/4/8 byte-identical to
single-thread). Full run: `test_index` 24/24, `test_parser` 127/127,
`test_abi` 18/18, `test_descriptor` 61/61, `test_capabilities` 4/4.

---

## Phase 5 — attr-heavy scan (inlined value scan + intern; NEON quote kernels)

Phase 4 left attr-heavy documents as the worst shape (attrheavy_1mb 1.476 ms,
attrheavy_10mb 13.37 ms; the per-attribute loop was ~85 % of the parse). The
phase-5 slice cuts that loop with three register-level changes in
`src/leptris/index/index.c`:

- **`idx_scan_quoted` always_inline** — the per-attribute call and its two
  out-pointer stack slots (`&ve`, `&afl`) dominated the loop. Inlined, the
  closing-quote offset and flags stay in registers at the call site.
- **`idx_intern` always_inline** — the ring-hit fast path (the common case for
  sibling runs) stays in registers; the rare hash-probe/insert arms are cold.
- **NEON quoted scan: first quote via `vminvq(vbslq(quote_mask, lane, 255))`**
  (one bsl + one min across lanes instead of the two `vaddv`-based mask
  conversions), and the flag mask folded to `'&' | (c < 0x20)` — a suspect
  over-approximation whose flagged span still runs the exact scalar
  classifier (`idx_attr_flags_span`), so recorded `HAS_ENTITY`/`HAS_WS` stay
  exact. SSE2/AVX2 paths keep the mask extraction (cheap `movemask`).

### Measured (Apple M1 Max, Release + thin LTO, host load 130–160; CPU-time
### medians ms via `benchmarks/simdxml` and an interleaved process-pair probe)

`bench_simdxml parse` (phase-5 build):

| shape | tool | median ms | min ms | MB/s (median) |
|---|---|---|---|---|
| attrheavy_1mb.xml | `leptris_index` | **1.179** | 1.089 | 848 |
| attrheavy_1mb.xml | `leptris_index_borrow` | **1.137** | 1.095 | 879 |
| attrheavy_10mb.xml | `leptris_index` | **10.422** | 10.131 | 960 |
| attrheavy_10mb.xml | `leptris_index_borrow` | **10.222** | 10.071 | 978 |
| tiger_69kb.svg | `leptris_index` | **0.0437** | 0.0422 | 1,561 |
| patent_1mb.xml | `leptris_index` | **0.3222** | 0.3184 | 3,108 |
| pubmed_like_195mb.xml | `leptris_index` | **194.4** | 194.0 | 1,003 |
| pubmed_like_195mb.xml | `leptris_index_borrow` | **171.2** | 163.3 | 1,139 |
| dblp_like_256mb.xml | `leptris_index` | **332.1** | 324.6 | 771 |
| dblp_like_256mb.xml | `leptris_index_borrow` | **309.1** | 298.6 | 828 |

Interleaved process-pair A/B against the phase-4 build (same Release flags,
CPU-time min of runs; ratios are same-session):

| shape | phase 4 | phase 5 | change |
|---|---|---|---|
| attrheavy_1mb.xml | 1.43–1.47 ms | **1.11–1.12 ms** | −23 % |
| attrheavy_10mb.xml | 13.95 ms | **10.77 ms** | −23 % |
| tiger_69kb.svg | 0.054 ms | **0.039 ms** | −28 % |
| patent_1mb.xml | 0.368 ms | **0.322 ms** | −12 % |
| textheavy_1mb.xml | 0.076 ms | 0.071 ms | noise |
| pubmed_like_195mb.xml | 206.0 ms | **193.5 ms** | −6 % |
| dblp_like_256mb.xml | 359.4 ms | **334.4 ms** | −7 % |

Core layout unchanged (**16.00 B/tag**); `test_index` 25/25 (new
`AttributeValueSuspectMaskExactness` pins the folded flag mask at every block
position for control bytes, tab/LF/CR, `&` and UTF-8 bytes).

### Measured and rejected (do not repeat)

- **16-byte NEON name classifier for short names** (replacing the 8-byte
  scalar prefix in `idx_scan_name_end`): 1.42 → 2.12 ms on attrheavy_1mb
  (10+ vector ops per 2-byte name lose to three scalar table steps).
- **Standalone SWAR attribute-run fast path** (`= ` position from an 8-byte
  word, name validation loop, quote check) both inlined and `noinline`: at
  best neutral, 4–10 % slower under `-O3` than the generic loop (the scalar
  loop's checks are predicted; the SWAR constant materialisation + ctz +
  validation chain costs more than it saves).
- **`idx_scan_quoted` isolated in its own frame** for the attribute loop: no
  change (±2 % noise), so the frame spills were not the limiter once the
  quoted scan and intern are inlined.

### Remaining toward #2611

- attr-heavy still trails DOM parse (~0.90 ms) and pugixml (~0.80 ms) on
  `attrheavy_1mb` (1.11 ms); the gap is the per-attribute control chain
  (whitespace/`=`/quote checks). A block-mask attribute classifier (compute
  structural masks once per 16/32-byte block, drive names/values from bit
  positions) is the next lever — a strictly larger rewrite than this slice.
- ≥1.5 GB/s full-index parse (current: 1.04–1.14 GB/s borrow on pubmed_like,
  1.72 GB/s on tiger), AVX2 hardware timing (cross-compiles warning-clean),
  parallel wall-clock numbers on an idle host, direct-write merge, CLI
  `leptris xpath` over index/mmap.

## Phase 6 — attr-heavy: SWAR short-value quoted scan + attribute-loop fast paths

### Diagnosis

Ablation on `attrheavy_1mb.xml` (6,998 records / 62,982 attributes, 10–11-byte
values) pinned `idx_scan_quoted` at ~430 µs of the ~1.15 ms parse (37 %):
replacing the scan with an O(1) quote lookup + no flags dropped the probe
from ~1,160 µs to ~730 µs. The phase-5 NEON sequence ends in a vector→GPR
reduction (`vminvq(vbslq(...))`) whose latency sits on the per-attribute
critical path (values close in the first 16-byte block, so every attribute
pays the round trip). `memchr` + scalar flags was much worse (1.72 ms);
the scalar flag loop alone costs ~+240 µs if run over clean values.

### Lever

- **SWAR short-value fast path** (`idx_scan_quoted`): two 8-byte word loads
  with the zero-byte idiom find the closing quote (`CTZ64` of the flagged
  byte mask) and fold the suspect lanes (`&`, any byte < 0x20 — the same
  over-approximation the NEON path uses, exact scalar classifier on flagged
  spans only) into the same words. Values that close in bytes 0–15 return
  without any vector op; values that do not close in the first 16 bytes
  carry the folded flags into the existing block SIMD loop at `pos + 16`.
  Portable C99 (`uint64_t` + `LEPTRIS_CTZ64`), no new intrinsics.
- **Attribute-loop fast paths**: two-character attribute names (`id`,
  `a0`..`a7`) resolve with one combined NameChar test instead of the scalar
  loop's three table steps; the `=` and opening-quote checks test the byte
  directly before entering the whitespace loops (the record shape has no
  ws around `=`); the `>` / `/>` terminator dispatch reuses the loaded byte.

### Measured (`bench_simdxml parse`, interleaved base = phase-5 main vs
### phase-6 build, CPU-time medians; Apple M1 Max under heavy host load, so
### ratios are same-session, absolute numbers drift a few % with load)

| shape | tool | phase 5 median | phase 6 median | change |
|---|---|---|---|---|
| attrheavy_1mb.xml | `leptris_index` | 1.25–1.30 ms | **1.01–1.03 ms** | −19–21 % |
| attrheavy_1mb.xml | `leptris_index_borrow` | 1.25–1.29 ms | **0.976 ms** | −22–24 % |
| attrheavy_10mb.xml | `leptris_index` | 12.28–12.40 ms | **8.74–9.19 ms** | −27–30 % |
| attrheavy_10mb.xml | `leptris_index_borrow` | 11.26–11.71 ms | **8.75–8.76 ms** | −23–25 % |
| patent_1mb.xml | `leptris_index` | 0.376–0.397 ms | 0.373–0.384 ms | −2–4 % |
| patent_1mb.xml | `leptris_index_borrow` | 0.350–0.357 ms | 0.341–0.342 ms | −3 % |
| textheavy_1mb.xml | both | 0.091–0.102 / 0.060 ms | 0.092–0.094 / 0.060 ms | neutral |
| tiger_69kb.svg | both | 0.044–0.052 ms | 0.043–0.047 ms | neutral |
| pubmed_like_195mb.xml | borrow | 192–204 ms | 192–197 ms | neutral / −4 % |
| dblp_like_256mb.xml | borrow | 342 ms | 333–357 ms | neutral (noise) |

Sustained best reads: `attrheavy_1mb` ~0.94 ms copy / ~0.89 ms borrow
(~1.07–1.13 GB/s), `attrheavy_10mb` ~8.4 ms (~1.19–1.20 GB/s) — still behind
DOM parse (~0.90 ms) and pugixml (~0.80 ms) on `attrheavy_1mb`, ahead of the
phase-5 build by ~20–25 %. Core layout unchanged (**16.00 B/tag**).

### Measured and rejected (phase 6)

- Lazy second-word load (branch on `m0` before loading `w1`): ~4 % slower
  than the dual-word body (the two word loads + mask chains overlap in the
  out-of-order core; the branch breaks the ILP).
- Merging the `=` / quote checks into one `ec`/`q` variable (`v3`): no
  change vs the direct fast-path tests (noise).
- Phase-5's rejected "SWAR attribute-run" experiment was a *structural*
  path (find `=`/name/quote from a word); the SWAR quote scan here is a
  different, smaller move and is the one that pays.

### Tests added (phase 6, `test/index/test_index.cpp`, 25 → 26)

`SwarShortValueBoundaries`: closing quote at every byte offset 0–17 in both
quote styles (word split at 8, SWAR window at 16, the other quote inside the
value), suspect bytes (`&`, tab/LF/CR, non-whitespace controls) at positions
straddling both word boundaries with exact flags recorded, and `&`/tab in the
first word with the quote past byte 16 (no-quote branch carries flags into
the SIMD loop). `test_index` 26/26, `test_parser` 128/128, `test_abi` 18/18,
`test_descriptor` 61/61, `test_capabilities` 4/4; `index.c` warning-clean for
`-arch arm64`, `-arch x86_64` (SSE2) and `-arch x86_64 -mavx2`.

### Remaining toward #2611

- attr-heavy: remaining gap is the per-attribute control chain (~21 cycles
  for ws/name/`=`/quote plus record fill ~5 cycles); the block-mask
  attribute classifier (structural masks per 16/32-byte block driving
  names/values from bit positions) remains the next lever for a further
  step; the materialization floor (24 B attr records for 63k attributes)
  keeps the simdxml 0.30 ms number out of reach without a format change.
- ≥1.5 GB/s full-index parse (now ~1.0–1.2 GB/s on pubmed_like/attr-heavy),
  parallel wall-clock numbers on an idle host, AVX2 hardware timing,
  direct-write merge, CLI `leptris xpath` over index/mmap.

## Phase 7 — single-load attribute scanner (16/32-byte windows)

### Diagnosis

Phase 6 left attr-heavy at ~0.85–1.0 ms (attrheavy_10mb ~8 ms): per
attribute the generic loop walks ~5 dependent loads (whitespace byte, two
name bytes, `=`, quote byte, then the SWAR value words) — a serial
load-latency chain. A `sample` of the phase-6 build puts ~97 % of samples
in `idx_scan_range` (the attribute loop chain).

### Levers

- **`idx_fast_attr_run`** (inlined at the attribute-loop dispatch point,
  guarded so attribute-less / self-closing tags — `>`, `/>`, ` >` — pay
  no call): for each consecutive ` name="value"` attribute it loads the
  bytes at the name ONCE and derives every field from register-only SWAR
  masks. Two windows:
  - **short (16 bytes, hot loop)**: names 1..6 chars, closing quote in
    the 16-byte window — every attribute of the record shape;
  - **long (out of line, 32 bytes)**: names 7..14 chars, or a 1..6-char
    name whose value runs past 16 bytes, closing quote in the 32-byte
    window — covers the PubMed/DBLP-shaped names and values.
- Field derivation: `=` is the first zero-byte-mask hit (names never
  contain `=`; ws around `=` is left to the generic loop); the opening
  quote must be `"` (double-quoted only — single-quoted values fall
  back); the closing quote is the next `"` bit after the opening one (the
  opening quote is the lowest `"` bit in the window, cleared with
  `m &= m - 1`; `w1`/`w2`/`w3` masks for longer values); name bytes are
  validated against a 256-entry Name class table (`idx_name_class256`,
  start byte bit 0, rest bit 1 — removes the `c >= 0x80` branches); any
  suspect byte (`&` or `< 0x20`) anywhere in the window runs the exact
  scalar classifier over the value span only, so `HAS_ENTITY`/`HAS_WS`
  stay exact; the record is filled by pointer (`a++`) against
  `attrs + cattrs`.

### Measured (`bench_simdxml parse`, interleaved process pairs; Apple M1
### Max, Release + thin LTO, host load 50–150; `--rounds` 2–4 per process,
### minima of 3–6 pairs per side)

| shape / tool | phase 6 min | phase 7 min | change |
|---|---|---|---|
| attrheavy_1mb.xml `leptris_index` | 0.848–0.858 ms | **0.773–0.792 ms** | **−8–9 %** (med-of-mins 0.884 → 0.821 ms) |
| attrheavy_1mb.xml `leptris_index_borrow` | 0.814–0.828 ms | **0.740–0.769 ms** | −5–11 % |
| attrheavy_10mb.xml `leptris_index` | 8.04–8.13 ms | **7.55–7.59 ms** | −5.5–7 % |
| pubmed_like_195mb.xml `leptris_index` | 194.4 ms | **184.7 ms** | −5 % |
| patent_1mb.xml `leptris_index` | 0.314–0.326 ms | **0.305–0.308 ms** | −2–3 % |
| textheavy_1mb.xml `leptris_index` | 0.0757 ms | 0.0765 ms | neutral |
| dblp_like_256mb.xml `leptris_index` | 372.5 ms | 376.2 ms | neutral |

Absolute phase-7 build (`--rounds 4`): attrheavy_1mb copy med 0.879 ms /
min 0.810 ms (~1.14 GB/s med, output-bound by the 24 B × 63 k attribute
records); borrow med 0.871 / min 0.837 ms.

### Measured and rejected (phase 7)

- **First fast-path shape** (one attribute per 16-byte load, inlined in
  `idx_scan_range`, with byte-range tail masks and a variable
  quote-character mask `qrep = q * ONES`): 1.15–1.45 ms on attrheavy_1mb
  — *slower* than phase 6. The multiply plus the clamping chains
  (~140 instructions/attr) outweighed the load-chain saving; replaced by
  the fixed `"` mask (double-quoted fast path only) and the 1-op
  `m &= m - 1` opening-quote clear.
- **Unguarded call on every start tag**: −10 % on textheavy_1mb
  (attribute-less tags paid a call per tag). Fixed with the caller guard.
- **Short-name-only fast path (≤ 6-char names)**: −5 % on pubmed_like
  (55 % of its attributes have 7–12-char names and paid the failed short
  checks). Fixed by the 32-byte long-window step, which turned
  pubmed_like into a −5 % win.
- An out-of-line variant of the short step did not beat the inlined one
  once the body was lean; the short step is inlined, the long step stays
  out of line.

### Tests added (phase 7, `test/index/test_index.cpp`, 26 → 28)

`FastAttributeScannerShortAndLong`: one start tag interleaving 24
attributes — names 1..14 chars, values 0..26 bytes closing at word
boundaries, short-name/long-value (the long window's `eq ≤ 6` arm),
single-quoted values, whitespace around `=`, tab and double-space
separators, UTF-8 name bytes (6 × U+00E9 = 12-byte name), and `&` / tab
in short and long values with exact `HAS_ENTITY`/`HAS_WS` flags — plus
end-of-buffer shapes (short attribute with `len - p < 17`, long
attributes ending within/past the 32-byte window).
`FastAttributeScannerRejectsInvalidNames`: non-NameChar bytes in short
and long names, a leading `=`, missing `=` (`<r a b="1"/>`), `=` as name
and `=` as attribute name all still fail with PARSE.
`test_index` 28/28, `test_parser` 128/128, `test_abi` 18/18,
`test_descriptor` 61/61, `test_capabilities` 4/4; `index.c`
warning-clean for `-arch arm64`, `-arch x86_64` (SSE2) and
`-arch x86_64 -mavx2`.

### Remaining toward #2611

- attr-heavy still trails DOM (~0.90 ms) and pugixml (~0.80 ms) at
  ~0.77–0.81 ms; simdxml 0.30 ms stays out of reach without not
  materializing the 24 B records. Next lever: process a whole attribute
  run from SIMD block masks (16/32-byte vector classification amortized
  over several attributes) rather than per-attribute SWAR.
- ≥1.5 GB/s full-index parse (now ~1.05–1.2 GB/s on pubmed_like /
  attr-heavy), parallel wall-clock on an idle host, AVX2 hardware timing,
  direct-write merge, CLI `leptris xpath` over index/mmap.

## Phase 8 — CLI over the index (`leptris xpath --index`)

### Surface

- `leptris xpath --index FILE EXPRESSION` evaluates the scalar query
  subset directly over the structural index (`leptris_index_parse` with
  `LEPTRIS_INDEX_BORROW_INPUT` over the CLI's file/stdin buffer — one
  scan, no DOM, no second copy) and prints the result through the same
  output formats:
  - `//name`, the any-element wildcard (`//` + `*`) — node-sets,
  - `count(//name)` — number,
  - `string(//name)` / `string(//name[N])` — string,
  - `contains(string(//name[N]), 'lit')` — boolean.
  Anything outside the subset exits 2 with the supported forms; an
  index parse failure (malformed input) exits 1.
- `--index-threads N` (implies `--index`; 0/1 single-thread, max 16)
  runs `leptris_index_parse_parallel`; the result is identical to the
  single-thread index for every thread count.
- `--count` / `--boolean` / `--format xml|json|text` / `--verbose`
  behave as in the DOM path. Node-set elements are printed from the
  index tables (`cli/index_output.c`): XML mirrors the DOM formatter's
  pretty-print layout (indent 2, namespace URI/prefix then the element's
  own declarations, text escaped for `< > &`, attributes for
  `< > & " '`, comments/PIs/CDATA as in the DOM printer), JSON mirrors
  `{"name","attributes","text","children"}`, TEXT mirrors the indented
  tree — byte-identical output to `leptris xpath FILE EXPRESSION` for the
  supported forms on plain and namespaced documents.
- Names are matched as written (the index does not resolve namespaces),
  so `//name` matches by qualified name regardless of namespace; on
  namespaced documents the DOM path matches only no-namespace elements
  for a plain name. `//` + `*` and `count(//name)` on no-namespace
  documents are identical on both paths.

### Measured — CLI end-to-end (Apple M1 Max, Release, host load ~30–60;
### CPU-time min of 3 runs; file input, stdout to /dev/null)

| file / query | DOM (ms) | `--index` (ms) | `--index-threads 4` (ms) |
|---|---|---|---|
| attrheavy_10mb.xml `count(//record)` | 16.7 | **10.3** | 21.7 |
| attrheavy_10mb.xml `//record` | 210.7 | **125.7** | 130.2 |
| attrheavy_10mb.xml `contains(string(//record[5]), 'x')` | 21.6 | **10.0** | 18.7 |
| patent_1mb.xml `count(//patent)` | 2.7 | **2.2** | 2.7 |
| patent_1mb.xml `//patent` | 22.1 | **7.4** | 7.9 |
| textheavy_1mb.xml `count(//p)` | 2.8 | **2.1** | 2.5 |
| textheavy_1mb.xml `//p` | 22.3 | **3.6** | 3.9 |

`--index-threads 4` costs more than single-thread on these 1–10 MB
inputs (parallel pre-scan + merge overhead on a loaded host); the
threaded path is aimed at the 200 MB+ shapes (phases 3–4).

### Printer fast paths (part of phase 8)

- Attribute/text values are viewed raw and decoded only when a `&`,
  `\r`, `\n` or `\t` is present (`ix_attr_view` / `ix_text_view`);
  escaping writes span-by-span with `fwrite`; direct children come from
  a 16-entry stack buffer (heap only when an element has more) built
  from binary-searched tag/text/misc ranges. Before those, `//record` on
  attrheavy_10mb ran 232 ms (slower than the DOM 211 ms); after,
  125.7 ms.

### Parse-throughput lever — SWAR short-name / short-text prefixes and wide short-name compare

- **`idx_name_nonmask`** classifies the first 8 bytes of a name with
  SWAR lane masks (7-bit-lane range tests for `0-9`, `A-Z`, `a-z`, plus
  equality masks for `-`, `.`, `:`, `_`; bytes ≥ 0x80 are name bytes) —
  one branch-free test replaces up to eight table-lookup loop
  iterations at every element name (and the SIMD block classifier
  still takes over for names longer than 8 bytes).
- **`idx_find_lt`** finds the next `<` in the first 8 bytes of a text
  run with the SWAR zero-byte test on `w ^ '<'` before falling through
  to the unrolled NEON/SSE2/AVX2 block loop.
- **`idx_memeq_w`** compares short names (< 8 bytes) with two 8-byte
  loads and an endian-aware shift instead of a per-byte loop, used at
  the end-tag close compare and the two `idx_intern` ring/hash compare
  sites when both spans have at least 8 readable bytes (the boundary
  cases fall back to `idx_memeq`).

Measured CPU-time interleaved A/B (min of 4–8 process pairs, `parse`
runs of 2–6 rounds; base = phase-7 build; Apple M1 Max, host load
~100–180 so small deltas are inside the noise band):

| shape / tool | base (ms/parse) | phase 8 (ms/parse) | change |
|---|---|---|---|
| pubmed_like_195mb `leptris_index_borrow` | 219.3 | **203.7** | −7.1 % |
| dblp_like_256mb `leptris_index_borrow` | 450.5 | **432.2** | −4.1 % |
| dblp_like_256mb `leptris_index` | 475.0 | 472.2 | −0.6 % |
| attrheavy_10mb `leptris_index_borrow` | 27.3–28.2 | 27.4–29.5 | neutral (±5 % noise; the attribute scanner dominates and is unchanged) |
| patent_10mb `leptris_index_borrow` | 25.0 | 26.5 | +6 % (one noisy pair-set; text-heavy shapes are unchanged) |
| textheavy_1mb `leptris_index_borrow` | 4.88 | 4.91 | +0.7 % |

`bench_simdxml parse` single-session minima on the same host confirm the
pubmed borrow row crossing the 1.5 GB/s mark: **1.64–1.78 GB/s** for the
204 MB shape (copy ~1.2–1.4 GB/s). `index.c` warning-clean for
`-arch arm64`, `-arch x86_64` (SSE2) and `-arch x86_64 -mavx2`;
`test_index` 28/28.

### Tests (phase 8)

`test/cli/test_cli.cpp` +8 specs: `IndexMatchesDomNodeset` (XML/JSON/
text byte parity for `//item`, the wildcard, `//empty`, `//nest`),
`IndexMatchesDomScalars` (count/string/contains, `--count`, `--boolean`),
`IndexThreadsMatchSingleThread` (0/1/4 threads identical; invalid counts
exit 4), `IndexNamespacedWildcardMatchesDom`, `IndexRejectsUnsupportedExpression`,
`IndexRejectsMalformedInput`, `IndexVerboseReportsIndex`,
`IndexReadsFileInput` (the namespaced fixture via file input). All 12
`CliXpath.*` tests pass.

---

## Phase 9 — scalar Name class scan, SWAR quote-candidate validation, long-name equality

(Branch `feat/simdxml-p7`; phases 7–8 had already landed on `main`.)

### Diagnosis

The generated `-O3` assembly of `idx_scan_range` on the phase-8 build
pinned three issues:

- **The phase-8 SWAR 8-byte name prefix compiled to ~45 instructions.**
  LLVM SLP-vectorized the 64-bit lane adds/subtracts of
  `idx_name_nonmask` into `add.2d` / `eor.16b` pairs with the vector
  constants reloaded from the stack at every open tag. The 16/32-byte
  SIMD block classifier that took over for names > 8 bytes added a
  second setup + mask reduction + vector→GPR move for names that are
  mostly 2–15 bytes in the target shapes.
- **Correctness bug in the phase-7 fast attribute scanner (shipped on
  `main`):** the SWAR zero-mask's borrow out of the opening-quote lane
  raises the *next* lane when that byte XORs to 1 — with q = `'"'`, the
  byte `'#'` (`0x22 ^ 0x23 == 0x01`) directly after the opening quote
  got a spurious "closing quote" flag. `fill="#000"` in
  `tiger_69kb.svg` made the index parse fail with `LEPTRIS_ERROR_PARSE`
  on main (tiger was absent from the phase-7/8 measured tables). The
  short step, the short-name/long-value arm and the long step all
  cleared the lowest flag with `m &= m - 1` and then trusted the next
  flag.
- **Correctness bug in `idx_memeq` (long names):** for spans ≥ 8 bytes
  it compared only the first and last 8 bytes, so for names > 16 bytes
  the middle bytes were never compared: a mismatched close tag
  differing in bytes 8..n-9 was accepted and two distinct element
  names were interned as one.

### Levers

- **Scalar 256-table name scan** (`idx_scan_name_end`): a plain loop
  over `idx_name_class256` (bit 1 = NameChar, bytes ≥ 0x80 included —
  exactly `idx_name_char`). Replaces the SWAR prefix + SIMD block
  classifier; `idx_swar_between` / `idx_name_nonmask` are gone. Used at
  element names (index + stream scanners), generic attribute names and
  end-tag-adjacent positions.
- **SWAR quote-candidate validation** (`idx_swar_quote_off`): every
  flagged byte of a zero-mask is confirmed against the quote byte
  before acceptance (the lowest flag of a fresh mask is still exact;
  the loop only iterates for spurious borrow-smeared lanes, i.e. a
  value starting with `'#'`). Applied after the opening-quote clear in
  the phase-7 short and long fast steps and in the long step's "short
  step would have taken it" guard.
- **`idx_memeq` middle-byte loop** for spans > 16 bytes (first/last 8
  bytes still short-circuit; the loop runs only for n > 16).

### Measured — parse-only (CPU-time medians/min, ms; base = phase-8 main
### `579e12a5` vs this branch, interleaved process pairs, 5 cycles;
### Apple M5 Max, 18 cores, host load ~13–16 during the run; ratios are
### same-session, absolute numbers drift with load)

| shape | tool | base med / min | phase-9 med / min | change |
|---|---|---|---|---|
| tiger_69kb.svg | `leptris_index` | **error** (parse fail) | **0.0206 / 0.0204** | fixed |
| tiger_69kb.svg | `leptris_index_borrow` | **error** (parse fail) | **0.0194 / 0.0192** | fixed |
| patent_1mb.xml | `leptris_index` | 0.1703 / 0.1685 | **0.1364 / 0.1343** | −20 % |
| patent_1mb.xml | `leptris_index_borrow` | 0.1551 / 0.1540 | **0.1195 / 0.1182** | −23 % |
| attrheavy_1mb.xml | `leptris_index` | 0.3873 / 0.3849 | **0.3452 / 0.3404** | −11 % |
| attrheavy_1mb.xml | `leptris_index_borrow` | 0.3689 / 0.3638 | **0.3293 / 0.3271** | −11 % |
| attrheavy_10mb.xml | `leptris_index` | 3.8373 / 3.8073 | **3.4532 / 3.4261** | −10 % |
| attrheavy_10mb.xml | `leptris_index_borrow` | 3.6925 / 3.6843 | **3.2952 / 3.2905** | −11 % |
| textheavy_1mb.xml | `leptris_index` | 0.0494 / 0.0476 | **0.0420 / 0.0395** | −15 % |
| textheavy_1mb.xml | `leptris_index_borrow` | 0.0378 / 0.0344 | **0.0289 / 0.0260** | −23 % |
| pubmed_like_195mb.xml | `leptris_index` | 76.52 / 73.92 | **67.40 / 65.39** | −12 % |
| pubmed_like_195mb.xml | `leptris_index_borrow` | 73.28 / 71.62 | **66.50 / 63.61** | −9 % |
| dblp_like_256mb.xml | `leptris_index` | 161.91 / 159.70 | **119.04 / 116.51** | −26 % |
| dblp_like_256mb.xml | `leptris_index_borrow` | 155.76 / 152.03 | **113.13 / 110.67** | −27 % |

Sustained medians (M5 Max): attrheavy_1mb borrow **3.19 GB/s**
(attrheavy_10mb 3.18), pubmed_like borrow **3.08 GB/s**, dblp_like
borrow **2.37 GB/s**, patent 8.8 GB/s, tiger 3.7 GB/s, textheavy
36 GB/s.

### Measured — query end-to-end (CPU-time medians, ms; same session, 4 cycles)

| shape, expression | tool | base med | phase-9 med | change |
|---|---|---|---|---|
| pubmed `count(//MeshHeading)` | `leptris_index` | 74.41 | **68.06** | −9 % |
| pubmed `count(//MeshHeading)` | `leptris_index_stream` | 75.53 | **48.24** | **−36 %** |
| pubmed `contains(string(//MeshHeading[1]), 'x')` | `leptris_index_stream` | 0.0013 | 0.0009 | early stop |
| dblp `count(//article)` | `leptris_index` | 171.39 | **132.70** | −23 % |
| dblp `count(//article)` | `leptris_index_stream` | 141.64 | **85.23** | **−40 %** |
| attrheavy_10mb `count(//record)` | `leptris_index` | 4.05 | 3.73 | −8 % |
| attrheavy_10mb `count(//record)` | `leptris_index_stream` | 8.76 | **3.88** | **−56 %** |
| attrheavy_1mb `count(//record)` | `leptris_index_stream` | 0.883 | **0.397** | **−55 %** |

The streaming scalar pushdown wins most because it has no table stores
to hide the per-element name scan: `count(//record)` on attrheavy_10mb
dropped from 8.76 to 3.88 ms (2.7 GB/s validated scan).

### Parallel parse (4 threads) — wall-clock verification

`bench_simdxml parse` (CPU med / wall med, ms; same loaded host, 3 cycles):

| shape | tool | base wall / cpu | phase-9 wall / cpu |
|---|---|---|---|
| pubmed_like_195mb | `leptris_index` (1 thread) | 73.42 / 73.40 | **67.34 / 67.15** |
| pubmed_like_195mb | `leptris_index_par` (4 threads) | 77.94 / 130.34 | 79.87 / 126.94 |
| dblp_like_256mb | `leptris_index` (1 thread) | 163.05 / 160.91 | **118.98 / 118.92** |
| dblp_like_256mb | `leptris_index_par` (4 threads) | 160.28 / 269.93 | 147.67 / 228.82 |

The chunked parallel path is still slower in wall time than the
single-thread scan on this shared host (prescan + merge + contention):
the parse speedups shrink the chunk work while the pre-scan/merge cost
is unchanged. The 4-thread pubmed wall (79.9 ms) is under the ≤88 ms
issue target on this machine, but the single-thread row is faster; an
idle multi-core host and a direct-write/oracle merge remain the honest
way to measure and improve that row.

### Footprint

`bench_simdxml index`: core **16.00 B/tag** on every shape
(`sizeof(LeptrisIndexTag)` asserted); side tables, name counts, root
and buffer sizes are unchanged from phase 8 (tiger: 430 tags, 1,785
attrs, 494 texts, 3 names, 313.21 B/tag total; pubmed_like: 107.80
total; dblp_like: 69.86 total).

### Correctness verification

- The new `index.c` produces **byte-identical tables** to phase-8 main
  (tag/attr/text/misc/name records + attribute/text value bytes +
  stream-eval results hashed) on attrheavy_1mb/10mb, patent_1mb,
  textheavy_1mb, pubmed_like_195mb and dblp_like_256mb. tiger_69kb.svg
  parses on the new build (430 tags / 1,785 attrs / 494 texts) and
  failed with `LEPTRIS_ERROR_PARSE` on main.
- Fixed repros pinned in tests: `fill="#0"` after a preceding attribute
  (short step), `key="#0123456789abcdefghij"` (short-name/long-value
  arm), `version="#0123456789abcdefghij"` (long step), and the tiger
  document via the CLI; 17..32-byte names differing only in bytes
  8..n-9 are rejected as a close-tag mismatch, stream-rejected, interned
  as distinct names, and deterministic under parallel 2/4/8 threads.

### Measured and rejected (phase 9)

- **Block-mask attribute classifier** (the phase 5–8 "next lever"):
  three variants, all slower on this NEON host than the phase-7
  per-attribute SWAR chain (same-session interleaved):
  - 32-byte window with quote + `=` + suspect masks (6 NEON mask
    extractions per block): attrheavy_1mb 0.365 → **0.465 ms (+27 %)**,
    pubmed +6 %, dblp +4 %, patent +3 %.
  - quote-only mask + scalar fused name scan + single any-suspect
    reduction, out of line: attrheavy 0.362 → **0.402 ms (+11 %)**,
    pubmed +3 %, dblp +1 %. The NEON mask extraction is `vaddv` pairs
    + `fmov` vector→GPR (≈8 instructions and ~5-cycle latency per
    16-byte mask); on x86 the same idea gets one `pmovmskb` per mask,
    but it is not timed on AVX2 hardware here.
  - Reason recorded so it is not repeated: on NEON the block mask's
    vector→GPR reduction sits on the per-attribute critical path and
    loses to scalar SWAR, whose masks stay in GPRs.
- **2-char attribute-name shortcut** (`((w0 >> 16) & 0xFFFF) == 0x223D`,
  the record shape's `id=`/`a0=`): attrheavy_1mb −6 % (0.329 → 0.310)
  but dblp +5 %, pubmed +2 %, patent +1 % (6 cycles) — a net
  regression on the large shapes; rejected.
- **Inline-key recent-name cache** (`key_lo/key_hi/off/len/id1`, 32 B
  slots, 32/64/128 slots): pubmed +2–4 %, dblp +3–7 % vs the phase-8
  arrays. 64 slots lifts the pubmed ring hit rate 70.7 → 83.2 %
  (128 slots: patent 88.8 → 99.8 %), so the hit path was not the
  problem; old arrays with 64/128 slots were neutral (≤1 %). Kept
  32-slot arrays.
- **Scalar 16-byte prefix + SIMD name tail**: within noise of pure
  scalar on small shapes, 1–2 % slower on pubmed/dblp (per-tag bound
  check); pure scalar kept.
- **Scalar extension of `idx_find_lt`** after the 8-byte SWAR prefix
  (scan to pos+24 before the SIMD loop): dblp +9 %, pubmed +6 %,
  patent +11 %, textheavy +7 %; the 16-byte SIMD path is cheaper than
  the scalar bytes for short text runs.
- **Cold-path `NOINLINE`** (`idx_grow`, `idx_grow_proj`, `idx_project`,
  `idx_find_seq`, `idx_scan_doctype`, `idx_name_rehash`): neutral on
  pubmed/attrheavy, dblp +3 %, patent +2 %.
- **`NOINLINE idx_fast_attr_run`**: neutral to slightly worse
  (pubmed +0.5 %, dblp +0.5 %) — the call/callee-save cost offsets the
  cleaner frame.

### Tests added (phase 9, `test/index/test_index.cpp`, 28 → 30)

`HashAfterOpeningQuoteValue`: explicit regressions (`<g id="g2"
fill="#0"/>`, long `key`/`version` starting with `#`, single-quoted,
`#&`), plus a sweep of name lengths 1..14 × value lengths 1..30 with
values starting `#` (and `&` / tab / LF / CR right after it, both quote
styles), asserting exact name/value/flags on every attribute.
`LongNameMiddleMismatchRejected`: lengths 17..32 with names identical
in the first/last 8 bytes and different middle bytes — close-tag
mismatch rejected by the index and stream scanners, matching close
accepted, distinct names interned separately (identical names
deduplicate), and a >64 KiB document of those names parallel(2/4/8)
byte-identical to single-thread via `expect_same_index`.
`test_index` 30/30, `test_parser` 128/128, `test_abi` 18/18,
`test_descriptor` 61/61, `test_capabilities` 4/4, `test_xpath` 121/121,
`test_xsd11_conformance` 1/1; `index.c` warning-clean for `-arch arm64`,
`-arch x86_64` (SSE2) and `-arch x86_64 -mavx2`.

### Remaining toward #2611

- attrheavy_1mb: 0.329 ms borrow (3.2 GB/s) vs the ≤210 µs / 4.7 GB/s
  target; the per-attribute control chain and 24 B record fill remain
  the floor. A block-mask design would need a cheaper NEON↔GPR path
  (or an AVX2-only fast path timed on x86 hardware).
- tiger_69kb: 19.4 µs borrow (20.6 µs copy) vs the ≤19 µs target —
  at the target boundary on this M5 host, and the base build could not
  parse it at all.
- 4-thread wall-clock: parallel is still slower than single-thread on
  this shared host (prescan + merge); idle-host numbers and a
  direct-write merge remain.
- DBLP 5.1 GB `//article`: 113 ms per 256 MB parse borrow extrapolates
  to ~2.3 s of parse for 5.1 GB before query output; end-to-end on the
  real 5.1 GB file not re-run here.
- AVX2 hardware timing (cross-compile only), CLI `leptris xpath` over
  mmap (phase 8 CLI rides the same index parse and benefits from the
  parse speedups automatically).



---

## Phase 10 — pre-scan-free parallel parse (fragment chunks + inherited-stack merge), parallel merge, 4 GB DBLP end-to-end

### Diagnosis — where the phase-9 parallel wall time went

Temporary stage timers around `leptris_index_parse_parallel` on
`pubmed_like_195mb.xml` (204.5 MB, M5 Max, 4 parts) split the old 81–95 ms
wall into:

| stage | wall (ms) |
|---|---|
| `idx_prescan` (serial, whole document) | **46.5–48.0** |
| spawn + copy + 4 chunk scans | 20.8–29.3 |
| `idx_merge_parts` (serial exact-size copy + name re-intern) | 12.5–18.8 |
| `idx_pick_bounds` + free | ~0.1 |

The single-thread scan was 61–64 ms, so the pre-scan alone (a second
whole-document pass) made the 4-thread row slower in wall time than one
thread. The pre-scan's 16-byte NEON block state machine with four
`idx_mask16` reductions ran at only ~4.4 GB/s — barely faster than the
full scanner.

### Levers shipped

1. **Arbitrary markup-token chunk boundaries — no pre-scan.**
   `idx_token_end` returns the true end of the markup token starting at a
   `<` (quote-aware start tag via `idx_skip_tag`, end tag, PI, comment,
   CDATA, DOCTYPE). `idx_find_boundary` snaps each even byte target to the
   first token end at/after it: the token containing the target is tried
   first (a target inside a long tag/comment/CDATA resolves to that
   token's end), then tokens are walked with `memchr('<')` jumps. `>` bytes
   in text, attribute values, comments or CDATA cost nothing extra, and a
   text run is never split (a `>` in character data is not a token end).
   Boundary choice is linear (one backward scan + forward token walk per
   split); a failed token candidate advances to the next `<`.
2. **Fragment scanner (`IDX_PART_FRAG`) with inherited-stack references.**
   A chunk can start at ANY token boundary — not only between the root's
   children — so its scanner does not know the open-element stack at its
   start. A reference to an element opened in an earlier chunk (or the
   document level) is encoded as `IDX_INHERITED(c)` (tagged high bit +
   31-bit inherited-pop count); the scanner records inherited close tags
   in `ix->pops` (`name_off/name_len/end_off`) and the local elements left
   open at the chunk end in `ix->opens`. Local close tags keep the fused
   byte compare; static `IDX_PART_FULL`/`IDX_PART_FRAG` call sites with
   `always_inline` on `idx_scan_range` let the compiler fold every mode
   test away (the single-thread FULL codegen stays at parity; a
   runtime-mode version regressed FULL 2–4 % and was replaced).
3. **Two-phase parallel merge.**
   - Sequential metadata (`idx_merge_meta`): intern the parts' names in
     document order (unchanged name-id order), replay the global
     open-element stack across chunk boundaries — every inherited close
     is matched against the tag it closes (name bytes + length) and its
     `end_off` recorded — snapshot each part's start stack (H global tag
     indices), and compute exact table offsets. Pops/opens are O(chunks ×
     nesting depth), so this pass is tiny.
   - Parallel text count/validate: a text at local depth 0 resolves
     against the part's start stack; the document-level case (`c == H`)
     must be whitespace-only character data and is dropped (CDATA or
     non-whitespace at document level is a parse error). Offsets for the
     kept runs are then exact.
   - Parallel copy/resolve: each worker copies and resolves its part's
     tags (name-id remap, parent placeholder), attrs (owner base shift),
     texts (owner resolve; document-level dropped) and miscs (owner
     resolve; DOCTYPE must resolve to the document level) directly into
     the exact-size destination arrays. A tag whose parent resolves to
     the document level must be global tag 0 (single document element);
     the root tag's parent is checked after copy. Pop `end_off` fixups
     are applied from the metadata list.
   - **Fallback:** any chunk scan failure, boundary ambiguity (e.g. a
     look-alike `<x>` inside CDATA accepted as a token), merge mismatch,
     unclosed element, extra close tag, second root, doc-level text/CDATA
     or nested DOCTYPE frees the parts and runs the exact single-thread
     `leptris_index_parse`, which decides the result and reports errors.
     Parallel can therefore never return tables that differ from the
     single-thread scanner; valid-doc fallbacks are rare and only cost
     speed.
4. **Input copy distributed over the workers.** In copy mode each chunk
   job copies its own `[start, end)` slice of `dst->buf` before scanning
   (the last worker writes the NUL), instead of the calling thread doing
   a full-buffer `memcpy` before/while the workers scan; borrow mode has
   no copy.
5. **Bench additions:** parse rows `leptris_index_par2`,
   `leptris_index_par8`, `leptris_index_par_borrow`; `bench_simdxml
   bigquery` (mmap'd file, borrow parse, parse/eval timed separately).

### Measured — parse-only, single-thread before/after

Apple M5 Max (18 cores), macOS, Release + thin LTO; base = `origin/main`
archived and built identically; interleaved base/new process pairs,
median of 3 (small shapes, 5 rounds each) or 5 cycles (large shapes, 3
rounds each); host load ~9–18 on the shared machine, so ratios are the
signal and absolute numbers drift with load. CPU-time med/min, ms:

| shape | tool | base med / min | phase-10 med / min | change |
|---|---|---|---|---|
| tiger_69kb.svg | `leptris_index` | 0.0205 / 0.0203 | 0.0206 / 0.0205 | neutral |
| tiger_69kb.svg | `leptris_index_borrow` | 0.0192 / 0.0190 | 0.0194 / 0.0193 | neutral |
| patent_1mb.xml | `leptris_index` | 0.1337 / 0.1325 | 0.1344 / 0.1326 | neutral |
| patent_1mb.xml | `leptris_index_borrow` | 0.1192 / 0.1168 | 0.1194 / 0.1188 | neutral |
| attrheavy_1mb.xml | `leptris_index` | 0.3392 / 0.3353 | 0.3378 / 0.3353 | neutral |
| attrheavy_1mb.xml | `leptris_index_borrow` | 0.3230 / 0.3224 | 0.3200 / 0.3189 | +0.9 % |
| attrheavy_10mb.xml | `leptris_index` | 3.3972 / 3.3733 | 3.3771 / 3.3643 | +0.6 % |
| attrheavy_10mb.xml | `leptris_index_borrow` | 3.2250 / 3.2203 | 3.2042 / 3.1978 | +0.6 % |
| textheavy_1mb.xml | `leptris_index` | 0.0396 / 0.0390 | 0.0394 / 0.0389 | neutral |
| textheavy_1mb.xml | `leptris_index_borrow` | 0.0253 / 0.0251 | 0.0255 / 0.0254 | neutral |
| pubmed_like_195mb.xml | `leptris_index` | 63.99 / 63.17 | 64.00 / 62.90 | neutral |
| pubmed_like_195mb.xml | `leptris_index_borrow` | 60.79 / 59.80 | 60.82 / 60.07 | neutral |
| dblp_like_256mb.xml | `leptris_index` | 113.82 / 110.70 | 115.79 / 114.43 | −1.7 % |
| dblp_like_256mb.xml | `leptris_index_borrow` | 109.14 / 106.40 | 111.57 / 109.83 | −2.2 % |

The FULL scanner's algorithm is unchanged (always-inline mode
specialization restored pubmed and small shapes to parity; dblp's ~2 %
is LTO code-layout wobble — the copy row was within 0.6 % on a re-run
after moving the new struct fields after the name ring). No large-shape
regression is accepted from the parallel work: the parallel result feeds
single-thread tables unchanged.

### Measured — parallel scaling (single vs 2/4/8 threads) and old vs new

Release + thin LTO; wall-clock medians, ms (CPU-time medians in the
4-thread column); base = `origin/main` old pre-scan parallel. `par`
rows are copy mode; `par_borrow` is 4 threads with
`LEPTRIS_INDEX_BORROW_INPUT`.

| shape | base par4 wall / cpu | new par2 wall | new par4 wall / cpu | new par8 wall | new par4 borrow wall | 4T wall speedup vs base | 4T vs new single |
|---|---|---|---|---|---|---|---|
| tiger_69kb.svg | 0.0537 / 0.0978 | 0.0556 | 0.1062 / 0.1836 | 0.1740 | 0.0933 | 0.51× | slower (tiny) |
| patent_1mb.xml | 0.2715 / 0.3948 | 0.1398 | 0.1554 / 0.3328 | 0.2238 | 0.1364 | 1.75× | 0.86× |
| attrheavy_1mb.xml | 0.4201 / 0.6984 | 0.2584 | **0.2035** / 0.5792 | 0.2750 | **0.1947** | 2.06× | **1.64×** |
| attrheavy_10mb.xml | 3.9643 / 6.4750 | 2.2071 | **1.4572** / 4.9517 | 0.9136 | 1.2005 | 2.72× | **2.30×** |
| textheavy_1mb.xml | 0.2052 / 0.2540 | 0.0675 | 0.0954 / 0.1967 | 0.1560 | 0.0885 | 2.15× | 0.41× |
| pubmed_like_195mb.xml | 73.313 / 116.532 | 36.4906 | **20.5706** / 76.934 | **12.5023** | **18.5620** | 3.56× (5.86× @8T) | **3.11×** |
| dblp_like_256mb.xml | 143.708 / 222.930 | 75.7878 | **37.8283** / 144.622 | **22.4036** | **35.3597** | 3.80× (6.41× @8T) | **3.06×** |

- **PubMed-size wall-clock now wins clearly**: 195 MB single-thread
  64.0 ms (borrow 60.8) → 4-thread **20.6 ms** (borrow **18.6 ms**),
  8-thread **12.5 ms**; CPU sum at 4 threads 76.9 ms is 1.20× the
  single-thread scan (old: 1.90×). That is under the issue's ≤88 ms
  PubMed 4-thread target with wide margin on this M5 host.
- **DBLP 256 MB**: 115.8 ms single → **37.8 ms** 4-thread → **22.4 ms**
  8-thread; 4-thread CPU 144.6 ms = 1.25× single (old 1.93×).
- **attrheavy_1mb** 4-thread wall **0.2035 ms** (borrow 0.1947 ms) meets
  the issue's ≤210 µs parse target on this host; single-thread remains
  0.32 ms.
- **Small shapes**: below ~1 MB the thread spawn + merge overhead loses
  to the single-thread scan (`tiger_69kb` 71 KB: 0.106 ms vs 0.021 ms;
  `textheavy_1mb` 0.095 vs 0.039 ms). `IDX_PARALLEL_MIN_LEN` stays at
  64 KiB so the existing >64 KiB correctness tests keep exercising the
  parallel path; callers can pass `n_threads <= 1` for small inputs.
- Copy vs borrow at 4 threads: +2.0 ms on pubmed 195 MB, +2.5 ms on
  dblp 256 MB (the distributed slice copy).

### Measured — query end-to-end (single-thread, unchanged)

LTO, interleaved base/new, 2 cycles × 3 rounds, wall med ms:

| shape, expression | tool | base | phase 10 |
|---|---|---|---|
| attrheavy_10mb `//record` | `leptris_index` | 3.409 | 3.382 |
| attrheavy_10mb `count(//record)` | `leptris_index` | 3.419 | 3.377 |
| attrheavy_10mb `count(//record)` | `leptris_index_stream` | 3.820 | 3.834 |
| pubmed `//MeshHeading` | `leptris_index` | 65.421 | 67.019 |
| pubmed `count(//MeshHeading)` | `leptris_index` | 66.133 | 66.436 |
| pubmed `count(//MeshHeading)` | `leptris_index_stream` | 48.653 | 49.047 |
| pubmed `contains(string(//MeshHeading[1]), 'x')` | `leptris_index_stream` | 0.001 | 0.001 |
| dblp `//article` | `leptris_index` | 124.011 | 123.769 |
| dblp `count(//article)` | `leptris_index` | 120.242 | 121.913 |
| dblp `count(//article)` | `leptris_index_stream` | 84.137 | 84.671 |

Neutral within ±2 % shared-host noise (the query path is unchanged).

### Measured — 4 GB synthetic DBLP end-to-end (`bench_simdxml bigquery`)

`dblp_like_4gb.xml` = 15 copies of the `dblp_like_256mb` body wrapped in
one `<dblp>` root: **4,026,535,989 bytes**, 11,949,210 `<article>`
elements (superset of the 256 MB shape; generated under `build/`, not
committed). mmap'd read-only, `LEPTRIS_INDEX_BORROW_INPUT` (no input
copy), warm page cache, one parse per round in fresh LTO processes,
wall ms:

| query | variant | parse | eval | e2e (runs) |
|---|---|---|---|---|
| `//article` | single-thread index (mmap borrow) | 2091–2171 | 130–144 | **2221–2315** |
| `//article` | 4-thread parallel (mmap borrow) | 718–763 | 69–71 | **787–834** (2.8×) |
| `count(//article)` | single-thread index | 2029 | 122 | 2151 |
| `count(//article)` | 4-thread parallel | 678 | 30 | 708 |
| `count(//article)` | streaming pushdown (no tables) | — | — | 1747 |

- **5.1 GB target caveat — the index cannot accept a real 5.1 GB file
  (phase 10; resolved in phase 11 by the segmented layout).**
  Every offset in the structural index is a `uint32_t`; all three entry
  points reject lengths above `0xFFFFFF00` (4 GiB − 256) up front with
  `LEPTRIS_ERROR_NOT_SUPPORTED` (verified on a sparse 4,294,967,041-byte
  file: `parse`, `parse_parallel` and `stream_eval` all return
  `NOT_SUPPORTED`; `SizeCeilingRejected` pins this). The 4.03 GB row
  above is the largest supported synthetic DBLP; a linear extrapolation
  to 5.1 GB would be ~2.8–2.9 s single-thread, **~1.0–1.06 s** 4-thread
  parallel and ~2.2 s streaming `count`, all under the ≤3.1 s target —
  but only if the real file fits, which requires 64-bit offsets /
  segmented indexing (new design, not done here). The docs previously
  said "2 GiB or more"; corrected to the actual 4 GiB − 256 guard.
- On the 4 GB shape the parallel path's memory peak is ~2× the tables
  (part arrays + destination arrays, ~9.4 GB), so multi-round runs in
  one process show page-fault/compressor pressure (par wall drifted to
  ~2 s); fresh-process warm-cache rounds are reported above and a
  direct-write/streaming merge is the memory fix (remaining).

### CLI over the index (`--index-threads 4`)

`leptris xpath --index[--index-threads 4]` automatically rides the new
parallel parse (CLI reads the file into its buffer and borrows it).
attrheavy_10mb, CLI wall med of 3 runs:
`count(//record)` 8.55 ms single → **6.66 ms** 4-thread (Phase 8's old
prescan path measured 10.3 → 21.7 ms on M1 Max); `//record`
68.3 → 64.0 ms (the printer dominates). `CliXpath.*` 12/12 on the LTO
build run from the build directory.

### Measured and rejected (phase 10)

- **Runtime-mode shared scanner** (first version of `IDX_PART_FRAG` in
  the shared `idx_scan_range` with a runtime `mode`): interleaved LTO
  A/B showed **2–4 % single-thread regression** on tiger/patent/pubmed/
  dblp (per-text mode/depth branches in FULL). Fixed with
  `LEPTRIS_ALWAYS_INLINE` on `idx_scan_range` + constant mode at both
  call sites; pubmed/attrheavy/small shapes back to parity.
- **Per-candidate backward boundary validation** (`idx_boundary_ok` on
  every `>` candidate): O(text × `>`) on text containing many `>` bytes
  — the 140 KB text-gt test took **2.7 s** in test_index. Replaced by
  token-end jumping (`idx_token_end` + `idx_find_boundary`); test suite
  back to 23 ms total.
- **Boundary search that only looks at the next `<` after the target**
  (considered): would miss the clean boundary when a target sits inside
  a long tag/comment/CDATA and push splits into look-alike markup. The
  shipped search tries the containing token's end first, then walks
  forward.
- **Raising `IDX_PARALLEL_MIN_LEN`** (e.g. 256 KB–1 MB to avoid small
  shape overhead): not done — existing >64 KB tests are written against
  the 64 KB threshold; recorded as a remaining ergonomic knob.
- **Single-thread attrheavy micro-opts:** not attempted (phase 9's
  rejects stand); the parallel path is the new lever for attrheavy
  (1 MB 4-thread 0.20 ms, 10 MB 4-thread 1.46 ms / 8-thread 0.91 ms).
- **Memory-peak reduction** (direct-write merge / freeing part arrays
  into destination early): not done; part tables stay alive until the
  parallel copy finishes (~2× table footprint for huge inputs).

### Tests added (phase 10, `test/index/test_index.cpp`, 30 → 34)

- `ParallelFragmentArbitraryBoundaries`: five >64 KiB documents whose
  split targets exercise non-root-depth chunks: (a) a 40-deep element
  chain over a 140 KB text run full of raw `>` bytes (boundary search
  must reject text `>` and snap to close tags at depth > 1; later chunks
  pop dozens of inherited elements), (b) `>` in quoted attribute values,
  comments, PIs and CDATA plus UTF-8 names/values, (c) a 30 KB prolog
  comment + DOCTYPE and a 40-comment epilog (H == 0 chunks: doc-level
  text dropped, misc owners NONE), (d) self-closed root + 1,200-comment
  epilog, (e) BOM + UTF-8 declaration and long attribute-heavy body.
  Every doc is compared single-thread vs parallel 2/3/4/8 (copy) plus
  4-thread borrow via `expect_same_index`; all take the fragment fast
  path (verified with temporary fallback instrumentation).
- `ParallelFragmentMalformedRejected`: seven >64 KiB malformed docs —
  cross-chunk close mismatch (pop name check), unclosed element, extra
  close tag, second root, document-level non-whitespace text,
  document-level CDATA, DOCTYPE nested inside an element — must return
  `LEPTRIS_ERROR_PARSE` on single-thread and parallel 2/4/8.
- `ParallelFragmentAmbiguousBoundaryFallsBack`: lengths chosen so the
  len/4 split target lands inside `<x>` in a CDATA section; the token
  search accepts a boundary right after it, chunk 0's scan fails (CDATA
  unterminated) and the valid document must still produce identical
  tables through the single-thread fallback (verified `scan_ok=0`).
- `SizeCeilingRejected`: length `0xFFFFFF01` is rejected up front by
  `leptris_index_parse`, `leptris_index_parse_parallel` (copy and
  borrow) and `leptris_index_stream_eval` without reading the buffer.

### Correctness verification

- Byte-identical tables (tags/attrs/texts/miscs/names/root, copy and
  borrow, 2/4/8 threads) verified on all eight generated shapes
  including `pubmed_like_195mb.xml` and `dblp_like_256mb.xml` with a
  standalone probe comparing every table with `memcmp`.
- Release + thin LTO: `test_index` **34/34**, `test_parser` 128/128,
  `test_abi` 18/18, `test_xpath` 121/121, `test_cli` `CliXpath.*`
  12/12 (from the build dir, where `cli/leptris` resolves).
  Release (LTO off) same suites: `test_index` 34/34, `test_parser`
  128/128, `test_abi` 18/18, `test_xpath` 121/121.
- Build warnings: `grep -c "error:"` = 0 on the Release (LTO off) and
  LTO builds; `index.c` warning-clean for `-arch arm64`,
  `-arch x86_64` (SSE2) and `-arch x86_64 -mavx2` (cross-compile only;
  no x86 hardware and no Rosetta on this host, so the AVX2 branch is
  still not executed/timed on hardware).

### Footprint

Core `LeptrisIndexTag` is still **16.00 B/tag** (`_Static_assert`); the
single-thread tables are byte-identical to phase 9. The new fragment
bookkeeping fields were appended after the recent-name ring so the
hot `struct leptris_index` layout is unchanged; `pops`/`opens` exist
only on transient part objects during a parallel parse and are freed
with the parts.

### Remaining toward #2611

- **5.1 GB DBLP** needs a layout beyond the uint32 offset ceiling
  (`0xFFFFFF00` = 4 GiB − 256; enforced by `SizeCeilingRejected`);
  64-bit offsets or a segmented/streamed index design. At 4.03 GB the
  targets are met with margin (single 2.2–2.3 s, 4-thread 0.79–0.83 s,
  `count` stream 1.75 s).
- **attrheavy_1mb single-thread** still 0.320 ms borrow / 0.337 ms copy
  vs the ≤0.210 ms target; the 4-thread fragment parse reaches
  0.195–0.204 ms wall on this host, but the single-thread per-attribute
  chain / 24 B fill needs a cheaper NEON↔GPR path or the AVX2-only fast
  path timed on x86 hardware.
- **tiger_69kb** 19.4 µs borrow (20.6 µs copy) vs ≤19 µs — at the
  boundary; small-input parallel overhead (71 KB) is above single.
- **Parallel memory peak**: part tables + destination tables ≈ 2× for
  huge inputs (4 GB shape ~9.4 GB transient); direct-write or streaming
  merge would cut peak and the remaining ~1.2× CPU overhead.
- **AVX2 hardware execution/timing** (cross-compile clean only) and an
  idle-host 4/8-thread verification (this run shared an 18-core host at
  load ~7–18).

## Phase 11 — segmented index for > 4 GiB inputs, 5.1 GB DBLP end-to-end, direct-write single-thread scan

### Diagnosis

Every table offset was a `uint32_t` and all three entry points rejected
inputs above `0xFFFFFF00` (4 GiB − 256) with
`LEPTRIS_ERROR_NOT_SUPPORTED`, so the real 5.1 GB DBLP file could not be
indexed; the 4.03 GB synthetic DBLP was the largest supported shape.
The narrow index already meets the parse/query targets on the 4.03 GB
shape (phase 10), so the slice is to lift the ceiling without changing
the 16-byte tag record or the ≤ 4 GiB path, and keep the 5.1 GB e2e row
under the ≤ 3.1 s target on the same harness.

### Design shipped — canonical segmented index

1. **Canonical segments fixed by the input length alone.** Inputs above
   `0xFFFFFF00` are cut at markup-token boundaries into segments
   targeting 256 MiB (the target scales up only above 255 × 256 MiB =
   64 GiB; hard per-segment limit `0xFFFFFF00`; at most 255 segments,
   about 1 TiB total; `uint8_t` segment ids). Boundaries are found with
   the phase-10 fast boundary heuristic (`idx_find_seg_boundary`, a
   variant that also accepts a token ending at EOF). If a segment scan
   fails, the plan is retried once with a verified token walk
   (`idx_plan_segments_safe`: quote-aware tag/comment/CDATA/PI/DOCTYPE
   token ends, text skipped via `memchr('<')`), so comment/CDATA
   look-alike markup at a target can never reject a valid document;
   malformed input fails the retry too and returns `LEPTRIS_ERROR_PARSE`.
   Because the segmentation depends only on `len`, the single- and
   multi-thread tables are byte-identical.
2. **Segment-relative offsets in the same compact records.** Within a
   segment the existing 16-byte `LeptrisIndexTag` and side-table records
   keep `uint32_t` offsets relative to the segment start; the core is
   still **16.00 B/tag** (`_Static_assert`). A small side table per
   record maps offsets back to absolute bytes: `tag_end_seg` (tag
   `end_off` can live in a later segment than `open_off`), `text_seg`,
   `misc_seg`, `name_seg`, plus `seg_base[seg]` and
   `seg_tag_base[seg]` (tag open segments are derived from the tag
   range; an attribute's segment is its owner tag's open segment because
   a start-tag token is never split across a boundary). On the 5.1 GB
   DBLP shape the side bytes add **~2.0 B/tag** (one byte per tag end and
   per text run; misc/name/segment tables negligible). Indexes at or
   below the old ceiling never allocate these fields and their tables
   are unchanged (absolute offsets, no side tables).
3. **Public 64-bit offset accessors.** `leptris_index_is_segmented`,
   `leptris_index_segment_count`, `leptris_index_segment_base`, and
   `leptris_index_tag_open_offset` / `tag_end_offset` /
   `attr_name_offset` / `attr_value_offset` / `text_offset` /
   `misc_offset` / `name_offset` return absolute byte offsets for both
   layouts (for a non-segmented index they return the existing uint32
   fields). The raw table `.off`/`.open_off`/`.end_off` fields of a
   segmented index are segment-relative and documented as such; all
   other fields (name_id, parent, owner, lengths, kinds, flags) are
   unchanged.
4. **Parallel path parity with one part per segment.** The parallel
   entry (`leptris_index_parse_parallel`, `n_threads > 1`) scans each
   canonical segment in its own worker (`FRAG` for segment 0, `MID` for
   the rest — `IDX_PART_MID` suppresses BOM/XML-declaration document
   start rules for segments after the first), using per-segment fragment
   parts and the inherited-stack metadata merge, extended with segment
   bases: `idx_seg_merge_meta` interns names in document order with
   their first-occurrence segment, replays the global open stack across
   segments (close-tag names compared across segment buffers), records
   the closing segment in each pop fix, and snapshots segment tag bases;
   `idx_seg_copy_part` copies records and stamps `tag_end_seg` /
   `text_seg` / `misc_seg`. Results are byte-identical to the
   single-thread path (verified by tests).
5. **Direct-write single-thread scan (no part tables, no copy).** The
   single-thread entry (`leptris_index_parse`, and `parse_parallel` with
   `n_threads <= 1`) scans each canonical segment straight into the
   destination tables with the new append scanner modes
   (`IDX_PART_APPEND_DOC` / `IDX_PART_APPEND_MID`): the scanner's local
   tag indices are global indices, its open stack/close records feed an
   incremental per-segment replay (inherited parent/owner resolution
   against a segment-start snapshot, inherited close matching, document-
   level text validation/dropping, DOCTYPE-owner check), segment-local
   names are interned into the global name table in document order, and
   the `*_seg` bytes are stamped in place. Append growth projects the
   final capacity from the **absolute** document position
   (`scan_off + pos` over `scan_total`) and uses the estimate directly
   (`idx_grow_append`) instead of doubling on top of it. This removes
   both the second table set and the merge copy from the single-thread
   path, and produces exactly the same records/side tables as the
   parallel merge.
6. **Streaming pushdown over > 4 GiB.** `leptris_index_stream_eval`
   drops the ceiling; `idx_find_seq` returns `int64_t` (LLP64-safe), and
   the wide (> ceiling) scanner uses `size_t` name offsets on its open
   stack. The narrow scanner keeps its compact 8-byte
   (`uint32_t off, len`) stack entry as a separate twin: a shared
   `size_t` entry regressed `count(//article)` streaming **+6.9 %** on
   dblp 256 MB; the split restores neutrality.
7. **Memory bookkeeping and CLI.** `leptris_index_memory_bytes` counts
   the segment base/side arrays. The merge copy releases a part's table
   arrays as soon as its destination slice is copied
   (`idx_free_part_tables`; no effect on macOS `ru_maxrss` because
   freed large malloc pages stay counted, but it returns pages on
   allocators that release large blocks, e.g. glibc). `cli/index_output.c`
   uses the absolute-offset accessors throughout, so `leptris xpath
   --index` prints segmented indexes correctly.
8. **Limits.** Inputs above 255 segments (~1 TiB), inputs whose single
   markup token/text run exceeds a segment limit (a valid comment/text
   run cannot exceed the uint32 `len` field anyway), and any input above
   the ceiling on a 32-bit build return `LEPTRIS_ERROR_NOT_SUPPORTED`.

### Measured — narrow path unchanged (≤ 4 GiB)

Release, **LTO off**, Apple M5 Max (18 cores), same-session interleaved
base = `origin/main` (`eb62e3e0`) vs this branch; `bench_simdxml parse`,
CPU-time medians/min, ms (2–5 cycles, 3–5 rounds each; shared host load
~3–5 during the final run, ~10–48 earlier). The narrow scanner's FULL /
FRAG codegen is unchanged; differences are shared-host noise/layout:

| shape | tool | base med / min | phase-11 med / min | change |
|---|---|---|---|---|
| tiger_69kb.svg | `leptris_index` | 0.0213 / 0.0207 | 0.0213 / 0.0210 | −0.0 / +1.4 % |
| tiger_69kb.svg | `leptris_index_borrow` | 0.0201 / 0.0194 | 0.0199 / 0.0196 | −0.9 / +1.0 % |
| patent_1mb.xml | `leptris_index` | 0.1381 / 0.1364 | 0.1395 / 0.1383 | +1.0 / +1.4 % |
| patent_1mb.xml | `leptris_index_borrow` | 0.1238 / 0.1219 | 0.1249 / 0.1239 | +0.9 / +1.6 % |
| attrheavy_1mb.xml | `leptris_index` | 0.3443 / 0.3407 | 0.3478 / 0.3408 | +1.0 / +0.0 % |
| attrheavy_1mb.xml | `leptris_index_borrow` | 0.3342 / 0.3300 | 0.3305 / 0.3258 | −1.1 / −1.3 % |
| textheavy_1mb.xml | `leptris_index` | 0.0383 / 0.0379 | 0.0389 / 0.0371 | +1.7 / −2.1 % |
| attrheavy_10mb.xml | `leptris_index` | 3.330 / 3.314 | 3.333 / 3.282 | +0.1 / −1.0 % |
| attrheavy_10mb.xml | `leptris_index_borrow` | 3.177 / 3.141 | 3.157 / 3.122 | −0.6 / −0.6 % |
| pubmed_like_195mb.xml | `leptris_index` | 61.53 / 59.84 | 61.66 / 60.64 | +0.2 / +1.3 % |
| pubmed_like_195mb.xml | `leptris_index_borrow` | 57.41 / 57.11 | 57.82 / 57.19 | +0.7 / +0.1 % |
| pubmed_like_195mb.xml | `leptris_index_par_borrow` | 65.32 / 65.10 | 66.39 / 65.78 | +1.6 / +1.1 % |
| dblp_like_256mb.xml (5-cycle focused) | `leptris_index` | 115.38 / 109.77 | 112.02 / 108.01 | −2.9 / −1.6 % |
| dblp_like_256mb.xml (5-cycle focused) | `leptris_index_borrow` | 105.32 / 103.55 | 106.77 / 104.27 | +1.4 / +0.7 % |

Streaming scalar pushdown A/B (4 cycles, 3 rounds):
`count(//MeshHeading)` pubmed 45.88 → 45.89 ms (0.0 %);
`count(//article)` dblp 80.02 → 79.31 ms (−0.9 %). Query rows
(`//record`, `count(//record)`, `//MeshHeading`, `count(//MeshHeading)`,
`//article`, `count(//article)`) were neutral within ±2 % apart from
shared-host noise on two 2-cycle samples.

### Measured — 5.1 GB synthetic DBLP end-to-end

`dblp_like_5gb.xml` = 19 copies of the `dblp_like_256mb` body wrapped in
one `<dblp>` root: **5,100,278,905 bytes**, 158,972,868 tags,
15,135,666 `<article>` elements (generated under `build/`, not
committed). Release, **LTO off**, M5 Max, mmap'd read-only with
`LEPTRIS_INDEX_BORROW_INPUT`, warm page cache, shared host (load ~3–10;
one fresh run hit an 8.1 s I/O outlier); `bench_simdxml bigquery`,
`--threads 4`.

| query | variant | parse | eval | e2e (runs) |
|---|---|---|---|---|
| `//article` | single-thread index (mmap borrow) | 2.68–2.83 s | 0.10–0.12 s | **2.84–2.93 s** (3-round med 2.76 / fresh; min 2.69) |
| `//article` | 4-thread parallel (mmap borrow) | 0.92–1.02 s | 0.09 s | **1.01–1.12 s** (3-round med 1.02; min 0.95) |
| `count(//article)` | streaming pushdown (no tables) | — | — | **1.89–2.01 s** (min 1.69) |
| `count(//article)` | single-thread index | 2.63–2.75 s | 0.06–0.08 s | **2.72–2.81 s** (min 2.52) |
| `count(//article)` | 4-thread parallel | 0.86–1.44 s | 0.04 s | **0.90–1.49 s** (clean 0.90; min 0.83) |

Both variants of the 5.1 GB `//article` row are under the issue's
≤ 3.1 s target; the 4-thread row has ~3× margin. `//article` returns
`nodeset:15135666` (19 × 796,614) and `count(//article)` returns
`1.51357e+07` — identical for single, parallel and stream.

Fresh-process parse-only (`seg_bench`, same file, mmap borrow):

| thread count | parse wall / CPU | index bytes | peak RSS |
|---|---|---|---|
| single (direct append) | **2.60 s** / 2.60 s | 6.316 GB (1.03× projection slack) | **10.6 GB** |
| 4-thread (parts + merge) | **0.88–1.01 s** / 3.34–3.54 s | 6.132 GB (exact) | 17.1 GB |

The 5.1 GB index is 38.6 B/tag total tables (≈ 36.6 B/tag narrow
equivalent + ~2.0 B/tag segment side bytes); the 16.00 B/tag core is
unchanged. Copy mode on a 5.1 GB sparse file (`LEPTRIS_INDEX_BORROW_INPUT`
off) parses in 1.49 s single / 1.04 s 4T with 10.2 GB RSS (5.1 GB input
copy + caller mapping); borrow mode is the intended large-file path.

### Boundary and sparse tests (POSIX, ~1.2–1.5 s each)

- `SizeCeilingBeyondMaxRejected`: `255 × 0xFFFFFF00 + 1` bytes is
  rejected up front with `LEPTRIS_ERROR_NOT_SUPPORTED` by `parse` and
  `parse_parallel` (copy and borrow) without reading the buffer.
- `SegmentedSparseBoundary`: a sparse file of exactly **4,294,967,041
  bytes** (`0xFFFFFF01`, one byte above the old ceiling) with an XML
  declaration, DOCTYPE, two multi-GB comment holes and elements before,
  between and after the segment boundaries. Verifies the segmented
  flag, segment count/bases, absolute tag/attribute/text/misc/name
  offsets, raw segment-relative `open_off` (a tag at a segment base is
  raw 0), sibling/depth derivation, string values, `leptris_index_eval`,
  2- and 4-thread parallel byte-identical tables + offsets, and
  streaming count.
- `SegmentedSparseFiveGBWideOffsets`: a **5.1 GB** sparse file
  (5,100,000,000 bytes) with tags, attributes, a character text run, a
  CDATA text run, a PI, comments and an interned name (`a1`) first
  occurring above 2^32. Verifies 64-bit accessors > 4 GiB, string
  values (including CDATA), eval `count`/wildcard/`contains`, 4-thread
  parallel identity (tables, offsets, segments), streaming count and
  string collection, and that a private COW patch making the root's
  cross-segment close tag mismatched returns `LEPTRIS_ERROR_PARSE`.
- `SegmentedSparseAmbiguousBoundaryFallsBack`: a look-alike `<x>` inside
  the comment at the first segment target makes the fast boundary
  heuristic accept a cut inside the comment; the segment scan fails and
  the verified token walk retry parses the valid document identically
  (single and 2-thread).
- CLI over the 5.1 GB sparse file (`leptris xpath --index` and
  `--index-threads 4`, borrow mode): `count`, `string`, XML and JSON
  outputs match expected values (`<a1 k="v">post</a1>` etc.).
- Full suites (Release, LTO off): `test_index` **37/37**,
  `test_parser` 128/128, `test_abi` 18/18, `test_xpath` 121/121,
  `test_cli` `CliXpath.*` 12/12. Cross-compile warning-clean for
  `index.c` on arm64, x86_64 (SSE2) and x86_64 `-mavx2`, and for
  `cli/index_output.c` on arm64/x86_64. Build `grep -c "error:"` = 0.

### Measured and rejected (phase 11)

- **Parts+merge for single-thread (> 4 GiB).** The first segmented
  implementation used the parallel parts+merge path for single-thread
  too: 5.1 GB parse 2.97–3.14 s + copy overhead, e2e 3.25–3.44 s in
  `bigquery`, peak RSS 17.1 GB. Replaced by the direct append scan:
  2.60 s parse, 2.84–2.93 s e2e, 10.6 GB RSS.
- **Append growth with base-relative projection + doubling.** Projecting
  only records added since the segment start and falling back to
  capacity doubling when the projection guard tripped (`pos < len/16`)
  over-allocated ~1.65× (index bytes 9.70–10.67 GB, parse 2.59–2.63 s).
  Fixed with absolute-position projection (`scan_off + pos` over
  `scan_total`) and direct projection growth: 6.32 GB (1.03× slack),
  2.60 s.
- **Releasing part tables early during the merge copy.** `ru_maxrss` on
  macOS stayed unchanged (probe: 20 × ~280 MB parts copied into lazy
  3-array destination, peak 11.75 GB with or without per-part frees;
  `malloc_zone_pressure_relief` had no effect). An `mmap`-backed part
  probe did show the potential (6.17 GB peak), but a platform-specific
  allocator for parts was not adopted; the single-thread direct path
  removes its 2× peak instead. The early free is kept (harmless; helps
  allocators that unmap large blocks).
- **Shared `size_t` stream stack.** Using `size_t off, len` in the one
  `idx_stream_scan` regressed dblp `count(//article)` streaming by
  **+6.9 %** (interleaved 5 cycles). Narrow keeps `uint32_t` entries;
  the wide (> ceiling) scanner is a separate `size_t` twin → pubmed
  0.0 %, dblp −0.9 %.
- **Always walking token boundaries (pre-scan) for segment cuts.** Not
  adopted: it would serialize a full extra pass before parallel
  scanning. The fast heuristic covers normal documents; the verified
  walk runs only as a retry after a parse failure (ambiguous look-alike
  boundary or malformed input).

### Remaining toward #2611

- **Real 5.1 GB DBLP dump** was not downloaded; the 5.1 GB synthetic
  DBLP shape is measured end-to-end and meets ≤ 3.1 s (4T ~1.0 s,
  single ~2.8 s). M4-class hardware and x86_64 AVX2 execution/timing
  remain unmeasured (cross-compile clean only).
- **Parallel transient memory** is still ~2× tables + mmap input
  (17.1 GB on the 5.1 GB shape; direct single is 10.6 GB). A
  direct-write/streaming parallel merge (or two-pass count + direct
  parallel write) would bring parallel near 1× tables (~11.4 GB total)
  and is the remaining memory lever for 16 GB-class machines.
- **attrheavy_1mb single-thread** still ~0.33 ms borrow vs the
  ≤ 0.210 ms target (4-thread meets); **tiger_69kb** remains at the
  19 µs boundary.
- **Segmented ceiling:** 255 segments × 4 GiB − 256 (~1 TiB) and
  per-token length limits; larger inputs return `NOT_SUPPORTED`.
- **CLI 5.1 GB timing row:** CLI over the 5.1 GB sparse file is
  verified functionally; the CLI still reads the file into a buffer
  rather than mmap'ing it, so the `bigquery` mmap rows are the 5.1 GB
  performance numbers.

---

## Phase 12 — uniform 16-byte attribute-row fast path, long-value fast continuation, parallel peak-RSS fix

### Diagnosis

- **attrheavy_1mb single-thread** (0.305 ms borrow, 3.2 GB/s) is
  attribute-bound. A synthetic decomposition (`<record/>` lines vs the
  full record shape) put 6,999 self-closed tags + 6,999 text runs at
  ~42 µs and the 62,982 attributes at ~237 µs (~4.2 ns / ~18–22 cycles
  per attribute). The ARM64 `-O3` disassembly of `idx_scan_range` (FULL)
  showed the short-attribute short loop at ~84–98 instructions per
  attribute: the long-step `bl` shared the loop latch, so its
  caller-saved clobbers forced the short path to rematerialize
  loop-invariant constants (`~w0 & HIGHS`, `NEG_ONES`, name-class table
  adrp/add) and spill `aend`/`len`/`a` every iteration; the serial
  chain was load w0 → `=` ctz → variable shift to opening quote → quote
  mask clear → ctz → buffer-load quote confirmation → pnext (~18–20
  cycles).
- **tiger_69kb** (19.2 µs borrow) spends 44,978 of its 50,913
  attribute-value bytes in values ≥ 32 bytes (`d` ~123 B × 365,
  `transform` ~40 B × 64). Every such attribute failed the 16-byte
  short probe and the 32-byte long probe, then fell back to the generic
  loop, which re-scanned the name and called `idx_scan_quoted`
  (including another SWAR pass over bytes already loaded).
- **Parallel transient peak on 5.1 GB**: parts are built as separate
  table sets and copied into the destination; on macOS `free()` of
  large malloc blocks does not return pages to the process RSS, so
  parts + destination stack (~2× tables = 17.0 GB decimal with the
  5.1 GB input). `madvise(MADV_DONTNEED / MADV_FREE /
  MADV_FREE_REUSABLE)` left `ps` RSS unchanged; only `munmap` drops
  the pages.

### Levers shipped

1. **Short-attribute step rewrite (`idx_fast_attr_short`).** The
   attribute run is split into a tight short-only loop (no call on its
   back edge, so constants stay in registers) plus an outer loop that
   hands long attributes to the out-of-line long step. The ending quote
   is derived from the two loaded words in parallel (the opening quote
   is matched by comparing the first `"` position with `eq+1`, no
   variable shift), and the closing-quote candidate is confirmed from
   the register words. A borrow out of the opening-quote zero lane can
   only raise the byte directly after it (`'#'` at the value start), so
   only a candidate exactly at the value start is confirmed against a
   small `'#'`-chain loop; every later lowest flag is a genuine quote.
2. **Uniform 16-byte row path.** Inside the short step a 2-character
   name template (`ab="`, bytes 2..3 of the first word == `0x223D`)
   bypasses the `=`/opening-quote position derivation; for the exact
   16-byte row shape (` aN="<10 bytes>"`, closing quote at byte 14) one
   NEON 16-byte load checks "exactly two double quotes" (`vaddlv` sum
   == 510, so none inside the value) and the suspect mask, then fills
   the 24-byte record with constant `value_len=10`. Non-matching
   attributes fall through to the template SWAR close or the generic
   short derivation unchanged; all paths record identical fields and
   flags (differential hash-verified against `origin/main`).
3. **Long-value fast continuation (`idx_fast_attr_long`).** When the
   closing quote is past the 32-byte window, the long step now calls
   `idx_scan_quoted` from the value start and fills the record directly
   instead of returning 0 and re-parsing the name in the generic loop
   (covers SVG `d`/`transform` and other long attribute values).
4. **Parallel peak-RSS fix.**
   - For parallel inputs at or above 1 GiB
     (`IDX_BIG_ALLOC_INPUT_MIN`), a part's table arrays at or above
     1 MiB are mmap/VirtualAlloc-backed (`big_alloc`), with a matching
     size-keyed free; smaller inputs keep malloc so repeated in-process
     parses retain malloc's page reuse. Stands down under ASAN and on
     targets without mmap (wasm).
   - During the merge copy, consumed source pages are `munmap`ped in
     page-aligned 4 MiB batches (`idx_release_prefix`; copy loops are
     batched every 4096 records), and each part table is freed as soon
     as its copy finishes. `munmap` over an already-unmapped prefix is
     harmless on macOS and Linux.
   - `idx_free_parts` frees part tables through the matching allocator
     before the generic teardown, so error/fallback paths are safe.
5. **Tests added** (`test/index/test_index.cpp`, 37 → 40):
   `ExactSixteenByteRowAttributes` (10-byte values with `&`, tab, CR,
   LF, leading `#`, embedded single quote, short/empty fallbacks, a
   500-record mixed run single vs parallel 2/4/8, embedded-quote
   malformed rejection), `LargeTableAllocationRoundTrip` (12 MB, 80k
   records / 720k attrs single + parallel 2/4/8 byte-identical),
   `SegmentedSparseBigPartTablesParallel` (4,294,967,041-byte sparse
   file with 300k tags/attrs/text runs in segment 0 — tables 4.8–7.2
   MB, above the 4 MiB release batch — plus a multi-GB comment hole;
   single vs parallel 2/4 identical tables/offsets; exercises the big
   allocator, prefix release and per-table frees).

### Measured — parse-only (CPU-time medians/min, ms)

Apple M5 Max (18 cores), macOS, Release, **LTO off**, base =
`origin/main` `014f3c75`; same-session interleaved base/new process
pairs, 5 cycles (small shapes, 5 rounds; large shapes, 3 rounds);
shared host, ratios are the signal and absolutes drift with load.

| shape | tool | base med / min | phase-12 med / min | change |
|---|---|---|---|---|
| tiger_69kb.svg | `leptris_index` | 0.0198 / 0.0190 | **0.0179 / 0.0176** | **−9.5 %** |
| tiger_69kb.svg | `leptris_index_borrow` | 0.0184 / 0.0179 | **0.0166 / 0.0163** | **−9.7 %** |
| patent_1mb.xml | `leptris_index` | 0.1259 / 0.1249 | **0.1253 / 0.1241** | −0.5 % |
| patent_1mb.xml | `leptris_index_borrow` | 0.1130 / 0.1114 | **0.1126 / 0.1114** | −0.3 % |
| attrheavy_1mb.xml | `leptris_index` | 0.3149 / 0.3126 | **0.1490 / 0.1407** | **−52.7 %** |
| attrheavy_1mb.xml | `leptris_index_borrow` | 0.3008 / 0.2998 | **0.1328 / 0.1278** | **−55.9 %** |
| attrheavy_10mb.xml | `leptris_index` | 3.1566 / 3.1290 | **1.5160 / 1.4331** | **−52.0 %** |
| attrheavy_10mb.xml | `leptris_index_borrow` | 3.0183 / 2.9959 | **1.3863 / 1.2938** | **−54.1 %** |
| textheavy_1mb.xml | `leptris_index` | 0.0370 / 0.0363 | 0.0371 / 0.0359 | +0.4 % |
| textheavy_1mb.xml | `leptris_index_borrow` | 0.0241 / 0.0238 | **0.0239 / 0.0234** | −0.9 % |
| pubmed_like_195mb.xml | `leptris_index` | 60.041 / 59.295 | 60.759 / 60.026 | +1.2 % |
| pubmed_like_195mb.xml | `leptris_index_borrow` | 57.619 / 56.063 | 58.530 / 57.022 | +1.6 % |
| pubmed_like_195mb.xml | `leptris_index_par_borrow` | 66.071 / 65.224 (wall 16.864) | 66.151 / 65.039 (wall 16.797) | +0.1 % CPU / −0.4 % wall |
| dblp_like_256mb.xml | `leptris_index` | 108.738 / 107.328 | **106.842 / 105.740** | −1.7 % |
| dblp_like_256mb.xml | `leptris_index_borrow` | 103.770 / 102.648 | **101.810 / 101.328** | −1.9 % |
| dblp_like_256mb.xml | `leptris_index_par_borrow` | 128.204 / 125.645 (wall 34.023) | 126.796 / 125.605 (wall 33.661) | −1.1 % CPU / −1.1 % wall |

- **attrheavy_1mb** now **0.133 ms borrow (7.5 GB/s)** / **0.149 ms
  copy (6.7 GB/s)** — well under the ≤ 0.210 ms (≥ 4.7 GB/s) target;
  `attrheavy_10mb` 1.39 ms borrow (7.2 GB/s).
- **tiger_69kb** 16.6 µs borrow / 17.9 µs copy — under the ≤ 19 µs
  target.
- **patent_1mb** 0.113 ms borrow (unchanged / slight improvement);
  **pubmed / dblp** single-thread and 4-thread rows are within the ±2 %
  shared-host noise band (the earlier phase-12 NEON suspect and
  ungated mmap experiments that regressed these rows were reverted —
  see below).

### Measured — 5.1 GB synthetic DBLP end-to-end and peak RSS

`dblp_like_5gb.xml` = 19 copies of the `dblp_like_256mb` body under one
`<dblp>` root: **5,100,278,905 bytes**, 158,972,868 tags, 15,135,666
`<article>` (same fixture as phase 11, generated under `build/`, not
committed). Release, **LTO off**, M5 Max, mmap'd read-only with
`LEPTRIS_INDEX_BORROW_INPUT`, shared host.

`bench_simdxml bigquery ... '//article' --rounds 1 --threads 4`
(alternating fresh processes, 2 cycles; results identical
`nodeset:15135666`):

| query | variant | parse | eval | e2e (runs) |
|---|---|---|---|---|
| `//article` | single-thread index, new | **2.508–2.526 s** | 0.093–0.100 s | **2.602–2.626 s** |
| `//article` | single-thread index, base | 2.608–2.647 s | 0.094–0.104 s | 2.702–2.752 s |
| `//article` | 4-thread parallel, new | **0.939–1.005 s** | 0.090–0.106 s | **1.029–1.112 s** |
| `//article` | 4-thread parallel, base | 0.918–0.931 s | 0.094–0.111 s | 1.012–1.042 s |

All rows remain under the ≤ 3.1 s target.

Fresh-process mmap-borrow parse-only (probe reports `ru_maxrss` in GiB
and GB):

| variant | new wall / peak RSS | base wall / peak RSS |
|---|---|---|
| single-thread direct append | 2.48–2.65 s / **9.89 GiB (10.62 GB)** | 2.65 s / 9.89 GiB (10.62 GB) |
| 4-thread parts + merge | 0.89–1.00 s / **10.48 GiB (11.25 GB)** | 1.07–1.14 s / **15.87 GiB (17.04 GB)** |

The 4-thread peak drops **−34 %** (17.04 → 11.25 GB decimal = the 5.10
GB input + one 6.13 GB table set + small slack); single-thread is
unchanged (parts do not exist on the direct append path). The big
allocator is gated to inputs ≥ 1 GiB; medium shapes (pubmed 195 MB /
dblp 256 MB) keep malloc and their previous peak (0.49 / 0.85 GiB) and
timing (probe measurements with the allocator temporarily ungated
showed 0.36 / 0.56 GiB, but repeated in-process parses paid fresh
zero-page faults and the parallel benchmark rows regressed +7–10 % CPU,
so the gate was kept).

### Correctness verification

- Byte-identical tables (tags, attrs, texts, miscs, names, string
  values, all 64-bit offset accessors; single and parallel 2/4/8;
  copy and borrow) verified with a standalone differential probe
  against `origin/main`'s `index.c` on all generated shapes (tiger,
  patent, attrheavy 1/10 MB, textheavy, pubmed 195 MB, dblp 256 MB),
  a 1,200-element mixed-attribute fuzz document (1..14-char names,
  0..30-char values with `&`, quotes, tabs, control bytes, UTF-8) and
  the exact-row edge cases.
- Release (LTO off): `test_index` **40/40**, `test_parser` 128/128,
  `test_abi` 18/18, `test_xpath` 121/121, `test_cli` `CliXpath.*`
  12/12 (from the build dir). Build `grep -c "error:"` = 0, no
  warnings in the changed code.
- Cross-compile warning-clean for `index.c` on arm64, x86_64 (SSE2)
  and x86_64 `-mavx2`; ASAN fallback branch compiles warning-clean
  (mmap backend stands down under ASAN; no hardware x86 execution —
  no Rosetta on this host).

### Measured and rejected (phase 12)

- **32-byte NEON long-value loop** (two 16-byte blocks per iteration
  sharing one quote-presence and one suspect reduction): tiger
  regressed **~3 %** (0.0184 → 0.0190 ms borrow, interleaved 10
  cycles) — the per-block `vminvq`/`vmaxvq` reductions and extra
  vector state cost more than the saved reductions. Reverted to the
  16-byte loop.
- **NEON suspect check in the short step** (replace the GPR SWAR
  `'&'`/`<0x20` mask with `vld1 + vceq + vclt + vmaxvq + fmov`):
  regressed pubmed/dblp (vector→GPR reduction latency on every
  attribute) and even attrheavy's exact path via register pressure
  (0.152 → 0.141 ms when reverted to SWAR). Kept GPR SWAR.
- **Branchless closing quote** (compute both word masks + both ctz +
  `csel`; avoid the `dm0 == 0` branch): attrheavy 0.281 → 0.305 ms
  (**+8.5 %**) — the branches were well predicted; the extra ctz
  chain and instruction count dominated. Reverted to the branchy
  confirm.
- **`NOINLINE` short-attribute run**: hoisted constants (57 vs 67
  instructions/attribute in the isolated function) but per-tag
  call + 14-register prologue/epilogue cost ~40 µs on 6,999 tags;
  attrheavy 0.281 → 0.286 ms. Kept inline.
- **Global big allocator for all parallel inputs**: medium shapes
  lost malloc's page reuse across repeated in-process parses
  (pubmed 4T CPU 66.8 → 73.3 ms, dblp 128.9 → 137.9 ms, +7–10 %).
  Gated to inputs ≥ 1 GiB (the 5.1 GB peak fix); medium rows returned
  to parity.
- **`madvise` instead of `munmap` for source release**: MADV_DONTNEED,
  MADV_FREE and MADV_FREE_REUSABLE all left `ps` RSS unchanged on
  macOS (probe: 1 GiB mapping, half advised, RSS stayed 1,050 MB;
  `munmap` of the same half dropped it to 526 MB). Chunked prefix
  `munmap` adopted.
- **Always-on 4 MiB prefix `munmap` check per record**: the
  `idx_release_prefix` call per element added ~6–7 ms CPU to pubmed
  4T; copy loops now release once per 4096-record batch.

### Remaining toward #2611

- **Real 5.1 GB DBLP dump** still not downloaded; the 5.1 GB synthetic
  DBLP is measured end-to-end (single 2.60–2.63 s, 4T 1.03–1.11 s,
  under ≤ 3.1 s). **M4-class hardware and x86_64 AVX2 execution/timing
  remain unmeasured** (cross-compile clean only; no Rosetta here).
- **Medium-input parallel transient memory** (`< 1 GiB`): still
  parts + destination malloc (e.g., 0.85 GiB peak on dblp 256 MB),
  intentionally kept for malloc page reuse; a direct-write parallel
  merge would remove the 2× without page-fault cost for every size.
- **AVX2-only attribute/long-value fast paths**: the NEON exact-row
  path is gated `#if defined(IDX_SIMD_NEON)`; x86 keeps the SWAR
  short/long steps (correct, warning-clean, hardware timing untested).
- **Segmented ceiling:** 255 segments × 4 GiB − 256 (~1 TiB) and
  per-token length limits; larger inputs return `NOT_SUPPORTED`.
- **CLI 5.1 GB timing row:** CLI still reads the file into a buffer
  rather than mmap'ing it; the `bigquery` mmap rows are the 5.1 GB
  performance numbers. The CLI over the 5.1 GB sparse file remains
  functionally verified.

---

## Phase 13 — x86_64 AVX2 attribute/long-value fast paths

### Diagnosis

Phase 12's exact 16-byte row path is gated `#if defined(IDX_SIMD_NEON)`
and the existing AVX2 blocks in `idx_find_lt` / `idx_scan_quoted` need
`__AVX2__` on the whole translation unit, so a default x86_64 build ran
the SWAR short/long attribute steps only. The x86_64 lane therefore had
no SIMD analogue of the NEON exact-row path for rows, short attributes
or long values.

### Levers shipped

All in `src/leptris/index/index.c`; no CMake or public-API changes.

- **AVX2 target kernels in the baseline TU** (`IDX_HAS_AVX2_ATTR`,
  x86_64 GCC/Clang): `__attribute__((target("avx2")))` functions compile
  the AVX2 code into `index.c`, so a plain x86_64 build gets it. Dispatch
  is the load-time cached `leptris_cpu_detect() >= LEPTRIS_CPU_AVX2`
  verdict; `common/cpu.c`'s SIGILL execute-canary still guards Rosetta 2
  / QEMU CPUID masks. Non-x86_64 targets, MSVC proper (non-clang), and
  builds defining `LEPTRIS_INDEX_DISABLE_AVX2` compile the kernels out and
  keep the SWAR/SSE2/NEON paths.
- **`idx_fast_attr_run_avx2`** (per starting tag, mirroring
  `idx_fast_attr_run`): runs consecutive ` name="value"` attributes with
  - `idx_fast_attr_short_avx2` — 16-byte window (guarded by
    `len - p >= 17`). The exact row `aN="<10 bytes>"` is recognised by an
    exact quote mask (`qm == 0x4008`, quotes only at bytes 3 and 14) and
    fills the record with constant `value_len = 10`; other short
    attributes derive `=` / opening quote / closing quote from exact
    `vpcmpeqb` masks (no SWAR borrow artifacts, so the phase-9
    `'#'`-after-quote case disappears by construction). Names validate
    against `idx_name_class256`; suspect lanes are `'&' | (byte < 0x20)`
    via unsigned `vpminub` (bytes >= 0x80 never suspect); only flagged
    value spans run `idx_attr_flags_span`, so `HAS_ENTITY`/`HAS_WS` stay
    exact.
  - `idx_fast_attr_long_avx2` — 32-byte window (guarded by
    `len - p >= 33`) for names 7..14 or 1..6-char names whose value closes
    past the 16-byte window. A closing quote in the window fills the
    record directly; when none is present, the value prefix bytes
    `vs..31` are flag-classified and `idx_scan_quoted_avx2` continues
    from `as + 32` instead of re-parsing the name in the generic loop.
- **`idx_scan_quoted_avx2`** — 32-byte quoted-value loop (flag mask
  `'&' | (byte < 0x20)`, scalar tail, never reads past `buf + len`),
  called from `idx_fast_attr_long_avx2`'s beyond-window continuation and
  from `idx_scan_quoted` after the SWAR 16-byte prefix when 32+ bytes
  remain (so generic-loop long values — single-quoted, whitespace around
  `=` — also use AVX2).
- **Differential test hooks**: `LEPTRIS_INDEX_NO_AVX2` (read at load) and
  internal `leptris_index_avx2_for_tests(mode)` (`0` forces generic, `1`
  restores the runtime verdict) let `test_index` compare AVX2 and generic
  tables in the same binary/host.

### Correctness verification

- **arm64 (macOS, NEON/SWAR untouched)**: `test_index` **43/43**.
  The arm64 object contains no AVX2 symbols; the NEON exact-row branch
  and SWAR steps are unchanged (the only preprocessor edit wraps the
  existing `idx_scan_quoted` SIMD branches in `#else`).
- **x86_64 emulated (Docker `--platform linux/amd64`, Ubuntu 24.04,
  GCC, VirtualApple)**: `leptris_cpu_detect()` reports `avx2` and the
  hook reports active (`1`); `test_index` **43/43** (Release LTO-off,
  Release+thin-LTO and `LEPTRIS_AMALGAMATED=ON` builds; the LTO probe
  also reports active `1`). The same binary with
  `LEPTRIS_INDEX_NO_AVX2=1` (generic SWAR/SSE2) is **43/43**, and a
  `-DLEPTRIS_INDEX_DISABLE_AVX2` build (kernels compiled out) is
  **43/43**.
- **ASAN / UBSan x86_64** (AVX2 active): all 39 non-sparse specs
  (including the 13 attribute/fast-path/parallel specs) pass under both
  sanitizers with no out-of-bounds, UB, or leak reports.
- **Differential**: `Avx2AttributePathMatchesGeneric` parses a >64 KiB
  mixed corpus with AVX2 and generic and asserts every table
  byte-identical (`expect_same_index`), plus single vs parallel 2/4.
  A standalone probe hashed all tables on tiger_69kb, patent 1 MB/10 MB,
  attrheavy 1/10 MB and textheavy 1 MB: hashes are identical for x86
  AVX2, x86 generic, and arm64 NEON, and on 120 generated random
  attribute-heavy documents (quotes, `#`, `=`, controls, UTF-8, names
  1..20, values 0..100, whitespace around `=`) plus 200 byte-mutated
  documents (51 still valid with matching hashes, 149 rejected by both
  paths).
- **Red check**: weakening the exact-row quote condition to require only
  bits 3 and 14 (`qm & 0x4008 == 0x4008`, accepting embedded quotes and
  misreading later attributes' quotes inside the 16-byte window) made
  `Avx2ShortAttrAndExactRowBoundaries` fail on the x86 AVX2 build; the
  exact `qm == 0x4008` condition restores green.
- **Warnings**: `index.c` added lines warning-clean under GCC x86_64
  (default, `-mavx2`, `-DLEPTRIS_INDEX_DISABLE_AVX2`) and Apple clang
  arm64 / x86_64 / x86_64 `-mavx2`. (GCC 13 still emits its pre-existing
  `-Wmaybe-uninitialized` on `idx_merge_worker_run`'s `ws[]`, unrelated
  to this change.)
- **Tests added** (`test/index/test_index.cpp`, 40 → 43):
  `Avx2ShortAttrAndExactRowBoundaries`,
  `Avx2LongValueBoundaries`, `Avx2AttributePathMatchesGeneric`.

### Timings — none claimed

The x86_64 executor on this arm64 host is emulated (VirtualApple /
Rosetta-class); its absolute and relative timings are not meaningful.
The implementation is correctness-verified only; native AVX2 hardware
timing remains open. The public API, 16-byte tag record and table
footprint are unchanged (`LeptrisIndexTag` 16 bytes).

### Remaining toward #2611

- **Native x86_64 AVX2 hardware timing** for the attribute rows/short
  and long-value rows (this slice closes the functional AVX2 gap only).
- **MSVC x86_64** keeps the SWAR paths (no `target` attribute in this
  TU; `cpu.c` reports SSE4.2 for MSVC).
- Unchanged from phase 12: real 5.1 GB DBLP dump, medium-input parallel
  transient memory, CLI mmap timing row, native idle-host parallel
  wall-clock verification.

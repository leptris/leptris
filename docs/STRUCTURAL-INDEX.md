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
Inputs of 2 GiB or more return `LEPTRIS_ERROR_NOT_SUPPORTED` (offsets are
`uint32_t`).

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



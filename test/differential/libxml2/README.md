# libxml2-oracle differential harness (#2537)

`leptris_diff_libxml2` links **libxml2** alongside **libleptris** and
runs both engines over the same inputs, comparing four faces:

| Stage | Compare | Normalization |
| --- | --- | --- |
| `strict` | parse verdict (doc vs NULL) | libxml2 `xmlReadMemory` with `XML_PARSE_NONET \| XML_PARSE_NOENT`, external entity loader denied; leptris `leptris_parse_string` (canonical entry, encoding conversion included) |
| `recover` | serialized tree shape | libxml2 `xmlReadMemory(..., XML_PARSE_RECOVER)`; leptris strict tree when the input is well-formed, otherwise `leptris_parse_string_ex` with `options.recover = 1` (the #547 contract). Dumps include element qnames/URIs, sorted namespace declarations, sorted attributes, merged adjacent text, CDATA, comments, PIs, entity refs, document-level children; DOCTYPE and the XML declaration are not tree shape. A NULL libxml2 recover doc and a rootless leptris recover doc both dump as empty |
| `xpath` | ~100 static XPath 1.0 expressions plus prefixed wildcard/name queries derived from the document's namespace bindings | Runs only when both engines accept strictly. Node-set results are compared by document-order identity path and string value; number/boolean/string results by value |
| `c14n` | `xmlC14NDocDumpMemory(..., XML_C14N_1_0)` vs `leptris_c14n_canonicalize_ex(..., LEPTRIS_C14N_1_0, ...)` | Exact bytes; runs only when both engines accept strictly |

Every mismatch is triaged against `dispositions.tsv`: either it is a
real divergence that gets fixed (with a regression spec), or it is
pinned as a class/sha with a recorded disposition and reason. Any
**unexplained** mismatch fails the run (exit 1).

## Building and running

```bash
cmake -B build -S . \
  -DBUILD_TESTING=ON \
  -DLEPTRIS_BUILD_LIBXML2_DIFF=ON
cmake --build build --target leptris_diff_libxml2

# Deterministic PR gate (bundled corpus, fixed seed)
./build/test/differential/libxml2/leptris_diff_libxml2 --seed 1 --mutants 4

# Mutation soak
./build/test/differential/libxml2/leptris_diff_libxml2 \
  --seed 42 --mutants 16 --report-dir /tmp/diff-report

# Nightly lane with freshly generated grammar seeds
python3 test/fuzz/generators/gen_xml_seeds.py /tmp/gen --seed 7 --count 200
./build/test/differential/libxml2/leptris_diff_libxml2 \
  --corpus test/differential/libxml2/corpus --corpus /tmp/gen \
  --seed 7 --mutants 16 --report-dir /tmp/diff-report
```

Options: `--corpus DIR` (repeatable), `--file FILE`, `--seed N`,
`--mutants N` (mutants per seed), `--time SECONDS`, `--max-input BYTES`,
`--dispositions FILE`, `--report-dir DIR` (repro inputs +
`mismatches.txt`), `--max-failures N`, `--verbose`, `--full-dumps`,
`--help`.

The harness also registers the ctest `diff_libxml2_seed` (bundled
corpus, `--seed 1 --mutants 4`). CI runs it as the PR lane and runs a
fresh-seed mutation lane nightly in `.github/workflows/diff-libxml2.yml`.

## Corpus

`corpus/` holds 96 seeds: 80 hand-written cases (01–80) covering
well-formed XML, namespaces, CDATA, PIs/comments, DTD/internal
subsets, XPath-heavy shapes, C14N cases and malformed inputs, plus 16
grammar-generated documents under `corpus/gen/` produced with:

```bash
python3 test/fuzz/generators/gen_xml_seeds.py \
  test/differential/libxml2/corpus/gen --seed 2537 --count 16
```

Mutations are deterministic (SplitMix64 seeded by `--seed` and the
input index): eight mutation operators (byte flips/inserts/deletes,
token mutations, duplication, truncation), 1–4 operations per mutant.

## Dispositions (`dispositions.tsv`)

Tab-separated, 5 columns:

```
stage    strict | recover | xpath | c14n
key      sha256:<hex> | any | class key
detail   "*" or the stage detail
disposition  accepted | libxml2-limitation | leptris-spec | followup-#NNNN
reason   one line with the test/issue reference
```

Rules are first-match-wins; a rule matches when its `key` equals any of
the mismatch's class keys. Class keys come from:

- `libxml2-fatal:<domain>:<code>` / `libxml2-error:<domain>:<code>` —
  libxml2 structured error codes;
- `libxml2-c14n-error` — libxml2 C14N refused output;
- `libxml2-quirk:<name>` — libxml2 result quirk vs the spec;
- `feature:<name>` — input feature (DTD syntax, entity replacement
  markup, document-level text node, `<!DOCTYPEcr>` missing S, ...);
- `recover:<class>` — recover-tree divergence class
  (`leptris-empty`, `libxml2-empty`, `libxml2-keeps-text`,
  `leptris-keeps-text`, `text-content-diff`, `element-line-diff`,
  `pi-content-diff`, `nesting-diff`, `document-structure-diff`,
  `structure-diff`);
- `leptris-reject` / `libxml2-any` / `libxml2-c14n-error`.

Current follow-up issues referenced by dispositions:

- **#2548** — recover-mode partial-tree / heuristic recovery parity
  (`recover:*` classes).

Strict-lane fixes from this campaign landed on main: **#2544** (DTD
entity replacement-text markup expansion, #2554), **#2545** (`]]>` in
content and duplicate attributes, #2557), and **#2547** (DOCTYPE /
internal-subset syntax validation, #2556). The recover, XPath and C14N
stages now compare those shapes directly; the only remaining
entity-markup divergence is libxml2's `XML_PARSE_NOENT` DTD mirror
subtree leaking into its `preceding` axis, pinned as
`libxml2-quirk:noent-entity-preceding`.

Fixed in the #2537 wave with regression specs (examples): `//*[1]` /
`//a[1]` per-context positional semantics and document order, bare `/`
selecting the document node, `sum()` NaN propagation, prefixed
attribute wildcard `//@p:*`, `LEPTRIS_XPATH_10` accepting `!=`, comment
`--`, XML declaration placement/grammar and version `1.x`, unescaped
`<` in attribute values (including entity replacement text), unknown
`<!...>` markup, missing whitespace between attributes, invalid
attribute-name starts, PI target/space rules and PI data `?`/leading S,
malformed/non-Name character and entity references, invalid XML Char
values, unsupported declared encodings, exact `xmlns` lookalike
handling (`xmlns9`), and DOCTYPE external-id literals containing
`<`/`>`/`[`.

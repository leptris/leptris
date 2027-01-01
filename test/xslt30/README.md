# XSLT 3.0 conformance suite (self-hosted, spec-derived)

Runner and corpus for the streaming XSLT 3.0 work (issue **#2684**,
`docs/XSLT30-STREAMING-DESIGN.md` S6) and the schema-aware XSLT 3.0
work (issue **#2685**, `docs/XSLT30-SCHEMA-AWARE-DESIGN.md` S4).

## Provenance

The upstream `saxon-xslt30tests` corpus is **not public on GitHub**
(`saxon-xslt30tests` repository not found) and is not available on the
build machines, so it cannot be vendored or pinned. The cases under
`sets/` are therefore **self-hosted and authored from the XSLT 3.0
Recommendation semantics** and the engine's already-verified test
expectations (see `test/xslt/test_xslt_streaming*.cpp` and
`test/xslt/test_xslt_schema_aware.cpp`); `PIN` records that provenance.
Expected results were cross-checked against `xsltproc` (libxslt) for
the XSLT 1.0-compatible subset and against the tree path for
tree-vs-stream parity.

## Sets and adoption

`test_xslt30` parses each `<test-set>` with libleptris itself, runs each
`<test-case>`, and gates **exact**: `red == 0`, every case is either
adopted or named-excluded, and `adopted == expected_adopted` (the pin in
`test/xslt30/test_xslt30.cpp`).

| set | cases | adopted (run = agree) | named-excluded | red |
|---|---|---|---|---|
| `sets/stream-modes.xml` | 31 | 31 | 0 | 0 |
| `sets/stream-walker.xml` | 29 | 29 | 0 | 0 |
| `sets/stream-accumulators.xml` | 19 | 19 | 0 | 0 |
| `sets/serializer.xml` | 19 | 19 | 0 | 0 |
| `sets/schema-aware.xml` | 40 | 40 | 0 | 0 |
| `sets/tree-stream-parity.xml` | 12 | 12 | 0 | 0 |
| **total** | **150** | **150** | **0** | **0** |

Feature coverage:

- **stream-modes** — `xsl:mode` declarations (named + unnamed,
  `streamable`, `on-no-match`, `typed`), duplicate merge/conflict and
  invalid-value static errors, the grounded-expression checker
  (`XTSE3430` accepts and rejects: axes, `//`, absolute paths,
  `position()`/`last()`, `key()`/`doc()`, unknown functions, literal
  result AVTs, non-streamable instructions, global/local grounded
  variables), `leptris_xslt_check_streamable`, and `require_streamable`.
- **stream-walker** — template dispatch, default `node()` selects,
  multi-step select/path pattern matching, for-each, named modes and
  `#current`/`#default`, every `on-no-match` value (including the
  XSLT 3.0 default `text-only-copy`), `xsl:if`/`xsl:choose`,
  literal result elements + AVTs, `value-of` (select and content
  body), `xsl:sequence`, `xsl:text`/disable-output-escaping,
  `xsl:copy`/`xsl:copy-of`, comments/PIs, nested named templates,
  attribute templates/for-each, text-node template dispatch,
  `xsl:message terminate`, chunked output and capture limits.
- **stream-accumulators** — before/after snapshots over start/end
  events, text and comment rules, document-node start/end events and
  phase=`end`, rule content bodies, initial-value constructors, rule
  precedence (last matching rule wins), per-mode `use-accumulators`,
  `XTDE3340`/`XTDE3362`/`XTDE3400`/`XTSE3430` errors.
- **serializer** — XML prologue (declaration, omit, standalone,
  encoding, doctype), adaptive indent (including chunked), HTML method
  (void elements, rawtext, attribute escaping/URI encoding, meta
  charset, HTML5 doctype, root sniffing), text method, chunked
  encoding transcoding (ISO-8859-1, us-ascii numeric references),
  `cdata-section-elements` (including `]]>` splitting) and
  `use-character-maps` (skipping CDATA).
- **schema-aware** — `xsl:import-schema` inline, filesystem location
  and resolver (+ `base-uri` propagation and static errors), typed
  atomization for elements and attributes, `schema-element()` /
  `schema-attribute()` node tests and patterns, substitution groups,
  namespaced QNames, `instance of` and `typeswitch` schema kind tests,
  source validation modes (`typed=no/yes/strict`, `XTTE0590`), result
  validation (`validation=strict|lax|preserve|strip`, `type=`,
  `xsl:element`/`xsl:attribute`/literal results, annotations on result
  trees), copy/copy-of preserve/strip, and `leptris_xslt_validate_source`
  strict/lax verdicts.
- **tree-stream-parity** — the tree engine and streamed walker produce
  byte-identical output on the streamable subset (walker, modes,
  deep-copy built-in, escaping, copy-of, accumulators, XML indent,
  HTML `indent="no"`, text method, value-of content bodies, text-node
  templates, attribute templates).

## Runner

`test/xslt30/test_xslt30.cpp` (`test_xslt30` target, Google Test)
reads the catalog sets from `LEPTRIS_XSLT30_DIR` (compile definition
pointing at this directory).

Catalog shape:

```xml
<test-set name="...">
  <test-case name="..." feature="..." apply="MODE"
             chunk="N" capture-limit="N" validation-mode="strict|lax">
    <description>...</description>
    <stylesheet file="..."/>  or  <stylesheet><![CDATA[...]]></stylesheet>
    <source file="..."/>      or  <source><![CDATA[...]]></source>
    <compile-option name="base-uri" value="..."/>   <!-- {dir} expands -->
    <schema-resource location="..." file="..." expect-base-uri="..."/>
    <result compare="exact|normalized|substring" file="...">...</result>
    <error code="XTSE3430" status="xpath"/>
  </test-case>
</test-set>
```

`apply` modes:

| mode | behavior |
|---|---|
| `tree` | compile + `leptris_xslt_apply_string` |
| `stream` | `leptris_xslt_apply_stream` (default options) |
| `stream-strict` | stream with `require_streamable` (flag bit 0) |
| `parity` | tree and stream must agree byte-for-byte and match `<result>` |
| `schema` | compile (`parse_ex` when options/resources present), assert `leptris_xslt_is_schema_aware`, then tree apply |
| `check-streamable` | compile + `leptris_xslt_check_streamable` (expected error accepts a compile rejection with the code) |
| `validate-source` | compile + `leptris_xslt_validate_source` (strict/lax) |
| `compile-error` | compile must fail with the expected code |

`<error>`: `code` is matched as a substring of the diagnostic (`*` =
any diagnostic); `status` (optional) names the expected `LeptrisStatus`
(`ok`, `memory`, `parse`, `xpath`, `null-arg`, `invalid-arg`,
`not-found`, `io`, `not-implemented`, `not-supported`). Without
`status`, either a compile failure or an apply failure carrying the
code satisfies the case.

`<result compare=...>`: `exact` (default, byte equality), `normalized`
(whitespace runs collapsed to one space and trimmed), `substring`
(expected appears in actual). `<result file="...">` supports binary
fixtures (e.g. ISO-8859-1 output).

`LEPTRIS_XSLT30_REPORT=1` prints one `LEPT30PIN` line per excluded or
red case; the per-set `LEPT30SETSUM` line (`cases`, `adopted`,
`excluded`, `red`) is printed always.

## Related memory-bounds spec

`test/xslt/test_xslt_streaming_memory.cpp` (`test_xslt_streaming_memory`)
streams a generated **32 MiB** source file (136,261 records) through
`leptris_xslt_apply_stream_file` with a counting accumulator and a
small output, measuring the peak-RSS delta via
`getrusage(RUSAGE_SELF).ru_maxrss` (bytes on macOS, KiB on Linux). In
Release on the reference machine:

| path | input | records | peak-RSS delta | runtime |
|---|---|---|---|---|
| streaming walker | 33,554,669 bytes | 136,261 | ~4.7 MB (bound: < 16 MB, < input/2) | ~0.5 s |
| one-shot DOM (`leptris_parse_file` + `apply_string`) | same file | 136,261 | ~153 MB (> input size) | ~0.05 s |

The measurement skips under Debug (`!NDEBUG`), ASAN/TSAN, and Windows.

# QT4CG XPath 4.0 test suite subset (QT4 lane, Phase 0)

Vendored verbatim from [qt4cg/qt4tests](https://github.com/qt4cg/qt4tests)
at commit `1b35b8364e8d2ccf4c9a7aa3522b3efb725120a1` (2026-12-29; pinned
in `PIN`). qt4tests is the QT4CG continuation of the W3C qt3tests suite
(W3C Software and Document Notice, same provenance as
`test/xquery/qt3/`).

Vendored sets (each a `<test-set>` of `<test-case>` elements with
`<dependency>`, `<environment ref>`, `<test>`, and `<result>` assertions):

| file | cases | feature |
|---|---|---|
| `prod/OtherwiseExpr.xml` | 28 | `A otherwise B` (OtherwiseExpr, XPath 4.0) |
| `prod/StringTemplate.xml` | 53 | back-tick string templates `` `lit {expr}` `` |
| `op/is-not-same-node.xml` | 38 | `is-not` GNode comparison |
| `op/node-before.xml` | 46 | `<<` / `precedes` |
| `op/node-after.xml` | 43 | `>>` / `follows` |
| `prod/PipelineExpr.xml` | 17 | pipeline operator `->` (4.20) |
| `prod/MappingArrow.xml` | 71 | mapping arrow `=!>` (4.15) |
| `prod/InlineFunctionExpr.focus.xml` | 41 | focus functions `fn { … }` (4.6.6.1) |
| `prod/BracedActions.xml` | 34 | braced `if (C) { T }` (4.11) |
| `docs/staff.xml`, `docs/works.xml` | — | the catalog `staff` / `works` environments |
| `docs/fsx.xml`, `docs/nw_Customers.xml`, `docs/acme_corp.xml`, `docs/xq311A.xml` | — | `BracedActions.xml` environments (`fsx`, `nw_Customers`, `acme_corp`, `xq311A`) |

The 78 MB upstream suite (~40,000 cases, ~1,100 files) is NOT vendored:
it is cloned on demand when widening the adoption set (the runner only
reads `LEPTRIS_QT4_DIR`).

## Runner

`test/qt4/test_qt4.cpp` (`test_qt4` CMake target, gtest) parses each
test-set with libleptris itself, adopts the cases whose assertions and
environment are inside the supported surface, evaluates each expression
through the public XQuery API (the parser is the shared XPath parser),
and gates **exact**: `agree == run == expected_adopted` per set.

Supported assertions: `assert-string-value`, `assert-eq`,
`assert-true`, `assert-false`, `assert-empty`, `assert-count`,
`assert-xml`, `assert-deep-eq` (items must be quoted strings, numbers,
or `true()`/`false()`), `assert-type` (`xs:string`), `all-of`
(flattened), `any-of`, and `<error>` (a failed evaluation satisfies an
error alternative — code-exact matching is the later channel, as in
`test_qt3.cpp`).

Environments: `staff` / `works` ride their source document as context;
`works-and-staff` binds `$works` / `$staff` as `parse-xml(...)` external
params; `fsx`, `nw_Customers`, `acme_corp`, `xq311A` ride their vendored
source documents (`docs/`); no environment = the scratch `<e/>`
document.

`QT4_REPORT=1` prints one `QT4PIN` line per skipped or red case and a
`QT4SETSUM` line per set — the re-pin inventory channel used when
widening the adopted set.

## Current adoption

| set | cases | adopted (run = agree) | named-excluded | other skipped |
|---|---|---|---|---|
| `OtherwiseExpr` | 28 | 24 | 3 | 1 (`assert-deep-eq` non-literal item) |
| `is-not-same-node` | 38 | 37 | 1 | — |
| `StringTemplate` | 53 | 48 | 3 | 2 (`assert-type xs:integer`, `assert`) |
| `node-before` | 46 | 39 | 3 | 4 (dep-spec `XP30 XP31 XQ30 XQ31` + 3 cases without `<test>`/`<result>`) |
| `node-after` | 43 | 38 | 1 | 4 (same) |
| `PipelineExpr` | 17 | 17 | 0 | — |
| `MappingArrow` | 71 | 47 | 19 | 5 (1 `assert-deep-eq` array literal + 4 dep/missing) |
| `InlineFunctionExpr.focus` | 41 | 24 | 16 | 1 (`assert-type function(*)`) |
| `BracedActions` | 34 | 34 | 0 | — |
| **total** | **371** | **308** | **46** | **17** |

Deferred cases are listed with rationale next to each `TEST(Qt4Subset,
…)` in `test_qt4.cpp`. They are XPath/XQuery 4.0 features not yet
implemented: empty-sequence propagation through arithmetic
(`otherwise-008`, `otherwise-033` — engine keeps the XPath 1.0 NaN
model), `Q{uri}local` EQName literals/function names
(`string-template-023`, `MappingArrow-009/012/013`), `jtree()`/map-literal
syntax (`precedes-416`, `precedes-417`), XQuery user-declared functions
(`is-not-303`, `focus-function-035`), XQuery direct-constructor
template validation/tokenization and pathexpr after a direct element
constructor (`string-template-913`, `string-template-919`,
`otherwise-050`), absolute paths rooted at the pipeline context value's
tree (`precedes-414`, `follows-414`), partial application placeholders
(`MappingArrow-010/013`), arrays and maps as function items
(`MappingArrow-032..038/106..108/111/112/117/118`,
`focus-function-023/027`), function-item atomization errors
(`focus-function-028/030/031`), multi-item arithmetic / range integer
type errors (`focus-function-011/036`, `MappingArrow-052`), lexical
closure capture (`focus-function-014`), XQuery 4.0 function annotations
(`focus-function-015/017/018/019a`), higher-order functions calling a
focus function (`focus-function-037`), `fn:head()`/`fn:foot()`
(`focus-function-042`), and unbound external parameters
(`focus-function-034`).

## Widening

1. Clone upstream to a scratch dir and confirm the commit matches `PIN`
   (re-pin `PIN` + this README when advancing).
2. Copy the new test-set XML (and any `docs/` sources it references)
   into `test/qt4/`, add a `TEST(Qt4Subset, …)` call in `test_qt4.cpp`.
3. Run with `QT4_REPORT=1`, add query exclusions / named-case exclusions
   with a rationale comment for the constructs the engine does not yet
   support, then set the exact adopted count the runner prints.
4. Raise the count as engine support lands — the count is the
   conformance scoreboard for the QT4 lane (P1–P5 in the QT4 issue).

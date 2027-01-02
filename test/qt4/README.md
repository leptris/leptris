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
| `fn/foot.xml` | 8 | `fn:foot` (F&O 4.0) |
| `fn/trunk.xml` | 8 | `fn:trunk` (F&O 4.0) |
| `fn/characters.xml` | 12 | `fn:characters` (F&O 4.0) |
| `fn/is-NaN.xml` | 16 | `fn:is-NaN` (F&O 4.0) |
| `fn/decode-from-uri.xml` | 29 | `fn:decode-from-uri` (F&O 4.0) |
| `fn/parse-integer.xml` | 51 | `fn:parse-integer` (F&O 4.0) |
| `fn/insert-separator.xml` | 13 | `fn:insert-separator` (F&O 4.0) |
| `fn/replicate.xml` | 21 | `fn:replicate` (F&O 4.0) |
| `fn/items-at.xml` | 30 | `fn:items-at` (F&O 4.0) |
| `fn/take-while.xml` | 18 | `fn:take-while` (F&O 4.0, HOF) |
| `fn/index-where.xml` | 22 | `fn:index-where` (F&O 4.0, HOF) |
| `fn/all-equal.xml` | 35 | `fn:all-equal` (F&O 4.0) |
| `fn/all-different.xml` | 35 | `fn:all-different` (F&O 4.0) |
| `fn/duplicate-values.xml` | 128 | `fn:duplicate-values` (F&O 4.0) |
| `fn/partition.xml` | 25 | `fn:partition` (F&O 4.0, HOF, arrays) |
| `fn/slice.xml` | 104 | `fn:slice` (F&O 4.0) |
| `fn/trim-space.xml` | 49 | `fn:trim-space` (F&O 4.0, options map) |
| `fn/distinct-ordered-nodes.xml` | 10 | `fn:distinct-ordered-nodes` (F&O 4.0) |
| `fn/contains-subsequence.xml` | 32 | `fn:contains-subsequence` (F&O 4.0) |
| `fn/starts-with-subsequence.xml` | 33 | `fn:starts-with-subsequence` (F&O 4.0) |
| `fn/ends-with-subsequence.xml` | 33 | `fn:ends-with-subsequence` (F&O 4.0) |
| `fn/char.xml` | 48 | `fn:char` (F&O 4.0; WHATWG HTML5 named entities) |
| `fn/highest.xml` | 36 | `fn:highest` (F&O 4.0) |
| `fn/lowest.xml` | 36 | `fn:lowest` (F&O 4.0) |
| `fn/siblings.xml` | 19 | `fn:siblings` (F&O 4.0 §12.2.11) |
| `fn/transitive-closure.xml` | 13 | `fn:transitive-closure` (F&O 4.0 §2.5.23) |
| `fn/scan.xml` | 11 | `fn:scan` (F&O 4.0 partial folds) |
| `fn/pad-string.xml` | 22 | `fn:pad-string` (F&O 4.0) |
| `fn/index-of-substring.xml` | 22 | `fn:index-of-substring` (F&O 4.0) |
| `fn/parse-uri.xml` | 76 | `fn:parse-uri` (F&O 4.0 §7.6.2; uri-structure-record) |
| `fn/build-uri.xml` | 58 | `fn:build-uri` (F&O 4.0 §7.6.3) |
| `fn/partial-apply.xml` | 20 | `fn:partial-apply` (XPath 4.0 function-item partial application) |
| `fn/substring-before-last.xml` | 29 | `fn:substring-before-last` (F&O 4.0, collations) |
| `fn/substring-after-last.xml` | 29 | `fn:substring-after-last` (F&O 4.0, collations) |
| `fn/drop-while.xml` | 18 | `fn:drop-while` (F&O 4.0, HOF) |
| `fn/while-do.xml` | 30 | `fn:while-do` (F&O 4.0, HOF loop) |
| `fn/do-until.xml` | 25 | `fn:do-until` (F&O 4.0, HOF loop) |
| `fn/void.xml` | 5 | `fn:void` (F&O 4.0) |
| `fn/reverse.xml` | 70 | `fn:reverse` (XQuery ordered/unordered, `declare ordering` prolog) |
| `prod/MethodCall.xml` | 29 | method-call arrow `=?>` (method receivers, `×`, function values in maps) |
| `prod/CountClause.xml` | 13 | FLWOR `count $v` clause (XQuery 3.0) |
| `prod/TraceClause.xml` | 6 | FLWOR `trace ExprSingle` clause (XQuery 4.0) |
| `fn/parse-csv.xml` | 124 | `fn:parse-csv` (F&O 4.0 §17.5; result map, `get()` function item) |
| `fn/csv-to-xml.xml` | 70 | `fn:csv-to-xml` (F&O 4.0 §17.5.2; document node) |
| `fn/csv-doc.xml` | 20 | `fn:csv-doc` (F&O 4.0 §17.5.3; BOM/encoding-aware resource load) |
| `prod/TernaryConditionalExpr.xml` | 38 | XPath 4.0 / XQuery 4.0 ternary conditional `A ?? B !! C` |
| `map/build.xml` | 60 | `map:build` (F&O 4.0 §17.4.7; keyword args, duplicates options, callbacks) |
| `map/empty.xml` | 6 | `map:empty` (F&O 4.0 §17.4.8) |
| `map/entries.xml` | 17 | `map:entries` (F&O 4.0 §17.4.9; sequence of singleton maps) |
| `map/filter.xml` | 18 | `map:filter` (F&O 4.0 §17.4.10; predicate(key, value, position)) |
| `map/find.xml` | 12 | `map:find` (F&O 4.0 §17.4.11; recursive key search) |
| `map/items.xml` | 15 | `map:items` (F&O 4.0 §17.4.13; sequence-valued entries expand) |
| `map/keys.xml` | 16 | `map:keys` (F&O 4.0 entry order, duplicate-key error) |
| `map/remove.xml` | 20 | `map:remove` (F&O 4.0 multi-key `$keys as xs:anyAtomicType*`) |
| `map/size.xml` | 18 | `map:size` (duplicate-key error, numeric key precision) |
| `map/contains.xml` | 28 | `map:contains` (F&O 4.0 §17.4.3; typed same-key lookup, argument checks) |
| `map/entry.xml` | 9 | `map:entry` (F&O 4.0 §17.4.4; typed keys, sequence values) |
| `map/for-each.xml` | 27 | `map:for-each` (F&O 4.0 §17.4.5; arity coercion, callbacks) |
| `map/get.xml` | 43 | `map:get` (F&O 4.0 §17.4.6; 3-argument default, typed keys) |
| `map/merge.xml` | 51 | `map:merge` (F&O 4.0 §17.4.12; insertion order, duplicates options) |
| `map/put.xml` | 28 | `map:put` (F&O 4.0 §17.4.14; typed key replacement) |
| `fn/map-to-element.xml` | 233 | `fn:map-to-element` (F&O 4.0 §14.6.15; inverse of element-to-map: layout selection, plan, escaping, nilled markers) |
| `fn/element-to-map-plan.xml` | 23 | `fn:element-to-map-plan` (F&O 4.0 §14.6.13; plan-only map: layout/child/type records per element and `@` attribute type records) |
| `fn/every.xml` | 33 | `fn:every` (F&O 4.0 §2.5.4; #1 EBV over items, #2 predicate callbacks arity 0–2) |
| `fn/some.xml` | 33 | `fn:some` (F&O 4.0 §2.5.17; #1 EBV over items, #2 predicate callbacks arity 0–2) |
| `array/append.xml` | 8 | `array:append` (F&O 3.1/4.0) |
| `array/build.xml` | 11 | `array:build` (F&O 4.0 §15.2.2; callback arity/coercion) |
| `array/empty.xml` | 6 | `array:empty` (F&O 4.0) |
| `array/filter.xml` | 19 | `array:filter` (F&O 4.0; predicate(value[, position])) |
| `array/flatten.xml` | 10 | `array:flatten` (F&O 3.1/4.0; nested arrays, element/map items) |
| `array/fold-left.xml` | 11 | `array:fold-left` (F&O 4.0; callback arity) |
| `array/fold-right.xml` | 12 | `array:fold-right` (F&O 4.0; callback arity) |
| `array/foot.xml` | 9 | `array:foot` (F&O 4.0) |
| `array/for-each.xml` | 14 | `array:for-each` (F&O 4.0; member sequence, position) |
| `array/for-each-pair.xml` | 15 | `array:for-each-pair` (F&O 4.0; arity 0–3 callbacks) |
| `array/get.xml` | 25 | `array:get` (F&O 4.0; out-of-range FOAY0001, 3-argument default) |
| `array/head.xml` | 9 | `array:head` (F&O 4.0) |
| `array/index-of.xml` | 13 | `array:index-of` (F&O 4.0; deep-equal search and collation) |
| `array/index-where.xml` | 26 | `array:index-where` (F&O 4.0; predicate(value, position)) |
| `array/insert-before.xml` | 13 | `array:insert-before` (F&O 3.1/4.0; node identity) |
| `array/items.xml` | 8 | `array:items` (F&O 4.0) |
| `array/join.xml` | 11 | `array:join` (F&O 3.1/4.0; 8 further upstream cases are XML-commented) |
| `array/put.xml` | 15 | `array:put` (F&O 3.1/4.0; node identity) |
| `array/remove.xml` | 17 | `array:remove` (F&O 4.0; multiple positions) |
| `array/reverse.xml` | 19 | `array:reverse` (F&O 4.0; sequence/nested members) |
| `array/size.xml` | 7 | `array:size` (F&O 3.1/4.0) |
| `array/slice.xml` | 91 | `array:slice` (F&O 4.0 §15.2.24; positional member selection with start/end/step, negative offsets, array-coerced integer args) |
| `array/split.xml` | 11 | `array:split` (F&O 4.0; singleton-array sequence) |
| `array/subarray.xml` | 24 | `array:subarray` (F&O 3.1/4.0; bounds checking) |
| `array/tail.xml` | 6 | `array:tail` (F&O 4.0) |
| `array/trunk.xml` | 6 | `array:trunk` (F&O 4.0) |
| `prod/DecimalFormatDecl.xml` | 47 | `declare [default] decimal-format` declarations (XQuery `fn:format-number` decimal formats) |
| `fn/parse-csv/*.csv` | — | `csv-doc()` fixtures (`bom-*.csv`, `csv-doc-*.csv`) |
| `fn/csv-to-xml/schema-for-csv.xsd` | — | specimen-schema environment fixture (schema cases env-skipped) |
| `fn/highest/highest-{001,002,003,005}.xml` | — | `doc('highest/…')` resources for highest/lowest (base URI = `fn/`) |
| `fn/transitive-closure/xpath-grammar.xml` | — | `trans-A` environment document |
| `prod/AxisStep/TreeCompass.xml` | — | `compass` environment document (siblings) |
| `docs/staff.xml`, `docs/works.xml`, `docs/works-mod.xml` | — | catalog `staff` / `works` / `works-mod` environments |
| `docs/fsx.xml`, `docs/nw_Customers.xml`, `docs/acme_corp.xml`, `docs/xq311A.xml` | — | `BracedActions.xml` environments (`fsx`, `nw_Customers`, `acme_corp`, `xq311A`) |
| `docs/auction.xml` | — | catalog `auction` environment (fn/reverse `.` role) |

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
`assert-xml` (canonicalized by re-parsing both sides and comparing
the serialized element children, with the previous whitespace-folded
string compare as fallback), `assert-deep-eq` / `assert-permutation`
(items: quoted strings, numeric literals, `true()`/`false()`, `A to B`
integer ranges, typed `xs:float`/`xs:double`/`xs:decimal`/
`xs:integer`/`xs:boolean`/`xs:string` constructors, `[ … ]` array
literals compared against the engine's dense-array carrier, `{}`/`[]`
empty carriers, and one surrounding `( … )` sequence level),
`assert-type` (`xs:string`, `xs:integer`/`double`/`float`/`decimal`
with optional `*`, the canonical calendar lexicals `xs:date`,
`xs:dateTime`, `xs:dateTimeStamp`, `xs:time`, `xs:gYear`,
`xs:gYearMonth`, `xs:gMonth`, `xs:gMonthDay`, `xs:gDay`,
`fn:dateTime-record` / `record(*)` via an `instance of` probe,
`document-node(element(Q{uri}local))` via an `instance of` probe,
`map(*)` / `map(K, V)` / `array(*)` / `array(…)` via an `instance of` probe,
`xs:string+` / `xs:NCName+`, `item()`, `item()*` / `item()+`, `function(*)` /
`function(…) as …` for the focus-function signature; an `xs:string`
assertion on a sequence-valued result falls back to an `instance of`
probe), `assert` (XPath
expression over `$result`, evaluated by wrapping the test query as
`let $result := (q) return ($result -> (assert))` — the pipeline binds
the query result as the assertion's context value so bare unary
lookups like `empty(?columns)` and `?get(1,1)` read `.`; a leading
`declare …;` prolog is hoisted in front of the `let`), `all-of`
(flattened), `any-of`, `not`, and `<error>` (a failed evaluation
satisfies an error alternative — code-exact matching is the later
channel, as in `test_qt3.cpp`).

Environments: `staff` / `works` / `works-mod` ride their source document
as context; `works-and-staff` binds `$works` / `$staff` as
`parse-xml(...)` external params; `fsx`, `nw_Customers`, `acme_corp`,
`xq311A` ride their vendored source documents (`docs/`); `compass`
(`prod/AxisStep/TreeCompass.xml`, siblings) and `trans-A`
(`fn/transitive-closure/xpath-grammar.xml`, transitive-closure) ride
their vendored sources; the catalog namespace-only environments `array`
/ `map` / `math` / `array-and-map` bind prefixes the engine already
resolves (context: scratch `<e/>`); no environment = the scratch `<e/>`
document. The context item is the **document node**
(`leptris_document_node(doc)`), so `.` is the document node and
`$result/Q{uri}grammar` steps from it reach the root element. Queries
that call `doc(...)` get a `declare base-uri
"<LEPTRIS_QT4_DIR>/fn/"` prolog declaration so the vendored relative
resources (`doc('highest/highest-001.xml')`) resolve.

`QT4_REPORT=1` prints one `QT4PIN` line per skipped or red case and a
`QT4SETSUM` line per set — the re-pin inventory channel used when
widening the adopted set.

## Current adoption

| set | cases | adopted (run = agree) | named-excluded | other skipped |
|---|---|---|---|---|
| `OtherwiseExpr` | 28 | 25 | 3 | — |
| `is-not-same-node` | 38 | 37 | 1 | — |
| `StringTemplate` | 53 | 50 | 2 | 1 (`assert-type element(a)`; on Windows 021 is also excluded: 49 adopted / 3 named) |
| `node-before` | 46 | 39 | 3 | 4 (dep-spec `XP30 XP31 XQ30 XQ31` + 3 cases without `<test>`/`<result>`) |
| `node-after` | 43 | 38 | 1 | 4 (same) |
| `PipelineExpr` | 17 | 17 | 0 | — |
| `MappingArrow` | 71 | 47 | 20 | 4 (dep/missing) |
| `InlineFunctionExpr.focus` | 41 | 26 | 15 | — |
| `BracedActions` | 34 | 34 | 0 | — |
| `foot` | 8 | 8 | 0 | — |
| `trunk` | 8 | 7 | 1 | — |
| `characters` | 12 | 12 | 0 | — |
| `is-NaN` | 16 | 15 | 1 | — |
| `decode-from-uri` | 29 | 29 | 0 | — |
| `parse-integer` | 51 | 50 | 1 | — |
| `insert-separator` | 13 | 13 | 0 | — |
| `replicate` | 21 | 18 | 3 | — |
| `items-at` | 30 | 29 | 1 | — |
| `take-while` | 18 | 16 | 2 | — |
| `index-where` | 22 | 22 | 0 | — |
| `all-equal` | 35 | 35 | 0 | — |
| `all-different` | 35 | 35 | 0 | — |
| `duplicate-values` | 128 | 122 | 6 | — |
| `partition` | 25 | 25 | 0 | — |
| `slice` | 104 | 104 | 0 | — |
| `trim-space` | 49 | 43 | 6 | — |
| `distinct-ordered-nodes` | 10 | 7 | 3 | — |
| `contains-subsequence` | 32 | 31 | 1 | — |
| `starts-with-subsequence` | 33 | 30 | 3 | — |
| `ends-with-subsequence` | 33 | 30 | 3 | — |
| `char` | 48 | 47 | 1 | — |
| `highest` | 36 | 33 | 3 | — |
| `lowest` | 36 | 33 | 3 | — |
| `siblings` | 19 | 12 | 7 | — |
| `transitive-closure` | 13 | 12 | 1 | — |
| `scan` | 11 | 10 | 1 | — |
| `pad-string` | 22 | 22 | 0 | — |
| `index-of-substring` | 22 | 22 | 0 | — |
| `parse-uri` | 76 | 76 | 0 | — |
| `build-uri` | 58 | 57 | 1 | — |
| `partial-apply` | 20 | 19 | 1 | — |
| `EnumerationType` | 35 | 32 | 3 | — |
| `RecordType` | 23 | 19 | 4 | — |
| `ChoiceItemType` | 50 | 25 | 17 | 8 |
| `FnGenerate` (`fn/generate`) | 16 | 14 | 2 | — |
| `ForClause.member` | 48 | 43 | 5 | — |
| `ForClause.map` | 65 | 63 | 0 | 2 |
| `element-to-map` (`fn/element-to-map`) | 233 | 175 | 11 | 47 (37 specimen schema env + 10 assert-wrap) |
| `element-to-map-plan` (`fn/element-to-map-plan`) | 23 | 23 | 0 | — |
| `every` (`fn/every`) | 33 | 33 | 0 | — |
| `some` (`fn/some`) | 33 | 33 | 0 | — |
| `substring-before-last` | 29 | 29 | 0 | — |
| `substring-after-last` | 29 | 29 | 0 | — |
| `drop-while` | 18 | 18 | 0 | — |
| `while-do` | 30 | 25 | 5 | — |
| `do-until` | 25 | 22 | 3 | — |
| `void` | 5 | 5 | 0 | — |
| `reverse` | 70 | 70 | 0 | — |
| `MethodCall` | 29 | 28 | 1 | — |
| `CountClause` | 13 | 13 | 0 | — |
| `TraceClause` | 6 | 6 | 0 | — |
| `parts-of-dateTime` | 20 | 20 | 0 | — |
| `build-dateTime` | 91 | 91 | 0 | — |
| `ButWithExpr` | 28 | 25 | 3 | — |
| `parse-csv` | 124 | 124 | 0 | — |
| `csv-to-xml` | 70 | 68 | 0 | 2 (specimen-schema env `csv-to-xml-schema`) |
| `csv-doc` | 20 | 20 | 0 | — |
| `TernaryConditionalExpr` | 38 | 38 | 0 | — |
| `map/empty` | 6 | 6 | 0 | — |
| `map/size` | 18 | 18 | 0 | — |
| `map/filter` | 18 | 18 | 0 | — |
| `map/build` | 60 | 60 | 0 | — |
| `map/items` | 15 | 14 | 1 | — |
| `map/entries` | 17 | 16 | 1 | — |
| `map/keys` | 16 | 14 | 2 | — |
| `map/remove` | 20 | 18 | 2 | — |
| `map/find` | 12 | 10 | 0 | 2 (env `json-files`) |
| `map/contains` | 28 | 28 | 0 | — |
| `map/entry` | 9 | 9 | 0 | — |
| `map/for-each` | 27 | 26 | 1 | — |
| `map/get` | 43 | 42 | 0 | 1 (spec-gated XP31/XQ31) |
| `map/merge` | 51 | 48 | 0 | 3 (spec-gated XP31/XQ31) |
| `map/put` | 28 | 25 | 0 | 3 (spec-gated XP31/XQ31) |
| `map-to-element` | 233 | 233 | 0 | — |
| `DecimalFormatDecl` | 47 | 45 | 1 | 1 |
| `LetClause` | 189 | 159 | 14 | 16 |
| `array/append` | 8 | 8 | 0 | — |
| `array/build` | 11 | 11 | 0 | — |
| `array/empty` | 6 | 6 | 0 | — |
| `array/filter` | 19 | 18 | 0 | 1 (spec-gated XP30/XP31/XQ30/XQ31: `array-filter-013`) |
| `array/flatten` | 10 | 10 | 0 | — |
| `array/fold-left` | 11 | 11 | 0 | — |
| `array/fold-right` | 12 | 12 | 0 | — |
| `array/foot` | 9 | 9 | 0 | — |
| `array/for-each` | 14 | 13 | 0 | 1 (spec-gated `array-for-each-006`) |
| `array/for-each-pair` | 15 | 13 | 1 | 1 (spec-gated XP31 `array-for-each-pair-308`) |
| `array/get` | 25 | 25 | 0 | — |
| `array/head` | 9 | 9 | 0 | — |
| `array/index-of` | 13 | 13 | 0 | — |
| `array/index-where` | 26 | 26 | 0 | — |
| `array/insert-before` | 13 | 13 | 0 | — |
| `array/items` | 8 | 8 | 0 | — |
| `array/join` | 11 | 11 | 0 | — |
| `array/put` | 15 | 15 | 0 | — |
| `array/remove` | 17 | 17 | 0 | — |
| `array/reverse` | 19 | 19 | 0 | — |
| `array/size` | 7 | 7 | 0 | — |
| `array/slice` | 91 | 91 | 0 | — |
| `array/split` | 11 | 11 | 0 | — |
| `array/subarray` | 24 | 24 | 0 | — |
| `array/tail` | 6 | 6 | 0 | — |
| `array/trunk` | 6 | 6 | 0 | — |
| `collation-available` | 8 | 8 | 0 | — |
| `days-in-month` | 18 | 18 | 0 | — |
| `default-collation` | 7 | 7 | 0 | — |
| `duration-to-seconds` | 18 | 18 | 0 | — |
| `expanded-QName` | 9 | 9 | 0 | — |
| `false` | 25 | 24 | 0 | 1 (`assert-type` in `all-of`) |
| `head` | 8 | 8 | 0 | — |
| `identity` | 5 | 5 | 0 | — |
| `seconds` | 24 | 24 | 0 | — |
| `tail` | 6 | 6 | 0 | — |
| `true` | 25 | 24 | 0 | 1 (`assert-type` in `all-of`) |
| `default-language` | 6 | 4 | 0 | 2 (`assert-type`) |
| `day-from-date` | 27 | 27 | 0 | — |
| `day-from-dateTime` | 34 | 34 | 0 | — |
| `month-from-date` | 27 | 27 | 0 | — |
| `month-from-dateTime` | 34 | 34 | 0 | — |
| `year-from-date` | 29 | 29 | 0 | — |
| `year-from-dateTime` | 35 | 35 | 0 | — |
| `hours-from-time` | 27 | 27 | 0 | — |
| `minutes-from-time` | 27 | 27 | 0 | — |
| `seconds-from-time` | 28 | 28 | 0 | — |
| `timezone-from-time` | 27 | 27 | 0 | — |
| `hours-from-duration` | 33 | 33 | 0 | — |
| `days-from-duration` | 33 | 33 | 0 | — |
| `months-from-duration` | 33 | 33 | 0 | — |
| `years-from-duration` | 33 | 33 | 0 | — |
| `seconds-from-duration` | 33 | 33 | 0 | — |
| `minutes-from-duration` | 33 | 33 | 0 | — |
| `lower-case` | 28 | 28 | 0 | — |
| `encode-for-uri` | 29 | 29 | 0 | — |
| `escape-html-uri` | 34 | 34 | 0 | — |
| `codepoint-equal` | 36 | 36 | 0 | — |
| `current-date` | 26 | 25 | 0 | 1 (`assert-type`) |
| `current-time` | 24 | 23 | 0 | 1 (`assert-type`) |
| `current-dateTime` | 27 | 26 | 0 | 1 (`assert-type`) |
| `contains-token` | 51 | 43 | 1 | 7 (env `dyn`) |
| `ends-with` | 70 | 60 | 0 | 10 (env `dyn`) |
| `string-join` | 48 | 45 | 0 | 3 (spec-gated) |
| `anyURI-equal` | 22 | 22 | 0 | — |
| `anyURI-greater-than` | 10 | 10 | 0 | — |
| `anyURI-less-than` | 8 | 8 | 0 | — |
| `string-equal` | 15 | 15 | 0 | — |
| `string-greater-than` | 9 | 9 | 0 | — |
| `string-less-than` | 10 | 10 | 0 | — |
| `KeywordArguments` | 1 | 1 | 0 | — |
| `LambdaExpr` | 8 | 8 | 0 | — |
| `ParenthesizedExpr` | 20 | 16 | 0 | 4 |
| `type-of` | 40 | 29 | 7 | 4 (env `simple`) |
| `function-arity` | 23 | 23 | 0 | — |
| `parse-QName` | 22 | 20 | 2 | — |
| `static-base-uri` | 18 | 18 | 0 | — |
| `QName` | 34 | 27 | 7 | — |
| `local-name-from-QName` | 28 | 12 | 0 | 16 (assert-type/dependency) |
| `namespace-uri-from-QName` | 30 | 12 | 4 | 14 (assert-type) |
| `prefix-from-QName` | 27 | 25 | 0 | 2 |
| `upper-case` | 29 | 29 | 0 | — |
| `QName-equal` | 42 | 38 | 0 | 4 (spec-gated) |
| `OptionDecl` | 9 | 8 | 0 | 1 (spec-gated) |
| `empty` | 54 | 54 | 0 | — |
| `exists` | 59 | 59 | 0 | — |
| `zero-or-one` | 51 | 51 | 0 | — |
| `one-or-more` | 56 | 56 | 0 | — |
| `exactly-one` | 54 | 54 | 0 | — |
| `insert-before` | 51 | 51 | 0 | — |
| `translate` | 44 | 44 | 0 | — |
| `starts-with` | 71 | 71 | 0 | — |
| `timezone-from-dateTime` | 41 | 41 | 0 | — |
| `timezone-from-date` | 34 | 34 | 0 | — |
| `hours-from-dateTime` | 34 | 34 | 0 | — |
| `minutes-from-dateTime` | 34 | 34 | 0 | — |
| `seconds-from-dateTime` | 35 | 35 | 0 | — |
| `string-to-codepoints` | 44 | 44 | 0 | — |
| `iri-to-uri` | 47 | 46 | 1 | — |
| `sum` | 229 | 228 | 1 | — |
| `round-half-to-even` | 145 | 145 | 0 | — |
| `error` | 104 | 103 | 0 | 1 (spec-gated) |
| `count` | 316 | 316 | 0 | — |
| `boolean` | 147 | 144 | 3 | — |
| `adjust-date-to-timezone` | 41 | 40 | 1 | — |
| `adjust-time-to-timezone` | 42 | 42 | 0 | — |
| `implicit-timezone` | 27 | 25 | 0 | 2 (`assert-type`) |
| `name` | 36 | 36 | 0 | — |
| `resolve-QName` | 32 | 32 | 0 | — |
| `unordered` | 43 | 40 | 0 | 3 (`assert-permutation`) |
| `bang` | 19 | 19 | 0 | — |
| `divide-yearMonthDuration-by-yearMonthDuration` | 25 | 25 | 0 | — |
| `subtract-yearMonthDuration-from-dateTime` | 23 | 22 | 1 | — |
| `subtract-dayTimeDuration-from-date` | 24 | 23 | 1 | — |
| `add-yearMonthDuration-to-date` | 28 | 27 | 1 | — |
| `UnorderedExpr` | 31 | 16 | 1 | 14 (env `partlist`/dependency) |
| `environment-variable` | 12 | 10 | 2 | — |
| `available-environment-variables` | 11 | 11 | 0 | — |
| `math/acos` | 9 | 9 | 0 | — |
| `math/asin` | 9 | 9 | 0 | — |
| `math/atan` | 9 | 9 | 0 | — |
| `math/atan2` | 10 | 10 | 0 | — |
| `math/cos` | 9 | 9 | 0 | — |
| `math/cosh` | 9 | 9 | 0 | — |
| `math/e` | 5 | 5 | 0 | — |
| `math/exp` | 9 | 9 | 0 | — |
| `math/exp10` | 8 | 8 | 0 | — |
| `math/log` | 9 | 9 | 0 | — |
| `math/log10` | 9 | 9 | 0 | — |
| `math/pi` | 5 | 5 | 0 | — |
| `math/pow` | 34 | 34 | 0 | — |
| `math/sin` | 9 | 9 | 0 | — |
| `math/sinh` | 9 | 9 | 0 | — |
| `math/sqrt` | 9 | 9 | 0 | — |
| `math/tan` | 11 | 11 | 0 | — |
| `math/tanh` | 9 | 9 | 0 | — |
| `xs/anyAtomicType` | 2 | 2 | 0 | — |
| `xs/notation` | 2 | 2 | 0 | — |
| `hexBinary-equal` | 37 | 36 | 0 | 1 (dep-spec XP31 XQ31) |
| `hexBinary-less-than` | 32 | 31 | 0 | 1 (dep-spec XQ10 … XP31) |
| `hexBinary-greater-than` | 32 | 31 | 0 | 1 (dep-spec XQ10 … XP31) |
| `base64Binary-equal` | 53 | 39 | 0 | 14 (dep-spec XP30 XP31 XQ30 XQ31) |
| `base64Binary-less-than` | 42 | 36 | 0 | 6 (dep-spec XP31/XQ31/XQ10 …) |
| `base64Binary-greater-than` | 36 | 35 | 0 | 1 (dep-spec XQ10 … XP31) |
| `ContextItemExpr` | 45 | 45 | 0 | — |
| `IfExpr` | 44 | 43 | 1 | — |
| `OrderingModeDecl` | 29 | 27 | 2 | — |
| `CurlyArrayConstructor` | 5 | 5 | 0 | — |
| `ReturnClause` | 21 | 21 | 0 | — |
| `OptionDecl.serialization` | 40 | 32 | 0 | 8 (assertion kinds) |
| `AxisStep.unabbr` | 26 | 25 | 1 | — |
| `AxisStep.following` | 27 | 25 | 1 | 1 (dep-spec XQ10 … XP31) |
| `AxisStep.preceding-sibling` | 29 | 27 | 1 | 1 (dep-spec XQ10 … XP31) |
| `AxisStep.following-sibling` | 34 | 31 | 2 | 1 (dep-spec XQ10 … XP31) |
| **total** | **8082** | **7652** | **212** | **218** |

The 8082 total includes 10 cases without `<test>`/`<result>` (3 each in
`node-before`/`node-after`, 4 in `MappingArrow`) which the runner skips
before counting; the other-skipped column also carries the two
dependency-gated cases (`precedes-415`, `follows-415`),
`string-template-028` (`assert-type element(a)`), 16 ChoiceItemType
assertion probes (slice 29 makes six of the twelve assert-wrap probes
parse through the let `as` parser — three adopt, six are named
excluded — leaving 4 assert-wrap + 4 assert-type over user-defined-type
names as other-skipped; `choice-type-155` is named-excluded for the
typed-array `instance of array(xs:integer)` gap), the two ForClause.map schema/dependency cases,
37 element-to-map
cases carrying the `specimen` schema environment, 10 element-to-map
`<assert>` cases whose wrapped query needs `jvalue($x)` / `$result//'@nr'`
deep lookup (unknown to the parser), the two `map/find` `json-files`
environment cases (`map-find-101`/`-102`, an HTTP-URI `json-doc`
resource), the two `csv-to-xml` specimen-schema cases
(`csv-to-xml-202`/`-203`), the dependency-gated `decimal-format-911err`
(`XQ30 XQ31`), seven spec-gated cases in the new map sets
(`map-get-406a`, three `map-merge` and three `map-put` cases covered
only by XPath/XQuery 3.1), 17 LetClause cases (15 dependency-gated to
exact-version `XP..`/`XQ10 XQ30 XQ31` tests, `letexprwith-30`'s
unsupported `assert-type`, and `K2-LetExprWithout-19`'s absent-context
`empty` environment; the `empty` environment is now evaluated with
the absent-focus flag, so only 16 other-skipped remain and adopted
rose to 159), three array spec-gated cases
(`array-filter-013`, `array-for-each-006`, `array-for-each-pair-308`)
and the named-excluded `array-for-each-pair-420` (the cross-operator
default-collation / op-item matrix), plus the `fn/false` and `fn/true`
first cases (`assert-type` alongside an assert inside `all-of`). The four 500,000-entry map cases
(`map-items-014`, `map-entries-014`, `map-keys-014`, `map-remove-012`)
and `map-for-each-014` are named-excluded along with the
record-function-coercion case
`map-keys-402`, the typed-boolean comparison `map-remove-021`, and
`decimal-format-21` (an `import module` query for the decimal-format
declaration's module scoping; XQuery module imports are not supported).
The other-skipped total also carries `K-ErrorFunc-4` (`fn/error`), which
is dependency-gated to XPath 2.0/XQuery 1.0; the three `fn/boolean`
named excludes (`boolean-020`, `boolean-021`, `boolean-023`) cover the
XPath 4.0 JNodes / `jtree()` map-and-array-as-node path lookup.
`cbcl-adjust-date-to-timezone-004` is named-excluded (date values with
different timezones compare lexically rather than by normalized
instant); the two `fn/implicit-timezone` `assert-type` cases and three
`fn/unordered` `assert-permutation` cases are other-skipped. Slice 45
named excludes: `cbcl-subtract-yearMonthDuration-from-dateTime-002`,
`cbcl-subtract-dayTimeDuration-from-date-002` and
`cbcl-add-yearMonthDuration-to-date-003` (expanded-year arithmetic
overflow returns NaN rather than `FODT0001`),
`orderedunorderedexpr-6` (typeswitch `case as xs:double` matches an
unlabeled integer literal before `case as xs:integer`), and
`environment-variable-003`/`-004` (unknown named function references do
not yet raise `XPST0017`); 12 `UnorderedExpr` cases use the `partlist`
environment and 2 are dependency-gated (other-skipped).

XPath 4.0 `fn:element-to-map` (F&O 4.0 §14.6) and
`fn:element-to-map-plan` (§14.6.13) are implemented for untyped input:
layouts `empty`, `empty-plus`, `simple`, `simple-plus`, `list`,
`list-plus`, `record`, `sequence`, `mixed`, `xml` (plus plan-only
`error` / `deep-skip`), all options (`plan`, `attribute-marker`,
`content-key`, `name-format` default/lexical/local/eqname,
`escape-names` with the SQL/XML `_xHHHH_` decode + re-encode check,
`liberal`), the 14.6.3 type inference (integer/decimal/double/boolean/
string with leading-zero and INF/NaN rules), the attribute-marker
reversion on child-element collision, `#content` de-duplication, and
plan validation (every defect is XPTY0004). Plan records nest inside
the options map through the escaped-carrier encoding; the reader
decodes the escaped separator stream with record-field framing (the
generic single-level escape cannot round-trip options→plan→record).
Schema-based conversion (14.6.6) needs schema-validated trees and is
not modelled.

XPath 4.0 FLWOR bindings `for member $m in E`, `for key $k in E`,
`for value $v in E` and `for key $k value $v in E` are implemented
(both the XQuery clause path and the XPath expression-level FOR, in
XQuery 4.0 and direct-constructor bodies; `at $p` positions count
continuously across the domain; `allowing empty` remains a regular
`for` modifier). Arrays ride the `\x03LST` carrier (maps keep
`\x03MAP`), array members preserve sequence structure via the shared
value encoding, `array:filter`/`array:for-each` return arrays, and
`map:size`/`array:size` raise XPTY0004 on a non-aggregate argument.

Deferred cases are listed with rationale next to each `TEST(Qt4Subset,
…)` in `test_qt4.cpp`. They are XPath/XQuery 4.0 features not yet
implemented: empty-sequence propagation through arithmetic
(`otherwise-008`, `otherwise-033` — engine keeps the XPath 1.0 NaN
model), `jtree()`/map-literal
syntax (`precedes-416`, `precedes-417`), XQuery user-declared functions
(`is-not-303`, `focus-function-035`), XQuery direct-constructor
template validation/tokenization and pathexpr after a direct element
constructor (`string-template-913`, `string-template-919`,
`otherwise-050`), absolute paths rooted at the pipeline context value's
tree (`precedes-414`, `follows-414`), partial application of an unknown
function at creation (`MappingArrow-047/049/051`, XPST0017) and closure
focus capture (`MappingArrow-010`, `trim-space-050`), arrays and maps
as function items
(`MappingArrow-032..038/106..108/111/112/117/118`,
`focus-function-023/027`), function-item atomization errors
(`focus-function-028/030/031`), multi-item arithmetic / range integer
type errors (`focus-function-011/036`, `MappingArrow-052`), lexical
closure capture (`focus-function-014`), XQuery 4.0 function annotations
(`focus-function-015/017/018/019a`), higher-order functions calling a
focus function (`focus-function-037`), and unbound external parameters
(`focus-function-034`).

Keyword arguments (`name := value`), `Q{uri}local` EQName function names,
`?` partial application (positional, keyword-argument, and arrow
targets) and `fn:op()` operator function items (`op("eq")`, `op("is")`,
… — the XPath 4.0 operator-name set; the result is a 2-argument
function item evaluated through the AST operator node) are implemented.
XQuery `declare default collation` is captured by the prolog parser and
read by the F&O 4.0 collation-aware functions (`all-equal`,
`all-different`, `duplicate-values`, `highest`/`lowest`, the subsequence
family) when no explicit collation argument is supplied. `fn:char()`
backslash escapes (`\n \r \t \b \f`) and the `fn:char`/`fn:highest`/
`fn:lowest`/subsequence sets adopt their cases; the runner hoists a
leading `declare …;` prolog out of `(<query>)` when wrapping an
`<assert>` as `let $result := … return …`. Document nodes keep their
pointer identity through `collect_items_raw` (callback channel), so
`op("is")` comparators work over `parse-xml` documents.

The F&O 4.0 function sets (P2) additionally defer: the `fn:char()`
all-entities sweep `char-001` (`json-doc`); the subsequence family's
FOAR0001 inside closures (`*-901`), and the `1 to 1000000000` range
cases (`starts/ends-with-subsequence-012/013`, range expression capped
at 1,000,000 members); the `xs:untypedAtomic` `FORG0001` cases of
`fn:highest()`/`fn:lowest()` (`*-122/123/124`, the constructor carries no
`U` family mark — value model, P3); random-number-generator
`?permute()` and `jtree()` (`d-o-n-007/008/009`); `?*` / dynamic call
forms (`replicate-019/020`, `partition-100`, `partition-901` whose
non-boolean callback error is swallowed inside the enclosing direct
constructor's enclosed expression); the 4M-member nodeset
capacity guard (`replicate-009`);
`transitive-closure` JNode forms (`trans-closure-025`;
the `root($variable)` FLWOR body, the `*:local` wildcard / EQName
step name tests and the XQuery `declare function` clause-chain bodies
now work — see slices 10–12; the predicate-filtered atomic sequences
`slice-127..156`/`slice-183` and the `characters`/`insert-separator`
direct-constructor cases now work — see slice 14; `partition-021`
(array content flattened with `array:flatten()` in element
constructors), `index-where-50` (document-node results keep node
identity through the FLWOR return), and `index-where-110` (XPath 4.0
transitive numeric comparison mode, `LEPTRIS_XQUERY_XPATH40`) now
work — see slice 15); and a handful of
assertion-harness/ value-model limits (`is-NaN-011`, `parse-integer-916`,
`items-at-043`, `take-while-903`, `trim-space-035/037`).

Slice 9 additions: `fn:scan`, `fn:pad-string` and
`fn:index-of-substring` are implemented (the `scan-011` exclusion is the
engine's advisory inline-function parameter type annotations); `?*`
wildcard lookup and the unary context lookup `?key`/`?*` parse and
evaluate; `array(*)`/`map(*)` are accepted in `instance of`; focus
functions (`function{…}`) called through the higher-order callback
channel bind the argument as the context value (trans-closure-008/009
adopted). The callback binding now distinguishes the SEQUENCE carrier
(`\x03SEQ`, multi-item sequence arguments: fold accumulators, apply
members, declared-function arguments) from the dense-ARRAY item carrier
(`\x03MAP`), so arrays passed to callbacks stay arrays (`$total?*`,
`array:size($a)` over an array item).

Slice 10 additions: name tests — **EQName `Q{uri}local`** (a literal
namespace URI: `Q{}local` is the no-namespace test) and the
any-namespace wildcard **`*:local`** — parse and match on element and
attribute axes (interpreter, VM buckets and the `//` fast paths; the
`//*` fusion no longer swallows a following `:local`), and the runner's
context item is the **document node** (`leptris_document_node`), so `.`
is the document node. `trans-closure-002` adopts.

Slice 11 additions: XQuery `declare %annotation` prolog prefixes skip
(and `declare function` bodies parse); FLWOR-bound node parameters no
longer trip `fn:root`'s synthetic-text guard and `data()` atomizes any
node kind (trans-closure-003/004 adopt); parenthesized and
dynamic-call path steps (`//(A|B)[pred]`, `$fn(.)`) desugar per item
with node identity; `fn:function-lookup` accepts the Clark
`{uri}local` QName form (MappingArrow-114).

Slice 12 additions: declared-function bodies that are an XQuery FLWOR
clause chain (`let … let … return`, comma bindings, `for` clauses) are
rewritten into nested single-clause expressions the XPath body parser
accepts, and runaway declared-function recursion stops at an
implementation limit with err:XPDY0130 instead of overflowing the C
stack; `trans-closure-003a`/`004a` adopt (transitive-closure 12/13,
only the JNode case `trans-closure-025` excluded). QName atoms keep
the lexical QName as their string value (F&O casting xs:QName to
xs:string) while the resolved `{uri}local` expanded name rides the
canonical comparison lexical (decimal_lex), so `string(resolve-QName('p:x',
//e))` is `p:x` again (XPath20Ledger.ScalarTail green) and cross-prefix
QName `eq` still holds (XSD 1.1 CTA `resolve-QName(@kind,.) =
xs:QName('xs:decimal')`); `fn:function-lookup` reads the expanded name.

Slice 13 additions: **sequence-valued map entries** — a map entry whose
value is the empty sequence or a multi-item sequence now keeps its
shape (`map { 'k': (1,2) }`, `map:get`, the `?` lookup, `map:put` and
the new `map:entry`), encoded under a `\x05`-marked envelope with
`\x0B`/`\x0C` frame bytes distinct from the outer entry separators;
`map:get` of a nested map returns the un-escaped carrier so chained
calls decode it, and `map:contains` tests key presence directly. The
runner's `assert-deep-eq` falls back to the engine's own
`deep-equal((query), (expected))` for expression-shaped expected
values (map literals, templates), and `assert-eq` evaluates a
backtick string-template expectation. **`fn:parse-uri`** (F&O 4.0
§7.6.2) and **`fn:build-uri`** (§7.6.3) are implemented: parse-uri
76/76 (all cases adopt; uri-structure-record map, percent-decoding
with WHATWG UTF-8 repair, form decoding for query parameters,
path-segments, query-parameters nested map with sequence values,
Windows-drive/UNC filepath rules, FOUR0001 for an unclosed `[` in the
authority); build-uri 57/58 (`fn-build-uri-030` excluded: it requires
rejecting a string-typed `port` while an integer port is accepted, and
scalar map values carry no type mark so both arrive as the same
lexical). **`fn:partial-apply`** (XPath 4.0) returns a function item
carrying the original carrier plus the bound positions (a `\x03FP`
length-prefixed envelope): the reduced arity is reported by
`fn:function-arity`, dynamic calls and `fn:apply` splice the bound
arguments into their positions (extra provided arguments and
out-of-range binding keys are ignored; a multi-item binding raises
XPTY0004; bound node values atomize to their string value), and a
dense array is callable as a one-argument function (member lookup) so
`partial-apply(array{…}, {1: 5})()` works. 19/20 adopt
(`fn-partial-apply-12` excluded: a string-typed map key is
indistinguishable from the integer key in the map carrier).

Slice 14 additions: (1) **atomic-item filter focus** — a filter
expression over a single atomic value (`1[. = 1]`, `'a'[. = 'a']`,
`(1)[. + 1 = 2]`) wraps the atom in the engine's synthetic `\x03`-marked
atomic carrier so the predicate focus `.` is the atom itself (it used
to see the outer context node); (2) **XQuery general comparisons** — a
node's untypedAtomic value against an `xs:string` operand (and
nodeset-vs-nodeset relational between untyped node values) compares as
xs:string under the codepoint collation (the XPath 1.0 numeric
coercion stays for the non-XQuery spelling); typed numeric carriers
keep numeric comparison, symmetric in both operand orders
(`1[. = <_>1</_>]`); (3) **PI / comment constructors yield real
nodes** — `processing-instruction target { data }` and `comment { … }`
now materialize a real PI/comment node (anchored on the source tree
with the same (AST, markup) cache as element ctors), so `string()`,
`data()`, `characters()`, `self::processing-instruction()` and
`deep-equal()` see the PI data / comment content (the serialized
markup string remains the fallback when the parser rejects the
markup); (4) **computed element constructor with a dynamic name**
`element { NAME-EXPR } { content }`; (5) **XPath 4.0 `*-or-self`
axes** — `preceding-or-self`, `preceding-sibling-or-self`,
`following-or-self`, `following-sibling-or-self`: the step result is
in document order, reverse-axis predicates assign proximity positions
in reverse document order (self is position 1); the runner's
`assert-xml` also serializes a document-node result's element children.
Adopted: `characters` 12/12, `insert-separator` 13/13, `slice` 104/104
(including slice-185, which needs `preceding-sibling-or-self` and
`document{}`); totals 1434 vendored / 1332 adopted / 99 named-excluded
/ 3 other-skipped / 0 red (`test_xpath40` 71/71) at that slice.

Slice 15 additions (adopted 1335 / named-excluded 96 / 0 red):
(1) **XPath 4.0 evaluation mode** (`LEPTRIS_XQUERY_XPATH40`, passed by
the runner to `leptris_xquery_eval_params_ex`): value comparisons are
transitive — a double/float operand is converted to a decimal without
loss of precision (§3.4, §4.11.1), so `3.1 = 3.1e0` is false; a decimal
literal keeps its exact lexical, mixed decimal/double pairs compare via
the exact decimal model, and an untyped node value compared with a
numeric scalar casts to the scalar's primitive type (§4.11.2). The 3.1
promotion rules stay the default for the QT3 / XQuery lanes.
(2) **Element-constructor array flattening** (XQuery 4.0 §4.7.3): an
array returned by an enclosed expression is flattened with
`array:flatten()` before content construction (`partition-021`).
(3) **Callback element results keep markup** (`seq_push_result`):
`for-each`/`for-each-pair` callback results that are elements ride
their markup instead of collapsing to text content.
(4) **Document-node results keep identity through FLWOR returns and
function-call carriers** (`index-where-50`: `document{…}` returned from
an inline function comes back as the document node).
Adopted deltas: `index-where` 22/22, `partition` 23/25;
`test_xpath40` 71/71, `test_xquery` 77/77, `test_qt3` 62/62,
`test_xpath` 119/119.

Slices 16–18 additions (totals 1904 vendored / 1686 adopted / 146
named-excluded / 72 other-skipped / 0 red; `test_qt4` 48/48,
`test_xpath40` 79/79): **P3 item types** `enum(…)`, `record(…)` and
choice `(T1 | T2)`, enforced on inline-function annotations (adopted
EnumerationType 32/35, RecordType 19/23, ChoiceItemType 22/50);
`fn:generate` (bounded eager, 9/16); direct-constructor error
propagation; `for member` / `for key` / `for value` / `for key …
value` (ForClause.member 42/48, ForClause.map 60/65) with the distinct
`\x03LST` array carrier; **`fn:element-to-map` + `fn:element-to-map-plan`**
(§14.6, 167/233 — see the table note above for the 17 named exclusions
and the escaped-plan decoder notes).

Slice 19 additions (totals 1904 vendored / 1691 adopted / 141
named-excluded / 72 other-skipped / 0 red; `test_qt4` 48/48,
`test_xpath40` 79/79):
(1) **Byte-stuffed nested-aggregate carriers** — an aggregate carrier
stored in another aggregate's entry is escaped with ESC `\x0E`
(`\x02`→`\x0E0`, `\x01`→`\x0E1`, `\x0E`→`\x0EE`), a bijection at any
nesting depth, so maps/arrays nested three or more deep round-trip
(`for-map-complex-002` adopts); element-to-map's plan reader unescapes
one level and parses the raw carrier form.
(2) **Fold accumulators keep array/map items** — `fold-left` /
`fold-right` returning an array or map carrier return the aggregate
item instead of expanding its members into a sequence
(`partition-100` adopts; deep-equal compares entry values across
marked/plain atoms, nested carriers recursively and sequence-valued
entries item-wise).
(3) **XPath 4.0 lookup over sequences** (§4.14.3: a non-singleton left
operand maps the lookup over every item and concatenates —
`?a?b?*?c` chains and `generate(...)?number`); `element-to-map-101`
evaluates the chain correctly but stays named-excluded: its `<assert>`
uses a bare unary lookup (`?chap`) whose context item the qt4tests
assertion contract sets to `$result`, while the runner's wrapped
assertion evaluates with the document node as context item.
(4) **XPath 4.0 predicate truth value** (§4.2.2, gated on
`LEPTRIS_XQUERY_XPATH40`): a predicate result that is `xs:numeric+`
selects the positions equal to any of its values — `[1 to 10]`
(`generate-06` adopts); a numeric-first mixed sequence sets FORG0006.
(5) **`map:merge($maps, $options)`** (§17.4.12): `duplicates` =
`use-first` (default) / `use-last` / `combine` (concatenates values as
sequences) / `reject` (FOJS0003) / `use-any`; an unknown value is
FOJS0005 (`generate-12` adopts).

Slice 20 additions (totals 1904 vendored / 1697 adopted / 135
named-excluded / 72 other-skipped / 0 red; `test_qt4` 48/48,
`test_xpath40` 81/81):
(1) **Parent axis of the root element yields the DOCUMENT node** —
`..` is now parsed as `parent::node()` (a kind test, not the element
wildcard `*`), and `axis_parent` resolves the node's OWN document
(parse-xml()/fragment trees too) unless the XSD CTA data-model flag
(`LEPTRIS_XQUERY_CONTEXT_IS_ROOT`) marks the context element as the
root node (which keeps `empty(..)` — `XPath20Ledger.RootFunction`).
`parent::*` still does not match the document node. `generate-04`
adopts (the walk-up reaches the document node, `name()` = "").
(2) **Mixed owned/borrowed synthetic sequence members** — the
`owns_synthetic_text` flag asserts every kind-8 member is owned, so
the sequence evaluator clones borrowed members before an owned scalar
joins (`seq_out_claim_synthetics`), and the FLWOR return assembly
keeps atomic members beside kept element/document nodes. `(., 9)` in
a simple map or a return keeps both items (`generate-13` adopts).
(3) **generate-03 adopts** — the `\x03LST` array carrier already
reaches the focus action as its context item; `generate-02` stays
excluded (typed xs:double map values + `next()`/`permute()` function-
item closures) and `generate-08` (subsequence stringifies element
items via `seq_push_str`, and the ctor cache reuses one anchored
element node — needs fresh per-evaluation ctor instances).
(4) **Arithmetic on arrays/maps raises XPTY0004** (function items are
not numeric) instead of NaN — `for-member-010` adopts.
(5) **FLWOR `as` node-kind enforcement** — the for/member/key/value
clause parser captures the `as SequenceType` text; at binding time
`node()` / `element(...)` / `text()` / `comment()` /
`processing-instruction(...)` / `document-node(...)` reject an atomic
(kind-8 synthetic text, including array/map carriers) binding with
XPTY0004 (`for-map-key-019`, `for-map-value-019` adopt). Every other
annotation stays advisory (array members keep an untyped lexical:
`for-member-029`/`-030` remain excluded; the element-to-map-507
instance-of case noted here was resolved by slice 30's typed map
values).

Slice 21 additions (totals 2040 vendored / 1825 adopted / 143
named-excluded / 72 other-skipped / 0 red; `test_qt4` 54/54,
`test_xpath40` 83/83): the F&O 4.0 string-search functions **fn:substring-before-last**
and **fn:substring-after-last** (last occurrence of $pattern under the
effective collation: explicit 3rd-argument URI, the XQuery prolog's
`declare default collation`, html-ascii-case-insensitive, the F&O 4.0
**unicode-case-insensitive** collation — a new `LEPTRIS_COLL_UNICODE_CI`
kind in the collation module using full Unicode case folding — and UCA,
including `alternate=blanked`, via the new **fn:collation($options)**
map-to-URI builder); strict `xs:string?` argument typing (numeric and
boolean atomics raise XPTY0004), empty-sequence arguments and the empty
pattern at the end of the value; and the F&O 4.0 higher-order loop
family **fn:drop-while** (prefix drop with 0/1/2-arity predicate),
**fn:while-do** / **fn:do-until** (value/position callbacks, empty or
boolean predicate results, an implementation iteration guard raising
XPDY0130 on runaway loops) and **fn:void**. Adopted:
`substring-before-last` 29/29, `substring-after-last` 29/29,
`drop-while` 18/18, `while-do` 25/30, `do-until` 22/25, `void` 5/5. The
12 named exclusions are the type-toggle loops (`while-do-013`,
`do-until-011/012`: typed numeric subtype marks do not survive the
callback argument channel — value-model P3) and the annotation-error
cases (`while-do-error-001..004`, `do-until-023`: inline-function
parameter type annotations are advisory on the callback channel).

Slice 22 additions (totals 2110 vendored / 1895 adopted / 143
named-excluded / 72 other-skipped / 0 red; `test_qt4` 55/55,
`test_xpath40` 85/85): the full **fn:reverse** set — 70/70 adopt. The
set exercises reverse() across the numeric type constructors
(xs:int/long/short/byte/unsigned*/nonNegative/positive/negative/
nonPositiveInteger, decimal, double, float), node sequences, predicates
over the reversed result, arity errors, the `auction` catalog
environment (now vendored as `docs/auction.xml`), XQuery
`ordered{}`/`unordered{}` expressions, direct element constructors and
the `declare ordering ordered|unordered;` prolog (accepted as an
order-preserving no-op — new XQuery prolog declaration; invalid
ordering values remain parse errors).

Slice 23 additions (totals 2139 vendored / 1923 adopted / 144
named-excluded / 72 other-skipped / 0 red; `test_qt4` 56/56,
`test_xpath40` 88/88): the **prod/MethodCall** set — 28/29 adopt
(`method-016` named-excluded: its receiver is `jtree({...})` and
fn:jtree/fn:jvalue are not implemented yet). Engine work: the XPath
4.0 method-call arrow `E =?> name(args)` as a postfix operator (so
`(1 to 2) ! $r =?> resize(.)` maps the call; each map item of the
receiver looks up `name` and invokes the function item — a function
sequence yields one result per function item — with the receiver map
as the implicit first argument; missing entry → empty, non-map
receiver item / non-function entry / arity mismatch → XPTY0004; the
method name must be a plain NCName, so QName/EQName/string/variable/
wildcard targets are XPST0003); the `×` (U+00D7) multiplication
alias; function-item carrier values in map entries now ride the
escaped carrier encoding (a closure carrier embeds `\x02`/`\x01`
separators that previously corrupted the entry scan — map:size and
lookups of function-valued entries work), decoded on `?`, `map:get`
and method-call lookup; arrays as function items in dynamic calls
(`=?>` result postfix `(2)`); named function references called with
aggregate/function carriers through the callback channel.
`FunctionValuesInMaps` and `XPath40MethodCall.*` gtest specs cover
the surface. Remaining gaps: `fn:jtree`/`fn:jvalue` (method-016) and
the FLWOR `count`/`trace` clauses (`prod/CountClause`,
`prod/TraceClause`).

Slice 24 additions (totals 2158 vendored / 1942 adopted / 144
named-excluded / 72 other-skipped / 0 red; `test_qt4` 58/58,
`test_xpath40` 90/90): the two FLWOR clause productions —
**prod/CountClause** 13/13 and **prod/TraceClause** 6/6.
Engine work in `src/leptris/xquery/xquery.c`:
(1) the XQuery 3.0 `count $v` clause binds the 1-based tuple ordinal
in the stream produced by the preceding clauses; one running counter
per count clause is shared across the whole FLWOR execution, so nested
`for` loops number continuously across outer iterations (including
`allowing empty`, CountClause-003/004); `count` after `order by` is
bound in the output phase over the SORTED tuple stream
(CountClause-009); a nested FLWOR restarts at 1 per execution
(CountClause-010); rebinding an existing variable name is allowed
(CountClause-007/008). (2) `where` before `group by` is now an
in-position filter clause (previously a leaf filter), so later clauses
— `count` numbering, `for`/`let` domains — see only surviving tuples,
and repeated `where` clauses AND together (CountClause-005/006). (3)
the XPath/XQuery 4.0 `trace ExprSingle` clause evaluates its message
per tuple for its effect without changing the stream; `trace` is
rejected as the initial clause (XPST0003) and its operand is a single
ExprSingle — a top-level comma is XPST0003 (TraceClause-003/005). The
clause-word scanner keeps `count(...)` calls and `trace`/`count` name
tests as expression text (dollar lookahead + previous-character
context). Direct-constructor-wrapped FLWORs carrying a count clause
are hoisted to the native FLWOR evaluator; a nested FLWOR `for ... count`
inside a return/function body routes through the XPath engine, whose
`for` expression accepts `count $v` as an extra positional variable
(header `\x06` segment). `XPath40FlworClauses.CountClause` and
`.TraceClause` gtest specs cover the surface. Remaining known limits:
inside the XPath-engine `for` expression path (a FLWOR nested in a
return/function body, or embedded in an expression without the
constructor hoist) a `count` clause is accepted only directly before
`return`, numbers by domain position (no `where`/`order by`
interleaving, no continuous numbering across chained `for` clauses),
and a `count` after `group by` in the native FLWOR evaluator numbers
the pre-group stream.

Slice 25 additions (totals 2297 vendored / 2078 adopted / 147
named-excluded / 72 other-skipped / 0 red; `test_qt4` 61/61,
`test_xpath40` 94/94): the F&O 4.0 **fn:dateTime-record** family plus
the XPath 4.0 **`but with`** record-put operator.
(1) **fn:parts-of-dateTime** (§9.6.17) — 20/20 adopt. Decomposes the
eight Gregorian datatypes into the 7-field `fn:dateTime-record` map
(absent components ride the `\x05` empty-sequence carrier; values
carry 2-byte atomic marks `\x03N` integer / `\x03D` decimal / `\x03d`
dayTimeDuration so lookups keep their atomic type), folds `24:00`
midnight (time to `00:00:00`; dateTime rolls the civil date), and
raises XPTY0004 for a non-Gregorian argument, XPST0017 for arity
mismatches.
(2) **fn:build-dateTime** (§9.4.2) — 90/91 adopt (`map:build` named
excluded). Validates the record's field set (FODT0005), timezone range
(FODT0003), component ranges including proleptic-Gregorian leap years
(FORG0001), and applies the coercion rules: xs:decimal relabels to
xs:integer when integral, xs:double/float is NOT coercible to an
integer, xs:double→xs:decimal is implicit for `seconds` (so `-0.0e0`
becomes 0), xs:duration relabels to xs:dayTimeDuration when it has no
months. Selects xs:dateTimeStamp vs xs:dateTime vs xs:date/xs:time/
xs:gYear/xs:gYearMonth/xs:gMonth/xs:gMonthDay/xs:gDay from the
non-empty field set; formats negative/zero/5+-digit years, canonical
seconds fractions, and `Z` for a zero offset. The `xs:dateTimeStamp`
constructor and `fn:dateTime-record` as an `instance of` / `assert-type`
named type are implemented, and a new **fn:atomic-equal** (§2.2.1)
backs the parts→build round-trip cases.
(3) **prod/ButWithExpr** — 25/28 adopt (named exclusions: `butWith-008`
JNode `[map]/1` path navigation; `butWith-016`/`-912` `declare record`
declarations and record constructor calls). `ButWithExpr ::=
InstanceofExpr ("but" "with" InstanceofExpr)*` parses left-associatively
tighter than `otherwise`/`=>` and looser than `treat as`/`instance of`
(so `A but with B instance of map(*)` is `A but with (B instance of
map(*))`); the LHS must be a 7-field fn:dateTime-record and the RHS a
single map with declared field keys; RHS values coerce to the field
types (node/untyped casting, duration relabel), replace duplicates
(RHS wins), and `()` clears a field. Also new: XPath 4.0 string-literal
lookup keys (`$r?"year"`). The map value carrier now preserves the
exact decimal lexical and the double/decimal distinction as 2-byte
atomic marks (decoded on `?`, `map:get`, `array:get`, element-to-map
options, and JSON serialization), which also adopts
`ChoiceItemType.union-type-003` (23/50) via the calendar `assert-type`
lexical checks. Remaining gaps: `fn:jtree`/`fn:jvalue` (method-016),
`fn:serialize.xml` options, `fn/matching-segments`,
`fn/function-annotations`, `prod/TernaryConditionalExpr`, and
`map:build`.

Slice 26 additions (totals 2511 vendored / 2291 adopted / 146
named-excluded / 74 other-skipped / 0 red; `test_qt4` 64/64,
`test_xpath40` 97/97): the F&O 4.0 **CSV family** —
**`fn:parse-csv`** (§17.5, 124/124), **`fn:csv-to-xml`** (§17.5.2,
68/70: the two `csv-to-xml-schema` specimen-schema cases are
env-skipped) and **`fn:csv-doc`** (§17.5.3, 20/20).
(1) The CSV tokenizer implements the PR2746/PR2778/PR2962 option set:
`separator` (single character, not CR/LF, distinct from the quote),
`quote-character` (doubled-quote escapes, CR/CRLF normalized to LF
inside quoted fields, quotes literal inside unquoted fields, text
after a closing quote FOCV0001), `comment-marker` lines skipped,
`trim-whitespace` (unquoted fields trimmed, quoted fields kept,
whitespace-only rows collapse to empty rows and a trailing
whitespace tail after the final delimiter is not a row), `header`
(`true()` extracts and trims the first row and removes it from the
data; an explicit string sequence is used untrimmed; `false()` keeps
no columns), `select-columns` (ordered, duplicates, non-positive /
out-of-range → empty field), `trim-rows` (pad/truncate to the header
or first-row width), and the error codes FOCV0001 / FOCV0002 /
XPTY0004 (obsolete `row-delimiter` / `column-names` and unknown
options). The result map carries `columns` (empty sequence when
none), `column-index` (non-empty names → first position, canonical key
order), `rows` (a sequence of dense arrays), and `get` — a 2-argument
function item over a new `\x03FB` builtin-closure carrier
(`arity:name:payload`) dispatched by `xpath_call_builtin_fn`, resolving
integer or named columns (unknown name FOCV0004, out-of-range "").
(2) `fn:csv-to-xml` renders the same parse as a parentless document
node `<csv xmlns="http://www.w3.org/2005/xpath-functions">` with
`<columns>/<column>` (omitted when no column name is non-empty) and
`<rows>/<row>/<field column="…">`; the constructed document is
anchored on the source tree (`xq_anchor_on_source`). `fn:csv-doc`
reads the resource relative to the static base URI (FOUT1170 when
unreadable), decodes UTF-8 / UTF-16LE / UTF-16BE by BOM with UTF-8
validation (FOUT1200), and returns the `parse-csv` map; `fn:unparsed-text`
now resolves relative references against the static base URI too.
Supporting engine work: `array:join`, `array:subarray`, multi-position
`array:remove`; instance-of kind tests for `document-node()` /
`document-node(element(...))` and `element(Q{uri}local)` EQName name
tests (`node()` now admits document nodes); the parser distinguishes a
`?` partial-application hole (bare `?` before `,`/`)`) from a unary
lookup expression argument (`empty(?columns)`). Harness work: `<assert>`
now binds the query result as the assertion context value through the
pipeline operator (`let $result := (q) return ($result -> (assert))`),
which adopts the previously excluded `element-to-map-101`
(`element-to-map` 168/233, named exclusions 16); `assert-type` accepts
`document-node(element(Q{uri}local))` via an `instance of` probe; and
`assert-xml` compares canonicalized fragments (both sides re-parsed
and re-serialized, falling back to the whitespace-folded string
compare).

Slice 27 additions (totals 2731 vendored / 2504 adopted / 152
named-excluded / 75 other-skipped / 0 red; `test_qt4` 74/74,
`test_xpath40` 97/97): the XPath 4.0 **ternary conditional** and the
F&O 4.0 **map function family**.
(1) `prod/TernaryConditionalExpr` — 38/38 adopt. `A ?? B !! C` parses at
the ExprSingle level (`TernaryConditionalExpr ::= OrExpr "??" ExprSingle
"!!" ExprSingle`, lexer tokens `??` / `!!`, left-to-right branches that
recursively accept nested ternaries), evaluates lazily (the untaken
branch is never evaluated, so failing casts / `doc()` calls there are
harmless) with the XPath 2.0+ effective boolean value (FORG0006 for
non-EBV atomics such as `xs:time`), and works in FLWOR returns, direct
constructor enclosed expressions, predicates and function arguments; a
missing `!!` is XPST0003.
(2) F&O 4.0 map constructors/functions: **`map:build`** (§17.4.7, 60/60;
keyword arguments `input`/`key`/`keys`/`value`/`options` with alias
resolution, default identity key/value, 1- and 2-arity callbacks
including focus functions and named references, multi-key results,
default `duplicates: combine`, `use-first`/`use-last`/`use-any`/`reject`
(FOJS0003), unknown option FOJS0005, or a combine function item such as
`op('*')`/`op('+')`/`concat#2`/`fn{. + 1}`; `fn:index-of`
variable-bound needles now atomize); **`map:empty`** (§17.4.8, 6/6);
**`map:entries`** (§17.4.9, 16/17: entries as singleton maps);
**`map:filter`** (§17.4.10, 18/18: 0..3-arity predicate coercion,
xs:boolean return required — XPTY0004 otherwise); **`map:find`**
(§17.4.11, 10/10 + 2 `json-files` env skips: recursive search over maps
and arrays, preserving nested array/sequence result members);
**`map:items`** (§17.4.13, 14/15). Also **`map:keys`** 14/16,
**`map:size`** 18/18 and **`map:remove`** 18/20: duplicate keys in a map
constructor now raise XQDY0137, `map:remove` takes a key sequence,
`map:merge` accepts a combine function item for `duplicates`, map-entry
keys compare with same-key mark-aware equality, and typed integer map
values/keys keep their atomic marks (`map:items`/`map:keys` report
`xs:integer`/`xs:numeric`); map function items are callable (`$m("a")`,
arrays decode their member atom marks), `fn:boolean` uses typed EBV, and
`map:build`/`map` values can carry node pointer carriers (lookups return
the node; `map:build($nodes, local-name#1)` feeds `fn:build-dateTime`,
now 91/91). Dynamic-name computed attribute constructors
(`attribute{name}{value}`) and runtime attribute hoisting in element
constructors (including `expr ! attribute{...}{...}`) are supported.
The harness gained an `instance of` probe for `map(...)` assert-types,
an `instance of xs:string` fallback for sequence results, and the
verbose `map(...)` matcher (`empty-sequence()` value types) in the
engine.
(3) Deferred (named exclusions): `map-items-014`/`map-entries-014`/
`map-keys-014`/`map-remove-012` (500,000-entry maps — the linear
entry-list carrier is quadratic to build), `map-keys-402` (function
coercion to a record type reorders keys) and `map-remove-021` (the
final `map:get(...) eq true()` compares a stored boolean lexical with a
typed `true()` — value-model P3). The remaining map/ sets
(`contains`/`entry`/`for-each`/`get`/`merge`/`put`) were vendored in
slice 30 (below), closing the key-type normalization (untypedAtomic
vs numeric, duration/QName, exact decimal), `map:get`'s 3-argument
default, `map:for-each`'s position callback/arity validation, and
map-as-function type assertions.

Slice 28 additions (totals 2778 vendored / 2549 adopted / 153
named-excluded / 76 other-skipped / 0 red; `test_qt4` 75/75,
`test_xpath40` 97/97): **`prod/DecimalFormatDecl`** — the XQuery
`declare [default] decimal-format` prolog declarations and their
`fn:format-number` wiring (45/47 adopt; `decimal-format-21` named-
excluded: `import module` scoping is outside the XQuery core;
`decimal-format-911err` is dependency-gated to XQ30/XQ31).
(1) The prolog parser captures `declare [default] decimal-format
[QName] prop="value" ...;` declarations; evaluation builds and
validates the format list before any prolog initializer runs, so
static errors fail the query. Validation covers unknown/duplicate
properties (XQST0097), duplicate default or expanded-QName formats,
single-character `digit`/`minus-sign`/`pattern-separator` values and
the `zero-digit` value `0` (XQST0097), and XQST0098 marker clashes —
pairwise-distinct markers lying outside the zero-digit family
(`decimal-separator=","` vs the default grouping `,`, `"~"` both
sides, `decimal-separator="6"` in the digit family, etc.).
(2) `fn:format-number($value, $picture[, $format-name])` resolves
the 2-argument default from the declaration list (falling back to the
built-in default) and the 3-argument QName through the query's
namespace bindings and the pre-bound prefixes (`local:` etc.);
an unknown format raises FODF1280.
(3) The shared pattern core (`common/format_number.c`) gains the
F&O 4.0 PR1638 decimal-format properties: custom optional `digit`,
pattern separator, NaN/infinity/minus-sign renditions, arbitrary
`decimal-separator` / `grouping-separator` strings, percent,
per-mille and exponent-separator `"marker:rendition"` values
(`percent="%:pc"` → `12.5pc`, `per-mille="‰:pm"` → `125pm`,
`exponent-separator="^:x10^"` → `1.25x10^-007`,
`decimal-separator=".: point "` → `123__456__789 point 9876`),
zero-digit-family mandatory placeholders in pictures (`9999^999` →
`0123^450`), and strict picture validation for the XPath lane
(FODF1310: no digit placeholder, optional digit before mandatory in
the fraction, digit placeholder in the suffix, repeated pattern
separator). The XSLT 1.0 lane keeps the classic single-character
grammar via zero-initialized spec fields (all extended fields opt-in;
`test_xslt` 245/245, `test_libxslt_suite` 203 pass + 2 skip).
Baseline unblocker: the #2740 page-loop fast path inherited per-kind
pool cursors from the classic lane without checking whether they
(and the pool's 64 KB grow chain) still lay inside the primary arena
span; on small documents whose arena ran out mid-parse the resumed
loop's unchecked `dp_pl_edge` stores corrupted tree edges on macOS
ASLR (libxslt `bug-183` SIGBUS via `current()/@k`). The gate now
requires the pool to be spill-free and every inherited cursor inside
the arena, and `dp_pl_multi_attr` hands back to the classic lane if
attribute parsing itself spills; covered by
`test_page_loop_spill.TinyDocGrowChainCursorsFallBack`.

Slice 29 additions (totals 2967 vendored / 2709 adopted / 173
named-excluded / 85 other-skipped / 0 red; `test_qt4` 76/76,
`test_xpath40` 97/97): **`prod/LetClause`** — XQuery 4.0 destructuring
`let` bindings, let-clause type enforcement and the no-space `:=`
spelling (158/189 adopt; 14 named-excluded, 15 dependency-gated to
exact-version `XQ10 XQ30 XQ31`/`XP20` tests, `letexprwith-30`
unsupported assert-type and the absent-context `empty` environment).
(1) **Destructuring patterns** `let $($x, $y) := E` (sequence:
first variable takes item 1, each middle variable one item, the last
takes the remaining sequence; a single variable binds the whole
value), `let $[$x, $y] := A` (array: each variable takes its
positional member, missing index FOAY0001, extras ignored) and
`let ${$x, $y} := M` (map: each variable looks up the entry named by
the variable's local name, absent key empty). Each variable may carry
`as SequenceType`; the whole pattern may carry a trailing `as
SequenceType` (validated before destructuring; a sequence pattern's
declared type coerces an array RHS by flattening its members).
Duplicate variable names rebind last-wins; empty patterns
(`$()`, `$[]`, `${}`) are XPST0003; comments between `$` and the
delimiter are accepted. The shared `xpath_let_pattern_bind` helper
implements the binding for both the native XQuery FLWOR evaluator and
the XPath expression-level LET (which also gains `let $x as
SequenceType := E` and the `for … let … return` clause chain). The
FLWOR snapshot/unbind/rebind tuples carry the pattern variables, so
`where`/`order by`/nested clauses see them.
(2) **Let type checks** — plain `let $x as T := E` and pattern
variables enforce the sequence type (`xpath_let_check_type`, XPTY0004
on cardinality/type mismatch; `xs:date` is checked lexically, since
instance-of keeps the permissive date test) with node atomization for
atomic/enum/choice targets. The `array(T)` sequence-type matcher (new
in `xp40_item_matches_base`) validates array carriers member-wise;
`xpath_canonical_sequence_type` canonicalizes raw `as` text for the
FLWOR parser.
(3) **Supporting engine fixes** — `$x:=1` no longer scans the `:=`
colon into the QName variable name; XQuery comments `(: … :)` are
actually recognized by the xquery scanner (the check was reversed);
`scan_expr_segment` tracks `typeswitch … return` arms so a typeswitch
in a binding initializer does not end the segment at an arm `return`;
a depth-0 comma after a FLWOR `return` is rejected (the outer
sequence's tail cannot see FLWOR variables — XPST0008 per
K-LetExprWithout-1/let-seq-019); FLWOR returns preserve the 2-byte
atomic type marks on synthetic text members so booleans stay falsy
and `instance of xs:double+` probes see numeric items; array string
values (`string([3,4,5])`, template interpolation) flatten their
members without exposing marks; the harness assert-type understands
`xs:double+` through the instance-of probe (the nine
`let-*-007/011/012` cases now run and adopt via the new `array(T)`
matcher) and assert-eq compares unquoted numeric constructor literals
(`xs:float(1.1e0)`) numerically. Side effect: three ChoiceItemType
coercion probes become runnable (`choice-type-157/158/161` adopt) and
six are named-excluded (record-option selection / numeric subtype
marks / function-type coercion). Named exclusions: LetExpr002/003/
005/006 (arbitrary-precision integer/double lexical spelling),
LetExpr010/014 (XQuery arithmetic type errors), LetExpr015 (decimal
literal lexical retention), LetExpr018 (path over atomic value should
raise XPTY0019), K2-LetExprWithout-1 (ctor cache element identity),
K2-LetExprWithout-20 (`fn:distinct-values` over node sequences),
xquery40keywords1 (keywords as unprefixed function names),
let-map-016 (map-constructor conditional entry syntax), let-map-027
(`record(*)` map-pattern suite-metadata semantics) and let-map-029
(`declare record` declarations).

Slice 30 additions (totals 3153 vendored / 2894 adopted / 169
named-excluded / 90 other-skipped / 0 red; `test_qt4` 82/82,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 245/245): **`map/contains`,
`map/entry`, `map/for-each`, `map/get`, `map/merge`, `map/put`** —
the six remaining map/ sets, 186 cases: 178 adopt, 7 spec-gated to
XP31/XQ31 (`map-get-406a`, three `map-merge` and three `map-put`
cases), and `map-for-each-014` named-excluded (500,000-entry map,
the same quadratic carrier-build scale as the other 500k exclusions).
(1) **Same-key map model** — map keys now carry their atomic type in
the key slice (`xpath_map_key_from_result`): string-class atoms
(xs:string/anyURI/untypedAtomic and atomized nodes) stay plain and
compare lexically, while numeric family keys (integer/decimal/double/
float) compare exactly (exact decimal lexicals, NaN = NaN), duration
keys compare in the value space across xs:duration/yearMonthDuration/
dayTimeDuration (`P1Y` = `P12M`), boolean keys compare by value,
QNames compare by canonical `{uri}local` expanded name and
hexBinary/base64Binary by octet value in 4.0. `map:contains`/`get`/
`put`/`entry` share the typed key path and strict XPTY0004 argument
checks; `map:get` gains the 3-argument default (`$default evaluated
only when the key is absent`), and a missing lookup (`?k`) returns
the empty sequence. The map constructor keeps insertion order
(F&O 4.0 PR1609) instead of sorting entries; deep-equal and the
subsequence comparators compare maps order-insensitively.
`map:merge` supports `use-first`/`use-last`/`combine`/`use-any`/
`reject` with duplicate-key detection over typed keys and recursive
combine; `map:put` replaces an existing same-key entry in place.
(2) **`map:for-each` and function-item maps** — callback arity 0..3
is coerced with (key, value, 1-based position) argument prefixes and
a 4+-arity callback raises XPTY0004; sequence-valued entries are
decoded and passed as a sequence argument; callback results keep
their raw carriers so attribute constructors hoist into an enclosing
element; a map/array used as a function item performs a key/index
lookup and a map-as-function assert-type matches
`function(xs:anyAtomicType) as …`. `map:find` uses the typed key path.
(3) **Type propagation through scalar carriers** — typed atomic
marks (numeric N/D/O/F, boolean B, untypedAtomic U, duration/
calendar/binary/QName families) now survive path-step function
mapping, sequence construction and FLWOR/FOR bindings; a QName rides
a dual `\x03Z<lexical>\x1A<canonical>` carrier so display shows the
lexical name while equality/dedup/map keys use the expanded name
(`node-name()` and `function-name()` QNames included). `instance of`
recognises typed scalar map lookups (integer/boolean) as well as
untypedAtomic values, and the boolean carrier payload is unified on
the short `\x03Bt`/`\x03Bf` spelling across map values, sequences and
bindings; `fn:distinct-values` keeps untypedAtomic pairs distinct from
typed durations (`cbcl-distinct-values-002`) and decimal scalar
carriers spell negative zero/trailing zeros canonically
(`orderBy62/64/65`).
(4) **Parser** — `get` is a keyword signature; a `type-op` tail accepts
`or`/`and` after `instance of`/`castable as`; `?(KeyExpr)` dynamic
lookup keys evaluate to typed atomic keys (numerics/booleans retain
their mark, array positional keys stay plain); static numeric lookup
keys carry their numeric mark.
(5) **element-to-map typed values** — cast results store their 14.6.9
atomic type mark (integer/decimal/double/boolean, untyped content
`U`), and `instance of` handles typed scalar lookups; the map
carrier's previous limitation is gone, so 507/568/571/741/742 (and
the newly-runnable 573/574) adopt (175/233; named exclusions now 11,
remaining 559..565, 594/712/726 and 743).
(6) **Supporting fixes** — `xq_bind` preserves typed atomic
strings through variable bindings; sequence scalar carriers mark
untypedAtomic with `U`; decimal scalar spelling canonicalizes through
`xpath_decimal_canonical`.

Slice 31 additions (totals 3386 vendored / 3127 adopted / 169
named-excluded / 90 other-skipped / 0 red; `test_qt4` 83/83,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_qt3` 62/62,
`test_xslt` 246/246): **`fn/map-to-element`** — the F&O 4.0 §14.6.15
inverse of `fn:element-to-map`, all 233 cases adopted. The engine
now reconstructs standalone element trees from single-entry maps with
the full 14.6.12 rules: plan / `*` fallback / default candidate
layout selection (empty, simple, record, empty-plus, simple-plus,
list, list-plus, mixed, sequence, xml; `deep-skip`/`error` ignored),
record array expansion, nested map/array carriers, sequence-valued
entries, `#comment` / `#processing-instruction` array members,
`#fn:null` nilled markers (`xsi:nil="true"`), `name-format`
(default/lexical/local/eqname), `escape-names` encoding, static
namespace prefix resolution, synthesized attribute prefixes,
`Q{uri}local` names, `attribute-marker` / `content-key` conflict
rules, and `xml` layout parsing. Supporting fixes: QName map values
keep their `\x03Z<lexical>\x1A<canonical>` dual carrier so
`xs:QName('fn:null')` is recognised as the nilled marker; `fn:serialize`
now emits XML markup for real DOM nodes (element/comment/PI/text/
document) instead of their string value; `fn:deep-equal` compares
attributes and elements by expanded name (namespace URI + local) so
prefix differences no longer break equality; `fn:parse-json` maps JSON
`null` to the empty sequence (F&O default); `fn:array:build` added
(F&O 4.0 §15.2.2).

Slice 32 additions (totals 3711 vendored / 3448 adopted / 171
named-excluded / 92 other-skipped / 0 red; `test_qt4` 108/108,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): **F&O 4.0 array utility family**
— the 25 `array/` sets `append`, `build`, `empty`, `filter`, `flatten`,
`fold-left`, `fold-right`, `foot`, `for-each`, `for-each-pair`, `get`,
`head`, `index-of`, `index-where`, `insert-before`, `items`, `join`,
`put`, `remove`, `reverse`, `size`, `split`, `subarray`, `tail`,
`trunk` (325 sets/cases; 321 adopt, 3 spec-gated, 1 named-excluded).
Engine work: (1) **array carrier discipline** — all accessors require
a single array (XPTY0004), preserve sequence-valued / nested array-map
members verbatim, renumber positional keys, check positional bounds
(FOAY0001/FOAY0002), and expose element/comment/PI/document node
members through `\x03P` pointer carriers so node identity survives
append/put/insert-before/join/flatten (insert-before-510/put-010 node
identity) while `array { E }` keeps typed scalar marks and emits real
nodes for element items; `xpath_array_members_of` unescapes nested
aggregate carriers recursively; `fn:deep-equal` compares pointer
carriers by node tree. (2) **F&O 4.0 functions** — `array:empty`,
`array:head`/`foot`/`tail`/`trunk`, `array:items` (member sequence
expansion), `array:split` (singleton-array sequence), `array:reverse`,
`array:insert-before`, `array:index-of` (deep-equal search with
collation, structural markup compare), `array:index-where`
(predicate(value, position), untypedAtomic boolean coercion),
`array:for-each-pair` (arity 0–3 callbacks, member sequences),
`array:flatten` (recursive arrays, maps leave items), plus rewrites of
`array:append`/`get`/`put`/`remove` (multi-position)/`join`/`subarray`/
`for-each`/`filter`/`fold-left`/`fold-right`/`build` (callback arity
coercion 0–2, declared `xs:string` parameter check, position
arguments, callback result sequence encoding). (3) **supporting
fixes** — `array:` prefix resolves keyword signatures (`array:get`
`default :=`, `array:split` `array :=`); `?` lookup on arrays raises
FOAY0001/ XPTY0004 for out-of-range/non-integer keys and callable
arrays check bounds; FLWOR `for`/`let` return preserves array/map
function carriers instead of stringifying; `array { E }` keeps node
items and typed scalar marks; zero-argument atomic constructors apply
to the focus item (`xs:integer()`); `union` keyword parses in XQuery
expressions; `idiv` by zero always raises FOAR0001; `contains`/
`upper-case`/`lower-case` reject non-string atomic arguments in XQuery
spelling; the harness accepts `assert-type array(...)`, `item()*` and
`item()+` probes.

Slice 33 additions (totals 3734 vendored / 3471 adopted / 171
named-excluded / 92 other-skipped / 0 red; `test_qt4` 109/109,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): **`fn/element-to-map-plan`**
(F&O 4.0 §14.6.13) — 23/23 adopted (001–020, 700, 030/031). Engine
work: (1) **plan records** always carry `child` and `type` keys
(absent values are the empty sequence `\x05` carrier) and non-node
arguments raise XPTY0004. (2) **F&O 4.0 functions** — `fn:every` and
`fn:some` (#1 effective-boolean-value over items; #2 predicate
callbacks with arity 0–2, empty-sequence result = false, strict
boolean conversion) and `fn:expanded-QName` (§10.2.4, `Q{uri}local`
including `Q{}local`). (3) **Nested `group by` FLWOR** — a new
`XPATH_OP_GROUP` operator parses and evaluates `for $v in D group by
$k := K, ... return R` inside parenthesized/function-body expressions
(where-before-group supported, loop variable rebinds to the group's
item sequence, typed scalar keys, multi-key grouping, shadow
save/restore). (4) **Supporting fixes** — closure/function-item
argument carriers preserve document nodes via `\x03P` pointers and
synthetic attribute nodes via a self-contained `\x03@` carrier
(decoded into owned synthetic attribute nodes by DYN_CALL, closure,
focus-function and sequence bindings), so `$f($doc)` sees the document
and attribute callbacks keep `local-name`/`name`/`node-name`/
`namespace-uri`/`instance of attribute()`; `castable as xs:numeric`
validates numeric lexicals instead of returning true for every string;
`node-name()` reads synthetic `LeptrisAttributeNode` fields instead of
casting to document `LeptrisAttribute` records (attribute crash).

Slice 34 additions (totals 3800 vendored / 3537 adopted / 171
named-excluded / 92 other-skipped / 0 red; `test_qt4` 111/111,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): **`fn/every` and `fn:some`**
(F&O 4.0 §2.5.4 / §2.5.17) — 33/33 each adopted. Supporting fixes:
`name()`/`local-name()`/`namespace-uri()` enforce the `node()?`
argument type: a non-nodeset atomic argument (including a single
synthetic sequence member bound through a closure parameter) raises
`XPTY0004` instead of returning the empty string; nested `group by`
return-collection preserves synthetic text carrier members using the
internal `LEPTRIS_NODE_TEXT` tag.

Slice 35 additions (totals 3891 vendored / 3628 adopted / 171
named-excluded / 92 other-skipped / 0 red; `test_qt4` 112/112,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): **`array/slice`** (F&O 4.0
§15.2.24) — 91/91 adopted. Added `array:slice` with the shared
`fn:slice` bounds resolver (start/end/step defaults, negative offsets,
direction inference, clamping, no out-of-bounds errors) over array
members, preserving member encodings; integer arguments accept a
single-member array wrapper (array-slice-168..170). `fn:slice` now
shares the extracted bounds resolver.

Slice 36 additions (totals 4044 vendored / 3779 adopted / 171
named-excluded / 94 other-skipped / 0 red; `test_qt4` 123/123,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): small F&O 4.0 fn sets batch —
**`fn/collation-available`** (8/8), **`fn/days-in-month`** (18/18),
**`fn/default-collation`** (7/7), **`fn/duration-to-seconds`** (18/18),
**`fn/expanded-QName`** (9/9), **`fn/false`** (24/24 run; one
`assert-type` case skipped), **`fn/head`** (8/8), **`fn/identity`**
(5/5), **`fn/seconds`** (24/24), **`fn/tail`** (6/6), and
**`fn/true`** (24/24 run; one `assert-type` case skipped). Added
`fn:seconds` (exact decimal lexical → canonical `xs:dayTimeDuration`,
`FOCA0002` on NaN/INF), `fn:duration-to-seconds` (exact decimal
seconds, month-bearing durations rejected `XPTY0004`),
`fn:days-in-month`, and `fn:collation-available` (routed through the
engine's collation URI parser), plus keyword signatures for all four.
Supporting fixes: `fn:head` preserves raw node items (element
identity for `is` and path steps); dateTime/date subtraction yields a
`dayTimeDuration` (`leptris_dt_epoch_seconds` +
`leptris_dur_format_precise`); `fn:sort` accepts the F&O 4.0
`(input, collation?, key?)` argument order alongside the legacy order
and sorts typed numeric keys by value; typed `function() as R` tests
parse and check function arity in `instance of`.

Slice 37 additions (totals 4916 vendored / 4625 adopted / 172
named-excluded / 119 other-skipped / 0 red; `test_qt4` 150/150,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): core F&O function sets batch —
**`fn/default-language`** (4/4 run), **`fn/day-from-date`** (27/27),
**`fn/day-from-dateTime`** (34/34), **`fn/month-from-date`** (27/27),
**`fn/month-from-dateTime`** (34/34), **`fn/year-from-date`**
(29/29), **`fn/year-from-dateTime`** (35/35),
**`fn/hours-from-time`** (27/27), **`fn/minutes-from-time`**
(27/27), **`fn/seconds-from-time`** (28/28),
**`fn/timezone-from-time`** (27/27), **`fn/hours-from-duration`**
(33/33), **`fn/days-from-duration`** (33/33),
**`fn/months-from-duration`** (33/33), **`fn/years-from-duration`**
(33/33), **`fn/seconds-from-duration`** (33/33),
**`fn/minutes-from-duration`** (33/33), **`fn/lower-case`** (28/28),
**`fn/encode-for-uri`** (29/29), **`fn/escape-html-uri`** (34/34),
**`fn/codepoint-equal`** (36/36), **`fn/current-date`** (25/25 run),
**`fn/current-time`** (23/23 run), **`fn/current-dateTime`**
(26/26 run), **`fn/contains-token`** (43/43 run; `fn-contains-token-22`
named-excluded for tuple `!` invocation, 7 `dyn` env skips),
**`fn/ends-with`** (60/60 run; 10 `dyn` env skips), and
**`fn/string-join`** (45/45 run; 3 spec-gated skips). Engine changes:
`fn_date_field` normalizes duration components (`days`/`hours`/
`minutes`/`seconds`/`months`/`years-from-duration` carry rules, exact
fractional seconds; `months-from-duration`/`years-from-duration`
registered) and extracts F&O 4.0 component-empty calendar forms
(`gYear`/`gYearMonth`/`gMonth`/`gMonthDay`/`gDay` and time-only
returning the empty sequence for absent date parts); `xs:date` and
`xs:time` constructors take the date/time part (and timezone) of a
`xs:dateTime`; `time - time` yields a `dayTimeDuration`
(`leptris_time_epoch_seconds`); strict XPath 4.0 string-argument
checks for `encode-for-uri`/`escape-html-uri`/`codepoint-equal`;
`lower-case` applies the Unicode SpecialCasing U+0130 → `i` + U+0307;
empty collation arguments denote the default collation in
`collation_mode_c`; `contains-token` accepts the 3-argument collation
form (HTML ASCII case-insensitive) and keyword signature;
`contains`/`starts-with`/`ends-with` keyword signatures added.

Slice 38 additions (totals 5019 vendored / 4724 adopted / 172
named-excluded / 123 other-skipped / 0 red; `test_qt4` 159/159,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): small `op/` and `prod/` sets
batch — **`op/anyURI-equal`** (22/22), **`op/anyURI-greater-than`**
(10/10), **`op/anyURI-less-than`** (8/8), **`op/string-equal`**
(15/15), **`op/string-greater-than`** (9/9), **`op/string-less-than`**
(10/10), **`prod/KeywordArguments`** (1/1), **`prod/LambdaExpr`**
(8/8), and **`prod/ParenthesizedExpr`** (16/16 run; 4 skipped). These
sets exercise the existing comparison operators, keyword-argument
canonicalisation, XQuery 4.0 lambda expressions, and parenthesized
expressions with no engine changes required.

Slice 39 additions (totals 5059 vendored / 4753 adopted / 179
named-excluded / 127 other-skipped / 0 red; `test_qt4` 160/160,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): **`fn/type-of`** (F&O 4.0
§14.2.15; 29/29 run, 7 named-excluded, 4 schema-environment skips).
Implemented `fn:type-of` returning the inferred item/sequence type
string: `empty-sequence()`, node kinds (`document-node()`,
`element()`, `attribute()`, `text()`, `comment()`,
`processing-instruction()`, `namespace-node()`), map/array/function
types (`map(*)`, `array(*)`, `fn(*)`), atomic types from typed
results/carriers (`xs:integer`/`decimal`/`double`/`float`/`long`/…,
durational/canonical families, QName, untypedAtomic), and homogeneous
`T+` / heterogeneous `(T1|T2)+` sequence classification. Supporting
fixes: `xs_int_bound` constructors stamp their derived atomic type
(`xs:long` etc); `namespace-uri()` returns `xs:anyURI`; `fn:data()`
marks atomized real-node results as `xs:untypedAtomic` in XPath 4.0
mode (preserving schema-aware typed atomization in XSLT/XSD lanes).
Named exclusions: `type-of-008` (`namespace #p {}` constructor),
`type-of-206`/`-208` (labeled record map types), `type-of-207`
(`atomic-type-annotation`), `type-of-209` (`declare record`),
`type-of-220`/`-221` (`jtree`/JNode lookup).

Slice 40 additions (totals 5241 vendored / 4890 adopted / 192
named-excluded / 159 other-skipped / 0 red; `test_qt4` 167/167,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): F&O QName/function sets batch —
**`fn/function-arity`** (23/23), **`fn/parse-QName`** (20/20 run;
`parse-qname-101` `load-xquery-module` and `parse-qname-111` direct-
constructor namespace scoping named-excluded), **`fn/static-base-uri`**
(18/18), **`fn/QName`** (27/27 run; 7 computed-element-with-QName-name
cases named-excluded), **`fn/local-name-from-QName`** (12/12 run),
**`fn/namespace-uri-from-QName`** (12/12 run; 4 direct-constructor
namespace-override `K2-...` cases named-excluded), and
**`fn/prefix-from-QName`** (25/25 run). Engine changes: `fn:parse-QName`
implemented (trimmed NCName / `prefix:local` static resolution /
`Q{uri}local`, `FOCA0002`/`FONS0004`, keyword signature); `fn:QName` /
`xs:QName` validation (strict string arguments, NCName lexical checks,
empty local rejection, prefixed-with-empty-URI `FOCA0002`, keyword
signature); `local-name-from-QName`/`prefix-from-QName`/
`namespace-uri-from-QName` rewritten to evaluate their argument
strictly (empty sequence → empty, non-QName → `XPTY0004`, multiple
items → `XPTY0004`, unresolved prefix → `FONS0004`), reading the
expanded-name canonical carrier instead of the thread-local URI
channel, and `prefix-from-QName` returning the empty sequence when no
prefix exists; `fn:function-arity` validates a single function item
and guards overflow arities (`FOAR0002`), and named function references
validate fixed-arity builtins (`XPST0017`) and canonicalise EQName
function names; the string-class argument predicate accepts
`xs:string`-derived types (`xs:NCName` etc.); harness supports inline
`<namespace>`/`<static-base-uri>` environment declarations as prolog
setters.

Slice 41 additions (totals 5761 vendored / 5405 adopted / 192
named-excluded / 164 other-skipped / 0 red; `test_qt4` 178/178,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): core F&O 4.0 function sets
batch — **`fn/upper-case`** (29/29, full Unicode SpecialCasing
expansions: `ß` → `SS`, ligatures, Greek with ypogegrammeni),
**`op/QName-equal`** (38/38 run; 4 spec-gated), **`prod/OptionDecl`**
(8/8 run; 1 spec-gated), **`fn/empty`** (54/54), **`fn/exists`**
(59/59), **`fn/zero-or-one`** (51/51), **`fn/one-or-more`** (56/56),
**`fn/exactly-one`** (54/54), **`fn/insert-before`** (51/51),
**`fn/translate`** (44/44), **`fn/starts-with`** (71/71). Engine
changes: `fn:upper-case` uses a full SpecialCasing uppercase table
(`unicode_upper_special.inc`, two/three-codepoint expansions);
`fn:translate` validates the XQuery-spelled signature (typed string
arguments, non-empty map/translation strings → `XPTY0004`);
`fn:boolean` raises `FORG0006` for a multi-item atomic sequence
(`cbcl-one-or-more-005`) while a node-first sequence keeps the
node-existence rule — `fn:reverse`/`fn:unordered` now preserve node
identity through pointer carriers (`cbcl-boolean-001`,
`K2-SeqReverseFunc-3`); the unicode-case-insensitive collation key
uses the Final_Sigma-aware lower-casing + canonical decomposition with
marks stripped (`PR3108` `U+0130` ≡ `i`); XPath 4.0 `xs:QName`
comparison against a non-QName raises `XPTY0004` (`K-QNameEQ-5/6`);
`fn:insert-before` keeps typed item carriers through the splice;
XQuery `declare option` prolog declaration (prefix declared or
predeclared, else `XPST0081`).

Slice 42 additions (totals 6259 vendored / 5901 adopted / 194
named-excluded / 164 other-skipped / 0 red; `test_qt4` 186/186,
`test_xpath40` 99/99, `test_xpath` 121/121, `test_xquery` 77/77,
`test_qt3` 62/62, `test_xslt` 246/246): date/time accessors and sum
batch — **`fn/timezone-from-dateTime`** (41/41, including F&O 4.0
component forms `xs:gYear('2024Z')` etc.), **`fn/timezone-from-date`**
(34/34), **`fn/hours-from-dateTime`** (34/34),
**`fn/minutes-from-dateTime`** (34/34),
**`fn/seconds-from-dateTime`** (35/35), **`fn/string-to-codepoints`**
(44/44), **`fn/iri-to-uri`** (46/46 run; `fn-iri-to-uri-18A`
named-excluded: double-escaped `&amp;amp;` in the XQuery string-literal
case versus the literal expected value), **`fn/sum`** (228/228 run;
`fn-sum-19` named-excluded: integer literal beyond 2^53 loses its exact
lexical in sequence materialization). Engine changes: the date-field
extractor returns the empty sequence for time components of types
without a time part (`xs:date`, `gYear`, `gYearMonth`, `gMonth`,
`gMonthDay`, `gDay`); `fn:timezone-from-*` tail-scans `Z`/`±HH:MM` on
component types and propagates argument evaluation errors;
`fn:adjust-*-to-timezone` writes the requested offset on date values
and raises `FODT0003` for out-of-range timezone durations; `fn:sum`
rejects non-numeric items and mixed duration categories with `FORG0006`
in XPath 4.0 mode, and accumulates plain decimals exactly (`0.1 + 0.2
eq 0.3`); `fn:string-to-codepoints`/URI-escape functions enforce the
strict string argument and cardinality (`XPTY0004`).

Slice 43 additions (totals 6971 vendored / 6609 adopted / 197
named-excluded / 165 other-skipped / 0 red; `test_qt4` 190/190):
**`fn/round-half-to-even`** (145/145, strict numeric/precision
argument typing `XPTY0004`, result numeric-subtype preservation for
`xs:decimal`/`xs:double`/`xs:float` inputs including variable-bound
sequence carriers, negative-scale overflow rounding to `0` instead of
`0·INF`), **`fn/error`** (103 run; `K-ErrorFunc-4` is spec-gated to
XPath 2.0/XQuery 1.0; `fn(...)` function-test spelling in sequence
types, non-empty typed function signatures `function(T...) as R`,
function-item arity counting across nested parameter types, and
`function-lookup` arity for `fn:error`), **`fn/count`** (316/316;
lazy arithmetic counting over `a to b` ranges and sequence
constructors so `count(1 to 10000000)` is exact without
materializing past the range cap), and **`fn/boolean`** (144 run;
F&O `FORG0006` for function/map/array items, non-EBV atomic types
(date/time/duration/QName/binary) and multi-item atomic sequences,
plus lone `/` before a sequence comma/rbrace delimiter in the path
parser; `boolean-020`/`-021`/`-023` named-excluded as JNodes/`jtree`
map-as-node path lookup). Engine changes: `fn:count` lazy
`count_add_ast` range/sequence walker; `fn:boolean` EBV type
enforcement; `fn:round-half-to-even` strict args, input-type
preservation from `\x03D`/`\x03O`/`\x03N`/`\x03F` carriers and
infinite-scale negative-precision result; `fn:error` function-lookup
entry; typed function tests in `parse_sequence_type` and nested-arity
counting in `instance of`; lone absolute-path `/` terminators
`TOK_COMMA`/`TOK_RBRACE`.

Slice 44 additions (totals 7192 vendored / 6825 adopted / 198
named-excluded / 169 other-skipped / 0 red; `test_qt4` 196/196):
**`fn/adjust-date-to-timezone`** (40/41 run; `cbcl-adjust-date-to-timezone-004`
named-excluded), **`fn/adjust-time-to-timezone`** (42/42),
**`fn/implicit-timezone`** (25/25; 2 `assert-type` skipped),
**`fn/name`** (36/36), **`fn/resolve-QName`** (32/32), and
**`fn/unordered`** (40/40 run; 3 `assert-permutation` skipped). The
harness's catalog `empty` environment now evaluates with
`LEPTRIS_XQUERY_ASSERT_ABSENT_FOCUS`, which also adopts one additional
`prod/LetClause` case (159/189). Engine changes: `adjust-*-to-timezone`
returns the empty sequence for an empty argument, attaches an explicit
timezone to naive values without shifting, strips the timezone without
shifting when the timezone argument is empty, and raises `FODT0001`
for out-of-range years; `name()` reports a processing-instruction
node's target and raises `XPDY0002` when the context item is absent
(XPath 2.0+); `fn:resolve-QName` returns the empty sequence for an
empty `$qname`, validates the lexical QName (`FOCA0002`) and raises
`FONS0004` for an unbound prefix; `fn:fold-left`/`fn:fold-right`
support arity-0 callbacks.

Slice 45 additions (totals 7365 vendored / 6978 adopted / 204
named-excluded / 183 other-skipped / 0 red; `test_qt4` 204/204):
**`op/bang`** (19/19), **`op/divide-yearMonthDuration-by-yearMonthDuration`**
(25/25, XPath 4.0 Unicode `÷` lexer operator and `FOAR0001` on
division by zero), **`op/subtract-yearMonthDuration-from-dateTime`**
(22/23 run; `cbcl-…-002` named-excluded),
**`op/subtract-dayTimeDuration-from-date`** (23/24 run;
`cbcl-…-002` named-excluded), **`op/add-yearMonthDuration-to-date`**
(27/28 run; `cbcl-…-003` named-excluded; duration-minus-date raises
`XPTY0004`), **`prod/UnorderedExpr`** (16 run; `orderedunorderedexpr-6`
named-excluded; 12 env `partlist` + 2 dependency-gated),
**`fn/environment-variable`** (10/12 run;
`environment-variable-003`/`-004` named-excluded; strict `xs:string`
argument, absent variable returns the empty sequence, harness sets
`QTTEST`/`QTTEST2`/`QTTESTEMPTY`), and
**`fn/available-environment-variables`** (11/11). Engine changes:
Unicode division sign `U+00F7` tokenized as `TOK_DIV`; `yearMonthDuration`
division by zero raises `FOAR0001`; duration minus date/dateTime raises
`XPTY0004`; lone absolute-path `/` terminates before `!`
(`count(/ ! works)`); `fn:environment-variable` validates its string
argument (`XPTY0004`) and yields the empty sequence for an unset
variable.

Slice 46 additions (totals 7550 vendored / 7163 adopted / 204
named-excluded / 183 other-skipped / 0 red; `test_qt4` 224/224): the
F&O 4.0 math function family — **`math/acos`** (9/9),
**`math/asin`** (9/9), **`math/atan`** (9/9), **`math/atan2`**
(10/10), **`math/cos`** (9/9), **`math/cosh`** (9/9), **`math/e`**
(5/5), **`math/exp`** (9/9), **`math/exp10`** (8/8), **`math/log`**
(9/9), **`math/log10`** (9/9), **`math/pi`** (5/5), **`math/pow`**
(34/34), **`math/sin`** (9/9), **`math/sinh`** (9/9), **`math/sqrt`**
(9/9), **`math/tan`** (11/11), **`math/tanh`** (9/9) — and the xs
type-kind sets **`xs/anyAtomicType`** (2/2), **`xs/notation`**
(2/2). Engine changes: `math:sinh`/`math:cosh`/`math:tanh` registered;
`math:pow` returns the empty sequence when either argument is the
empty sequence (XQuery surface); `fn:function-lookup` resolves the
math namespace URI (`{http://www.w3.org/2005/xpath-functions/math}local`
names the `math:` registry family); XPath 4.0 QName literals (`#local`,
`#prefix:local`, `#Q{uri}local`) parsed as a zero-child operator and
evaluated to an `xs:QName` carrying the canonical `{uri}local`
expanded name (`#math:e`).

Slice 47 additions (totals 7782 vendored / 7371 adopted / 204
named-excluded / 207 other-skipped / 0 red; `test_qt4` 230/230): the
xs:hexBinary / xs:base64Binary comparison sets — **`hexBinary-equal`**
(36/37 run), **`hexBinary-less-than`** (31/32), **`hexBinary-greater-than`**
(31/32), **`base64Binary-equal`** (39/53), **`base64Binary-less-than`**
(36/42), **`base64Binary-greater-than`** (35/36); the skipped cases are
dependency-gated (XQ31-only, XP31/XQ31 or pre-4.0-only specs). Engine
changes (PR2168 binary value space): `xs:hexBinary`/`xs:base64Binary`
value comparisons compare by decoded octets, cross-family equality and
ordering allowed, `xs:string` vs binary raises `XPTY0004` and an
`xs:untypedAtomic` operand casts to the binary family of the other
operand (`xs:untypedAtomic()` now carries its atomic type);
constructors canonicalise the binary lexical (upper-case hexBinary) and
cast between the binary families; `fn:deep-equal`, `fn:distinct-values`,
`fn:atomic-equal`, `fn:min`/`fn:max`, `sort()` and `order by` compare
binary values by octets; `instance of xs:hexBinary`/`xs:base64Binary`/
`xs:QName` matches typed scalar results and sequence carriers; the
harness compares an `xs:hexBinary(...)` expected literal
case-insensitively against the canonical upper-case string value.

Slice 48 additions (totals 7905 vendored / 7491 adopted / 207
named-excluded / 207 other-skipped / 0 red; `test_qt4` 234/234):
**`prod/ContextItemExpr`** (45/45), **`prod/IfExpr`** (43/44 run),
**`prod/OrderingModeDecl`** (27/29 run), and
**`prod/CurlyArrayConstructor`** (5/5). Engine changes:
`xs:boolean()` over a single synthetic typed carrier (boolean `t`/`f`
or numeric marks) casts by value instead of node existence (predicates
over boolean sequences); the `if (...) then ... else ...` condition
raises `FORG0006` for atomic types without an effective boolean value
(`if(current-time())`); a second `declare ordering` in one prolog is
rejected as a static error (`XQST0065`, the `declare(::)` spelling is
an empty XQuery comment); `instance of array(T)` tests the array
carrier's members through the XQuery 4.0 type matcher (empty arrays
satisfy any member type vacuously). Named excludes:
`reject-proposed-ternary-operator` (expects a syntax error for the
infix `?? !!` form that `prod/TernaryConditionalExpr` exercises as
valid XPath 4.0 syntax) and `K2-DefaultOrderingProlog-1`/`-2`
(`ordering eq ordering` expects `XPDY0002` from an absent context item;
the harness runs environment-less queries over the scratch `<e/>`
document).

Slice 49 additions (totals 8082 vendored / 7652 adopted / 212
named-excluded / 218 other-skipped / 0 red; `test_qt4` 240/240):
**`prod/ReturnClause`** (21/21; direct element constructors hoist
attribute nodes produced by path steps such as `$folder/@name` into
the start tag instead of serializing them as content), **`prod/OptionDecl.serialization`**
(32/40 run; serialization options in the `output` namespace are
checked at parse time — unknown/forbidden parameters including
`use-character-maps` reject with `XQST0109`, duplicates with
`XQST0110`, and `output` is a predeclared prefix), **`prod/AxisStep.unabbr`**
(25/26 run), **`prod/AxisStep.following`** (25/27 run),
**`prod/AxisStep.preceding-sibling`** (27/29 run) and
**`prod/AxisStep.following-sibling`** (31/34 run). Engine changes:
element constructors pre-evaluate every content item once and hoist
attribute nodes (attribute-axis results as well as attribute
constructors); an axis step applied to an atomic (non-node) context
item raises `XPTY0004` under XPath 4.0 (PR2627 — `(200)/following::*`);
`fn:namespace-uri()` raises `XPDY0002` on an absent 0-arg context and
`XPTY0004` on a synthetic atomic context item; the harness honours
`assert-string-value normalize-space="true"`. Named excludes:
`unabbreviatedSyntax-5` and `K2-following-siblingAxis-6`
(FLWOR-bound `$result` loses node identity, so the assert-wrapped
queries over the bound sequence are false), `K2-followingAxis-4`,
`K2-preceding-siblingAxis-5` and `K2-following-siblingAxis-4`
(`root($i)//count(...)` — the XPath 4.0 axis-step function-call
spelling is not yet parsed); 8 `OptionDecl.serialization` cases use
unsupported serialization assertion kinds and 3 `AxisStep` cases are
dependency-gated (other-skipped).

### P4 (XQuery 4.0) scoping note

The runner already evaluates every case through the XQuery entry
(`leptris_xquery_parse` + `leptris_xquery_eval_params_ex` with
`LEPTRIS_XQUERY_XPATH40`), so XQuery-syntax cases run as soon as they
are vendored (`prod/ForClause.*`, `prod/EnumerationType`, … are XQuery
FLWOR bodies). A P4 slice needs: (a) vendoring the `xquery-4.0/` sets
from the pinned qt4tests commit (plus any `xqur`/module fixture dirs),
(b) runner support for the XQuery-only prologs those bodies carry
(`xquery version "4.0"`, `module namespace`, `import module` — the
prolog splitter currently knows `declare …;` only) and any assertion
kinds they add, (c) engine gaps the cases expose on top of what
slices 1–20 already landed (XPath 4.0 expressions share the same
parser; `declare function` clause chains, direct constructors,
`for member/key-value`, record/enum types and the `fn:` 4.0 function
family are in place). Start with the smallest set at the pin and grow.

### P5 (XSLT 4.0) scoping note

There is no XSLT-4.0 corpus in `test/qt4` and no stylesheet runner
there: `test/xslt` carries the libxslt/XSLT 1.0 lanes only. A P5 slice
needs: (a) a new harness driver (a `qt4`-style `QT4_REPORT` runner or
an extension of the xslt suite runner) that compiles each test's
stylesheet with `leptris_xslt_compile`, applies it to the case's
source document, and compares the serialized result against
`assert-xml` / `assert-string-value` / `assert-eqv` / `<error>`;
(b) vendoring `xslt40-test` (qt4tests `xslt-4.0/` or the xslt40-test
repo) and its `docs/` fixtures + dependency gates; (c) the engine
features the 4.0 drafts add on top of XSLT 3.0 — first establish
coverage of the XSLT 3.0 constructs the 4.0 cases reuse
(`xsl:iterate`/`xsl:break`, `xsl:merge`/`current-merge-group`,
`xsl:map`/`xsl:array`, higher-order `xsl:function` items, variadic
`xsl:next-match` args, `xsl:accept`), then the 4.0-only extensions.
Recommendation: begin with a small XSLT 3.0/4.0 subset at the pin
before the full `xslt40-test` corpus.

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

# XSD 1.1 full-suite dispositions — the 23 contested W3C cases

Issue: leptris/leptris#2614. Status: **all 23 dispositioned** — 0 unexplained.

This file is the disposition ledger for the full W3C XSD 1.1 suite
reading, as distinct from the in-repo manifest lane
(`test/xsd/xsd11-cases/MANIFEST.tsv`, 2211/2211, whose reds are
classified in `test/xsd/xsd11-dispositions/README.md`). The
machine-readable companion of this document is
`test/xsd/xsd11-cases/W3C-FULL-DISPOSITIONS.tsv`; the `MANIFEST.tsv`
header points at both.

## Baseline and provenance

| item | value |
|---|---|
| suite | `w3c/xsdtests` @ `7bc3365c652a322f3d762021b3879eb92dae7e30` |
| ledger | `lutaml-xsd` `baseline/w3c_ledger_11.json` — 26248 / 26271 = 99.91%, generated 2026-12-17, git `44cb253` |
| reading | `W3C_SCHEMA_VERSION=1.1`, all contributors and all testGroup versions (`W3CSuite.measure`) |
| engine measured here | branch `fix/xsd11-dispositions` @ `678a1c34f`, CMake Release static build, utf8proc 2.12.0 (Unicode 18.0.0) |
| measurement API | `leptris_xsd_compile_file` → `leptris_xsd_set_processor_dialect(s, 1)` → `leptris_parse_file` → `leptris_xsd_validate` |
| measured | 2027-01-01 |

The engine verdicts in this document were measured directly against
the 23 disputed cases from the suite checkout with the Release build
above; each matches the ledger's failure entry (i.e. it reproduces
the 23-row failure set). The full 26,271-case run was **not** re-run
in this change (the machine was under load average > 200 and there is
no engine change to re-baseline); the scoreboard numbers in
`docs/MISSION-PLAN.md` / `TODO.ROADMAP.md` therefore remain at the
lutaml-xsd baseline figure until the rake run below is repeated.

### Reproducible commands

Full-suite ledger (in a `lutaml-xsd` checkout with the pinned suite
vendored by `rake conformance:w3c:setup` and the Gemfile.lock-pinned
leptris gem):

```sh
W3C_SCHEMA_VERSION=1.1 W3C_JOBS=8 bundle exec rake conformance:w3c:run
# per-batch JSON lands in tmp/w3c_batch_11/w3c_batch_NNNNN.json
```

The 23 rows here were re-derived deterministically with the engine's
public XSD API (compile each case schema, set the 1.1 processor dial,
validate the case instance, print 1/0) — the same sequence the
in-repo `test/xsd/test_xsd11_conformance.cpp` driver uses.

## Spec basis

Quoted from W3C XML Schema Definition Language (XSD) 1.1 Part 2:
Datatypes (Recommendation 2012-04-05):

- **§G.4.1 Multi-character escapes**: `\d` = `\p{Nd}`; `\D` = `[^\d]`;
  `\w` = `[#x0000-#x10FFFF]-[\p{P}\p{Z}\p{C}]`; `\W` = `[^\w]`.
- **§G.4.2.2 Category escapes**: `\p{X}` is the set of characters
  with General Category `X` (single-letter `L M N P Z S C` are the
  unions of their two-letter properties; `Cs` excluded; `C` includes
  `Cn`). On Unicode versions: "All minimally conforming processors
  must support the character properties defined in the version of
  [Unicode Database] cited in the normative references … or in some
  later version of the Unicode database. Implementors are encouraged
  to support the character properties defined in any later versions.
  When the implementation supports multiple versions of the Unicode
  database, and they differ in salient respects … it is
  implementation-defined which set of property definitions is used
  for any given assessment episode. Note: … a conforming
  implementation might by default use the latest supported version of
  the character properties."
- **§K.1 Normative references [Unicode Database]**: the edition cited
  is Unicode Character Database Revision 3.1.0; "Implementations may
  follow the edition cited and/or any later edition(s); it is
  implementation-defined which."
- **§4.3.4.4 pattern Validation Rules**: a literal in a lexical space
  is pattern-valid iff for each regular expression in {value}, the
  literal is among the set of character sequences denoted by the
  regular expression (anchored full-string match).
- **§3.3.14.2 Lexical Mapping (gMonth)**: `gMonthLexicalRep ::= '--'
  monthFrag timezoneFrag?`, equivalent to
  `--(0[1-9]|1[0-2])(Z|(\+|-)((0[0-9]|1[0-3]):[0-5][0-9]|14:00))?`.
  There are no trailing hyphens. XSD 1.0 Second Edition §3.2.14.1 is
  the same (`--MM`, optional time zone); `--MM--` is the XSD 1.0
  *first* edition spelling, corrected by Erratum E2-12 (the facts are
  recorded in W3C bug 6901).

XSD 1.1 Part 1 anchors named by the `sg-abstract-upa2` testSet:
`sec-cos-nonambig` (Unique Particle Attribution) and
`cos-element-consistent` (Element Declarations Consistent).

## Engine Unicode reading (implementation-defined choice)

The XSD-dialect regex engine (`src/leptris/rng/rng_regex.c`) resolves
category escapes, `\d`/`\D` and `\w`/`\W` from the utf8proc general
category tables. With utf8proc 2.12.0 those tables are **Unicode
18.0.0**, which is the latest database permitted (and encouraged) by
§G.4.2.2 — the reading adopted for this suite. Two deliberate legacy
refinements ride with it:

- U+1369–U+1371 (Ethiopic digits) are pinned as `Nd` for `\d`/`\D`
  (#1936) so the XSD 1.0-cited Unicode 3.1 tables stay honoured for
  those code points (this is why the other bug-13607 version-split
  groups — reS17, reS38, reT17, reT38, reZ004v — match their first
  listed arm and pass the ledger).
- U+1D7CD (`Cn`) and U+1D800 (`So` in Unicode 18, `Cn` in 3.1) are
  not `Nd` in any edition, so `\D` matches them.

The chosen Unicode version is implementation-defined under §G.4.2.2 /
§H.1; the engine's choice is "latest supported database plus the
Ethiopic-digit legacy-`Nd` pins".

## Summary of the 23 dispositions

| class | cases | suite reading | engine | disposition |
|---|---|---|---|---|
| A. regex category escapes (W3C bug 4113, queried) | 18 | invalid | valid | **conforming**; the metadata expectation is erroneous — every value is in the named category in the cited Unicode 3.1.0 database itself and in Unicode 18.0.0 |
| B. regex Unicode-version split (W3C bug 13607, accepted) | 3 | first arm (`Unicode_4.0.0`) | matches the accepted `Unicode_6.0.0` arm | **conforming**; suite-runner reading artifact (`expected_for("1.1")` does not select the `Unicode_*` keyed entries and falls back to the first `<expected>`) |
| C. gMonth lexical `--MM--` (W3C bug 6901, queried/partly accepted) | 1 | invalid | valid | **intentional divergence** (#1936 dual gMonth spelling compatibility superset; strict 1.1 lexical would flip 14 suite rows that expect `--MM--` valid) |
| D. suite-metadata copy-paste bug | 1 | valid | invalid against the href as written (`e1.xml`); valid against the intended `e1bis.xml` | **excluded** with evidence (suite defect; contradictory expectations on the same document) |

No engine code change was required or made: for A the engine already
matches the spec (and the test's own `type='valid'` annotation); for
B it already matches the suite's accepted version-conditional
expectation; for C the divergence is a documented compatibility policy
(§ above) whose strict alternative is a net ledger regression; for D
the suite's metadata is defective, not the engine.

## All 23 cases

`Suite expects` is what the lutaml-xsd 1.1 suite runner compares
against (`expected_for("1.1")` = first `<expected>`); `Suite status`
is the suite metadata at the pinned snapshot. Engine verdicts:
measured; libxml2 2.9.13 (`xmllint --schema`, XSD 1.0); Xerces = JDK
21.0.2 built-in Xerces via JAXP `SchemaFactory` (XSD 1.0).

| # | case (ledger ID) | pattern on value | suite expects | suite status | engine | libxml2 | Xerces | disposition |
|---|---|---|---|---|---|---|---|---|
| 1 | `Regex_w3c/reJ11/reJ11.i` | `\p{Lu}*` on U+0041 U+1D7A8 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 2 | `Regex_w3c/reJ13/reJ13.i` | `\p{Ll}*` on U+0061 U+1D7C9 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 3 | `Regex_w3c/reJ19/reJ19.i` | `\p{Lo}*` on U+05D0 U+2FA1D | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 4 | `Regex_w3c/reJ21/reJ21.i` | `\p{M}*` on U+064B U+1D1AD U+0903 U+1D172 U+0903 U+1D172 U+20DD U+20DD U+20E0 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 5 | `Regex_w3c/reJ23/reJ23.i` | `\p{Mn}*` on U+064B U+1D1AD | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 6 | `Regex_w3c/reJ25/reJ25.i` | `\p{Mc}*` on U+0903 U+1D172 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 7 | `Regex_w3c/reJ29/reJ29.i` | `\p{N}*` on U+FF10 U+1D7FF U+1034A U+1034A U+3025 U+00B2 U+00B2 U+10323 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 8 | `Regex_w3c/reJ31/reJ31.i` | `\p{Nd}*` on U+FF10 U+1D7FF | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 9 | `Regex_w3c/reJ33/reJ33.i` | `\p{Nl}*` on U+1034A U+3025 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 10 | `Regex_w3c/reJ35/reJ35.i` | `\p{No}*` on U+00B2 U+10323 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 11 | `Regex_w3c/reJ61/reJ61.i` | `\p{S}*` on U+2044 U+FFE2 U+20A0 U+20A0 U+FFE6 U+309B U+309B U+FFE3 U+3190 U+3190 U+1D1DD | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 12 | `Regex_w3c/reJ69/reJ69.i` | `\p{So}*` on U+3190 U+1D1DD | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 13 | `Regex_w3c/reJ75/reJ75.i` | `\p{Cf}*` on U+070F U+E0078 | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 14 | `Regex_w3c/reJ77/reJ77.i` | `\p{Co}*` on U+E000 U+100000 U+F0000 U+FFFFD U+10FFFD | invalid | queried, bug 4113 | valid | valid | invalid | A — conforming |
| 15 | `Regex_w3c/reS21/reS21.i` | `\d` on U+1D7CE (Nd) | invalid | queried, bug 4113 | valid | valid | valid | A — conforming |
| 16 | `Regex_w3c/reS42/reS42.i` | `\d` on U+1D7FF (Nd) | invalid | queried, bug 4113 | valid | valid | valid | A — conforming |
| 17 | `Regex_w3c/reT63/reT63.i` | `\D` on U+1D7CD (Cn) | invalid | queried, bug 4113 | valid | valid | valid | A — conforming |
| 18 | `Regex_w3c/reT84/reT84.i` | `\D` on U+1D800 (So) | invalid | queried, bug 4113 | valid | valid | valid | A — conforming |
| 19 | `Regex_w3c/reS51/reS51.i` | `\d` on U+0BE6 (Nd in 6.0+, Cn in 4.0) | invalid (U4 arm) | accepted 2011-10-24, bug 13607; U4: invalid, U6: valid | valid | invalid | invalid | B — conforming (U6 arm) |
| 20 | `Regex_w3c/reT51/reT51.v` | `\D` on U+0BE6 | valid (U4 arm) | accepted 2011-10-24, bug 13607; U4: valid, U6: invalid | invalid | valid | valid | B — conforming (U6 arm) |
| 21 | `Regex_w3c/reU6/reU6.i` | `\w` on U+023F (Ll in 6.0+, Cn in 4.0) | invalid (U4 arm) | accepted 2011-10-24, bug 13607; U4: invalid, U6: valid | valid | valid | valid | B — conforming (U6 arm) |
| 22 | `DataTypes_w3c/gMonth_pattern001_1274/gMonth_pattern001_1274.v` | pattern `--[0-9]{2}--` on `--03--` (xs:gMonth restriction) | invalid | accepted 2012-03-27; prior queried 2009-05-13 bug 6901; prior accepted 2006-07-16 | valid | invalid | valid | C — intentional divergence (#1936) |
| 23 | `substitution-groups/sg-abstract-upa2/e1bis.xml` | instanceTest `e1bis.xml` expected valid, href → `../wgData/sg/e1.xml` | valid | no current/prior; instanceTest `version="1.0"`; group version `"1.0 1.1"` | invalid (href → e1.xml); valid (intended `wgData/sg/e1bis.xml`) | valid on intended e1bis.xml (schema accepted) | schema rejected (cos-element-consistent) | D — excluded (suite metadata bug) |

## Class A — regex category escapes (18 cases, W3C bug 4113)

All 18 carry `<expected validity="invalid"/>` with
`<current status="queried" date="2007-01-26"
bugzilla=".../show_bug.cgi?id=4113"/>` and `<prior status="accepted"
date="2006-07-16"/>`. Bug 4113 (Michael Kay, 2006-12-31, "Microsoft
Regex tests: reJnn.i instance tests") states the defect directly:
"the metadata says the instance is invalid … However, the instance
appears to be valid … comments in the instance document say that the
test is valid … the test hinges on the Unicode character classes
assigned to characters outside the BMP." The instance documents'
`type='valid'` comments confirm the intended verdict. The bug was
never resolved in the suite; status remains ASSIGNED/queried.

Under XSD 1.1 §G.4.1 / §G.4.2.2 each literal is a concatenation of
characters in the named category — the full-string pattern match
(§4.3.4.4) succeeds — so **VALID** is the spec answer. The claim is
not merely a latest-Unicode effect: every one of these code points is
already in the named category in the **cited Unicode 3.1.0 database**
(checked against `UnicodeData-3.1.0.txt`), e.g. U+1D7A8 = Lu,
U+1D7C9 = Ll, U+2FA1D = Lo, U+1D1AD = Mn, U+1D172 = Mc, U+20DD/20E0 =
Me, U+1D7FF = Nd, U+1034A = Nl, U+10323 = No, U+3190 = So, U+E0078 =
Cf, U+100000 = Co. No Unicode edition produces "invalid"; the
metadata expectation is a data defect in the suite.

- Engine: VALID for all 18 (latest Unicode tables, §G.4.2.2).
- libxml2 2.9.13: VALID for all 18.
- Xerces (JDK 21 built-in, XSD 1.0): INVALID for the 14 `\p{…}`
  cases (it does not match supplementary-plane characters in category
  escapes); VALID for reS21, reS42, reT63, reT84.
- Disposition: **conforming**; keep VALID; the suite's queried
  expectation is erroneous.

## Class B — regex Unicode-version split (3 cases, W3C bug 13607)

Bug 13607 ("some regex tests depend on the unicode version used")
was RESOLVED FIXED on 2011-10-24: "made expected results conditional
on Unicode version. Schema for metadata updated to accommodate this."
Each of the three instanceTests now carries two `<expected>` entries
keyed by `version="Unicode_4.0.0"` and `version="Unicode_6.0.0"`:

| case | Unicode_4.0.0 arm | Unicode_6.0.0 arm | engine (Unicode 18) | harness reads |
|---|---|---|---|---|
| reS51.i — `\d` on U+0BE6 | invalid | valid | valid | invalid (first) |
| reT51.v — `\D` on U+0BE6 | valid | invalid | invalid | valid (first) |
| reU6.i — `\w` on U+023F | invalid | valid | valid | invalid (first) |

U+0BE6 (Tamil digit zero) is `Cn` in Unicode 4.0 and `Nd` from 4.1;
U+023F (small letter s with swash tail) is `Cn` in 4.0 and `Ll` from
4.1. The engine's latest-Unicode reading (§G.4.2.2 explicitly permits
and encourages later databases; §K.1 makes the choice
implementation-defined) lands on the `Unicode_6.0.0` arm for all
three. libxml2 and Xerces (XSD 1.0) return the `Unicode_4.0.0` arm
for reS51/reT51 (`\d`/`\D` tables) and `valid` for reU6 (`\w`), the
`Unicode_6.0.0` arm.

The ledger mismatch is a runner-reading artifact, not a conformance
gap: `W3CSuite::Case#expected_for("1.1")` looks up the schema-version
key `"1.1"`, does not find the `Unicode_*` keys, and falls back to the
first `<expected>` (the pre-2011 Unicode 4.0.0 arm). The suite's own
accepted annotation agrees with the engine.

- Disposition: **conforming** — keep engine verdicts; label the three
  rows in the ledger as `regex-unicode-split`, expected under the
  suite's accepted `Unicode_6.0.0` annotation.

## Class C — gMonth `--MM--` lexical (1 case, W3C bug 6901)

Schema `gMonth_pattern001.xsd` restricts `xsd:gMonth` with
`<xsd:pattern value="--[0-9]{2}--"/>`; the instance is
`<foo>--03--</foo>`. The suite's instanceTest expectation is
`invalid`, `<current status="accepted" date="2012-03-27"/>`, after
`<prior status="queried" date="2009-05-13" bugzilla=".../6901"/>`
and `<prior status="accepted" date="2006-07-16"/>`.

Under XSD 1.1 §3.3.14.2 the lexical space of `xsd:gMonth` is `--MM`
(+ optional timezone); `--03--` is not in it, so a strictly conforming
1.1 processor rejects it (and §4.3.4.4's pattern test never gets a
lexical to match). Both XSD 1.0 Second Edition §3.2.14.1 and XSD 1.1
spell it `--MM`; `--MM--` is the XSD 1.0 first-edition form removed by
Erratum E2-12 (bug 6901: "Tests using bogus gMonth format --mm--",
status NEW / `disputedTest`).

The engine accepts **both** spellings as `xsd:gMonth` lexicals by
design (#1936: `--MM` and the first-edition `--MM--`, each with the
optional timezone; pinned in `test/xsd/test_xsd_compile.cpp`
`GMonthSpellingsAndStrictTail`). That is a deliberate compatibility
superset, and it is the lesser ledger cost by a wide margin: of the 22
suite instance tests whose documents use `--MM--`, 14 expect
**valid** (queried under bug 6901, including `gMonth002_2061` for
`--03--` and `gMonth004_2063` for `--05---05:00`) and 8 expect
invalid (6 queried for other facet reasons; accepted:
`gMonth007_2066` — `--15--`, month 15 out of range, engine also
invalid — and this case). A strict 1.1 lexical gate would fix this
one row and break 14 currently passing rows.

- Disposition: **intentional divergence**, recorded in
  `W3C-FULL-DISPOSITIONS.tsv`; engine unchanged (`#1936` policy).

## Class D — suite-metadata bug (`substitution-groups/sg-abstract-upa2/e1bis.xml`)

Evidence from `vendor/xsdtests/wgMeta/substitution-groups.testSet`
(suite @ `7bc3365c652a…`, group `version="1.0 1.1"`):

```xml
<instanceTest name="e1.xml" version="1.0">
  <instanceDocument xlink:href="../wgData/sg/e1.xml"/>
  <expected validity="invalid"/>
</instanceTest>
<instanceTest name="e1bis.xml" version="1.0">
  <instanceDocument xlink:href="../wgData/sg/e1.xml"/>   <!-- copy-paste: should be e1bis.xml -->
  <expected validity="valid"/>
</instanceTest>
```

`wgData/sg/e1bis.xml` exists (`<sg:e1>39</sg:e1>`); the href in the
`e1bis.xml` instanceTest points at `e1.xml` — the same document as the
preceding test, which expects the opposite verdict. The two adjacent
tests therefore contradict each other for any processor: this is a
suite-metadata copy-paste defect, not an engine disagreement.

Engine evidence under the 1.1 processor dial (schema `upa2.xsd`):

| instance | suite expects | engine | libxml2 2.9.13 | Xerces (JDK 21) |
|---|---|---|---|---|
| `e1.xml` (what the `e1bis.xml` href resolves to) | invalid (for e1) / valid (for e1bis) | invalid | invalid | schema rejected |
| `wgData/sg/e1bis.xml` (the intended file) | valid | **valid** | valid | schema rejected |
| `e1token.xml` | invalid | invalid | invalid | schema rejected |
| `e1short.xml` | valid | valid | valid | schema rejected |

The group's `schemaTest` expects `valid` for 1.0 and `invalid` for
1.1; its documentation says "A 1.1 processor must reject the schema;
it violates both UPA and EDC" (references bug 4337, `cos-nonambig`,
`cos-element-consistent`). The JAXP/Xerces validator indeed rejects
`upa2.xsd` with `cos-element-consistent: … Multiple elements with
name 'e1', with different types, appear in the model`; libxml2 accepts
it and renders the 1.0 instance verdicts above. The engine compiles
`upa2.xsd` clean under the 1.1 dial — i.e. it does not enforce the
EDC/UPA conflict for this shape — a schema-compile gap that this
instance-only ledger does not measure (note for a follow-up issue; it
is not one of the 23 rows).

- Disposition: **excluded** — suite-metadata defect (href copy-paste
  bug); the ledger's `excluded` list should carry
  `substitution-groups/sg-abstract-upa2/e1bis.xml` with this note.
  The intended instance validates, so no engine change is warranted
  for the row.

## Ledger maintenance

- `test/xsd/xsd11-cases/MANIFEST.tsv` — 2211 adopted rows unchanged;
  header comment notes the contested cases and points here.
- `test/xsd/xsd11-cases/W3C-FULL-DISPOSITIONS.tsv` — the 23 rows
  above with `case / class / suite_expected / suite_metadata /
  engine_verdict / disposition / spec`.
- When `lutaml-xsd`'s runner fixes `expected_for` to select
  `Unicode_*` keys (class B) and its suite pin or exclusion list
  carries the `e1bis.xml` href bug (class D), the ledger's effective
  failure set is **21 rows: 18 class A + 1 class C**, all documented
  here. The suite's bug 4113 (class A) and bug 6901 (class C) are
  upstream W3C suite-data defects; the engine does not chase them.

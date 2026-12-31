# Memory Safety

libleptris reads untrusted documents by design: memory safety and
predictable resource behaviour on hostile input are core product
properties (see [SECURITY.md](../SECURITY.md) for the reporting process).
This document describes the design, the evidence, the record of
memory-safety findings and how they are handled.

## Design

- **One language, one core.** The engine is C99 (C11 where the standard
  fixes matter), warning-clean under `-Wall -Wextra`, with no GNU
  extensions. The bindings — leptris-ruby (FFI), leptris-py (cffi),
  leptris-ts (WebAssembly) and leptris-rs (system/vendored FFI) — contain
  no parallel parser; every parse, XPath/XSLT evaluation and
  serialization goes through the same public C API (`LEPTRIS_API`).
- **Arena / pool allocation.** Every document owns a pool allocator
  (`src/leptris/memory/pool.c`); nodes and strings are allocated from
  the document and freed in one `leptris_document_free`. There is no
  reference counting and no per-node `free` that a malformed document
  could drive out of step.
- **Compact, bounded nodes.** Elements are 36-byte records with
  compressed offsets; children/sibling/attribute links are pool-relative
  offsets validated against the document's arena before use. Node
  constructors and accessors check indices and null arguments and report
  through `LeptrisStatus`.
- **Hard limits, explicit.** The parser enforces depth and size limits
  and bounds entity expansion; the limits are documented in the public
  headers. Callers can opt into explicit behaviours (recovery mode,
  caller-set limits) but the defaults stay bounded.
- **Zero required dependencies.** The default build links nothing.
  `utf8proc` (`LEPTRIS_ENABLE_UTF8PROC`) and `iconv`
  (`LEPTRIS_ENABLE_ICONV`) are optional compile-time features; the
  serializers, encoders and decoders bound their inputs against the
  destination buffer before writing (fast walkers reserve room for
  every terminator).
- **No shared mutable global state on the hot path.** Per-document
  state lives in the document; process-global caches (XPath AST/bytecode
  caches) are mutex-guarded and safe under concurrent use and Ractors
  (tested by the binding suites).

## Evidence in CI

Every pull request and the nightly schedule run the memory-safety lanes:

| lane | workflow | what it checks |
|---|---|---|
| AddressSanitizer + LeakSanitizer | `.github/workflows/asan.yml` | full ctest suite under ASan/UBSan on Linux; the macOS `leaks` lane runs alongside |
| ThreadSanitizer | `.github/workflows/tsan.yml` | concurrent use under TSan |
| Fuzzing | `.github/workflows/fuzz.yml`, `.github/workflows/fuzz-nightly.yml` | libFuzzer harnesses over the parser, XPath and mutation surfaces; nightly runs with every catch triaged into a regression test |
| Differential oracle vs libxml2 | `.github/workflows/diff-libxml2.yml` | strict/recover parse verdicts, XPath 1.0 results and C14N output compared against libxml2 on a deterministic seed corpus, plus mutation fuzzing |
| Conformance suites | `test.yml` (ctest) | W3C XPath 1.0, libxslt, WHATWG html5lib, XSD 1.1, DTD, RelaxNG, C14N, SAX — hardening changes cannot silently regress semantics |
| Export / ABI checks | `checks.yml`, `dll-export-check.yml` | the public surface stays the checked symbol list |

The build manifest (`build-manifest.json`) and SBOM (`sbom.cdx.json`)
attached to each release record what was built and from which
toolchain/source — see [REPRODUCIBLE-BUILDS.md](REPRODUCIBLE-BUILDS.md).

## Record of memory-safety findings

Memory-safety defects are treated as security-class issues and fixed at
the root cause, with a regression test that reproduces the boundary:

- **leptris/leptris#2601 / PR #2602 (v1.10.32)** — the serializer's
  pretty and compact fast walkers wrote the buffer NUL terminator at
  `buf->data[buf->size]` without reserving room for it when a preceding
  write filled the buffer exactly (a one-byte heap overflow at the text,
  non-element and `done:` terminator sites). Fixed by reserving the
  terminator at every site and growing before the final write;
  boundary regression tests `TerminatorRoomAtElementCapacityBoundary`
  and `TerminatorRoomAtDocumentSeedBoundary` pin the two shapes that
  reached the edge.
- **leptris/leptris#2610** — the HTML-method URI-encoded attribute path
  (`href` / `src` / `name`) reserved `3 * vlen` bytes while emitting
  entities of up to 6 bytes per byte. Fixed by budgeting `6 * vlen`
  (the same as the generic attribute path), with a boundary test.

Both were found by auditing the terminator/escape budget arithmetic of
the fast paths rather than by external exploitation; the ASan lane and
the boundary tests now cover the classes.

## Response plan for a memory-safety report

1. Report via GitHub private vulnerability reporting
   ([SECURITY.md](../SECURITY.md): acknowledge within 24 hours for an
   actively exploited or severe memory-safety issue, triage within 72
   hours).
2. Reproduce under ASan/UBSan with a minimized input; add the input to
   the fuzz corpus and a regression test.
3. Fix the root cause in the engine, run the full sanitizer, fuzz and
   conformance lanes, release a patch, and publish an advisory with the
   fixed version (CVE requested where warranted).
4. Bindings ride the fixed engine through the lockstep patch release.

## Scope and honesty

This is a bounded C99 engine that is memory-safe *by construction and by
continuous testing* — arena ownership, explicit bounds, sanitizers and
fuzzing — not a formally verified or memory-typed implementation. Where
a defect reaches a fast path, the response is the same: root-cause fix,
regression test, patch release, advisory. Third-party code stays out of
the dependency graph by default; the two optional compile-time
components (`utf8proc`, `iconv`) are listed as optional components in
the release SBOM.

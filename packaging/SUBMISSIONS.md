# Packaging channel submissions — prepared drafts (owner-gated)

Gate D6 (#2615): the recipes live in `packaging/` (`README.md` describes
validation and acceptance per channel). **No channel has been submitted
yet — every filing below is a public, owner-approved action.** This file
holds the ready-to-file artifacts and templates so each submission is a
paste-and-send step once the owner picks the channels and the maintainer
of record.

Version in every recipe tracks the released engine tag `vX.Y.Z`
(currently `v1.10.32`).

## Submission tracker

| Channel | Form | Target | Status | Filed | Link |
|---|---|---|---|---|---|
| Homebrew tap | org tap repo `leptris/homebrew-leptris` | `github.com/leptris/homebrew-leptris` | not submitted (owner) | — | — |
| Homebrew core | PR `Formula/l/leptris.rb` | `Homebrew/homebrew-core` | not submitted (owner; notability gate) | — | — |
| Conan Center | PR `recipes/leptris/all/...` | `conan-io/conan-center-index` | not submitted (owner) | — | — |
| Debian | ITP bug (`wnpp`) + RFS | `bugs.debian.org` | not submitted (owner) | — | — |
| vcpkg | port PR / registry issue | `microsoft/vcpkg` | not submitted (owner) | — | — |

## 1. Homebrew

### 1a. Org tap (lowest-friction distribution)

Create `leptris/homebrew-leptris` with the formula at
`Formula/leptris.rb` (copy of `packaging/homebrew/leptris.rb`; bump
`url` + `sha256` together per the formula header). Consumers then run
`brew install leptris/leptris/leptris`. Tap repo needs a README and a
tag/commit; no Homebrew review is involved.

### 1b. homebrew-core PR body (draft)

```
Formula for leptris — a C99 XML 1.0 parser / XPath 1.0 engine with hard
memory bounds.

- Homepage: https://github.com/leptris/leptris
- Source: release tarball https://github.com/leptris/leptris/archive/refs/tags/vX.Y.Z.tar.gz
- License: MIT
- Build: CMake; optional utf8proc (brew) + system libiconv; shared lib + CLI
- Test: brew test passes (parses a document and evaluates XPath via the CLI)
- Livecheck: tags on the GitHub repo
- Conformance/benchmarks: https://www.leptris.org/benchmarks
- All build dependencies are Homebrew formulae (utf8proc); no vendored deps
```

Checklist before filing: `brew install --build-from-source
packaging/homebrew/leptris.rb`, `brew test leptris`, `brew audit
--strict --online packaging/homebrew/leptris.rb`, `brew style`. Core
acceptance includes the notability gate (downloads/user base) — the
formula's `test do` block exercises the CLI parse + xpath path.

## 2. Conan Center (`conan-io/conan-center-index`)

Recipe home: `recipes/leptris/all/` — `conanfile.py` (from
`packaging/conan/conanfile.py`), `conftest.py` (standard CCI python_requires
+ `validate()`), `config.yml`, `test_package/conanfile.py` + `CMakeLists.txt`
(from `packaging/conan/test_package`). The recipe uses `conan.tools` only
and the standard package ID.

PR title: `Add leptris/1.10.32` (or `[leptris] Add new recipe`).
PR body (draft):

```
New recipe: leptris (XSD/XML C99 parser + XPath 1.0 engine).
- License: MIT; sources from the GitHub release tarball (stable URL + sha256)
- Build system: CMake; deps: utf8proc (optional but enabled in CCI), libiconv (system)
- Options: shared, fPIC, with_utf8proc, with_iconv, with_ducet
- test_package: cmake_build, parses a document with leptris_parse_string and checks the result
- Local validation: conan create packaging/conan --build=missing (header + shared)
```

## 3. Debian ITP (wnpp bug template, draft)

```
To: submit@bugs.debian.org
Subject: ITP: leptris -- fast C99 XML 1.0 parser, XPath 1.0 engine and SAX parser

Package: wnpp
Severity: wishlist
X-Debbugs-Cc: <maintainer>@<domain>

* Package name    : leptris
  Version         : 1.10.32
  Upstream Author : Ribose Inc. <...>
* URL             : https://github.com/leptris/leptris
* License         : MIT
  Programming Lang: C
  Description     : fast C99 XML 1.0 parser with an XPath 1.0 engine and SAX feed

 libleptris is a pure-C99 XML 1.0 parser, W3C-conformant XPath 1.0 engine
 and SAX parser with hard memory bounds and no required runtime
 dependencies. The packaging skeleton (debhelper-compat 13, three binary
 packages: libleptris1, libleptris-dev, leptris) is in
 packaging/debian/ of the upstream repository.

 The package would need a sponsor (DM/DD) — see packaging/debian/README.md.
```

Then an RFS (request for sponsorship) once `debuild -us -uc` /
`lintian` / `pbuilder build` are clean.

## 4. vcpkg

`vcpkg.json` is consumable today from the repo root as an overlay port
(`registry` = git tree). For a registry port PR to
`microsoft/vcpkg` (`ports/leptris/`): `vcpkg.json`, `portfile.cmake`
(fetch the release tarball + `vcpkg_cmake_configure`/`install` with
`LEPTRIS_BUILD_CLI=OFF`), `usage` file, and a `vcpkg` version-database
entry on merge. Issue template: `[New Port Request] leptris` with the
description, homepage, license, and the upstream conformance/benchmark
links.

## Owner checklist before any filing

1. Pick the channel(s) and the maintainer identity of record.
2. Bump all recipes to the released tag in one commit (already at
   `v1.10.32`).
3. Run the per-channel validation in `packaging/README.md`.
4. File the submission (tap PR / CCI PR / ITP bug / vcpkg PR) — each is
   a public, owner-approved action; then record the link in the tracker
   table above.

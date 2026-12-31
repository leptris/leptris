# Reproducible Builds, SBOM and Release Evidence

Every `vX.Y.Z` release of libleptris carries machine-checkable evidence
next to the source tarball (see [SUPPORT.md](../SUPPORT.md)):

| asset | produced by | what it proves |
|---|---|---|
| `build-manifest.json` | `.github/workflows/build-manifests.yml` | per-platform artifact SHA-256 hashes, the compiler / CMake / commit / version each artifact was built with |
| `SHA256SUMS-*`, `leptris-pgo-*.tar.gz` | release workflow / `pgo.yml` | checksums for the PGO-trained build artifacts |
| `sbom.cdx.json` | `.github/workflows/sbom.yml` + `.github/scripts/sbom.py` | CycloneDX 1.5 software bill of materials |
| `CHANGELOG.md` notes | release PR | what changed |

## Software bill of materials (`sbom.cdx.json`)

- **Deterministic and offline.** `.github/scripts/sbom.py` reads the
  project version from `CMakeLists.txt`, the licence and description from
  `vcpkg.json`, and the optional compile-time components from the CMake
  options. The UUID serial number is a uuid5 over the canonical BOM body
  and `metadata.timestamp` is `SOURCE_DATE_EPOCH` when set, otherwise the
  commit date of `HEAD` — the same tag always yields a byte-identical
  `sbom.cdx.json`, with no network access.
- **Contents.** The BOM describes `leptris` (type library, licence MIT,
  purl `pkg:github/leptris/leptris@vX.Y.Z`) with **zero required runtime
  dependencies** (`leptris:required-runtime-dependencies = none`). The two
  optional compile-time components are listed with `scope: optional`:
  `utf8proc` (MIT; `LEPTRIS_ENABLE_UTF8PROC`, default ON) and `iconv`
  (LGPL-2.1-or-later; `LEPTRIS_ENABLE_ICONV`, default ON; the platform
  iconv or libiconv via vcpkg). Building with both options `OFF` gives a
  zero-dependency library.
- **Attaching.** `sbom.yml` runs from `release.yml`'s `sbom` job on every
  release, and can be dispatched by hand against any published tag:

      gh workflow run sbom.yml -f tag=v1.10.32

  It validates the document (bomFormat/specVersion/serialNumber/component/
  optional components) and uploads `sbom.cdx.json` to the release
  (`gh release upload --clobber`).
- Generate locally: `python3 .github/scripts/sbom.py --output sbom.cdx.json`.

## Verifying a release build (`scripts/reproduce.sh`)

`build-manifest.json` records, for each platform leg
(`linux-amd64`, `linux-arm64`, `macos-arm64`, `macos-x86_64`,
`windows-amd64`, `amalgamated-linux-amd64`), the artifact hashes and the
toolchain (`compiler`, `cmake`, `commit`, `version`).

```sh
# inspect what a release recorded
scripts/reproduce.sh --tag v1.10.32 --list

# rebuild the host platform leg from the tag and compare hashes
scripts/reproduce.sh --tag v1.10.32

# or verify an existing build
python3 scripts/verify_manifest.py --manifest build-manifest.json \
    --platform linux-amd64 --build-dir build
```

The script downloads `build-manifest.json` from the GitHub release,
clones the tag (or uses `--source DIR`), configures with the exact flags
`build-manifests.yml` uses for the Linux/macOS legs (`-G Ninja`, Release,
CLI/tests OFF, `LEPTRIS_ENABLE_ICONV=OFF`, UTF8PROC default ON, static +
shared ON; the amalgamated leg adds `-DLEPTRIS_AMALGAMATED=ON`), builds,
and runs `scripts/verify_manifest.py`. Exit status 0 means every
recorded artifact for the platform matched byte-for-byte.

### Honest limits

- **Toolchain identity.** Byte-for-byte equality holds when the local
  compiler and CMake match the values recorded in the manifest entry.
  The script prints both the recorded and the local toolchain lines;
  `verify_manifest.py` lists every artifact whose hash differs (a
  different compiler, CMake, or C runtime produces correct artifacts
  with different bytes — that is a toolchain delta, not a failed build).
- **Coverage of this script.** It builds the Linux and macOS native legs
  and the amalgamated Linux leg. The `windows-amd64` (MSVC) leg uses the
  `/Zi /DEBUG` Release flags documented in
  `.github/workflows/build-manifests.yml`; build it on Windows and run
  `scripts/verify_manifest.py` directly.
- **PGO artifacts.** The `leptris-pgo-*.tar.gz` tarballs are covered by
  `SHA256SUMS-*`, not by the unprofiled `build-manifest.json` hash set;
  profile-guided builds are training-data dependent and are expected to
  differ across compilers and training runs.
- **Not yet in place:** SLSA-style build provenance attestations
  (GitHub artifact attestations) are a planned follow-up; the build
  manifest and SBOM above are the current evidence set.

## Reproducing a manifest locally (CI parity)

The `build-manifests.yml` workflow builds every leg from the tag and
attaches the merged manifest. A local rebuild against the same runner
image and toolchain is the supported way to confirm a release
artifact's hash; `scripts/verify_manifest.py` is the same checker used
for that comparison and is kept byte-identical to the workflow's
artifact matcher (`ARTIFACT_RE`).

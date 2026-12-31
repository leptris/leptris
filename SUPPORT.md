# Support Policy

This document describes how long libleptris releases are supported, how
security fixes are delivered, and where to get help. It applies to the
C library (`libleptris`), the public C API, and the `leptris` CLI. The
lockstep bindings — `leptris-ruby`, `leptris-py`, `leptris-ts`,
`leptris-rs` — pin the engine by version and follow the same policy.

## Supported versions

| Line / release | Status | Security updates |
|---|---|---|
| `1.x` — latest patch (e.g. the newest `v1.10.z`) | **Current** | until at least **5 years** from the release date of the first release of the line, while it remains the current line |
| older patches of `1.x` | Superseded | no — upgrade to the latest patch |
| anything older than the current line | End of life | no — upgrade to the current line |

The engine is developed on a **patch-only** line: fixes ship as patch
releases (`X.Y.Z → X.Y.Z+1`), there are no scheduled minor or major
churn releases, and security fixes are never held for a feature release.
The current line is `1.x`; its releases are listed in
[CHANGELOG.md](CHANGELOG.md) and at
https://github.com/leptris/leptris/releases.

### Support window and security updates

- **Support period: at least 5 years** from the date each release line
  is first released (EU Cyber Resilience Act, Reg. (EU) 2024/2847,
  support-period expectation), and we intend to provide security
  updates for **up to 10 years where feasible**.
- **Security fixes** land on the latest patch of the current line and
  are released through the normal release workflow (see
  [SECURITY.md](SECURITY.md) for the vulnerability-reporting process and
  response targets).
- A fix is delivered to a binding when the binding release that carries
  the fixed engine is published (the lockstep rule); the binding
  repositories list their own release cadence.
- **End-of-life notice:** a release line is marked end-of-life in this
  file and in CHANGELOG.md when it stops receiving security updates;
  we aim to give at least one release cycle of notice before that.

## Release contents

Every `vX.Y.Z` release on GitHub ships:

- the source tarball and compiled artifacts built from the tag,
- `CHANGELOG.md` notes for the line,
- `build-manifest.json` — per-platform artifact SHA-256 hashes,
  toolchain versions and the commit the tag points at,
- `SHA256SUMS-*` and the PGO build tarballs (`leptris-pgo-*.tar.gz`),
- `sbom.cdx.json` — the CycloneDX 1.5 software bill of materials
  (generated offline by `.github/scripts/sbom.py`).

See [docs/REPRODUCIBLE-BUILDS.md](docs/REPRODUCIBLE-BUILDS.md) for how
to verify a local build against the release manifest.

## Getting help

- **Bug reports and feature requests:** open an issue at
  https://github.com/leptris/leptris/issues (include version, platform,
  compiler and a minimal reproducer).
- **Security vulnerabilities:** do **not** open a public issue — use
  GitHub private vulnerability reporting, as described in
  [SECURITY.md](SECURITY.md).
- **Bindings:** file issues in the binding repository
  (`leptris-ruby`, `leptris-py`, `leptris-ts`, `leptris-rs`) and
  include both the binding version and the engine version it pins.

## Scope of support

Support covers the documented public C API, the CLI, the build system
(CMake ≥ 3.20), and the published packages. Out of scope: private or
patched engine binaries, builds with sanitizers or assertions disabled,
and third-party dependencies of the language bindings (unless the
engine's handling of their output is unsafe — see
[SECURITY.md](SECURITY.md)).

## Related documents

- [SECURITY.md](SECURITY.md) — reporting, response targets, hardening.
- [docs/MEMORY-SAFETY.md](docs/MEMORY-SAFETY.md) — memory-safety design
  and evidence.
- [docs/REPRODUCIBLE-BUILDS.md](docs/REPRODUCIBLE-BUILDS.md) — build
  manifests, SBOM and reproduction.

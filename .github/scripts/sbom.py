#!/usr/bin/env python3
"""Generate the CycloneDX 1.5 SBOM for a libleptris release.

Deterministic and offline: the version comes from CMakeLists.txt, the
licence and description from vcpkg.json, and the optional compile-time
components from the CMake options. Nothing is fetched over the network.

- The serial number is a uuid5 derived from the canonical BOM body, so
  the same inputs always produce the same document.
- The timestamp is SOURCE_DATE_EPOCH when set; otherwise the commit date
  of HEAD (`git log -1 --format=%cT`); otherwise the epoch. A rebuild of
  the same commit therefore yields a byte-identical sbom.cdx.json.

Usage:
    python3 .github/scripts/sbom.py [--root DIR] [--output sbom.cdx.json]
                                    [--tag vX.Y.Z] [--timestamp ISO8601]

The production SBOM is attached to each GitHub release next to
build-manifest.json and SHA256SUMS-* by .github/workflows/sbom.yml.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import re
import subprocess
import sys
import uuid
from pathlib import Path

SPEC_VERSION = "1.5"
REPO_URL = "https://github.com/leptris/leptris"
SITE_URL = "https://www.leptris.org"
TOOL_NAME = "leptris-sbom"
TOOL_VERSION = "1"

# Optional compile-time components (CMake options in CMakeLists.txt).
# Neither is a required runtime dependency: the default build with both
# options OFF has zero dependencies.
OPTIONAL_COMPONENTS = [
    {
        "bom-ref": "pkg:vcpkg/utf8proc",
        "type": "library",
        "scope": "optional",
        "name": "utf8proc",
        "description": (
            "Optional Unicode support (CMake option "
            "LEPTRIS_ENABLE_UTF8PROC, default ON); vcpkg dependency, "
            "compile-time linked."
        ),
        "licenses": [{"license": {"id": "MIT"}}],
        "externalReferences": [
            {"type": "vcs", "url": "https://github.com/JuliaStrings/utf8proc"},
        ],
        "properties": [
            {"name": "leptris:cmake-option", "value": "LEPTRIS_ENABLE_UTF8PROC"},
            {"name": "leptris:vcpkg-dependency", "value": "utf8proc"},
        ],
    },
    {
        "bom-ref": "pkg:generic/iconv",
        "type": "library",
        "scope": "optional",
        "name": "iconv",
        "description": (
            "Optional encoding conversion (CMake option "
            "LEPTRIS_ENABLE_ICONV, default ON); resolves to the platform "
            "iconv (glibc on Linux, libiconv via vcpkg on non-Apple "
            "platforms), compile-time linked."
        ),
        "licenses": [{"license": {"id": "LGPL-2.1-or-later"}}],
        "properties": [
            {"name": "leptris:cmake-option", "value": "LEPTRIS_ENABLE_ICONV"},
            {"name": "leptris:provided-by", "value": "platform C library or libiconv"},
        ],
    },
]


def _read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def read_version(root: Path) -> str:
    cm = _read_text(root / "CMakeLists.txt")
    m = re.search(
        r"project\(\s*leptris\b[^)]*?\bVERSION\s+(\d+\.\d+\.\d+)",
        cm,
        re.DOTALL,
    )
    if m:
        return m.group(1)
    vcpkg = json.loads(_read_text(root / "vcpkg.json"))
    version = vcpkg.get("version")
    if isinstance(version, str) and version:
        return version
    raise SystemExit("sbom: cannot find the project version in CMakeLists.txt or vcpkg.json")


def read_metadata(root: Path) -> tuple[str, str]:
    vcpkg_path = root / "vcpkg.json"
    licence = "MIT"
    description = "High-performance XML parser and XPath 1.0 engine in C (libleptris)"
    if vcpkg_path.is_file():
        vcpkg = json.loads(_read_text(vcpkg_path))
        if isinstance(vcpkg.get("license"), str) and vcpkg["license"]:
            licence = vcpkg["license"]
        if isinstance(vcpkg.get("description"), str) and vcpkg["description"]:
            description = vcpkg["description"]
    return licence, description


def git_commit(root: Path) -> str | None:
    try:
        out = subprocess.run(
            ["git", "-C", str(root), "rev-parse", "HEAD"],
            capture_output=True, text=True, check=True, timeout=20,
        ).stdout.strip()
        return out or None
    except Exception:
        return None


def resolve_timestamp(root: Path, override: str | None) -> str:
    if override:
        return override
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    if epoch:
        dt = datetime.datetime.fromtimestamp(int(epoch), datetime.timezone.utc)
        return dt.strftime("%Y-%m-%dT%H:%M:%SZ")
    try:
        out = subprocess.run(
            ["git", "-C", str(root), "log", "-1", "--format=%cI"],
            capture_output=True, text=True, check=True, timeout=20,
        ).stdout.strip()
        if out:
            dt = datetime.datetime.fromisoformat(out)
            if dt.tzinfo is not None:
                dt = dt.astimezone(datetime.timezone.utc)
            return dt.strftime("%Y-%m-%dT%H:%M:%SZ")
    except Exception:
        pass
    return "1970-01-01T00:00:00Z"


def build_bom(root: Path, tag: str | None, timestamp: str | None) -> dict:
    version = read_version(root)
    release_tag = tag or f"v{version}"
    licence, description = read_metadata(root)
    commit = git_commit(root)
    ts = resolve_timestamp(root, timestamp)

    purl = f"pkg:github/leptris/leptris@{release_tag}"
    component_props = [
        {"name": "leptris:required-runtime-dependencies", "value": "none"},
        {
            "name": "leptris:optional-compile-time-features",
            "value": (
                "LEPTRIS_ENABLE_UTF8PROC=ON (default), "
                "LEPTRIS_ENABLE_ICONV=ON (default); OFF for both yields "
                "a zero-dependency build"
            ),
        },
        {
            "name": "leptris:build-manifest",
            "value": f"{REPO_URL}/releases/download/{release_tag}/build-manifest.json",
        },
    ]
    if commit:
        component_props.append({"name": "leptris:build-commit", "value": commit})

    bom = {
        "bomFormat": "CycloneDX",
        "specVersion": SPEC_VERSION,
        "version": 1,
        "metadata": {
            "timestamp": ts,
            "tools": {
                "components": [
                    {
                        "type": "application",
                        "name": TOOL_NAME,
                        "version": TOOL_VERSION,
                    }
                ]
            },
            "component": {
                "type": "library",
                "bom-ref": purl,
                "group": "leptris",
                "name": "leptris",
                "version": version,
                "description": description,
                "licenses": [{"license": {"id": licence}}],
                "purl": purl,
                "externalReferences": [
                    {"type": "website", "url": SITE_URL},
                    {"type": "vcs", "url": REPO_URL},
                    {
                        "type": "distribution",
                        "url": f"{REPO_URL}/releases/tag/{release_tag}",
                    },
                    {
                        "type": "issue-tracker",
                        "url": f"{REPO_URL}/issues",
                    },
                ],
                "properties": component_props,
            },
        },
        "components": OPTIONAL_COMPONENTS,
        "dependencies": [
            # Zero required runtime dependencies: the optional components
            # above are compile-time features and are not listed here.
            {"ref": purl, "dependsOn": []},
        ],
    }

    canonical = json.dumps(bom, sort_keys=True, separators=(",", ":")).encode("utf-8")
    digest = hashlib.sha256(canonical).hexdigest()
    serial = uuid.uuid5(uuid.NAMESPACE_URL, f"{REPO_URL}/sbom/{release_tag}/{digest}")
    bom["serialNumber"] = f"urn:uuid:{serial}"
    return bom


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument(
        "--root",
        default=str(Path(__file__).resolve().parents[2]),
        help="repository root (default: two levels above this script)",
    )
    ap.add_argument(
        "--output",
        default="sbom.cdx.json",
        help="output path (default: sbom.cdx.json in the current directory)",
    )
    ap.add_argument("--tag", default=None, help="release tag (default: v<version>)")
    ap.add_argument(
        "--timestamp",
        default=None,
        help="metadata.timestamp override (ISO 8601 UTC); default SOURCE_DATE_EPOCH / commit date",
    )
    args = ap.parse_args(argv)

    root = Path(args.root).resolve()
    bom = build_bom(root, args.tag, args.timestamp)

    out = Path(args.output)
    out.write_text(json.dumps(bom, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"wrote {out} (CycloneDX {bom['specVersion']}, leptris {bom['metadata']['component']['version']}, "
          f"{len(bom['components'])} optional component(s))")
    return 0


if __name__ == "__main__":
    sys.exit(main())

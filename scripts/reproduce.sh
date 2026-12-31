#!/usr/bin/env bash
# scripts/reproduce.sh — rebuild a release from its tag and verify the
# produced artifacts against the release's build-manifest.json.
#
# Usage:
#   scripts/reproduce.sh [--tag vX.Y.Z] [--platform PLATFORM]
#                        [--source DIR] [--work DIR] [--list]
#
# Options:
#   --tag TAG        release tag to reproduce (default: latest GitHub release)
#   --platform P     manifest platform key: linux-amd64 | linux-arm64 |
#                    macos-arm64 | macos-x86_64 | amalgamated-linux-amd64
#                    (default: detected from uname on this host)
#   --source DIR     existing checkout already at the tag (default: shallow
#                    clone of the tag into the work dir)
#   --work DIR       scratch dir for the manifest download (default: mktemp -d)
#   --list           download the manifest only and print its platforms
#
# Environment: REPO=owner/name (default leptris/leptris), GITHUB_TOKEN
# (optional, for gh / the GitHub API).
#
# Exit status: 0 = every manifest artifact for the platform matched the local
# build byte-for-byte; 1 = mismatch/missing artifact or setup failure.
#
# HONEST LIMITS (see docs/REPRODUCIBLE-BUILDS.md):
#   * Byte identity needs the same compiler and CMake as the manifest entry
#     records (`compiler`, `cmake`). A different toolchain builds correct
#     artifacts whose hashes differ — verify_manifest.py prints the delta.
#   * This script builds the Linux/macOS legs exactly as
#     .github/workflows/build-manifests.yml configures them (Ninja, Release,
#     CLI/tests OFF, ICONV OFF, UTF8PROC default ON, static + shared ON; the
#     amalgamated Linux leg adds -DLEPTRIS_AMALGAMATED=ON).
#   * The Windows MSVC leg is not built by this bash script; use
#     scripts/verify_manifest.py directly on a Windows build configured with
#     the flags in .github/workflows/build-manifests.yml.

set -euo pipefail

REPO="${REPO:-leptris/leptris}"
TAG=""
PLATFORM=""
SRC="${SOURCE_DIR:-}"
WORK=""
LIST=0

usage() {
    sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --tag) TAG="${2:?--tag needs a value}"; shift 2 ;;
        --platform) PLATFORM="${2:?--platform needs a value}"; shift 2 ;;
        --source) SRC="${2:?--source needs a value}"; shift 2 ;;
        --work) WORK="${2:?--work needs a value}"; shift 2 ;;
        --list) LIST=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "reproduce.sh: unknown argument: $1 (try --help)" >&2; exit 2 ;;
    esac
done

if [ -z "$PLATFORM" ]; then
    os="$(uname -s)"
    arch="$(uname -m)"
    case "$os:$arch" in
        Linux:x86_64)   PLATFORM="linux-amd64" ;;
        Linux:aarch64|Linux:arm64) PLATFORM="linux-arm64" ;;
        Darwin:arm64)   PLATFORM="macos-arm64" ;;
        Darwin:x86_64)  PLATFORM="macos-x86_64" ;;
        *) echo "reproduce.sh: cannot detect a manifest platform for $os/$arch; pass --platform" >&2; exit 2 ;;
    esac
fi
case "$PLATFORM" in
    linux-amd64|linux-arm64|macos-arm64|macos-x86_64|amalgamated-linux-amd64) ;;
    windows-amd64)
        echo "reproduce.sh: the windows-amd64 (MSVC) leg is built on Windows; run verify_manifest.py directly (docs/REPRODUCIBLE-BUILDS.md)" >&2
        exit 2 ;;
    *) echo "reproduce.sh: unknown platform: $PLATFORM" >&2; exit 2 ;;
esac

if [ -z "$WORK" ]; then
    WORK="$(mktemp -d "${TMPDIR:-/tmp}/leptris-reproduce.XXXXXX")"
    CLEAN_WORK=1
else
    mkdir -p "$WORK"
    CLEAN_WORK=0
fi
cleanup() {
    if [ "${CLEAN_WORK:-0}" = "1" ] && [ "${KEEP_WORK:-0}" != "1" ]; then
        rm -rf "$WORK"
    fi
}
trap cleanup EXIT

# ── 1. Resolve the tag and download build-manifest.json ────────────────────
if [ -z "$TAG" ]; then
    if command -v gh >/dev/null 2>&1; then
        TAG="$(gh api "repos/${REPO}/releases/latest" --jq .tag_name)"
    else
        echo "reproduce.sh: no --tag given and gh is not installed; pass --tag vX.Y.Z" >&2
        exit 2
    fi
fi
echo "== reproduce: ${REPO} ${TAG} (${PLATFORM})"

manifest="${WORK}/build-manifest.json"
if command -v gh >/dev/null 2>&1; then
    gh release download "$TAG" -R "$REPO" -p build-manifest.json -D "$WORK" --clobber
else
    curl -fsSL "https://github.com/${REPO}/releases/download/${TAG}/build-manifest.json" \
        -o "$manifest"
fi
[ -s "$manifest" ] || { echo "reproduce.sh: build-manifest.json not found for ${TAG}" >&2; exit 1; }

if [ "$LIST" = "1" ]; then
    echo "== manifest platforms for ${TAG}:"
    python3 - "$manifest" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
print("schema:", m.get("schema"), "tag:", m.get("tag"))
for p, e in sorted(m["platforms"].items()):
    print(" ", p, "| leg:", e.get("leg"), "| compiler:", e.get("compiler"),
          "| cmake:", e.get("cmake"))
PY
    exit 0
fi

# ── 2. Source at the tag ────────────────────────────────────────────────────
if [ -z "$SRC" ]; then
    SRC="${WORK}/src"
    echo "== cloning ${REPO} at ${TAG} into ${SRC}"
    git clone --quiet --depth 1 --branch "$TAG" "https://github.com/${REPO}.git" "$SRC"
fi
[ -f "$SRC/CMakeLists.txt" ] || { echo "reproduce.sh: ${SRC} does not look like a leptris checkout" >&2; exit 1; }

# ── 3. Record both toolchains so mismatches are attributable ───────────────
echo "== recorded by the release manifest (${PLATFORM}):"
python3 - "$manifest" "$PLATFORM" <<'PY'
import json, sys
m = json.load(open(sys.argv[1]))
e = m["platforms"].get(sys.argv[2])
if e is None:
    print("  (platform missing from manifest; available:",
          ", ".join(sorted(m["platforms"])), ")")
    sys.exit(1)
print("  compiler:", e.get("compiler"))
print("  cmake   :", e.get("cmake"))
print("  commit  :", e.get("commit"))
print("  version :", e.get("version"))
PY
echo "== local toolchain:"
echo "  compiler: $( (cc --version 2>/dev/null || true) | head -1)"
echo "  cmake   : $(cmake --version | head -1)"
echo "  commit  : $(git -C "$SRC" rev-parse HEAD 2>/dev/null || echo unknown)"

# ── 4. Configure + build with the manifest legs' flags ──────────────────────
BUILD="${REPRO_BUILD_DIR:-${SRC}/build-reproduce}"
AMALG_FLAG=""
if [ "$PLATFORM" = "amalgamated-linux-amd64" ]; then
    AMALG_FLAG="-DLEPTRIS_AMALGAMATED=ON"
fi
if ! command -v ninja >/dev/null 2>&1; then
    echo "reproduce.sh: ninja is required (the release manifest legs use -G Ninja)" >&2
    exit 2
fi
cmake -S "$SRC" -B "$BUILD" -G Ninja \
    -DLEPTRIS_BUILD_CLI=OFF \
    -DBUILD_TESTING=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DLEPTRIS_ENABLE_ICONV=OFF \
    -DLEPTRIS_BUILD_STATIC=ON \
    -DLEPTRIS_BUILD_SHARED=ON \
    $AMALG_FLAG
cmake --build "$BUILD" --config Release

# ── 5. Verify against the manifest ──────────────────────────────────────────
echo "== verifying ${PLATFORM} artifacts against build-manifest.json"
python3 "$SRC/scripts/verify_manifest.py" \
    --manifest "$manifest" \
    --platform "$PLATFORM" \
    --build-dir "$BUILD"

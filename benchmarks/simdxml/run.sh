#!/usr/bin/env bash
# run.sh — the simdxml-lane harness runner (perf: beat simdxml).
#
# Generates the simdxml-shaped fixtures (gen_shapes.py) and runs
# bench_simdxml (parse-only and end-to-end query timings) over them,
# optionally with the CLI end-to-end comparison (bench_cli.py) against
# sxq / pugixml-xpath / xmllint.
#
#   ./run.sh [--data DIR] [--rounds N] [--no-gen] [--parse] [--query] [--out FILE]
#
# Environment overrides:
#   BENCH_BIN        build/benchmarks/simdxml/bench_simdxml
#   SIMDXML_INPROC   optional: simdxml in-process timer (same protocol), rows merged
#   LEPTRIS_CLI      build/cli/leptris          (--cli comparisons)
#   SXQ              simdxml's sxq binary       (--cli comparisons)
#   PUGIXML_XPATH    simdxml's pugixml-xpath shim
#   XMLLINT          xmllint (default /usr/bin/xmllint)
#   PUBMED_XML       optional real PubMed baseline file (e.g. pubmed26n0001.xml)
#   DBLP_XML         optional real DBLP xml file
set -euo pipefail

# Wall-clock timeboxes (seconds): TIMEBOUND caps each bench_simdxml run via
# its own --timebox; CLI_TIMEOUT caps every bench_cli.py subprocess run; and
# tb() wraps external commands (simdxml timer) so nothing can hang for hours.
TIMEBOUND="${TIMEBOUND:-180}"
CLI_TIMEOUT="${CLI_TIMEOUT:-60}"
tb() {
    local secs="$1"; shift
    if command -v gtimeout >/dev/null 2>&1; then
        gtimeout "$secs" "$@"
    else
        python3 -c 'import subprocess,sys
try:
    subprocess.run(sys.argv[2:], timeout=float(sys.argv[1]))
except subprocess.TimeoutExpired:
    print("timebox: killed %s after %ss" % (sys.argv[2], sys.argv[1]), file=sys.stderr)
' "$secs" "$@"
    fi
}

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BENCH_BIN="${BENCH_BIN:-$ROOT/build/benchmarks/simdxml/bench_simdxml}"
# Fixtures live under build/ (gitignored): large files never enter git.
DATA="$ROOT/build/simdxml-bench-data"
ROUNDS=5
DO_GEN=1
DO_PARSE=1
DO_QUERY=1
DO_CLI=0
OUT=""

while [ $# -gt 0 ]; do
    case "$1" in
        --data) DATA="$2"; shift 2 ;;
        --rounds) ROUNDS="$2"; shift 2 ;;
        --no-gen) DO_GEN=0; shift ;;
        --parse) DO_QUERY=0; DO_CLI=0; shift ;;
        --query) DO_PARSE=0; shift ;;
        --cli) DO_CLI=1; shift ;;
        --out) OUT="$2"; shift 2 ;;
        *) echo "unknown arg: $1" >&2; exit 2 ;;
    esac
done

[ -x "$BENCH_BIN" ] || { echo "bench_simdxml not built: $BENCH_BIN" >&2; exit 1; }

if [ "$DO_GEN" = 1 ]; then
    python3 "$HERE/gen_shapes.py" "$DATA"
fi

emit() {
    if [ -n "$OUT" ]; then tee -a "$OUT"; else cat; fi
}

# shape | query expression (the simdxml op for that shape)
SHAPES=(
    "tiger_69kb.svg|"
    "patent_1mb.xml|//claim"
    "attrheavy_1mb.xml|//record"
    "attrheavy_10mb.xml|//record"
    "textheavy_1mb.xml|//p"
    "pubmed_like_195mb.xml|//MeshHeading"
    "dblp_like_256mb.xml|//article"
)

if [ "$DO_PARSE" = 1 ]; then
    for entry in "${SHAPES[@]}"; do
        name="${entry%%|*}"
        f="$DATA/$name"
        [ -f "$f" ] || continue
        "$BENCH_BIN" parse "$f" --label "${name%.*}" --rounds "$ROUNDS" --timebox "$TIMEBOUND" | emit
        if [ -n "${SIMDXML_INPROC:-}" ] && [ -x "$SIMDXML_INPROC" ]; then
            tb "$TIMEBOUND" "$SIMDXML_INPROC" parse "$f" --rounds "$ROUNDS" | emit
        fi
    done
fi

if [ "$DO_QUERY" = 1 ]; then
    for entry in "${SHAPES[@]}"; do
        name="${entry%%|*}"
        expr="${entry#*|}"
        [ -n "$expr" ] || continue
        f="$DATA/$name"
        [ -f "$f" ] || continue
        "$BENCH_BIN" query "$f" "$expr" --label "${name%.*}" --rounds "$ROUNDS" --timebox "$TIMEBOUND" | emit
        if [ -n "${SIMDXML_INPROC:-}" ] && [ -x "$SIMDXML_INPROC" ]; then
            tb "$TIMEBOUND" "$SIMDXML_INPROC" query "$f" "$expr" --rounds "$ROUNDS" | emit
        fi
    done
fi

# Optional real-corpus rows (the actual simdxml benchmark files).
if [ "$DO_PARSE" = 1 ] && [ -n "${PUBMED_XML:-}" ] && [ -f "${PUBMED_XML:-}" ]; then
    "$BENCH_BIN" parse "$PUBMED_XML" --label pubmed_real_195mb --rounds "$ROUNDS" --timebox "$TIMEBOUND" | emit
    [ -n "${SIMDXML_INPROC:-}" ] && tb "$TIMEBOUND" "$SIMDXML_INPROC" parse "$PUBMED_XML" --rounds "$ROUNDS" | emit
fi
if [ "$DO_QUERY" = 1 ] && [ -n "${PUBMED_XML:-}" ] && [ -f "${PUBMED_XML:-}" ]; then
    for expr in '//MeshHeading' 'count(//MeshHeading)' "contains(string(//MeshHeading[1]), 'x')"; do
        "$BENCH_BIN" query "$PUBMED_XML" "$expr" --label pubmed_real_195mb --rounds "$ROUNDS" --timebox "$TIMEBOUND" | emit
        if [ -n "${SIMDXML_INPROC:-}" ] && [ -x "$SIMDXML_INPROC" ]; then
            tb "$TIMEBOUND" "$SIMDXML_INPROC" query "$PUBMED_XML" "$expr" --rounds "$ROUNDS" | emit
        fi
    done
fi
if [ "$DO_PARSE" = 1 ] && [ -n "${DBLP_XML:-}" ] && [ -f "${DBLP_XML:-}" ]; then
    "$BENCH_BIN" parse "$DBLP_XML" --label dblp_real --rounds "$ROUNDS" --timebox "$TIMEBOUND" | emit
    [ -n "${SIMDXML_INPROC:-}" ] && tb "$TIMEBOUND" "$SIMDXML_INPROC" parse "$DBLP_XML" --rounds "$ROUNDS" | emit
fi
if [ "$DO_QUERY" = 1 ] && [ -n "${DBLP_XML:-}" ] && [ -f "${DBLP_XML:-}" ]; then
    "$BENCH_BIN" query "$DBLP_XML" '//article' --label dblp_real --rounds "$ROUNDS" --timebox "$TIMEBOUND" | emit
    [ -n "${SIMDXML_INPROC:-}" ] && tb "$TIMEBOUND" "$SIMDXML_INPROC" query "$DBLP_XML" '//article' --rounds "$ROUNDS" | emit
fi

# Optional CLI end-to-end comparison (leptris xpath -c vs sxq -c vs pugixml-xpath).
if [ "$DO_CLI" = 1 ]; then
    LEPTRIS_CLI="${LEPTRIS_CLI:-$ROOT/build/cli/leptris}"
    for entry in \
        "attrheavy_10mb.xml|//record" \
        "patent_1mb.xml|//claim" \
        "textheavy_1mb.xml|//p"; do
        name="${entry%%|*}"; expr="${entry#*|}"
        f="$DATA/$name"; [ -f "$f" ] || continue
        args=(--file "$f" --expr "$expr" --label "${name%.*}" --runs "$ROUNDS" --timeout "$CLI_TIMEOUT" --leptris "$LEPTRIS_CLI")
        [ -n "${SXQ:-}" ] && args+=(--sxq "$SXQ")
        [ -n "${PUGIXML_XPATH:-}" ] && args+=(--pugixml "$PUGIXML_XPATH")
        [ -x "${XMLLINT:-/usr/bin/xmllint}" ] && args+=(--xmllint "${XMLLINT:-/usr/bin/xmllint}")
        python3 "$HERE/bench_cli.py" "${args[@]}" | emit
    done
    if [ -n "${PUBMED_XML:-}" ] && [ -f "${PUBMED_XML:-}" ]; then
        args=(--file "$PUBMED_XML" --expr '//MeshHeading' --label pubmed_real_195mb --runs "$ROUNDS" --timeout "$CLI_TIMEOUT" --leptris "$LEPTRIS_CLI")
        [ -n "${SXQ:-}" ] && args+=(--sxq "$SXQ")
        [ -n "${PUGIXML_XPATH:-}" ] && args+=(--pugixml "$PUGIXML_XPATH")
        [ -x "${XMLLINT:-/usr/bin/xmllint}" ] && args+=(--xmllint "${XMLLINT:-/usr/bin/xmllint}")
        python3 "$HERE/bench_cli.py" "${args[@]}" | emit
    fi
fi

#!/bin/bash
# Build + run the generation_users twin (leptris vs pugixml, paired
# same-process) — the serialbench `generation` op on the canonical users
# fixture (leptris#2279). Arguments pass through to the harness
# (--iters N --rounds N --phases gen,parse,ser,free --check --dump).
#
# Referee parity (serialbench-c .github/workflows/benchmark.yml): the
# engine is a STATIC libleptris.a with LTO OFF, the harness is plain
# -O3 -DNDEBUG, pugixml v1.16 is compiled from source with the same
# flags. This script builds exactly that; an LTO library or a
# distribution pugixml measures a different race.
#
# Env: BUILD_DIR (default build-nolto), PUGIXML_SRC (default: a pugixml
# checkout's src/ — falls back to the Homebrew dylib when absent),
# UTF8PROC_LIB / ICONV per the library's optional features.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build-nolto}"
OUT="${OUT:-/tmp/generation_users}"
CFLAGS="-O3 -DNDEBUG"

cmake -S "$ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_TESTING=OFF -DLEPTRIS_BUILD_CLI=OFF -DLEPTRIS_ENABLE_LTO=OFF \
      > /dev/null
cmake --build "$BUILD_DIR" -j4 --target leptris_static 2>&1 | grep -E "error|FAILED" || true

cc  -std=c11 $CFLAGS -I"$ROOT/src/include" -I"$ROOT/benchmarks/common" \
    -c "$ROOT/benchmarks/twins/generation_users_leptris.c" -o "$OUT.leptris.o"
PUGI_SRC_DIR="${PUGIXML_SRC:-$HOME/src/external/pugixml/src}"
PUGI_OBJ=""
PUGI_LIB="${PUGIXML_LIB:-/opt/homebrew/lib/libpugixml.1.16.dylib}"
PUGI_INC="-I/opt/homebrew/include"
if [ -f "$PUGI_SRC_DIR/pugixml.cpp" ]; then
  # v1.16 from source with the harness's own flags (the referee's FetchContent build).
  if [ ! -f "$OUT.pugixml.o" ] || [ "$PUGI_SRC_DIR/pugixml.cpp" -nt "$OUT.pugixml.o" ]; then
    c++ -std=c++17 $CFLAGS -I"$PUGI_SRC_DIR" -c "$PUGI_SRC_DIR/pugixml.cpp" -o "$OUT.pugixml.o"
  fi
  PUGI_OBJ="$OUT.pugixml.o"
  PUGI_LIB=""
  PUGI_INC="-I$PUGI_SRC_DIR"
fi
c++ -std=c++17 $CFLAGS -I"$ROOT/src/include" -I"$ROOT/benchmarks/common" \
    $PUGI_INC \
    "$OUT.leptris.o" "$ROOT/benchmarks/twins/generation_users_pugixml.cpp" \
    $PUGI_OBJ "$BUILD_DIR/src/libleptris.a" $PUGI_LIB \
    /opt/homebrew/lib/libutf8proc.3.3.0.dylib -liconv -o "$OUT"

echo "lib: $BUILD_DIR/src/libleptris.a (LTO off)  load: $(uptime | sed 's/.*load averages: //')" >&2
"$OUT" "$@"

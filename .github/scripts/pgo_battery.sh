#!/usr/bin/env bash
#
# PGO training + published-row battery (#2167).
#
# One SSOT for both phases of the two-phase PGO dance: the rows we
# publish ARE the training set. Every binary here runs a FIXED
# workload (fixed iterations/reps constants in the binaries — no
# wall-time-adaptive loops), which is what makes the emitted profile
# deterministic and the C3-style build-twice gate meaningful.
#
# Modes:
#   TRAIN — run each binary once against the GENERATE build.
#       clang: LLVM_PROFILE_FILE lands per-PID .profraw files in
#           <build-dir>/pgo-data (merge with llvm-profdata afterwards —
#           the workflow step does that per-OS).
#       gcc:   .gcda written at process exit directly into the
#           -fprofile-generate dir (no merge).
#       msvc:  .pgc written at clean process exit beside each .pgd
#           (merge with pgomgr afterwards).
#   ROWS  — capture each binary's stdout to <out-dir>/<name>.txt so
#           pgo_gate.py can build the USE-vs-OFF delta table.
#
# usage: pgo_battery.sh <repo-root> <build-dir> <mode> <toolchain> <out-dir> [--allow-missing]
#
#   --allow-missing  windows legs lack pugixml/libxml2, so part of the
#       promise set does not build there; the leg trains on the
#       leptris-only subset instead of failing.
set -euo pipefail

repo="$1"; build="$2"; mode="$3"; toolchain="$4"; out="$5"; shift 5
allow_missing=0
for a in "$@"; do
  [ "$a" = "--allow-missing" ] && allow_missing=1
done

case "$mode" in train|rows) ;; *) echo "pgo_battery: mode must be train|rows" >&2; exit 2 ;; esac

bench_dir="$build/benchmarks"
mkdir -p "$bench_dir/results" "$out"
# Canonicalize $out BEFORE the run loop: the row-mode redirect evaluates
# $out INSIDE the subshell that already cd'd into build/benchmarks, so a
# relative path would resolve against the wrong tree (the first proof
# run lost every row to exactly that).
out="$(cd "$out" && pwd)"
if [ ! -d "$bench_dir/fixtures" ]; then
  cp -r "$repo/benchmarks/fixtures" "$bench_dir/fixtures"
fi

# The leptris rows only. Competitor binaries (bench_*_libxml2, pugixml
# sides) instrument nothing in OUR library — running them would pad the
# training time for zero profile signal.
#
# bench_mutate_ops (#2464): bench_modify_leptris runs each mutation op
# ONCE over 1000 nodes, so on its own it leaves remove/set/remove-attr
# at 1000-call counts beside the parse rows' tens of millions. The USE
# build then de-inlines them (gcc-14 Linux A/B: remove_child 524→288
# bytes, set_attribute 4680→3324, remove_attribute 1160→540) and the
# release proof read the modify row +5.8%/+6.8% on two training cycles
# (run 51877092361 attempt 1; the rerun on another host read -0.2%).
# The volume row gives those ops the counts the rest of the battery
# carries (remove_child returns to 512 bytes, set_text 144→336), and it
# is a CPU-time mutation row for pgo_gate.py — which the 1000-iteration
# wall loops never were.
bins="bench_dom_leptris bench_xpath_leptris bench_xpath_axes_leptris \
bench_xpath_functions_leptris bench_sax_leptris bench_serialize \
bench_modify_leptris bench_mutate_ops benchmark_parse dom_benchmark_v2 \
bench_parse_ab bench_append_attr_pugixml bench_pipeline_shapes"

if [ "$mode" = "train" ] && [ "$toolchain" = "clang" ]; then
  # CMake hardcodes -fprofile-instr-generate=<dir>/default.profraw at
  # link time; every process would overwrite the same file. The env
  # override wins at runtime and gives one profraw per PID.
  export LLVM_PROFILE_FILE="$build/pgo-data/%p.profraw"
fi

# ASLR off for training on Linux: the library keeps address-keyed
# caches, and layout randomization flips the odd edge counter between
# otherwise identical training runs — exactly what the proof's
# build-twice gate caught (a single differing byte, then a differing
# member). A fixed layout pins the counters; ROWS mode stays
# unmodified because it measures performance, not profiles.
train_wrap=""
if [ "$mode" = "train" ] && [ "$(uname -s)" = "Linux" ] \
   && command -v setarch >/dev/null 2>&1; then
  # Probe before adopting: sandboxes that block the personality
  # syscall (default Docker, gVisor) make setarch exit nonzero BEFORE
  # the training binary runs — every binary then "exits nonzero" with
  # zero .gcda written, training silently voids, and the USE build
  # compiles from an empty profile (#2194 container-lane finding).
  if setarch "$(uname -m)" -R /bin/true >/dev/null 2>&1; then
    train_wrap="setarch $(uname -m) -R"
  else
    echo "pgo_battery: WARNING setarch -R unusable here (personality blocked)" \
         "— training runs with ASLR ON; address-keyed caches make the" \
         "profile noisier than CI's fixed-layout training" >&2
  fi
fi

ran=0 missing=0
for name in $bins; do
  bin="$bench_dir/$name"
  if [ ! -x "$bin" ]; then
    # Multi-config generators (Visual Studio / Xcode) land the binaries
    # in a per-configuration subdirectory (#2483: the Windows USE leg
    # looked only at $bench_dir/<name>, read all 12 battery binaries as
    # "not built", and trained on the CLI loop alone — leaving the
    # parse path as the only profile signal).
    for cfg in Release RelWithDebInfo MinSizeRel Debug; do
      for cand in "$bench_dir/$cfg/$name.exe" "$bench_dir/$cfg/$name"; do
        if [ -x "$cand" ]; then bin="$cand"; break 2; fi
      done
    done
  fi
  if [ ! -x "$bin" ]; then
    missing=$((missing + 1))
    echo "pgo_battery: $name not built — skipped"
    continue
  fi
  rel="${bin#"$bench_dir"/}"
  if [ "$mode" = "train" ]; then
    # A deliberately malformed corpus file must not kill training.
    (cd "$bench_dir" && $train_wrap "./$rel" > /dev/null 2>&1) \
      || echo "pgo_battery: $name exited nonzero (training tolerates)"
  else
    (cd "$bench_dir" && "./$rel" > "$out/$name.txt" 2>&1) \
      || echo "pgo_battery: $name failed — see $out/$name.txt"
  fi
  ran=$((ran + 1))
done

# Fail loud in EVERY mode: a missing binary makes a row measurement wrong
# and a training run silently void — a USE build from an empty profile
# must never compile (#2483: the Windows leg trained on the CLI loop
# alone because the battery binaries read as "not built").
if [ "$allow_missing" != "1" ] && [ "$missing" != "0" ]; then
  echo "pgo_battery: $missing $mode binaries missing — the promise set must \
build for a row measurement or a training profile (install pugixml/libxml2, \
or pass --allow-missing on the windows leg)" >&2
  exit 1
fi

echo "pgo_battery: mode=$mode toolchain=$toolchain ran=$ran missing=$missing"

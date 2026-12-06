#!/usr/bin/env python3
"""Same-runner A/B of bench_matrix rows: a candidate engine against the base
it was built beside, in one job, with identical flags.

    ab_compare.py --base run1.txt run2.txt ... --cand run1.txt run2.txt ...
                  [--threshold PCT] [--min-us US] [--gate] [--json OUT]

Each file is one captured `bench_matrix` stdout (its "=== Summary" table).
The row's leptris latency is the first column; the BEST (lowest) over the
files of a side is that side's number. delta = (cand - base) / base:
positive means the candidate is SLOWER.

Why the best and not the median: on the shared pool a row can be bimodal
per process on BOTH sides alike — the first gated null run (identical
engine, five rounds, AMD EPYC 7763) read sax_parse_text-heavy-2MB as
170, 132, 132, 133, 171 on the base and 131, 173, 132, 171, 170 on the
candidate. A median of five then reports whichever state holds the
majority: +27.8% on unchanged code. Each side's best round is the state
both can reach; a real slowdown moves the whole distribution, the best
round with it.

A row whose base best is below --min-us is reported as too small to
compare (the table truncates to whole microseconds, so a sub-microsecond
row reads 0 and a percentage is meaningless).

Without --gate the script only reports (exit 0). With --gate it exits 1
when any comparable row is slower than --threshold.
"""
import argparse
import json
import re
import sys

ROW = re.compile(r"^\s*(\S+)\s+(\d+(?:\.\d+)?)\s*/")


def parse(path):
    rows = {}
    in_table = False
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if "=== Summary" in line:
                in_table = True
                continue
            if not in_table:
                continue
            if not line.strip():
                break
            m = ROW.match(line)
            if m:
                rows[m.group(1)] = float(m.group(2))
    return rows


def best(paths, label):
    per_row = {}
    for p in paths:
        rows = parse(p)
        if not rows:
            sys.exit(f"ab-compare: no bench_matrix rows found in {label} file {p}")
        for name, value in rows.items():
            per_row.setdefault(name, []).append(value)
    return {name: min(values) for name, values in per_row.items()}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--base", nargs="+", required=True, metavar="FILE")
    ap.add_argument("--cand", nargs="+", required=True, metavar="FILE")
    ap.add_argument("--threshold", type=float, default=10.0,
                    help="slowdown %% that counts as a regression (default 10)")
    ap.add_argument("--min-us", type=float, default=5.0,
                    help="rows with a smaller base best are not compared (default 5)")
    ap.add_argument("--gate", action="store_true",
                    help="exit 1 when a row regresses beyond --threshold")
    ap.add_argument("--json", metavar="OUT", help="also write the rows as JSON")
    args = ap.parse_args()

    base = best(args.base, "base")
    cand = best(args.cand, "cand")

    result = []
    for name in sorted(set(base) | set(cand)):
        b = base.get(name)
        c = cand.get(name)
        if b is None or c is None:
            result.append({"row": name, "base": b, "cand": c, "delta_pct": None,
                           "verdict": "missing on the %s side" % ("base" if b is None else "candidate")})
            continue
        if b < args.min_us:
            result.append({"row": name, "base": b, "cand": c, "delta_pct": None,
                           "verdict": "too small to compare"})
            continue
        delta = (c - b) / b * 100.0
        verdict = "REGRESSION" if delta > args.threshold else "ok"
        result.append({"row": name, "base": b, "cand": c, "delta_pct": round(delta, 1),
                       "verdict": verdict})

    result.sort(key=lambda r: -(abs(r["delta_pct"]) if r["delta_pct"] is not None else -1))

    def us(value):
        return "-" if value is None else "%g" % value

    print("| row | base best µs | candidate best µs | delta | verdict |")
    print("|---|---:|---:|---:|---|")
    for r in result:
        d = "-" if r["delta_pct"] is None else "%+.1f%%" % r["delta_pct"]
        print("| `%s` | %s | %s | %s | %s |" % (r["row"], us(r["base"]), us(r["cand"]), d, r["verdict"]))

    comparable = [r for r in result if r["delta_pct"] is not None]
    regressed = [r for r in comparable if r["verdict"] == "REGRESSION"]
    print()
    print("ab-compare: %d rows compared on each side's best round, %d regressed beyond %.1f%% (%d too small or missing)"
          % (len(comparable), len(regressed), args.threshold, len(result) - len(comparable)))

    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"threshold_pct": args.threshold, "rows": result}, f, indent=2)
    if args.gate and regressed:
        for r in regressed:
            print("ab-compare: REGRESSION %s: %.1f -> %.1f µs (%+.1f%%)"
                  % (r["row"], r["base"], r["cand"], r["delta_pct"]), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

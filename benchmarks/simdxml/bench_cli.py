#!/usr/bin/env python3
"""End-to-end CLI query timing — the simdxml `sxq` comparison shape.

Times one query expression per tool as a subprocess: file read + parse +
XPath evaluation + output to a pipe (captured, byte-counted). Reports the
median/min wall time and the child process CPU time (user+sys, from
os.wait4 rusage), so results stay meaningful when the machine is loaded.

Tools (each skipped when its binary is not available):
  leptris   <leptris> xpath -c FILE EXPR       (count output)
  sxq       <sxq> -c EXPR FILE                 (simdxml CLI; cargo build -p simdxml-cli)
  pugixml   <pugixml-xpath> EXPR FILE          (simdxml bench/pugixml-xpath.cpp shim)
  xmllint   xmllint --xpath EXPR FILE          (libxml2, system)

Usage:
  bench_cli.py --file FILE --expr EXPR [--label L] [--runs N]
               [--leptris CLI] [--sxq SXQ] [--pugixml BIN] [--xmllint BIN]
"""
import argparse
import os
import signal
import statistics
import subprocess
import sys
import tempfile
import time


def run_once(argv, timeout_s):
    """One timed subprocess run; stdout goes to a temp file so a huge or slow
    output cannot deadlock a pipe, and a watchdog kills the child after
    timeout_s seconds. Returns (out_bytes, exit_code, wall_ms, cpu_ms, timed_out)."""
    t0 = time.perf_counter()
    with tempfile.TemporaryFile() as out:
        p = subprocess.Popen(argv, stdout=out, stderr=subprocess.DEVNULL)
        pid = p.pid
        deadline = time.monotonic() + timeout_s
        timed_out = False
        while True:
            wpid, status, ru = os.wait4(pid, os.WNOHANG)
            if wpid == pid:
                break
            if time.monotonic() > deadline:
                timed_out = True
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                _, status, ru = os.wait4(pid, 0)
                break
            time.sleep(0.02)
        wall = (time.perf_counter() - t0) * 1000.0
        code = os.waitstatus_to_exitcode(status) if not timed_out else -1
        p.returncode = code  # keep Popen's destructor quiet
        out.seek(0, os.SEEK_END)
        out_bytes = out.tell()
    cpu = (ru.ru_utime + ru.ru_stime) * 1000.0
    return out_bytes, code, wall, cpu, timed_out


def time_cmd(argv, runs, timeout_s):
    """Run argv `runs` times; return (out_bytes, exit_code, wall_list, cpu_list, timed_out)."""
    walls, cpus = [], []
    out_bytes = 0
    code = 0
    timed_out = False
    for _ in range(runs):
        outb, c, wall, cpu, to = run_once(argv, timeout_s)
        if to:
            timed_out = True
            break
        out_bytes, code = outb, c
        walls.append(wall)
        cpus.append(cpu)
    return out_bytes, code, walls, cpus, timed_out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--file', required=True)
    ap.add_argument('--expr', required=True)
    ap.add_argument('--label', default=None)
    ap.add_argument('--runs', type=int, default=7)
    ap.add_argument('--timeout', type=float, default=60.0,
                    help='per-run wall-clock timeout in seconds (default 60)')
    ap.add_argument('--leptris', default=None)
    ap.add_argument('--sxq', default=None)
    ap.add_argument('--pugixml', default=None)
    ap.add_argument('--xmllint', default=None)
    a = ap.parse_args()
    label = a.label or os.path.basename(a.file)
    tools = []
    if a.leptris:
        tools.append(('leptris', [a.leptris, 'xpath', '-c', a.file, a.expr]))
    if a.sxq:
        tools.append(('sxq', [a.sxq, '-c', a.expr, a.file]))
    if a.pugixml:
        tools.append(('pugixml', [a.pugixml, a.expr, a.file]))
    if a.xmllint:
        tools.append(('xmllint', [a.xmllint, '--xpath', a.expr, a.file]))
    for name, argv in tools:
        if not os.path.exists(argv[0]) and os.sep in argv[0]:
            print('cli\t%s\t%s\t%s\t%s\t-\t-\t-\t-\tskipped' % (name, label, a.expr, a.file))
            continue
        # one warmup (also timeboxed)
        _, _, _, _, warm_to = time_cmd(argv, 1, a.timeout)
        if warm_to:
            print('cli\t%s\t%s\t%s\t%s\t-\t-\t-\t-\ttimeout' % (
                name, label, a.expr, a.file))
            continue
        outb, code, walls, cpus, timed_out = time_cmd(argv, a.runs, a.timeout)
        if timed_out or not walls:
            print('cli\t%s\t%s\t%s\t%s\t-\t-\t-\t-\ttimeout' % (
                name, label, a.expr, a.file))
            continue
        print('cli\t%s\t%s\t%s\t%s\t%d\t%.3f\t%.3f\t%.3f\t%d' % (
            name, label, a.expr, a.file, outb,
            statistics.median(walls), statistics.median(cpus), min(cpus), code))


if __name__ == '__main__':
    main()

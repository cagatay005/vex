#!/usr/bin/env python3
"""Compare vex with ripgrep, jq and DuckDB on the same JSONL file.

Every tool answers the same question; answers are checked for agreement and the
best wall-clock time of several runs is reported (process start included, page
cache warm).

Usage:
    python3 bench/compare.py data/app_1g.jsonl [--runs 3] [--vex build/src/vex] [--jq-max-mb 256]
"""

import argparse
import os
import shutil
import subprocess
import time


def best_time(cmd, runs, input_path=None):
    best = None
    out = None
    for _ in range(runs):
        start = time.perf_counter()
        if callable(cmd):
            out = cmd()
        else:
            out = subprocess.run(cmd, check=True, capture_output=True, text=True,
                                 shell=isinstance(cmd, str)).stdout
        elapsed = time.perf_counter() - start
        best = elapsed if best is None else min(best, elapsed)
    return best, out


def vex_scalar(vex, query):
    out = subprocess.run([vex, "-o", "csv", query], check=True, capture_output=True, text=True).stdout
    return out.strip().splitlines()[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("file")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--vex", default="build/src/vex")
    ap.add_argument("--jq-max-mb", type=int, default=256,
                    help="skip jq on files larger than this (it is much slower)")
    args = ap.parse_args()

    path = os.path.abspath(args.file)
    size = os.path.getsize(path)
    have_rg = shutil.which("rg") is not None
    have_jq = shutil.which("jq") is not None and size <= args.jq_max_mb << 20
    try:
        import duckdb  # noqa: F401
        have_duck = True
    except ImportError:
        have_duck = False

    def duck(sql):
        import duckdb
        con = duckdb.connect()
        return lambda: con.execute(sql).fetchall()

    pattern = "ERR_(5[0-9]+|1337) time"
    questions = [
        {
            "name": "count level = ERROR",
            "vex": f"SELECT COUNT(*) FROM '{path}' WHERE level = 'ERROR'",
            "rg": ["rg", "-c", '"level":"ERROR"', path],
            "jq": f"jq -c 'select(.level == \"ERROR\")' '{path}' | wc -l",
            "duck": f"SELECT count(*) FROM read_json_auto('{path}') WHERE level = 'ERROR'",
        },
        {
            "name": f"count msg =~ /{pattern}/",
            "vex": f"SELECT COUNT(*) FROM '{path}' WHERE msg =~ '{pattern}'",
            "rg": ["rg", "-c", pattern, path],
            "jq": f"jq -c 'select(.msg | test(\"{pattern}\"))' '{path}' | wc -l",
            "duck": f"SELECT count(*) FROM read_json_auto('{path}') WHERE regexp_matches(msg, '{pattern}')",
        },
        {
            "name": "group by service where status >= 500",
            "vex": f"SELECT service, COUNT(*), AVG(latency_ms) FROM '{path}' WHERE status >= 500 "
                   f"GROUP BY service ORDER BY service",
            "rg": None,
            "jq": None,
            "duck": f"SELECT service, count(*), avg(latency_ms) FROM read_json_auto('{path}') "
                    f"WHERE status >= 500 GROUP BY service ORDER BY service",
        },
    ]

    print(f"file: {path} ({size / (1 << 30):.2f} GiB), runs: {args.runs}, cores: {os.cpu_count()}")
    print()
    print("| question | tool | best time (s) | answer agrees |")
    print("|---|---|---:|---|")
    for q in questions:
        t, vex_out = best_time([args.vex, "-o", "csv", q["vex"]], args.runs)
        vex_rows = vex_out.strip().splitlines()[1:]
        print(f"| {q['name']} | vex | {t:.3f} | (reference) |")
        if q["rg"] and have_rg:
            t, out = best_time(q["rg"], args.runs)
            print(f"| {q['name']} | ripgrep | {t:.3f} | {out.strip() == vex_rows[0]} |")
        if q["jq"] and have_jq:
            t, out = best_time(q["jq"], 1)
            print(f"| {q['name']} | jq | {t:.3f} | {out.strip() == vex_rows[0]} |")
        if have_duck:
            t, rows = best_time(duck(q["duck"]), args.runs)
            if len(rows[0]) == 1:
                agrees = str(rows[0][0]) == vex_rows[0]
            else:
                agrees = all(
                    r[0] == v.split(",")[0] and str(r[1]) == v.split(",")[1]
                    and abs(float(r[2]) - float(v.split(",")[2])) < 1e-6 * abs(float(r[2]))
                    for r, v in zip(rows, vex_rows)) and len(rows) == len(vex_rows)
            print(f"| {q['name']} | DuckDB (read_json_auto) | {t:.3f} | {agrees} |")


if __name__ == "__main__":
    main()

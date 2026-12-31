#!/usr/bin/env python3
"""Compare vex with DuckDB and Polars on the same raw JSONL file.

Setup:
    pip install duckdb polars
    python tools/gen_logs.py --size 1G --out data/app_1g.jsonl
    python bench/engines.py data/app_1g.jsonl [--vex build/src/vex] [--runs 3]

What is measured:
  * the best wall-clock time of several runs; the file is read once before, so it comes
    from the page cache if it fits in memory
  * vex: from process start to process exit
  * DuckDB and Polars: only the query, without loading the library, with an explicit
    schema (no type detection) and, for DuckDB, with only the needed columns
  * every engine uses all cores
The answers are compared; a difference is reported. The second table shows the queries
after importing the file into a DuckDB table, which pays off for repeated queries.
"""

import argparse
import csv
import io
import os
import pathlib
import shutil
import subprocess
import sys
import time

import duckdb
import polars as pl

DUCK_TYPES = {"ts": "VARCHAR", "level": "VARCHAR", "service": "VARCHAR", "latency_ms": "DOUBLE",
              "status": "BIGINT", "user_id": "BIGINT", "msg": "VARCHAR"}
POLARS_TYPES = {"ts": pl.String, "level": pl.String, "service": pl.String, "latency_ms": pl.Float64,
                "status": pl.Int64, "user_id": pl.Int64, "msg": pl.String}
c = pl.col

# name, columns, SQL (shared), SQL for DuckDB if it differs, Polars
QUERIES = [
    ("errors per service", ["service", "latency_ms", "level"],
     "SELECT service, COUNT(*), MAX(latency_ms) FROM {} WHERE level = 'ERROR' GROUP BY service", None,
     lambda t: t.filter(c("level") == "ERROR").group_by("service").agg(pl.len(), c("latency_ms").max())),
    ("regex count", ["msg"], "SELECT COUNT(*) FROM {} WHERE msg =~ 'ERR_50[0-9]'",
     "SELECT COUNT(*) FROM {} WHERE regexp_matches(msg, 'ERR_50[0-9]')",
     lambda t: t.filter(c("msg").str.contains("ERR_50[0-9]")).select(pl.len())),
    ("top 5 slowest", ["latency_ms"], "SELECT latency_ms FROM {} ORDER BY latency_ms DESC LIMIT 5", None,
     lambda t: t.select("latency_ms").top_k(5, by="latency_ms")),
    ("distinct users", ["user_id"], "SELECT COUNT(DISTINCT user_id) FROM {}", None,
     lambda t: t.select(c("user_id").n_unique())),
    ("average per level", ["level", "latency_ms"],
     "SELECT level, AVG(latency_ms) FROM {} GROUP BY level", None,
     lambda t: t.group_by("level").agg(c("latency_ms").mean())),
]


def best_of(runs, run):
    best, result = None, None
    for _ in range(runs):
        start = time.perf_counter()
        result = run()
        elapsed = time.perf_counter() - start
        best = elapsed if best is None else min(best, elapsed)
    return best, result


def normalized(rows):
    """Rows in a common form: numbers with 9 digits, order ignored."""
    def text(x):
        try:
            return f"{float(x):.9g}"
        except ValueError:
            return x
    return sorted(tuple(text(x) for x in row) for row in rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("file", type=pathlib.Path)
    ap.add_argument("--vex", default=shutil.which("vex") or "build/src/vex")
    ap.add_argument("--runs", type=int, default=3)
    args = ap.parse_args()
    path = str(args.file).replace("'", "''")
    db = duckdb.connect()

    def duck_source(columns):
        spec = ", ".join(f"{name}: '{DUCK_TYPES[name]}'" for name in columns)
        return f"read_json('{path}', format='newline_delimited', columns={{{spec}}})"

    def run_vex(sql):
        p = subprocess.run([args.vex, "-o", "csv", sql.format(f"'{path}'")], capture_output=True,
                           encoding="utf-8")
        if p.returncode != 0:
            sys.exit(p.stderr)
        return list(csv.reader(io.StringIO(p.stdout)))[1:]

    version = subprocess.run([args.vex, "--version"], capture_output=True, encoding="utf-8").stdout.strip()
    print(f"{version}, DuckDB {duckdb.__version__}, Polars {pl.__version__}, {os.cpu_count()} threads, "
          f"{args.file.stat().st_size / 2**30:.2f} GiB, best of {args.runs}\n")
    with open(args.file, "rb") as f:
        while f.read(1 << 22):
            pass

    print("| query | vex | DuckDB | Polars | answers |\n|---|---:|---:|---:|---|")
    for name, columns, sql, duck_sql, polars_query in QUERIES:
        v, v_rows = best_of(args.runs, lambda: run_vex(sql))
        d, d_rows = best_of(args.runs, lambda: db.execute(
            (duck_sql or sql).format(duck_source(columns))).fetchall())
        p, p_rows = best_of(args.runs, lambda: polars_query(
            pl.scan_ndjson(args.file, schema=POLARS_TYPES)).collect(engine="streaming").rows())
        same = normalized(v_rows) == normalized(d_rows) == normalized(p_rows)
        print(f"| {name} | {v:.3f} s | {d:.3f} s | {p:.3f} s | {'equal' if same else 'DIFFERENT'} |")

    start = time.perf_counter()
    db.execute(f"CREATE TABLE logs AS SELECT * FROM {duck_source(DUCK_TYPES)}")
    print(f"\nDuckDB after an import of {time.perf_counter() - start:.1f} s:\n\n| query | DuckDB table |\n|---|---:|")
    for name, _, sql, duck_sql, _ in QUERIES:
        d, _ = best_of(args.runs, lambda: db.execute((duck_sql or sql).format("logs")).fetchall())
        print(f"| {name} | {d:.3f} s |")


if __name__ == "__main__":
    main()

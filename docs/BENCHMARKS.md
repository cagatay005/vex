# Benchmarks

[Türkçe](tr/BENCHMARKS.md)

Setup: 2-core Linux VM (Intel Xeon @ 2.10 GHz, AVX2), GCC 13, `-O3` Release build, warm
page cache. Data: synthetic application logs from `tools/gen_logs.py`. Every number is
wall-clock time including process start-up, best of 3 runs unless noted otherwise. The
answers of all tools were compared with each other and were identical.

To reproduce:

```sh
python3 tools/gen_logs.py --size 1G --out data/app_1g.jsonl
python3 bench/engines.py data/app_1g.jsonl            # DuckDB and Polars
python3 bench/compare.py data/app_1g.jsonl --runs 3   # ripgrep, jq and DuckDB
```

## Windows 11 desktop (16 threads)

Measured on a real Windows 11 machine, in Windows PowerShell 5.1, with the MinGW-built
`vex.exe` (the README screenshots come from this run):

| query (1 GiB JSONL, 7.56 M lines) | time | throughput |
|---|---:|---:|
| `level = 'ERROR' AND msg =~ 'ERR_5[0-9]{2}'` + per-service COUNT/AVG | **164 ms** | 6.11 GiB/s |

This is the time printed by `--stats` in vex 1.0. It ends before the file is unmapped, which
took a noticeable part of the total time on Windows (see below).

### 5 GB file: mapping and block reads

40.4 million lines (5.03 GiB), warm cache, 10 cores / 16 threads, best of 5, from process
start to process end. vex 1.3.1 maps the file; 1.4.0 reads it with `ReadFile`:

| query | 1.3.1 | 1.4.0 | |
|---|---:|---:|---:|
| `level = 'ERROR'` + per-service COUNT/MAX | 1433 ms | **628 ms** | 2.3x |
| `msg =~ 'ERR_50[0-9]'` count | 1393 ms | **668 ms** | 2.1x |
| `ORDER BY latency_ms DESC LIMIT 5` | 1703 ms | **944 ms** | 1.8x |
| `COUNT(DISTINCT user_id)` | 3626 ms | **1223 ms** | 3.0x |
| per-level AVG (reads every line) | 2026 ms | **1195 ms** | 1.7x |
| the first query, one thread | 4375 ms | **2798 ms** | 1.6x |

With `VEX_IO=mmap`, 1.4.0 is as slow as 1.3.1, except for `COUNT(DISTINCT)`.

## DuckDB and Polars on raw JSONL

1 GiB (7.56 M lines) on the 2-core Linux VM, best of 3, measured with `bench/engines.py`.
vex is timed from process start to process end. DuckDB 2.0.1 and Polars 2.2.0 got an explicit
schema, and loading the libraries is not counted. All answers were equal.

| query | vex 1.4.0 | DuckDB | Polars | DuckDB table |
|---|---:|---:|---:|---:|
| errors per service | **0.18 s** | 1.34 s | 1.99 s | 0.06 s |
| regex count | **0.17 s** | 1.23 s | 2.08 s | 0.18 s |
| top 5 slowest | **0.53 s** | 1.03 s | 1.80 s | 0.002 s |
| distinct users | **0.71 s** | 1.12 s | 1.83 s | 0.05 s |
| average per level | **0.73 s** | 1.18 s | 1.83 s | 0.07 s |

The last column is DuckDB after importing the file into a table, which took 2.1 s. For
repeated queries on the same data that is the better choice.

```sql
-- errors per service
SELECT service, COUNT(*), MAX(latency_ms) FROM logs WHERE level = 'ERROR' GROUP BY service
-- regex count; in DuckDB: regexp_matches(msg, 'ERR_50[0-9]')
SELECT COUNT(*) FROM logs WHERE msg =~ 'ERR_50[0-9]'
-- top 5 slowest
SELECT latency_ms FROM logs ORDER BY latency_ms DESC LIMIT 5
-- distinct users
SELECT COUNT(DISTINCT user_id) FROM logs
-- average per level
SELECT level, AVG(latency_ms) FROM logs GROUP BY level
```

## ripgrep and DuckDB, 1 GiB JSONL (vex 1.0)

| question | vex | ripgrep 14.1 | DuckDB 2.0 `read_json_auto` |
|---|---:|---:|---:|
| number of lines with `level = 'ERROR'` | **0.184 s** | 0.254 s | 1.162 s |
| number of `msg =~ 'ERR_(5[0-9]+\|1337) time'` matches | 0.247 s | **0.205 s** | 1.365 s |
| per-service COUNT + AVG for `status >= 500` | **0.578 s** | — | 1.424 s |

## 256 MiB JSONL (1.89 M lines), with jq (vex 1.0)

jq was measured with a single run.

| question | vex | ripgrep | jq 1.7 | DuckDB |
|---|---:|---:|---:|---:|
| `level = 'ERROR'` count | **0.052 s** | 0.062 s | 4.595 s | 0.356 s |
| `msg =~ ...` count | 0.070 s | **0.055 s** | 9.977 s | 0.406 s |
| per-service COUNT + AVG | **0.166 s** | — | — | 0.398 s |

## Engines and components

`bench/query_bench.cpp`, in process with the file already in memory (best of 5; on the
VM numbers can vary by about ±15%):

| query (256 MiB, 1 thread) | row engine | vector engine |
|---|---:|---:|
| `WHERE level = 'ERROR' AND msg =~ 'ERR_5'` + GROUP BY | 526 ms | **171 ms** |
| `WHERE msg CONTAINS 'timeout'` | 405 ms | **170 ms** |
| `WHERE latency_ms > 4900` (no literal, bound by parsing) | 244 ms | 242 ms |

| query (1 GiB, vector engine) | 1 thread | 2 threads |
|---|---:|---:|
| `level = 'ERROR'` + GROUP BY service | 520 ms | 258 ms |

`bench/regex_bench.cpp`, the pattern `ERR_(5[0-9]+|1337) time(out)?` on every line of a
64 MB log:

| engine | GiB/s |
|---|---:|
| prefilter + JIT (default) | 3.15 |
| JIT (no prefilter) | 1.03 |
| table DFA | 0.37 |
| Thompson NFA | 0.06 |

`bench/bench_count.sh`, line counting:

| tool | GiB/s |
|---|---:|
| `wc -l` | 6.45 |
| vex scalar (SWAR, baseline without `popcnt`) | 1.61 |
| vex SSE2 | 7.94 |
| vex AVX2 | 9.90 |

## Notes

- ripgrep only searches text. vex applies field semantics: the value of the `level` key,
  JSON escapes, NULL rules. The gap stays small thanks to match-first scanning (see
  `ARCHITECTURE.md`).
- The GROUP BY query with a numeric filter has no required literal, so every line is
  parsed lazily and the time is bound by the JSON extractor.
- DuckDB reads the JSON again on every query, the same zero-ingestion setting as vex.
  Queries after loading the data into DuckDB's own format are outside this comparison.

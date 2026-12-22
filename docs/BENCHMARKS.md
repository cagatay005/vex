# Benchmarks

[Türkçe](tr/BENCHMARKS.md)

Setup: 2-core Linux VM (Intel Xeon @ 2.10 GHz, AVX2), GCC 13, `-O3` Release build, warm
page cache. Data: synthetic application logs from `tools/gen_logs.py`. Every number is
wall-clock time including process start-up, best of 3 runs unless noted otherwise. The
answers of all tools were compared with each other and were identical.

To reproduce:

```sh
python3 tools/gen_logs.py --size 1G --out data/app_1g.jsonl
python3 bench/compare.py data/app_1g.jsonl --runs 3
```

## Windows 11 desktop (16 threads)

Measured on a real Windows 11 machine, in Windows PowerShell 5.1, with the MinGW-built
`vex.exe` (the README screenshots come from this run):

| query (1 GiB JSONL, 7.56 M lines) | time | throughput |
|---|---:|---:|
| `level = 'ERROR' AND msg =~ 'ERR_5[0-9]{2}'` + per-service COUNT/AVG | **164 ms** | 6.11 GiB/s |

## 1 GiB JSONL (7.56 M lines)

| question | vex | ripgrep 14.1 | DuckDB 2.0 `read_json_auto` |
|---|---:|---:|---:|
| number of lines with `level = 'ERROR'` | **0.184 s** | 0.254 s | 1.162 s |
| number of `msg =~ 'ERR_(5[0-9]+\|1337) time'` matches | 0.247 s | **0.205 s** | 1.365 s |
| per-service COUNT + AVG for `status >= 500` | **0.578 s** | — | 1.424 s |

## 256 MiB JSONL (1.89 M lines), with jq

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

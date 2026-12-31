<p align="center"><b>English</b> | <a href="README.tr.md">Türkçe</a></p>

<p align="center">
  <img src="docs/assets/banner.svg" alt="vex: don't load your logs, query them" width="100%">
</p>

<p align="center">
  <a href="https://github.com/cagatay005/vex/actions/workflows/ci.yml"><img src="https://github.com/cagatay005/vex/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white" alt="C++20">
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0b1020" alt="Windows | Linux">
  <img src="https://img.shields.io/badge/SIMD-AVX2-338ced" alt="AVX2">
  <img src="https://img.shields.io/badge/regex-JIT%20%E2%86%92%20x86--64-e76624" alt="JIT regex">
  <img src="https://img.shields.io/badge/dependencies-none-00a888" alt="No dependencies">
  <a href="https://github.com/cagatay005/vex/releases/latest"><img src="https://img.shields.io/github/v/release/cagatay005/vex" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="License: MIT"></a>
</p>

**SQL on raw log files, without importing them.** vex is a single executable that queries
gigabytes of JSONL, CSV, plain text or binary telemetry straight from disk.

```console
$ vex "SELECT service, COUNT(*) AS errors, MAX(latency_ms) AS slowest
       FROM 'app_1g.jsonl' WHERE level = 'ERROR'
       GROUP BY service ORDER BY errors DESC LIMIT 3"
service  errors  slowest
-------  ------  -------
notify    85692  4999.95
storage   85431     5000
billing   85415  4999.98
(3 rows)
```

That is 7.6 million lines in 0.2 s on two cores. On a 16-thread Windows 11 machine, the same
kind of query over a 5 GB file takes 0.6 to 0.7 s with the file in memory.

## Install

**Windows** (PowerShell)

```powershell
irm https://raw.githubusercontent.com/cagatay005/vex/main/install.ps1 | iex
```

**Linux** (x86-64)

```sh
curl -fsSL https://raw.githubusercontent.com/cagatay005/vex/main/install.sh | sh
```

The scripts download the latest release, check its SHA-256 and copy one file; no
administrator rights are needed. You can also [download it yourself](#download) or
[build it](#building).

## Three things to try

```sh
# many JSONL files at once
vex "SELECT level, COUNT(*) FROM 'logs/*.jsonl' GROUP BY level"

# CSV by its column names, also with ; from Excel
vex "SELECT city, SUM(amount) AS total FROM 'sales.csv' GROUP BY city ORDER BY total DESC"

# a pipe: '-' is standard input
zcat app.jsonl.gz | vex "SELECT * FROM '-' WHERE msg =~ 'timeout|reset' LIMIT 10"
```

## How fast is it?

<p align="center">
  <img src="docs/assets/benchmark.svg" alt="1 GiB of raw JSONL, seconds for vex, DuckDB and Polars: errors per service 0.18, 1.34, 1.99; regex 0.17, 1.23, 2.08; top 5 0.53, 1.03, 1.80; distinct users 0.71, 1.12, 1.83; average per level 0.73, 1.18, 1.83" width="100%">
</p>

All answers were compared and are equal. The times are for a file that is already in memory;
from disk, the disk sets the pace. [docs/BENCHMARKS.md](docs/BENCHMARKS.md) has the exact
queries and the setup, and [bench/engines.py](bench/engines.py) repeats the measurement.

**When to use something else:** if you query the same data again and again, import it into
[DuckDB](https://duckdb.org). It needs about 2 s for this file and then answers most of these
queries in under 0.1 s. vex also has no joins, subqueries or window functions, and runs only
on x86-64.

## Why vex?

| feature | what it does |
|---|---|
| **Zero setup** | The file is queried where it is, straight from disk. No import, no schema, no index; `vex.exe` is a single file. |
| **Text first, JSON second** | The `ERROR` in `level = 'ERROR'` is searched across the whole file with AVX2; lines without a hit are never parsed. |
| **Lazy parsing** | Only the fields the query needs are read, and parsing stops once the last one is found. |
| **JIT regex** | `msg =~ 'ERR_5[0-9]{2}'` is compiled NFA → DFA → **x86-64 machine code** and run directly. |
| **Vectorized SQL** | `WHERE`, `GROUP BY`, `HAVING`, `DISTINCT`, `COUNT/SUM/AVG/MIN/MAX`, `ORDER BY`, `LIMIT`; blocks of 1024 rows, three-valued logic on bitmaps. |
| **All cores** | The file is split on line boundaries. Results are bit-for-bit independent of the thread count. |
| **Correctness first** | Every fast path is checked against a simple reference engine with randomized queries. |

## The journey of a query

<p align="center">
  <img src="docs/assets/pipeline.svg" alt="From 7,564,147 lines to 1,058,959 candidates, 633,808 parsed lines, 256,087 matches and 5 result rows" width="100%">
</p>

For a query with `level = 'ERROR' AND msg =~ 'ERR_5[0-9]{2}'`, **92% of the lines never
reach the JSON parser**. The shortcut is safe: a JSON string can only be written differently through an escape (such as
`\u0045RROR`), and every escape starts with a backslash, so lines that contain a
backslash are always evaluated in full. Details: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

`vex explain` shows the plan, the fields that will be read, the prefilters and which
engine runs each regex:

<p align="center">
  <img src="docs/assets/windows-explain.png" alt="vex explain output: 486 bytes of JIT-compiled x86-64 code, an 8-state DFA and the prefilters" width="100%">
</p>

The start of the real machine code the JIT emits for this pattern. Every DFA state is
one block of code:

```asm
; state 0: nothing matched yet
 b:  cmp    r8, r9                ; end of text?
 e:  jae    0x1e0                 ;   yes → no match (return 0)
14:  movzx  eax, BYTE PTR [r8]    ; load the next byte
18:  inc    r8
1b:  cmp    eax, 0x45             ; below 'E'?
20:  jb     0xb                   ;   yes → stay in state 0
26:  cmp    eax, 0x46             ; is it 'E'?
2b:  jb     0x36                  ;   yes → state 1 ("E" seen)
31:  jmp    0xb                   ; otherwise state 0
```

## Download

Ready-made binaries are on the [Releases page](https://github.com/cagatay005/vex/releases/latest). Both are single, statically
linked files with nothing to install:

| platform | file | use |
|---|---|---|
| Windows x64 | `vex-<version>-windows-x86_64.zip` | unzip, then run `.\vex.exe` in PowerShell |
| Linux x86-64 | `vex-<version>-linux-x86_64.tar.gz` | `tar -xzf` it, then run `./vex` (any distribution) |

`SHA256SUMS.txt` on the same page lists the checksums of both files.

## Building

Requirements: an x86-64 CPU, CMake 3.20+, a C++20 compiler (MSVC 2022, GCC 11+ or
Clang 14+). Without AVX2, the SSE2 and scalar paths are used automatically.

**Windows (Visual Studio 2022, "x64 Native Tools" prompt or PowerShell)**

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\src\Release\vex.exe --version
```

Every push also builds a `vex.exe` and `vex_tests.exe` as the artifact of the
`windows-mingw-cross` job in GitHub Actions.

**Linux / WSL**

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
sudo cmake --install build   # optional: /usr/local/bin/vex
```

**Cross-compiling for Windows from Linux (MinGW-w64)**

```sh
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j      # build-win/src/vex.exe
```

## Usage

```powershell
vex [options] "<query>"
vex explain "<query>"          # plan, fields, JIT/DFA and prefilters
vex count <file>...            # SIMD line count
vex cpu                        # detected SIMD level
```

| option | meaning |
|---|---|
| `-o, --output=table\|csv\|json\|jsonl` | output format (default `table`) |
| `--format=jsonl\|csv\|tsv\|lines` | force the input format |
| `--engine=row\|vector` | execution engine (default `vector`; `row` is the reference engine) |
| `-j, --threads=N` | number of threads (0 = all cores) |
| `--isa=scalar\|sse2\|avx2` | force a SIMD level |
| `--stats` | print bytes scanned, lines, matches and throughput to stderr |

Environment variables: `VEX_ISA=sse2` selects the SIMD level, `VEX_JIT=0` turns the JIT
off (the DFA interpreter is used instead), `VEX_IO=mmap|read` maps files or reads them in
blocks (the default is `read` on Windows and `mmap` on Linux).

`--stats` measures the query itself; starting and ending the process are not included:

<p align="center">
  <img src="docs/assets/windows-query.png" alt="A GROUP BY query over 1 GiB of JSONL in Windows PowerShell with --stats" width="100%">
</p>

### grep-style use and error messages

`-o jsonl` writes matching records while the file is still being scanned. Syntax and semantic errors point at the exact
spot with `^`:

<p align="center">
  <img src="docs/assets/windows-grep-errors.png" alt="jsonl output and error messages that point at the problem" width="100%">
</p>

### Binary telemetry

Fixed-size records are described by a small text schema (`sensors.bin.schema`); the same
SQL and the same engines apply:

<p align="center">
  <img src="docs/assets/windows-binary.png" alt="GROUP BY and CSV output over a binary telemetry file" width="100%">
</p>

### More examples

```powershell
# nested fields and NULL checks
vex "SELECT http.path, COUNT(*) FROM 'api.jsonl' WHERE http.status >= 500 AND user IS NOT NULL
     GROUP BY http.path ORDER BY 2 DESC LIMIT 10"

# many files at once, and only the busy services
vex "SELECT service, COUNT(*) AS n, COUNT(DISTINCT user_id) FROM 'logs/*.jsonl'
     WHERE level IN ('ERROR', 'FATAL') AND latency_ms BETWEEN 100 AND 5000
     GROUP BY service HAVING n > 1000 ORDER BY n DESC"

# CSV by its column names, including files from Excel (; as the delimiter)
vex "SELECT city, SUM(amount) AS total FROM 'sales.csv' GROUP BY city ORDER BY total DESC"

# a pipe: '-' is standard input
curl.exe -s https://example.com/app.jsonl | vex "SELECT level, COUNT(*) FROM '-' GROUP BY level"

# text functions, and the second page of a result
vex "SELECT substr(ts, 1, 13) AS hour, COUNT(*) FROM 'app.jsonl' WHERE lower(service) = 'auth'
     GROUP BY substr(ts, 1, 13) ORDER BY hour LIMIT 24 OFFSET 24"

# plain-text logs: a single field called `line`
vex "SELECT COUNT(*) FROM 'access.log' WHERE line =~ ' 5[0-9][0-9] '"

# Windows paths can be written as they are
vex "SELECT COUNT(*) FROM 'C:\logs\new\app.jsonl' WHERE level = 'WARN'"

# export as CSV
vex -o csv "SELECT ts, service, latency_ms FROM 'app.jsonl' WHERE latency_ms > 1000" > slow.csv
```

The full query language (types, NULL rules, regex syntax, binary schema format):
[docs/QUERY.md](docs/QUERY.md).

## Input formats

| format | chosen by | fields |
|---|---|---|
| JSONL | `.jsonl`, `.ndjson`, `.json` or `FORMAT jsonl` | JSON keys, nested paths `a.b.c`, the whole line `_line` |
| CSV, TSV | `.csv`, `.tsv` or `FORMAT csv\|tsv` | the columns of the header, the whole record `_line` |
| plain text | any other extension or `FORMAT lines` | `line` |
| binary | `.bin` or `FORMAT binary [SCHEMA 'path']` | the schema's fields (default schema: `<file>.schema`) |

## How correctness is ensured

Every fast path is compared automatically with a simple reference:

- **Vector engine vs row engine** and **1/2/3/7 threads vs one thread:** thousands of
  random queries run on random data with escaped, malformed and CRLF lines; the outputs
  must be byte-for-byte identical.
- **JIT vs DFA vs NFA vs std::regex:** compared on random patterns and texts.
- **AVX2 vs scalar kernels:** compared on random buffers, including alignment and length
  edge cases.
- **JSON extractor:** exercised with randomly corrupted lines under AddressSanitizer.
- **Exact sums:** bit-identical to Python's `math.fsum`.
- **Mutation tests:** bugs injected on purpose were confirmed to be caught by the
  comparison tests.
- **CI:** GCC and Clang with ASan/UBSan, TSan, Windows MSVC and a MinGW build.

The same test suite was also run on a real Windows 11 machine:

<p align="center">
  <img src="docs/assets/windows-tests.png" alt="vex_tests.exe on Windows: 86 tests, 0 failures" width="100%">
</p>

## Known limitations

- Written for x86-64 only. The JIT emits x86-64 code and the SIMD files use x86 intrinsics.
- Windows PowerShell 5.1 passes text between programs as ASCII, so `ç` arrives as `?`. Run
  `$OutputEncoding = [Text.UTF8Encoding]::new()` first. Reading a file directly is always
  faster than piping it.
- CSV files need a header. If nearly every field is quoted, finding the record ends is
  done by one thread, so such files gain less from many cores.
- If a file is truncated while vex reads it (log rotation), vex stops with an error and exit
  code 1 instead of crashing or printing an incomplete result as if it were complete.
- Text must be UTF-8 (with or without a byte order mark). UTF-16 files, such as those
  written by `>` in PowerShell 5.1, are rejected with an error; convert them with
  `Get-Content in.jsonl | Set-Content -Encoding UTF8 out.jsonl`.
- Expressions may nest parentheses, `NOT` and unary minus up to 64 levels and be at most
  256 levels deep; `AND`/`OR` chains of any length are fine. Regex groups nest up to 64
  levels.
- Regex: no backreferences, lookaround or `\b`. `^`/`$` only work at the start/end of the
  pattern (or of a top-level alternative). `.` matches one UTF-8 character; `\w \d \s`
  are ASCII only.
- `-o csv`, `-o json` and `-o jsonl` stream rows to the output as they are found, with
  memory that does not grow with the result, unless the query has aggregates or `ORDER BY`.
  Those queries, and the `table` output, collect their result in memory first.
- `GROUP BY` and `COUNT(DISTINCT x)` hold every different value in memory: about 0.8 KB
  per group, so grouping by a nearly unique field of a huge file needs gigabytes.
- Integers up to 2^64 − 1 (such as 64-bit IDs) keep every digit in comparisons,
  `GROUP BY`, `ORDER BY`, `MIN`/`MAX`/`SUM` and the output. Arithmetic (`+ - * /`)
  and `AVG` compute with doubles, so their results beyond 2^53 are rounded.
- The malformed-line count in `--stats` only covers lines that were read; lines the
  prefilter never looked at are not counted.

## Layout

```
include/vex/   interfaces: io, simd, scan, json, query, regex, jit, exec, util
src/           implementation and CLI
tests/         dependency-free test harness, unit and differential tests
tools/         JSONL and binary telemetry generators, release-notes script
bench/         line counting, regex engines, query engines, comparisons with other tools
docs/          query language, architecture, benchmarks, roadmap (Turkish in docs/tr/), README images
cmake/         MinGW-w64 toolchain file
```

## License

vex is released under the [MIT License](LICENSE). Copyright (c) 2026 Mustafa Çağatay Özdem.

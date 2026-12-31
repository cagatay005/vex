# Roadmap

[Türkçe](tr/ROADMAP.md)

The project grew in small, tested commits. Every stage ended with a working `vex`
command.

## Stage 0: Skeleton
- [x] CMake project, compiler warnings, sanitizer option
- [x] Small dependency-free test harness + CTest
- [x] GitHub Actions: GCC/Clang, ASan/UBSan, TSan, Windows MSVC, MinGW

## Stage 1: Zero-copy I/O and SIMD line scanning
- [x] `MappedFile`: RAII file mapping with `mmap` + `madvise`
- [x] Newline counting kernels: scalar (SWAR), SSE2, AVX2
- [x] Run-time CPU feature detection and kernel selection
- [x] `find_newline` + `LineReader` (CRLF aware)
- [x] `vex count <file>`
- [x] JSONL log generator and a comparison with `wc -l`

## Stage 2: Query language
- [x] Lexer: keywords, identifiers, literals, `=~` `!~`
- [x] Parser: `SELECT ... FROM ... WHERE ... GROUP BY ... ORDER BY ... LIMIT`
- [x] AST and error messages that point at the problem with `^`
- [x] `vex explain`

## Stage 3: Lazy JSONL parsing
- [x] AVX2 scanning for quotes/escapes and structural characters
- [x] An extractor that pulls only the wanted (possibly nested) keys and stops once found
- [x] Number parsing with Clinger's fast path + `from_chars`, JSON grammar check
- [x] Malformed lines are skipped and counted instead of failing; random corruption test

## Stage 4: Execution engine v1
- [x] Three-valued logic, numeric conversion rules
- [x] `COUNT`, `SUM`, `AVG`, `MIN`, `MAX`
- [x] Open-addressing `GROUP BY` hash table
- [x] `ORDER BY` (alias / column number / expression) + `LIMIT`
- [x] table / csv / json / jsonl output

## Stage 5: Regex (reference engine)
- [x] UTF-8 aware parser, `(?i)`, anchors
- [x] Thompson NFA and set simulation
- [x] DFA with byte classes, state limit
- [x] Required-literal prefilter + AVX2 substring search
- [x] Randomized comparison test against `std::regex`

## Stage 6: JIT regex
- [x] Tiny x86-64 assembler (encodings checked with `objdump`)
- [x] DFA → machine code
- [x] W^X executable memory (`mmap`/`mprotect`, `VirtualAlloc`/`VirtualProtect`)
- [x] Randomized test against the NFA

## Stage 7: Vectorized execution
- [x] Blocks of 1024 rows, three-valued filters as bitmaps
- [x] AVX2 comparisons for numeric filters
- [x] Two-phase lazy extraction, column-wise aggregates
- [x] Line prefilter and match-first scanning
- [x] Randomized query test against the row engine (verified by mutation testing)

## Stage 8: Parallelism
- [x] Chunking on line/record boundaries, work queue
- [x] Merging in input order, exactly rounded sums
- [x] Thread-count independence test, ThreadSanitizer

## Stage 9: Binary telemetry
- [x] Text schema format, 10 numeric types, padding
- [x] Querying binary sources with the same engines
- [x] Binary telemetry generator

## Stage 10: Platforms and measurements
- [x] Native Windows support (file mapping, JIT memory, UTF-8 command line)
- [x] MinGW toolchain and Windows CI
- [x] Comparison with ripgrep / jq / DuckDB (`docs/BENCHMARKS.md`)

## Stage 11: Everyday queries (1.2)
- [x] `ORDER BY` + `LIMIT` in memory bounded by the limit
- [x] `IN`, `BETWEEN`, `HAVING`, `DISTINCT`, `COUNT(DISTINCT x)`
- [x] Several files in one query (`'logs/*.jsonl'`)

## Stage 12: More inputs (1.3)
- [x] Standard input and pipes, read in blocks
- [x] CSV and TSV

## Stage 13: Speed on Windows (1.4)
- [x] Block reads with `ReadFile` instead of mapping
- [x] Flat tables for `COUNT(DISTINCT x)`
- [x] `lower()`, `upper()`, `length()`, `substr()`, `OFFSET`

## Ideas for later
- Less memory for `GROUP BY` with millions of groups
- Block reads for CSV files without quotes
- Teddy-like SIMD multi-literal search for prefilters with several literals
- AArch64 (NEON) kernels and JIT

# Architecture

[Türkçe](tr/ARCHITECTURE.md)

```
query text ──► query::tokenize ──► query::parse ──► AST
                                                    │
                                     exec::make_plan (semantic checks, field slots,
                                     regex compilation, ORDER BY resolution)
                                                    │
file ──► io::MappedFile (mmap) ───► exec::execute ──┤
                                     │  split into chunks (split_lines / split_records)
                                     │  each chunk on a worker thread:
                                     │    scan_vector (default) or scan_rows (reference)
                                     │  merge partial results in input order
                                     ▼
                              exec::finalize (aggregate outputs, sorting, LIMIT)
                                     ▼
                              exec::render (table / csv / json / jsonl)
```

## Modules

| module | responsibility |
|---|---|
| `io` | Read-only file mapping: `mmap` + `madvise` on Linux, `CreateFileMapping` on Windows; file patterns; standard input |
| `simd` | Newline counting/finding and substring search kernels: scalar (SWAR), SSE2, AVX2; chosen at run time |
| `scan` | Zero-copy line reader (CRLF aware) |
| `csv` | Record splitting, header and field extraction |
| `json` | Lazy field extractor, escape decoding, fast number parsing |
| `query` | Lexer, recursive-descent parser, AST, errors with positions |
| `regex` | Parser, Thompson NFA, DFA by subset construction, required literal, JIT |
| `jit` | Tiny x86-64 assembler and W^X executable memory |
| `exec` | Value model, planner, row and vector engines, GROUP BY table, aggregates, binary schema, output |

## SIMD kernels and dispatch

AVX2 code lives only in the `*_avx2.cpp` files, compiled with `-mavx2` (`/arch:AVX2` on
MSVC). Everything else is compiled for baseline x86-64 (SSE2). `simd::detect_isa()` uses
CPUID to check for AVX2 and that the operating system saves the YMM state (XGETBV).

The AVX2 files use no `std::` templates and no shared inline functions, because the
linker could pick the AVX2-compiled copy of such a function and run it on an older CPU.
Bit operations therefore go through the `static inline` helpers in `util/platform.hpp`.

- **Newline counting:** the `cmpeq` result (-1 on a match) is subtracted from a byte
  accumulator and folded with `sad_epu8` every 255 rounds; 64 bytes per round.
- **Substring search:** the needle's first and last bytes are compared at 32 candidate
  positions at once; only candidates where both match are verified with `memcmp`.
- **JSON scanning:** the pairs `{`/`[` and `}`/`]` differ only in bit 5; clearing that bit
  turns each pair into a single comparison.

## Lazy JSON extractor

The wanted field paths are kept in a trie. The parser only reads object keys. The value
of an unwanted key is skipped with AVX2 scans for quotes, escapes and structural
characters, without validating it. Once every wanted field was found, the rest of the
line is never read. Damage met while parsing marks the line as malformed.

Numbers use Clinger's fast path: with at most 19 digits, an integer mantissa that fits
in 2^53 and a power of ten of at most 22, a single division gives the exact result.
Everything else goes to `std::from_chars` after the JSON number grammar was checked;
`nan`, `inf` and `1e999` are not accepted as numbers.

## CSV

A newline inside a quoted field does not end a record, so CSV cannot simply be cut at any
newline. `csv::split` walks the record ends once: text without quotes is skipped with
`memchr`, and only records containing a quote are parsed. The rule for where a record ends
looks only forward from the previous end, so every way of cutting the input gives the same
records. Chunks without any quote use the same line-based paths as JSONL.

A value differs from its raw text only where `""` stands for `"`, so a prefilter literal
without a quote must appear verbatim in the record.

## Reading files

On Linux files are mapped. On Windows a mapping is expensive: every 4 KiB page faults on
first use, and unmapping a large file takes long after the query is done, on one thread.
There each worker opens the file itself and reads its byte range into a reused 1 MiB buffer
(`scan_disk` in `executor.cpp`). A range stands for the lines that *start* in it: the worker
skips the line that began before the range and reads on to the end of its last line, so no
pass over the file is needed to divide it. CSV files are always mapped, because where a
record starts depends on the quotes before it.

## Standard input

`io::StandardInput` reads on its own thread. `execute_pipe` takes whatever has arrived,
cuts it after the last complete record and runs it like a small file; partial results are
merged in order. Blocks grow by themselves when data arrives faster than it is processed.

## Line prefilter (match-first scanning)

`exec/line_filter.cpp` collects literals that a line must contain from the top-level AND
conjuncts of WHERE:

- `field = 'text'`, when the text is not a number,
- `field =~ pattern`, `LIKE`, `CONTAINS`, when the pattern's required literal does not
  look like a number,
- the same conditions on `_line` / `line`.

**Why is this safe?** A JSON string value appears verbatim in its line unless the line
uses escapes, and every escape starts with a backslash. So a literal derived from a field
value may only reject lines that contain no backslash at all.

Number-like literals are skipped because `500` may be written as `5e2` in the line.
Booleans, objects and arrays appear verbatim in the line anyway.

The vector engine searches this literal across the whole chunk instead of line by line.
It cuts out only the lines around a hit (or around a backslash) and never splits the
lines in between. When a line count is requested, the regions in between are counted
with SIMD.

## Regex → DFA → x86-64

1. **Parser:** a class is "a set of ASCII bytes plus a multi-byte part", where the
   multi-byte part is one of none, all, these sequences, or all except these. This makes
   `.` and `[^ç]` correct at the UTF-8 character level.
2. **Thompson NFA:** byte, split and two kinds of accepting states, "now" and "at end of
   input" (`$`). Unanchored alternatives start from an "any byte" loop that returns to
   itself on every byte, so search semantics are built into the automaton.
3. **DFA:** built by subset construction. Bytes that behave the same in every NFA byte
   set share one class (usually 5-20 classes instead of 256). Accepting and dead states
   are absorbing. If the DFA would exceed 4096 states it is not built and the NFA is used.
4. **JIT:** every DFA state is one block of code: an end-of-input check, a byte load, an
   increment and a binary search over byte ranges that jumps to the next block. Accepting
   becomes `return 1` and a dead state `return 0`. Only `r8`, `r9` and `eax` are used;
   they are caller-saved in both SysV and Win64, so the function is a leaf that never
   touches the stack and adapts to either calling convention with its first two `mov`s.
   Memory is allocated RW, the code is copied in, and then it is made RX.

## Engines

- **Row engine (`row_engine.cpp`):** the reference engine, one record at a time and easy
  to read.
- **Vector engine (`vector_engine.cpp`):** works on blocks of 1024 records. WHERE yields
  a "true" and a "false" bitmap; NULL is whatever is in neither. Rules:
  - `AND`: the right side is evaluated only where the left side is not FALSE.
  - `OR`: the right side is evaluated only where the left side is not TRUE.
  - `NOT`: swaps the two bitmaps.
  - `field op number`: an AVX2 `cmp_pd` over the block's column.

  The remaining fields are read only for rows that passed the filter. Aggregates are
  updated column by column; every aggregate state still sees its values in input order.

## ORDER BY with LIMIT

The vector engine, the merge of partial results and the aggregate output keep only the
best `k` rows (`exec/top_rows.hpp`). Rows are collected in input order and cut back to `k`
with a stable sort whenever `2k + 1024` have piled up. After the first cut, a row that is
not better than the current `k`-th one is dropped after evaluating just its sort columns.
The row engine still sorts everything, so the tests can compare the two.

## Determinism

Results must not depend on the engine or the thread count. This is a design rule:

- Partial results are merged in input order, so the order in which groups were first
  seen and the rows kept by LIMIT are preserved.
- SUM/AVG use Shewchuk's exact summation (`ExactSum`, bit-identical to Python's
  `math.fsum`), so the order of additions does not change the result.
- Sorting is stable.

The tests check this rule with random queries on every build.

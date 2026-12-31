# Changelog

All notable changes to vex are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and versions follow
[Semantic Versioning](https://semver.org/).

## [1.4.0] - 2026-12-31

### Added
- Text functions: `lower(x)`, `upper(x)`, `length(x)` and `substr(x, start, length)`. They
  work on UTF-8 characters and can be used anywhere in a query.
- `OFFSET n` skips result rows, usually after `LIMIT`.
- `VEX_IO=mmap|read` chooses how files are read.

### Changed
- On Windows, files are read in blocks with `ReadFile` instead of being mapped. Queries on
  a 5 GB file took 1.6 to 2.3 times less time on a 16-thread Windows 11 machine, for
  example 0.63 s instead of 1.43 s. CSV files are still mapped.
- `COUNT(DISTINCT x)` is faster and needs less memory: 0.7 s instead of 1.5 s for 8.4
  million rows on two cores.

## [1.3.1] - 2026-12-31

### Fixed
- `ORDER BY` on a CSV column with zero-padded values put them after all other numbers:
  hours came out as 10, 11, 07, 08, 09. They are now sorted by value.
- The documentation said that only strings which are JSON numbers compare as numbers.
  Strings with leading zeros do too (`"08" >= 8`), and this is now documented and tested.

## [1.3.0] - 2026-12-31

### Added
- Standard input: `FROM '-'` (and `vex count -`) reads from a pipe, for example
  `zcat app.jsonl.gz | vex "SELECT ... FROM '-'"`. Memory stays bounded, `LIMIT` ends the
  query without waiting for the producer, and with `-o jsonl` or `-o csv` rows of a live
  stream (`tail -f`) appear as they arrive.
- CSV and TSV input. The header names the columns, the delimiter (`,` `;` tab `|`) is
  detected, and quoted fields may contain delimiters and newlines. Several files may
  order their columns differently.

### Changed
- `.csv` and `.tsv` files are read as tables. They used to be plain text with the single
  field `line`; `FORMAT lines` still does that.

## [1.2.0] - 2026-12-31

### Added
- File patterns: `FROM 'logs/*.jsonl'` reads every matching file in one query, in path
  order. `*` and `?` work in any part of the path, also in `vex count`, and in
  PowerShell, which does not expand them itself.
- `IN (...)`, `BETWEEN ... AND ...` and their `NOT` forms.
- `HAVING`, which may also use the aliases of selected columns.
- `SELECT DISTINCT` and `COUNT(DISTINCT x)`.

These words are not reserved: fields named `in`, `between`, `having` or `distinct` keep
working.

### Changed
- `ORDER BY` with `LIMIT` keeps only the best rows instead of sorting all of them. The
  slowest 3 of 2.2 million lines (300 MB) took 4.2 s and 812 MB of memory before, and
  take 0.2 s and about 1 MB now.
- Grouping uses somewhat less memory.

## [1.1.1] - 2026-12-31

### Fixed
- A UTF-8 byte order mark at the start of a file, which PowerShell 5.1 and some editors
  add, made the first JSONL record malformed, so it was missing from the result. The
  mark is now skipped, in data files and in binary schema files.
- UTF-16 text, which `>` writes in PowerShell 5.1, gave an empty result with exit code 0
  and a wrong line count in `vex count`. It is now an error with exit code 1 that says
  how to convert the file.

## [1.1.0] - 2026-12-22

### Added
- `-o csv`, `-o json` and `-o jsonl` write rows while the file is still being scanned
  when the query has no aggregates and no `ORDER BY`. Rows keep their input order for
  every thread count, and memory no longer grows with the result (a 1 GiB projection:
  2.7 GiB peak heap before, about 43 MiB now).
- Integers beyond 2^53 and up to 2^64 − 1, such as 64-bit IDs and nanosecond
  timestamps, keep their exact value in comparisons, `GROUP BY`, `ORDER BY`, `MIN`,
  `MAX`, `SUM` and every output format. This covers JSON numbers, query literals and
  `u64`/`i64` binary fields.
- English documentation by default, with the Turkish version in `README.tr.md` and
  `docs/tr/`.
- MIT license.
- Ready-made Linux and Windows binaries on the GitHub Releases page.

### Fixed
- A rare literal combined with many lines that contain `\` made scanning quadratic:
  `level = 'FATAL'` on 256 MiB took tens of seconds and now takes about 0.05 s.
- A failed write (for example to a full disk) ended with exit code 0 and a truncated
  result. vex now stops, reports the error and exits with code 1.
- Distinct integers above 2^53 fell into one `GROUP BY` group and compared equal.
- A file truncated while vex was reading it (log rotation) killed vex with SIGBUS. vex
  now stops with an error and exit code 1, and never prints the incomplete result as
  if it were complete.
- Deeply nested expressions or regex groups overflowed the stack. Nesting is now
  limited with a clear error message (see below).

### Changed
- Parentheses, `NOT` and unary minus nest up to 64 levels and an expression is at most
  256 levels deep; regex groups nest up to 64 levels. `AND`/`OR` chains are built as
  balanced trees, so chains of thousands of terms work.
- `-o jsonl`, `-o csv` and `-o json` output is written through a checked buffer;
  a closed pipe (`| head`) ends quietly with exit code 1.

## 1.0.0 - 2026-12-21

First release.

### Added
- SQL over raw files without loading them: `SELECT`, `WHERE`, `GROUP BY`, `ORDER BY`,
  `LIMIT`, `COUNT`, `SUM`, `AVG`, `MIN`, `MAX`, `LIKE`, `CONTAINS` and regex matching
  (`=~`, `!~`) with SQL three-valued logic.
- Inputs: JSONL with nested fields, plain-text lines and fixed-size binary records
  described by a text schema.
- Memory-mapped files, AVX2/SSE2 kernels chosen at run time, a lazy JSON extractor,
  a line prefilter that searches literals across the whole block, and a vectorized
  engine that works on 1024 rows at a time.
- Regex engine with a Thompson NFA, a DFA and an x86-64 JIT compiler.
- Parallel execution with results that do not depend on the thread count, and exactly
  rounded `SUM`/`AVG`.
- Output as a table, CSV, JSON or JSONL; `vex explain`, `vex count` and `--stats`.
- Linux and Windows (MSVC and MinGW) builds with CI, sanitizers and differential tests.

[1.4.0]: https://github.com/cagatay005/vex/releases/tag/v1.4.0
[1.3.1]: https://github.com/cagatay005/vex/releases/tag/v1.3.1
[1.3.0]: https://github.com/cagatay005/vex/releases/tag/v1.3.0
[1.2.0]: https://github.com/cagatay005/vex/releases/tag/v1.2.0
[1.1.1]: https://github.com/cagatay005/vex/releases/tag/v1.1.1
[1.1.0]: https://github.com/cagatay005/vex/releases/tag/v1.1.0

# vex query language

[Türkçe](tr/QUERY.md)

## Grammar

```
SELECT [DISTINCT] ( * | expression [AS name] , ... )
FROM 'file' [FORMAT jsonl|csv|tsv|lines|binary] [SCHEMA 'schema-file']
[WHERE condition]
[GROUP BY expression , ...]
[HAVING condition]
[ORDER BY expression [ASC|DESC] , ...]
[LIMIT n]
[OFFSET n]
```

Keywords are case-insensitive. Text after `--` is a comment up to the end of the line.
Parentheses, `NOT` and unary minus may nest up to 64 levels and an expression may be up
to 256 levels deep; longer `AND`/`OR` chains are always fine (they are built balanced).

## Values and fields

| written as | meaning |
|---|---|
| `42`, `3.5`, `1e3` | number (double; integers up to 2^64 − 1 stay exact, see below) |
| `'text'` or `"text"` | string; `''` or `\'` is a quote, `\\` a backslash, `\n` `\t` control characters. Any other `\x` sequence is kept as written, so regex escapes (`'\d+'`) survive |
| `TRUE`, `FALSE`, `NULL` | booleans and NULL |
| `level`, `http.status` | field; dots descend into nested JSON objects |
| `` `odd key` `` | a key containing spaces or special characters |
| `_line` | the whole raw line (JSONL and plain text) |
| `line` | the single field of the plain-text format |

Paths in `FROM` and `SCHEMA` are taken literally: the `\n` in `'C:\logs\new.jsonl'`
does not become a newline. Only `''` turns into a single quote.

`FROM` may name several files with a pattern: `*` stands for any run of characters and
`?` for one, in any part of the path (`'logs/2026-*/app-?.jsonl'`). They never match a
`/` (or `\` on Windows) or a leading dot. The files are read in path order (byte order,
so `app-10` comes before `app-2`), as if they were one file. A pattern that matches
nothing is an error, and a file whose name really contains the pattern is used as it is.
Patterns for binary files need an explicit `SCHEMA`.

`FROM '-'` reads standard input. It is taken as JSONL unless `FORMAT` says otherwise;
binary data needs a `SCHEMA`.

Numbers are doubles, which hold every integer up to 2^53. Integers beyond that, up to
2^64 − 1 in magnitude (64-bit IDs, nanosecond timestamps, `u64`/`i64` binary fields),
also keep their exact value: comparisons, `GROUP BY`, `ORDER BY`, `MIN`, `MAX`, `SUM`
and every output format use it, so `9007199254740993` and `9007199254740992` are
different values. Arithmetic and `AVG` compute with doubles.

How JSON values are converted: number → number, string → string (escapes decoded,
`\u00e7` included), `true/false` → boolean, `null` and missing fields → NULL, objects
and arrays → their raw JSON text.

Text files are read as UTF-8. A UTF-8 byte order mark at the start of the file is
skipped. A file that starts with a UTF-16 mark (what `>` writes in PowerShell 5.1) is
rejected with an error instead of giving an empty result.

## Operators (by precedence, lowest first)

| operator | description |
|---|---|
| `OR` | |
| `AND` | |
| `NOT` | |
| `= != <> < <= > >=` | comparison (`==` is accepted too) |
| `=~` `!~` | regex matches / does not match (the pattern may occur anywhere) |
| `CONTAINS`, `NOT CONTAINS` | substring test |
| `LIKE`, `NOT LIKE` | SQL LIKE: `%` any run, `_` one character, the whole text must match |
| `x IN (a, b, ...)`, `NOT IN` | the same as `x = a OR x = b OR ...`; long lists of constants are fast |
| `x BETWEEN a AND b`, `NOT BETWEEN` | the same as `x >= a AND x <= b` (both ends included) |
| `IS NULL`, `IS NOT NULL` | |
| `+ -` | addition, subtraction |
| `* /` | multiplication, division (division by zero gives NULL) |
| `-x` | negation |

The right side of `=~`, `!~` and `LIKE` must be a string literal, so the pattern is
compiled once when the query starts.

### NULL and type rules

- vex uses SQL's three-valued logic: a comparison involving NULL is NULL. `WHERE` only
  keeps rows that are TRUE. `NOT NULL` is NULL, `FALSE AND NULL` is FALSE, `TRUE OR NULL`
  is TRUE.
- If both sides convert to numbers, the comparison is numeric. Strings that are a
  complete JSON number count as numbers: `"500" = 500` is true.
  Leading zeros are accepted, so `"08" >= 8` and `"007" = 7` are true as well. To compare
  a code as text, quote it: `code = '007'` does not match `"7"`.
- Two strings compare byte by byte (`'10' < '9'`).
- Types that cannot be compared (a non-numeric string and a number, or a boolean and a
  number) give FALSE for `=` and TRUE for `!=`; ordering operators give NULL.
- `x NOT IN (1, NULL)` is never TRUE, as in SQL: the comparison with NULL is unknown.
- Regex, LIKE and CONTAINS test numbers and booleans through their text form
  (`status =~ '^5'`).

## Functions

| function | result |
|---|---|
| `lower(x)`, `upper(x)` | `x` in lower / upper case |
| `length(x)` | number of characters |
| `substr(x, start)`, `substr(x, start, length)` | part of `x`; the first character is 1, and a negative `start` counts from the end (`-1` is the last one). `substring` is the same |

They work on UTF-8 characters. Numbers and booleans are used through their text form, and
NULL gives NULL. The case functions cover Latin, basic Greek and Cyrillic letters without
language rules: `lower('I')` is `i`, `lower('İ')` is `i` and `upper('ı')` is `I`. A field
named `length` keeps working; only `length(` is the function.

`WHERE lower(level) = 'error'` has to parse every line. `level =~ '(?i)^error$'` gives the
same rows and is faster.

## Aggregates

| function | result |
|---|---|
| `COUNT(*)` | number of rows |
| `COUNT(x)` | number of rows where `x` is not NULL |
| `COUNT(DISTINCT x)` | number of different values of `x`, not counting NULL |
| `SUM(x)`, `AVG(x)` | exactly rounded sum / average over values that convert to numbers; NULL if there are none |
| `MIN(x)`, `MAX(x)` | numeric order if any numeric value was seen, otherwise the byte order of strings |

- In a query with aggregates, every field used outside an aggregate must appear in
  `GROUP BY` exactly as written. `SELECT a + 1 ... GROUP BY a + 1` is valid.
- An aggregate query without `GROUP BY` returns one row even on empty input
  (`COUNT(*) = 0`).
- `HAVING` filters groups after aggregation. It may use aggregates (selected or not),
  `GROUP BY` expressions and aliases from `SELECT`:
  `SELECT service, COUNT(*) AS n ... GROUP BY service HAVING n > 100`.
- `SELECT DISTINCT` drops repeated result rows, keeping the first of each. Its `ORDER BY`
  may only use selected columns.
- `GROUP BY` and `DISTINCT` tell the number `500` and the string `"500"` apart, although
  `=` treats them as equal. `1` and `1.0` are the same value.
- Without `ORDER BY`, groups come out in the order they were first seen.

## ORDER BY and LIMIT

`ORDER BY` accepts:

- an alias (`ORDER BY n DESC`),
- a column number (`ORDER BY 2`),
- an expression identical to one in SELECT,
- any other expression (computed as a hidden column).

Sorting is stable. NULLs go last in both directions. Order across types: false < true <
numbers < strings. With `LIMIT`, only the best rows are kept in memory. Without `ORDER BY`, scanning stops as soon as `LIMIT` is reached.

`OFFSET n` skips the first `n` rows of the result; `LIMIT 10 OFFSET 20` gives rows 21 to 30.
The skipped rows still have to be found.

## Regular expressions

| syntax | meaning |
|---|---|
| `abc`, `\.`, `\\`, `\t`, `\n`, `\xHH` | literals |
| `.` | any UTF-8 character |
| `[abc]`, `[a-z]`, `[^0-9]`, `[çğış]` | character classes; ranges must be ASCII |
| `\d \w \s`, `\D \W \S` | ASCII digit / word / space and their complements |
| `( )`, `(?: )` | grouping |
| `a\|b` | alternation |
| `* + ? {n} {n,} {n,m}` | repetition; a trailing `?` (lazy) is accepted and does not change the result |
| `^`, `$` | start / end of the pattern or of a top-level alternative |
| `(?i)` | at the very start: ASCII case-insensitive |

Not supported (with a clear error message): backreferences, lookaround, `\b`, `^`/`$`
inside a group. Groups nest up to 64 levels.

The engine is chosen automatically. The literal every match must contain is searched
with SIMD first. Then the DFA's x86-64 JIT code runs; without a JIT the table DFA is
used, and if the DFA would be too large (more than 4096 states) an NFA simulation.
`vex explain` shows which path was chosen.

## CSV

`.csv` and `.tsv` files (or `FORMAT csv` / `FORMAT tsv`) follow RFC 4180:

- The first record is the header. Its names are used as they are, with backticks if
  needed (`` `unit price` ``); `user.name` is the column with that name. A column without
  a name is called `column<N>`, and repeated names become `x`, `x_2`, ... Files without a
  header are not supported.
- The delimiter is the most frequent one of `,` `;` tab `|` in the header. `FORMAT tsv`
  always uses a tab.
- A quoted field may contain delimiters, newlines and `""` for a quote. It may be up to
  1 MiB long.
- An empty field is NULL; `""` is an empty string.
- A field that is a JSON number is a number, quoted or not, so `1.50` reads as `1.5`.
  Codes stay text and keep their digits: `007`, `12e4` and integers of 2^64 and more. So do `true` and `false`:
  compare them with `'true'`. Decimal commas (`12,5`) are text as well.
- `ORDER BY` places zero-padded values such as `08` among the numbers.
- Records with more or fewer fields than the header, or with text after a closing quote,
  are malformed: they are skipped and counted. Blank lines are ignored.
- With several files, columns are matched by name; a column that a file lacks is NULL
  there. A column that no file has is an error.
- `SELECT *` returns all columns, `_line` the raw record.

## Binary schema file

```
# comment
record 24        # optional: record size (default: sum of the fields)
ts        u64
sensor    u16
temp      f32
humidity  f32
status    u8
battery   u8
skip      4      # padding bytes
```

Types: `u8 i8 u16 i16 u32 i32 u64 i64 f32 f64` (little-endian). Every field reads as a
number; NaN reads as NULL. A partial record at the end of the file is skipped and counted
as malformed. `SELECT *` returns every field of the schema.

## Output formats

- `table`: for people. Numbers are printed with at most 6 decimals, very long cells are
  shortened, columns are aligned by UTF-8 display width.
- `csv`: RFC 4180 quoting, full precision; NULL becomes an empty cell.
- `json` (array) and `jsonl` (one object per line): full precision; NULL becomes `null`.

Without aggregates and `ORDER BY`, `csv`, `json` and `jsonl` rows are written while the
file is being scanned, in input order. If the output cannot be written (for example
because the disk is full), vex stops and exits with code 1.

#pragma once

#include "vex/exec/executor.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace vex::exec {

enum class OutputFormat { Table, Csv, Json, Jsonl };

// Parses "table", "csv", "json" or "jsonl". Returns false for anything else.
bool parse_output_format(std::string_view name, OutputFormat& out) noexcept;

// Renders a result. Tables are for people (numbers rounded to 6 decimals, very long
// cells shortened); CSV and JSON keep full precision and full text.
std::string render(const ResultTable& table, OutputFormat format);

// Writing the output failed (disk full, closed pipe, ...). `code()` is the errno.
class WriteError : public std::runtime_error {
public:
    explicit WriteError(int error);
    int code() const noexcept { return code_; }

private:
    int code_;
};

// Writes a result row by row. CSV, JSON and JSONL rows go out as they are added
// (through a small buffer), so memory does not grow with the output; a table
// needs every row for its column widths and is written by finish(). Every write
// is checked: a failure throws WriteError.
class ResultWriter {
public:
    ResultWriter(std::FILE* out, OutputFormat format, std::vector<std::string> columns);
    void add(std::vector<Cell>&& row);
    void flush();  // writes the rows added so far (not for tables); throws WriteError
    void finish(); // writes the rest and flushes; throws WriteError on failure

private:
    void flush_buffer();
    static constexpr std::size_t kFlushBytes = 1 << 16;
    std::FILE* out_;
    OutputFormat format_;
    ResultTable table_; // columns; rows only for tables
    std::string buffer_;
    std::size_t rows_ = 0;
};

// Renders and writes a whole result; throws WriteError on failure.
void write_result(const ResultTable& table, OutputFormat format, std::FILE* out);

// Display width of UTF-8 text in terminal columns (code points; no East Asian width).
std::size_t display_width(std::string_view text) noexcept;

} // namespace vex::exec

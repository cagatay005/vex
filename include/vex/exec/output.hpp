#pragma once

#include "vex/exec/executor.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace vex::exec {

enum class OutputFormat { Table, Csv, Json, Jsonl };

// Parses "table", "csv", "json" or "jsonl". Returns false for anything else.
bool parse_output_format(std::string_view name, OutputFormat& out) noexcept;

// Renders a result. Tables are for people (numbers rounded to 6 decimals, very long
// cells shortened); CSV and JSON keep full precision and full text.
std::string render(const ResultTable& table, OutputFormat format);

void write_result(const ResultTable& table, OutputFormat format, std::FILE* out);

// Display width of UTF-8 text in terminal columns (code points; no East Asian width).
std::size_t display_width(std::string_view text) noexcept;

} // namespace vex::exec

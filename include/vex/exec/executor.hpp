#pragma once

#include "vex/csv/csv.hpp"
#include "vex/exec/aggregate.hpp"
#include "vex/exec/group_table.hpp"
#include "vex/exec/plan.hpp"
#include "vex/exec/value.hpp"
#include "vex/json/extract.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vex::exec {

enum class Engine { Row, Vector };

const char* engine_name(Engine engine) noexcept;

struct ExecOptions {
    Engine engine = Engine::Vector;
    unsigned threads = 0;                        // 0 = one per hardware thread
    std::size_t min_bytes_per_thread = 1 << 20; // smaller inputs use fewer threads
    std::size_t read_block = std::size_t{1} << 20; // for Input::on_disk
    bool count_records = true; // exact ExecStats::records even when lines are skipped unread
};

struct ExecStats {
    std::uint64_t bytes = 0;
    std::uint64_t records = 0;   // lines (or binary records) looked at
    std::uint64_t malformed = 0; // JSONL lines that were not objects or were broken
    std::uint64_t matched = 0;   // records that passed WHERE
};

struct ResultTable {
    std::vector<std::string> columns;
    std::vector<std::vector<Cell>> rows;
};

// What one scan over a part of the input produces; partials of consecutive chunks
// are merged in input order, so results do not depend on the number of threads.
struct Partial {
    ExecStats stats;
    GroupTable groups;                       // aggregate queries
    std::vector<std::vector<AggState>> aggs; // [group][aggregate]
    std::vector<std::vector<Cell>> rows;     // projection queries, all output columns
    bool stopped_early = false;              // LIMIT reached without ORDER BY
};

// Converts an extracted JSON value into a runtime value, unescaping into `scratch`.
Value to_value(const json::RawValue& raw, std::string& scratch);

// The value of a CSV field, unescaped into `scratch` if needed. An empty field is NULL,
// "" is an empty string. A JSON number is a number, quoted or not, except where that
// would garble an identifier: 007, integers of 2^64 and more, and forms like 12e4.
Value csv_value(const csv::RawField& field, std::string& scratch);

// How the records of one CSV file relate to a plan.
struct CsvLayout {
    char delimiter = ',';
    std::size_t columns = 0;
    std::vector<int> slot_column; // plan field slot -> column, -1 if the file lacks it
};

// Reads one field of a binary record; NaN becomes NULL.
Value binary_value(const char* record, const BinaryField& field);

// Scans blocks of whole records one after the other into the same Partial. Reusing one
// scanner keeps its column buffers.
class RecordScanner {
public:
    virtual ~RecordScanner() = default;
    // Nothing of `data` is referenced after the call.
    virtual void scan(std::string_view data) = 0;
};

std::unique_ptr<RecordScanner> make_row_scanner(const Plan& plan, Partial& out,
                                                const CsvLayout* layout);
std::unique_ptr<RecordScanner> make_vector_scanner(const Plan& plan, Partial& out,
                                                   bool count_records, const CsvLayout* layout);

// Scans `data` record by record with the reference (row-at-a-time) engine.
// CSV sources need the `layout` of the file; `data` starts after the header.
void scan_rows(const Plan& plan, std::string_view data, Partial& out,
               const CsvLayout* layout = nullptr);

// Same contract as scan_rows, with the batched (vectorized) engine.
void scan_vector(const Plan& plan, std::string_view data, Partial& out, bool count_records = true,
                 const CsvLayout* layout = nullptr);

// Merges `from` into `into` (`from` covers input that comes after `into`).
void merge_partial(const Plan& plan, Partial& into, Partial&& from);

// Turns a partial into the final table: evaluates aggregate outputs, sorts,
// applies LIMIT and drops hidden columns.
ResultTable finalize(const Plan& plan, Partial&& partial);

// Splits `data` into at most `parts` pieces that end right after a '\n' (the last
// one at the end of data). Pieces are never empty unless data is.
std::vector<std::string_view> split_lines(std::string_view data, std::size_t parts);

// Splits fixed-size records into at most `parts` pieces on record boundaries; a
// trailing partial record stays in the last piece.
std::vector<std::string_view> split_records(std::string_view data, std::size_t record_size,
                                            std::size_t parts);

// One file (or buffer) of the source.
struct Input {
    std::string_view data;
    std::string name; // for error messages
    // Set by from_file: the bytes are read from the file `name` in small blocks, by the
    // thread that needs them, and `data` is not used. Not for CSV.
    bool on_disk = false;

    static Input from_file(std::string path) { return Input{{}, std::move(path), true}; }
};

// The columns of CSV inputs for PlanOptions::columns: those of the first header, then
// the ones that only later files have.
std::vector<std::string> csv_columns(SourceFormat format, const std::vector<Input>& inputs);

// The same for a stream of which `text` has arrived so far; false if the header is not
// complete yet.
bool csv_stream_columns(SourceFormat format, std::string_view text, bool at_end,
                        std::vector<std::string>& out);

// Runs a plan over the whole input. With several threads the input is split into
// line-aligned chunks scanned in parallel; partial results are merged in input
// order, so the output is the same for every thread count. Several inputs are read
// in the given order, as if they were concatenated; no record spans two of them.
ResultTable execute(const Plan& plan, const std::vector<Input>& inputs, const ExecOptions& options,
                    ExecStats& stats);
ResultTable execute(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats);

// True when result rows are final as soon as they are found: no aggregates and
// no ORDER BY. Such queries can be streamed with execute_stream.
bool streamable(const Plan& plan) noexcept;

// Receives final rows (visible columns only) in output order. Return false to
// stop the scan.
using RowSink = std::function<bool(std::vector<Cell>&& row)>;

// Runs a streamable plan and hands every result row to `sink` as soon as all
// rows before it are known. Produces exactly the rows of execute(), in the same
// order, for every thread count. The input is cut into chunks of bounded size and
// workers run at most a few chunks ahead of the output, so memory does not grow
// with the input or the result. If `sink` throws, the scan stops, the workers are
// joined and the exception is rethrown.
void execute_stream(const Plan& plan, const std::vector<Input>& inputs, const ExecOptions& options,
                    ExecStats& stats, const RowSink& sink);
void execute_stream(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats, const RowSink& sink);

// Appends at least one more byte of a stream to `out`, or returns false at its end.
using ByteSource = std::function<bool(std::string& out)>;

// execute() and execute_stream() for an input of unknown length, such as a pipe. The
// complete records that have arrived are processed as one block, then the next ones;
// only an unfinished record is carried over. The result is that of the whole input,
// however it was divided. `after_block` is called when the rows of a block were handed
// to `sink`, so that they can be shown before more input arrives. Reading stops once
// LIMIT is reached or `sink` returns false.
ResultTable execute_pipe(const Plan& plan, const ByteSource& source, const ExecOptions& options,
                         ExecStats& stats);
void execute_pipe_stream(const Plan& plan, const ByteSource& source, const ExecOptions& options,
                         ExecStats& stats, const RowSink& sink,
                         const std::function<void()>& after_block = {});

} // namespace vex::exec

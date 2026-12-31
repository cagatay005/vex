#include "vex/exec/executor.hpp"

#include "vex/exec/eval.hpp"
#include "vex/exec/top_rows.hpp"
#include "vex/io/file_reader.hpp"
#include "vex/scan/encoding.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>

namespace vex::exec {

const char* engine_name(Engine engine) noexcept {
    return engine == Engine::Row ? "row" : "vector";
}

void merge_partial(const Plan& plan, Partial& into, Partial&& from) {
    into.stats.bytes += from.stats.bytes;
    into.stats.records += from.stats.records;
    into.stats.malformed += from.stats.malformed;
    into.stats.matched += from.stats.matched;

    if (plan.aggregate) {
        std::vector<Value> keys;
        for (std::uint32_t g = 0; g < from.groups.size(); ++g) {
            const auto& cells = from.groups.keys(g);
            keys.clear();
            for (const auto& c : cells) {
                keys.push_back(c.view());
            }
            const std::uint32_t target = into.groups.find_or_insert(keys.data(), keys.size());
            if (target == into.aggs.size()) {
                into.aggs.emplace_back(plan.aggs.size());
            }
            for (std::size_t i = 0; i < plan.aggs.size(); ++i) {
                agg_merge(plan.aggs[i].func, into.aggs[target][i],
                          std::move(from.aggs[g][i]));
            }
        }
        return;
    }

    if (into.stopped_early) {
        return; // earlier chunk already satisfied LIMIT
    }
    TopRows top(plan, into.rows);
    for (auto& row : from.rows) {
        if (plan.sort.empty() && plan.limit && into.rows.size() >= *plan.limit) {
            into.stopped_early = true;
            return;
        }
        into.rows.push_back(std::move(row));
        top.added();
    }
    into.stopped_early = from.stopped_early;
}

namespace {

std::vector<std::vector<Cell>> aggregate_rows(const Plan& plan, Partial& partial) {
    if (partial.groups.size() == 0 && plan.group_keys.empty()) {
        // SELECT COUNT(*) ... over no matching rows still yields one row.
        partial.groups.find_or_insert(nullptr, 0);
        partial.aggs.emplace_back(plan.aggs.size());
    }
    std::vector<std::vector<Cell>> rows;
    TopRows top(plan, rows);
    if (!top.active()) {
        rows.reserve(partial.groups.size());
    }
    std::vector<Value> keys;
    std::vector<Cell> agg_cells(plan.aggs.size());
    std::vector<Value> agg_values(plan.aggs.size());
    EvalContext ctx;
    std::unordered_set<std::string> seen; // plan.distinct
    std::string row_key;
    for (std::uint32_t g = 0; g < partial.groups.size(); ++g) {
        keys.clear();
        for (const auto& c : partial.groups.keys(g)) {
            keys.push_back(c.view());
        }
        for (std::size_t i = 0; i < plan.aggs.size(); ++i) {
            agg_cells[i] = agg_finalize(plan.aggs[i].func, partial.aggs[g][i]);
            agg_values[i] = agg_cells[i].view();
        }
        ctx.begin_record();
        ctx.keys = keys.data();
        ctx.aggs = agg_values.data();
        if (plan.having && !passes(*plan.having, ctx)) {
            continue;
        }
        std::vector<Cell> row;
        row.reserve(plan.outputs.size());
        for (const auto& output : plan.outputs) {
            row.push_back(Cell::from(eval(*output, ctx)));
        }
        if (plan.distinct) { // there are no hidden columns then
            row_key.clear();
            for (const auto& cell : row) {
                append_key(cell.view(), row_key);
            }
            if (!seen.insert(row_key).second) {
                continue;
            }
        }
        rows.push_back(std::move(row));
        top.added();
    }
    return rows;
}

} // namespace

ResultTable finalize(const Plan& plan, Partial&& partial) {
    ResultTable table;
    table.columns.assign(plan.column_names.begin(),
                         plan.column_names.begin() + static_cast<std::ptrdiff_t>(plan.visible_columns));
    table.rows = plan.aggregate ? aggregate_rows(plan, partial) : std::move(partial.rows);

    sort_and_limit(plan, table.rows);
    const std::size_t skip =
        static_cast<std::size_t>(std::min<std::uint64_t>(plan.offset, table.rows.size()));
    table.rows.erase(table.rows.begin(), table.rows.begin() + static_cast<std::ptrdiff_t>(skip));
    for (auto& row : table.rows) {
        row.resize(plan.visible_columns);
    }
    return table;
}

std::vector<std::string_view> split_lines(std::string_view data, std::size_t parts) {
    std::vector<std::string_view> out;
    if (data.empty()) {
        return out;
    }
    parts = std::max<std::size_t>(parts, 1);
    std::size_t begin = 0;
    for (std::size_t k = 1; k < parts && begin < data.size(); ++k) {
        std::size_t cut = std::max(begin, data.size() / parts * k);
        const void* nl = std::memchr(data.data() + cut, '\n', data.size() - cut);
        if (nl == nullptr) {
            break;
        }
        cut = static_cast<std::size_t>(static_cast<const char*>(nl) - data.data()) + 1;
        if (cut > begin) {
            out.push_back(data.substr(begin, cut - begin));
            begin = cut;
        }
    }
    if (begin < data.size()) {
        out.push_back(data.substr(begin));
    }
    return out;
}

std::vector<std::string_view> split_records(std::string_view data, std::size_t record_size,
                                            std::size_t parts) {
    std::vector<std::string_view> out;
    if (data.empty()) {
        return out;
    }
    const std::size_t records = data.size() / record_size;
    parts = std::max<std::size_t>(1, std::min(parts, std::max<std::size_t>(records, 1)));
    std::size_t begin = 0;
    for (std::size_t k = 1; k < parts; ++k) {
        const std::size_t cut = records * k / parts * record_size;
        if (cut > begin) {
            out.push_back(data.substr(begin, cut - begin));
            begin = cut;
        }
    }
    out.push_back(data.substr(begin));
    return out;
}

namespace {

unsigned thread_count(const ExecOptions& options, std::size_t bytes) {
    unsigned threads = options.threads;
    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    if (options.min_bytes_per_thread > 0) {
        const std::size_t by_size = bytes / options.min_bytes_per_thread;
        threads = static_cast<unsigned>(std::max<std::size_t>(1, std::min<std::size_t>(threads, by_size)));
    }
    return threads;
}

// A file read in blocks (Input::on_disk).
struct DiskFile {
    std::string path;
    std::uint64_t begin = 0; // after a byte order mark
    std::uint64_t size = 0;
};

// A run of whole records; CSV pieces know the layout of their file. A piece of a file on
// disk is the byte range [begin, end) instead, and stands for the records that start in
// it: where exactly they lie is found out by the thread that reads them.
struct Piece {
    std::string_view data;
    std::shared_ptr<const CsvLayout> layout;
    std::shared_ptr<const DiskFile> file;
    std::uint64_t begin = 0;
    std::uint64_t end = 0;

    std::size_t size() const noexcept {
        return file ? static_cast<std::size_t>(end - begin) : data.size();
    }
};

Piece open_disk_file(const Plan& plan, const std::string& path) {
    if (is_csv(plan.format)) {
        // Newlines inside quotes: where a record starts depends on everything before.
        throw std::logic_error("CSV files cannot be read in independent blocks");
    }
    const auto reader = io::FileReader::open(path);
    auto file = std::make_shared<DiskFile>();
    file->path = path;
    file->size = reader.size();
    if (plan.format != SourceFormat::Binary) {
        std::string head(3, '\0');
        std::size_t have = 0;
        while (have < head.size()) {
            const std::size_t got = reader.read_at(have, head.data() + have, head.size() - have);
            if (got == 0) {
                break;
            }
            have += got;
        }
        head.resize(have);
        file->begin = have - scan::text_content(head, path).size();
    }
    Piece piece;
    piece.begin = file->begin;
    piece.end = std::max(file->begin, file->size);
    piece.file = std::move(file);
    return piece;
}

char forced_delimiter(SourceFormat format) noexcept {
    return format == SourceFormat::Tsv ? '\t' : '\0'; // 0: detect it
}

std::shared_ptr<const CsvLayout> make_layout(const Plan& plan, const csv::Header& header) {
    auto layout = std::make_shared<CsvLayout>();
    layout->delimiter = header.delimiter;
    layout->columns = header.columns.size();
    for (const auto& name : plan.field_names) {
        const auto it = std::find(header.columns.begin(), header.columns.end(), name);
        layout->slot_column.push_back(
            it == header.columns.end() ? -1 : static_cast<int>(it - header.columns.begin()));
    }
    return layout;
}

// The records of each input: text without its byte order mark, CSV without its header,
// binary as it is.
std::vector<Piece> contents(const Plan& plan, const std::vector<Input>& inputs) {
    std::vector<Piece> out;
    out.reserve(inputs.size());
    for (const auto& input : inputs) {
        if (input.on_disk) {
            out.push_back(open_disk_file(plan, input.name));
            continue;
        }
        Piece piece;
        piece.data = input.data;
        if (plan.format != SourceFormat::Binary) {
            piece.data = scan::text_content(input.data, input.name);
        }
        if (is_csv(plan.format)) {
            csv::Header header;
            csv::read_header(piece.data, true, forced_delimiter(plan.format), header);
            piece.data.remove_prefix(header.length);
            piece.layout = make_layout(plan, header);
        }
        out.push_back(std::move(piece));
    }
    return out;
}

std::size_t total_size(const std::vector<Piece>& pieces) {
    std::size_t bytes = 0;
    for (const auto& piece : pieces) {
        bytes += piece.size();
    }
    return bytes;
}

// Cuts the inputs into about `parts` chunks of similar size, in input order. A chunk
// never spans two inputs, so there is at least one per non-empty input.
std::vector<Piece> make_chunks(const Plan& plan, const std::vector<Piece>& pieces,
                               std::size_t parts) {
    std::vector<Piece> chunks;
    const std::size_t target = total_size(pieces) / std::max<std::size_t>(parts, 1) + 1;
    for (const auto& piece : pieces) {
        const std::size_t share = (piece.size() + target - 1) / target;
        if (piece.file) {
            const std::uint64_t unit =
                plan.format == SourceFormat::Binary ? plan.schema.record_size : 1;
            const std::uint64_t units = piece.size() / unit;
            std::uint64_t at = piece.begin;
            for (std::size_t k = 1; k <= share; ++k) {
                // The last part also takes an incomplete binary record.
                const std::uint64_t to =
                    k == share ? piece.end : piece.begin + units / share * k * unit;
                if (to > at) {
                    Piece part = piece;
                    part.begin = at;
                    part.end = to;
                    chunks.push_back(std::move(part));
                    at = to;
                }
            }
            continue;
        }
        const auto cut = plan.format == SourceFormat::Binary
                             ? split_records(piece.data, plan.schema.record_size, share)
                         : piece.layout != nullptr
                             ? csv::split(piece.data, piece.layout->delimiter, share)
                             : split_lines(piece.data, share);
        for (const auto data : cut) {
            Piece part;
            part.data = data;
            part.layout = piece.layout;
            chunks.push_back(std::move(part));
        }
    }
    return chunks;
}

// What a thread keeps between pieces: its own handle and a buffer that stays in the
// processor's cache.
struct ReadState {
    std::shared_ptr<const DiskFile> file;
    io::FileReader reader;
    std::vector<char> buffer;
};

// Reads the records that start in [piece.begin, piece.end) block by block. A line that
// begins before the range belongs to the previous piece, one that ends after it to this
// one, so every line is read exactly once whatever the cut.
void scan_disk(const Plan& plan, const Piece& piece, std::size_t block, ReadState& state,
               RecordScanner& scanner, const Partial& out) {
    if (state.file != piece.file) {
        state.reader = io::FileReader::open(piece.file->path);
        state.file = piece.file;
    }
    const bool binary = plan.format == SourceFormat::Binary;
    if (binary) { // whole records, except for the end of the file
        block = std::max<std::size_t>(block / plan.schema.record_size, 1) * plan.schema.record_size;
    }
    std::vector<char>& buffer = state.buffer;
    std::uint64_t at = piece.begin; // file offset of the next read
    // The line at `begin` is ours only if the byte before it is a newline.
    bool skipping = !binary && piece.begin > piece.file->begin;
    if (skipping) {
        --at;
    }
    std::size_t have = 0; // bytes in the buffer, which ends at file offset `at`
    while (true) {
        // Beyond the range only the rest of its last line is needed.
        constexpr std::uint64_t kTail = 4096;
        const std::uint64_t left = piece.file->size - at;
        const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(
            {block, left, at < piece.end ? piece.end - at : std::max<std::uint64_t>(kTail, have)}));
        if (buffer.size() < have + want) {
            buffer.resize(std::max(have + want, have * 2)); // a very long line
        }
        std::size_t got = 0;
        while (got < want) {
            const std::size_t n = state.reader.read_at(at, buffer.data() + have + got, want - got);
            if (n == 0) {
                throw std::runtime_error("'" + piece.file->path +
                                         "' changed while it was being read (truncated?); "
                                         "the result would be incomplete");
            }
            got += n;
            at += n;
        }
        const std::size_t fresh = have; // where the new bytes start
        have += got;
        const std::uint64_t base = at - have; // file offset of buffer[0]
        const bool eof = at == piece.file->size;
        std::size_t start = 0;
        if (skipping) {
            const std::size_t nl = std::string_view(buffer.data(), have).find('\n');
            if (nl == std::string_view::npos || base + nl + 1 >= piece.end) {
                if (nl != std::string_view::npos || at >= piece.end || eof) {
                    return; // no line starts in this range
                }
                have = 0;
                continue;
            }
            start = nl + 1;
            skipping = false;
        }
        const std::string_view text(buffer.data(), have);
        std::size_t stop = 0; // complete records end here
        bool done = false;
        if (binary) {
            stop = have;
            done = at >= piece.end;
        } else {
            if (at >= piece.end) {
                // The last line of the range ends at the first newline from end - 1 on.
                const std::uint64_t from = std::max({piece.end - 1, base + fresh, base + start});
                const std::size_t nl = text.find('\n', static_cast<std::size_t>(from - base));
                done = nl != std::string_view::npos || eof;
                stop = nl != std::string_view::npos ? nl + 1 : (eof ? have : 0);
            }
            if (!done) {
                const std::size_t nl = text.substr(std::max(fresh, start)).rfind('\n');
                stop = nl == std::string_view::npos ? start : std::max(fresh, start) + nl + 1;
            }
        }
        if (stop > start) {
            scanner.scan(text.substr(start, stop - start));
        }
        if (done || out.stopped_early) {
            return;
        }
        std::memmove(buffer.data(), buffer.data() + stop, have - stop);
        have -= stop;
    }
}

void scan_with(const Plan& plan, const ExecOptions& options, const Piece& piece, Partial& out,
               ReadState& state) {
    if (piece.file) {
        if ((plan.limit && *plan.limit == 0 && !plan.aggregate) || piece.size() == 0) {
            return;
        }
        const auto scanner =
            options.engine == Engine::Vector
                ? make_vector_scanner(plan, out, options.count_records, nullptr)
                : make_row_scanner(plan, out, nullptr);
        scan_disk(plan, piece, options.read_block, state, *scanner, out);
        return;
    }
    if (options.engine == Engine::Vector) {
        scan_vector(plan, piece.data, out, options.count_records, piece.layout.get());
    } else {
        scan_rows(plan, piece.data, out, piece.layout.get());
    }
}

Partial scan_pieces(const Plan& plan, const std::vector<Piece>& pieces,
                    const ExecOptions& options);

} // namespace

std::vector<std::string> csv_columns(SourceFormat format, const std::vector<Input>& inputs) {
    std::vector<std::string> columns;
    for (const auto& input : inputs) {
        csv::Header header;
        csv::read_header(scan::text_content(input.data, input.name), true, forced_delimiter(format),
                         header);
        for (auto& name : header.columns) {
            if (std::find(columns.begin(), columns.end(), name) == columns.end()) {
                columns.push_back(std::move(name));
            }
        }
    }
    return columns;
}

bool csv_stream_columns(SourceFormat format, std::string_view text, bool at_end,
                        std::vector<std::string>& out) {
    csv::Header header;
    if ((text.size() < 3 && !at_end) ||
        !csv::read_header(scan::text_content(text, "standard input"), at_end,
                          forced_delimiter(format), header)) {
        return false;
    }
    out = std::move(header.columns);
    return true;
}

ResultTable execute(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats) {
    return execute(plan, std::vector<Input>{{data, plan.source}}, options, stats);
}

ResultTable execute(const Plan& plan, const std::vector<Input>& inputs, const ExecOptions& options,
                    ExecStats& stats) {
    Partial total = scan_pieces(plan, contents(plan, inputs), options);
    stats = total.stats;
    return finalize(plan, std::move(total));
}

namespace {

Partial scan_pieces(const Plan& plan, const std::vector<Piece>& pieces,
                    const ExecOptions& options) {
    const unsigned threads = thread_count(options, total_size(pieces));

    Partial total;
    if (threads <= 1 && pieces.size() == 1) {
        ReadState state;
        scan_with(plan, options, pieces[0], total, state);
    } else {
        // More chunks than threads, so a slow chunk does not hold everyone up.
        const std::size_t parts = std::size_t{threads} * 4;
        const std::vector<Piece> chunks = make_chunks(plan, pieces, parts);
        std::vector<Partial> partials(chunks.size());
        std::atomic<std::size_t> next{0};
        std::exception_ptr error;
        std::atomic<bool> failed{false};
        auto worker = [&] {
            ReadState state;
            while (!failed.load(std::memory_order_relaxed)) {
                const std::size_t i = next.fetch_add(1);
                if (i >= chunks.size()) {
                    return;
                }
                try {
                    scan_with(plan, options, chunks[i], partials[i], state);
                } catch (...) {
                    if (!failed.exchange(true)) {
                        error = std::current_exception();
                    }
                    return;
                }
            }
        };
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < threads; ++t) {
            pool.emplace_back(worker);
        }
        worker();
        for (auto& th : pool) {
            th.join();
        }
        if (error) {
            std::rethrow_exception(error);
        }
        for (std::size_t i = 0; i < partials.size(); ++i) {
            if (i == 0) {
                total = std::move(partials[0]);
            } else {
                merge_partial(plan, total, std::move(partials[i]));
            }
            partials[i] = Partial{}; // release what this chunk held
        }
    }
    return total;
}

} // namespace

bool streamable(const Plan& plan) noexcept {
    return !plan.aggregate && plan.sort.empty();
}

namespace {

constexpr std::size_t kStreamChunkBytes = std::size_t{4} << 20;

void add_stats(ExecStats& into, const ExecStats& from) {
    into.bytes += from.bytes;
    into.records += from.records;
    into.malformed += from.malformed;
    into.matched += from.matched;
}

// Passes on the rows after the OFFSET. stream_pieces counts all rows: a pipe calls it
// once per block.
RowSink skip_offset(const Plan& plan, const RowSink& sink) {
    if (plan.offset == 0) {
        return sink;
    }
    return [&sink, left = plan.offset](std::vector<Cell>&& row) mutable {
        if (left > 0) {
            --left;
            return true;
        }
        return sink(std::move(row));
    };
}

void stream_pieces(const Plan& plan, const std::vector<Piece>& pieces,
                   const ExecOptions& options, ExecStats& stats, const RowSink& sink);

} // namespace

void execute_stream(const Plan& plan, std::string_view data, const ExecOptions& options,
                    ExecStats& stats, const RowSink& sink) {
    execute_stream(plan, std::vector<Input>{{data, plan.source}}, options, stats, sink);
}

void execute_stream(const Plan& plan, const std::vector<Input>& inputs, const ExecOptions& options,
                    ExecStats& stats, const RowSink& sink) {
    stream_pieces(plan, contents(plan, inputs), options, stats, skip_offset(plan, sink));
}

namespace {

void stream_pieces(const Plan& plan, const std::vector<Piece>& pieces,
                   const ExecOptions& options, ExecStats& stats, const RowSink& sink) {
    stats = ExecStats{};
    const std::size_t bytes = total_size(pieces);
    const unsigned threads = thread_count(options, bytes);
    // Bounded chunks keep the rows held in memory bounded too.
    const std::size_t parts = std::max<std::size_t>(std::size_t{threads} * 4,
                                                    bytes / kStreamChunkBytes + 1);
    const std::vector<Piece> chunks = make_chunks(plan, pieces, parts);
    std::uint64_t emitted = 0;

    // Hands the rows of chunk `p` to the sink; false once LIMIT is reached or the
    // sink asked to stop.
    auto emit = [&](Partial& p) {
        add_stats(stats, p.stats);
        for (auto& row : p.rows) {
            if (plan.limit && emitted >= *plan.limit) {
                return false;
            }
            row.resize(plan.visible_columns);
            ++emitted;
            if (!sink(std::move(row))) {
                return false;
            }
        }
        std::vector<std::vector<Cell>>().swap(p.rows); // `= {}` would keep the capacity
        return !(plan.limit && emitted >= *plan.limit);
    };

    if (threads <= 1) {
        ReadState state;
        for (const auto& chunk : chunks) {
            Partial p;
            scan_with(plan, options, chunk, p, state);
            if (!emit(p)) {
                return;
            }
        }
        return;
    }

    // Workers take chunks in order but stay at most `window` chunks ahead of the
    // chunk being written; the calling thread writes the chunks in input order.
    const std::size_t window = std::size_t{threads} * 2;
    std::vector<Partial> partials(chunks.size());
    std::vector<char> done(chunks.size(), 0);
    std::mutex mutex;
    std::condition_variable changed;
    std::size_t next = 0;    // next chunk to hand out
    std::size_t written = 0; // chunks already written
    bool stop = false;
    std::exception_ptr error;

    auto worker = [&] {
        ReadState state;
        std::unique_lock<std::mutex> lock(mutex);
        while (true) {
            changed.wait(lock, [&] {
                return stop || next >= chunks.size() || next < written + window;
            });
            if (stop || next >= chunks.size()) {
                return;
            }
            const std::size_t i = next++;
            lock.unlock();
            std::exception_ptr failure;
            try {
                scan_with(plan, options, chunks[i], partials[i], state);
            } catch (...) {
                failure = std::current_exception();
            }
            lock.lock();
            if (failure && !error) {
                error = failure;
                stop = true;
            }
            done[i] = 1;
            changed.notify_all();
        }
    };

    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) {
        pool.emplace_back(worker);
    }
    std::exception_ptr sink_error;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        {
            std::unique_lock<std::mutex> lock(mutex);
            changed.wait(lock, [&] { return done[i] != 0 || stop; });
            if (stop) {
                break;
            }
        }
        bool more = true;
        try {
            more = emit(partials[i]);
        } catch (...) {
            sink_error = std::current_exception();
            more = false;
        }
        partials[i] = Partial{}; // release everything this chunk held
        std::lock_guard<std::mutex> lock(mutex);
        written = i + 1;
        if (!more) {
            stop = true;
        }
        changed.notify_all();
        if (stop) {
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        stop = true;
        changed.notify_all();
    }
    for (auto& th : pool) {
        th.join();
    }
    if (error) {
        std::rethrow_exception(error);
    }
    if (sink_error) {
        std::rethrow_exception(sink_error);
    }
}

// Cuts a byte stream into blocks of complete records.
class PipeBlocks {
public:
    PipeBlocks(const Plan& plan, const ByteSource& source) : plan_(plan), source_(source) {}

    // The next block, valid until the next call; false at the end of the input.
    bool next(Piece& block) {
        buffer_.erase(0, used_);
        searched_ -= std::min(searched_, used_);
        used_ = 0;
        while (!finished_) {
            finished_ = !source_(buffer_);
            if (!started_ && !start()) {
                continue;
            }
            used_ = finished_ ? buffer_.size() : complete();
            if (used_ > 0) {
                block = Piece{};
                block.data = std::string_view(buffer_).substr(0, used_);
                block.layout = layout_;
                return true;
            }
        }
        return false;
    }

private:
    // Drops what comes before the first record; false if more input is needed for that.
    bool start() {
        if (buffer_.size() < 3 && !finished_) {
            return false; // too short to rule out a byte order mark
        }
        if (plan_.format != SourceFormat::Binary) {
            std::string_view text = scan::text_content(buffer_, "standard input");
            if (is_csv(plan_.format)) {
                csv::Header header;
                if (!csv::read_header(text, finished_, forced_delimiter(plan_.format), header)) {
                    return false;
                }
                layout_ = make_layout(plan_, header);
                text.remove_prefix(header.length);
            }
            buffer_.erase(0, buffer_.size() - text.size());
        }
        started_ = true;
        return true;
    }

    // Length of the complete records at the start of the buffer.
    std::size_t complete() {
        if (layout_ != nullptr) {
            return csv::complete_length(buffer_, layout_->delimiter);
        }
        if (plan_.format == SourceFormat::Binary) {
            return buffer_.size() / plan_.schema.record_size * plan_.schema.record_size;
        }
        // Look only at new bytes, so a very long line is not searched again and again.
        const std::size_t nl = std::string_view(buffer_).substr(searched_).rfind('\n');
        const std::size_t length = nl == std::string_view::npos ? 0 : searched_ + nl + 1;
        searched_ = buffer_.size();
        return length;
    }

    const Plan& plan_;
    const ByteSource& source_;
    std::shared_ptr<const CsvLayout> layout_;
    std::string buffer_;
    std::size_t used_ = 0;     // bytes of the block returned last
    std::size_t searched_ = 0; // bytes known to hold no newline after the last block
    bool started_ = false;
    bool finished_ = false;
};

} // namespace

ResultTable execute_pipe(const Plan& plan, const ByteSource& source, const ExecOptions& options,
                         ExecStats& stats) {
    PipeBlocks blocks(plan, source);
    Partial total;
    Piece block;
    while (blocks.next(block)) {
        merge_partial(plan, total, scan_pieces(plan, {block}, options));
    }
    stats = total.stats;
    return finalize(plan, std::move(total));
}

void execute_pipe_stream(const Plan& plan, const ByteSource& source, const ExecOptions& options,
                         ExecStats& stats, const RowSink& sink,
                         const std::function<void()>& after_block) {
    stats = ExecStats{};
    std::uint64_t emitted = 0;
    bool more = !plan.limit || *plan.limit > 0;
    const RowSink output = skip_offset(plan, sink);
    PipeBlocks blocks(plan, source);
    Piece block;
    while (more && blocks.next(block)) {
        ExecStats block_stats;
        stream_pieces(plan, {block}, options, block_stats, [&](std::vector<Cell>&& row) {
            ++emitted;
            more = output(std::move(row)) && !(plan.limit && emitted >= *plan.limit);
            return more;
        });
        add_stats(stats, block_stats);
        if (after_block) {
            after_block();
        }
    }
}

} // namespace vex::exec

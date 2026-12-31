#include "vex/exec/executor.hpp"
#include "vex/exec/output.hpp"
#include "vex/exec/plan.hpp"
#include "vex/io/file_pattern.hpp"
#include "vex/io/file_reader.hpp"
#include "vex/io/mapped_file.hpp"
#include "vex/io/standard_input.hpp"
#include "vex/query/error.hpp"
#include "vex/query/parser.hpp"
#include "vex/scan/encoding.hpp"
#include "vex/scan/lines.hpp"
#include "vex/simd/newline.hpp"
#include "vex/util/platform.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if VEX_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

#ifndef VEX_VERSION
#define VEX_VERSION "dev"
#endif
constexpr const char* kVersion = VEX_VERSION;

void print_usage(std::FILE* out) {
    std::fputs(
        "usage:\n"
        "  vex [options] \"SELECT ... FROM 'file' [WHERE ...] [GROUP BY ...] ...\"\n"
        "  vex explain [options] \"<query>\"\n"
        "  vex count [--stats] [--isa=scalar|sse2|avx2] <file>...\n"
        "  vex cpu\n"
        "  vex --version\n"
        "\n"
        "'file' and <file> may contain * and ? to read several files: 'logs/*.jsonl'\n"
        "'-' reads standard input (JSONL unless FORMAT says otherwise)\n"
        "\n"
        "options:\n"
        "  -o, --output=table|csv|json|jsonl   result format (default: table)\n"
        "  --format=jsonl|csv|tsv|lines        input format (default: from FORMAT or extension)\n"
        "  --engine=row|vector                 execution engine (default: vector)\n"
        "  -j, --threads=N                     worker threads (default 0 = all cores)\n"
        "  --isa=scalar|sse2|avx2              force a SIMD level\n"
        "  --stats                             print scan statistics to stderr\n",
        out);
}

bool parse_isa(std::string_view value) {
    using vex::simd::Isa;
    Isa isa;
    if (value == "scalar") {
        isa = Isa::Scalar;
    } else if (value == "sse2") {
        isa = Isa::Sse2;
    } else if (value == "avx2") {
        isa = Isa::Avx2;
    } else {
        return false;
    }
    const Isa got = vex::simd::set_active_isa(isa);
    if (got != isa) {
        std::fprintf(stderr, "vex: %s not supported here, using %s\n", vex::simd::isa_name(isa),
                     vex::simd::isa_name(got));
    }
    return true;
}

struct Options {
    vex::exec::OutputFormat output = vex::exec::OutputFormat::Table;
    vex::exec::ExecOptions exec;
    vex::exec::PlanOptions plan;
    bool stats = false;
    std::vector<std::string> positional;
};

// Accepts "--name=value" and "--name value" (and the short form "-x value").
bool take_value(int argc, char** argv, int& i, std::string_view arg, std::string_view name,
                std::string_view short_name, std::string& value) {
    if (arg.starts_with(name) && arg.size() > name.size() && arg[name.size()] == '=') {
        value = std::string(arg.substr(name.size() + 1));
        return true;
    }
    if (arg == name || (!short_name.empty() && arg == short_name)) {
        if (i + 1 >= argc) {
            throw std::runtime_error(std::string("missing value for ") + std::string(name));
        }
        value = argv[++i];
        return true;
    }
    return false;
}

Options parse_options(int argc, char** argv, int first) {
    Options o;
    for (int i = first; i < argc; ++i) {
        const std::string_view arg = argv[i];
        std::string value;
        if (arg == "--stats") {
            o.stats = true;
        } else if (take_value(argc, argv, i, arg, "--output", "-o", value)) {
            if (!vex::exec::parse_output_format(value, o.output)) {
                throw std::runtime_error("unknown output format '" + value + "'");
            }
        } else if (take_value(argc, argv, i, arg, "--format", "", value)) {
            o.plan.format = value;
        } else if (take_value(argc, argv, i, arg, "--engine", "", value)) {
            if (value == "row") {
                o.exec.engine = vex::exec::Engine::Row;
            } else if (value == "vector") {
                o.exec.engine = vex::exec::Engine::Vector;
            } else {
                throw std::runtime_error("unknown engine '" + value + "'");
            }
        } else if (take_value(argc, argv, i, arg, "--threads", "-j", value)) {
            char* end = nullptr;
            const long n = std::strtol(value.c_str(), &end, 10);
            if (end == value.c_str() || *end != '\0' || n < 0 || n > 1024) {
                throw std::runtime_error("invalid thread count '" + value + "'");
            }
            o.exec.threads = static_cast<unsigned>(n);
        } else if (take_value(argc, argv, i, arg, "--isa", "", value)) {
            if (!parse_isa(value)) {
                throw std::runtime_error("unknown isa '" + value + "'");
            }
        } else if (arg.size() > 1 && arg[0] == '-') {
            throw std::runtime_error("unknown option '" + std::string(arg) + "'");
        } else {
            o.positional.emplace_back(arg);
        }
    }
    return o;
}

// A file truncated while it is mapped reads as zeros from then on (see
// MappedFile::damaged); results computed from it must not pass as complete.
void check_unchanged(const vex::io::MappedFile& file, const std::string& path) {
    if (file.damaged()) {
        throw std::runtime_error("'" + path +
                                 "' changed while it was being read (truncated?); "
                                 "the result would be incomplete");
    }
}

// Whether files are read in blocks instead of being mapped. VEX_IO=mmap|read overrides
// the default of the system (see io::FileReader).
bool read_in_blocks() {
    const char* const choice = std::getenv("VEX_IO");
    if (choice != nullptr && *choice != '\0') {
        const std::string_view value = choice;
        if (value != "mmap" && value != "read") {
            throw std::runtime_error("VEX_IO must be 'mmap' or 'read', not '" + std::string(value) +
                                     "'");
        }
        return value == "read";
    }
    return VEX_WINDOWS != 0;
}

// Lines and bytes of a file, read block by block.
std::size_t count_file(const std::string& path, std::size_t& bytes) {
    const auto reader = vex::io::FileReader::open(path);
    std::vector<char> buffer(std::size_t{1} << 20);
    std::size_t newlines = 0;
    std::uint64_t at = 0;
    char last = '\n';
    while (const std::size_t got = reader.read_at(at, buffer.data(), buffer.size())) {
        if (at == 0) {
            (void)vex::scan::text_content({buffer.data(), got}, path); // throws for UTF-16
        }
        newlines += vex::simd::count_newlines(buffer.data(), got);
        last = buffer[got - 1];
        at += got;
    }
    if (at < reader.size()) {
        throw std::runtime_error("'" + path + "' changed while it was being read (truncated?)");
    }
    bytes += static_cast<std::size_t>(at);
    return newlines + (last != '\n' ? 1 : 0);
}

// Lines and bytes of standard input.
std::size_t count_standard_input(std::size_t& bytes) {
    vex::io::StandardInput input;
    std::string block;
    std::size_t newlines = 0;
    std::size_t size = 0;
    char last = '\n';
    std::string head; // a byte order mark may arrive in pieces
    while (input.read(block)) {
        if (head.size() < 2) {
            head += block.substr(0, 2 - head.size());
            (void)vex::scan::text_content(head, "standard input"); // throws for UTF-16
        }
        newlines += vex::simd::count_newlines(block.data(), block.size());
        size += block.size();
        last = block.back();
        block.clear();
    }
    bytes += size;
    return newlines + (last != '\n' ? 1 : 0);
}

int run_count(const Options& o) {
    if (o.positional.empty()) {
        print_usage(stderr);
        return 2;
    }
    using Clock = std::chrono::steady_clock;
    std::size_t total_lines = 0;
    std::size_t total_bytes = 0;
    int status = 0;
    const auto start = Clock::now();
    std::vector<std::string> paths;
    for (const auto& pattern : o.positional) {
        try {
            const auto files = vex::io::expand_path(pattern);
            paths.insert(paths.end(), files.begin(), files.end());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "vex: %s\n", e.what());
            status = 1;
        }
    }
    for (const auto& path : paths) {
        try {
            if (vex::exec::is_standard_input(path)) {
                const std::size_t lines = count_standard_input(total_bytes);
                total_lines += lines;
                std::printf("%zu -\n", lines);
                continue;
            }
            if (read_in_blocks()) {
                const std::size_t lines = count_file(path, total_bytes);
                total_lines += lines;
                std::printf("%zu %s\n", lines, path.c_str());
                continue;
            }
            const auto file = vex::io::MappedFile::open(path);
            const std::size_t lines = vex::scan::count_lines(vex::scan::text_content(file.view(), path));
            check_unchanged(file, path);
            total_lines += lines;
            total_bytes += file.size();
            std::printf("%zu %s\n", lines, path.c_str());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "vex: %s\n", e.what());
            status = 1;
        }
    }
    if (paths.size() > 1 || o.positional.size() > 1) {
        std::printf("%zu total\n", total_lines);
    }
    if (o.stats) {
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        const double gib = static_cast<double>(total_bytes) / (1024.0 * 1024.0 * 1024.0);
        std::fprintf(stderr, "isa=%s bytes=%zu time=%.3fms throughput=%.2fGiB/s\n",
                     vex::simd::isa_name(vex::simd::active_isa()), total_bytes, seconds * 1e3,
                     seconds > 0 ? gib / seconds : 0.0);
    }
    return status;
}

// The data a query reads: mapped files, or standard input.
struct Source {
    std::vector<std::string> paths;
    std::vector<vex::io::MappedFile> files;
    std::vector<vex::exec::Input> inputs;
    std::unique_ptr<vex::io::StandardInput> pipe;
    std::string pipe_head; // read from the pipe while planning

    void open_files(const std::string& source, bool blocks = false) {
        paths = vex::io::expand_path(source);
        for (const auto& path : paths) {
            if (blocks) {
                inputs.push_back(vex::exec::Input::from_file(path));
                continue;
            }
            files.push_back(vex::io::MappedFile::open(path));
            inputs.push_back({files.back().view(), path});
        }
    }

    // Throws if a file shrank while it was being read.
    void check() const {
        if (vex::io::MappedFile::any_damaged()) {
            for (std::size_t i = 0; i < files.size(); ++i) {
                check_unchanged(files[i], paths[i]);
            }
        }
    }

    bool read_pipe(std::string& out) {
        if (!pipe_head.empty()) {
            out += pipe_head;
            pipe_head.clear();
            return true;
        }
        return pipe->read(out);
    }
};

// Plans a query and opens its source. The source comes first for CSV, whose header
// names the columns.
vex::exec::Plan open_query(const vex::query::Query& query, const Options& o, Source& source) {
    const bool piped = vex::exec::is_standard_input(query.source);
    vex::exec::PlanOptions options = o.plan;
    const auto format = vex::exec::source_format(query, options);
    if (!vex::exec::is_csv(format)) {
        auto plan = vex::exec::make_plan(query, options);
        if (piped) {
            source.pipe = std::make_unique<vex::io::StandardInput>();
        } else {
            source.open_files(query.source, read_in_blocks());
        }
        return plan;
    }
    if (piped) {
        source.pipe = std::make_unique<vex::io::StandardInput>();
        std::vector<std::string> columns;
        bool more = true;
        while (!vex::exec::csv_stream_columns(format, source.pipe_head, !more, columns)) {
            more = source.pipe->read(source.pipe_head);
        }
        options.columns = std::move(columns);
    } else {
        source.open_files(query.source);
        options.columns = vex::exec::csv_columns(format, source.inputs);
    }
    return vex::exec::make_plan(query, options);
}

int run_explain(const Options& o) {
    if (o.positional.size() != 1) {
        print_usage(stderr);
        return 2;
    }
    const std::string& text = o.positional[0];
    try {
        const auto query = vex::query::parse(text);
        vex::exec::PlanOptions options = o.plan;
        const auto format = vex::exec::source_format(query, options);
        if (vex::exec::is_csv(format) && !vex::exec::is_standard_input(query.source)) {
            Source source;
            source.open_files(query.source);
            options.columns = vex::exec::csv_columns(format, source.inputs);
        }
        const auto plan = vex::exec::make_plan(query, options);
        std::printf("query:      %s\n%s", vex::query::to_string(query).c_str(),
                    vex::exec::explain(plan).c_str());
        std::printf("engine:     %s, isa=%s\n", vex::exec::engine_name(o.exec.engine),
                    vex::simd::isa_name(vex::simd::active_isa()));
        return 0;
    } catch (const vex::query::QueryError& e) {
        std::fputs(vex::query::format_error(text, e).c_str(), stderr);
        return 2;
    }
}

int run_query(const Options& o) {
    if (o.positional.size() != 1) {
        print_usage(stderr);
        return 2;
    }
    const std::string& text = o.positional[0];
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    Source source;
    vex::exec::Plan plan;
    try {
        plan = open_query(vex::query::parse(text), o, source);
    } catch (const vex::query::QueryError& e) {
        std::fputs(vex::query::format_error(text, e).c_str(), stderr);
        return 2;
    }

    vex::exec::ExecStats stats;
    vex::exec::ExecOptions exec = o.exec;
    exec.count_records = o.stats; // exact line counts cost an extra pass; only for --stats
    std::vector<std::string> columns(
        plan.column_names.begin(),
        plan.column_names.begin() + static_cast<std::ptrdiff_t>(plan.visible_columns));
    vex::exec::ResultWriter writer(stdout, o.output, std::move(columns));
    if (source.pipe) {
        const vex::exec::ByteSource bytes = [&](std::string& out) { return source.read_pipe(out); };
        if (vex::exec::streamable(plan)) {
            vex::exec::execute_pipe_stream(
                plan, bytes, exec, stats,
                [&](std::vector<vex::exec::Cell>&& row) {
                    writer.add(std::move(row));
                    return true;
                },
                [&] { writer.flush(); });
        } else {
            auto result = vex::exec::execute_pipe(plan, bytes, exec, stats);
            for (auto& row : result.rows) {
                writer.add(std::move(row));
            }
        }
    } else if (vex::exec::streamable(plan)) {
        // Rows are final as soon as they are found: write them while scanning.
        // Rows read after the file shrank are never written: the damage flag is
        // set before the first zero byte can be read.
        vex::exec::execute_stream(plan, source.inputs, exec, stats,
                                  [&](std::vector<vex::exec::Cell>&& row) {
                                      source.check();
                                      writer.add(std::move(row));
                                      return true;
                                  });
        source.check();
    } else {
        auto result = vex::exec::execute(plan, source.inputs, exec, stats);
        source.check();
        for (auto& row : result.rows) {
            writer.add(std::move(row));
        }
    }
    writer.finish();
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();

    if (stats.malformed > 0) {
        std::fprintf(stderr, "vex: skipped %llu malformed line(s)\n",
                     static_cast<unsigned long long>(stats.malformed));
    }
    if (o.stats) {
        const double gib = static_cast<double>(stats.bytes) / (1024.0 * 1024.0 * 1024.0);
        std::fprintf(stderr,
                     "engine=%s isa=%s records=%llu matched=%llu bytes=%llu time=%.3fms "
                     "throughput=%.2fGiB/s\n",
                     vex::exec::engine_name(o.exec.engine),
                     vex::simd::isa_name(vex::simd::active_isa()),
                     static_cast<unsigned long long>(stats.records),
                     static_cast<unsigned long long>(stats.matched),
                     static_cast<unsigned long long>(stats.bytes), seconds * 1e3,
                     seconds > 0 ? gib / seconds : 0.0);
    }
    return 0;
}

int report_write_error(const vex::exec::WriteError& e) {
    if (e.code() != EPIPE) { // the reader went away (e.g. `| head`): nothing to report
        std::fprintf(stderr, "vex: %s\n", e.what());
    }
    return 1;
}

#if VEX_WINDOWS
// The narrow argv on Windows uses the ANSI code page; queries and paths may hold
// Turkish or other non-ASCII text, so read the UTF-16 command line and convert.
std::vector<std::string> utf8_arguments() {
    int count = 0;
    LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count);
    std::vector<std::string> args;
    for (int i = 0; wide != nullptr && i < count; ++i) {
        const int n = ::WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(n > 0 ? static_cast<std::size_t>(n - 1) : 0, '\0');
        if (n > 1) {
            ::WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, s.data(), n, nullptr, nullptr);
        }
        args.push_back(std::move(s));
    }
    ::LocalFree(wide);
    return args;
}
#endif

} // namespace

static int run(int argc, char** argv);

// Output that could not be written (a full disk, a closed pipe) must not end in
// exit code 0 with a truncated result.
static int finish_output(int code) {
    if (std::fflush(stdout) != 0 || std::ferror(stdout) != 0) {
        return report_write_error(vex::exec::WriteError(errno));
    }
    return code;
}

int main(int argc, char** argv) {
    int code = 1;
    try {
        code = run(argc, argv);
    } catch (const vex::exec::WriteError& e) {
        return report_write_error(e);
    }
    return finish_output(code);
}

static int run(int argc, char** argv) {
#if VEX_WINDOWS
    ::SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> utf8 = utf8_arguments();
    std::vector<char*> pointers;
    for (auto& a : utf8) {
        pointers.push_back(a.data());
    }
    pointers.push_back(nullptr);
    if (!utf8.empty()) {
        argc = static_cast<int>(utf8.size());
        argv = pointers.data();
    }
#endif
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }
    const std::string_view command = argv[1];
    try {
        if (command == "--version") {
            std::printf("vex %s\n", kVersion);
            return 0;
        }
        if (command == "--help" || command == "-h") {
            print_usage(stdout);
            return 0;
        }
        if (command == "cpu") {
            std::printf("detected: %s\nactive:   %s\n",
                        vex::simd::isa_name(vex::simd::detect_isa()),
                        vex::simd::isa_name(vex::simd::active_isa()));
            return 0;
        }
        if (command == "count") {
            return run_count(parse_options(argc, argv, 2));
        }
        if (command == "explain") {
            return run_explain(parse_options(argc, argv, 2));
        }
        if (command == "query") {
            return run_query(parse_options(argc, argv, 2));
        }
        return run_query(parse_options(argc, argv, 1));
    } catch (const vex::exec::WriteError&) {
        throw;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "vex: %s\n", e.what());
        return 1;
    }
}

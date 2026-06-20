#include "vex/io/mapped_file.hpp"
#include "vex/query/error.hpp"
#include "vex/query/parser.hpp"
#include "vex/scan/lines.hpp"
#include "vex/simd/newline.hpp"

#include <chrono>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr const char* kVersion = "0.1.0";

void print_usage(std::FILE* out) {
    std::fputs("usage:\n"
               "  vex count [--stats] [--isa=scalar|sse2|avx2] <file>...\n"
               "  vex explain \"<query>\"\n"
               "  vex cpu\n"
               "  vex --version\n",
               out);
}

struct CountOptions {
    bool stats = false;
    std::vector<std::string> files;
};

bool parse_isa_flag(std::string_view value) {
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
        std::fprintf(stderr, "vex: %s not supported here, using %s\n",
                     vex::simd::isa_name(isa), vex::simd::isa_name(got));
    }
    return true;
}

int run_count(int argc, char** argv) {
    CountOptions options;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--stats") {
            options.stats = true;
        } else if (arg.starts_with("--isa=")) {
            if (!parse_isa_flag(arg.substr(6))) {
                std::fprintf(stderr, "vex: unknown isa '%s'\n", argv[i] + 6);
                return 2;
            }
        } else if (arg.starts_with("--")) {
            std::fprintf(stderr, "vex: unknown option '%s'\n", argv[i]);
            return 2;
        } else {
            options.files.emplace_back(arg);
        }
    }
    if (options.files.empty()) {
        print_usage(stderr);
        return 2;
    }

    using Clock = std::chrono::steady_clock;
    std::size_t total_lines = 0;
    std::size_t total_bytes = 0;
    int status = 0;
    const auto start = Clock::now();

    for (const auto& path : options.files) {
        try {
            const auto file = vex::io::MappedFile::open(path);
            const std::size_t lines = vex::scan::count_lines(file.view());
            total_lines += lines;
            total_bytes += file.size();
            std::printf("%zu %s\n", lines, path.c_str());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "vex: %s\n", e.what());
            status = 1;
        }
    }
    if (options.files.size() > 1) {
        std::printf("%zu total\n", total_lines);
    }

    if (options.stats) {
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        const double gib = static_cast<double>(total_bytes) / (1024.0 * 1024.0 * 1024.0);
        std::fprintf(stderr, "isa=%s bytes=%zu time=%.3fms throughput=%.2fGiB/s\n",
                     vex::simd::isa_name(vex::simd::active_isa()), total_bytes, seconds * 1e3,
                     seconds > 0 ? gib / seconds : 0.0);
    }
    return status;
}

int run_explain(int argc, char** argv) {
    if (argc != 3) {
        print_usage(stderr);
        return 2;
    }
    const std::string_view text = argv[2];
    try {
        const auto query = vex::query::parse(text);
        std::printf("%s\n", vex::query::to_string(query).c_str());
        return 0;
    } catch (const vex::query::QueryError& e) {
        std::fputs(vex::query::format_error(text, e).c_str(), stderr);
        return 2;
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }
    const std::string_view command = argv[1];
    if (command == "--version") {
        std::printf("vex %s\n", kVersion);
        return 0;
    }
    if (command == "--help" || command == "-h") {
        print_usage(stdout);
        return 0;
    }
    if (command == "cpu") {
        std::printf("detected: %s\nactive:   %s\n", vex::simd::isa_name(vex::simd::detect_isa()),
                    vex::simd::isa_name(vex::simd::active_isa()));
        return 0;
    }
    if (command == "explain") {
        return run_explain(argc, argv);
    }
    if (command == "count") {
        return run_count(argc, argv);
    }
    std::fprintf(stderr, "vex: unknown command '%s'\n", argv[1]);
    print_usage(stderr);
    return 2;
}

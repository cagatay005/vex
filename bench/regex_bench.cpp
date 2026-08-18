// Measures each regex engine over every line of a file.
// usage: vex_regex_bench <file> <pattern>
#include "vex/io/mapped_file.hpp"
#include "vex/regex/regex.hpp"
#include "vex/scan/lines.hpp"

#include <chrono>
#include <cstdio>
#include <string>

namespace {

template <typename Fn>
void measure(const char* name, std::string_view data, Fn&& fn) {
    const auto start = std::chrono::steady_clock::now();
    std::size_t hits = 0;
    vex::scan::LineReader reader(data);
    std::string_view line;
    while (reader.next(line)) {
        hits += fn(line) ? 1 : 0;
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%-10s %9zu matches  %8.1f ms  %6.2f GiB/s\n", name, hits, s * 1e3,
                static_cast<double>(data.size()) / (1u << 30) / s);
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <file> <pattern>\n", argv[0]);
        return 2;
    }
    const auto file = vex::io::MappedFile::open(argv[1]);
    const auto re = vex::regex::Regex::compile(argv[2]);
    std::printf("%s\n", re.describe().c_str());
    vex::regex::CompileOptions no_prefilter;
    no_prefilter.use_prefilter = false;
    const auto bare = vex::regex::Regex::compile(argv[2], no_prefilter);

    measure("auto", file.view(), [&](std::string_view l) { return re.search(l); });
    if (bare.has_jit()) {
        measure("jit", file.view(), [&](std::string_view l) { return bare.search_jit(l); });
    }
    if (bare.has_dfa()) {
        measure("dfa", file.view(), [&](std::string_view l) { return bare.search_dfa(l); });
    }
    if (file.size() <= (64u << 20)) {
        measure("nfa", file.view(), [&](std::string_view l) { return bare.search_nfa(l); });
    } else {
        std::printf("nfa        skipped (file larger than 64 MiB)\n");
    }
    return 0;
}

// Runs one query repeatedly with each engine on an already-mapped (warm) file and
// reports the best time, so page-cache effects and process start-up are excluded.
// usage: vex_query_bench "<query>" [runs] [threads]
#include "vex/exec/executor.hpp"
#include "vex/exec/output.hpp"
#include "vex/io/mapped_file.hpp"
#include "vex/query/parser.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s \"<query>\" [runs] [threads]\n", argv[0]);
        return 2;
    }
    const int runs = argc > 2 ? std::atoi(argv[2]) : 5;
    const unsigned threads = argc > 3 ? static_cast<unsigned>(std::atoi(argv[3])) : 1;
    const auto plan = vex::exec::make_plan(vex::query::parse(argv[1]));
    const auto file = vex::io::MappedFile::open(plan.source);

    volatile unsigned char sink = 0;
    for (std::size_t i = 0; i < file.size(); i += 4096) {
        sink = sink + static_cast<unsigned char>(file.data()[i]); // fault every page in
    }

    std::string reference;
    for (const auto engine : {vex::exec::Engine::Row, vex::exec::Engine::Vector}) {
        double best = 1e30;
        std::string rendered;
        for (int r = 0; r < runs; ++r) {
            vex::exec::ExecOptions options;
            options.engine = engine;
            options.threads = threads;
            vex::exec::ExecStats stats;
            const auto start = std::chrono::steady_clock::now();
            const auto table = vex::exec::execute(plan, file.view(), options, stats);
            const double s =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            best = s < best ? s : best;
            rendered = vex::exec::render(table, vex::exec::OutputFormat::Csv);
        }
        if (reference.empty()) {
            reference = rendered;
        }
        std::printf("%-7s threads=%u best %8.1f ms  %6.2f GiB/s  %s\n",
                    vex::exec::engine_name(engine), threads, best * 1e3,
                    static_cast<double>(file.size()) / (1u << 30) / best,
                    rendered == reference ? "same result" : "RESULT DIFFERS");
    }
    return 0;
}

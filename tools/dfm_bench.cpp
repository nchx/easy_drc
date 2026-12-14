#include "dfm/dfm.hpp"
#include "io/odb_importer.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif
using namespace easydrc::dfm;
static bool positive(std::string_view s, unsigned &v) {
    auto end = s.data() + s.size();
    auto parsed = std::from_chars(s.data(), end, v);
    return parsed.ec == std::errc{} && parsed.ptr == end && v > 0;
}
static void printGapStats(const GapStats &g) {
    std::cout << "  unique=" << g.uniquePairs << " markers=" << g.markers << " visits=" << g.cellVisits
              << " groups=" << g.groups << " largest=" << g.largestGroup << " workers=" << g.workers
              << " merged=" << g.mergedPolygons << " voids=" << g.voids << " unassigned=" << g.unassigned
              << " multi=" << g.multiAssigned << " fallback=" << (g.fallback.empty() ? "-" : g.fallback)
              << "\n  ms scan=" << g.scanMs << " prepare=" << g.prepareMs << " group=" << g.groupMs
              << " merge=" << g.mergeMs << " longest=" << g.longestMergeMs << " subtract=" << g.subtractMs
              << " voidMerge=" << g.voidMergeMs << " assign=" << g.assignMs << " emit=" << g.emitMs
              << " reference=" << g.referenceMs << std::endl;
}
int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "Usage: easydrc_dfm_bench DATA_DIR [OUTPUT_DIR] [--board=NAME] [--without-gap | --gap-only]"
                     " [--gap-merge=auto|global|grouped] [--workers=1..4] [--verify-gap] [--repeat=N (gap only)]";
        return 1;
    }

    std::string only;
    std::string output;
    bool without_gap = false, gapOnly = false;
    unsigned repeats = 1;
    GapOptions options;
    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--board=", 0) == 0)
            only = arg.substr(8);
        else if (arg == "--without-gap")
            without_gap = true;
        else if (arg == "--gap-only")
            gapOnly = true;
        else if (arg == "--verify-gap")
            options.verify = true;
        else if (arg == "--gap-merge=global")
            options.merge = GapMerge::Global;
        else if (arg == "--gap-merge=grouped")
            options.merge = GapMerge::Grouped;
        else if (arg == "--gap-merge=auto")
            options.merge = GapMerge::Auto;
        else if (arg.rfind("--workers=", 0) == 0) {
            if (!positive(arg.substr(10), options.workers) || options.workers > 4)
                return 1;
        } else if (arg.rfind("--repeat=", 0) == 0) {
            if (!positive(arg.substr(9), repeats))
                return 1;
        } else if (output.empty() && arg.rfind("--", 0) != 0)
            output = arg;
        else
            return 1;
    }
    if ((without_gap && (gapOnly || options.verify)) || (!gapOnly && repeats != 1) ||
        (!only.empty() && only != "sailwind_nbiot-1" && only != "rk3368_v1_0"))
        return 1;
    for (auto name : {"sailwind_nbiot-1", "rk3368_v1_0"}) {
        if (!only.empty() && only != name)
            continue;
        auto doc = std::make_shared<PcbDocument>();
        auto res = easydrc::io::import_odb_directory(*doc, std::filesystem::path(argv[1]) / name);
        if (!res.ok) {
            std::cerr << res.error;
            return 1;
        }
        auto g = defaults(doc->read());
        if (g.entries.empty())
            return 2;
        std::vector<double> times;
        for (unsigned iteration = 0; iteration < (gapOnly ? repeats : 3); ++iteration) {
            auto i = gapOnly ? 0u : iteration;
            if (i == 1) {
                auto e = makeEntry(*lookup("R2D-011"), "smd");
                e.layer = g.entries[0].layer;
                e.step = g.entries[0].step;
                g.entries.push_back(e);
            }
            if (i == 2) {
                for (auto id : {"R2D-012", "R2D-013"})
                    g.entries.push_back(makeEntry(*lookup(id), id));
            }
            if (without_gap) {
                if (i != 2)
                    continue;
                g.entries.front().enabled = false;
            }
            Job job{doc, std::make_shared<Group>(g), 1, doc->current_revision(), uint64_t(iteration) + 1};
            job.gap = options;
            job.progress = [](Progress p) { std::cout << p.stage << std::endl; };
            auto out = execute(job);
            if (out.state != "完成" || ((gapOnly || options.verify) && !out.complete)) {
                for (auto &diag : out.diagnostics)
                    std::cerr << diag.entry << " " << diag.message << std::endl;
                return 3;
            }
            if (iteration == 0 && !output.empty()) {
                std::ofstream file(std::filesystem::path(output) / (std::string(name) + ".tsv"));
                file.precision(14);
                for (auto &layer : out.rules.front().layers) {
                    for (auto &f : layer.findings) {
                        file << int(f.grade) << " " << f.value << " " << f.a.point.x() * kQ_MM << " "
                             << f.a.point.y() * kQ_MM << " " << f.b.point.x() * kQ_MM << " " << f.b.point.y() * kQ_MM
                             << std::endl;
                    }
                }
                if (!file)
                    return 4;
            }

            std::cout << name << " " << iteration << " " << out.state << " lock=" << out.lockMs << std::endl;
            times.push_back(out.lockMs);
            for (auto &stat : out.stats) {
                std::cout << stat.op << " " << stat.layer << " " << stat.input << " -> " << stat.output << " "
                          << stat.ms << "ms" << std::endl;
                if (stat.gap)
                    printGapStats(*stat.gap);
            }
            for (auto &r : out.rules)
                for (auto &l : r.layers)
                    std::cout << r.entry.id << " " << l.step << " " << l.layer << " " << l.units.planned
                              << " fail=" << l.units.get(Status::Fail) << " red=" << l.grades[0]
                              << " locations=" << l.findings.size() << " yellow=" << l.grades[1]
                              << " green=" << l.grades[2] << " clear=" << l.grades[3] << std::endl;
            for (auto &diag : out.diagnostics)
                std::cout << diag.entry << " " << diag.message << " " << diag.source.source.file << " #"
                          << diag.source.source.ordinal << std::endl;
        }
        if (gapOnly) {
            std::sort(times.begin(), times.end());
            auto median = (times[times.size() / 2] + times[(times.size() - 1) / 2]) / 2;
            std::cout << name << " median_lock_ms=" << median << " min=" << times.front() << " max=" << times.back()
                      << (options.verify ? " (includes global replay)" : "") << std::endl;
        }
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS memory{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
            std::cout << "process_peak_working_set_mib=" << memory.PeakWorkingSetSize / (1024. * 1024.) << std::endl;
#endif
    }
}

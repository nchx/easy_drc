#include "dfm/dfm.hpp"
#include "io/odb_importer.hpp"
#include <iostream>
#include <fstream>
using namespace easydrc::dfm;
int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "Usage: easydrc_dfm_bench DATA_DIR [OUTPUT_DIR] [--without-gap]";
        return 1;
    }

    std::string only;
    std::string output;
    bool without_gap = false;
    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--board=", 0) == 0)
            only = arg.substr(8);
        else if (arg == "--without-gap")
            without_gap = true;
        else if (output.empty())
            output = arg;
    }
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
        for (int i = 0; i < 3; ++i) {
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
            Job job{doc, std::make_shared<Group>(g), 1, doc->current_revision(), uint64_t(i + 1)};
            job.progress = [](Progress p) { std::cout << p.stage << std::endl; };
            auto out = execute(job);
            if (out.state != "完成")
                return 3;
            if (i == 0 && !output.empty()) {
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

            std::cout << name << " " << i << " " << out.state << " lock=" << out.lockMs << std::endl;
            for (auto &stat : out.stats)
                std::cout << stat.op << " " << stat.layer << " " << stat.input << " -> " << stat.output << " "
                          << stat.ms << "ms" << std::endl;
            for (auto &r : out.rules)
                for (auto &l : r.layers)
                    std::cout << r.entry.id << " " << l.step << " " << l.layer << " " << l.units.planned
                              << " fail=" << l.units.get(Status::Fail) << " red=" << l.grades[0]
                              << " locations=" << l.findings.size() << std::endl;
            for (auto &diag : out.diagnostics)
                std::cout << diag.entry << " " << diag.message << " " << diag.source.source.file << " #"
                          << diag.source.source.ordinal << std::endl;
        }
    }
}

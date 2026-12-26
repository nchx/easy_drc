#pragma once
#include "db/entities.hpp"
#include <map>
#include <string>
#include <vector>

namespace easydrc::io {
struct DrillFile {
    std::string name;
    std::string contents;
    int from = 0, to = 0;
    db::Plating plating = db::Plating::Unknown;
    size_t holes = 0, slots = 0;
};
// Copper names are in physical top-to-bottom order. Diameters are finished sizes.
std::vector<DrillFile> drillFiles(const std::vector<db::Drill> &drills,
                                  const std::vector<std::string> &copper,
                                  const std::map<db::SourceLocator, db::Edge> &sourceSlots = {});
} // namespace easydrc::io

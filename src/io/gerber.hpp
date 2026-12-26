#pragma once
#include "db/document.hpp"
#include <ostream>

namespace easydrc::io {
struct GerberLayer {
    db::EntityId id; // empty for the board profile
    std::string name;
};
std::vector<GerberLayer> gerberLayers(const db::ReadView &, db::EntityId step);
// Throws on incomplete or unsupported artwork. Publish only after every stream closes.
void writeGerber(std::ostream &, const db::ReadView &, db::EntityId step, db::EntityId layer,
                 const std::string &fileFunction = {});
} // namespace easydrc::io

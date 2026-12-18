#pragma once
#include "layer_cache.hpp"

namespace easydrc::view {
void appendMesh(Mesh&, const db::Polygon&, double ox, double oy, double unit = db::kQ_MM);
Mesh compileSurface(const db::OutlineBlock&, double toleranceMm, bool fast = false);
Mesh sweepArc(const db::Arc&, const std::vector<db::Polygon>& brush, double toleranceMm);
} // namespace easydrc::view

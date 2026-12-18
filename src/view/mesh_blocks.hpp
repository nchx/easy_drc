#pragma once
#include "layer_cache.hpp"

namespace easydrc::view {
// All bounds are in mesh-local mm. Ranges address indices or curve vertices.
struct LocalView { double left, bottom, right, top; };
struct BlockRanges {
    struct Range { uint32_t first, count; };
    std::array<Range, 8> ranges{};
    size_t size = 0;
    void append(uint32_t first, uint32_t count);
    void coalesce(uint32_t triangleBudget);
    void optimize(double halfWidth, bool curve);
};
void partitionMesh(Mesh& mesh);
LocalView localView(const Instance& instance, double x, double y, double halfWidth, double halfHeight);
BlockRanges selectBlocks(const std::vector<MeshBlock>& tree, uint32_t count, const LocalView& view);
} // namespace easydrc::view

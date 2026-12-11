#pragma once

#include "db/document.hpp"
#include <array>
#include <set>

namespace easydrc::view {

// All lengths are millimetres relative to the owning page's origin.
enum class Kind : uint32_t { Line, Circle, Rectangle, Arc, Mesh };
struct Instance {
    float ax = 0, ay = 0, bx = 0, by = 0;
    float halfWidth = 0, angle = 0;
    Kind kind = Kind::Line;
    uint32_t mirror = 0;
};
static_assert(sizeof(Instance) == 32);
using Vertex = std::array<float, 2>;
using Mesh = std::vector<Vertex>;
enum class Exposure { Add, Clear, Profile };

struct PageKey {
    int tileX, tileY;
    db::EntityRef mesh;
    bool operator<(const PageKey& rhs) const {
        return std::tie(tileX, tileY, mesh) < std::tie(rhs.tileX, rhs.tileY, rhs.mesh);
    }
};
struct Page {
    std::vector<Instance> instances;
    std::vector<uint32_t> free;
    std::set<uint32_t> dirty;
};
struct Span {
    PageKey page;
    uint32_t slot;
    int64_t ordinal;
    Exposure exposure;
};
struct Draw {
    PageKey page;
    uint32_t first, count;
    Exposure exposure;
};

// One cache per document/step/layer. Only the render thread accesses it.
class LayerCache {
public:
    static constexpr int tileMm = 32;
    void reset(const db::ReadView& view, db::EntityId step, const std::string& layer);
    void update(const db::ReadView& view, const std::set<db::EntityRef>& changed);
    const std::vector<Draw>& draws();
    std::map<PageKey, Page> pages;
    std::map<db::EntityRef, Mesh> meshes;
    std::set<db::EntityRef> dirtyMeshes;
    std::map<db::EntityRef, std::string> diagnostics;
    bool negativeFilm = false;
    db::Box bounds;
private:
    bool put(const db::ReadView&, db::EntityRef);
    void erase(db::EntityRef);
    void freeSlot(const Span&);
    void assign(db::EntityRef, const PageKey&, const Instance&, int64_t, Exposure);
    db::EntityId step_;
    std::string layer_;
    std::map<db::EntityRef, Span> spans_;
    std::vector<Draw> draws_;
    bool orderDirty_ = true;
};

} // namespace easydrc::view

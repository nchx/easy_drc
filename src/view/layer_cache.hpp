#pragma once

#include "db/transform.hpp"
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
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    bool empty() const { return indices.empty(); }
};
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
    std::vector<db::Box> slotBounds;
    db::Box bounds;
    bool boundsDirty = true;
};
struct Span {
    PageKey page;
    uint32_t slot;
    int64_t ordinal;
    uint64_t occurrence;
    db::EntityRef ref;
    Exposure exposure;
};
struct Draw {
    PageKey page;
    uint32_t first, count;
    Exposure exposure;
};

struct LayerInput {
    db::EntityId root;
    std::map<db::EntityId, db::StepInstance> steps;
    std::map<db::EntityId, std::vector<db::EntityId>> children;
    std::map<db::EntityRef, db::EntityPayload> objects;
    std::map<db::EntityId, db::SymbolDefinition> symbols;
    std::vector<db::Surface> profiles;
    bool profileComplete = false;
    std::set<db::EntityId> changedSymbols;
    bool negative = false;
};

LayerInput readLayer(const db::ReadView&, db::EntityId step, const std::string& layer,
                     const std::set<db::EntityRef>* changes = nullptr);

// One cache per document/step/layer. Only the render thread accesses it.
class LayerCache {
public:
    static constexpr int tileMm = 32;
    void reset(const LayerInput&);
    void update(const LayerInput&, const std::set<db::EntityRef>& changed);
    const std::vector<Draw>& draws();
    std::map<PageKey, Page> pages;
    std::map<db::EntityRef, Mesh> meshes;
    std::set<db::EntityRef> dirtyMeshes;
    std::map<db::EntityRef, std::string> diagnostics;
    bool negativeFilm = false;
    db::Box pageBounds(Page& page);
private:
    using Feature = std::pair<db::EntityRef, uint64_t>;
    bool put(const LayerInput&, db::EntityRef);
    bool put(const LayerInput&, Feature, const std::vector<db::PlacementRef>&);
    void erase(db::EntityRef);
    void erase(Feature);
    void freeSlot(const Span&);
    void assign(Feature, const PageKey&, const Instance&, int64_t, Exposure, const db::Box&);
    std::map<Feature, Span> spans_;
    struct PlacedStep {
        uint64_t order;
        std::vector<db::PlacementRef> path;
    };
    std::map<db::EntityId, std::vector<PlacedStep>> placements_;
    std::map<db::EntityId, db::StepInstance> steps_;
    std::map<db::EntityRef, db::Outline> surfaceOutlines_;
    std::vector<Draw> draws_;
    bool orderDirty_ = true;
};

} // namespace easydrc::view

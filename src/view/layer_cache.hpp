#pragma once

#include "db/transform.hpp"
#include "component_drawing.hpp"
#include <array>
#include <atomic>
#include <functional>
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
struct CurveVertex {
    Vertex position;
    float start, control, end, signedWeight;
};
struct MeshBlock {
    float left, bottom, right, top;
    uint32_t first, count, next;
};
struct RenderMetrics {
    std::atomic<bool> compiling{false}, collecting{false}, uploading{false};
    std::atomic<uint64_t> captureNs{0}, compileNs{0}, uploadNs{0}, drawNs{0}, uploadFrames{0}, peakBytes{0};
    bool busy() const { return collecting || compiling || uploading || pending; }
    std::atomic<uint64_t> gpuBytes{0}, cpuMeshBytes{0};
    std::atomic<uint64_t> poolBytes{0}, poolHits{0}, cachedMeshBytes{0}, cacheHits{0}, completedFrames{0};
    std::atomic<uint64_t> initialJobs{0};
    std::atomic<uint64_t> triangles{0}, calls{0}, refinements{0}, pending{0};
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<CurveVertex> curves;
    std::vector<MeshBlock> interiorBlocks, curveBlocks;
    bool adaptive = false;
    double tolerance = 0;
    bool empty() const { return indices.empty() && curves.empty(); }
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
    // Selection overlays draw only the picked occurrence.
    std::vector<db::PlacementRef> selectedPath;
    std::map<db::EntityId, db::StepInstance> steps;
    std::map<db::EntityId, std::vector<db::EntityId>> children;
    std::map<db::EntityRef, db::EntityPayload> objects;
    std::vector<ComponentDrawing> components;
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
    // 3D board textures consume polygons. Only 2D uses arc patches and BVHs.
    void reset(const LayerInput&);
    void prepare2D(const LayerInput&);
    size_t packedCount() const { return unpackedPages_.size(); }
    size_t placementCount() const { return spans_.size(); }
    std::function<Mesh()> refinement(db::EntityRef ref, double pixelsPerMm) const;
    void install(db::EntityRef ref, Mesh result);
    void batchSmallSurfaces();
    uint64_t meshBytes() const;
    void update(const LayerInput&, const std::set<db::EntityRef>& changed);
    const std::vector<Draw>& draws();
    std::map<PageKey, Page> pages;
    std::map<db::EntityRef, Mesh> meshes;
    std::set<db::EntityRef> dirtyMeshes;
    std::map<db::EntityRef, std::string> diagnostics;
    bool negativeFilm = false;
    db::Box pageBounds(Page& page);
private:
    void initialize(const LayerInput&, bool analytic);
    using Feature = std::pair<db::EntityRef, uint64_t>;
    bool put(const LayerInput&, db::EntityRef);
    bool put(const LayerInput&, Feature, const std::vector<db::PlacementRef>&, const db::EntityPayload* = nullptr);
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
    struct Sweep {
        db::Arc arc;
        std::vector<db::Polygon> brush;
    };
    std::map<db::EntityRef, Sweep> sweeps_;
    bool analytic_ = false;
    bool compact_ = false, initializing_ = false, bulk_ = false;
    // Original pages survive packing so incremental edits can restore entity identity.
    std::map<PageKey,Page> unpackedPages_;
    std::map<db::EntityRef,Mesh> unpackedMeshes_;
    std::vector<Draw> draws_;
    bool orderDirty_ = true;
};

} // namespace easydrc::view

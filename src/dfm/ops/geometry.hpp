#pragma once
#include "dfm/dfm.hpp"
#include "dbRegion.h"
#include <cmath>
namespace easydrc::dfm {
namespace kl = ::db;
constexpr double chordDbu = 10, errorDbu = 2 * (chordDbu + 3) + .01;
struct Cancelled {};
inline void check(const Job &job) {
    if (job.cancel)
        throw Cancelled{};
}
struct Object {
    Evidence evidence;
    kl::Region shape;
    Box box;
    std::string net;
    int smd = 0;
    Outline outline;
};
struct Material {
    std::vector<Object> objects;
    std::string issue;
    Evidence source;
    size_t unresolvedText = 0;
};
const FeatureHeader &featureHeader(const ReadView &, EntityRef);
kl::Region featureShape(const ReadView &, EntityRef, const Job &);
// Filter only positive exposures. All erasures and ordering checks still apply.
Material resolve(const ReadView &, EntityId, EntityId, const Job &,
                 const std::function<bool(EntityRef)> &include = {});
kl::Region profile(const ReadView &, EntityId, const Job &);
kl::Region hole(const Drill &);
struct DrillShape {
    Edge axis;
    double radius;
    Box bounds() const {
        Coord r = Coord(std::ceil(radius));
        return axis.bbox().enlarged(Vector(r, r));
    }
};
DrillShape drillShape(const Drill &);
Finding drillSpacing(const DrillShape &, const DrillShape &);
bool drillApplies(const Drill &, const StepDefinition &, const LayerDefinition &, bool ring);
double finishedDiameter(const Drill &);
Finding distance(const kl::Region &, const kl::Region &, bool, const Job &);
using Emit = std::function<void(Finding)>;
using ReportIssue = std::function<void(const std::string &, const Evidence &)>;
class Scheduler;
void mergeGapMarkers(const std::vector<Polygon> &, Coord cellWidth, const Job &, GapMerge, GapStats &, kl::Region &,
                     Scheduler &scheduler);
class Index {
    struct Node {
        Box box;
        int left = -1, right = -1;
        size_t item = 0;
    };
    std::vector<Node> nodes;
    int build(std::vector<std::pair<Box, size_t>> &, size_t, size_t);
    template <class Test, class Visit> void visit(int i, const Test &intersects, const Visit &f) const {
        auto &n = nodes[i];
        if (!intersects(n.box))
            return;
        if (n.left < 0)
            f(n.item);
        else {
            visit(n.left, intersects, f);
            visit(n.right, intersects, f);
        }
    }

  public:
    explicit Index(std::vector<std::pair<Box, size_t>>);
    void query(const Box &b, const std::function<void(size_t)> &f) const {
        if (!nodes.empty())
            visit(0, [&](const Box &node) { return node.touches(b); }, f);
    }
    template <class Test, class Visit> void queryIf(const Test &intersects, const Visit &f) const {
        if (!nodes.empty())
            visit(0, intersects, f);
    }
};
enum class SourceMatch { Point, SupportingLine };
constexpr int edgeTolerance = 2;
double lineDistance(const Edge &, const Edge &);
// One winner per connected component. Keep the first on equal rank.
// For width the rank includes the geometry key; gaps use candidate order.
template <class Rank, class Accept>
void reduceMinimum(size_t &best, size_t next, size_t end, Rank rank, Accept accept) {
    if ((best == end || rank(next) < rank(best)) && accept())
        best = next;
}

template <class Visit>
void aggregateRegions(kl::Region &regions, const Job &job, Visit visit, bool splitPointContacts = true) {
    check(job);
    regions.merge(splitPointContacts);
    check(job);
    for (auto p = regions.begin(); !p.at_end(); ++p) {
        check(job);
        visit(*p);
    }
}

struct SourceEdges {
    std::vector<std::pair<Edge, size_t>> edges;
    Index index;
    SourceEdges(const Material &, const Job &);
    size_t owner(const Edge &, kl::DPoint, SourceMatch) const;
    std::pair<size_t, size_t> bind(Finding &, const Material &, SourceMatch) const;
};
struct Measurement {
    double value = std::numeric_limits<double>::infinity();
    kl::DPoint a, b;
    Edge first, second;
    Finding result() const;
};
// Index the exposed edges of a merged region for repeated drill queries.
struct BoundaryIndex {
    std::vector<Edge> edges;
    Index tree;
    explicit BoundaryIndex(const Polygon &);
    BoundaryIndex(const kl::Region &, const Job &);
    bool contains(Point, Coord left) const;
    std::optional<Finding> drillClearance(const DrillShape &, bool ring, double limit, const Job &) const;
};
kl::DPoint project(kl::DPoint, const Edge &);
enum class IntersectionMode { IntegerGrid, Continuous };
Measurement measurePair(const Edge &, const Edge &, IntersectionMode);
struct CopperInput {
    const kl::Region &copper;
    const Material &material;
    const SourceEdges &sources;
    Scheduler &scheduler;
};
enum class GapScope { BetweenIslands, WithinIsland, MaskWeb };
inline double gapSearch(const Bands &b) { return std::ceil(b.green + errorDbu + 2) + 1; }
void gaps(const CopperInput &, const Entry &, GapScope, const Job &, Stat &, const Emit &);
void widths(const CopperInput &, const Entry &, const Job &, Stat &, const Emit &);
void copperDefects(const CopperInput &, const Entry &, const Job &, Stat &, const Emit &);
Evidence drillEvidence(const Drill &);
void duplicateDrills(const ReadView &, EntityId, const Job &, Counts &, Stat &, const ReportIssue &, const Emit &);
void maskChecks(const Material &, const Material &, const Entry &, const Job &, LayerResult &, Stat &,
                const ReportIssue &, const std::function<void()> &spend, const Emit &);
} // namespace easydrc::dfm

#include "geometry.hpp"
#include "dbEdges.h"
#include "dbEdgePairs.h"
#include "dbPolygonTools.h"
#include <chrono>
#include <cmath>
#include <set>
namespace easydrc::dfm {
using Items = std::vector<std::pair<Box, size_t>>;
namespace {
using P = kl::DPoint;
bool inside(Point p, const Polygon &poly) {
    return poly.box().contains(p) && kl::inside_poly_test<Polygon>(poly)(p) >= 0;
}

// Two disjoint convex sets have just one clearance minimum (possibly
// attained along a whole parallel segment). A third obstacle, a cutout,
// or different net ownership within either island invalidates this shortcut.
bool singleConvexGap(const CopperInput &input) {
    if (input.material.objects.size() != 2 || input.copper.count() != 2)
        return false;
    for (const auto &o : input.material.objects) {
        if (o.shape.count() != 1)
            return false;
        auto p = o.shape.begin();
        if (p->holes())
            return false;
        auto first = p->begin_hull(), end = p->end_hull();
        auto prev = end;
        --prev;
        // KLayout outer contours are clockwise, with material on the right.
        for (auto it = first; it != end; ++it) {
            auto next = it;
            if (++next == end) next = first;
            if (Edge(*prev, *it).side_of(*next) > 0) return false;
            prev = it;
        }
    }
    return true;
}
} // namespace
BoundaryIndex::BoundaryIndex(const Polygon &poly) : tree([&] {
    Items boxes;
    for (auto i = poly.begin_edge(); !i.at_end(); ++i) {
        boxes.emplace_back((*i).bbox(), edges.size());
        edges.push_back(*i);
    }
    return boxes;
}()) {}
BoundaryIndex::BoundaryIndex(const kl::Region &region, const Job &job) : tree([&] {
    Items boxes;
    for (auto p = region.begin(); !p.at_end(); ++p) {
        check(job);
        for (auto i = p->begin_edge(); !i.at_end(); ++i) {
            boxes.emplace_back((*i).bbox(), edges.size());
            edges.push_back(*i);
        }
    }
    return boxes;
}()) {}
bool BoundaryIndex::contains(Point p, Coord left) const {
    int winding = 0;
    bool boundary = false;
    tree.query(Box(left, p.y(), p.x(), p.y()), [&](size_t i) {
        auto &edge = edges[i];
        auto a = edge.p1().y(), b = edge.p2().y();
        int side = edge.side_of(p);
        if (!side && edge.bbox().contains(p))
            boundary = true;
        if (a <= p.y() && b > p.y() && side < 0)
            ++winding;
        if (b <= p.y() && a > p.y() && side > 0)
            --winding;
    });
    return boundary || winding != 0;
}
namespace {
bool sameKnownNet(const CopperInput &input, const Measurement &m) {
    const auto &objects = input.material.objects;
    auto a = input.sources.owner(m.first, m.a, SourceMatch::Point);
    if (a >= objects.size() || objects[a].net.empty())
        return false;
    auto b = input.sources.owner(m.second, m.b, SourceMatch::Point);
    return b < objects.size() && objects[a].net == objects[b].net;
}
} // namespace
Finding distance(const kl::Region &a, const kl::Region &b, bool boundary, const Job &job) {
    Measurement n;
    auto ae = a.edges(), be = b.edges();
    for (auto i = ae.begin(); !i.at_end() && n.value > 0; ++i) {
        check(job);
        for (auto j = be.begin(); !j.at_end() && n.value > 0; ++j)
            if (auto m = measurePair(*i, *j, IntersectionMode::IntegerGrid); m.value < n.value)
                n = m;
    }
    if (!std::isfinite(n.value))
        throw std::runtime_error("无可测边界");
    if (boundary) {
        check(job);
        if (!(a - b).empty()) {
            auto x = n.result();
            x.value = 0;
            x.line = false;
            return x;
        }
    } else {
        for (auto r : {&a, &b}) {
            auto other = r == &a ? &b : &a;
            for (auto p = r->begin(); !p.at_end() && n.value > 0; ++p)
                for (auto q = other->begin(); !q.at_end(); ++q) {
                    auto h = *p->begin_hull();
                    if (inside(h, *q)) {
                        n = {0, P(h), P(h), {}, {}};
                        break;
                    }
                }
        }
    }
    return n.result();
}
// Whole-layer polygon identity distinguishes external clearance from an
// internal notch. Never split an island at tile boundaries.
static void scan(const kl::Region &copper, Coord limit, GapScope scope, const Job &job,
                 std::vector<kl::EdgePair> &ordered) {
    check(job);
    if (copper.empty())
        return;
    kl::RegionCheckOptions options;
    options.zd_mode = kl::NeverIncludeZeroDistance;
    auto pairs = scope == GapScope::MaskWeb ? copper.space_check(limit, options)
                 : scope == GapScope::WithinIsland ? copper.notch_check(limit, options)
                                                : copper.isolated_check(limit, options);
    check(job);
    for (auto i = pairs.begin(); !i.at_end(); ++i) {
        check(job);
        ordered.emplace_back(i->lesser(), i->greater(), true);
    }
}
namespace {
struct GapTimer {
    using Clock = std::chrono::steady_clock;
    Clock::time_point last = Clock::now();
    double operator()() {
        auto now = Clock::now();
        auto ms = std::chrono::duration<double, std::milli>(now - last).count();
        last = now;
        return ms;
    }
};

using Membership = std::vector<std::vector<size_t>>;
std::vector<size_t> selectGaps(const kl::Region &copper, const std::vector<Polygon> &polys,
                               const std::vector<Measurement> &candidates, Coord width, const Job &job,
                               GapMerge mode, GapStats &stats, Membership *trace, Scheduler &scheduler) {
    kl::Region markers;
    mergeGapMarkers(polys, width, job, mode, stats, markers, scheduler);
    stats.mergedPolygons = markers.count();
    // Keep subtraction and witness assignment global, even for grouped unions.
    GapTimer tick;
    auto voids = markers - copper;
    stats.subtractMs = tick();
    check(job);
    std::vector<BoundaryIndex> clusters;
    Items boxes;
    std::vector<Coord> left;
    aggregateRegions(voids, job, [&](const Polygon &p) {
        if (clusters.empty())
            stats.voidMergeMs = tick();
        boxes.emplace_back(p.box(), clusters.size());
        left.push_back(p.box().left());
        clusters.emplace_back(p);
    });
    if (clusters.empty())
        stats.voidMergeMs = tick();
    stats.voids = clusters.size();
    if (trace)
        trace->resize(clusters.size());
    voids.clear();
    Index index(std::move(boxes));
    std::vector<size_t> best(clusters.size(), candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
        check(job);
        auto &n = candidates[i];
        Point mid(P((n.a.x() + n.b.x()) / 2, (n.a.y() + n.b.y()) / 2));
        size_t hits = 0;
        index.query(Box(mid, mid), [&](size_t j) {
            if (!clusters[j].contains(mid, left[j]))
                return;
            ++hits;
            if (trace)
                (*trace)[j].push_back(i);
            reduceMinimum(best[j], i, candidates.size(), [&](size_t k) { return candidates[k].value; },
                          [] { return true; });
        });
        if (!hits) {
            ++stats.unassigned;
            best.push_back(i);
        } else if (hits > 1)
            ++stats.multiAssigned;
    }
    clusters.clear();
    std::set<std::array<double, 4>> seen;
    std::vector<size_t> winners;
    for (auto i : best) {
        check(job);
        if (i == candidates.size())
            continue;
        auto a = candidates[i].a, c = candidates[i].b;
        if (!seen.insert({a.x(), a.y(), c.x(), c.y()}).second)
            continue;
        winners.push_back(i);
    }
    stats.assignMs = tick();
    return winners;
}
} // namespace

void gaps(const CopperInput &input, const Entry &entry, GapScope scope, const Job &job, Stat &stat,
          const Emit &emitFinding) {
    const auto &copper = input.copper;
    const auto &material = input.material;
    const double limit = gapSearch(entry.bands);
    auto b = copper.bbox();
    if (!std::isfinite(limit) || limit <= 0)
        throw std::range_error("间距搜索半径无效");
    if (limit + std::max({std::abs(double(b.left())), std::abs(double(b.bottom())), std::abs(double(b.right())),
                          std::abs(double(b.top()))}) >=
        kCoordMax)
        throw std::range_error("间距搜索范围超限");
    auto &stats = stat.gap.emplace();
    GapTimer tick;
    std::vector<kl::EdgePair> ordered;
    scan(copper, Coord(limit), scope, job, ordered);
    stats.scanMs = tick();
    stat.input = ordered.size();
    std::sort(ordered.begin(), ordered.end());
    ordered.erase(std::unique(ordered.begin(), ordered.end()), ordered.end());
    std::vector<Measurement> candidates;
    stats.uniquePairs = ordered.size();
    std::vector<Polygon> markers;
    markers.reserve(ordered.size());
    candidates.reserve(ordered.size());
    for (auto &pair : ordered) {
        check(job);
        auto n = measurePair(pair.first(), pair.second(), IntersectionMode::IntegerGrid);
        if (n.value == 0 || (scope == GapScope::BetweenIslands && sameKnownNet(input, n)))
            continue;
        markers.push_back(pair.normalized().to_polygon(1));
        candidates.push_back(n);
    }
    stats.markers = markers.size();
    stats.prepareMs = tick();
    if (candidates.empty())
        return;
    // Preserve the same sorted edge pairs, net exclusions and tie breaking.
    // Avoid a quadratic union of thousands of crossing markers at round pads.
    if (scope == GapScope::BetweenIslands && job.gap.merge == GapMerge::Auto && !job.gap.verify &&
        singleConvexGap(input)) {
        auto best = std::min_element(candidates.begin(), candidates.end(),
                                     [](const auto &a, const auto &b) { return a.value < b.value; });
        auto finding = best->result();
        input.sources.bind(finding, material, SourceMatch::Point);
        stats.fallback = "convex-pair";
        ++stat.output;
        emitFinding(std::move(finding));
        stats.emitMs = tick();
        return;
    }
    ordered.clear();
    ordered.shrink_to_fit();
    check(job);
    Membership trace;
    auto winners = selectGaps(copper, markers, candidates, Coord(limit), job, job.gap.merge, stats,
                              job.gap.verify ? &trace : nullptr, input.scheduler);
    if (job.gap.verify) {
        // Same immutable candidate array and source index. Equal ordered IDs
        // imply identical distances, edges, evidence and budget prefixes,
        // including measurements later suppressed as Grade::Clear.
        GapStats reference;
        GapTimer replay;
        Membership original;
        auto expected = selectGaps(copper, markers, candidates, Coord(limit), job, GapMerge::Global, reference, &original, input.scheduler);
        stats.referenceMs = replay();
        auto diff = std::mismatch(expected.begin(), expected.end(), winners.begin(), winners.end());
        if (diff.first != expected.end() || diff.second != winners.end()) {
            auto describe = [&](auto i, auto end) {
                if (i == end)
                    return std::string("end");
                auto &n = candidates[*i];
                return std::to_string(*i) + " A(DBU)=(" + std::to_string(n.a.x()) + "," + std::to_string(n.a.y()) +
                       ") B(DBU)=(" + std::to_string(n.b.x()) + "," + std::to_string(n.b.y()) + ")";
            };
            throw std::runtime_error("gap replay mismatch at " + std::to_string(diff.first - expected.begin()) +
                                     ": expected " + describe(diff.first, expected.end()) +
                                     ", got " + describe(diff.second, winners.end()));
        }
        // Each list is already in candidate order. Compare the partition
        // independently of the polygon order returned by KLayout.
        std::sort(trace.begin(), trace.end());
        std::sort(original.begin(), original.end());
        if (trace != original) {
            auto mismatch = std::mismatch(original.begin(), original.end(), trace.begin(), trace.end());
            throw std::runtime_error("gap replay void membership mismatch at sorted group " +
                                     std::to_string(mismatch.first - original.begin()));
        }
    }
    tick();
    for (auto i : winners) {
        check(job);
        auto x = candidates[i].result();
        input.sources.bind(x, material, SourceMatch::Point);
        ++stat.output;
        emitFinding(std::move(x));
    }
    stats.emitMs = tick();
}
} // namespace easydrc::dfm

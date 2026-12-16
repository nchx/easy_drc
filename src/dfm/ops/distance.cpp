#include "geometry.hpp"
#include "dbEdges.h"
#include "dbEdgePairs.h"
#include "dbPolygonTools.h"
#include <chrono>
#include <cmath>
#include <set>
namespace easydrc::dfm {
using Items = std::vector<std::pair<Box, size_t>>;
Index::Index(Items a) {
    if (!a.empty())
        build(a, 0, a.size());
}
int Index::build(Items &a, size_t l, size_t r) {
    int i = int(nodes.size());
    nodes.emplace_back();
    Box b;
    for (auto j = l; j < r; ++j)
        b += a[j].first;
    nodes[i].box = b;
    if (r - l == 1)
        nodes[i].item = a[l].second;
    else {
        size_t mid = (l + r) / 2;
        std::nth_element(a.begin() + l, a.begin() + mid, a.begin() + r, [&](auto &x, auto &y) {
            return b.width() > b.height() ? x.first.left() < y.first.left() : x.first.bottom() < y.first.bottom();
        });
        nodes[i].left = build(a, l, mid);
        nodes[i].right = build(a, mid, r);
    }
    return i;
}
void Index::visit(int i, const Box &box, const std::function<void(size_t)> &f) const {
    auto &n = nodes[i];
    if (!n.box.touches(box))
        return;
    if (n.left < 0)
        f(n.item);
    else {
        visit(n.left, box, f);
        visit(n.right, box, f);
    }
}
namespace {
using P = kl::DPoint;
P project(P p, Edge e) {
    P a(e.p1()), b(e.p2());
    auto d = b - a;
    double t = d.sq_length() == 0
                   ? 0
                   : std::clamp(((p.x() - a.x()) * d.x() + (p.y() - a.y()) * d.y()) / d.sq_length(), 0., 1.);
    return a + d * t;
}
struct Nearest {
    double d = std::numeric_limits<double>::infinity();
    P a, b;
    Edge first, second;
    void add(P p, P q, Edge e, Edge f) {
        double len = (p - q).length();
        if (len < d) {
            d = len;
            a = p;
            b = q;
            first = e;
            second = f;
        }
    }
    void pair(Edge e, Edge f) {
        if (e.bbox().touches(f.bbox())) {
            auto cross = e.intersect_point(f);
            if (cross.first) {
                add(P(cross.second), P(cross.second), e, f);
                return;
            }
        }
        for (P p : {P(e.p1()), P(e.p2())})
            add(p, project(p, f), e, f);
        for (P q : {P(f.p1()), P(f.p2())})
            add(project(q, e), q, e, f);
    }
    Finding result() const {
        Finding x;
        x.a.point = a;
        x.b.point = b;
        x.a.edge = first;
        x.b.edge = second;
        x.value = d;
        return x;
    }
};
bool inside(Point p, const Polygon &poly) {
    return poly.box().contains(p) && kl::inside_poly_test<Polygon>(poly)(p) >= 0;
}
// Build the point-in-polygon accelerator once per void. Large voids can
// span most of a board and receive hundreds of thousands of witnesses.
struct VoidTest {
    std::vector<Edge> edges;
    Index tree;
    explicit VoidTest(const Polygon &poly) : tree(collect(poly)) {}
    Items collect(const Polygon &poly) {
        Items boxes;
        for (auto i = poly.begin_edge(); !i.at_end(); ++i) {
            auto e = *i;
            boxes.emplace_back(e.bbox(), edges.size());
            edges.push_back(e);
        }
        return boxes;
    }
    bool contains(Point p, Coord left) const {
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
};
using Sources = std::vector<std::pair<Edge, size_t>>;
size_t source(Evidence &side, const Material &m, const Index &index, const Sources &sources) {
    Point p(side.point);
    double best = 3;
    size_t owner = m.objects.size();
    index.query(Box(p, p).enlarged(Vector(2, 2)), [&](size_t i) {
        const auto &[edge, object] = sources[i];
        const auto &o = m.objects[object];
        double d = (side.point - project(side.point, edge)).length();
        if (!edge.parallel(side.edge))
            d += .25;
        if (d < best) {
            best = d;
            owner = object;
            side.ref = o.evidence.ref;
            side.source = o.evidence.source;
        }
    });
    return owner;
}
} // namespace
Finding distance(const kl::Region &a, const kl::Region &b, bool boundary, const Job &job) {
    Nearest n;
    auto ae = a.edges(), be = b.edges();
    for (auto i = ae.begin(); !i.at_end() && n.d > 0; ++i) {
        check(job);
        for (auto j = be.begin(); !j.at_end() && n.d > 0; ++j)
            n.pair(*i, *j);
    }
    if (!std::isfinite(n.d))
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
            for (auto p = r->begin(); !p.at_end() && n.d > 0; ++p)
                for (auto q = other->begin(); !q.at_end(); ++q) {
                    auto h = *p->begin_hull();
                    if (inside(h, *q)) {
                        n.add(P(h), P(h), {}, {});
                        break;
                    }
                }
        }
    }
    return n.result();
}
// Copper spacing needs polygon identity, so run the check on the complete
// merged layer. Tiling can cut one connected copper island in two and create
// false gaps along the tile boundary.
static void scan(const kl::Region &copper, Coord limit, const Job &job, std::vector<kl::EdgePair> &ordered) {
    check(job);
    if (copper.empty())
        return;
    kl::RegionCheckOptions options;
    options.zd_mode = kl::NeverIncludeZeroDistance;
    // Copper spacing is measured between distinct merged copper regions.
    // Intra-polygon notches belong to the same copper feature and are not
    // copper-to-copper spacing (CAM350 checks different nets/elements).
    auto pairs = copper.isolated_check(limit, options);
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
                               const std::vector<Nearest> &candidates, Coord width, const Job &job,
                               GapMerge mode, GapStats &stats, Membership *trace) {
    kl::Region markers;
    mergeGapMarkers(polys, width, job, mode, stats, markers);
    stats.mergedPolygons = markers.count();
    // Keep subtraction and witness assignment global, even for grouped unions.
    GapTimer tick;
    auto voids = markers - copper;
    stats.subtractMs = tick();
    check(job);
    voids.merge(true);
    stats.voidMergeMs = tick();
    check(job);
    std::vector<VoidTest> clusters;
    Items boxes;
    std::vector<Coord> left;
    for (auto it = voids.begin(); !it.at_end(); ++it) {
        check(job);
        boxes.emplace_back(it->box(), clusters.size());
        left.push_back(it->box().left());
        clusters.emplace_back(*it);
    }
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
            if (best[j] == candidates.size() || n.d < candidates[best[j]].d)
                best[j] = i;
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

void gaps(const kl::Region &copper, const Material &material, double radius, const Job &job, Stat &stat,
          const Emit &emitFinding) {
    auto b = copper.bbox();
    if (!std::isfinite(radius) || radius <= 0)
        throw std::range_error("间距搜索半径无效");
    auto limit = std::ceil(radius) + 1;
    if (limit + std::max({std::abs(double(b.left())), std::abs(double(b.bottom())), std::abs(double(b.right())),
                          std::abs(double(b.top()))}) >=
        kCoordMax)
        throw std::range_error("间距搜索范围超限");
    auto &stats = stat.gap.emplace();
    GapTimer tick;
    std::vector<kl::EdgePair> ordered;
    scan(copper, Coord(limit), job, ordered);
    stats.scanMs = tick();
    stat.input = ordered.size();
    std::sort(ordered.begin(), ordered.end());
    ordered.erase(std::unique(ordered.begin(), ordered.end()), ordered.end());
    std::vector<Nearest> candidates;
    stats.uniquePairs = ordered.size();
    std::vector<Polygon> markers;
    markers.reserve(ordered.size());
    candidates.reserve(ordered.size());
    Items sourceBoxes;
    Sources edges;
    for (size_t i = 0; i < material.objects.size(); ++i) {
        check(job);
        auto boundary = material.objects[i].shape.edges();
        for (auto e = boundary.begin(); !e.at_end(); ++e) {
            sourceBoxes.emplace_back(e->bbox(), edges.size());
            edges.emplace_back(*e, i);
        }
    }
    Index lookup(std::move(sourceBoxes));
    for (auto &pair : ordered) {
        check(job);
        Nearest n;
        n.pair(pair.first(), pair.second());
        if (n.d == 0)
            continue;
        Evidence ea, eb;
        ea.point = n.a;
        ea.edge = n.first;
        eb.point = n.b;
        eb.edge = n.second;
        auto oa = source(ea, material, lookup, edges);
        auto ob = source(eb, material, lookup, edges);
        if (oa < material.objects.size() && ob < material.objects.size() &&
            !material.objects[oa].net.empty() && material.objects[oa].net == material.objects[ob].net)
            continue;
        markers.push_back(pair.normalized().to_polygon(1));
        candidates.push_back(n);
    }
    stats.markers = markers.size();
    stats.prepareMs = tick();
    if (candidates.empty())
        return;
    ordered.clear();
    ordered.shrink_to_fit();
    check(job);
    Membership trace;
    auto winners = selectGaps(copper, markers, candidates, Coord(limit), job, job.gap.merge, stats,
                              job.gap.verify ? &trace : nullptr);
    if (job.gap.verify) {
        // Same immutable candidate array and source index. Equal ordered IDs
        // imply identical distances, edges, evidence and budget prefixes,
        // including measurements later suppressed as Grade::Clear.
        GapStats reference;
        GapTimer replay;
        Membership original;
        auto expected = selectGaps(copper, markers, candidates, Coord(limit), job, GapMerge::Global, reference, &original);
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
        source(x.a, material, lookup, edges);
        source(x.b, material, lookup, edges);
        ++stat.output;
        emitFinding(std::move(x));
    }
    stats.emitMs = tick();
}
} // namespace easydrc::dfm

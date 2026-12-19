#include "width_context.hpp"
#include "dfm/runtime/scheduler.hpp"
#include "dbEdgePairs.h"
#include "dbPolygonTools.h"
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
namespace easydrc::dfm {
namespace {
using namespace width_detail;
using Key = std::array<int64_t, 9>;

constexpr double rightAngleTolerance = 0.02 * kPi / 180;
constexpr double minOpposingCosine = -0.8660254037844386; // cos(30 degrees)

double cross(V a, V b) {
    return a.x() * b.y() - a.y() * b.x();
}

bool point_on_edge(P point, const kl::Edge &edge) {
    return distance(point, project(point, edge)) <= double(edgeTolerance);
}

bool opposing(const kl::Edge &a, const kl::Edge &b) {
    V da(P(a.p2()) - P(a.p1()));
    V db(P(b.p2()) - P(b.p1()));
    double lengths = da.double_length() * db.double_length();
    return lengths > 0 && dot(da, db) <= minOpposingCosine * lengths;
}

P at(const kl::Edge &edge, V axis, P origin, double t) {
    P p(edge.p1());
    return p + axis * (t - dot(p - origin, axis));
}

// A pair has at most four endpoints. Keep the canonical key on the stack.
template <size_t N> Key key(WidthKind kind, const P (&points)[N]) {
    static_assert(N <= 4);
    std::array<std::pair<int64_t, int64_t>, N> ordered;
    for (size_t i = 0; i < N; ++i)
        ordered[i] = {std::llround(points[i].x()), std::llround(points[i].y())};
    std::sort(ordered.begin(), ordered.end());
    Key result{};
    result[0] = int64_t(kind);
    for (size_t i = 0; i < N; ++i) {
        result[1 + 2 * i] = ordered[i].first;
        result[2 + 2 * i] = ordered[i].second;
    }
    return result;
}

bool enabled(WidthKind kind, const Entry &entry) {
    return kind == WidthKind::Neck ? entry.checkNecks : kind == WidthKind::Spike && entry.checkSpikes;
}

std::vector<double> limits(const Bands &bands) {
    if (!validBands(bands))
        throw std::range_error("铜宽阈值顺序无效或超限");
    std::vector<double> out = {bands.red, bands.yellow, bands.green};
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

kl::Region polygon_region(const std::vector<P> &points) {
    if (points.size() < 3)
        return {};
    std::vector<kl::Point> hull;
    hull.reserve(points.size());
    for (auto p : points) {
        auto q = int_point(p);
        if (hull.empty() || hull.back() != q)
            hull.push_back(q);
    }
    if (hull.size() > 1 && hull.front() == hull.back())
        hull.pop_back();
    if (hull.size() < 3)
        return {};
    kl::Polygon polygon;
    polygon.assign_hull(hull.begin(), hull.end());
    return polygon.area() > 0 ? kl::Region(polygon) : kl::Region{};
}

// A parallel pair measures the middle of its positive projection overlap.
// Return the mask and witness together so both scan paths use the same section.
kl::Region parallelRegion(const Edge &a, const Edge &b, P &centerA, P &centerB) {
    V axis = unit(P(a.p2()) - P(a.p1()));
    P origin(a.p1());
    auto ai = interval(a, axis, origin), bi = interval(b, axis, origin);
    double lo = std::max(ai.lo, bi.lo), hi = std::min(ai.hi, bi.hi);
    if (hi <= lo)
        return {};
    double middle = (lo + hi) * .5;
    centerA = at(a, axis, origin, middle);
    centerB = at(b, axis, origin, middle);
    return polygon_region(
        {at(a, axis, origin, lo), at(a, axis, origin, hi), at(b, axis, origin, hi), at(b, axis, origin, lo)});
}

bool coversEnd(const Context &context, size_t polygon, size_t ia, size_t ib, P a, P b) {
    V delta = b - a;
    double breadth = delta.double_length();
    if (!(breadth > 0))
        return false;
    V axis = delta * (1.0 / breadth);
    std::vector<Interval> spans;
    Box search(int_point(a), int_point(b));
    search = search.enlarged(kl::Vector(edgeTolerance + 1, edgeTolerance + 1));
    context.contourIndex->query(search, [&](size_t i) {
        if (i >= context.contours.size() || i == ia || i == ib)
            return;
        auto &candidate = context.contours[i];
        if (candidate.polygon != polygon || candidate.edge.is_degenerate())
            return;
        P p(candidate.edge.p1()), q(candidate.edge.p2());
        P middle((p.x() + q.x()) * .5, (p.y() + q.y()) * .5);
        if (std::max({std::abs(cross(axis, p - a)), std::abs(cross(axis, middle - a)), std::abs(cross(axis, q - a))}) >
            edgeTolerance)
            return;
        auto span = interval(candidate.edge, axis, a);
        span.lo = std::max(0.0, span.lo);
        span.hi = std::min(breadth, span.hi);
        if (span.hi > span.lo)
            spans.push_back(span);
    });
    std::sort(spans.begin(), spans.end(), [](const Interval &x, const Interval &y) { return x.lo < y.lo; });
    double covered = 0;
    for (auto span : spans) {
        if (span.lo > covered + edgeTolerance)
            return false;
        covered = std::max(covered, span.hi);
        if (covered >= breadth - edgeTolerance)
            return true;
    }
    return false;
}

double section_width(const Context &context, size_t polygon, P point, V normal) {
    std::vector<double> crossings;
    // Project each node onto the axis perpendicular to the section. Allow the
    // same endpoint extension as the exact test, plus one DBU for roundoff.
    auto intersects = [&](const Box &box) {
        double x1 = (box.left() - point.x()) * normal.y(), x2 = (box.right() - point.x()) * normal.y();
        double y1 = (box.bottom() - point.y()) * normal.x(), y2 = (box.top() - point.y()) * normal.x();
        double guard = 1 + angleTolerance * (std::abs(x2 - x1) + std::abs(y2 - y1));
        return std::min(x1, x2) <= std::max(y1, y2) + guard && std::min(y1, y2) <= std::max(x1, x2) + guard;
    };
    context.contourIndex->queryIf(intersects, [&](size_t i) {
        auto &candidate = context.contours[i];
        if (candidate.polygon != polygon)
            return;
        auto &value = candidate.edge;
        P a(value.p1()), b(value.p2());
        V direction = b - a;
        double denominator = cross(normal, direction);
        if (std::abs(denominator) <= angleTolerance)
            return;
        double along = cross(point - a, normal) / cross(direction, normal);
        if (along < -angleTolerance || along > 1 + angleTolerance)
            return;
        crossings.push_back(cross(point - a, direction) / denominator);
    });
    if (crossings.size() < 2)
        return 0;
    std::sort(crossings.begin(), crossings.end());
    crossings.erase(std::unique(crossings.begin(), crossings.end(),
                                [](double a, double b) { return std::abs(a - b) <= angleTolerance; }),
                    crossings.end());
    for (size_t i = 0; i + 1 < crossings.size(); i += 2)
        if (crossings[i] <= edgeTolerance && crossings[i + 1] >= -edgeTolerance)
            return crossings[i + 1] - crossings[i];
    return 0;
}

bool has_shoulder(const Context &context, size_t polygon, P a, P b, V axis, double breadth) {
    V normal{-axis.y(), axis.x()};
    double probe = std::max(4.0 * edgeTolerance, breadth * .1);
    P center((a.x() + b.x()) * .5, (a.y() + b.y()) * .5);
    auto wider = [&](P center, V direction) {
        double width = section_width(context, polygon, center + direction * probe, normal);
        return width > breadth + 4 * edgeTolerance;
    };
    return wider(center, axis) || wider(center, axis * -1.0);
}

WidthKind classify_parallel(const kl::Edge &a, const kl::Edge &b, const Context &context, size_t ia, size_t ib) {
    if (ia >= context.contours.size() || ib >= context.contours.size() || ia == ib)
        return WidthKind::Neck;
    auto &ca = context.contours[ia];
    auto &cb = context.contours[ib];
    if (ca.polygon != cb.polygon || ca.edge.is_degenerate() || cb.edge.is_degenerate())
        return WidthKind::Neck;
    V axis = unit(P(ca.edge.p2()) - P(ca.edge.p1()));
    P origin(ca.edge.p1());
    auto ai = interval(ca.edge, axis, origin);
    auto bi = interval(cb.edge, axis, origin);
    double lo = std::max(ai.lo, bi.lo);
    double hi = std::min(ai.hi, bi.hi);
    if (!(hi > lo))
        return WidthKind::Neck;
    int caps = 0;
    P uncappedA, uncappedB;
    for (double end : {lo, hi}) {
        auto qa = at(ca.edge, axis, origin, end);
        auto qb = at(cb.edge, axis, origin, end);
        if (coversEnd(context, ca.polygon, ia, ib, qa, qb))
            ++caps;
        else {
            uncappedA = qa;
            uncappedB = qb;
        }
    }
    if (caps == 1 && has_shoulder(context, ca.polygon, uncappedA, uncappedB, axis, lineDistance(ca.edge, cb.edge)))
        return WidthKind::Spike;
    return WidthKind::Neck;
}

// Expand a strict minimum between two hole tips along the tangent. The
// diagonal at the search limit bounds the reach on each side. Bevel the
// four corners to exclude the flanks outside the narrow section.
kl::Region tipBand(P a, P b, double width, double limit) {
    V axis = unit(b - a), tangent(-axis.y(), axis.x());
    double reach = std::sqrt((limit - width) * (limit + width));
    double bevel = std::min(width, reach) * .5;
    V end = tangent * reach, inset = axis * bevel, side = tangent * (reach - bevel);
    return polygon_region(
        {a - side, a + side, a + inset + end, b - inset + end, b + side, b - side, b - inset - end, a + inset - end});
}

struct Candidate {
    WidthKind kind = WidthKind::Neck;
    double value = 0;
    kl::Region local;
    kl::Edge aEdge, bEdge;
    P a, b;
    bool line = true;
    bool holeTips = false;
    Key key{};
};

// A one-grid step at a rounded join can face another edge even when
// the witness runs along the boundary. Such a step has no reliable
// tangent. Require a transverse section on the longer supporting edge.
bool supportedSection(const Candidate &c) {
    auto u = P(c.aEdge.p2()) - P(c.aEdge.p1());
    auto v = P(c.bEdge.p2()) - P(c.bEdge.p1());
    if (u.sq_double_length() > v.sq_double_length())
        std::swap(u, v);
    constexpr double resolution = 2 * edgeTolerance * edgeTolerance;
    if (u.sq_double_length() > resolution)
        return true;
    return v.sq_double_length() > resolution && std::abs(dot(c.b - c.a, v)) <= .5 * c.value * v.double_length();
}

// KLayout supplies clipped edges. The supplemental scan already has
// full contour indices, so it can skip the support lookup.
void addPair(const Context &context, const Entry &entry, double limit, const Edge &a, const Edge &b,
             std::vector<Candidate> &output, std::optional<std::pair<size_t, size_t>> indices = {}) {
    if (a.is_degenerate() || b.is_degenerate())
        return;
    const bool parallel = a.parallel(b);
    if (!parallel && !opposing(a, b))
        return;
    Candidate c;
    if (parallel) {
        c.value = lineDistance(a, b);
    } else {
        auto measured = measurePair(a, b, IntersectionMode::Continuous);
        c.value = measured.value;
        c.a = measured.a;
        c.b = measured.b;
    }
    if (!(c.value > 0 && c.value < limit) || assignedLimit(c.value, entry.bands) != limit)
        return;
    kl::Region mask;
    if (parallel) {
        mask = parallelRegion(a, b, c.a, c.b);
        if (mask.empty())
            return;
        if (!indices)
            indices = std::make_pair(context.contour_for(a), context.contour_for(b));
        c.kind = classify_parallel(a, b, context, indices->first, indices->second);
    } else {
        auto polygon = kl::EdgePair(a, b, true).normalized().to_polygon(0);
        if (polygon.area() <= 0)
            return;
        mask.insert(polygon);
    }
    if (!enabled(c.kind, entry) || !point_on_edge(c.a, a) || !point_on_edge(c.b, b))
        return;
    c.local = context.clip(mask);
    if (c.local.empty())
        return;
    c.local.merge(true);
    if (c.local.empty())
        return;
    c.aEdge = a;
    c.bEdge = b;
    c.key = key(c.kind, {P(a.p1()), P(a.p2()), P(b.p1()), P(b.p2())});
    output.push_back(std::move(c));
}

// A pair of facing convex hole vertices can have zero projection overlap.
// Check both incident edges, including the closing edge of each ring.
void holeNeck(const Context &context, const ContourEdge &a, const ContourEdge &b, double limit, const Entry &entry,
              std::vector<Candidate> &result) {
    if (!a.ring || !b.ring || a.polygon != b.polygon || a.ring == b.ring)
        return;
    P u(a.edge.p1()), v(b.edge.p1());
    double w = distance(u, v);
    if (!(w > 0 && w < limit) || assignedLimit(w, entry.bands) != limit)
        return;
    auto tip = [](const ContourEdge &e, P p, P q) {
        auto prev = P(e.previous) - p, next = P(e.edge.p2()) - p;
        return cross(prev, next) < 0 && dot(prev, q - p) < 0 && dot(next, q - p) < 0;
    };
    if (!tip(a, u, v) || !tip(b, v, u))
        return;
    // The complete witness must lie in copper. A third boundary blocks it.
    Edge witness(a.edge.p1(), b.edge.p1());
    bool blocked = false;
    context.contourIndex->query(witness.bbox(), [&](size_t i) {
        auto &e = context.contours[i].edge;
        if (e.p1() != witness.p1() && e.p2() != witness.p1() && e.p1() != witness.p2() && e.p2() != witness.p2() &&
            e.intersect_point(witness).first)
            blocked = true;
    });
    if (blocked)
        return;
    auto local = context.clip(tipBand(u, v, w, limit));
    if (local.count() != 1)
        return;
    Candidate c;
    c.value = w;
    c.local = std::move(local);
    c.aEdge = a.edge;
    c.bEdge = b.edge;
    c.a = u;
    c.b = v;
    c.holeTips = true;
    c.key = key(c.kind, {u, v});
    result.push_back(std::move(c));
}

void supplementalCandidates(const Context &context, double limit, const Entry &entry, const Job &job, size_t first,
                            size_t end, std::vector<Candidate> &result) {
    auto breadth = Coord(std::ceil(limit));
    for (size_t i = first; i < end; ++i) {
        check(job);
        auto &a = context.contours[i].edge;
        if (a.is_degenerate())
            continue;
        Box search = a.bbox().enlarged(kl::Vector(breadth, breadth));
        context.contourIndex->query(search, [&](size_t j) {
            if (j <= i || j >= context.contours.size())
                return;
            auto &b = context.contours[j].edge;
            if (entry.checkNecks)
                holeNeck(context, context.contours[i], context.contours[j], limit, entry, result);
            // Merged contours keep copper on the right. Parallel edges across
            // a clearance can leave slivers after clipping but cannot measure copper.
            if (b.is_degenerate() || !a.parallel(b) || a.side_of(b.p1()) >= 0 || b.side_of(a.p1()) >= 0)
                return;
            addPair(context, entry, limit, a, b, result, std::make_pair(i, j));
        });
    }
}

std::vector<Candidate> spike_candidates(const Context &context, double breadth, const Job &job) {
    std::vector<Candidate> result;
    for (auto &polygon : context.polygons) {
        check(job);
        std::vector<P> vertices;
        for (auto p = polygon.begin_hull(); p != polygon.end_hull(); ++p)
            vertices.emplace_back(*p);
        if (vertices.size() < 3)
            continue;
        // KLayout sorts every edge in the constructor. Reuse it for this hull only.
        std::optional<kl::inside_poly_test<kl::Polygon>> inside;
        for (size_t i = 0; i < vertices.size(); ++i) {
            check(job);
            auto v = vertices[i];
            auto prev = vertices[(i + vertices.size() - 1) % vertices.size()];
            auto next = vertices[(i + 1) % vertices.size()];
            V u = prev - v, w = next - v;
            double lu = u.double_length(), lw = w.double_length();
            if (!(lu > 0) || !(lw > 0))
                continue;
            u = u * (1.0 / lu);
            w = w * (1.0 / lw);
            double angle = std::acos(std::clamp(dot(u, w), -1.0, 1.0));
            if (!(angle < kPi * .5 - rightAngleTolerance))
                continue;
            V bisector = u + w;
            if (bisector.double_length() <= angleTolerance)
                continue;
            bisector = unit(bisector);
            double probeDistance = std::max(1.0, std::min({breadth * .05, lu * .05, lw * .05}));
            auto probe = int_point(v + bisector * probeDistance);
            if (!polygon.box().contains(probe))
                continue;
            if (!inside)
                inside.emplace(polygon);
            if ((*inside)(probe) < 0)
                continue;
            double sine = std::sin(angle * .5);
            if (!(sine > 0))
                continue;
            double reach = breadth / (2 * sine);
            reach = std::min({reach, lu, lw});
            if (!(reach > 0))
                continue;
            auto pa = v + u * reach, pb = v + w * reach;
            auto local = context.clip(polygon_region({v, pa, pb}));
            if (local.empty())
                continue;
            local.merge(true);
            Candidate c;
            c.kind = WidthKind::Spike;
            c.value = 0;
            c.local = std::move(local);
            c.aEdge = kl::Edge(int_point(prev), int_point(v));
            c.bEdge = kl::Edge(int_point(v), int_point(next));
            c.a = c.b = v;
            c.line = false;
            c.key = key(c.kind, {v, pa, pb});
            result.push_back(std::move(c));
        }
    }
    return result;
}

using Buckets = std::map<std::pair<double, WidthKind>, std::vector<Candidate>>;

std::vector<Finding> finish(const Buckets &buckets, const Material &material, const Context &context,
                            const Entry &entry, const Job &job) {
    std::vector<Finding> findings;
    for (auto &[bucketKey, candidates] : buckets) {
        check(job);
        auto kind = bucketKey.second;
        kl::Region combined;
        for (auto &candidate : candidates) {
            check(job);
            for (auto p = candidate.local.begin(); !p.at_end(); ++p)
                combined.insert(*p);
        }
        std::vector<std::pair<Box, size_t>> candidateBoxes;
        candidateBoxes.reserve(candidates.size());
        for (size_t i = 0; i < candidates.size(); ++i)
            candidateBoxes.emplace_back(candidates[i].local.bbox(), i);
        Index candidateIndex(std::move(candidateBoxes));
        const double gate = bucketKey.first * bucketKey.first * entry.failurePercent / 100;
        auto rank = [&](size_t i) { return std::tie(candidates[i].value, candidates[i].key); };
        aggregateRegions(
            combined, job,
            [&](const Polygon &polygon) {
                kl::Region component(polygon);
                double area = double(component.area());
                if (area < gate)
                    return;
                // A lower-ranked candidate cannot win. Avoid intersecting every
                // local patch with a potentially very large merged component.
                size_t winner = candidates.size();
                std::optional<Context> local;
                if (polygon.vertices() > 128)
                    local.emplace(component, context.sources, job);
                candidateIndex.query(polygon.box(), [&](size_t i) {
                    check(job);
                    reduceMinimum(winner, i, candidates.size(), rank, [&] {
                        auto &candidate = candidates[i];
                        if (candidate.line) {
                            if (!candidate.holeTips && !supportedSection(candidate))
                                return false;
                            // Clipped patches can touch multiple components. The witness
                            // must belong to the component whose minimum it represents.
                            auto mid = int_point(candidate.a + (candidate.b - candidate.a) * .5);
                            if (!polygon.box().contains(mid) || kl::inside_poly(polygon.begin_edge(), mid) < 0)
                                return false;
                        }
                        return local ? !local->clip(candidate.local).empty() : !(component & candidate.local).empty();
                    });
                });
                if (winner == candidates.size())
                    return;
                auto &best = candidates[winner];
                auto finding = Measurement{best.value, best.a, best.b, best.aEdge, best.bEdge}.result();
                finding.widthKind = kind;
                finding.areaDbu2 = area;
                finding.limitDbu = bucketKey.first;
                finding.region.push_back(polygon);
                finding.line = best.line;
                const auto owners = context.sources.bind(finding, material, SourceMatch::SupportingLine);
                if (!best.holeTips || owners.first != owners.second)
                    refineSurfaceWidth(finding, context, material, owners, entry, job);
                findings.push_back(std::move(finding));
                // Continuous necks may meet at one vertex at a bend. Retain separate spike tips.
            },
            kind != WidthKind::Neck);
    }
    std::stable_sort(findings.begin(), findings.end(), [](const Finding &a, const Finding &b) {
        auto boxA = a.region.empty() ? Box{} : a.region.front().box();
        auto boxB = b.region.empty() ? Box{} : b.region.front().box();
        return std::make_tuple(a.limitDbu, a.widthKind, a.value, boxA.left(), boxA.bottom(), boxA.right(), boxA.top(),
                               a.areaDbu2) < std::make_tuple(b.limitDbu, b.widthKind, b.value, boxB.left(),
                                                             boxB.bottom(), boxB.right(), boxB.top(), b.areaDbu2);
    });
    return findings;
}
} // namespace

void widths(const CopperInput &input, const Entry &entry, const Job &job, Stat &stat, const Emit &emitFinding) {
    const auto &copper = input.copper;
    auto &scheduler = input.scheduler;
    check(job);
    stat.input = 0;
    stat.output = 0;
    if (copper.empty() || (!entry.checkNecks && !entry.checkSpikes))
        return;
    if (!validFailurePercent(entry.failurePercent))
        throw std::range_error("铜宽面积过滤百分比超限");

    auto bands = limits(entry.bands);
    width_detail::Context context(copper, input.sources, job);
    std::vector<Buckets> results(bands.size());
    std::vector<uint64_t> counts(bands.size());
    std::vector<kl::Region> copies;
    if (scheduler.workers() > 1)
        copies.assign(bands.size() - 1, copper);
    auto scanBand = [&](size_t i) {
        auto &layer = i && !copies.empty() ? copies[i - 1] : copper;
        auto &buckets = results[i];
        auto &count = counts[i];
        double limit = bands[i];
        std::set<Key> seen;
        check(job);
        auto breadth = Coord(std::ceil(limit));
        kl::RegionCheckOptions options(false, kl::Euclidian, 90.0, 0, std::numeric_limits<kl::Coord>::max(), true,
                                       kl::NoOppositeFilter, kl::NoRectFilter, false, kl::IgnoreProperties,
                                       kl::IncludeZeroDistanceWhenTouching);
        auto pairs = layer.width_check(breadth, options);
        auto collect = [&](std::vector<Candidate> &block) {
            for (auto &candidate : block)
                if (seen.insert(candidate.key).second)
                    buckets[{limit, candidate.kind}].push_back(std::move(candidate));
        };
        // Each band has a different candidate density. Keep only a bounded
        // window in flight, then deduplicate in the original KLayout order.
        constexpr size_t chunk = 256;
        const size_t window = chunk * scheduler.workers() * 4;
        std::vector<kl::EdgePair> pending;
        pending.reserve(std::min(window, pairs.count()));
        for (auto it = pairs.begin(); !it.at_end();) {
            check(job);
            pending.clear();
            while (!it.at_end() && pending.size() < window) {
                pending.push_back(*it);
                ++it;
            }
            count += pending.size();
            std::vector<std::vector<Candidate>> blocks((pending.size() + chunk - 1) / chunk);
            auto process = [&](size_t block) {
                auto end = std::min(pending.size(), (block + 1) * chunk);
                for (size_t j = block * chunk; j < end; ++j) {
                    check(job);
                    addPair(context, entry, limit, pending[j].first(), pending[j].second(), blocks[block]);
                }
            };
            scheduler.parallel(blocks.size(), process);
            for (auto &block : blocks)
                collect(block);
        }
        constexpr size_t edgesPerBlock = 1024;
        size_t blockCount = (context.contours.size() + edgesPerBlock - 1) / edgesPerBlock;
        std::vector<std::vector<Candidate>> extra(blockCount);
        auto scan = [&](size_t block) {
            supplementalCandidates(context, limit, entry, job, block * edgesPerBlock,
                                   std::min((block + 1) * edgesPerBlock, context.contours.size()), extra[block]);
        };
        scheduler.parallel(blockCount, scan);
        for (auto &block : extra) {
            if (block.size() > std::numeric_limits<uint64_t>::max() - count)
                throw std::overflow_error("width candidate count overflow");
            count += block.size();
            collect(block);
        }
        if (entry.checkSpikes && i == 0) {
            auto spikes = spike_candidates(context, breadth, job);
            collect(spikes);
        }
    };
    scheduler.parallel(bands.size(), scanBand);
    Buckets buckets;
    for (size_t i = 0; i < bands.size(); ++i) {
        stat.input += counts[i];
        buckets.merge(results[i]);
    }
    auto findings = finish(buckets, input.material, context, entry, job);
    for (auto &finding : findings) {
        check(job);
        if (stat.output == std::numeric_limits<uint64_t>::max())
            throw std::overflow_error("铜宽输出计数溢出");
        ++stat.output;
        emitFinding(std::move(finding));
    }
}
} // namespace easydrc::dfm

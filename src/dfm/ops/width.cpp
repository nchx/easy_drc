#include "geometry.hpp"
#include "dbEdgePairs.h"
#include "dbPolygonTools.h"
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
namespace easydrc::dfm {
namespace {
using P = kl::DPoint;
using V = kl::DVector;
using Key = std::array<int64_t, 9>;

constexpr double angleTolerance = 1e-7;
constexpr double rightAngleTolerance = 0.02 * kPi / 180;
constexpr int64_t edgeTolerance = 2;
constexpr double minOpposingCosine = -0.8660254037844386; // cos(30 degrees)

kl::Point int_point(P p) {
    return kl::Point(kl::Coord(std::llround(p.x())), kl::Coord(std::llround(p.y())));
}

V unit(V v) {
    double length = v.double_length();
    if (!(length > 0) || !std::isfinite(length))
        throw std::runtime_error("铜宽零长度边");
    return v * (1.0 / length);
}

double distance(P a, P b) {
    return (a - b).double_length();
}

double dot(V a, V b) {
    return a.x() * b.x() + a.y() * b.y();
}

double cross(V a, V b) {
    return a.x() * b.y() - a.y() * b.x();
}

P project(P p, const kl::Edge &edge) {
    P a(edge.p1()), b(edge.p2());
    V d = b - a;
    double length = d.sq_double_length();
    if (!(length > 0))
        return a;
    double t = std::clamp(dot(p - a, d) / length, 0.0, 1.0);
    return a + d * t;
}

bool point_on_edge(P point, const kl::Edge &edge) {
    return distance(point, project(point, edge)) <= double(edgeTolerance);
}

double segment_distance(P a, P b, P c, P d, P *pa = nullptr, P *pb = nullptr) {
    V ab = b - a, cd = d - c;
    if (double denominator = cross(ab, cd); std::abs(denominator) > 1e-12) {
        double t = cross(c - a, cd) / denominator;
        double u = cross(c - a, ab) / denominator;
        if (t >= -angleTolerance && t <= 1 + angleTolerance && u >= -angleTolerance &&
            u <= 1 + angleTolerance) {
            auto q = a + ab * t;
            if (pa)
                *pa = q;
            if (pb)
                *pb = q;
            return 0;
        }
    }
    struct Nearest {
        double value = std::numeric_limits<double>::infinity();
        P a, b;
        void add(P x, P y) {
            double d = distance(x, y);
            if (d < value) {
                value = d;
                a = x;
                b = y;
            }
        }
    } nearest;
    for (auto p : {a, b})
        nearest.add(p, project(p, kl::Edge(int_point(c), int_point(d))));
    for (auto p : {c, d})
        nearest.add(project(p, kl::Edge(int_point(a), int_point(b))), p);
    if (pa)
        *pa = nearest.a;
    if (pb)
        *pb = nearest.b;
    return nearest.value;
}

double line_distance(const kl::Edge &a, const kl::Edge &b) {
    P p(a.p1()), q(a.p2());
    V d = q - p;
    double length = d.double_length();
    if (!(length > 0))
        return std::numeric_limits<double>::infinity();
    return std::abs(cross(d, P(b.p1()) - p)) / length;
}

struct Interval {
    double lo = 0, hi = 0;
};

Interval interval(const kl::Edge &edge, V axis, P origin) {
    double a = dot(P(edge.p1()) - origin, axis);
    double b = dot(P(edge.p2()) - origin, axis);
    return {std::min(a, b), std::max(a, b)};
}

bool positiveProjection(const kl::Edge &a, const kl::Edge &b) {
    if (a.is_degenerate() || b.is_degenerate() || !a.parallel(b))
        return false;
    V axis = unit(P(a.p2()) - P(a.p1()));
    P origin(a.p1());
    auto ai = interval(a, axis, origin);
    auto bi = interval(b, axis, origin);
    return std::min(ai.hi, bi.hi) > std::max(ai.lo, bi.lo);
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

Key key(WidthKind kind, std::initializer_list<P> points) {
    std::vector<std::tuple<int64_t, int64_t>> ordered;
    for (auto p : points)
        ordered.emplace_back(int64_t(std::llround(p.x())), int64_t(std::llround(p.y())));
    std::sort(ordered.begin(), ordered.end());
    Key result{};
    result[0] = int64_t(kind);
    for (size_t i = 0; i < ordered.size() && i < 4; ++i) {
        result[1 + 2 * i] = std::get<0>(ordered[i]);
        result[2 + 2 * i] = std::get<1>(ordered[i]);
    }
    return result;
}

bool enabled(WidthKind kind, const Entry &entry) {
    return kind == WidthKind::Neck ? entry.checkNecks : kind == WidthKind::Spike && entry.checkSpikes;
}

std::vector<double> limits(const Bands &bands) {
    if (!(bands.red > 0 && bands.red <= bands.yellow && bands.yellow <= bands.green))
        throw std::range_error("铜宽阈值顺序无效");
    std::vector<double> out = {bands.red, bands.yellow, bands.green};
    for (double value : out)
        if (!std::isfinite(value) || !(value > 0) || value >= kCoordMax / 4)
            throw std::range_error("铜宽阈值超限");
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

kl::Coord search_distance(double value) {
    double count = std::ceil(value);
    if (!std::isfinite(count) || count < 1 || count >= kCoordMax)
        throw std::range_error("铜宽搜索范围超限");
    return kl::Coord(count);
}

bool polygon_contains(const kl::Polygon &polygon, P p) {
    auto q = int_point(p);
    return polygon.box().contains(q) && kl::inside_poly_test<kl::Polygon>(polygon)(q) >= 0;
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

struct ContourEdge {
    kl::Edge edge;
    size_t polygon = 0;
};

struct Context {
    std::vector<kl::Polygon> polygons;
    std::vector<ContourEdge> contours;
    std::vector<std::pair<Box, size_t>> contourBoxes;
    std::unique_ptr<Index> contourIndex;
    std::vector<std::pair<kl::Edge, size_t>> sourceEdges;
    std::vector<std::pair<Box, size_t>> sourceBoxes;
    std::unique_ptr<Index> sourceIndex;

    Context(const kl::Region &copper, const Material &material, const Job &job) {
        for (auto p = copper.begin(); !p.at_end(); ++p) {
            check(job);
            polygons.push_back(*p);
            size_t polygon = polygons.size() - 1;
            for (auto edge = p->begin_edge(); !edge.at_end(); ++edge) {
                auto value = *edge;
                contourBoxes.emplace_back(value.bbox(), contours.size());
                contours.push_back({value, polygon});
            }
        }
        if (!contourBoxes.empty())
            contourIndex = std::make_unique<Index>(std::move(contourBoxes));
        for (size_t i = 0; i < material.objects.size(); ++i) {
            check(job);
            auto boundary = material.objects[i].shape.edges();
            for (auto edge = boundary.begin(); !edge.at_end(); ++edge) {
                sourceBoxes.emplace_back(edge->bbox(), sourceEdges.size());
                sourceEdges.emplace_back(*edge, i);
            }
        }
        if (!sourceBoxes.empty())
            sourceIndex = std::make_unique<Index>(std::move(sourceBoxes));
    }

    size_t contour_for(const kl::Edge &needle) const {
        if (!contourIndex || needle.is_degenerate())
            return contours.size();
        size_t best = contours.size();
        double bestDistance = std::numeric_limits<double>::infinity();
        double bestOverlap = -1;
        Box search = needle.bbox().enlarged(kl::Vector(edgeTolerance + 1, edgeTolerance + 1));
        contourIndex->query(search, [&](size_t i) {
            if (i >= contours.size())
                return;
            auto &edge = contours[i].edge;
            if (edge.is_degenerate() || !edge.parallel(needle))
                return;
            double d = line_distance(needle, edge);
            if (d > edgeTolerance)
                return;
            V axis = unit(P(edge.p2()) - P(edge.p1()));
            P origin(edge.p1());
            auto a = interval(needle, axis, origin);
            auto b = interval(edge, axis, origin);
            double overlap = std::min(a.hi, b.hi) - std::max(a.lo, b.lo);
            if (overlap < -edgeTolerance)
                return;
            if (d < bestDistance - angleTolerance ||
                (std::abs(d - bestDistance) <= angleTolerance && overlap > bestOverlap)) {
                best = i;
                bestDistance = d;
                bestOverlap = overlap;
            }
        });
        return best;
    }
};

void bind_source(Evidence &evidence, const kl::Edge &edge, P where, const Material &material,
                 const Context &context) {
    evidence.edge = edge;
    evidence.point = where;
    if (!context.sourceIndex) {
        evidence.source = material.source.source;
        return;
    }
    size_t owner = material.objects.size();
    double best = std::numeric_limits<double>::infinity();
    Box search = edge.bbox();
    auto wherePoint = int_point(where);
    search += Box(wherePoint, wherePoint);
    search = search.enlarged(kl::Vector(edgeTolerance, edgeTolerance));
    context.sourceIndex->query(search, [&](size_t i) {
        auto &[candidate, object] = context.sourceEdges[i];
        double d = line_distance(edge, candidate);
        if (d > edgeTolerance)
            return;
        if (!candidate.parallel(edge))
            d += .25;
        if (d < best || (d == best && object < owner)) {
            best = d;
            owner = object;
        }
    });
    if (owner < material.objects.size()) {
        evidence.ref = material.objects[owner].evidence.ref;
        evidence.source = material.objects[owner].evidence.source;
    } else
        evidence.source = material.source.source;
}

struct PairGeometry {
    double value = std::numeric_limits<double>::infinity();
    P a, b;
};

struct PairRegion {
    kl::Region region;
    std::optional<std::pair<P, P>> overlapCenters;
};

PairGeometry measure_pair(const kl::Edge &a, const kl::Edge &b) {
    PairGeometry result;
    result.value = segment_distance(P(a.p1()), P(a.p2()), P(b.p1()), P(b.p2()), &result.a, &result.b);
    if (a.parallel(b))
        result.value = line_distance(a, b);
    return result;
}

PairRegion pair_region(const kl::Edge &a, const kl::Edge &b) {
    if (a.parallel(b) && !a.is_degenerate() && !b.is_degenerate()) {
        V axis = unit(P(a.p2()) - P(a.p1()));
        P origin(a.p1());
        auto ai = interval(a, axis, origin);
        auto bi = interval(b, axis, origin);
        double lo = std::max(ai.lo, bi.lo);
        double hi = std::min(ai.hi, bi.hi);
        if (hi > lo) {
            auto a0 = at(a, axis, origin, lo), a1 = at(a, axis, origin, hi);
            auto b0 = at(b, axis, origin, lo), b1 = at(b, axis, origin, hi);
            PairRegion result;
            result.region = polygon_region({a0, a1, b1, b0});
            double middle = (lo + hi) * .5;
            result.overlapCenters = std::pair<P, P>{at(a, axis, origin, middle), at(b, axis, origin, middle)};
            return result;
        }
    }
    auto normalized = kl::EdgePair(a, b, true).normalized();
    auto polygon = normalized.to_polygon(0);
    if (polygon.area() <= 0)
        return {};
    PairRegion result;
    result.region = kl::Region(polygon);
    return result;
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
        if (std::max({std::abs(cross(axis, p - a)), std::abs(cross(axis, middle - a)),
                      std::abs(cross(axis, q - a))}) > edgeTolerance)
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

double section_width(const kl::Polygon &polygon, P point, V normal) {
    std::vector<double> crossings;
    for (auto edge = polygon.begin_edge(); !edge.at_end(); ++edge) {
        auto value = *edge;
        P a(value.p1()), b(value.p2());
        V direction = b - a;
        double denominator = cross(normal, direction);
        if (std::abs(denominator) <= angleTolerance)
            continue;
        double along = cross(point - a, normal) / cross(direction, normal);
        if (along < -angleTolerance || along > 1 + angleTolerance)
            continue;
        crossings.push_back(cross(point - a, direction) / cross(normal, direction));
    }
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

bool has_shoulder(const kl::Polygon &polygon, P a, P b, V axis, double breadth) {
    V normal{-axis.y(), axis.x()};
    double probe = std::max(4.0 * edgeTolerance, breadth * .1);
    P center((a.x() + b.x()) * .5, (a.y() + b.y()) * .5);
    auto wider = [&](P center, V direction) {
        double width = section_width(polygon, center + direction * probe, normal);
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
    std::optional<bool> shoulder;
    for (double end : {lo, hi}) {
        auto qa = at(ca.edge, axis, origin, end);
        auto qb = at(cb.edge, axis, origin, end);
        bool capped = false;
        capped = coversEnd(context, ca.polygon, ia, ib, qa, qb);
        if (capped)
            ++caps;
        else if (!shoulder)
            shoulder = has_shoulder(context.polygons[ca.polygon], qa, qb, axis, line_distance(ca.edge, cb.edge));
    }
    return caps == 1 && shoulder.value_or(false) ? WidthKind::Spike : WidthKind::Neck;
}

struct Candidate {
    WidthKind kind = WidthKind::Neck;
    double value = 0;
    kl::Region local;
    kl::Edge aEdge, bEdge;
    P a, b;
    bool line = true;
    Key key{};
};

std::vector<Candidate> parallel_candidates(const Context &context, const kl::Region &copper, double limit,
                                           const Entry &entry, const Job &job) {
    std::vector<Candidate> result;
    if (!context.contourIndex)
        return result;
    double breadth = search_distance(limit);
    for (size_t i = 0; i < context.contours.size(); ++i) {
        check(job);
        auto &a = context.contours[i].edge;
        if (a.is_degenerate())
            continue;
        Box search = a.bbox().enlarged(kl::Vector(kl::Coord(breadth), kl::Coord(breadth)));
        context.contourIndex->query(search, [&](size_t j) {
            if (j <= i || j >= context.contours.size())
                return;
            auto &b = context.contours[j].edge;
            if (b.is_degenerate() || !a.parallel(b))
                return;
            double value = line_distance(a, b);
            if (!std::isfinite(value) || !(value > 0) || !(value < limit) ||
                std::abs(assignedLimit(value, entry.bands) - limit) > angleTolerance)
                return;
            if (!positiveProjection(a, b))
                return;
            auto kind = classify_parallel(a, b, context, i, j);
            if (!enabled(kind, entry))
                return;
            auto pairRegion = pair_region(a, b);
            if (!pairRegion.overlapCenters)
                return;
            auto [centerA, centerB] = *pairRegion.overlapCenters;
            if (!point_on_edge(centerA, a) || !point_on_edge(centerB, b))
                return;
            auto local = pairRegion.region & copper;
            if (local.empty())
                return;
            local.merge(true);
            if (local.empty())
                return;
            Candidate candidate;
            candidate.kind = kind;
            candidate.value = value;
            candidate.local = std::move(local);
            candidate.aEdge = a;
            candidate.bEdge = b;
            candidate.a = centerA;
            candidate.b = centerB;
            candidate.key = key(kind, {P(a.p1()), P(a.p2()), P(b.p1()), P(b.p2())});
            result.push_back(std::move(candidate));
        });
    }
    return result;
}

std::vector<Candidate> spike_candidates(const Context &context, const kl::Region &copper, double breadth,
                                        const Job &job) {
    std::vector<Candidate> result;
    for (auto &polygon : context.polygons) {
        check(job);
        std::vector<P> vertices;
        for (auto p = polygon.begin_hull(); p != polygon.end_hull(); ++p)
            vertices.emplace_back(*p);
        if (vertices.size() < 3)
            continue;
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
            if (!polygon_contains(polygon, v + bisector * probeDistance))
                continue;
            double sine = std::sin(angle * .5);
            if (!(sine > 0))
                continue;
            double reach = breadth / (2 * sine);
            reach = std::min({reach, lu, lw});
            if (!(reach > 0))
                continue;
            auto pa = v + u * reach, pb = v + w * reach;
            auto local = polygon_region({v, pa, pb}) & copper;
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

struct Component {
    kl::Polygon polygon;
    double area = 0;
    std::vector<const Candidate *> candidates;
};

std::vector<Finding> finish(const std::map<std::pair<double, int>, std::vector<Candidate>> &buckets,
                            const Material &material, const Context &context, const Entry &entry,
                            const Job &job) {
    std::vector<Finding> findings;
    for (auto &[bucketKey, candidates] : buckets) {
        check(job);
        auto kind = WidthKind(bucketKey.second);
        if (!enabled(kind, entry) || candidates.empty())
            continue;
        kl::Region combined;
        for (auto &candidate : candidates) {
            check(job);
            for (auto p = candidate.local.begin(); !p.at_end(); ++p)
                combined.insert(*p);
        }
        combined.merge(true);
        std::vector<std::pair<Box, size_t>> candidateBoxes;
        candidateBoxes.reserve(candidates.size());
        for (size_t i = 0; i < candidates.size(); ++i)
            candidateBoxes.emplace_back(candidates[i].local.bbox(), i);
        Index candidateIndex(std::move(candidateBoxes));
        std::vector<Component> components;
        for (auto p = combined.begin(); !p.at_end(); ++p) {
            check(job);
            kl::Region component(*p);
            double area = double(component.area());
            double gate = bucketKey.first * bucketKey.first * entry.failurePercent / 100;
            if (area < gate)
                continue;
            Component result{*p, area, {}};
            candidateIndex.query(component.bbox(), [&](size_t i) {
                if (i < candidates.size() && !(component & candidates[i].local).empty())
                    result.candidates.push_back(&candidates[i]);
            });
            if (!result.candidates.empty())
                components.push_back(std::move(result));
        }
        for (auto &component : components) {
            auto best = *std::min_element(component.candidates.begin(), component.candidates.end(),
                                          [](auto a, auto b) {
                                              return std::tie(a->value, a->key) < std::tie(b->value, b->key);
                                          });
            Finding finding;
            finding.value = best->value;
            finding.widthKind = kind;
            finding.areaDbu2 = component.area;
            finding.limitDbu = bucketKey.first;
            finding.region.push_back(component.polygon);
            finding.line = best->line;
            bind_source(finding.a, best->aEdge, best->a, material, context);
            bind_source(finding.b, best->bEdge, best->b, material, context);
            findings.push_back(std::move(finding));
        }
    }
    std::stable_sort(findings.begin(), findings.end(), [](const Finding &a, const Finding &b) {
        auto boxA = a.region.empty() ? Box{} : a.region.front().box();
        auto boxB = b.region.empty() ? Box{} : b.region.front().box();
        return std::make_tuple(a.limitDbu, a.widthKind, a.value, boxA.left(), boxA.bottom(), boxA.right(), boxA.top(),
                               a.areaDbu2) <
               std::make_tuple(b.limitDbu, b.widthKind, b.value, boxB.left(), boxB.bottom(), boxB.right(), boxB.top(),
                               b.areaDbu2);
    });
    return findings;
}
} // namespace

void widths(const kl::Region &copper, const Material &material, const Entry &entry, const Job &job, Stat &stat,
            const Emit &emitFinding) {
    check(job);
    stat.input = 0;
    stat.output = 0;
    if (copper.empty() || (!entry.checkNecks && !entry.checkSpikes))
        return;
    if (!std::isfinite(entry.failurePercent) || entry.failurePercent < 0 || entry.failurePercent > 100)
        throw std::range_error("铜宽面积过滤百分比超限");

    auto bands = limits(entry.bands);
    Context context(copper, material, job);
    std::map<std::pair<double, int>, std::vector<Candidate>> buckets;
    std::set<std::pair<double, Key>> seen;

    for (double limit : bands) {
        check(job);
        double breadth = search_distance(limit);
        kl::RegionCheckOptions options(false, kl::Euclidian, 90.0, 0, std::numeric_limits<kl::Coord>::max(), true,
                                       kl::NoOppositeFilter, kl::NoRectFilter, false, kl::IgnoreProperties,
                                       kl::IncludeZeroDistanceWhenTouching);
        auto pairs = copper.width_check(kl::Coord(breadth), options);
        for (auto pair = pairs.begin(); !pair.at_end(); ++pair) {
            check(job);
            if (stat.input == std::numeric_limits<uint64_t>::max())
                throw std::overflow_error("铜宽输入计数溢出");
            ++stat.input;
            if (pair->parallel() && !positiveProjection(pair->first(), pair->second()))
                continue;
            auto geometry = measure_pair(pair->first(), pair->second());
            if (!std::isfinite(geometry.value) || !(geometry.value > 0) || !(geometry.value < limit))
                continue;
            if (std::abs(assignedLimit(geometry.value, entry.bands) - limit) > angleTolerance)
                continue;
            if (!pair->parallel() && !opposing(pair->first(), pair->second()))
                continue;
            auto ia = context.contour_for(pair->first());
            auto ib = context.contour_for(pair->second());
            auto kind = pair->parallel() ? classify_parallel(pair->first(), pair->second(), context, ia, ib)
                                         : WidthKind::Neck;
            if (!enabled(kind, entry))
                continue;
            auto pairRegion = pair_region(pair->first(), pair->second());
            P centerA, centerB;
            if (pair->parallel()) {
                if (!pairRegion.overlapCenters)
                    continue;
                std::tie(centerA, centerB) = *pairRegion.overlapCenters;
            } else {
                centerA = geometry.a;
                centerB = geometry.b;
            }
            if (!point_on_edge(centerA, pair->first()) || !point_on_edge(centerB, pair->second()))
                continue;
            auto local = pairRegion.region & copper;
            if (local.empty())
                continue;
            local.merge(true);
            if (local.empty())
                continue;
            Candidate candidate;
            candidate.kind = kind;
            candidate.value = geometry.value;
            candidate.local = std::move(local);
            candidate.aEdge = pair->first();
            candidate.bEdge = pair->second();
            candidate.a = centerA;
            candidate.b = centerB;
            candidate.key = key(kind, {P(candidate.aEdge.p1()), P(candidate.aEdge.p2()), P(candidate.bEdge.p1()),
                                      P(candidate.bEdge.p2())});
            if (seen.emplace(limit, candidate.key).second)
                buckets[{limit, int(kind)}].push_back(std::move(candidate));
        }
        auto parallel = parallel_candidates(context, copper, limit, entry, job);
        if (parallel.size() > std::numeric_limits<uint64_t>::max() - stat.input)
            throw std::overflow_error("铜宽输入计数溢出");
        stat.input += parallel.size();
        for (auto &candidate : parallel)
            if (seen.emplace(limit, candidate.key).second)
                buckets[{limit, int(candidate.kind)}].push_back(std::move(candidate));
        if (std::abs(limit - bands.front()) <= angleTolerance) {
            for (auto &candidate : spike_candidates(context, copper, breadth, job)) {
                if (!enabled(candidate.kind, entry))
                    continue;
                if (seen.emplace(limit, candidate.key).second)
                    buckets[{limit, int(candidate.kind)}].push_back(std::move(candidate));
            }
        }
    }

    auto findings = finish(buckets, material, context, entry, job);
    for (auto &finding : findings) {
        check(job);
        if (stat.output == std::numeric_limits<uint64_t>::max())
            throw std::overflow_error("铜宽输出计数溢出");
        ++stat.output;
        emitFinding(std::move(finding));
    }
}
} // namespace easydrc::dfm

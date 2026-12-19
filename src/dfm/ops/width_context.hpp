#pragma once
#include "geometry.hpp"
#include "dbEdgeProcessor.h"
#include <algorithm>

namespace easydrc::dfm::width_detail {
using P = kl::DPoint;
using V = kl::DVector;
constexpr double angleTolerance = 1e-7;

inline kl::Point int_point(P p) {
    return kl::Point(kl::Coord(std::llround(p.x())), kl::Coord(std::llround(p.y())));
}

inline V unit(V v) {
    double length = v.double_length();
    if (!(length > 0) || !std::isfinite(length))
        throw std::runtime_error("铜宽零长度边");
    return v * (1.0 / length);
}

inline double distance(P a, P b) {
    return (a - b).double_length();
}

inline double dot(V a, V b) {
    return a.x() * b.x() + a.y() * b.y();
}

struct Interval {
    double lo = 0, hi = 0;
};

inline Interval interval(const kl::Edge &edge, V axis, P origin) {
    double a = dot(P(edge.p1()) - origin, axis);
    double b = dot(P(edge.p2()) - origin, axis);
    return {std::min(a, b), std::max(a, b)};
}

struct ContourEdge {
    kl::Edge edge;
    size_t polygon = 0;
    size_t ring = 0;
    Point previous;
};

// Retain complete source edges near the mask and preserve the winding of
// each ring separately. Chains outside the guard box can be collapsed.
struct Chain {
    Box bounds;
    size_t begin, end, right = 0;
};
struct Context {
    std::vector<kl::Polygon> polygons;
    std::vector<ContourEdge> contours;
    std::vector<Chain> chains;
    std::unique_ptr<Index> contourIndex, ringIndex;
    const SourceEdges &sources;

    size_t build(size_t first, size_t last) {
        size_t n = chains.size();
        chains.push_back({{}, first, last});
        if (last - first <= 16) {
            for (auto i = first; i < last; ++i)
                chains[n].bounds += contours[i].edge.bbox();
        } else {
            auto mid = first + (last - first) / 2;
            auto left = build(first, mid);
            auto right = build(mid, last);
            chains[n].right = right;
            chains[n].bounds = chains[left].bounds + chains[right].bounds;
        }
        return n;
    }

    Context(const kl::Region &copper, const SourceEdges &index, const Job &job) : sources(index) {
        std::vector<std::pair<Box, size_t>> boxes, rings;
        for (auto p = copper.begin(); !p.at_end(); ++p) {
            check(job);
            polygons.push_back(*p);
            auto edge = p->begin_edge();
            for (unsigned ring = 0; ring <= p->holes(); ++ring) {
                size_t first = contours.size();
                auto count = ring ? p->begin_holes()[ring - 1].size() : p->hull().size();
                for (size_t j = 0; j < count; ++j, ++edge) {
                    auto value = *edge;
                    boxes.emplace_back(value.bbox(), contours.size());
                    contours.push_back({value, polygons.size() - 1, ring, j ? contours.back().edge.p1() : Point()});
                }
                if (first != contours.size()) {
                    contours[first].previous = contours.back().edge.p1();
                    auto root = build(first, contours.size());
                    rings.emplace_back(chains[root].bounds, root);
                }
            }
        }
        if (!boxes.empty()) {
            contourIndex = std::make_unique<Index>(std::move(boxes));
            ringIndex = std::make_unique<Index>(std::move(rings));
        }
    }

    // Route discarded chains along the outside of a guard box. Direct long
    // chords can cross thousands of times far away from a tiny measurement.
    static Point clampToBox(Point p, const Box &box) {
        return Point(std::clamp(p.x(), box.left(), box.right()), std::clamp(p.y(), box.bottom(), box.top()));
    }
    static void outside(Point a, Point b, const Box &box, std::vector<Edge> &edges) {
        auto x = clampToBox(a, box), y = clampToBox(b, box);
        if (x != y)
            edges.emplace_back(x, y);
    }
    void collect(size_t n, const Box &box, std::vector<Edge> &edges) const {
        auto &chain = chains[n];
        if (!chain.bounds.touches(box)) {
            auto a = contours[chain.begin].edge.p1(), b = contours[chain.end - 1].edge.p2();
            if (a != b)
                outside(a, b, box, edges);
        } else if (chain.right) {
            collect(n + 1, box, edges);
            collect(chain.right, box, edges);
        } else {
            for (size_t i = chain.begin; i < chain.end; ++i) {
                auto &e = contours[i].edge;
                if (!e.bbox().touches(box)) {
                    outside(e.p1(), e.p2(), box, edges);
                    continue;
                }
                auto a = clampToBox(e.p1(), box), b = clampToBox(e.p2(), box);
                if (a != e.p1())
                    edges.emplace_back(a, e.p1());
                edges.push_back(e);
                if (b != e.p2())
                    edges.emplace_back(e.p2(), b);
            }
        }
    }

    kl::Region clip(const kl::Region &region) const {
        if (region.empty() || !ringIndex)
            return {};
        // Keep guard edges several chord tolerances away from the mask.
        constexpr Coord guard = 64;
        auto box = region.bbox().enlarged(kl::Vector(guard, guard));
        std::vector<Edge> local, mask;
        // Include enclosing rings even if none of their edges meets the mask.
        std::vector<size_t> roots;
        ringIndex->query(box, [&](size_t root) { roots.push_back(root); });
        std::sort(roots.begin(), roots.end());
        for (auto root : roots)
            collect(root, box, local);
        for (auto p = region.begin(); !p.at_end(); ++p)
            for (auto e = p->begin_edge(); !e.at_end(); ++e)
                mask.push_back(*e);
        std::vector<Polygon> clipped;
        kl::EdgeProcessor processor;
        processor.boolean(mask, local, clipped, kl::BooleanOp::And, false, false);
        kl::Region result;
        for (auto &p : clipped)
            result.insert(p);
        return result;
    }

    Edge nearestEdge(P p, double tolerance) const {
        auto margin = Coord(std::ceil(tolerance));
        auto search = Box(int_point(p), int_point(p)).enlarged(kl::Vector(margin, margin));
        Edge result;
        contourIndex->query(search, [&](size_t i) {
            auto &edge = contours[i].edge;
            double d = distance(p, project(p, edge));
            if (d <= tolerance) {
                tolerance = d;
                result = edge;
            }
        });
        return result;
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
            double d = lineDistance(needle, edge);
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

void refineSurfaceWidth(Finding &, const Context &, const Material &, std::pair<size_t, size_t> owners, const Entry &,
                        const Job &);
} // namespace easydrc::dfm::width_detail

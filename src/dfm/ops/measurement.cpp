#include "geometry.hpp"
#include <cmath>
namespace easydrc::dfm {
using Items = std::vector<std::pair<Box, size_t>>;
Index::Index(Items a) {
    if (!a.empty()) {
        nodes.reserve(2 * a.size() - 1);
        build(a, 0, a.size());
    }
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
SourceEdges::SourceEdges(const Material &material, const Job &job) : index([&] {
    Items boxes;
    for (size_t i = 0; i < material.objects.size(); ++i) {
        check(job);
        auto boundary = material.objects[i].shape.edges();
        for (auto e = boundary.begin(); !e.at_end(); ++e) {
            boxes.emplace_back(e->bbox(), edges.size());
            edges.emplace_back(*e, i);
        }
    }
    return boxes;
}()) {}

using P = kl::DPoint;
P project(P p, const Edge &edge) {
    P a(edge.p1()), b(edge.p2());
    auto d = b - a;
    double length = d.sq_double_length();
    if (!(length > 0))
        return a;
    double t = ((p.x() - a.x()) * d.x() + (p.y() - a.y()) * d.y()) / length;
    return a + d * std::clamp(t, 0., 1.);
}

double lineDistance(const Edge &a, const Edge &b) {
    P p(a.p1());
    auto d = P(a.p2()) - p, v = P(b.p1()) - p;
    auto length = d.double_length();
    return length > 0 ? std::abs(d.x() * v.y() - d.y() * v.x()) / length : std::numeric_limits<double>::infinity();
}

// Clipped width edges can extend across multiple source segments. For gap
// measurements the owner at the witness point determines the net instead.
size_t SourceEdges::owner(const Edge &edge, P point, SourceMatch match) const {
    const bool line = match == SourceMatch::SupportingLine;
    Point p(point);
    Box search(p, p);
    if (line)
        search += edge.bbox();
    size_t best = std::numeric_limits<size_t>::max();
    double score = line ? std::numeric_limits<double>::infinity() : 3.;
    index.query(search.enlarged(Vector(edgeTolerance, edgeTolerance)), [&](size_t i) {
        auto &[candidate, object] = edges[i];
        double d = line ? lineDistance(edge, candidate) : (point - project(point, candidate)).length();
        if (line && d > edgeTolerance)
            return;
        if (!candidate.parallel(edge))
            d += .25;
        if (d < score || (line && d == score && object < best)) {
            score = d;
            best = object;
        }
    });
    return best;
}

std::pair<size_t, size_t> SourceEdges::bind(Finding &finding, const Material &material, SourceMatch match) const {
    auto bindSide = [&](Evidence &side) {
        auto id = owner(side.edge, side.point, match);
        if (id < material.objects.size()) {
            auto &evidence = material.objects[id].evidence;
            side.ref = evidence.ref;
            side.source = evidence.source;
        } else if (match == SourceMatch::SupportingLine) {
            side.source = material.source.source;
        }
        return id;
    };
    return {bindSide(finding.a), bindSide(finding.b)};
}

Measurement measurePair(const Edge &e, const Edge &f, IntersectionMode mode) {
    P a(e.p1()), b(e.p2()), c(f.p1()), d(f.p2());
    // Width preserves sub-DBU crossings, clearance uses KLayout's grid intersection.
    if (mode == IntersectionMode::Continuous) {
        auto cross = [](auto u, auto v) { return u.x() * v.y() - u.y() * v.x(); };
        auto ab = b - a, cd = d - c;
        if (double denominator = cross(ab, cd); std::abs(denominator) > 1e-12) {
            double t = cross(c - a, cd) / denominator, u = cross(c - a, ab) / denominator;
            constexpr double eps = 1e-7;
            if (t >= -eps && t <= 1 + eps && u >= -eps && u <= 1 + eps)
                return {0, a + ab * t, a + ab * t, e, f};
        }
    } else if (e.bbox().touches(f.bbox())) {
        auto hit = e.intersect_point(f);
        if (hit.first)
            return {0, P(hit.second), P(hit.second), e, f};
    }
    Measurement best;
    auto consider = [&](P p, P q) {
        double value = (p - q).double_length();
        if (value < best.value)
            best = {value, p, q, e, f};
    };
    for (P p : {a, b})
        consider(p, project(p, f));
    for (P q : {c, d})
        consider(project(q, e), q);
    return best;
}
Finding Measurement::result() const {
    Finding x;
    x.a.point = a;
    x.b.point = b;
    x.a.edge = first;
    x.b.edge = second;
    x.value = value;
    return x;
}
} // namespace easydrc::dfm

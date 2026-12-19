#include "width_context.hpp"
#include "dbPolygonTools.h"

namespace easydrc::dfm::width_detail {
namespace {
bool containsMidpoint(const Finding &f, P a, P b) {
    return kl::inside_poly(f.region.front().begin_edge(), int_point(a + (b - a) * .5)) >= 0;
}

bool onArc(const Arc &arc, V ray) {
    auto [start, sweep] = arc.angles();
    double angle = std::atan2(ray.y(), ray.x()) - start;
    return std::fmod(2 * kPi + (arc.clockwise ? -angle : angle), 2 * kPi) <= std::abs(sweep);
}

// Two overlapping round surfaces can form a neck between their two
// intersections. Recover the chord only if both finite arcs contain both
// endpoints and the polygonal measurement identifies the same intersections.
void intersectionChord(Finding &f, const Outline &left, const Outline &right, const Entry &entry) {
    auto sharedArc = [&](const Outline &outline) -> const Arc * {
        for (auto &island : outline->islands())
            for (auto &part : island.outer)
                if (auto arc = std::get_if<Arc>(&part)) {
                    auto r = arc->radius();
                    if (std::abs(distance(f.a.point, P(arc->center)) - r) <= chordDbu + edgeTolerance &&
                        std::abs(distance(f.b.point, P(arc->center)) - r) <= chordDbu + edgeTolerance)
                        return arc;
                }
        return nullptr;
    };
    auto a = sharedArc(left), b = sharedArc(right);
    if (!a || !b || a->center == b->center)
        return;
    P origin(a->center);
    V delta = P(b->center) - origin;
    double d = delta.double_length(), r = a->radius(), s = b->radius();
    double x = (r * r - s * s + d * d) / (2 * d);
    if (std::abs(x) >= r)
        return;
    P center = origin + delta * (x / d);
    V half = V(-delta.y(), delta.x()) * (std::sqrt((r - x) * (r + x)) / d);
    if (dot(half, f.a.point - f.b.point) < 0)
        half = half * -1.;
    P u = center + half, v = center - half;
    if (distance(f.a.point, u) > errorDbu || distance(f.b.point, v) > errorDbu ||
        assignedLimit(distance(u, v), entry.bands) != f.limitDbu || !containsMidpoint(f, u, v))
        return;
    for (auto arc : {a, b})
        if (!onArc(*arc, u - P(arc->center)) || !onArc(*arc, v - P(arc->center)))
            return;
    f.a.point = u;
    f.b.point = v;
    f.value = distance(u, v);
}

// A rounded end on an open line/arc taper has no opposite neck at
// its tip. Place a limit disk between the supports, then a second disk
// tangent to both supports and the first disk. Use its diameter as the
// section, retaining a witness on the actual merged copper boundary.
bool openEnd(Finding &f, const Context &context, size_t id, const Entry &entry, const Contour &ring, const Job &job) {
    const double limit = f.limitDbu;
    auto mid = f.a.point + (f.b.point - f.a.point) * .5;
    std::vector<const Arc *> arcs;
    std::vector<Edge> lines;
    for (auto &part : ring) {
        check(job);
        if (auto e = std::get_if<Edge>(&part)) {
            if (distance(P(e->p1()), P(e->p2())) >= limit) {
                if (distance(P(e->p1()), mid) < limit)
                    lines.push_back(*e);
                if (distance(P(e->p2()), mid) < limit)
                    lines.emplace_back(e->p2(), e->p1());
            }
        } else {
            auto &arc = std::get<Arc>(part);
            if (arc.start != arc.end && arc.radius() >= limit &&
                std::min(distance(mid, P(arc.start)), distance(mid, P(arc.end))) < limit)
                arcs.push_back(&arc);
        }
    }
    for (auto &line : lines) {
        P origin(line.p1());
        auto axis = unit(P(line.p2()) - origin);
        V normal(-axis.y(), axis.x());
        if (dot(mid - origin, normal) < 0)
            normal = normal * -1.;
        for (auto arc : arcs) {
            P center(arc->center);
            double r = arc->radius(), h = dot(center - origin, normal), g = h - r;
            if (!(h > limit && g < limit))
                continue;
            // For diameter d the disk center is x(d) = sqrt((r+h)(d-g))
            // from the arc axis. External tangency gives x(T)-x(w)=sqrt(T*w).
            double x = std::sqrt((r + h) * (limit - g));
            double ratio = (r + h) / (std::sqrt(2 * r * (r + h)) + x);
            double w = limit * ratio * ratio;
            if (!(w > f.value && w > g && assignedLimit(w, entry.bands) == limit && x > std::sqrt(limit * w)))
                continue;
            double offset = dot(center - origin, axis);
            if (offset + x > distance(P(line.p2()), origin))
                continue;
            if (!onArc(*arc, axis * x + normal * (limit * .5 - h)) ||
                !onArc(*arc, axis * (x - std::sqrt(limit * w)) + normal * (w * .5 - h)))
                continue;
            double along = offset + std::sqrt((w - g) * (r + h - w));
            if (along < 0)
                continue;
            auto a = origin + axis * along, b = a + normal * w;
            auto first = context.nearestEdge(a, edgeTolerance);
            auto second = context.nearestEdge(b, chordDbu + edgeTolerance);
            if (first.is_degenerate() || second.is_degenerate())
                continue;
            b = project(b, second);
            a = project(b, first);
            const double measured = distance(a, b);
            if (!(measured > f.value) || assignedLimit(measured, entry.bands) != limit || !containsMidpoint(f, a, b) ||
                context.sources.owner(first, a, SourceMatch::SupportingLine) != id ||
                context.sources.owner(second, b, SourceMatch::SupportingLine) != id)
                continue;
            f.a.point = a;
            f.b.point = b;
            f.a.edge = first;
            f.b.edge = second;
            f.value = measured;
            return true;
        }
    }
    return false;
}
} // namespace

void refineSurfaceWidth(Finding &f, const Context &context, const Material &material, std::pair<size_t, size_t> owners,
                        const Entry &entry, const Job &job) {
    const auto [id, other] = owners;
    if (!f.line || f.widthKind != WidthKind::Neck || id >= material.objects.size() || other >= material.objects.size())
        return;
    const auto &outline = material.objects[id].outline;
    const auto &second = material.objects[other].outline;
    if (!outline || !second)
        return;
    if (id != other) {
        intersectionChord(f, outline, second, entry);
        return;
    }
    for (auto &island : outline->islands()) {
        if (openEnd(f, context, id, entry, island.outer, job))
            return;
        for (auto &hole : island.holes)
            if (openEnd(f, context, id, entry, hole, job))
                return;
    }
}
} // namespace easydrc::dfm::width_detail

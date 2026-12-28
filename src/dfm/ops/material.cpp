#include "geometry.hpp"
#include "db/feature_bounds.hpp"
#include "dbEdges.h"
namespace easydrc::dfm {
namespace {
using Region = kl::Region;
using Symbol = SymbolDefinition;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("缺少可靠轮廓或坐标超限");
}
Point point(double x, double y) {
    require(std::max(std::abs(x), std::abs(y)) < kCoordMax / 2);
    return {rounded_coord(x), rounded_coord(y)};
}
Region polygon(std::vector<Point> p) {
    Polygon poly;
    poly.assign_hull(p.begin(), p.end());
    require(poly.area2() > 0);
    return Region(poly);
}
Region capsule(Point a, Point b, double width) {
    double r = width / 2;
    require(r >= .5 && r < kCoordMax / 2);
    double angle = std::atan2(double(b.y()) - a.y(), double(b.x()) - a.x());
    double count = std::ceil(kPi / (4 * std::asin(std::sqrt(std::min(.5, chordDbu / (2 * r))))));
    require(count <= kMaxSegments / 2);
    int n = std::max(12, int(count));
    n += n % 2;
    std::vector<Point> p;
    for (Point c : {b, a}) {
        for (int i = 0; i <= n; ++i) {
            double t = angle + kPi * (double(i) / n - .5);
            p.push_back(point(c.x() + r * cos(t), c.y() + r * sin(t)));
        }
        angle += kPi;
    }
    return polygon(std::move(p));
}
// OutlineBlock::polygons and tessellate_arc take mm tolerances. Sample the
// model's DBU contours directly, preserving endpoints and the DB segment cap.
std::vector<Point> sampleArc(const Arc &arc, double tol) {
    auto [start, sweep] = arc.angles();
    double r = arc.radius();
    require(r > 0 && tol > 0 && std::isfinite(tol));
    double step = std::min(kMaxArcAngle * kPi / 180, 4 * std::asin(std::sqrt(std::min(1., tol / (2 * r)))));
    double count = std::ceil(std::abs(sweep) / step);
    require(count <= kMaxSegments);
    int n = std::max(2, int(count));
    std::vector<Point> points{arc.start};
    for (int i = 1; i < n; ++i) {
        double t = start + sweep * i / n;
        points.push_back(point(arc.center.x() + r * cos(t), arc.center.y() + r * sin(t)));
    }
    points.push_back(arc.end);
    return points;
}
Region outline(const Outline &o, double tol) {
    require(o != nullptr);
    auto ring = [tol](const Contour &contour) {
        std::vector<Point> points;
        for (const auto &part : contour) {
            if (auto line = std::get_if<Edge>(&part))
                points.push_back(line->p1());
            else {
                auto arc = sampleArc(std::get<Arc>(part), tol);
                points.insert(points.end(), arc.begin(), arc.end() - 1);
            }
        }
        points.erase(std::unique(points.begin(), points.end()), points.end());
        if (points.size() > 1 && points.front() == points.back())
            points.pop_back();
        return points;
    };
    Region r;
    for (const auto &island : o->islands()) {
        Polygon p;
        auto hull = ring(island.outer);
        p.assign_hull(hull.begin(), hull.end());
        for (const auto &inner : island.holes) {
            auto hole = ring(inner);
            p.insert_hole(hole.begin(), hole.end());
        }
        require(p.area2() > 0);
        r.insert(p);
    }
    require(!r.empty());
    return r;
}
Region brush(const Symbol &s, double scale, const Job &job) {
    require(s.decode_ok && scale > 0 && std::isfinite(scale));
    if (s.zero_aperture())
        return {};
    if (s.shape == Symbol::Shape::Circle)
        return capsule({}, {}, s.width_mm * kUnitsPerMm * scale);
    if (s.shape == Symbol::Shape::Rectangle) {
        auto c = point(s.width_mm * kUnitsPerMm * scale / 2, s.height_mm * kUnitsPerMm * scale / 2);
        require(c.x() > 0 && c.y() > 0);
        return Region(Box(-c.x(), -c.y(), c.x(), c.y()));
    }
    Region r;
    for (auto &e : s.exposures) {
        check(job);
        auto part = outline(e.outline, chordDbu / scale);
        if (e.polarity == Polarity::Negative)
            r -= part;
        else
            r += part;
    }
    require(!r.empty());
    r.merge();
    return r;
}
// Sample both offset arcs directly. A chain of buffered chords introduces
// artificial notches along the concave side of a circular trace.
Region roundArc(const Arc &arc, double width) {
    double r = arc.radius(), h = width / 2;
    require(h >= .5 && r + h < kCoordMax / 2);
    auto [start, sweep] = arc.angles();
    double end = start + sweep;
    const double turn = std::copysign(kPi, sweep);
    if (arc.start == arc.end) {
        auto disk = capsule(arc.center, arc.center, 2 * (r + h));
        if (r > h) {
            // For an inner radius below one DBU, quantizing absolute
            // coordinates can collapse every vertex onto the centre.
            // A one-DBU diamond retains the hole with < 1 DBU radial error,
            // covered by the per-side rounding allowance.
            if (r - h < 1) {
                auto c = arc.center;
                disk -= polygon({c + Vector(1, 0), c + Vector(0, 1), c - Vector(1, 0), c - Vector(0, 1)});
            } else {
                disk -= capsule(arc.center, arc.center, 2 * (r - h));
            }
        }
        return disk;
    }
    std::vector<Point> points;
    auto append = [&](Point center, double radius, double angle, double delta) {
        double step = std::min(kPi / 12, 4 * std::asin(std::sqrt(std::min(.5, chordDbu / (2 * radius)))));
        auto count = std::ceil(std::abs(delta) / step);
        require(count > 0 && count <= kMaxSegments);
        for (int i = 0; i <= int(count); ++i) {
            double t = angle + delta * i / count;
            auto p = point(center.x() + radius * cos(t), center.y() + radius * sin(t));
            if (points.empty() || points.back() != p)
                points.push_back(p);
        }
    };
    append(arc.center, r + h, start, sweep);
    if (r > h && (std::abs(sweep) <= kPi || (arc.start - arc.end).double_length() > 2 * h)) {
        append(arc.end, h, end, turn);
        append(arc.center, r - h, end, -sweep);
        append(arc.start, h, start + turn, turn);
        return polygon(std::move(points));
    }
    if (r > h)
        append(arc.center, r - h, end, -sweep);
    else
        points.push_back(arc.center);
    return polygon(std::move(points)) | capsule(arc.start, arc.start, width) | capsule(arc.end, arc.end, width);
}
Region stroke(const std::vector<Point> &path, double width, const Symbol *s, const Job &job) {
    if (s)
        require(s->decode_ok);
    if (s && s->zero_aperture())
        return {};
    bool circular = !s || s->shape == Symbol::Shape::Circle;
    Region base, result;
    if (!circular)
        base = brush(*s, 1, job);
    for (size_t i = 1; i < path.size(); ++i) {
        check(job);
        Point a = path[i - 1], b = path[i];
        if (circular) {
            double w = width;
            if (a == b)
                return capsule(a, a, w);
            auto delta = b - a;
            double h = w / (2 * delta.double_length());
            double x = -delta.y() * h, y = delta.x() * h;
            auto body = polygon({point(a.x() + x, a.y() + y), point(b.x() + x, b.y() + y), point(b.x() - x, b.y() - y),
                                 point(a.x() - x, a.y() - y)});
            // Keep circular apertures on the same angular grid at every line join.
            return body | capsule(a, a, w) | capsule(b, b, w);
        } else {
            // Swept material is the initial brush plus the strips traced by its boundary.
            if (i == 1)
                result += base.transformed(kl::Trans(a - Point()));
            auto edges = base.edges();
            for (auto it = edges.begin(); !it.at_end(); ++it) {
                Vector u = it->p1() - Point(), v = it->p2() - Point();
                if (!Edge(a + u, a + v).parallel(Edge(a, b)))
                    result += polygon({a + u, a + v, b + v, b + u});
            }
        }
    }
    if (path.size() > 2 || !circular)
        result.merge();
    return result;
}
const FeatureHeader &header(const ReadView &v, EntityRef r) {
    switch (r.type) {
    case EntityType::Flash:
        return v.find<Flash>(r.id)->header;
    case EntityType::LineStroke:
        return v.find<LineStroke>(r.id)->header;
    case EntityType::ArcStroke:
        return v.find<ArcStroke>(r.id)->header;
    case EntityType::Surface:
        return v.find<Surface>(r.id)->header;
    case EntityType::TextGraphic:
        return v.find<TextGraphic>(r.id)->header;
    default:
        throw std::runtime_error("未知图元");
    }
}
Region shape(const ReadView &v, EntityRef r, const Job &job) {
    auto symbol = [&](EntityId id) {
        auto s = v.find<Symbol>(id);
        require(s || !id.valid());
        return s;
    };
    switch (r.type) {
    case EntityType::Flash: {
        auto &f = *v.find<Flash>(r.id);
        auto s = symbol(f.symbol_id);
        require(s && std::isfinite(f.rotation_deg));
        if (s->shape == Symbol::Shape::Circle && s->decode_ok && s->width_mm > 0)
            return capsule(f.location, f.location, s->width_mm * kUnitsPerMm * f.scale);
        auto b = flash_bounds(f, s);
        point(b.left(), b.bottom());
        point(b.right(), b.top());
        auto region = brush(*s, f.scale, job);
        region.transform(kl::ICplxTrans(s->shape == Symbol::Shape::Outline ? f.scale : 1,
                                        f.mirror ? -f.rotation_deg : f.rotation_deg, f.mirror, f.location - Point()));
        return region;
    }
    case EntityType::LineStroke: {
        auto &l = *v.find<LineStroke>(r.id);
        auto s = symbol(l.symbol_id);
        return stroke({l.seg.p1(), l.seg.p2()}, circular_width(l.width_mm, s) * kUnitsPerMm, s, job);
    }
    case EntityType::ArcStroke: {
        auto &a = *v.find<ArcStroke>(r.id);
        require(a.arc.radius() > 0 &&
                std::abs(a.arc.radius() - std::hypot(double(a.arc.end.x()) - a.arc.center.x(),
                                                     double(a.arc.end.y()) - a.arc.center.y())) <= 2);
        auto s = symbol(a.symbol_id);
        if (s && s->zero_aperture())
            return {};
        if (!s || (s->decode_ok && s->shape == Symbol::Shape::Circle))
            return roundArc(a.arc, circular_width(a.width_mm, s) * kUnitsPerMm);
        return stroke(sampleArc(a.arc, chordDbu / 2), 0, s, job);
    }
    case EntityType::Surface:
        return outline(v.find<Surface>(r.id)->outline, chordDbu);
    default:
        throw std::runtime_error("文字或图元无法还原");
    }
}
int smd(const FeatureHeader &h) {
    if (h.attributes)
        for (auto &a : *h.attributes) {
            if (a.name == ".smd") {
                auto b = std::get_if<bool>(&a.value);
                return b ? int(*b) : -1;
            }
            if (a.name == ".unresolved")
                return -1;
        }
    return 0;
}
std::string net_of(const ReadView &v, EntityRef ref, const FeatureHeader &h) {
    if (h.net && !h.net->empty())
        return *h.net;
    const auto &nets = v.nets_for_object(ref);
    if (nets.size() != 1)
        return {};
    auto net = v.find<NetIntent>(nets.front().id);
    return net ? net->net_name : std::string{};
}
} // namespace
const FeatureHeader &featureHeader(const ReadView &v, EntityRef r) { return header(v, r); }
kl::Region featureShape(const ReadView &v, EntityRef r, const Job &job) { return shape(v, r, job); }
Material resolve(const ReadView &v, EntityId step, EntityId layer, const Job &job,
                 const std::function<bool(EntityRef)> &include) {
    Material m;
    auto refs = v.by_layer(step, layer);
    if (!refs)
        return m;
    auto ordered = *refs;
    auto order = [&](EntityRef r) { return header(v, r).draw_order; };
    bool negatives = false;
    for (auto r : ordered) {
        check(job);
        if (header(v, r).polarity == Polarity::Negative)
            negatives = true;
    }
    if (negatives)
        std::stable_sort(ordered.begin(), ordered.end(), [&](auto a, auto b) { return order(a) > order(b); });
    // Walk backwards so the mask contains only later erasures.
    Region mask;
    auto definition = v.find<LayerDefinition>(layer);
    bool silk = definition && definition->matrix_type == LayerType::SilkScreen;
    DrawOrder previous = -1;
    for (auto r : ordered) {
        check(job);
        auto &h = header(v, r);
        try {
            if (negatives && (h.draw_order < 0 || h.draw_order == previous))
                throw std::runtime_error("负曝光顺序不明确");
            previous = h.draw_order;
            if (include && h.polarity == Polarity::Positive && !include(r))
                continue;
            Object o;
            o.evidence.ref = r;
            o.evidence.source = h.source;
            if (silk && r.type == EntityType::TextGraphic && h.polarity == Polarity::Positive) {
                if (!m.unresolvedText++)
                    m.source = o.evidence;
                continue;
            }
            o.shape = shape(v, r, job);
            check(job);
            if (o.shape.empty())
                continue;
            auto b = o.shape.bbox();
            point(b.left(), b.bottom());
            point(b.right(), b.top());
            if (h.polarity == Polarity::Negative) {
                mask += o.shape;
                continue;
            }
            if (!mask.empty() && mask.bbox().touches(b)) {
                o.shape -= mask;
                check(job);
            }
            if (o.shape.empty())
                continue;
            if (r.type == EntityType::Surface)
                o.outline = v.find<Surface>(r.id)->outline;
            o.net = net_of(v, r, h);
            o.smd = smd(h);
            o.box = o.shape.bbox();
            m.objects.push_back(std::move(o));
        } catch (const std::exception &ex) {
            m.issue = ex.what();
            m.source.ref = r;
            m.source.source = h.source;
            break;
        }
    }
    return m;
}
kl::Region profile(const ReadView &v, EntityId step, const Job &job) {
    Region r;
    auto ids = v.profiles_of(step);
    require(ids && v.find<StepDefinition>(step)->profile_complete);
    auto sorted = *ids;
    auto get = [&](auto id) { return v.find<Surface>(id); };
    std::stable_sort(sorted.begin(), sorted.end(),
                     [&](auto a, auto b) { return get(a)->header.draw_order < get(b)->header.draw_order; });
    for (auto id : sorted) {
        check(job);
        auto s = get(id);
        auto part = outline(s->outline, chordDbu);
        if (s->header.polarity == Polarity::Negative)
            r -= part;
        else
            r += part;
    }
    r.merge();
    require(!r.empty());
    return r;
}
double finishedDiameter(const Drill &d) {
    double diameter = d.diameter_mm * kUnitsPerMm;
    if (d.kind == DrillKind::Unknown || d.kind == DrillKind::Slot || !(diameter > 0 && diameter <= kCoordMax))
        throw std::runtime_error("未确认成品孔径或类型，或孔径超限");
    return diameter;
}
DrillShape drillShape(const Drill &d) {
    bool slot = d.kind == DrillKind::Slot;
    double width = slot ? d.slot_width_mm * kUnitsPerMm : finishedDiameter(d);
    double length = slot ? (d.slot_height_mm * kUnitsPerMm - width) / 2 : 0;
    double angle = slot ? d.rotation_deg * kPi / 180 : 0;
    require(width >= 1 && length >= 0 && std::isfinite(angle) &&
            std::max(std::abs(double(d.location.x())), std::abs(double(d.location.y()))) +
                    length + std::ceil(width / 2) < kCoordMax / 2);
    auto end = [&](double t) { return point(d.location.x() - t * sin(angle), d.location.y() + t * cos(angle)); };
    return {Edge(end(-length), end(length)), width / 2};
}
kl::Region hole(const Drill &d) {
    auto s = drillShape(d);
    return capsule(s.axis.p1(), s.axis.p2(), s.radius * 2);
}
} // namespace easydrc::dfm

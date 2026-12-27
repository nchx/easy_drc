#include "session/project_session.hpp"
#include "cam_geometry.hpp"

namespace easydrc::app {

// Arc centers can lie outside the feature's spatial bounds. Index them together
// with contour nodes so a pointer move never needs to traverse a whole pour.
struct ProjectSession::SnapCache {
    struct Anchor { db::Point p; db::LayerId layer; int kind; };
    std::vector<Anchor> points;
    db::RevisionId revision;
    db::EntityId step;

    SnapCache(const db::ReadView& v, db::EntityId id) : revision(v.revision()), step(id) {
        if (auto ids = v.by_type(db::EntityType::ArcStroke)) {
            for (auto key : *ids) {
                const auto* a = v.find<db::ArcStroke>(key);
                if (a->header.definition_id == step) points.push_back({a->arc.center, a->header.layer_id, 2});
            }
        }
        if (auto ids = v.by_type(db::EntityType::Surface)) {
            for (auto key : *ids) {
                const auto* s = v.find<db::Surface>(key);
                if (s->header.definition_id != step || !s->outline) continue;
                auto ring = [&](const db::Contour& c) {
                    for (const auto& segment : c) {
                        if (auto* edge = std::get_if<db::Edge>(&segment)) points.push_back({edge->p1(), s->header.layer_id, 1});
                        else {
                            const auto& arc = std::get<db::Arc>(segment);
                            points.push_back({arc.start, s->header.layer_id, 1});
                            points.push_back({arc.center, s->header.layer_id, 2});
                        }
                    }
                };
                for (const auto& island : s->outline->islands()) {
                    ring(island.outer);
                    for (const auto& hole : island.holes) ring(hole);
                }
            }
        }
        std::sort(points.begin(), points.end(), [](auto a, auto b) { return a.p.x() < b.p.x(); });
    }
};

QVariantMap ProjectSession::camSnap(QPointF point, double zoom, int mask, double gridMm,
                                    QPointF origin, int angleStep) const try {
    auto target = cam::grid(point);
    int kind = 0;
    if ((mask & 3) && zoom > 0 && documentOpen()) {
        const auto v = view();
        if (!snapCache_ || snapCache_->revision != v.revision() || snapCache_->step != step_)
            snapCache_ = std::make_shared<SnapCache>(v, step_);
        std::set<db::LayerId> visible;
        for (int i = 0; i < layers_.rowCount(); ++i)
            if (layers_.data(layers_.index(i), LayerListModel::VisibleRole).toBool())
                visible.insert(v.layer_id(layers_.nameAt(i).toStdString()));
        const double r = 8.0 / zoom * db::kUnitsPerMm;
        const double x = target.x(), y = target.y();
        double best = r*r;
        auto consider = [&](db::Point p, int flag) {
            const double dx = p.x() - x, dy = p.y() - y, d = dx*dx + dy*dy;
            if ((mask & flag) && d < best) { best = d; kind = flag; target = p; }
        };
        const auto& anchors = snapCache_->points;
        auto it = std::lower_bound(anchors.begin(), anchors.end(), x-r,
                                   [](const auto& a, double x) { return a.p.x() < x; });
        for (; it != anchors.end() && it->p.x() <= x+r; ++it)
            if (std::abs(it->p.y()-y) <= r && visible.count(it->layer)) consider(it->p, it->kind);
        const db::Box box(db::bounded_coord(x-r), db::bounded_coord(y-r), db::bounded_coord(x+r), db::bounded_coord(y+r));
        auto shown = [&](const auto* item) {
            return item && item->header.definition_id == step_ && visible.count(item->header.layer_id);
        };
        for (const auto ref : v.query_bbox(box)) {
            if (ref.type == db::EntityType::LineStroke) {
                const auto* line = v.find<db::LineStroke>(ref.id);
                if (shown(line)) { consider(line->seg.p1(), 1); consider(line->seg.p2(), 1); }
            } else if (ref.type == db::EntityType::ArcStroke) {
                const auto* arc = v.find<db::ArcStroke>(ref.id);
                if (shown(arc)) { consider(arc->arc.start, 1); consider(arc->arc.end, 1); }
            } else if (ref.type == db::EntityType::Flash) {
                const auto* pad = v.find<db::Flash>(ref.id);
                if (shown(pad)) consider(pad->location, 2);
            }
        }
    }
    if (!kind && (mask & 4)) {
        const auto pitch = db::round_mm_to_coord(gridMm);
        if (pitch <= 0) throw std::invalid_argument("网格间距过小");
        auto snap = [pitch](db::Coord x) { return db::rounded_coord(std::round(double(x)/pitch) * pitch); };
        target = {snap(target.x()), snap(target.y())};
        kind = 4;
    }
    if (angleStep == 45 || angleStep == 90) {
        const auto base = cam::grid(origin);
        const double dx = double(target.x()) - base.x(), dy = double(target.y()) - base.y();
        const double angle = db::kPi * angleStep / 180;
        const double a = std::round(std::atan2(dy, dx) / angle) * angle;
        const double c = std::cos(a), s = std::sin(a), t = dx*c + dy*s;
        const db::Point projected(db::rounded_coord(base.x()+t*c), db::rounded_coord(base.y()+t*s));
        if (projected != target) kind = 0;
        target = projected;
    }
    return {{"point", cam::world(target)}, {"kind", kind}};
} catch (const std::exception&) {
    return {{"point", point}, {"kind", 0}};
}
} // namespace easydrc::app

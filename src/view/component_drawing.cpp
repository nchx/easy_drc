#include "component_drawing.hpp"
#include "canvas.hpp"
#include "db/component_geometry.hpp"
#include <QPainter>
#include <QQuickPaintedItem>

namespace easydrc::view {
namespace {
QPointF mm(db::Point p) { return {db::coord_to_mm(p.x()), db::coord_to_mm(p.y())}; }

void appendRing(QPainterPath& path, const db::Contour& ring) {
    bool first = true;
    for (const auto& part : ring) {
        const auto* edge = std::get_if<db::Edge>(&part);
        if (first) path.moveTo(mm(edge ? edge->p1() : std::get<db::Arc>(part).start));
        first = false;
        if (edge) {
            path.lineTo(mm(edge->p2()));
        } else {
            const auto& arc = std::get<db::Arc>(part);
            const auto [a, sweep] = arc.angles();
            const double r = arc.radius() * db::kQ_MM;
            const auto c = mm(arc.center);
            // QPainterPath defines positive angles towards negative Y.
            path.arcTo(QRectF(c.x()-r, c.y()-r, 2*r, 2*r), -a*180/db::kPi, -sweep*180/db::kPi);
        }
    }
    path.closeSubpath();
}

void appendOutlines(QPainterPath& path, const std::vector<db::Outline>& outlines) {
    for (const auto& outline : outlines) {
        if (!outline) continue;
        for (const auto& island : outline->islands()) {
            appendRing(path, island.outer);
            for (const auto& hole : island.holes) appendRing(path, hole);
        }
    }
}

std::shared_ptr<const PackageDrawing> makeShape(const db::FootprintDefinition* fp) {
    auto shape = std::make_shared<PackageDrawing>();
    if (fp) {
        appendOutlines(shape->body, fp->outlines);
        if (shape->body.isEmpty() && !fp->declared_bounds.empty()) {
            const auto& b = fp->declared_bounds;
            if (b.width() > 0 && b.height() > 0) shape->body.addRect(QRectF(mm(b.p1()), mm(b.p2())).normalized());
        }
        for (const auto& pin : fp->pins) appendOutlines(shape->pins, pin.outlines);
        // Viewer-style marker denotes the first PIN record, not necessarily pin "1".
        if (!fp->pins.empty()) shape->marker = mm(fp->pins.front().center);
    }
    shape->bounds = shape->body.boundingRect().united(shape->pins.boundingRect());
    return shape;
}
} // namespace

ComponentDrawing componentDrawing(const db::ReadView& view, const db::Component& c,
                                  const std::vector<db::PlacementRef>& path,
                                  std::shared_ptr<const PackageDrawing> shape) {
    const db::ComponentTransform t(c);
    const auto origin = mm(db::transform_to_root(view, path, c.location, {db::EntityType::Component, c.header.id}));
    QTransform placement(t.xx, t.yx, t.xy, t.yy, 0, 0);
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        const auto* step = view.find<db::StepInstance>(it->instance);
        QTransform linear;
        linear.rotate(step->angle_deg).scale(step->mirror ? -1 : 1, step->flip ? -1 : 1);
        placement *= linear;
    }
    placement *= QTransform::fromTranslate(origin.x(), origin.y());
    if (!shape) shape = makeShape(view.footprint_for_component(c));
    return {c.header.id, QString::fromStdString(c.refdes), std::move(shape), placement};
}

void collectComponents(const db::ReadView& view, db::LayerId layer, LayerInput& input) {
    const auto* definition = view.find<db::LayerDefinition>(layer);
    if (!definition || definition->matrix_type != db::LayerType::Component) return;
    std::map<db::EntityId, std::shared_ptr<const PackageDrawing>> shapes;
    std::vector<db::PlacementRef> path;
    std::function<void(db::EntityId)> visit = [&](db::EntityId step) {
        if (const auto* ids = view.components_by_layer(step, layer)) {
            for (auto id : *ids) {
                const auto* c = view.find<db::Component>(id);
                if (!c) continue;
                auto& shape = shapes[c->footprint_id];
                if (!shape) shape = makeShape(view.footprint_for_component(*c));
                input.components.push_back(componentDrawing(view, *c, path, shape));
            }
        }
        const auto children = input.children.find(step);
        if (children == input.children.end()) return;
        for (auto id : children->second) {
            const auto& repeat = input.steps.at(id);
            for (uint32_t y = 0; y < repeat.ny; ++y)
                for (uint32_t x = 0; x < repeat.nx; ++x) {
                    path.push_back({id, int(x), int(y)});
                    visit(repeat.step_definition_id);
                    path.pop_back();
                }
        }
    };
    visit(input.root);
}

double ComponentDrawing::distance(QPointF world, double tolerance) const {
    const auto p = placement.inverted().map(world);
    if (shape->bounds.isEmpty()) return std::hypot(p.x(), p.y());
    if (shape->body.contains(p) || shape->pins.contains(p)) return 0;
    QPainterPathStroker stroke;
    stroke.setWidth(2*tolerance);
    return stroke.createStroke(shape->body).contains(p) || stroke.createStroke(shape->pins).contains(p)
        ? tolerance : INFINITY;
}

// Paint a white coverage mask into the owning FilmLayer. Its existing shader
// supplies the layer color, opacity, z order and selection highlight.
class ComponentOverlay final : public QQuickPaintedItem {
public:
    explicit ComponentOverlay(Canvas& owner) : QQuickPaintedItem(&owner), canvas(owner) {
        setSize(owner.size());
        auto resize = [this] { setSize(canvas.size()); };
        connect(&owner, &QQuickItem::widthChanged, this, resize);
        connect(&owner, &QQuickItem::heightChanged, this, resize);
        connect(&owner, &Canvas::viewChanged, this, [this] { update(); });
    }
    void paint(QPainter* painter) override {
        painter->setRenderHint(QPainter::Antialiasing);
        const auto zero = canvas.screenAt({});
        const double scale = canvas.zoom();
        const QTransform camera(canvas.mirrored() ? -scale : scale, 0, 0, -scale, zero.x(), zero.y());
        const QRectF viewport = boundingRect().adjusted(-5,-5,5,5);
        QFont font;
        font.setBold(true);
        font.setPixelSize(11);
        painter->setFont(font);
        const QFontMetricsF metrics(font);
        for (const auto& item : drawings) {
            const auto& shape = *item.shape;
            const auto transform = item.placement * camera;
            const auto center = transform.map(QPointF());
            const auto bounds = transform.mapRect(shape.bounds);
            if (!viewport.intersects(bounds) && !viewport.contains(center)) continue;
            // Preserve Qt Quick's logical-to-device transform on high-DPI windows.
            painter->save();
            painter->setWorldTransform(transform, true);
            painter->setPen(QPen(Qt::white, (highlight ? 3.0 : 1.8)/scale));
            painter->setBrush(highlight ? QColor(255,255,255,48) : Qt::transparent);
            painter->drawPath(shape.body);
            painter->setPen(QPen(Qt::white, (highlight ? 2.0 : 1.0)/scale));
            painter->drawPath(shape.pins);
            painter->restore();
            painter->setPen(Qt::NoPen);
            painter->setBrush(Qt::white);
            if (shape.marker) {
                const double r = std::clamp(scale * .13, 1.5, 5.);
                painter->drawEllipse(transform.map(*shape.marker), r, r);
            }
            if (bounds.isEmpty()) painter->drawEllipse(center, 2.5, 2.5);
            if (item.label.isEmpty()) continue;
            const double w = metrics.horizontalAdvance(item.label) + 4;
            const double h = metrics.height();
            double fit = bounds.isEmpty() ? 1 : std::min({1., bounds.width()*.93/w, bounds.height()*.75/h});
            if (highlight) fit = std::max(fit, .75);
            if (fit < .48) continue;
            painter->save();
            painter->translate(bounds.isEmpty() ? center + QPointF(0,-12) : bounds.center());
            painter->scale(fit, fit);
            const QRectF rect(-w/2,-h/2,w,h);
            painter->fillRect(rect, Qt::black);
            painter->setPen(Qt::white);
            painter->drawText(rect, Qt::AlignCenter, item.label);
            painter->restore();
        }
    }
    Canvas& canvas;
    std::vector<ComponentDrawing> drawings;
    bool highlight = false;
};

ComponentOverlay* updateComponentOverlay(Canvas& owner, ComponentOverlay* overlay, const LayerInput* input, bool highlight) {
    if (!input || input->components.empty()) {
        delete overlay;
        return nullptr;
    }
    if (!overlay) overlay = new ComponentOverlay(owner);
    overlay->highlight = highlight;
    overlay->drawings = input->components;
    overlay->update();
    return overlay;
}
} // namespace easydrc::view

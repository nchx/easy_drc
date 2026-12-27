#pragma once

#include "db/transform.hpp"
#include <QPainterPath>
#include <QTransform>

namespace easydrc::view {
struct LayerInput;
class Canvas;

// Immutable local paths shared by placements of a package. They never enter
// copper composition or the editable CAM object list.
struct PackageDrawing {
    QPainterPath body, pins;
    std::optional<QPointF> marker;
    QRectF bounds;
};
struct ComponentDrawing {
    db::EntityId id;
    QString label;
    std::shared_ptr<const PackageDrawing> shape;
    QTransform placement;
    double distance(QPointF world, double tolerance) const;
};
ComponentDrawing componentDrawing(const db::ReadView&, const db::Component&,
                                  const std::vector<db::PlacementRef>& path,
                                  std::shared_ptr<const PackageDrawing> shape = {});
void collectComponents(const db::ReadView&, db::LayerId, LayerInput&);
class ComponentOverlay;
ComponentOverlay* updateComponentOverlay(Canvas&, ComponentOverlay*, const LayerInput*, bool highlight);
} // namespace easydrc::view

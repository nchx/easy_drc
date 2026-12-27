#pragma once

#include "entities.hpp"

namespace easydrc::db {

// ODB++ angles are clockwise. CMP M reflects the local X coordinate. Bottom
// placements are seen from the top by reflecting the rotated X coordinate.
struct ComponentTransform {
    Point origin;
    double xx, xy, yx, yy;

    explicit ComponentTransform(const Component& component) : origin(component.location) {
        const double a = -component.rotation_deg * kPi / 180;
        const double local = component.mirror_text == "M" ? -1 : 1;
        const double side = component.mirror ? -1 : 1;
        xx = side * std::cos(a) * local;
        xy = -side * std::sin(a);
        yx = std::sin(a) * local;
        yy = std::cos(a);
    }
    Point map(Point p) const {
        return {rounded_coord(origin.x() + xx*p.x() + xy*p.y()),
                rounded_coord(origin.y() + yx*p.x() + yy*p.y())};
    }
    bool reflected() const { return xx*yy < xy*yx; }
};

inline Box component_bounds(const Component& component, const FootprintDefinition* fp) {
    if (!fp || fp->header.definition_id != component.header.definition_id)
        return Box(component.location, component.location);
    const ComponentTransform transform(component);
    Box box;
    const auto add = [&](Point p) {
        const auto q = transform.map(p);
        box += Box(q, q);
    };
    const auto include = [&](const std::vector<Outline>& outlines) {
        for (const auto& outline : outlines) {
            if (!outline) continue;
            for (const auto& island : outline->islands()) {
                for (const auto& part : island.outer) {
                    if (const auto* edge = std::get_if<Edge>(&part)) {
                        add(edge->p1()); // closed contour
                    } else {
                        const auto& a = std::get<Arc>(part);
                        box += Arc{transform.map(a.start), transform.map(a.end), transform.map(a.center),
                                   a.clockwise != transform.reflected()}.bbox();
                    }
                }
            }
        }
    };
    include(fp->outlines);
    if (box.empty() && !fp->declared_bounds.empty()) {
        const auto& b = fp->declared_bounds;
        for (auto x : {b.left(), b.right()})
            for (auto y : {b.bottom(), b.top()}) add({x, y});
    }
    for (const auto& pin : fp->pins) {
        include(pin.outlines);
        if (pin.outlines.empty()) add(pin.center);
    }
    return box.empty() ? Box(component.location, component.location) : box;
}

} // namespace easydrc::db

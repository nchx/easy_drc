#pragma once

#include "entities.hpp"
#include <algorithm>

namespace easydrc::db {

inline Coord bounded_coord(double value) {
    return Coord(std::clamp(value, double(kCoordMin), double(kCoordMax)));
}

inline Box stroke_bounds(const Box& centerline, double width_mm) {
    const double radius = std::ceil(std::max(0.0, width_mm) * kUnitsPerMm / 2);
    return Box(bounded_coord(centerline.left() - radius), bounded_coord(centerline.bottom() - radius),
               bounded_coord(centerline.right() + radius), bounded_coord(centerline.top() + radius));
}

inline Box symbol_bounds(const SymbolDefinition& symbol) {
    if (symbol.shape != SymbolDefinition::Shape::Outline) {
        auto x = bounded_coord(std::ceil(symbol.width_mm * kUnitsPerMm / 2));
        auto y = bounded_coord(std::ceil(symbol.height_mm * kUnitsPerMm / 2));
        return Box(-x, -y, x, y);
    }
    Box box = symbol.outline.box();
    for (const auto& poly : symbol.additional_contours)
        box += poly.box();
    return box;
}

inline Box line_bounds(const LineStroke& line, const SymbolDefinition* symbol) {
    const auto segment = line.seg.bbox();
    if (!symbol || !symbol->decode_ok || symbol->shape == SymbolDefinition::Shape::Circle)
        return stroke_bounds(segment, line.width_mm);
    const auto brush = symbol_bounds(*symbol);
    return Box(bounded_coord(double(segment.left()) + brush.left()), bounded_coord(double(segment.bottom()) + brush.bottom()),
               bounded_coord(double(segment.right()) + brush.right()), bounded_coord(double(segment.top()) + brush.top()));
}

inline Box flash_bounds(const Flash& flash, const SymbolDefinition* symbol) {
    if (!symbol || !symbol->decode_ok)
        return Box(flash.location, flash.location);
    const Box local = symbol_bounds(*symbol);
    if (local.empty())
        return {};
    const double angle = flash.rotation_deg * 0.017453292519943295;
    const double c = std::cos(angle) * flash.scale, s = std::sin(angle) * flash.scale;
    Box bounds;
    for (auto x : {local.left(), local.right()})
        for (auto y : {local.bottom(), local.top()}) {
            const double px = flash.location.x() + c * x - s * y;
            const double py = flash.location.y() + (flash.mirror ? -1 : 1) * (s * x + c * y);
            bounds += Box(bounded_coord(std::floor(px)), bounded_coord(std::floor(py)),
                          bounded_coord(std::ceil(px)), bounded_coord(std::ceil(py)));
        }
    return bounds;
}

} // namespace easydrc::db

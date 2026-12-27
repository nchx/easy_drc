#pragma once

#include "store.hpp"
#include "component_geometry.hpp"
#include <algorithm>

namespace easydrc::db {

inline Coord bounded_coord(double value) {
    if (std::isnan(value)) return 0;
    return Coord(std::clamp(value, double(kCoordMin), double(kCoordMax)));
}

inline Box stroke_bounds(const Box& centerline, double width_mm) {
    if (centerline.empty())
        return {};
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
    Box box;
    for (const auto& exposure : symbol.exposures)
        if (exposure.outline && exposure.polarity == Polarity::Positive)
            box += exposure.outline->bbox();
    return box;
}

inline double circular_width(double width, const SymbolDefinition* symbol);

inline Box line_bounds(const LineStroke& line, const SymbolDefinition* symbol) {
    const auto segment = line.seg.bbox();
    if (!symbol || !symbol->decode_ok || symbol->shape == SymbolDefinition::Shape::Circle)
        return stroke_bounds(segment, circular_width(line.width_mm, symbol));
    const auto brush = symbol_bounds(*symbol);
    if (brush.empty()) return {};
    return Box(bounded_coord(double(segment.left()) + brush.left()), bounded_coord(double(segment.bottom()) + brush.bottom()),
               bounded_coord(double(segment.right()) + brush.right()), bounded_coord(double(segment.top()) + brush.top()));
}

inline double circular_width(double width, const SymbolDefinition* symbol) {
    if (width > 0)
        return width;
    return symbol && symbol->decode_ok && symbol->shape == SymbolDefinition::Shape::Circle
        ? symbol->width_mm : 0;
}

inline Box arc_bounds(const ArcStroke& arc, const SymbolDefinition* symbol) {
    const auto spine = arc.arc.bbox();
    if (!symbol || !symbol->decode_ok || symbol->shape == SymbolDefinition::Shape::Circle)
        return stroke_bounds(spine, circular_width(arc.width_mm, symbol));
    const auto brush = symbol_bounds(*symbol);
    if (brush.empty()) return {};
    return Box(bounded_coord(double(spine.left()) + brush.left()), bounded_coord(double(spine.bottom()) + brush.bottom()),
               bounded_coord(double(spine.right()) + brush.right()), bounded_coord(double(spine.top()) + brush.top()));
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

inline Box drill_bounds(const Drill& drill) {
    // A slot is a capsule. The importer measures its angle from the local Y axis.
    const double width = std::max(0.0, drill.slot_width_mm);
    const double height = std::max(0.0, drill.slot_height_mm);
    const double radius = std::max({0.0, drill.diameter_mm, drill.drill_diameter_mm,
                                    std::min(width, height)}) * kUnitsPerMm / 2;
    const double angle = drill.rotation_deg * kPi / 180;
    const double c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
    const double x = std::max(0.0, width - height) * kUnitsPerMm / 2;
    const double y = std::max(0.0, height - width) * kUnitsPerMm / 2;
    const double dx = std::ceil(radius + x*c + y*s);
    const double dy = std::ceil(radius + x*s + y*c);
    return Box(bounded_coord(drill.location.x() - dx), bounded_coord(drill.location.y() - dy),
               bounded_coord(drill.location.x() + dx), bounded_coord(drill.location.y() + dy));
}

// Definition-space spatial candidates. Step placements live in the hierarchy,
// not in this grid: their origin alone cannot bound their children.
template <class T>
Box entity_bounds(const T& value, const Store& store) {
    if constexpr (std::is_same_v<T, LineStroke>)
        return line_bounds(value, store.find<SymbolDefinition>(value.symbol_id));
    else if constexpr (std::is_same_v<T, Flash>)
        return flash_bounds(value, store.find<SymbolDefinition>(value.symbol_id));
    else if constexpr (std::is_same_v<T, ArcStroke>)
        return arc_bounds(value, store.find<SymbolDefinition>(value.symbol_id));
    else if constexpr (std::is_same_v<T, Surface>)
        return value.bbox();
    else if constexpr (std::is_same_v<T, SymbolDefinition>)
        return symbol_bounds(value);
    else if constexpr (std::is_same_v<T, SpatialConstraint>)
        return value.region.box();
    else if constexpr (std::is_same_v<T, Drill>)
        return drill_bounds(value);
    else if constexpr (std::is_same_v<T, Component>)
        return component_bounds(value, store.find<FootprintDefinition>(value.footprint_id));
    else if constexpr (std::is_same_v<T, TextGraphic> || std::is_same_v<T, Pin>)
        return Box(value.location, value.location);
    else
        return {};
}

template <class View>
Box board_feature_bounds(const View& snapshot, EntityId step) {
    if (const auto profile = snapshot.profile_bounds(step); !profile.empty())
        return profile;

    Box box;
    const auto add = [&box](const Box& candidate) {
        if (!candidate.empty())
            box += candidate;
    };
    if (const auto* ids = snapshot.by_type(EntityType::Component)) {
        for (auto id : *ids) {
            const auto* c = snapshot.template find<Component>(id);
            if (c && c->header.definition_id == step)
                add(component_bounds(*c, snapshot.template find<FootprintDefinition>(c->footprint_id)));
        }
    }
    if (const auto* refs = snapshot.by_type(EntityType::LineStroke)) {
        for (auto id : *refs) {
            const auto* line = snapshot.template find<LineStroke>(id);
            if (!line || line->header.definition_id != step)
                continue;
            const auto* symbol =
                snapshot.template find<SymbolDefinition>(line->symbol_id);
            add(line_bounds(*line, symbol));
        }
    }
    if (const auto* refs = snapshot.by_type(EntityType::Flash)) {
        for (auto id : *refs) {
            const auto* flash = snapshot.template find<Flash>(id);
            if (!flash || flash->header.definition_id != step)
                continue;
            const auto* symbol =
                snapshot.template find<SymbolDefinition>(flash->symbol_id);
            add(flash_bounds(*flash, symbol));
        }
    }
    if (const auto* refs = snapshot.by_type(EntityType::Surface)) {
        for (auto id : *refs) {
            const auto* surface = snapshot.template find<Surface>(id);
            if (!surface || surface->header.definition_id != step)
                continue;
            add(surface->bbox());
        }
    }
    if (const auto* refs = snapshot.by_type(EntityType::ArcStroke)) {
        for (auto id : *refs) {
            const auto* arc = snapshot.template find<ArcStroke>(id);
            if (!arc || arc->header.definition_id != step)
                continue;
            const auto* symbol =
                snapshot.template find<SymbolDefinition>(arc->symbol_id);
            add(arc_bounds(*arc, symbol));
        }
    }
    return box;
}

inline Box payload_bbox(const EntityPayload& payload, const Store& store) {
    return std::visit([&](const auto& value) { return entity_bounds(value, store); }, payload);
}

} // namespace easydrc::db

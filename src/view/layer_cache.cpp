#include "layer_cache.hpp"
#include "db/feature_bounds.hpp"

#include <dbPolygonGenerators.h>
#include <dbPolygonTools.h>
#include <cstring>
#include <limits>

namespace easydrc::view {
namespace {
constexpr double pi = 3.14159265358979323846;
double mm(db::Coord coord) { return db::coord_to_mm(coord); }

void appendMesh(Mesh& mesh, const db::Polygon& polygon, double ox, double oy) {
    ::db::SimplePolygonContainer parts;
    // Source contours retain their winding. The sweep needs clockwise hulls
    // and counterclockwise holes, even when the source uses the same winding.
    db::Polygon normalized;
    normalized.assign_hull(polygon.begin_hull(), polygon.end_hull());
    for (unsigned h = 0; h < polygon.holes(); ++h)
        normalized.insert_hole(polygon.begin_hole(h), polygon.end_hole(h));
    ::db::decompose_trapezoids(normalized, ::db::TD_simple, parts);
    for (const auto& part : parts.polygons()) {
        std::vector<Vertex> vertices;
        for (auto it = part.begin_hull(); it != part.end_hull(); ++it)
            vertices.push_back({float(mm((*it).x()) - ox), float(mm((*it).y()) - oy)});
        for (size_t i = 2; i < vertices.size(); ++i)
            mesh.insert(mesh.end(), {vertices[0], vertices[i-1], vertices[i]});
    }
}

PageKey pageAt(db::Point p, db::EntityRef mesh = {}) {
    return {int(std::floor(mm(p.x()) / LayerCache::tileMm)),
            int(std::floor(mm(p.y()) / LayerCache::tileMm)), mesh};
}
}

void LayerCache::reset(const db::ReadView& view, db::EntityId step, const std::string& layer) {
    *this = LayerCache{};
    step_ = step;
    layer_ = layer;
    if (auto ids = view.by_type(db::EntityType::LayerDefinition))
        for (auto id : *ids) {
            const auto* def = view.find<db::LayerDefinition>(id);
            if (def->name == layer)
                negativeFilm = def->polarity == db::Polarity::Negative;
        }
    if (auto refs = view.by_layer(layer))
        for (auto ref : *refs)
            put(view, ref);
    if (negativeFilm) {
        const auto* def = view.find<db::StepDefinition>(step);
        db::EntityRef ref{db::EntityType::StepDefinition, step};
        if (def && def->profile_complete && !def->profiles.empty()) {
            const auto page = pageAt(def->profiles.front().box().p1(), ref);
            for (auto& poly : def->profiles) {
                bounds += poly.box();
                appendMesh(meshes[ref], poly, page.tileX * tileMm, page.tileY * tileMm);
            }
            dirtyMeshes.insert(ref);
            Instance data;
            data.kind = Kind::Mesh;
            data.bx = 1;
            assign(ref, page, data, 0, Exposure::Profile);
        } else {
            diagnostics[ref] = "Negative film requires a complete step profile";
        }
    }
}

void LayerCache::freeSlot(const Span& span) {
    auto& page = pages.at(span.page);
    page.free.push_back(span.slot);
    page.dirty.erase(span.slot);
    if (page.free.size() == page.instances.size())
        pages.erase(span.page);
}

void LayerCache::erase(db::EntityRef ref) {
    diagnostics.erase(ref);
    const auto it = spans_.find(ref);
    if (it == spans_.end()) return;
    const auto& span = it->second;
    freeSlot(span);
    if (span.page.mesh == ref) {
        meshes.erase(ref);
        dirtyMeshes.insert(ref);
    }
    spans_.erase(it);
    orderDirty_ = true;
}

void LayerCache::assign(db::EntityRef ref, const PageKey& key, const Instance& data,
                        int64_t ordinal, Exposure exposure) {
    auto it = spans_.find(ref);
    if (it != spans_.end() && !(key < it->second.page) && !(it->second.page < key)) {
        auto& span = it->second;
        auto& page = pages.at(key);
        auto& old = page.instances[span.slot];
        if (std::memcmp(&old, &data, sizeof(data))) {
            old = data;
            page.dirty.insert(span.slot);
        }
        if (span.ordinal != ordinal || span.exposure != exposure) {
            span.ordinal = ordinal;
            span.exposure = exposure;
            orderDirty_ = true;
        }
        return;
    }
    if (it != spans_.end()) {
        freeSlot(it->second);
        if (it->second.page.mesh == ref && !(key.mesh == ref)) {
            meshes.erase(ref);
            dirtyMeshes.insert(ref);
        }
        spans_.erase(it);
    }
    auto& page = pages[key];
    uint32_t slot;
    if (page.free.empty()) {
        slot = uint32_t(page.instances.size());
        page.instances.push_back(data);
    } else {
        slot = page.free.back();
        page.free.pop_back();
        page.instances[slot] = data;
    }
    page.dirty.insert(slot);
    spans_.emplace(ref, Span{key, slot, ordinal, exposure});
    orderDirty_ = true;
}

bool LayerCache::put(const db::ReadView& view, db::EntityRef ref) {
    const auto* raw = view.store().payload(ref.id, ref.type);
    if (!raw) return false;
    const db::FeatureHeader* header = nullptr;
    Instance data;
    db::Point anchor;
    db::Box box;
    db::EntityRef meshRef;
    const db::SymbolDefinition* symbol = nullptr;
    const db::Surface* surface = nullptr;
    const db::LineStroke* line = nullptr;
    switch (ref.type) {
    case db::EntityType::LineStroke: {
        line = static_cast<const db::LineStroke*>(raw);
        header = &line->header;
        anchor = line->seg.p1();
        symbol = view.find<db::SymbolDefinition>(line->symbol_id);
        if (symbol && symbol->decode_ok && symbol->shape != db::SymbolDefinition::Shape::Circle) {
            meshRef = ref;
            data.kind = Kind::Mesh;
            data.bx = 1;
        } else {
            data.halfWidth = float(line->width_mm / 2);
        }
        box = db::stroke_bounds(line->seg.bbox(), line->width_mm);
        break;
    }
    case db::EntityType::Flash: {
        const auto& flash = *static_cast<const db::Flash*>(raw);
        header = &flash.header;
        anchor = flash.location;
        symbol = view.find<db::SymbolDefinition>(flash.symbol_id);
        if (symbol && symbol->decode_ok && flash.scale > 0) {
            data.angle = float(flash.rotation_deg * pi / 180);
            data.mirror = flash.mirror;
            data.bx = float(symbol->width_mm * flash.scale / 2);
            data.by = float(symbol->height_mm * flash.scale / 2);
            if (symbol->shape == db::SymbolDefinition::Shape::Outline) {
                meshRef = {db::EntityType::SymbolDefinition, flash.symbol_id};
                data.kind = Kind::Mesh;
                data.bx = float(flash.scale);
            } else {
                data.kind = symbol->shape == db::SymbolDefinition::Shape::Circle ? Kind::Circle : Kind::Rectangle;
            }
        }
        box = db::flash_bounds(flash, symbol);
        break;
    }
    case db::EntityType::Surface: {
        surface = static_cast<const db::Surface*>(raw);
        header = &surface->header;
        box = surface->bbox();
        if (box.empty()) return false;
        anchor = box.p1();
        data.kind = Kind::Mesh;
        data.bx = 1;
        meshRef = ref;
        break;
    }
    case db::EntityType::ArcStroke: {
        const auto& arc = *static_cast<const db::ArcStroke*>(raw);
        header = &arc.header;
        anchor = arc.arc.center;
        const auto dx = double(arc.arc.start.x()) - anchor.x(), dy = double(arc.arc.start.y()) - anchor.y();
        const double start = std::atan2(dy, dx);
        double sweep = std::atan2(double(arc.arc.end.y()) - anchor.y(), double(arc.arc.end.x()) - anchor.x()) - start;
        if (arc.arc.clockwise && sweep >= 0) sweep -= 2*pi;
        if (!arc.arc.clockwise && sweep <= 0) sweep += 2*pi;
        data.kind = Kind::Arc;
        data.bx = float(std::hypot(dx,dy) * db::kQ_MM);
        data.by = float(start);
        data.angle = float(sweep);
        data.halfWidth = float(arc.width_mm / 2);
        box = db::stroke_bounds(db::Box(anchor, anchor), 2*data.bx + arc.width_mm);
        break;
    }
    default: return false;
    }
    if (header->definition_id != step_ || header->layer != layer_) return false;
    if ((data.kind == Kind::Line || data.kind == Kind::Arc) && !(data.halfWidth > 0)) {
        diagnostics[ref] = symbol && !symbol->diagnostic.empty() ? symbol->diagnostic : "Missing aperture geometry";
        return false;
    }
    const auto page = pageAt(anchor, meshRef);
    const double ox = double(page.tileX) * tileMm, oy = double(page.tileY) * tileMm;
    data.ax = float(mm(anchor.x()) - ox);
    data.ay = float(mm(anchor.y()) - oy);
    if (data.kind == Kind::Line) {
        data.bx = float(mm(line->seg.p2().x()) - ox);
        data.by = float(mm(line->seg.p2().y()) - oy);
    }
    if (meshRef.valid() && (meshRef == ref || !meshes.count(meshRef))) {
        Mesh mesh;
        if (surface) {
            appendMesh(mesh, surface->polygon, mm(anchor.x()), mm(anchor.y()));
            for (auto& poly : surface->additional_contours)
                appendMesh(mesh, poly, mm(anchor.x()), mm(anchor.y()));
        } else if (line) {
            auto addSweep = [&](const db::Polygon& poly) {
                const auto swept = ::db::minkowski_sum(poly, line->seg);
                box += swept.box();
                appendMesh(mesh, swept, mm(anchor.x()), mm(anchor.y()));
            };
            if (symbol->shape == db::SymbolDefinition::Shape::Rectangle)
                addSweep(db::Polygon(db::symbol_bounds(*symbol)));
            else {
                addSweep(symbol->outline);
                for (auto& poly : symbol->additional_contours) addSweep(poly);
            }
        } else {
            appendMesh(mesh, symbol->outline, 0, 0);
            for (auto& poly : symbol->additional_contours) appendMesh(mesh, poly, 0, 0);
        }
        meshes[meshRef] = std::move(mesh);
        dirtyMeshes.insert(meshRef);
    }
    bounds += box;
    diagnostics.erase(ref);
    assign(ref, page, data, header->source.ordinal, header->polarity == db::Polarity::Negative ?
           Exposure::Clear : Exposure::Add);
    return true;
}

void LayerCache::update(const db::ReadView& view, const std::set<db::EntityRef>& changed) {
    for (auto ref : changed)
        if (ref.type == db::EntityType::SymbolDefinition || ref.type == db::EntityType::StepDefinition ||
            ref.type == db::EntityType::LayerDefinition) {
            auto layer = layer_;
            reset(view, step_, layer);
            return;
        }
    for (auto ref : changed) {
        diagnostics.erase(ref);
        if (!put(view, ref)) {
            auto issue = diagnostics.extract(ref);
            erase(ref);
            if (issue) diagnostics.insert(std::move(issue));
        }
    }
}

const std::vector<Draw>& LayerCache::draws() {
    if (!orderDirty_) return draws_;
    std::vector<Span> sorted;
    for (const auto& item : spans_) sorted.push_back(item.second);
    const bool ordered = std::any_of(sorted.begin(), sorted.end(), [](const Span& span) {
        return span.exposure == Exposure::Clear;
    });
    std::stable_sort(sorted.begin(), sorted.end(), [ordered](const Span& a, const Span& b) {
        if ((a.exposure == Exposure::Profile) != (b.exposure == Exposure::Profile))
            return b.exposure == Exposure::Profile;
        if (ordered && a.ordinal != b.ordinal) {
            if (a.ordinal < 0 || b.ordinal < 0) return b.ordinal < 0;
            return a.ordinal < b.ordinal;
        }
        return std::tie(a.page, a.slot) < std::tie(b.page, b.slot);
    });
    draws_.clear();
    for (auto& span : sorted) {
        if (!draws_.empty()) {
            auto& last = draws_.back();
            if (!(last.page < span.page) && !(span.page < last.page) && last.exposure == span.exposure &&
                last.first + last.count == span.slot) { ++last.count; continue; }
        }
        draws_.push_back({span.page, span.slot, 1, span.exposure});
    }
    orderDirty_ = false;
    return draws_;
}

} // namespace easydrc::view

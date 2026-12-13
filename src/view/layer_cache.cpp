#include "layer_cache.hpp"
#include "db/feature_bounds.hpp"

#include <dbPolygonGenerators.h>
#include <dbPolygonTools.h>
#include <dbRegion.h>
#include <cstring>
#include <QPointF>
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
        const auto base = static_cast<uint32_t>(mesh.vertices.size());
        for (auto it = part.begin_hull(); it != part.end_hull(); ++it)
            mesh.vertices.push_back({float(mm((*it).x()) - ox), float(mm((*it).y()) - oy)});
        for (auto i = base + 2; i < mesh.vertices.size(); ++i)
            mesh.indices.insert(mesh.indices.end(), {base, i - 1, i});
    }
}

std::vector<db::Polygon> artwork(const std::vector<db::SymbolDefinition::Exposure>& exposures) {
    if (exposures.size() == 1 && exposures.front().outline && exposures.front().polarity == db::Polarity::Positive)
        return exposures.front().outline->polygons();
    ::db::Region material;
    for (const auto& exposure : exposures) {
        if (!exposure.outline) continue;
        ::db::Region region;
        for (const auto& polygon : exposure.outline->polygons())
            region.insert(polygon);
        if (exposure.polarity == db::Polarity::Positive)
            material |= region;
        else
            material -= region;
    }
    std::vector<db::Polygon> result;
    for (auto it = material.begin_merged(); !it.at_end(); ++it)
        result.push_back(*it);
    return result;
}

PageKey pageAt(db::Point p, db::EntityRef mesh = {}) {
    return {int(std::floor(mm(p.x()) / LayerCache::tileMm)),
            int(std::floor(mm(p.y()) / LayerCache::tileMm)), mesh};
}
}

LayerInput readLayer(const db::ReadView& view, db::EntityId step, const std::string& layer,
                     const std::set<db::EntityRef>* changes) {
    LayerInput input;
    input.root = step;
    const auto layerId = view.layer_id(layer);
    if (const auto* definition = view.find<db::LayerDefinition>(layerId))
        input.negative = definition->polarity == db::Polarity::Negative;

    const auto collect = [&](db::EntityRef ref) {
        db::EntityId symbol;
        const db::FeatureHeader* header = nullptr;
        if (ref.type == db::EntityType::LineStroke) {
            if (const auto* line = view.find<db::LineStroke>(ref.id)) {
                symbol = line->symbol_id;
                header = &line->header;
            }
        } else if (ref.type == db::EntityType::Flash) {
            if (const auto* flash = view.find<db::Flash>(ref.id)) {
                symbol = flash->symbol_id;
                header = &flash->header;
            }
        } else if (ref.type == db::EntityType::ArcStroke) {
            if (const auto* arc = view.find<db::ArcStroke>(ref.id)) {
                symbol = arc->symbol_id;
                header = &arc->header;
            }
        } else if (ref.type == db::EntityType::Surface) {
            if (const auto* surface = view.find<db::Surface>(ref.id))
                header = &surface->header;
        }
        if (!header || input.objects.count(ref) ||
            (header->layer_id.valid() ? header->layer_id != layerId : header->layer != layer))
            return;
        if (auto value = view.store().copy_payload(ref.id, ref.type))
            input.objects.try_emplace(ref, std::move(*value));
        if (symbol.valid() && !input.symbols.count(symbol))
            if (const auto* definition = view.find<db::SymbolDefinition>(symbol))
                input.symbols.emplace(symbol, *definition);
    };
    if (changes) {
        for (auto ref : *changes) {
            if (ref.type == db::EntityType::SymbolDefinition) {
                input.changedSymbols.insert(ref.id);
                if (auto users = view.indexes().symbol_users.find(ref.id))
                    for (auto user : *users)
                        collect(user);
            } else {
                collect(ref);
            }
        }
    } else {
        std::set<db::EntityId> collected;
        std::vector<db::EntityId> queue{step};
        while (!queue.empty()) {
            const auto definition = queue.back();
            queue.pop_back();
            if (!collected.insert(definition).second)
                continue;
            if (auto refs = view.by_layer(definition, layer))
                for (auto ref : *refs) collect(ref);
            if (auto refs = view.by_layer(definition, layerId))
                for (auto ref : *refs) collect(ref);
            if (const auto* ids = view.instances_of(definition)) {
                for (auto id : *ids) {
                    const auto* instance = view.find<db::StepInstance>(id);
                    if (!instance || !instance->step_definition_id.valid())
                        continue;
                    input.steps.emplace(id, *instance);
                    input.children[definition].push_back(id);
                    queue.push_back(instance->step_definition_id);
                }
            }
        }
        if (input.negative) {
            const auto* def = view.find<db::StepDefinition>(step);
            if (def) {
                input.profileComplete = def->profile_complete;
                if (const auto* ids = view.profiles_of(step)) {
                    for (auto id : *ids) {
                        const auto* surface = view.find<db::Surface>(id);
                        if (surface && surface->outline)
                            input.profiles.push_back(*surface);
                        else
                            input.profileComplete = false;
                    }
                }
            }
        }
    }
    return input;
}

void LayerCache::reset(const LayerInput& input) {
    *this = LayerCache{};
    negativeFilm = input.negative;
    steps_ = input.steps;
    uint64_t occurrence = 0;
    std::vector<db::PlacementRef> path;
    std::function<void(db::EntityId)> place = [&](db::EntityId definition) {
        placements_[definition].push_back({occurrence++, path});
        const auto children = input.children.find(definition);
        if (children == input.children.end())
            return;
        for (auto id : children->second) {
            const auto& instance = steps_.at(id);
            for (uint32_t iy = 0; iy < instance.ny; ++iy)
                for (uint32_t ix = 0; ix < instance.nx; ++ix) {
                    path.push_back({id, int(ix), int(iy)});
                    place(instance.step_definition_id);
                    path.pop_back();
                }
        }
    };
    place(input.root);
    for (const auto& entry : input.objects)
        put(input, entry.first);
    if (negativeFilm) {
        db::EntityRef ref{db::EntityType::StepDefinition, input.root};
        if (input.profileComplete && !input.profiles.empty()) {
            db::Box box;
            std::vector<db::SymbolDefinition::Exposure> exposures;
            std::vector<const db::Surface*> profiles;
            for (const auto& surface : input.profiles)
                profiles.push_back(&surface);
            std::sort(profiles.begin(), profiles.end(), [](const auto* a, const auto* b) {
                return std::tie(a->header.draw_order, a->header.id) <
                       std::tie(b->header.draw_order, b->header.id);
            });
            for (const auto* surface : profiles) {
                box += surface->bbox();
                exposures.push_back({surface->outline, surface->header.polarity});
            }
            const auto page = pageAt(box.p1(), ref);
            for (const auto& poly : artwork(exposures))
                appendMesh(meshes[ref], poly, page.tileX * tileMm, page.tileY * tileMm);
            dirtyMeshes.insert(ref);
            Instance data;
            data.kind = Kind::Mesh;
            data.bx = 1;
            assign({ref, 0}, page, data, 0, Exposure::Profile, box);
        } else {
            diagnostics[ref] = "Negative film requires a complete step profile";
        }
    }
}

void LayerCache::freeSlot(const Span& span) {
    auto& page = pages.at(span.page);
    page.free.push_back(span.slot);
    page.dirty.erase(span.slot);
    page.slotBounds[span.slot] = {};
    page.boundsDirty = true;
    if (page.free.size() == page.instances.size())
        pages.erase(span.page);
}

void LayerCache::erase(db::EntityRef ref) {
    diagnostics.erase(ref);
    surfaceOutlines_.erase(ref);
    auto it = spans_.lower_bound({ref, 0});
    while (it != spans_.end() && it->first.first == ref) {
        const auto current = it++;
        erase(current->first);
    }
    if (meshes.erase(ref))
        dirtyMeshes.insert(ref);
}

void LayerCache::erase(Feature feature) {
    const auto it = spans_.find(feature);
    if (it == spans_.end()) return;
    freeSlot(it->second);
    spans_.erase(it);
    orderDirty_ = true;
}

void LayerCache::assign(Feature feature, const PageKey& key, const Instance& data,
                        int64_t ordinal, Exposure exposure, const db::Box& box) {
    auto it = spans_.find(feature);
    if (it != spans_.end() && !(key < it->second.page) && !(it->second.page < key)) {
        auto& span = it->second;
        auto& page = pages.at(key);
        auto& old = page.instances[span.slot];
        if (std::memcmp(&old, &data, sizeof(data))) {
            old = data;
            page.dirty.insert(span.slot);
        }
        if (page.slotBounds[span.slot] != box) {
            page.slotBounds[span.slot] = box;
            page.boundsDirty = true;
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
        spans_.erase(it);
    }
    auto& page = pages[key];
    uint32_t slot;
    if (page.free.empty()) {
        slot = uint32_t(page.instances.size());
        page.instances.push_back(data);
        page.slotBounds.push_back(box);
    } else {
        slot = page.free.back();
        page.free.pop_back();
        page.instances[slot] = data;
        page.slotBounds[slot] = box;
    }
    page.dirty.insert(slot);
    page.boundsDirty = true;
    spans_.emplace(feature, Span{key, slot, ordinal, feature.second, feature.first, exposure});
    orderDirty_ = true;
}

bool LayerCache::put(const LayerInput& input, db::EntityRef ref) {
    const auto entry = input.objects.find(ref);
    if (entry == input.objects.end())
        return false;
    const auto& header = db::header_of(entry->second);
    const auto steps = placements_.find(header.definition_id);
    if (steps == placements_.end())
        return false;
    std::set<uint64_t> kept;
    for (const auto& placement : steps->second)
        if (put(input, {ref, placement.order}, placement.path))
            kept.insert(placement.order);
    auto it = spans_.lower_bound({ref, 0});
    while (it != spans_.end() && it->first.first == ref) {
        const auto current = it++;
        if (!kept.count(current->first.second))
            erase(current->first);
    }
    return !kept.empty();
}

bool LayerCache::put(const LayerInput& input, Feature feature, const std::vector<db::PlacementRef>& path) {
    const auto ref = feature.first;
    const auto entry = input.objects.find(ref);
    if (entry == input.objects.end()) return false;
    const auto& payload = entry->second;
    const auto symbolFor = [&](db::EntityId id) -> const db::SymbolDefinition* {
        const auto it = input.symbols.find(id);
        return it == input.symbols.end() ? nullptr : &it->second;
    };
    const db::FeatureHeader* header = nullptr;
    Instance data;
    db::Point anchor;
    db::Box box;
    db::EntityRef meshRef;
    const db::SymbolDefinition* symbol = nullptr;
    const db::Surface* surface = nullptr;
    const db::LineStroke* line = nullptr;
    const db::ArcStroke* arc = nullptr;
    switch (ref.type) {
    case db::EntityType::LineStroke: {
        line = &std::get<db::LineStroke>(payload);
        header = &line->header;
        anchor = line->seg.p1();
        symbol = symbolFor(line->symbol_id);
        if (symbol && symbol->decode_ok && symbol->shape != db::SymbolDefinition::Shape::Circle) {
            meshRef = ref;
            data.kind = Kind::Mesh;
            data.bx = 1;
        } else {
            data.halfWidth = float(db::circular_width(line->width_mm, symbol) / 2);
        }
        box = db::line_bounds(*line, symbol);
        break;
    }
    case db::EntityType::Flash: {
        const auto& flash = std::get<db::Flash>(payload);
        header = &flash.header;
        anchor = flash.location;
        symbol = symbolFor(flash.symbol_id);
        if (symbol && symbol->zero_aperture()) return false;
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
        surface = &std::get<db::Surface>(payload);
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
        arc = &std::get<db::ArcStroke>(payload);
        header = &arc->header;
        anchor = arc->arc.center;
        symbol = symbolFor(arc->symbol_id);
        box = db::arc_bounds(*arc, symbol);
        if (symbol && symbol->decode_ok && symbol->shape != db::SymbolDefinition::Shape::Circle) {
            meshRef = ref;
            data.kind = Kind::Mesh;
            data.bx = 1;
        } else {
            const auto [start, sweep] = arc->arc.angles();
            data.kind = Kind::Arc;
            data.bx = float(arc->arc.radius() * db::kQ_MM);
            data.by = float(start);
            data.angle = float(sweep);
            data.halfWidth = float(db::circular_width(arc->width_mm, symbol) / 2);
        }
        break;
    }
    default: return false;
    }

    if ((data.kind == Kind::Line || data.kind == Kind::Arc) && !(data.halfWidth > 0)) {
        if (symbol && symbol->zero_aperture()) return false;
        diagnostics[ref] = symbol && !symbol->diagnostic.empty() ? symbol->diagnostic : "Missing aperture geometry";
        return false;
    }
    const db::Point localAnchor = anchor;
    db::Point lineEnd = line ? line->seg.p2() : db::Point{};
    if (!path.empty()) {
        const auto transform = [&](db::Point local) {
            return db::transform_path(path, local, ref, [&](db::EntityId id) { return &steps_.at(id); });
        };
        const auto linearMap = [&](double x, double y) {
            for (auto it = path.rbegin(); it != path.rend(); ++it) {
                const auto& step = steps_.at(it->instance);
                if (step.mirror) x = -x;
                if (step.flip) y = -y;
                const double radians = step.angle_deg * pi / 180;
                const double c = std::cos(radians), s = std::sin(radians);
                const double next = c*x - s*y;
                y = s*x + c*y;
                x = next;
            }
            return QPointF(x, y);
        };
        anchor = transform(anchor);
        if (data.kind == Kind::Line) lineEnd = transform(lineEnd);
        if (data.kind == Kind::Arc) {
            const auto dir = linearMap(std::cos(data.by), std::sin(data.by));
            data.by = float(std::atan2(dir.y(), dir.x()));
            const auto x = linearMap(1, 0), y = linearMap(0, 1);
            if (x.x()*y.y() - x.y()*y.x() < 0) data.angle = -data.angle;
        } else if (data.kind != Kind::Line) {
            const auto sign = data.mirror ? -1 : 1;
            const auto c = std::cos(data.angle), s = std::sin(data.angle);
            const auto x = linearMap(c, sign*s), y = linearMap(-s, sign*c);
            data.angle = float(std::atan2(-y.x(), x.x()));
            data.mirror = x.x()*y.y() - x.y()*y.x() < 0;
        }
        if (data.kind == Kind::Line || data.kind == Kind::Arc)
            for (size_t n = path.size(); n > 0; --n) {
                const auto& element = path[n-1];
                for (const auto& edit : steps_.at(element.instance).edits)
                    if (edit.matches(ref, element.ix, element.iy, path.data() + n, path.size() - n))
                        data.halfWidth = std::max(0.0f, data.halfWidth + float(edit.width_delta_mm / 2));
            }
        db::Box worldBounds;
        for (auto x : {box.left(), box.right()})
            for (auto y : {box.bottom(), box.top()}) {
                const auto point = transform({x, y});
                worldBounds += db::Box(point, point);
            }
        const double oldWidth = line ? db::circular_width(line->width_mm, symbol)
                             : arc ? db::circular_width(arc->width_mm, symbol) : 0;
        box = (data.kind == Kind::Line || data.kind == Kind::Arc)
            ? db::stroke_bounds(worldBounds, std::max(0.0, (2*data.halfWidth - oldWidth))) : worldBounds;
    }
    const auto page = pageAt(anchor, meshRef);
    const double ox = double(page.tileX) * tileMm, oy = double(page.tileY) * tileMm;
    data.ax = float(mm(anchor.x()) - ox);
    data.ay = float(mm(anchor.y()) - oy);
    if (data.kind == Kind::Line) {
        data.bx = float(mm(lineEnd.x()) - ox);
        data.by = float(mm(lineEnd.y()) - oy);
    }
    const bool sameSurface = surface && surfaceOutlines_.count(ref) &&
        surfaceOutlines_.at(ref) == surface->outline && meshes.count(ref);
    if (meshRef.valid() && (!meshes.count(meshRef) || (surface && !sameSurface))) {
        Mesh mesh;
        if (surface) {
            surfaceOutlines_[ref] = surface->outline;
            for (const auto& poly : surface->outline->polygons())
                appendMesh(mesh, poly, mm(localAnchor.x()), mm(localAnchor.y()));
        } else if (line || arc) {
            const auto brush = symbol->shape == db::SymbolDefinition::Shape::Rectangle
                ? std::vector<db::Polygon>{db::Polygon(db::symbol_bounds(*symbol))}
                : artwork(symbol->exposures);
            if (line) {
                for (const auto& poly : brush)
                    appendMesh(mesh, ::db::minkowski_sum(poly, line->seg), mm(localAnchor.x()), mm(localAnchor.y()));
            } else {
                ::db::Region swept;
                const auto points = db::tessellate_arc(arc->arc, db::kOutlineToleranceMm);
                for (size_t i = 1; i < points.size(); ++i)
                    for (const auto& poly : brush)
                        swept.insert(::db::minkowski_sum(poly, db::Edge(points[i-1], points[i])));
                for (auto it = swept.begin_merged(); !it.at_end(); ++it)
                    appendMesh(mesh, *it, mm(localAnchor.x()), mm(localAnchor.y()));
            }
        } else {
            for (const auto& poly : artwork(symbol->exposures))
                appendMesh(mesh, poly, 0, 0);
        }
        meshes[meshRef] = std::move(mesh);
        dirtyMeshes.insert(meshRef);
    }
    diagnostics.erase(ref);
    assign(feature, page, data, header->draw_order, header->polarity == db::Polarity::Negative ?
           Exposure::Clear : Exposure::Add, box);
    return true;
}

void LayerCache::update(const LayerInput& input, const std::set<db::EntityRef>& changed) {
    // Local sweep geometry may change while its placed mesh keeps the same identity.
    for (const auto& item : input.objects)
        if (item.first.type == db::EntityType::LineStroke || item.first.type == db::EntityType::ArcStroke) {
            if (meshes.erase(item.first)) dirtyMeshes.insert(item.first);
        }
    for (auto symbol : input.changedSymbols) {
        const db::EntityRef ref{db::EntityType::SymbolDefinition, symbol};
        meshes.erase(ref);
        dirtyMeshes.insert(ref);
    }
    for (auto ref : changed) {
        diagnostics.erase(ref);
        if (!input.objects.count(ref))
            erase(ref);
    }
    for (const auto& entry : input.objects) {
        if (!put(input, entry.first)) {
            auto issue = diagnostics.extract(entry.first);
            erase(entry.first);
            if (issue) diagnostics.insert(std::move(issue));
        }
    }
}

db::Box LayerCache::pageBounds(Page& page) {
    if (page.boundsDirty) {
        page.bounds = {};
        for (const auto& box : page.slotBounds)
            page.bounds += box;
        page.boundsDirty = false;
    }
    return page.bounds;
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
        if (ordered && a.occurrence != b.occurrence) return a.occurrence < b.occurrence;
        if (ordered && a.ordinal != b.ordinal) {
            if (a.ordinal < 0 || b.ordinal < 0) return b.ordinal < 0;
            return a.ordinal < b.ordinal;
        }
        if (ordered && a.ref != b.ref) return a.ref < b.ref;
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

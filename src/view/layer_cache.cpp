#include "layer_cache.hpp"
#include "surface_compiler.hpp"
#include "mesh_blocks.hpp"
#include "db/feature_bounds.hpp"

#include <dbPolygonGenerators.h>
#include <dbPolygonTools.h>
#include <dbRegion.h>
#include <cstring>
#include <QPointF>
#include <limits>

namespace easydrc::view {
void appendMesh(Mesh& mesh, const db::Polygon& polygon, double ox, double oy, double unit) {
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
            mesh.vertices.push_back({float((*it).x()*unit - ox), float((*it).y()*unit - oy)});
        for (auto i = base + 2; i < mesh.vertices.size(); ++i)
            mesh.indices.insert(mesh.indices.end(), {base, i - 1, i});
    }
}

namespace {
constexpr double pi = db::kPi;
double mm(db::Coord coord) { return db::coord_to_mm(coord); }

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
                     const std::set<db::EntityRef>* changes, bool geometryOnly) {
    LayerInput input;
    input.root = step;
    const auto layerId = view.layer_id(layer);
    if (const auto* definition = view.find<db::LayerDefinition>(layerId))
        input.negative = definition->polarity == db::Polarity::Negative;

    const auto collect = [&](db::EntityRef ref) {
        if (geometryOnly && input.objects.count(ref)) return;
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
        if (!header || (!geometryOnly && input.objects.count(ref)) ||
            (header->layer_id.valid() ? header->layer_id != layerId : header->layer != layer))
            return;
        if (geometryOnly) {
            // Avoid copying source paths, fingerprints and net metadata into the
            // 2D snapshot. Preserve placement identity and exposure ordering.
            auto& value=input.objects.try_emplace(ref).first->second;
            auto copyHeader=[&](db::FeatureHeader& out) {
                out.id=ref.id;
                out.type=ref.type;
                out.definition_id=header->definition_id;
                out.layer_id=header->layer_id;
                out.draw_order=header->draw_order;
                out.polarity=header->polarity;
            };
            if (ref.type==db::EntityType::LineStroke) {
                auto& out=std::get<db::LineStroke>(value);
                const auto& src=*view.find<db::LineStroke>(ref.id);
                copyHeader(out.header);
                out.seg=src.seg;
                out.width_mm=src.width_mm;
                out.symbol_id=symbol;
            } else if (ref.type==db::EntityType::ArcStroke) {
                auto& out=value.emplace<db::ArcStroke>();
                const auto& src=*view.find<db::ArcStroke>(ref.id);
                copyHeader(out.header);
                out.arc=src.arc;
                out.width_mm=src.width_mm;
                out.symbol_id=symbol;
            } else if (ref.type==db::EntityType::Flash) {
                auto& out=value.emplace<db::Flash>();
                const auto& src=*view.find<db::Flash>(ref.id);
                copyHeader(out.header);
                out.location=src.location;
                out.rotation_deg=src.rotation_deg;
                out.mirror=src.mirror;
                out.scale=src.scale;
                out.symbol_id=symbol;
            } else {
                auto& out=value.emplace<db::Surface>();
                const auto& src=*view.find<db::Surface>(ref.id);
                copyHeader(out.header);
                out.role=src.role;
                out.outline=src.outline;
            }
        } else if (auto value = view.store().copy_payload(ref.id, ref.type))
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
            const auto* named=view.by_layer(definition,layer);
            const auto* indexed=view.by_layer(definition,layerId);
            if (named) for (auto ref : *named) collect(ref);
            // Matching names and IDs normally index exactly the same ordered list.
            if (indexed && (!geometryOnly || !named || *named!=*indexed))
                for (auto ref : *indexed) collect(ref);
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

void LayerCache::reset(const LayerInput& input, bool analytic, bool partition, bool compact, bool fast) {
    *this = LayerCache{};
    initializing_ = compact;
    compact_ = compact && analytic;
    analytic_ = analytic;
    partition_ = partition;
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
    bulk_=fast && input.children.empty();
    for (const auto& entry : input.objects) {
        if (!bulk_) put(input,entry.first);
        else if (db::header_of(entry.second).definition_id==input.root)
            put(input,{entry.first,0},path,&entry.second);
    }
    bulk_=false;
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
    initializing_=false;
    if (compact) {
        for (auto& [key,page] : pages) {
            page.instances.shrink_to_fit();
            page.slotBounds.shrink_to_fit();
        }
        for (auto& [key,m] : meshes) {
            m.vertices.shrink_to_fit();
            m.indices.shrink_to_fit();
            m.curves.shrink_to_fit();
            m.interiorBlocks.shrink_to_fit();
            m.curveBlocks.shrink_to_fit();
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
    sweeps_.erase(ref);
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
    auto it = bulk_ ? spans_.end() : spans_.find(feature);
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
    // New GPU pages always receive a full upload, including after device loss.
    if (!initializing_) page.dirty.insert(slot);
    page.boundsDirty = true;
    const Span span{key, slot, ordinal, feature.second, feature.first, exposure};
    if (bulk_) spans_.emplace_hint(spans_.end(),feature,span); // sorted by EntityRef
    else spans_.emplace(feature,span);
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

bool LayerCache::put(const LayerInput& input, Feature feature, const std::vector<db::PlacementRef>& path,
                     const db::EntityPayload* known) {
    const auto ref = feature.first;
    const auto& payload = known ? *known : input.objects.at(ref);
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
            if (analytic_)
                mesh = compileSurface(*surface->outline, db::kOutlineToleranceMm,bulk_);
            else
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
                if (analytic_) sweeps_[ref] = {arc->arc, brush};
                mesh = sweepArc(arc->arc, brush, db::kOutlineToleranceMm);
            }
        } else {
            for (const auto& poly : artwork(symbol->exposures))
                appendMesh(mesh, poly, 0, 0);
        }
        if (partition_ && (surface || arc)) partitionMesh(mesh);
        meshes[meshRef] = std::move(mesh);
        dirtyMeshes.insert(meshRef);
    }
    diagnostics.erase(ref);
    assign(feature, page, data, header->draw_order, header->polarity == db::Polarity::Negative ?
           Exposure::Clear : Exposure::Add, box);
    return true;
}

uint64_t LayerCache::meshBytes() const {
    uint64_t bytes=0;
    for (const auto* map : {&meshes,&unpackedMeshes_}) {
        for (const auto& entry : *map) {
            const auto& m=entry.second;
            bytes+=m.vertices.capacity()*sizeof(Vertex)+m.indices.capacity()*sizeof(uint32_t)
                   +m.curves.capacity()*sizeof(CurveVertex)
                   +(m.curveBlocks.capacity()+m.interiorBlocks.capacity())*sizeof(MeshBlock);
        }
    }
    return bytes;
}

void LayerCache::batchSmallSurfaces() {
    if (meshes.size()<64 || !unpackedPages_.empty()) return;
    draws();
    auto eligible=[&](const Draw& d) {
        if (d.page.mesh.type!=db::EntityType::Surface || d.count!=1 || d.first!=0) return false;
        const auto& page=pages.at(d.page);
        const auto& inst=page.instances.front();
        const auto& mesh=meshes.at(d.page.mesh);
        return page.instances.size()==1 && inst.bx==1 && !inst.mirror && inst.angle==0 &&
               !mesh.adaptive && !mesh.empty() && mesh.indices.size()+mesh.curves.size()<=384;
    };
    // Only unique, untransformed placements can bake their page-local offset.
    // Multiple occurrences may otherwise share the same mesh across pages.
    if (!steps_.empty()) return;
    std::vector<Draw> packed;
    packed.reserve(draws_.size());
    for (size_t i=0;i<draws_.size();) {
        const auto first=draws_[i];
        size_t end=i+1;
        if (eligible(first)) {
            while (end<draws_.size() && end-i<256) {
                const auto& d=draws_[end];
                if (d.exposure!=first.exposure || d.page.tileX!=first.page.tileX ||
                    d.page.tileY!=first.page.tileY || !eligible(d)) break;
                ++end;
            }
        }
        if (end-i<4) {
            packed.insert(packed.end(),draws_.begin()+i,draws_.begin()+end);
            i=end;
            continue;
        }
        Mesh combined;
        db::Box bounds;
        for (;i<end;++i) {
            const auto key=draws_[i].page;
            auto& page=pages.at(key);
            auto& mesh=meshes.at(key.mesh);
            const auto& inst=page.instances.front();
            bounds+=pageBounds(page);
            auto bake=[&](Vertex v) { return Vertex{v[0]+inst.ax,v[1]+inst.ay}; };
            const auto offset=uint32_t(combined.vertices.size());
            for (auto v : mesh.vertices) combined.vertices.push_back(bake(v));
            for (auto idx : mesh.indices) combined.indices.push_back(idx+offset);
            for (auto v : mesh.curves) {
                v.position=bake(v.position);
                combined.curves.push_back(v);
            }
            unpackedPages_.insert(pages.extract(key));
            if (compact_) meshes.erase(key.mesh);
            else unpackedMeshes_.insert(meshes.extract(key.mesh));
            dirtyMeshes.erase(key.mesh);
        }
        combined.vertices.shrink_to_fit();
        combined.indices.shrink_to_fit();
        combined.curves.shrink_to_fit();
        partitionMesh(combined);
        auto& batch=pages[first.page];
        Instance identity;
        identity.kind=Kind::Mesh;
        identity.bx=1;
        batch.instances.push_back(identity);
        batch.slotBounds.push_back(bounds);
        batch.dirty.insert(0);
        meshes.emplace(first.page.mesh,std::move(combined));
        dirtyMeshes.insert(first.page.mesh);
        packed.push_back(first);
    }
    draws_.swap(packed);
}

void LayerCache::update(const LayerInput& input, const std::set<db::EntityRef>& changed) {
    if (!unpackedPages_.empty()) {
        for (auto& [key,page] : unpackedPages_) {
            if (compact_) {
                // Only static analytic surfaces enter a batch. Recreate original
                // local coordinates from the outline, never by subtracting floats.
                auto mesh=compileSurface(*surfaceOutlines_.at(key.mesh),db::kOutlineToleranceMm);
                if (partition_) partitionMesh(mesh);
                meshes.insert_or_assign(key.mesh,std::move(mesh));
                dirtyMeshes.insert(key.mesh);
            }
            page.dirty.insert(0);
            pages.insert_or_assign(key,std::move(page));
        }
        for (auto& [ref,mesh] : unpackedMeshes_) {
            meshes.insert_or_assign(ref,std::move(mesh));
            dirtyMeshes.insert(ref);
        }
        unpackedPages_.clear();
        unpackedMeshes_.clear();
        compact_=false; // retain editable originals after the first edit
        orderDirty_=true;
    }
    // Local sweep geometry may change while its placed mesh keeps the same identity.
    for (const auto& item : input.objects)
        if (item.first.type == db::EntityType::LineStroke || item.first.type == db::EntityType::ArcStroke) {
            sweeps_.erase(item.first);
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

std::function<Mesh()> LayerCache::refinement(db::EntityRef ref, double pixelsPerMm) const {
    auto it = meshes.find(ref);
    if (it == meshes.end() || !it->second.adaptive || !(pixelsPerMm > 0)) return {};
    // Keep the finest visited level until geometry changes. No churn at a zoom boundary.
    const double level = std::exp2(std::ceil(std::log2(pixelsPerMm)));
    const auto sweep = sweeps_.find(ref);
    const double floor = sweep != sweeps_.end() ? db::kQ_MM/2 : 1e-7;
    const double tolerance = std::max(floor, 0.25/level);
    if (tolerance >= it->second.tolerance) return {};
    const bool partition = partition_;
    const auto outline = sweep == sweeps_.end() ? surfaceOutlines_.at(ref) : db::Outline{};
    return [outline, source = outline ? Sweep{} : sweep->second, tolerance, partition] {
        auto mesh = outline ? compileSurface(*outline, tolerance) : sweepArc(source.arc, source.brush, tolerance);
        if (partition) partitionMesh(mesh);
        return mesh;
    };
}

void LayerCache::install(db::EntityRef ref, Mesh result) {
    auto it = meshes.find(ref);
    if (it == meshes.end() || !it->second.adaptive || result.tolerance >= it->second.tolerance) return;
    it->second = std::move(result);
    dirtyMeshes.insert(ref);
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

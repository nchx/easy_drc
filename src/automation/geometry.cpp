#include "service.hpp"
#include "dfm/ops/geometry.hpp"
#include <map>
#include <set>
#include <unordered_map>

namespace easydrc::ipc {
using Shape = ::db::Region;
struct Regions {
    struct Item { std::string layer; Shape shape; };
    std::map<std::string, Item> items;
    db::EntityId cachedLayer;
    dfm::Material material;
    std::unordered_map<db::EntityRef, size_t> objectIndex;
};

namespace {
db::Coord coord(double value) {
    require(std::isfinite(value) && std::abs(value) < db::kCoordMax * db::kQ_MM / 2,
            "INVALID_ARGUMENT", "Invalid coordinate or offset");
    return db::round_mm_to_coord(value);
}

Shape copper(const db::ReadView& v, db::EntityId step, Regions& cache, const Geometry& q) {
    auto id = v.layer_id(q.layer());
    auto l = v.find<db::LayerDefinition>(id);
    auto definition = v.find<db::StepDefinition>(step);
    const auto& missing = definition->incomplete_layers;
    require(std::find(missing.begin(), missing.end(), q.layer()) == missing.end(),
            "INCOMPLETE_INPUT", "Layer import is incomplete");
    using Type = db::LayerType;
    require(l && l->valid && (!l->header.definition_id.valid() || l->header.definition_id == step) &&
            (l->matrix_type == Type::Signal || l->matrix_type == Type::PowerGround ||
                  l->matrix_type == Type::Mixed), "INVALID_ARGUMENT", "Expected a unique copper layer");
    std::set<db::EntityRef> requested;
    for (const auto& text : q.object_ids()) requested.insert(parseObject(q.context_id(), text));
    const bool filter = !requested.empty();
    require(!filter || q.net().empty(), "INVALID_ARGUMENT", "Choose either a net or objects");
    if (!q.net().empty()) {
        const db::NetIntent* found = nullptr;
        if (auto nets = v.by_type(db::EntityType::NetIntent)) {
            for (auto netId : *nets) {
                auto n = v.find<db::NetIntent>(netId);
                if (n->header.definition_id != step || n->net_name != q.net()) continue;
                require(!found, "AMBIGUOUS_TARGET", "Duplicate net");
                found = n;
            }
        }
        require(found, "OBJECT_NOT_FOUND", "Unknown net");
        require(found->complete, "INCOMPLETE_INPUT", "Incomplete net");
    }
    bool negative = l->polarity == db::Polarity::Negative;
    require(!negative || (!filter && q.net().empty()), "UNSUPPORTED_SCOPE", "Cannot attribute negative film by net or object");
    dfm::Job job;
    Shape result;
    if (filter && cache.cachedLayer != id) {
        auto selected = dfm::resolve(v, step, id, job, [&](auto ref) {
            return requested.count(ref) != 0;
        });
        require(selected.issue.empty(), "INCOMPLETE_INPUT", selected.issue);
        require(selected.objects.size() == requested.size(), "OBJECT_NOT_FOUND", "Expected exposed objects in this layer and context");
        for (const auto& o : selected.objects) result += o.shape;
    } else if (cache.cachedLayer != id) {
        auto m = dfm::resolve(v, step, id, job);
        require(m.issue.empty() && !m.unresolvedText, "INCOMPLETE_INPUT", m.issue);
        cache.material = std::move(m);
        cache.objectIndex.clear();
        cache.cachedLayer = id;
    }
    if (filter && cache.cachedLayer == id) {
        if (cache.objectIndex.empty()) {
            cache.objectIndex.reserve(cache.material.objects.size());
            for (size_t i = 0; i < cache.material.objects.size(); ++i)
                cache.objectIndex.emplace(cache.material.objects[i].evidence.ref, i);
        }
        for (const auto& key : requested) {
            auto it = cache.objectIndex.find(key);
            require(it != cache.objectIndex.end(), "OBJECT_NOT_FOUND", "Expected exposed objects in this layer and context");
            result += cache.material.objects[it->second].shape;
        }
    } else if (!filter) for (const auto& o : cache.material.objects) {
        auto ref = o.evidence.ref;
        if (!q.net().empty()) {
            if (o.net != q.net()) continue;
            require(!v.net_conflict(ref), "INCOMPLETE_INPUT", "Conflicting net assignment");
        }
        result += o.shape;
    }
    if (negative) result = dfm::profile(v, step, job) - result;
    if (q.subtract_drills()) {
        Shape holes;
        if (auto ids = v.drills_of(step)) for (auto drillId : *ids) {
            auto d = *v.find<db::Drill>(drillId);
            // The clearance rule checks unplated holes only. Use its span test for both kinds.
            d.plating = db::Plating::Unplated;
            if (dfm::drillApplies(d, *definition, *l, false))
                holes += dfm::hole(d);
        }
        result -= holes;
    }
    return result;
}

void clearance(const Shape& a, const Shape& b, Distance& out) {
    require(!a.empty() && !b.empty(), "EMPTY_REGION", "Need two nonempty regions");
    dfm::Measurement best;
    if (a.bbox().touches(b.bbox())) {
        auto common = a & b;
        if (!common.empty()) {
            best.value = 0;
            best.a = best.b = ::db::DPoint(*common.begin()->begin_hull());
        }
    }
    if (best.value > 0) {
        dfm::BoundaryIndex index(b, dfm::Job{});
        for (auto p = a.begin(); !p.at_end() && best.value > 0; ++p) {
            for (auto e = p->begin_edge(); !e.at_end() && best.value > 0; ++e) {
                auto box = (*e).bbox();
                index.tree.queryIf([&](const db::Box& node) {
                    return double(box.left()) - node.right() < best.value &&
                           double(node.left()) - box.right() < best.value &&
                           double(box.bottom()) - node.top() < best.value &&
                           double(node.bottom()) - box.top() < best.value;
                }, [&](size_t i) {
                    auto d = dfm::measurePair(*e, index.edges[i], dfm::IntersectionMode::Continuous);
                    if (d.value < best.value) best = d;
                });
            }
        }
    }
    writeDistance(best, out);
}

void polygons(const Shape& shape, unsigned offset, GeometryResult& out) {
    size_t vertices = 0;
    auto ring = [&](auto first, auto last, Ring* r) {
        for (; first != last; ++first) {
            require(++vertices < 5000000, "LIMIT_EXCEEDED", "Polygon too large");
            r->add_xy_dbu((*first).x());
            r->add_xy_dbu((*first).y());
        }
    };
    unsigned i = 0;
    for (auto p = shape.begin(); !p.at_end(); ++p, ++i) {
        if (i < offset) continue;
        if (vertices >= 65536 || i - offset >= 256) {
            out.set_next_offset(i);
            break;
        }
        auto poly = out.add_polygons();
        ring(p->begin_hull(), p->end_hull(), poly->mutable_hull());
        for (unsigned h = 0; h < p->holes(); ++h)
            ring(p->begin_hole(h), p->end_hole(h), poly->add_holes());
    }
}
} // namespace

void Service::geometry(const Geometry& q, GeometryResult& out) {
    auto view = snapshot(q.context_id());
    if (!regions_) regions_ = std::make_shared<Regions>();
    auto& items = regions_->items;
    // Reads and release remain available at capacity. Reject new shapes before resolving copper.
    if (q.op() != Geometry::RELEASE && q.op() != Geometry::POLYGONS && q.op() != Geometry::DISTANCE)
        require(items.size() < 128, "LIMIT_EXCEEDED", "Release unused regions");
    auto get = [&](const std::string& id) -> const Regions::Item& {
        auto it = items.find(id);
        require(it != items.end(), "REGION_EXPIRED", "Unknown or released region");
        return it->second;
    };
    std::string layer;
    Shape result;
    if (q.op() == Geometry::COPPER) {
        layer = q.layer();
        try {
            result = copper(view, step_, *regions_, q);
        } catch (const std::runtime_error& ex) {
            throw Failure{"INCOMPLETE_INPUT", ex.what()};
        }
    } else if (q.op() == Geometry::BOX) {
        require(q.box_mm_size() == 4, "INVALID_ARGUMENT", "Expected four coordinates");
        auto x = coord(q.box_mm(0)), y = coord(q.box_mm(1)), u = coord(q.box_mm(2)), v = coord(q.box_mm(3));
        require(x < u && y < v, "INVALID_ARGUMENT", "Box must have positive area on grid");
        result = Shape(db::Box(x, y, u, v));
    } else {
        const auto& a = get(q.a());
        layer = a.layer;
        if (q.op() == Geometry::RELEASE) {
            items.erase(q.a());
            return;
        }
        if (q.op() == Geometry::POLYGONS) return polygons(a.shape, q.offset(), out);
        if (q.op() == Geometry::OFFSET) {
            auto delta = coord(q.delta_mm());
            auto box = a.shape.bbox();
            require(box.empty() || std::max({std::abs(double(box.left())), std::abs(double(box.right())),
                    std::abs(double(box.bottom())), std::abs(double(box.top()))}) + 2.0 * std::abs(delta) < db::kCoordMax,
                    "INVALID_ARGUMENT", "Offset may exceed coordinate range");
            result = a.shape.sized(delta);
        } else {
            const auto& b = get(q.b());
            if (layer.empty()) layer = b.layer;
            require(b.layer.empty() || layer == b.layer, "UNSUPPORTED_SCOPE", "Different copper layers");
            switch (q.op()) {
            case Geometry::UNION: result = a.shape | b.shape; break;
            case Geometry::INTERSECTION: result = a.shape & b.shape; break;
            case Geometry::DIFFERENCE: result = a.shape - b.shape; break;
            case Geometry::XOR: result = a.shape ^ b.shape; break;
            case Geometry::DISTANCE: return clearance(a.shape, b.shape, *out.mutable_distance());
            default: throw Failure{"INVALID_ARGUMENT", "Unknown geometry operation"};
            }
        }
    }
    result.merge();
    double area2 = 0;
    unsigned count = 0;
    for (auto p = result.begin(); !p.at_end(); ++p) {
        area2 += double(p->area2());
        ++count;
    }
    out.set_handle(db::DocSessionId::generate().to_string());
    out.set_layer(layer);
    out.set_count(count);
    out.set_area_mm2(area2 * db::kQ_MM * db::kQ_MM / 2);
    items.emplace(out.handle(), Regions::Item{layer, std::move(result)});
}
} // namespace easydrc::ipc

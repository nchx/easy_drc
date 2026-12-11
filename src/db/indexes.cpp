#include "state.hpp"
#include "feature_bounds.hpp"

#include <algorithm>
#include <set>
#include <unordered_set>

namespace easydrc::db {
namespace {

void feature_index(Indexes& idx, EntityType type, const FeatureHeader& header, const Box& bbox) {
    const EntityRef ref{type, header.id};
    if (!header.layer.empty())
        idx.layers.add(header.layer, ref);
    if (header.net)
        idx.nets.add(*header.net, ref);
    idx.spatial.add(ref, bbox);
}

void entity_index(Indexes& idx, EntityType type, const EntityHeader& header, const Box& bbox) {
    if (!bbox.empty())
        idx.spatial.add(EntityRef{type, header.id}, bbox);
}

struct Indexer {
    Indexes& idx;
    const Store& store;

    void operator()(const LineStroke& v) const {
        feature_index(idx, EntityType::LineStroke, v.header, line_bounds(v, store.find<SymbolDefinition>(v.symbol_id)));
    }
    void operator()(const ArcStroke& v) const {
        feature_index(idx, EntityType::ArcStroke, v.header, stroke_bounds(v.arc.bbox(), v.width_mm));
    }
    void operator()(const Flash& v) const {
        feature_index(idx, EntityType::Flash, v.header, flash_bounds(v, store.find<SymbolDefinition>(v.symbol_id)));
    }
    void operator()(const Surface& v) const {
        feature_index(idx, EntityType::Surface, v.header, v.bbox());
    }
    void operator()(const TextGraphic& v) const {
        feature_index(idx, EntityType::TextGraphic, v.header, Box(v.location, v.location));
    }
    void operator()(const Drill& v) const {
        entity_index(idx, EntityType::Drill, v.header, Box(v.location, v.location));
    }
    void operator()(const Component& v) const {
        entity_index(idx, EntityType::Component, v.header, Box(v.location, v.location));
    }
    void operator()(const Pin& v) const {
        entity_index(idx, EntityType::Pin, v.header, Box(v.location, v.location));
        const auto* component = store.find<Component>(v.component_id);
        if (component && component->header.definition_id == v.header.definition_id)
            idx.component_pins[v.component_id].push_back(v.header.id);
    }
    void operator()(const SpatialConstraint& v) const {
        entity_index(idx, EntityType::SpatialConstraint, v.header, v.region.box());
    }
    void operator()(const StepDefinition& v) const {
        entity_index(idx, EntityType::StepDefinition, v.header, v.profile_bbox);
    }
    void operator()(const LayerDefinition& v) const {
        entity_index(idx, EntityType::LayerDefinition, v.header, Box{});
    }
    void operator()(const SymbolDefinition& v) const {
        entity_index(idx, EntityType::SymbolDefinition, v.header, v.outline.box());
    }
    void operator()(const FootprintDefinition& v) const {
        entity_index(idx, EntityType::FootprintDefinition, v.header, Box{});
    }
    void operator()(const ModelAsset& v) const {
        entity_index(idx, EntityType::ModelAsset, v.header, Box{});
    }
    void operator()(const ModelBinding& v) const {
        entity_index(idx, EntityType::ModelBinding, v.header, Box{});
    }
    void operator()(const StepInstance& v) const {
        if (!v.header.definition_id.valid())
            return;
        idx.step_instances[v.header.definition_id].push_back(v.header.id);
        if (v.step_definition_id.valid())
            idx.instance_step[v.header.id] = v.step_definition_id;
        entity_index(idx, EntityType::StepInstance, v.header, Box{});
    }
    void operator()(const NetIntent& v) const {
        if (!v.net_name.empty())
            idx.nets.add(v.net_name, EntityRef{EntityType::NetIntent, v.header.id});
        std::unordered_set<EntityRef> seen;
        for (const auto& member : v.members) {
            EntityType type = member.object_type;
            if (type == EntityType::Unknown) {
                const auto found = store.find_any(member.object_id);
                if (!found)
                    continue;
                type = found->first;
            }
            const EntityRef ref{type, member.object_id};
            if (member.conflict)
                idx.net_conflicts.insert(ref);
            if (!seen.insert(ref).second)
                continue;
            idx.net_objects[v.header.id].push_back(ref);
            idx.object_nets[ref].push_back(EntityRef{EntityType::NetIntent, v.header.id});
        }
    }
};

template <class T>
void record_type(Indexes& idx, const T& v) {
    idx.types[entity_type_of<T>::value].push_back(v.header.id);
}

} // namespace

std::shared_ptr<const Indexes> build_indexes(const Store& store) {
    auto idx = std::make_shared<Indexes>();
    Indexer indexer{*idx, store};
    store.for_each([&](EntityPayloadRef ref) {
        std::visit([&](const auto& wrapped) {
            const auto& v = wrapped.get();
            record_type(*idx, v);
            indexer(v);
        },
                   ref);
    });

    // 器件 → 网络：由引脚所属网络意图汇总。
    for (const auto& [component, pins] : idx->component_pins) {
        std::set<EntityRef> nets;
        for (const auto& pin : pins) {
            const auto& pin_nets = idx->nets_for_object(EntityRef{EntityType::Pin, pin});
            nets.insert(pin_nets.begin(), pin_nets.end());
        }
        if (!nets.empty())
            idx->object_nets[EntityRef{EntityType::Component, component}].assign(nets.begin(), nets.end());
    }

    // Step 实例按绘制顺序排序。
    for (auto& [parent, instances] : idx->step_instances) {
        (void)parent;
        std::stable_sort(instances.begin(), instances.end(), [&](EntityId a, EntityId b) {
            const auto* ia = store.find<StepInstance>(a);
            const auto* ib = store.find<StepInstance>(b);
            if (!ia || !ib)
                return a < b;
            return ia->order < ib->order;
        });
    }

    // 根 Step：没有被任何实例引用的 StepDefinition。多个候选时按名称取首个。
    if (const auto* steps = idx->by_type(EntityType::StepDefinition)) {
        std::unordered_set<EntityId> referenced;
        for (const auto& [instance, step] : idx->instance_step) {
            (void)instance;
            referenced.insert(step);
        }
        std::vector<EntityId> roots;
        for (const auto& id : *steps)
            if (!referenced.count(id))
                roots.push_back(id);
        if (roots.empty())
            roots = *steps;
        std::stable_sort(roots.begin(), roots.end(), [&](EntityId a, EntityId b) {
            const auto* sa = store.find<StepDefinition>(a);
            const auto* sb = store.find<StepDefinition>(b);
            return sa && sb ? sa->name < sb->name : a < b;
        });
        if (!roots.empty())
            idx->root_step = roots.front();
    }
    return idx;
}

} // namespace easydrc::db

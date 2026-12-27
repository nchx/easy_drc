#include "state.hpp"
#include "feature_bounds.hpp"

#include <algorithm>
#include <set>
#include <unordered_set>

namespace easydrc::db {
namespace {

void feature_index(Indexes& idx, EntityType type, const FeatureHeader& header) {
    const EntityRef ref{type, header.id};
    if (!header.layer.empty()) {
        idx.layers.add(header.layer, ref);
        idx.step_layers.add({header.definition_id, header.layer}, ref);
    }
    if (header.layer_id.valid())
        idx.step_layer_ids.add({header.definition_id, header.layer_id}, ref);
    idx.max_draw_order = std::max(idx.max_draw_order, header.draw_order);
    if (header.net)
        idx.nets.add(*header.net, ref);
}

struct Indexer {
    Indexes& idx;
    const Store& store;

    template <class T>
    void operator()(const T& v) const {
        if constexpr (std::is_base_of_v<FeatureHeader, decltype(v.header)>) {
            constexpr auto type = entity_type_of<T>::value;
            if constexpr (std::is_same_v<T, LineStroke> || std::is_same_v<T, ArcStroke> || std::is_same_v<T, Flash>)
                if (v.symbol_id.valid())
                    idx.symbol_users.add(v.symbol_id, {type, v.header.id});
            if constexpr (std::is_same_v<T, Surface>)
                if (v.role == SurfaceRole::BoardProfile)
                    idx.step_profiles.add(v.header.definition_id, v.header.id);
            feature_index(idx, type, v.header);
        }
    }
    void operator()(const Drill& v) const {
        idx.step_drills.add(v.header.definition_id, v.header.id);
    }
    void operator()(const Component& v) const {
        if (v.layer_id.valid())
            idx.layer_components.add({v.header.definition_id, v.layer_id}, v.header.id);
        if (v.footprint_id.valid())
            idx.footprint_users.add(v.footprint_id, v.header.id);
    }
    void operator()(const Pin& v) const {
        const auto* component = store.find<Component>(v.component_id);
        if (component && component->header.definition_id == v.header.definition_id)
            idx.component_pins[v.component_id].push_back(v.header.id);
    }
    void operator()(const LayerDefinition& v) const {
        idx.layer_names.add(v.name, v.header.id);
    }
    void operator()(const StepInstance& v) const {
        for (const auto& edit : v.edits) {
            if (!type_index(edit.target_type) || !edit.target.valid() ||
                edit.unit_x < 0 || edit.unit_y < 0 || uint32_t(edit.unit_x) >= v.nx || uint32_t(edit.unit_y) >= v.ny)
                throw std::invalid_argument("instance edit requires a typed target and a valid array cell");
            auto step = v.step_definition_id;
            for (const auto& cell : edit.descendants) {
                const auto* next = store.find<StepInstance>(cell.instance);
                if (!next || next->header.definition_id != step || cell.ix < 0 || cell.iy < 0 ||
                    uint32_t(cell.ix) >= next->nx || uint32_t(cell.iy) >= next->ny)
                    throw std::invalid_argument("invalid nested instance edit path");
                step = next->step_definition_id;
            }
            const auto target = store.copy_payload(edit.target, edit.target_type);
            if (!target || header_of(*target).definition_id != step)
                throw std::invalid_argument("instance edit target outside its step");
            idx.instance_edit_targets.insert({edit.target_type, edit.target});
        }
        if (!v.header.definition_id.valid())
            return;
        idx.step_instances[v.header.definition_id].push_back(v.header.id);
        if (v.step_definition_id.valid())
            idx.instance_step[v.header.id] = v.step_definition_id;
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
    idx.types.add(entity_type_of<T>::value, v.header.id);
}

void finish_connectivity(Indexes& idx) {
    // 器件 → 网络：由引脚所属网络意图汇总。
    for (const auto& [component, pins] : idx.component_pins) {
        std::set<EntityRef> nets;
        for (const auto& pin : pins) {
            const auto& pin_nets = idx.nets_for_object(EntityRef{EntityType::Pin, pin});
            nets.insert(pin_nets.begin(), pin_nets.end());
        }
        if (!nets.empty())
            idx.object_nets[EntityRef{EntityType::Component, component}].assign(nets.begin(), nets.end());
    }

}

void finish_steps(Indexes& idx, const Store& store) {
    // Step 实例按绘制顺序排序。
    for (auto& [parent, instances] : idx.step_instances) {
        (void)parent;
        std::stable_sort(instances.begin(), instances.end(), [&](EntityId a, EntityId b) {
            const auto* ia = store.find<StepInstance>(a);
            const auto* ib = store.find<StepInstance>(b);
            if (!ia || !ib)
                return a < b;
            return ia->order < ib->order;
        });
    }

    std::set<EntityId> active, visited;
    std::function<void(EntityId)> check_steps = [&](EntityId step) {
        if (visited.count(step))
            return;
        if (!active.insert(step).second)
            throw std::invalid_argument("recursive step reference");
        if (const auto* instances = idx.instances_of(step))
            for (auto instance : *instances)
                if (const auto child = idx.instance_step.find(instance); child != idx.instance_step.end())
                    check_steps(child->second);
        active.erase(step);
        visited.insert(step);
    };
    for (const auto& [step, instances] : idx.step_instances)
        check_steps(step);

    // 根 Step：没有被任何实例引用的 StepDefinition。多个候选时按名称取首个。
    if (const auto* steps = idx.by_type(EntityType::StepDefinition)) {
        std::unordered_set<EntityId> referenced;
        for (const auto& [instance, step] : idx.instance_step) {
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
            idx.root_step = roots.front();
    }
}

} // namespace

std::shared_ptr<Indexes> build_indexes(const Store& store) {
    auto idx = std::make_shared<Indexes>();
    Indexer indexer{*idx, store};
    store.for_each([&](EntityPayloadRef ref) {
        std::visit([&](const auto& wrapped) {
            const auto& v = wrapped.get();
            record_type(*idx, v);
            const auto box = entity_bounds(v, store);
            if (!box.empty())
                idx->spatial.add({entity_type_of<std::decay_t<decltype(v)>>::value, v.header.id}, box);
            indexer(v);
        },
                   ref);
    });

    finish_connectivity(*idx);
    finish_steps(*idx, store);
    return idx;
}

void build_connectivity(Indexes& idx, const Store& store) {
    Indexer indexer{idx, store};
    for (auto type : {EntityType::Component, EntityType::Pin, EntityType::NetIntent})
        store.pool(type).for_each_ref([&](EntityPayloadRef payload) {
            std::visit([&](auto value) { indexer(value.get()); }, payload);
        });
    finish_connectivity(idx);
}

void build_step_hierarchy(Indexes& idx, const Store& store) {
    Indexer indexer{idx, store};
    store.pool(EntityType::StepInstance).for_each_ref([&](EntityPayloadRef payload) {
        indexer(std::get<std::reference_wrapper<const StepInstance>>(payload).get());
    });
    store.pool(EntityType::StepDefinition).for_each_ref([&](EntityPayloadRef payload) {
        const auto& step = std::get<std::reference_wrapper<const StepDefinition>>(payload).get();
        idx.types.add(EntityType::StepDefinition, step.header.id);
    });
    finish_steps(idx, store);
}

void replace_connectivity(Indexes& current, Indexes& prepared) noexcept {
    current.net_objects.swap(prepared.net_objects);
    current.object_nets.swap(prepared.object_nets);
    current.component_pins.swap(prepared.component_pins);
    std::swap(current.layer_components, prepared.layer_components);
    std::swap(current.footprint_users, prepared.footprint_users);
    current.net_conflicts.swap(prepared.net_conflicts);
}

void replace_step_hierarchy(Indexes& current, Indexes& prepared) noexcept {
    current.step_instances.swap(prepared.step_instances);
    current.instance_step.swap(prepared.instance_step);
    current.instance_edit_targets.swap(prepared.instance_edit_targets);
    current.root_step = prepared.root_step;
}

} // namespace easydrc::db

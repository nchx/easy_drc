// ============================================================================
// easydrc/db/indexes.hpp — 关系索引与空间候选索引（技术方案 §5）
//
// 索引在文档写锁下随事务更新。
// 同一槽号可在不同池中出现，因此索引项必须是 EntityRef（类型 + ID）。
// 空间索引只返回保守 bbox 候选，精确判定由几何层完成。
// ============================================================================
#ifndef EASYDRC_DB_INDEXES_HPP
#define EASYDRC_DB_INDEXES_HPP

#include "entities.hpp"
#include "identity.hpp"
#include "geometry_types.hpp"

#include <cmath>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace easydrc::db {

// Dense query result with O(1) membership removal.
template <class Key, class Value = EntityRef>
class RelationIndex {
    struct Bucket {
        std::vector<Value> values;
        std::unordered_map<Value, size_t> positions;
    };

  public:
    bool add(const Key& key, const Value& value) {
        auto& bucket = map_[key];
        const auto [pos, added] = bucket.positions.emplace(value, bucket.values.size());
        if (!added)
            return false;
        try {
            bucket.values.push_back(value);
        } catch (...) {
            bucket.positions.erase(pos);
            throw;
        }
        return true;
    }

    void remove(const Key& key, const Value& value) noexcept {
        const auto found = map_.find(key);
        if (found == map_.end())
            return;
        auto& bucket = found->second;
        const auto pos = bucket.positions.find(value);
        if (pos == bucket.positions.end())
            return;
        const auto index = pos->second;
        bucket.positions.erase(pos);
        if (index + 1 != bucket.values.size()) {
            bucket.values[index] = bucket.values.back();
            bucket.positions.find(bucket.values[index])->second = index;
        }
        bucket.values.pop_back();
        if (bucket.values.empty())
            map_.erase(found);
    }

    const std::vector<Value>* find(const Key& key) const {
        const auto it = map_.find(key);
        return it == map_.end() || it->second.values.empty() ? nullptr : &it->second.values;
    }

  private:
    std::map<Key, Bucket> map_;
};

// 分块 bbox 空间索引（定义空间/实例空间复用）
class BBoxSpatialIndex {
  public:
    using Cell = std::pair<int64_t, int64_t>;
    static constexpr Coord kCellSize = 1'000'000;
    static constexpr Cell largeCell{INT64_MAX, INT64_MAX};

    void add(const EntityRef& ref, const Box& bbox) {
        for (const auto& cell : membership(bbox))
            add(cell, ref);
    }
    bool add(const Cell& cell, const EntityRef& ref) {
        return (cell == largeCell ? large_ : grid_[cell]).insert(ref).second;
    }
    void remove(const Cell& cell, const EntityRef& ref) noexcept {
        if (cell == largeCell) {
            large_.erase(ref);
        } else if (auto it = grid_.find(cell); it != grid_.end()) {
            it->second.erase(ref);
            if (it->second.empty())
                grid_.erase(it);
        }
    }
    static std::vector<Cell> membership(const Box& box) {
        if (box.empty())
            return {};
        auto cells = cells_of(box);
        if (cells.empty())
            cells.push_back(largeCell);
        return cells;
    }
    std::vector<EntityRef> query(const Box& bbox) const {
        if (bbox.empty())
            return {};
        const auto cells = cells_of(bbox);
        // Most point picks touch one cell. Its entries are already sorted and unique.
        if (cells.size() == 1 && large_.empty()) {
            const auto it = grid_.find(cells.front());
            if (it == grid_.end()) return {};
            return {it->second.begin(), it->second.end()};
        }
        std::set<EntityRef> candidates = large_;
        if (cells.empty()) {
            for (const auto& cell : grid_)
                candidates.insert(cell.second.begin(), cell.second.end());
        }
        for (const auto& c : cells) {
            auto g = grid_.find(c);
            if (g != grid_.end())
                candidates.insert(g->second.begin(), g->second.end());
        }
        return {candidates.begin(), candidates.end()};
    }

  private:
    std::map<Cell, std::set<EntityRef>> grid_;
    std::set<EntityRef> large_;

    static Cell cell_of(int64_t x, int64_t y) {
        return {static_cast<int64_t>(std::floor(static_cast<double>(x) / kCellSize)),
                static_cast<int64_t>(std::floor(static_cast<double>(y) / kCellSize))};
    }
    static std::vector<Cell> cells_of(const Box& b) {
        std::vector<Cell> out;
        if (b.empty())
            return out;
        const auto lo = cell_of(b.left(), b.bottom()), hi = cell_of(b.right(), b.top());
        if ((hi.first - lo.first + 1) * (hi.second - lo.second + 1) > 4096)
            return out;
        for (auto x = lo.first; x <= hi.first; ++x)
            for (auto y = lo.second; y <= hi.second; ++y)
                out.emplace_back(x, y);
        return out;
    }
};

// 单修订的全部派生索引。
struct Indexes {
    using StepLayer = std::pair<EntityId, std::string>;
    RelationIndex<EntityType, EntityId> types;
    RelationIndex<std::string> layers;
    RelationIndex<StepLayer> step_layers;
    RelationIndex<std::pair<EntityId, LayerId>> step_layer_ids;
    // Component projections are never manufacturing features.
    RelationIndex<std::pair<EntityId, LayerId>, EntityId> layer_components;
    RelationIndex<EntityId, EntityId> footprint_users;
    RelationIndex<std::string, LayerId> layer_names;
    DrawOrder max_draw_order = -1;
    RelationIndex<std::string> nets;
    RelationIndex<EntityId> symbol_users;
    RelationIndex<EntityId, EntityId> step_profiles, step_drills;
    BBoxSpatialIndex spatial;
    using IdRelations = std::unordered_map<EntityId, std::vector<EntityRef>>;
    using RefRelations = std::unordered_map<EntityRef, std::vector<EntityRef>>;
    IdRelations net_objects;   // NetIntent ID → members
    RefRelations object_nets;  // 类型化对象 → Nets（同槽跨池不混淆）
    std::unordered_map<EntityId, std::vector<EntityId>> component_pins; // 器件 → 引脚
    std::unordered_set<EntityRef> net_conflicts;

    // Step 层次：父 Step → 有序子实例；实例 → 子 Step。
    std::unordered_map<EntityId, std::vector<EntityId>> step_instances;
    std::unordered_map<EntityId, EntityId> instance_step;
    std::unordered_set<EntityRef> instance_edit_targets;
    EntityId root_step;

    const std::vector<EntityId>* by_type(EntityType type) const {
        return types.find(type);
    }
    const std::vector<EntityRef>& objects_for_net(const EntityId& net) const {
        return related(net_objects, net);
    }
    const std::vector<EntityRef>& nets_for_object(const EntityRef& object) const {
        static const std::vector<EntityRef> empty;
        const auto it = object_nets.find(object);
        return it == object_nets.end() ? empty : it->second;
    }
    const std::vector<EntityId>& pins_for_component(const EntityId& component) const {
        static const std::vector<EntityId> empty;
        auto it = component_pins.find(component);
        return it == component_pins.end() ? empty : it->second;
    }
    const std::vector<EntityId>* instances_of(const EntityId& step) const {
        auto it = step_instances.find(step);
        return it == step_instances.end() ? nullptr : &it->second;
    }

    static const std::vector<EntityRef>& related(const IdRelations& relations, const EntityId& id) {
        static const std::vector<EntityRef> empty;
        const auto it = relations.find(id);
        return it == relations.end() ? empty : it->second;
    }
};

} // namespace easydrc::db

#endif // EASYDRC_DB_INDEXES_HPP

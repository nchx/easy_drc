// ============================================================================
// easydrc/db/indexes.hpp — 关系索引与空间候选索引（技术方案 §5）
//
// 索引是修订的派生数据：DocumentState 持有不可变快照，提交时重建/替换。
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

// 关系索引（层/网络/符号/孔 → EntityRef）
class RelationIndex {
  public:
    void add(const std::string& key, const EntityRef& ref) {
        map_[key].push_back(ref);
    }
    const std::vector<EntityRef>* find(const std::string& key) const {
        auto it = map_.find(key);
        return it == map_.end() ? nullptr : &it->second;
    }

  private:
    std::map<std::string, std::vector<EntityRef>> map_;
};

// 分块 bbox 空间索引（定义空间/实例空间复用）
class BBoxSpatialIndex {
  public:
    static constexpr Coord kCellSize = 1'000'000; // 100 mm / cell

    void add(const EntityRef& ref, const Box& bbox) {
        if (bbox.empty())
            return;
        const auto cells = cells_of(bbox);
        if (cells.empty())
            large_.insert(ref);
        for (const auto& c : cells)
            grid_[c].insert(ref);
    }
    std::vector<EntityRef> query(const Box& bbox) const {
        if (bbox.empty())
            return {};
        std::set<EntityRef> candidates = large_;
        const auto cells = cells_of(bbox);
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
    using Cell = std::pair<int64_t, int64_t>;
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
    std::map<EntityType, std::vector<EntityId>> types;
    RelationIndex layers;
    RelationIndex nets;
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
    EntityId root_step;

    const std::vector<EntityId>* by_type(EntityType type) const {
        auto it = types.find(type);
        return it == types.end() ? nullptr : &it->second;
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

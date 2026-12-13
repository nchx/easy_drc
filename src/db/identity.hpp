// ============================================================================
// easydrc/db/identity.hpp — 身份与引用（技术方案 §3）
//
// 文档内身份为 64 位类型化 Id<T>{slot32, generation32}：
//   - slot      ：池内逻辑槽号，0 永久保留为空值；
//   - generation：槽复用计数，旧 ID 在槽复用后永久失效。
// 不同池可以拥有相同槽号，解析时必须同时匹配文档会话与类型标签。
//
// 定义/实例分离：
//   - StepDefinition 与 ODB++ Step 重复实例（StepInstance）
//   - OccurrenceRef = 根 Step + 逐级实例及阵列单元 + 局部 EntityRef
// ============================================================================
#ifndef EASYDRC_DB_IDENTITY_HPP
#define EASYDRC_DB_IDENTITY_HPP

#include <cstdint>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

namespace easydrc::db {

// ── 文档会话身份（每次打开文档重新生成）───────────────────────────────
struct DocSessionId {
    uint64_t high = 0;
    uint64_t low = 0;

    static DocSessionId generate(); // 随机 128 位，实现见 identity.cpp
    bool valid() const {
        return high != 0 || low != 0;
    }
    std::string to_string() const; // 32 位小写十六进制

    bool operator==(const DocSessionId& o) const {
        return high == o.high && low == o.low;
    }
    bool operator!=(const DocSessionId& o) const {
        return !(*this == o);
    }
    bool operator<(const DocSessionId& o) const {
        return std::tie(high, low) < std::tie(o.high, o.low);
    }
};

// ── EntityId（64 位：slot32 + generation32）─────────────────────────────
class EntityId {
  public:
    uint32_t slot = 0;       // 0 = 空值（永久保留）
    uint32_t generation = 0; // 槽复用计数；首次分配从 1 起

    EntityId() = default;
    EntityId(uint32_t slot_, uint32_t generation_) : slot(slot_), generation(generation_) {
    }

    bool valid() const {
        return slot != 0;
    }

    // 规范化字符串："<slot>.<generation>"（十进制，便于诊断）。
    std::string to_string() const;

    bool operator==(const EntityId& o) const {
        return slot == o.slot && generation == o.generation;
    }
    bool operator!=(const EntityId& o) const {
        return !(*this == o);
    }
    bool operator<(const EntityId& o) const {
        return std::tie(slot, generation) < std::tie(o.slot, o.generation);
    }
};

// ── 实体类型标签（与载荷变体一一对应）──────────────────────────────────
enum class EntityType {
    StepDefinition,
    LayerDefinition,
    SymbolDefinition,
    FootprintDefinition,
    LineStroke,
    ArcStroke,
    Flash,
    Surface,
    TextGraphic,
    Drill,
    Component,
    Pin,
    NetIntent,
    SpatialConstraint,
    ModelAsset,
    ModelBinding,
    StepInstance,
    Unknown,
};

inline const char* to_string(EntityType t) {
    switch (t) {
    case EntityType::StepDefinition:
        return "step_definition";
    case EntityType::LayerDefinition:
        return "layer_definition";
    case EntityType::SymbolDefinition:
        return "symbol_definition";
    case EntityType::FootprintDefinition:
        return "footprint_definition";
    case EntityType::LineStroke:
        return "line_stroke";
    case EntityType::ArcStroke:
        return "arc_stroke";
    case EntityType::Flash:
        return "flash";
    case EntityType::Surface:
        return "surface";
    case EntityType::TextGraphic:
        return "text_graphic";
    case EntityType::Drill:
        return "drill";
    case EntityType::Component:
        return "component";
    case EntityType::Pin:
        return "pin";
    case EntityType::NetIntent:
        return "net_intent";
    case EntityType::SpatialConstraint:
        return "spatial_constraint";
    case EntityType::ModelAsset:
        return "model_asset";
    case EntityType::ModelBinding:
        return "model_binding";
    case EntityType::StepInstance:
        return "step_instance";
    case EntityType::Unknown:
        return "unknown";
    }
    return "unknown";
}

// ── 类型化实体引用（同一槽号可在不同池中出现，索引必须携带类型）────────
struct EntityRef {
    EntityType type = EntityType::Unknown;
    EntityId id;

    bool valid() const {
        return id.valid() && type != EntityType::Unknown;
    }
    bool operator==(const EntityRef& o) const {
        return type == o.type && id == o.id;
    }
    bool operator!=(const EntityRef& o) const {
        return !(*this == o);
    }
    bool operator<(const EntityRef& o) const {
        return std::tie(type, id) < std::tie(o.type, o.id);
    }
};

struct PlacementRef {
    EntityId instance;
    int ix = 0;
    int iy = 0;

    bool operator==(const PlacementRef& other) const {
        return instance == other.instance && ix == other.ix && iy == other.iy;
    }
    bool operator<(const PlacementRef& other) const {
        return std::tie(instance, ix, iy) < std::tie(other.instance, other.ix, other.iy);
    }
};

struct OccurrenceRef {
    EntityId root;                  // 根 StepDefinition
    std::vector<PlacementRef> path;  // 根到叶，每级包含阵列单元
    EntityRef local;

    bool operator==(const OccurrenceRef& o) const {
        return root == o.root && path == o.path && local == o.local;
    }
    bool operator<(const OccurrenceRef& o) const {
        return std::tie(root, path, local) < std::tie(o.root, o.path, o.local);
    }
};

} // namespace easydrc::db

// 特化 std::hash
namespace std {
template <>
struct hash<easydrc::db::EntityId> {
    size_t operator()(const easydrc::db::EntityId& id) const {
        return static_cast<size_t>((static_cast<uint64_t>(id.slot) * 0x9E3779B97F4A7C15ull) ^ id.generation);
    }
};
template <>
struct hash<easydrc::db::DocSessionId> {
    size_t operator()(const easydrc::db::DocSessionId& id) const {
        return static_cast<size_t>(id.high ^ (id.low * 0x9E3779B97F4A7C15ull));
    }
};
template <>
struct hash<easydrc::db::EntityRef> {
    size_t operator()(const easydrc::db::EntityRef& ref) const {
        return std::hash<easydrc::db::EntityId>{}(ref.id) * 131 + static_cast<size_t>(ref.type);
    }
};
} // namespace std

#endif // EASYDRC_DB_IDENTITY_HPP

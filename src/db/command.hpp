// ============================================================================
// easydrc/db/command.hpp — 命令与变更集（技术方案 §4）
//
// Command → Preview → Validate → Commit → ChangeSet → Invalidate。
// ChangeSet 记录操作者、base/new 修订、增加/删除/修改、旧/新值（供撤销）。
// ============================================================================
#ifndef EASYDRC_DB_COMMAND_HPP
#define EASYDRC_DB_COMMAND_HPP

#include "entities.hpp"
#include "identity.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

namespace easydrc::db {

// 修订号（内部单调递增提交序列）
using RevisionId = uint64_t;

// 操作去重键（projectId, principal, clientIdentity, operationId）
struct OperationKey {
    std::string project_id;
    std::string principal;
    std::string client_identity;
    std::string operation_id;

    bool operator<(const OperationKey& o) const {
        return std::tie(project_id, principal, client_identity, operation_id) <
               std::tie(o.project_id, o.principal, o.client_identity, o.operation_id);
    }
};

// 单条变更（正向 + 原值，供撤销）
struct ChangeEntry {
    enum class Op {
        Insert,
        Delete,
        Modify
    };
    Op op = Op::Insert;
    EntityId id;
    EntityType type = EntityType::Unknown;
    // 旧值（Delete/Modify 时有效）与 新值（Insert/Modify 时有效）
    std::optional<EntityPayload> before;
    std::optional<EntityPayload> after;
    // 影响范围（旧/新 bbox 并集 + 规则 halo 由事务层计算；此处记录原始 bbox）
    // 默认使用“空”哨兵 {1,1,0,0}，避免把原点处实体误判为未设置。
    Box old_bbox{};
    Box new_bbox{};
};

// 变更集
struct ChangeSet {
    RevisionId base_revision = 0;
    RevisionId new_revision = 0;
    OperationKey op_key;
    std::string operator_id;
    std::vector<ChangeEntry> entries;

    // 受影响层/网络/定义（供失效）
    std::vector<std::string> affected_layers;
    std::vector<std::string> affected_nets;
    std::vector<EntityId> affected_definitions;
    struct DependentGeometry {
        EntityRef ref;
        EntityId step;
        LayerId layer;
        Box old_bbox, new_bbox;
    };
    std::vector<DependentGeometry> dependent_geometry;
    std::shared_ptr<const SourceRecordStore> before_sources, after_sources;
};

enum class ChangeImpact : uint32_t {
    None = 0,
    Metadata = 1,
    Placement = 2,
    Geometry = 4,
    Network = 8,
    Board = 16,
    Layers = 32,
    Models = 64,
    Constraints = 128,
    All = 255
};
inline ChangeImpact operator|(ChangeImpact a, ChangeImpact b) {
    return ChangeImpact(uint32_t(a) | uint32_t(b));
}
inline bool has_impact(ChangeImpact value, ChangeImpact flag) {
    return (uint32_t(value) & uint32_t(flag)) != 0;
}

struct DocumentChanged {
    std::string document_id, session_id;
    RevisionId base_revision = 0, new_revision = 0;
    OperationKey operation;
    std::vector<EntityId> inserted, modified, removed, affected_definitions;
    std::vector<std::string> affected_layers, affected_nets;
    ChangeImpact impact = ChangeImpact::None;
    Box old_bbox, new_bbox;
    struct ObjectChange {
        ChangeEntry::Op op;
        EntityRef ref;
        ChangeImpact impact = ChangeImpact::None;
        struct Location {
            EntityId step;
            LayerId layer;
            Box bounds;
        };
        Location before, after;
    };
    std::vector<ObjectChange> objects;
    bool replaced = false;
};

// 命令结果（不只返回布尔值，返回具体提交版本）
struct CommitResult {
    bool ok = false;
    RevisionId revision = 0;
    std::string error; // 冲突/校验失败原因
    enum class Status {
        Committed,
        Conflict,
        Rejected,
        Cancelled
    } status = Status::Rejected;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_COMMAND_HPP

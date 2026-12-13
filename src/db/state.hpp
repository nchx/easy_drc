// ============================================================================
// easydrc/db/state.hpp — 修订状态快照（技术方案 §3/§4）
//
// DocumentState 由文档独占写入，读者在读锁作用域内借用。
// ============================================================================
#ifndef EASYDRC_DB_STATE_HPP
#define EASYDRC_DB_STATE_HPP

#include "command.hpp"
#include "indexes.hpp"
#include "source.hpp"
#include "store.hpp"

#include <memory>

namespace easydrc::db {

// 工程清单（manifest）；随修订快照固定。
struct ProjectManifest {
    int schema = 1;
    std::string product_model_name;
    Units units = Units::Unknown;
    std::string source_units;
    RevisionId root_revision = 0;
    Fingerprint source_fingerprint;
    std::vector<std::string> capabilities; // 必需能力
    EntityId root_step;                    // 显式根 Step（覆盖索引推断）
};

struct DocumentState {
    RevisionId revision = 1;
    std::shared_ptr<Store> store;
    std::shared_ptr<Indexes> indexes;
    std::shared_ptr<const SourceRecordStore> sources;
    ProjectManifest manifest;
    DrawOrder next_draw_order = 0;
    uint64_t fingerprint = 0;                     // 内容指纹（保存点）
};

// 导入和关系变更使用的全量构建路径。
std::shared_ptr<Indexes> build_indexes(const Store& store);
void build_connectivity(Indexes& idx, const Store& store);
void build_step_hierarchy(Indexes& idx, const Store& store);
void replace_connectivity(Indexes& current, Indexes& prepared) noexcept;
void replace_step_hierarchy(Indexes& current, Indexes& prepared) noexcept;

} // namespace easydrc::db

#endif // EASYDRC_DB_STATE_HPP

// ============================================================================
// easydrc/db/state.hpp — 修订状态快照（技术方案 §3/§4）
//
// DocumentState 是一个不可变修订根：实体池、派生索引、来源账本和内容指纹。
// 读者持有 shared_ptr<const DocumentState>，写者提交时构造新根并一次交换；
// 池内数据块按需复制，因此旧读者始终看到完整旧版。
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
    std::string units;
    RevisionId root_revision = 0;
    Fingerprint source_fingerprint;
    std::vector<std::string> capabilities; // 必需能力
    EntityId root_step;                    // 显式根 Step（覆盖索引推断）
};

struct DocumentState {
    RevisionId revision = 1;
    std::shared_ptr<Store> store;                 // 实际写入者持有可写副本
    std::shared_ptr<const Indexes> indexes;       // 与修订绑定的派生索引
    std::shared_ptr<const SourceRecordStore> sources;
    ProjectManifest manifest;
    uint64_t fingerprint = 0;                     // 内容指纹（保存点）
};

// 从 Store 全量构建索引（提交后重建；派生数据可按修订懒建）。
std::shared_ptr<const Indexes> build_indexes(const Store& store);

} // namespace easydrc::db

#endif // EASYDRC_DB_STATE_HPP

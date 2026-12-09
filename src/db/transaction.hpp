// ============================================================================
// easydrc/db/transaction.hpp — 提交、撤销/重做与修订状态（技术方案 §4）
//
// 写路径：校验身份/类型/版本 → 在私有副本上应用 → 重建派生索引 →
// 准备历史与事件 → 一次交换根。失败不推进修订，不广播事件。
// 删除的槽在撤销历史仍可能引用时保持 reserved，撤销可原位恢复身份。
// ============================================================================
#ifndef EASYDRC_DB_TRANSACTION_HPP
#define EASYDRC_DB_TRANSACTION_HPP

#include "command.hpp"
#include "content.hpp"
#include "state.hpp"

#include <functional>
#include <map>
#include <set>
#include <unordered_map>

namespace easydrc::db {

struct CommitRecord {
    RevisionId revision = 0;
    ChangeSet changes;
};

class TransactionStore {
  public:
    explicit TransactionStore(PoolConfig config = {});

    RevisionId current_revision() const {
        return current_->revision;
    }
    const std::shared_ptr<DocumentState>& state() const {
        return current_;
    }
    const Store& store() const {
        return *current_->store;
    }
    const ChangeSet& last_change() const {
        return last_;
    }
    uint64_t content_fingerprint() const {
        return current_->fingerprint;
    }
    bool was_committed(const OperationKey& key) const {
        return receipts_.count(key) != 0;
    }
    size_t history_size() const {
        return undo_.size();
    }
    size_t history_entries() const {
        size_t n = 0;
        for (const auto& r : undo_)
            n += r.changes.entries.size();
        for (const auto& r : redo_)
            n += r.changes.entries.size();
        return n;
    }

    // 导入完成后的根发布（一次性、原子）。发布后历史为空。
    CommitResult install(std::shared_ptr<Store> store,
                         std::shared_ptr<const SourceRecordStore> sources,
                         RevisionId revision = 1);
    // 显式建立保存点基线（清空历史与去重收据）。
    void establish_baseline();

    using Prepare = std::function<void(const DocumentState&, const ChangeSet&)>;
    CommitResult commit(RevisionId expected, const OperationKey& key, const std::string& actor,
                        std::vector<ChangeEntry> entries, Prepare prepare = {},
                        std::shared_ptr<const SourceRecordStore> before_sources = {},
                        std::shared_ptr<const SourceRecordStore> after_sources = {});
    CommitResult undo(const OperationKey& key, const std::string& actor, Prepare prepare = {});
    CommitResult redo(const OperationKey& key, const std::string& actor, Prepare prepare = {});

    // 仅供校验/预览：在私有副本上应用变更并返回候选修订根（不修改历史）。
    std::shared_ptr<DocumentState> overlay(const std::vector<ChangeEntry>& entries,
                                           RevisionId revision = 0) const;
    // 替换根（manifest 等非实体状态更新；调用方须持写锁并构造完整候选根）。
    void set_state(std::shared_ptr<DocumentState> state) {
        current_ = std::move(state);
    }

  private:
    enum class Mode {
        Edit,
        Undo,
        Redo
    };
    struct Receipt {
        std::string parameters;
        CommitResult result;
    };

    CommitResult apply(RevisionId expected, const OperationKey& key, const std::string& actor,
                       std::vector<ChangeEntry> entries, Prepare prepare, Mode mode,
                       std::shared_ptr<const SourceRecordStore> before_sources,
                       std::shared_ptr<const SourceRecordStore> after_sources);
    bool validate_and_fill(std::vector<ChangeEntry>& entries, std::string& error) const;
    static std::string parameters(RevisionId expected, const std::vector<ChangeEntry>& entries);
    struct Reservation {
        EntityType type = EntityType::Unknown;
    };
    // 依据“当前状态中缺失、但仍被历史引用”的实体重建槽保留集合。
    void sync_reservations(Store& store, const std::vector<const CommitRecord*>& records);

    std::shared_ptr<DocumentState> current_;
    std::vector<CommitRecord> undo_, redo_;
    std::map<OperationKey, Receipt> receipts_;
    std::unordered_map<EntityId, Reservation> reservations_;
    ChangeSet last_;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_TRANSACTION_HPP

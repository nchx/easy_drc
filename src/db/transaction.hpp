// ============================================================================
// easydrc/db/transaction.hpp — 提交、撤销/重做与修订状态（技术方案 §4）
//
// 写锁内暂存受影响行，原地更新，失败时逆序恢复。历史保留可恢复的槽。
// ============================================================================
#ifndef EASYDRC_DB_TRANSACTION_HPP
#define EASYDRC_DB_TRANSACTION_HPP

#include "command.hpp"
#include "content.hpp"
#include "state.hpp"

#include <functional>
#include <list>
#include <map>
#include <set>
#include <unordered_map>

namespace easydrc::db {

struct CommitRecord {
    RevisionId revision = 0;
    ChangeSet changes;
    size_t bytes = 0;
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
    uint64_t content_fingerprint() const {
        return current_->fingerprint;
    }
    bool was_committed(const OperationKey& key) const {
        return receipts_.count(key) != 0;
    }
    size_t history_bytes() const { return history_bytes_; }
    bool can_redo() const { return !redo_.empty(); }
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
    void install(std::shared_ptr<DocumentState> prepared) noexcept;
    // 显式建立保存点基线（清空历史与去重收据）。
    void establish_baseline();

    using Publish = std::function<void(const ChangeSet&)>;
    using Prepare = std::function<void(const DocumentState&, const ChangeSet&)>;
    CommitResult commit(RevisionId expected, const OperationKey& key, const std::string& actor,
                        std::vector<ChangeEntry> entries, Prepare prepare = {},
                        std::shared_ptr<const SourceRecordStore> after_sources = {}, Publish publish = {});
    CommitResult undo(const OperationKey& key, const std::string& actor, Prepare prepare = {}, Publish publish = {});
    CommitResult redo(const OperationKey& key, const std::string& actor, Prepare prepare = {}, Publish publish = {});

    static std::shared_ptr<DocumentState> prepare_install(std::shared_ptr<Store> store,
                         std::shared_ptr<const SourceRecordStore> sources, ProjectManifest manifest = {});

  private:
    enum class Mode {
        Edit,
        Undo,
        Redo
    };
    struct Receipt {
        Fingerprint parameters;
        CommitResult result;
        Mode mode;
    };

    CommitResult apply(RevisionId expected, const OperationKey& key, const std::string& actor,
                       std::vector<ChangeEntry> entries, Prepare prepare, Mode mode,
                       std::shared_ptr<const SourceRecordStore> after_sources, Publish publish);
    bool validate_and_fill(std::vector<ChangeEntry>& entries, std::string& error) const;
    static Fingerprint parameters(RevisionId expected, const std::vector<ChangeEntry>& entries);
    void release_history(const CommitRecord& record) noexcept;

    std::shared_ptr<DocumentState> current_;
    std::list<CommitRecord> undo_, redo_;
    std::map<OperationKey, Receipt> receipts_;
    std::list<OperationKey> receipt_order_;
    std::unordered_map<EntityRef, size_t> reservations_;
    size_t history_bytes_ = 0;
    size_t receipt_bytes_ = 0;
    static constexpr size_t history_budget = 64 * 1024 * 1024;
    static constexpr size_t receipt_limit = 4096;
    static constexpr size_t receipt_budget = 16 * 1024 * 1024;
};

} // namespace easydrc::db
#endif // EASYDRC_DB_TRANSACTION_HPP

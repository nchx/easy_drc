// ============================================================================
// easydrc/db/document.hpp — PCB 文档内核（技术方案 §4）
//
// 文档拥有修订状态、历史、来源账本、会话身份和事件订阅。读入口返回
// ReadView：固定文档、修订与依赖资源版本，可安全跨线程传递；写入口
// 串行化提交，成功后一次交换根并派发 ChangeSet 事件。
// ============================================================================
#ifndef EASYDRC_DB_DOCUMENT_HPP
#define EASYDRC_DB_DOCUMENT_HPP

#include "access.hpp"
#include "command.hpp"
#include "content.hpp"
#include "state.hpp"
#include "transaction.hpp"

#include <atomic>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace easydrc::db {

// 只读快照视图。持有读取令牌与会话状态，文档关闭后仍可完成存量查询。
class ReadView {
  public:
    ReadView() = default;
    ReadView(DocumentAccess::ReadToken token, std::shared_ptr<const DocumentState> state)
        : token_(std::move(token)), state_(std::move(state)) {
    }

    bool valid() const {
        return state_ != nullptr;
    }
    RevisionId revision() const {
        return state_ ? state_->revision : 0;
    }
    const std::shared_ptr<const DocumentState>& state() const {
        return state_;
    }
    const Store& store() const {
        static const Store empty;
        return state_ ? *state_->store : empty;
    }
    const Indexes& indexes() const {
        static const Indexes empty;
        return state_ ? *state_->indexes : empty;
    }
    const SourceRecordStore& sources() const {
        static const SourceRecordStore empty;
        return state_ ? *state_->sources : empty;
    }
    const ProjectManifest& manifest() const {
        static const ProjectManifest empty;
        return state_ ? state_->manifest : empty;
    }
    uint64_t content_fingerprint() const {
        return state_ ? state_->fingerprint : 0;
    }

    template <class T>
    const T* find(EntityId id) const {
        return state_ ? state_->store->find<T>(id) : nullptr;
    }
    template <class Fn>
    void for_each(Fn&& fn) const {
        if (state_)
            state_->store->for_each(std::forward<Fn>(fn));
    }

    EntityId root_step() const {
        if (!state_)
            return {};
        if (state_->manifest.root_step.valid())
            return state_->manifest.root_step;
        return state_->indexes->root_step;
    }

    const std::vector<EntityId>* by_type(EntityType type) const {
        return state_ ? state_->indexes->by_type(type) : nullptr;
    }
    const std::vector<EntityRef>* by_layer(const std::string& layer) const {
        return state_ ? state_->indexes->layers.find(layer) : nullptr;
    }
    const std::vector<EntityRef>* by_net(const std::string& net) const {
        return state_ ? state_->indexes->nets.find(net) : nullptr;
    }
    std::vector<EntityRef> query_bbox(const Box& bbox) const {
        return state_ ? state_->indexes->spatial.query(bbox) : std::vector<EntityRef>{};
    }
    const std::vector<EntityRef>& objects_for_net(const EntityId& net) const {
        static const std::vector<EntityRef> empty;
        return state_ ? state_->indexes->objects_for_net(net) : empty;
    }
    const std::vector<EntityRef>& nets_for_object(const EntityRef& object) const {
        static const std::vector<EntityRef> empty;
        return state_ ? state_->indexes->nets_for_object(object) : empty;
    }
    const std::vector<EntityId>& pins_for_component(const EntityId& component) const {
        static const std::vector<EntityId> empty;
        return state_ ? state_->indexes->pins_for_component(component) : empty;
    }
    const std::vector<EntityId>* instances_of(const EntityId& step) const {
        return state_ ? state_->indexes->instances_of(step) : nullptr;
    }
    bool net_conflict(const EntityRef& object) const {
        if (!state_)
            return false;
        if (state_->indexes->net_conflicts.count(object))
            return true;
        return object.type != EntityType::Component && nets_for_object(object).size() > 1;
    }

  private:
    DocumentAccess::ReadToken token_; // 保持访问生命周期（可能为空：overlay 候选）
    std::shared_ptr<const DocumentState> state_;
};

class PcbDocument : public std::enable_shared_from_this<PcbDocument> {
  public:
    explicit PcbDocument(PoolConfig config = {});
    ~PcbDocument();
    PcbDocument(const PcbDocument&) = delete;
    PcbDocument& operator=(const PcbDocument&) = delete;

    using ReadToken = DocumentAccess::ReadToken;
    using WriteToken = DocumentAccess::WriteToken;

    ReadView read() const {
        auto token = access_->read();
        std::shared_ptr<const DocumentState> state;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            state = txn_.state();
        }
        return ReadView(std::move(token), std::move(state));
    }
    WriteToken write() {
        return access_->write();
    }

    const std::string& session_id() const {
        return session_id_;
    }
    const DocSessionId& session() const {
        return session_;
    }
    DocumentAccess::State state() const {
        return access_->state();
    }
    void close() {
        access_->close([this] {
            {
                std::lock_guard<std::mutex> lock(state_mutex_);
                txn_ = TransactionStore{};
            }
            std::lock_guard<std::mutex> lock(events_mutex_);
            subscribers_.clear();
            pending_.clear();
        });
    }

    // ── 提交入口 ───────────────────────────────────────────────────────
    using Subscription = uint64_t;
    Subscription subscribe(std::function<void(const DocumentChanged&)> callback) {
        std::lock_guard<std::mutex> lock(events_mutex_);
        const auto id = ++subscription_;
        subscribers_.emplace(id, std::move(callback));
        return id;
    }
    void unsubscribe(Subscription id) {
        std::lock_guard<std::mutex> lock(events_mutex_);
        subscribers_.erase(id);
    }

    CommitResult commit(RevisionId expected, const OperationKey& key, const std::string& actor,
                        std::vector<ChangeEntry> entries,
                        std::shared_ptr<const SourceRecordStore> sources = {}) {
        std::list<PendingEvent> events;
        CommitResult result;
        {
            auto token = write();
            std::lock_guard<std::mutex> state_lock(state_mutex_);
            result = txn_.commit(expected, key, actor, std::move(entries), {}, nullptr, std::move(sources));
            if (result.ok && txn_.last_change().new_revision != txn_.last_change().base_revision)
                events.push_back(PendingEvent{make_event(txn_.last_change()), {}});
            std::lock_guard<std::mutex> lock(events_mutex_);
            pending_.splice(pending_.end(), events);
        }
        // write token 析构后由 access_->released 派发事件。
        return result;
    }

    CommitResult undo(const OperationKey& key, const std::string& actor) {
        std::list<PendingEvent> events;
        CommitResult result;
        {
            auto token = write();
            std::lock_guard<std::mutex> state_lock(state_mutex_);
            result = txn_.undo(key, actor);
            if (result.ok)
                events.push_back(PendingEvent{make_event(txn_.last_change()), {}});
            std::lock_guard<std::mutex> lock(events_mutex_);
            pending_.splice(pending_.end(), events);
        }
        return result;
    }
    CommitResult undo(const std::string& actor = "user") {
        return undo(make_key(actor, "undo"), actor);
    }
    CommitResult redo(const OperationKey& key, const std::string& actor) {
        std::list<PendingEvent> events;
        CommitResult result;
        {
            auto token = write();
            std::lock_guard<std::mutex> state_lock(state_mutex_);
            result = txn_.redo(key, actor);
            if (result.ok)
                events.push_back(PendingEvent{make_event(txn_.last_change()), {}});
            std::lock_guard<std::mutex> lock(events_mutex_);
            pending_.splice(pending_.end(), events);
        }
        return result;
    }
    CommitResult redo(const std::string& actor = "user") {
        return redo(make_key(actor, "redo"), actor);
    }

    RevisionId current_revision() const {
        return current_state()->revision;
    }
    uint64_t content_fingerprint() const {
        return current_state()->fingerprint;
    }
    size_t history_entries() const {
        std::lock_guard<std::mutex> lock(state_mutex_);
        return txn_.history_entries();
    }
    size_t history_size() const {
        std::lock_guard<std::mutex> lock(state_mutex_);
        return txn_.history_size();
    }
    EntityId current_root_step() const {
        const auto state = current_state();
        return state->manifest.root_step.valid() ? state->manifest.root_step : state->indexes->root_step;
    }

    void establish_baseline() {
        auto token = write();
        std::lock_guard<std::mutex> state_lock(state_mutex_);
        txn_.establish_baseline();
        saved_fingerprint_ = txn_.content_fingerprint();
    }
    void mark_saved(uint64_t fingerprint) {
        auto token = write();
        std::lock_guard<std::mutex> state_lock(state_mutex_);
        saved_fingerprint_ = fingerprint;
    }
    bool dirty() const {
        std::lock_guard<std::mutex> lock(state_mutex_);
        return saved_fingerprint_ != txn_.content_fingerprint();
    }

    // ── 便捷编辑（追加/修改/删除单实体）────────────────────────────────
    template <class T>
    CommitResult insert(T payload, const std::string& actor = "user") {
        EntityId id;
        RevisionId revision = 0;
        {
            auto view = read();
            id = EntityId{static_cast<uint32_t>(view.store().slot_count(entity_type_of<T>::value)), 1};
            revision = view.revision();
        }
        payload.header.id = id;
        payload.header.type = entity_type_of<T>::value;
        ChangeEntry entry;
        entry.op = ChangeEntry::Op::Insert;
        entry.id = id;
        entry.type = entity_type_of<T>::value;
        entry.after = EntityPayload{std::move(payload)};
        return commit(revision, make_key(actor, "insert"), actor, {std::move(entry)});
    }

    CommitResult insert_payload(EntityPayload payload, const std::string& actor = "user") {
        EntityId id;
        RevisionId revision = 0;
        const auto type = payload_type(payload);
        {
            auto view = read();
            id = EntityId{static_cast<uint32_t>(view.store().slot_count(type)), 1};
            revision = view.revision();
        }
        mutable_header(payload).id = id;
        if (mutable_header(payload).type == EntityType::Unknown)
            mutable_header(payload).type = type;
        ChangeEntry entry;
        entry.op = ChangeEntry::Op::Insert;
        entry.id = id;
        entry.type = type;
        entry.after = std::move(payload);
        return commit(revision, make_key(actor, "insert"), actor, {std::move(entry)});
    }

    template <class T>
    CommitResult modify(T payload, const std::string& actor = "user") {
        RevisionId revision = 0;
        {
            auto view = read();
            revision = view.revision();
        }
        ChangeEntry entry;
        entry.op = ChangeEntry::Op::Modify;
        entry.id = payload.header.id;
        entry.type = entity_type_of<T>::value;
        entry.after = EntityPayload{std::move(payload)};
        return commit(revision, make_key(actor, "modify"), actor, {std::move(entry)});
    }

    CommitResult remove(EntityId id, EntityType type, const std::string& actor = "user") {
        RevisionId revision = 0;
        {
            auto view = read();
            revision = view.revision();
        }
        ChangeEntry entry;
        entry.op = ChangeEntry::Op::Delete;
        entry.id = id;
        entry.type = type;
        return commit(revision, make_key(actor, "remove"), actor, {std::move(entry)});
    }

    // 校验/预览：返回候选修订的只读视图（不推进修订、不写历史）。
    ReadView overlay(const std::vector<ChangeEntry>& entries) const {
        std::lock_guard<std::mutex> lock(state_mutex_);
        return ReadView({}, txn_.overlay(entries));
    }

    // 导入/构建完成后的原子发布。
    CommitResult adopt(std::shared_ptr<Store> store, std::shared_ptr<const SourceRecordStore> sources,
                       ProjectManifest manifest) {
        std::list<PendingEvent> events;
        CommitResult result;
        {
            auto token = write();
            std::lock_guard<std::mutex> state_lock(state_mutex_);
            result = txn_.install(std::move(store), std::move(sources), 1);
            if (result.ok) {
                auto state = std::make_shared<DocumentState>(*txn_.state());
                if (!manifest.root_step.valid())
                    manifest.root_step = state->indexes->root_step;
                manifest.root_revision = state->revision;
                state->manifest = manifest;
                txn_.set_state(state);
                saved_fingerprint_ = state->fingerprint = 0;
                DocumentChanged change;
                change.document_id = project_id_;
                change.session_id = session_id_;
                change.new_revision = state->revision;
                change.impact = ChangeImpact::All;
                change.replaced = true;
                events.push_back({std::move(change), {}});
                std::lock_guard<std::mutex> lock_events(events_mutex_);
                pending_.splice(pending_.end(), events);
            }
        }
        return result;
    }

    void set_manifest(ProjectManifest manifest) {
        auto token = write();
        std::lock_guard<std::mutex> state_lock(state_mutex_);
        auto state = std::make_shared<DocumentState>(*txn_.state());
        state->manifest = std::move(manifest);
        txn_.set_state(std::move(state));
    }

    // 仅调整来源账本的 origin（归档导入后覆盖暂存目录路径）。
    void set_source_origin(const std::string& origin) {
        auto token = write();
        std::lock_guard<std::mutex> state_lock(state_mutex_);
        auto state = std::make_shared<DocumentState>(*txn_.state());
        auto sources = std::make_shared<SourceRecordStore>(*state->sources);
        sources->set_origin(origin);
        state->sources = std::move(sources);
        txn_.set_state(std::move(state));
    }

    std::shared_ptr<const DocumentState> current_state() const {
        auto token = access_->read();
        std::lock_guard<std::mutex> lock(state_mutex_);
        return txn_.state();
    }
    std::shared_ptr<const DocumentState> current_state_unsafe() const {
        return txn_.state();
    }

    const std::string& project_id() const {
        return project_id_;
    }
    void set_project_id(std::string id) {
        project_id_ = std::move(id);
    }

  private:
    struct PendingEvent {
        DocumentChanged change;
        std::map<Subscription, std::function<void(const DocumentChanged&)>> callbacks;
    };
    static OperationKey make_key(const std::string& actor, const std::string& operation) {
        static std::atomic<uint64_t> counter{0};
        OperationKey key;
        key.principal = actor;
        key.client_identity = actor;
        key.operation_id = operation + ":" + std::to_string(++counter);
        return key;
    }
    DocumentChanged make_event(const ChangeSet& cs) const;
    void dispatch_events() noexcept;

    std::shared_ptr<DocumentAccess> access_ = std::make_shared<DocumentAccess>();
    DocSessionId session_ = DocSessionId::generate();
    std::string session_id_ = session_.to_string();
    std::string project_id_ = session_id_;
    mutable TransactionStore txn_;
    uint64_t saved_fingerprint_ = 0;

    mutable std::mutex state_mutex_;
    mutable std::mutex events_mutex_;
    Subscription subscription_ = 0;
    std::map<Subscription, std::function<void(const DocumentChanged&)>> subscribers_;
    std::list<PendingEvent> pending_;
};

// 工作区：多文档会话注册表（技术方案 §4）。
class Workspace {
  public:
    struct Entry {
        std::string project_id;
        std::shared_ptr<PcbDocument> document;
    };
    std::shared_ptr<PcbDocument> open(const std::string& project_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto document = std::make_shared<PcbDocument>();
        document->set_project_id(project_id);
        sessions_[project_id] = document;
        return document;
    }
    std::shared_ptr<PcbDocument> find(const std::string& project_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(project_id);
        return it == sessions_.end() ? nullptr : it->second;
    }
    bool close(const std::string& project_id) {
        std::shared_ptr<PcbDocument> document;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = sessions_.find(project_id);
            if (it == sessions_.end())
                return false;
            document = it->second;
            sessions_.erase(it);
        }
        document->close();
        return true;
    }
    std::vector<Entry> sessions() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Entry> out;
        out.reserve(sessions_.size());
        for (const auto& [id, document] : sessions_)
            out.push_back({id, document});
        return out;
    }
    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return sessions_.size();
    }

  private:
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<PcbDocument>> sessions_;
};

} // namespace easydrc::db

#endif // EASYDRC_DB_DOCUMENT_HPP

// ============================================================================
// easydrc/db/document.hpp — PCB 文档内核（技术方案 §4）
//
// ReadView 持有共享读令牌，写入在独占锁下原地执行。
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

// 借用视图。指针与索引结果仅在该读作用域内有效。
class ReadView {
  public:
    ReadView() = default;
    ReadView(DocumentAccess::ReadToken token, std::shared_ptr<const DocumentState> state)
        : token_(std::move(token)), state_(std::move(state)) {
    }

    ReadView(ReadView&&) noexcept = default;
    ReadView& operator=(ReadView&&) noexcept = default;
    ReadView(const ReadView&) = delete;
    ReadView& operator=(const ReadView&) = delete;

    bool valid() const {
        return state_ != nullptr;
    }
    RevisionId revision() const {
        return state_ ? state_->revision : 0;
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
    const std::vector<EntityRef>* by_layer(EntityId step, const std::string& layer) const {
        return state_ ? state_->indexes->step_layers.find({step, layer}) : nullptr;
    }
    const std::vector<EntityRef>* by_layer(EntityId step, LayerId layer) const {
        return state_ ? state_->indexes->step_layer_ids.find({step, layer}) : nullptr;
    }
    const std::vector<EntityId>* components_by_layer(EntityId step, LayerId layer) const {
        return state_ ? state_->indexes->layer_components.find({step, layer}) : nullptr;
    }
    const FootprintDefinition* footprint_for_component(const Component& component) const {
        const auto* fp = find<FootprintDefinition>(component.footprint_id);
        return fp && fp->header.definition_id == component.header.definition_id ? fp : nullptr;
    }
    const FootprintPin* footprint_pin(const Pin& pin) const {
        const auto* component = find<Component>(pin.component_id);
        if (!component || component->header.definition_id != pin.header.definition_id) return nullptr;
        const auto* fp = footprint_for_component(*component);
        return fp && pin.package_pin_index && *pin.package_pin_index < fp->pins.size()
            ? &fp->pins[*pin.package_pin_index] : nullptr;
    }
    LayerId layer_id(const std::string& name) const {
        const auto* ids = state_ ? state_->indexes->layer_names.find(name) : nullptr;
        return ids && ids->size() == 1 ? ids->front() : LayerId{};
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
    const std::vector<EntityId>* profiles_of(EntityId step) const {
        return state_ ? state_->indexes->step_profiles.find(step) : nullptr;
    }
    const std::vector<EntityId>* drills_of(EntityId step) const {
        return state_ ? state_->indexes->step_drills.find(step) : nullptr;
    }
    Box profile_bounds(EntityId step) const {
        Box bounds;
        if (const auto* ids = profiles_of(step))
            for (auto id : *ids)
                if (const auto* surface = find<Surface>(id); surface && surface->header.polarity == Polarity::Positive)
                    bounds += surface->bbox();
        return bounds;
    }
    bool net_conflict(const EntityRef& object) const {
        if (!state_)
            return false;
        if (state_->indexes->net_conflicts.count(object))
            return true;
        return object.type != EntityType::Component && nets_for_object(object).size() > 1;
    }

  private:
    DocumentAccess::ReadToken token_;
    std::shared_ptr<const DocumentState> state_;
};

class PcbDocument : public std::enable_shared_from_this<PcbDocument> {
  public:
    explicit PcbDocument(PoolConfig config = {});
    ~PcbDocument();
    PcbDocument(const PcbDocument&) = delete;
    PcbDocument& operator=(const PcbDocument&) = delete;

    ReadView read() const {
        auto token = access_->read();
        return ReadView(std::move(token), txn_->state());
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
        access_->close([txn = txn_] { txn->install(nullptr); });
        std::lock_guard<std::mutex> lock(events_mutex_);
        subscribers_.clear();
        pending_.clear();
    }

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
                        std::shared_ptr<const SourceRecordStore> sources = {});
    CommitResult undo(const OperationKey& key, const std::string& actor);
    CommitResult redo(const OperationKey& key, const std::string& actor);
    CommitResult undo(const std::string& actor = "user") {
        return undo(make_key(actor, "undo"), actor);
    }
    CommitResult redo(const std::string& actor = "user") {
        return redo(make_key(actor, "redo"), actor);
    }

    RevisionId current_revision() const { return read().revision(); }
    uint64_t content_fingerprint() const { return read().content_fingerprint(); }
    size_t history_entries() const { auto guard = read(); return txn_->history_entries(); }
    size_t history_size() const { auto guard = read(); return txn_->history_size(); }
    bool can_redo() const { auto guard = read(); return txn_->can_redo(); }
    size_t history_bytes() const { auto guard = read(); return txn_->history_bytes(); }
    EntityId current_root_step() const { return read().root_step(); }

    void establish_baseline() {
        const auto token = access_->write();
        txn_->establish_baseline();
        saved_fingerprint_ = txn_->content_fingerprint();
    }
    void mark_saved(uint64_t fingerprint) {
        const auto token = access_->write();
        saved_fingerprint_ = fingerprint;
    }
    bool dirty() const {
        const auto guard = read();
        return saved_fingerprint_ != guard.content_fingerprint();
    }

    // ── 便捷编辑（追加/修改/删除单实体）────────────────────────────────
    template <class T>
    CommitResult insert(T payload, const std::string& actor = "user") {
        return insert_payload(EntityPayload{std::move(payload)}, actor);
    }
    CommitResult insert_payload(EntityPayload payload, const std::string& actor = "user");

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

    CommitResult adopt(std::shared_ptr<Store> store, std::shared_ptr<const SourceRecordStore> sources,
                       ProjectManifest manifest);
    void set_manifest(ProjectManifest manifest);
    void set_source_origin(const std::string& origin);

    const std::string& project_id() const {
        return project_id_;
    }
    void set_project_id(std::string id) {
        project_id_ = std::move(id);
    }

  private:
    CommitResult transact(const std::function<CommitResult(const TransactionStore::Publish&)>& action);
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
    std::shared_ptr<TransactionStore> txn_;
    uint64_t saved_fingerprint_ = 0;

    mutable std::mutex events_mutex_;
    Subscription subscription_ = 0;
    std::map<Subscription, std::function<void(const DocumentChanged&)>> subscribers_;
    std::list<DocumentChanged> pending_;
    bool dispatching_ = false;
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

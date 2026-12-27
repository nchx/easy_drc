#include "transaction.hpp"
#include "feature_bounds.hpp"

#include <algorithm>
#include <stdexcept>
#include <variant>

namespace easydrc::db {

TransactionStore::TransactionStore(PoolConfig config)
    : current_(prepare_install(std::make_shared<Store>(config), {})) {}

std::shared_ptr<DocumentState> TransactionStore::prepare_install(
    std::shared_ptr<Store> store, std::shared_ptr<const SourceRecordStore> sources, ProjectManifest manifest) {
    if (!store || store.use_count() != 1)
        throw std::invalid_argument("install requires exclusive Store ownership");
    auto state = std::make_shared<DocumentState>();
    state->store = std::move(store);
    state->sources = sources ? std::move(sources) : std::make_shared<const SourceRecordStore>();
    state->indexes = build_indexes(*state->store);
    state->next_draw_order = state->indexes->max_draw_order == std::numeric_limits<DrawOrder>::max() ?
        state->indexes->max_draw_order : state->indexes->max_draw_order + 1;
    state->manifest = std::move(manifest);
    return state;
}

CommitResult TransactionStore::install(std::shared_ptr<Store> store,
                                       std::shared_ptr<const SourceRecordStore> sources, RevisionId revision) {
    auto prepared = prepare_install(std::move(store), std::move(sources));
    prepared->revision = std::max<RevisionId>(1, revision);
    install(std::move(prepared));
    return {true, current_->revision, {}, CommitResult::Status::Committed};
}

void TransactionStore::install(std::shared_ptr<DocumentState> prepared) noexcept {
    current_ = std::move(prepared);
    undo_.clear();
    redo_.clear();
    receipts_.clear();
    receipt_order_.clear();
    reservations_.clear();
    history_bytes_ = 0;
    receipt_bytes_ = 0;
}

void TransactionStore::release_history(const CommitRecord& record) noexcept {
    for (auto& entry : record.changes.entries) {
        if (entry.op == ChangeEntry::Op::Modify)
            continue;
        const auto pos = reservations_.find({entry.type, entry.id});
        if (--pos->second == 0) {
            current_->store->release(entry.id, entry.type);
            reservations_.erase(pos);
        }
    }
    history_bytes_ -= record.bytes;
}

void TransactionStore::establish_baseline() {
    for (const auto& record : undo_)
        release_history(record);
    for (const auto& record : redo_)
        release_history(record);
    undo_.clear();
    redo_.clear();
    receipts_.clear();
    receipt_order_.clear();
    receipt_bytes_ = 0;
}

Fingerprint TransactionStore::parameters(RevisionId expected, const std::vector<ChangeEntry>& entries) {
    Content c;
    c.put(expected);
    for (const auto& e : entries)
        c.fields(e.op, e.id, e.type, e.after);
    return std::move(c.bytes);
}

bool TransactionStore::validate_and_fill(std::vector<ChangeEntry>& entries, std::string& error) const {
    std::map<EntityRef, size_t> grouped;
    std::vector<ChangeEntry> normalized;
    normalized.reserve(entries.size());
    for (auto& proposed : entries) {
        if (!proposed.id.valid() || !proposed.id.generation) {
            error = "invalid entity id";
            return false;
        }
        if (proposed.after) {
            const auto type = payload_type(*proposed.after);
            if (proposed.type == EntityType::Unknown)
                proposed.type = type;
            auto& header = mutable_header(*proposed.after);
            if (proposed.type != type || header.id != proposed.id ||
                (header.type != EntityType::Unknown && header.type != type)) {
                error = "entity header or payload mismatch for " + proposed.id.to_string();
                return false;
            }
            header.type = type;
        }
        if (!type_index(proposed.type)) {
            error = "edit requires a valid entity type";
            return false;
        }

        const EntityRef ref{proposed.type, proposed.id};
        const auto [pos, first] = grouped.emplace(ref, normalized.size());
        if (first) {
            ChangeEntry entry;
            entry.id = ref.id;
            entry.type = ref.type;
            entry.before = current_->store->copy_payload(ref.id, ref.type);
            entry.after = entry.before;
            normalized.push_back(std::move(entry));
        }
        auto& entry = normalized[pos->second];
        switch (proposed.op) {
        case ChangeEntry::Op::Insert:
            if (entry.after || !proposed.after) {
                error = "insert requires an unused id and payload: " + ref.id.to_string();
                return false;
            }
            entry.after = std::move(proposed.after);
            break;
        case ChangeEntry::Op::Delete:
            if (!entry.after) {
                error = "delete of missing entity " + ref.id.to_string();
                return false;
            }
            entry.after.reset();
            break;
        case ChangeEntry::Op::Modify:
            if (!entry.after || !proposed.after) {
                error = "modify requires existing entity and payload: " + ref.id.to_string();
                return false;
            }
            entry.after = std::move(proposed.after);
            break;
        }
    }

    entries.clear();
    for (auto& entry : normalized) {
        if (!entry.before && !entry.after)
            continue;
        if (entry.before && entry.after && content_key(*entry.before) == content_key(*entry.after))
            continue;
        entry.op = !entry.before ? ChangeEntry::Op::Insert :
                   !entry.after ? ChangeEntry::Op::Delete : ChangeEntry::Op::Modify;
        if (entry.before)
            entry.old_bbox = payload_bbox(*entry.before, *current_->store);
        entries.push_back(std::move(entry));
    }
    return true;
}

namespace {

// Additions allocate before removals become visible. On failure only the new
// memberships need removing, so rollback never has to allocate.
class IndexChanges {
  public:
    ~IndexChanges() {
        if (!committed_)
            for (auto it = added_.rbegin(); it != added_.rend(); ++it)
                (*it)();
    }

    template <class Index, class Key, class Value>
    void replace(Index& index, const std::optional<Key>& before,
                 const std::optional<Key>& after, const Value& value) {
        if (before == after)
            return;
        if (before)
            removed_.emplace_back([&index, key = *before, value] { index.remove(key, value); });
        if (after) {
            added_.emplace_back([&index, key = *after, value] { index.remove(key, value); });
            if (!index.add(*after, value))
                added_.pop_back();
        }
    }

    void spatial(BBoxSpatialIndex& index, const Box& before, const Box& after, EntityRef ref) {
        if (before == after)
            return;
        const auto old = BBoxSpatialIndex::membership(before);
        const auto next = BBoxSpatialIndex::membership(after);
        using Cell = BBoxSpatialIndex::Cell;
        for (const auto& cell : old)
            if (!std::binary_search(next.begin(), next.end(), cell))
                replace(index, std::optional<Cell>{cell}, std::optional<Cell>{}, ref);
        for (const auto& cell : next)
            if (!std::binary_search(old.begin(), old.end(), cell))
                replace(index, std::optional<Cell>{}, std::optional<Cell>{cell}, ref);
    }

    void commit() noexcept {
        for (auto& remove : removed_)
            remove();
        committed_ = true;
    }

  private:
    std::vector<std::function<void()>> added_, removed_;
    bool committed_ = false;
};

const FeatureHeader* feature_of(const std::optional<EntityPayload>& payload) {
    return payload ? feature_header(*payload) : nullptr;
}

std::optional<EntityId> symbol_of(const std::optional<EntityPayload>& payload) {
    if (payload) {
        const auto id = std::visit([](const auto& value) -> EntityId {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, Flash> || std::is_same_v<T, LineStroke> || std::is_same_v<T, ArcStroke>)
                return value.symbol_id;
            return {};
        }, *payload);
        if (id.valid())
            return id;
    }
    return {};
}

void index_entry(IndexChanges& delta, Indexes& indexes, const ChangeEntry& e) {
    const EntityRef ref{e.type, e.id};
    const auto type = std::optional<EntityType>{e.type};
    delta.replace(indexes.types, e.before ? type : std::nullopt, e.after ? type : std::nullopt, e.id);
    const auto* before = feature_of(e.before);
    const auto* after = feature_of(e.after);
    const auto layer = [](const FeatureHeader* header) -> std::optional<std::string> {
        if (header && !header->layer.empty()) return header->layer;
        return {};
    };
    const auto step_layer = [](const FeatureHeader* header) -> std::optional<Indexes::StepLayer> {
        if (header && !header->layer.empty()) return Indexes::StepLayer{header->definition_id, header->layer};
        return {};
    };
    delta.replace(indexes.layers, layer(before), layer(after), ref);
    delta.replace(indexes.step_layers, step_layer(before), step_layer(after), ref);
    const auto step_id = [](const FeatureHeader* header) -> std::optional<std::pair<EntityId, LayerId>> {
        if (header && header->layer_id.valid()) return std::pair{header->definition_id, header->layer_id};
        return {};
    };
    delta.replace(indexes.step_layer_ids, step_id(before), step_id(after), ref);
    if (e.type == EntityType::LayerDefinition) {
        const auto name = [](const std::optional<EntityPayload>& payload) -> std::optional<std::string> {
            return payload ? std::optional<std::string>{std::get<LayerDefinition>(*payload).name} : std::nullopt;
        };
        delta.replace(indexes.layer_names, name(e.before), name(e.after), e.id);
    }
    if (e.type == EntityType::Surface) {
        const auto profileStep = [](const std::optional<EntityPayload>& p) -> std::optional<EntityId> {
            if (p && std::get<Surface>(*p).role == SurfaceRole::BoardProfile)
                return header_of(*p).definition_id;
            return {};
        };
        delta.replace(indexes.step_profiles, profileStep(e.before), profileStep(e.after), e.id);
    }
    if (e.type == EntityType::Drill) {
        const auto drillStep = [](const std::optional<EntityPayload>& p) -> std::optional<EntityId> {
            return p ? std::optional<EntityId>{header_of(*p).definition_id} : std::nullopt;
        };
        delta.replace(indexes.step_drills, drillStep(e.before), drillStep(e.after), e.id);
    }
    const auto net_name = [](const std::optional<EntityPayload>& payload, const FeatureHeader* header)
        -> std::optional<std::string> {
        if (header) return header->net;
        if (payload)
            if (const auto* intent = std::get_if<NetIntent>(&*payload); intent && !intent->net_name.empty())
                return intent->net_name;
        return {};
    };
    delta.replace(indexes.nets, net_name(e.before, before), net_name(e.after, after), ref);
    delta.replace(indexes.symbol_users, symbol_of(e.before), symbol_of(e.after), ref);
    delta.spatial(indexes.spatial, e.old_bbox, e.new_bbox, ref);
}

template <class T>
void unique_values(std::vector<T>& values) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
}

} // namespace

CommitResult TransactionStore::commit(RevisionId expected, const OperationKey& key, const std::string& actor,
                                      std::vector<ChangeEntry> entries, Prepare prepare,
                                      std::shared_ptr<const SourceRecordStore> after_sources, Publish publish) {
    return apply(expected, key, actor, std::move(entries), std::move(prepare), Mode::Edit,
                 std::move(after_sources), std::move(publish));
}

CommitResult TransactionStore::undo(const OperationKey& key, const std::string& actor, Prepare prepare, Publish publish) {
    if (auto it = receipts_.find(key); it != receipts_.end())
        return it->second.mode == Mode::Undo ? it->second.result
            : CommitResult{false, current_->revision, "operation key reused for a different operation", CommitResult::Status::Conflict};
    if (undo_.empty())
        return {false, current_->revision, "no history", CommitResult::Status::Rejected};
    std::vector<ChangeEntry> inverse;
    inverse.reserve(undo_.back().changes.entries.size());
    for (auto it = undo_.back().changes.entries.rbegin(); it != undo_.back().changes.entries.rend(); ++it) {
        auto e = *it;
        std::swap(e.before, e.after);
        e.op = it->op == ChangeEntry::Op::Insert ? ChangeEntry::Op::Delete
             : it->op == ChangeEntry::Op::Delete ? ChangeEntry::Op::Insert : ChangeEntry::Op::Modify;
        inverse.push_back(std::move(e));
    }
    return apply(current_->revision, key, actor, std::move(inverse), std::move(prepare), Mode::Undo,
                 undo_.back().changes.before_sources, std::move(publish));
}

CommitResult TransactionStore::redo(const OperationKey& key, const std::string& actor, Prepare prepare, Publish publish) {
    if (auto it = receipts_.find(key); it != receipts_.end())
        return it->second.mode == Mode::Redo ? it->second.result
            : CommitResult{false, current_->revision, "operation key reused for a different operation", CommitResult::Status::Conflict};
    if (redo_.empty())
        return {false, current_->revision, "no redo", CommitResult::Status::Rejected};
    return apply(current_->revision, key, actor, redo_.back().changes.entries, std::move(prepare), Mode::Redo,
                 redo_.back().changes.after_sources, std::move(publish));
}

CommitResult TransactionStore::apply(RevisionId expected, const OperationKey& key, const std::string& actor,
                                    std::vector<ChangeEntry> entries, Prepare prepare, Mode mode,
                                    std::shared_ptr<const SourceRecordStore> after_sources, Publish publish) {
    auto& state = *current_;
    auto& store = *state.store;
    const auto rejected = [&](std::string error) {
        return CommitResult{false, state.revision, std::move(error), CommitResult::Status::Rejected};
    };
    std::vector<std::unique_ptr<PoolBase::Mutation>> edits;
    std::map<EntityType, size_t> pools;
    std::vector<EntityRef> reservations_added;
    size_t applied = 0;
    auto receipt = receipts_.end();
    const auto rollback = [&] {
        if (receipt != receipts_.end())
            receipts_.erase(receipt);
        while (applied)
            edits[--applied]->rollback();
        for (auto [type, count] : pools)
            store.pool(type).trim();
        for (auto ref : reservations_added) {
            const auto pos = reservations_.find(ref);
            if (--pos->second == 0)
                reservations_.erase(pos);
        }
    };
    try {
        auto signature = parameters(expected, entries);
        if (mode == Mode::Edit && after_sources) {
            Content source;
            source.fields(after_sources->fingerprint(), after_sources->origin());
            signature += source.bytes;
        }
        if (auto it = receipts_.find(key); it != receipts_.end()) {
            if (it->second.mode == mode && it->second.parameters == signature)
                return it->second.result;
            return {false, state.revision, "operation key reused with different parameters", CommitResult::Status::Conflict};
        }
        if (expected != state.revision)
            return {false, state.revision, "expectedRevision mismatch", CommitResult::Status::Conflict};
        std::string error;
        if (!validate_and_fill(entries, error))
            return rejected(std::move(error));

        auto next_order = state.next_draw_order;
        for (auto& entry : entries) {
            auto* header = entry.after ? feature_header(*entry.after) : nullptr;
            if (!header)
                continue;
            const auto* previous = feature_of(entry.before);
            if (header->draw_order < 0 && previous)
                header->draw_order = previous->draw_order;
            if (header->draw_order < 0) {
                if (next_order == std::numeric_limits<DrawOrder>::max())
                    return rejected("draw order exhausted");
                header->draw_order = next_order++;
            } else if (header->draw_order >= next_order) {
                next_order = header->draw_order == std::numeric_limits<DrawOrder>::max() ?
                    header->draw_order : header->draw_order + 1;
            }
        }

        std::list<OperationKey> receipt_key{key};
        const bool changed = !entries.empty() || (after_sources && after_sources != state.sources);
        const CommitResult result{true, state.revision + changed, {}, CommitResult::Status::Committed};
        receipt = receipts_.emplace(key, Receipt{std::move(signature), result, mode}).first;

        if (changed) {
            std::list<CommitRecord> record(1);
            auto& changes = record.front().changes;
            record.front().revision = changes.new_revision = result.revision;
            changes.base_revision = state.revision;
            changes.op_key = key;
            changes.operator_id = actor;
            changes.entries = std::move(entries);
            changes.before_sources = state.sources;
            changes.after_sources = after_sources ? std::move(after_sources) : state.sources;

            auto fingerprint = state.fingerprint;
            std::set<EntityRef> direct;
            std::map<EntityRef, Box> indirect;
            bool connectivity_changed = false, hierarchy_changed = false;
            std::vector<const ChangeEntry*> application;
            application.reserve(changes.entries.size());
            for (const auto& entry : changes.entries)
                application.push_back(&entry);
            std::stable_sort(application.begin(), application.end(), [](const auto* a, const auto* b) {
                const bool a_insert = a->op == ChangeEntry::Op::Insert;
                const bool b_insert = b->op == ChangeEntry::Op::Insert;
                if (a_insert != b_insert) return a_insert;
                if (!a_insert) return false;
                return std::tie(a->type, a->id) < std::tie(b->type, b->id);
            });
            edits.reserve(changes.entries.size());
            reservations_added.reserve(changes.entries.size());
            for (const auto& e : changes.entries)
                direct.insert({e.type, e.id});
            for (const auto* item : application) {
                const auto& e = *item;
                pools[e.type] += e.op == ChangeEntry::Op::Insert;
                const auto op = e.op == ChangeEntry::Op::Insert ? PoolBase::Edit::Insert
                              : e.op == ChangeEntry::Op::Delete ? PoolBase::Edit::Erase : PoolBase::Edit::Modify;
                edits.push_back(store.pool(e.type).stage(op, e.id, e.after ? &*e.after : nullptr));
                if (mode == Mode::Edit && e.op != ChangeEntry::Op::Modify) {
                    const EntityRef ref{e.type, e.id};
                    ++reservations_[ref];
                    reservations_added.push_back(ref);
                }
                for (const auto* value : {&e.before, &e.after}) {
                    if (*value) {
                        fingerprint ^= content_hash(**value);
                        record.front().bytes += sizeof(ChangeEntry) + content_key(**value).size();
                        const auto& header = header_of(**value);
                        if (header.definition_id.valid())
                            changes.affected_definitions.push_back(header.definition_id);
                        if (const auto* feature = feature_of(*value)) {
                            if (!feature->layer.empty()) changes.affected_layers.push_back(feature->layer);
                            if (feature->net) changes.affected_nets.push_back(*feature->net);
                        }
                    }
                }
                if (e.type == EntityType::FootprintDefinition) {
                    if (const auto* users = state.indexes->footprint_users.find(e.id)) {
                        for (auto id : *users) {
                            const EntityRef ref{EntityType::Component, id};
                            if (!direct.count(ref))
                                if (auto user = store.copy_payload(id, ref.type))
                                    indirect.emplace(ref, payload_bbox(*user, store));
                        }
                    }
                }
                if (e.type == EntityType::SymbolDefinition) {
                    if (const auto* users = state.indexes->symbol_users.find(e.id))
                        for (auto ref : *users)
                            if (!direct.count(ref))
                                if (auto user = store.copy_payload(ref.id, ref.type))
                                    indirect.emplace(ref, payload_bbox(*user, store));
                }
                connectivity_changed |= e.type == EntityType::Pin || e.type == EntityType::Component ||
                                        e.type == EntityType::NetIntent;
                hierarchy_changed |= e.type == EntityType::StepDefinition || e.type == EntityType::StepInstance;
                // A move to another definition or a deletion can orphan a sparse override.
                if (e.before && (!e.after || header_of(*e.before).definition_id != header_of(*e.after).definition_id))
                    hierarchy_changed |= state.indexes->instance_edit_targets.count({e.type, e.id}) != 0;
            }

            for (auto [type, inserts] : pools)
                store.pool(type).prepare(inserts);
            for (auto& edit : edits) {
                if (!edit || !edit->apply())
                    throw std::runtime_error("store rejected edit");
                ++applied;
            }
            for (auto& e : changes.entries)
                e.new_bbox = e.after ? payload_bbox(*e.after, store) : Box{};
            IndexChanges index_changes;
            std::optional<Indexes> relationships;
            if (connectivity_changed || hierarchy_changed) {
                relationships.emplace();
                if (connectivity_changed)
                    build_connectivity(*relationships, store);
                if (hierarchy_changed)
                    build_step_hierarchy(*relationships, store);
            }
            if (prepare) {
                DocumentState candidate{state};
                candidate.revision = result.revision;
                candidate.indexes = build_indexes(store);
                candidate.fingerprint = fingerprint;
                candidate.sources = changes.after_sources;
                prepare(candidate, changes);
            }

            for (const auto& e : changes.entries)
                index_entry(index_changes, *state.indexes, e);
            for (auto [ref, before] : indirect) {
                if (auto user = store.copy_payload(ref.id, ref.type)) {
                    const auto after = payload_bbox(*user, store);
                    index_changes.spatial(state.indexes->spatial, before, after, ref);
                    if (const auto* c = std::get_if<Component>(&*user)) {
                        changes.dependent_geometry.push_back({ref, c->header.definition_id, c->layer_id, before, after});
                        changes.affected_definitions.push_back(c->header.definition_id);
                        continue;
                    }
                    const auto* header = feature_header(*user);
                    changes.dependent_geometry.push_back({ref, header->definition_id, header->layer_id, before, after});
                    changes.affected_definitions.push_back(header->definition_id);
                    if (!header->layer.empty()) changes.affected_layers.push_back(header->layer);
                }
            }
            unique_values(changes.affected_definitions);
            unique_values(changes.affected_layers);
            unique_values(changes.affected_nets);

            if (publish)
                publish(changes);

            index_changes.commit();
            if (connectivity_changed)
                replace_connectivity(*state.indexes, *relationships);
            if (hierarchy_changed)
                replace_step_hierarchy(*state.indexes, *relationships);
            state.revision = result.revision;
            state.next_draw_order = next_order;
            state.fingerprint = fingerprint;
            state.sources = changes.after_sources;
            if (mode == Mode::Edit) {
                for (auto ref : reservations_added)
                    store.reserve(ref.id, ref.type);
                for (const auto& stale : redo_)
                    release_history(stale);
                redo_.clear();
                history_bytes_ += record.front().bytes;
                undo_.splice(undo_.end(), record);
                while (history_bytes_ > history_budget && undo_.size() > 1) {
                    release_history(undo_.front());
                    undo_.pop_front();
                }
            } else if (mode == Mode::Undo) {
                redo_.splice(redo_.end(), undo_, std::prev(undo_.end()));
            } else {
                undo_.splice(undo_.end(), redo_, std::prev(redo_.end()));
            }
            for (auto [type, count] : pools)
                store.pool(type).trim();
        }
        receipt_bytes_ += receipt->second.parameters.size();
        receipt_order_.splice(receipt_order_.end(), receipt_key);
        while (receipt_order_.size() > receipt_limit ||
               (receipt_bytes_ > receipt_budget && receipt_order_.size() > 1)) {
            const auto oldest = receipts_.find(receipt_order_.front());
            receipt_bytes_ -= oldest->second.parameters.size();
            receipts_.erase(oldest);
            receipt_order_.pop_front();
        }
        return result;
    } catch (const std::exception& e) {
        rollback();
        return rejected(e.what());
    } catch (...) {
        rollback();
        return rejected("transaction failed");
    }
}

} // namespace easydrc::db

#include "transaction.hpp"
#include "feature_bounds.hpp"

#include <algorithm>
#include <stdexcept>
#include <variant>

namespace easydrc::db {
namespace {

template <class F>
void visit_payload(const std::optional<EntityPayload>& payload, F&& fn) {
    if (payload)
        std::visit(fn, *payload);
}

Box payload_bbox(const EntityPayload& payload, const Store& store) {
    return std::visit([&](const auto& value) -> Box {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, LineStroke>)
            return line_bounds(value, store.find<SymbolDefinition>(value.symbol_id));
        else if constexpr (std::is_same_v<T, Flash>)
            return flash_bounds(value, store.find<SymbolDefinition>(value.symbol_id));
        else if constexpr (std::is_same_v<T, ArcStroke>)
            return stroke_bounds(value.arc.bbox(), value.width_mm);
        else if constexpr (std::is_same_v<T, Surface>)
            return value.bbox();
        else if constexpr (std::is_same_v<T, SymbolDefinition>)
            return symbol_bounds(value);
        else if constexpr (std::is_same_v<T, SpatialConstraint>)
            return value.region.box();
        else if constexpr (std::is_same_v<T, StepDefinition>)
            return value.profile_bbox;
        else if constexpr (std::is_same_v<T, TextGraphic> ||
                           std::is_same_v<T, Drill> || std::is_same_v<T, Component> ||
                           std::is_same_v<T, Pin>)
            return Box(value.location, value.location);
        else if constexpr (std::is_same_v<T, StepInstance>)
            return Box(value.origin, value.origin);
        else
            return Box{};
    },
                      payload);
}

} // namespace

TransactionStore::TransactionStore(PoolConfig config) {
    auto store = std::make_shared<Store>(config);
    current_ = std::make_shared<DocumentState>();
    current_->revision = 1;
    current_->store = std::move(store);
    current_->sources = std::make_shared<const SourceRecordStore>();
    current_->indexes = build_indexes(*current_->store);
    current_->fingerprint = 0;
}

CommitResult TransactionStore::install(std::shared_ptr<Store> store,
                                       std::shared_ptr<const SourceRecordStore> sources,
                                       RevisionId revision) {
    if (!store)
        return {false, current_->revision, "install: null store", CommitResult::Status::Rejected};
    auto state = std::make_shared<DocumentState>();
    state->revision = std::max<RevisionId>(1, revision);
    state->store = std::move(store);
    state->sources = sources ? std::move(sources) : std::make_shared<const SourceRecordStore>();
    state->indexes = build_indexes(*state->store);
    state->fingerprint = 0;
    current_ = std::move(state);
    undo_.clear();
    redo_.clear();
    receipts_.clear();
    reservations_.clear();
    last_ = {};
    return {true, current_->revision, {}, CommitResult::Status::Committed};
}

void TransactionStore::establish_baseline() {
    // 清空历史；释放仅由历史持有的槽（在可写副本上操作，避免改写读者根）。
    if (!reservations_.empty()) {
        auto next = std::make_shared<DocumentState>(*current_);
        next->store = current_->store->clone();
        for (const auto& [id, reservation] : reservations_)
            next->store->release(id, reservation.type);
        current_ = std::move(next);
    }
    undo_.clear();
    redo_.clear();
    receipts_.clear();
    reservations_.clear();
    last_ = {};
}

std::string TransactionStore::parameters(RevisionId expected, const std::vector<ChangeEntry>& entries) {
    Content c;
    c.put(expected);
    for (const auto& e : entries)
        c.fields(e.op, e.id, e.type, e.after);
    return std::move(c.bytes);
}

bool TransactionStore::validate_and_fill(std::vector<ChangeEntry>& entries, std::string& error) const {
    std::set<EntityId> ids;
    for (auto& e : entries) {
        if (!e.id.valid()) {
            error = "invalid entity id";
            return false;
        }
        if (!ids.insert(e.id).second) {
            error = "duplicate entity id in one change set: " + e.id.to_string();
            return false;
        }
        if (e.after) {
            const auto type = payload_type(*e.after);
            if (e.type == EntityType::Unknown)
                e.type = type;
            if (type != e.type) {
                error = "payload type mismatch for " + e.id.to_string();
                return false;
            }
            const auto& header = header_of(*e.after);
            if (header.id != e.id) {
                error = "payload id mismatch for " + e.id.to_string();
                return false;
            }
            if (header.type != EntityType::Unknown && header.type != e.type) {
                error = "payload header type mismatch for " + e.id.to_string();
                return false;
            }
            if (header.type == EntityType::Unknown)
                mutable_header(*e.after).type = e.type;
        }
        // 同一槽号可在不同池出现：按类型解析存在性，不能跨池误判。
        bool exists = current_->store->payload(e.id, e.type) != nullptr;
        if (e.type == EntityType::Unknown) {
            const auto found = current_->store->find_any(e.id);
            if (!found) {
                error = "cannot resolve type of missing entity " + e.id.to_string();
                return false;
            }
            // 同槽可跨池出现；删除/修改必须由调用方给出类型，避免误删。
            if (!e.after) {
                error = "delete/modify requires explicit entity type for " + e.id.to_string();
                return false;
            }
            e.type = found->first;
            exists = true;
        }
        switch (e.op) {
        case ChangeEntry::Op::Insert:
            if (exists) {
                error = "insert of existing entity " + e.id.to_string();
                return false;
            }
            if (!e.after) {
                error = "insert without payload " + e.id.to_string();
                return false;
            }
            break;
        case ChangeEntry::Op::Delete:
            if (!exists) {
                error = "delete of missing entity " + e.id.to_string();
                return false;
            }
            break;
        case ChangeEntry::Op::Modify:
            if (!exists) {
                error = "modify of missing entity " + e.id.to_string();
                return false;
            }
            if (!e.after) {
                error = "modify without payload " + e.id.to_string();
                return false;
            }
            break;
        }
        e.before = exists ? current_->store->copy_payload(e.id, e.type) : std::nullopt;
        if (e.before)
            e.old_bbox = payload_bbox(*e.before, *current_->store);
        if (e.after)
            e.new_bbox = payload_bbox(*e.after, *current_->store);
    }
    // 空操作不进入历史。
    entries.erase(std::remove_if(entries.begin(), entries.end(), [](const auto& e) {
                      return e.before && e.after && content_key(*e.before) == content_key(*e.after);
                  }),
                  entries.end());
    return true;
}

void TransactionStore::sync_reservations(Store& store,
                                         const std::vector<const CommitRecord*>& records) {
    // 缺失且仍被历史引用的实体：保留槽，使撤销能按原 ID 原位恢复。
    std::unordered_map<EntityId, EntityType> needed;
    for (const auto* record : records) {
        if (!record)
            continue;
        for (const auto& entry : record->changes.entries)
            if (!store.payload(entry.id, entry.type))
                needed.emplace(entry.id, entry.type);
    }
    for (auto it = reservations_.begin(); it != reservations_.end();) {
        if (needed.count(it->first) == 0) {
            store.release(it->first, it->second.type);
            it = reservations_.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& [id, type] : needed) {
        if (reservations_.count(id) == 0) {
            store.reserve(id, type);
            reservations_.emplace(id, Reservation{type});
        }
    }
}

CommitResult TransactionStore::commit(RevisionId expected, const OperationKey& key, const std::string& actor,
                                      std::vector<ChangeEntry> entries, Prepare prepare,
                                      std::shared_ptr<const SourceRecordStore> before_sources,
                                      std::shared_ptr<const SourceRecordStore> after_sources) {
    return apply(expected, key, actor, std::move(entries), std::move(prepare), Mode::Edit,
                 std::move(before_sources), std::move(after_sources));
}

CommitResult TransactionStore::undo(const OperationKey& key, const std::string& actor, Prepare prepare) {
    if (auto it = receipts_.find(key); it != receipts_.end())
        return it->second.result;
    if (undo_.empty())
        return {false, current_->revision, "no history", CommitResult::Status::Rejected};
    std::vector<ChangeEntry> inverse;
    inverse.reserve(undo_.back().changes.entries.size());
    for (auto it = undo_.back().changes.entries.rbegin(); it != undo_.back().changes.entries.rend(); ++it) {
        auto e = *it;
        std::swap(e.before, e.after);
        std::swap(e.old_bbox, e.new_bbox);
        e.op = it->op == ChangeEntry::Op::Insert ? ChangeEntry::Op::Delete
               : it->op == ChangeEntry::Op::Delete ? ChangeEntry::Op::Insert
                                                   : ChangeEntry::Op::Modify;
        inverse.push_back(std::move(e));
    }
    return apply(current_->revision, key, actor, std::move(inverse), std::move(prepare), Mode::Undo,
                 undo_.back().changes.after_sources, undo_.back().changes.before_sources);
}

CommitResult TransactionStore::redo(const OperationKey& key, const std::string& actor, Prepare prepare) {
    if (auto it = receipts_.find(key); it != receipts_.end())
        return it->second.result;
    if (redo_.empty())
        return {false, current_->revision, "no redo", CommitResult::Status::Rejected};
    return apply(current_->revision, key, actor, redo_.back().changes.entries, std::move(prepare), Mode::Redo,
                 redo_.back().changes.before_sources, redo_.back().changes.after_sources);
}

CommitResult TransactionStore::apply(RevisionId expected, const OperationKey& key, const std::string& actor,
                                     std::vector<ChangeEntry> entries, Prepare prepare, Mode mode,
                                     std::shared_ptr<const SourceRecordStore> before_sources,
                                     std::shared_ptr<const SourceRecordStore> after_sources) {
    const auto signature = parameters(expected, entries);
    if (auto it = receipts_.find(key); it != receipts_.end()) {
        if (it->second.parameters == signature)
            return it->second.result;
        return {false, current_->revision, "operation key reused with different parameters",
                CommitResult::Status::Conflict};
    }
    if (expected != current_->revision)
        return {false, current_->revision, "expectedRevision mismatch", CommitResult::Status::Conflict};

    std::string error;
    if (!validate_and_fill(entries, error))
        return {false, current_->revision, error, CommitResult::Status::Rejected};
    if (entries.empty()) {
        const CommitResult result{true, current_->revision, {}, CommitResult::Status::Committed};
        receipts_.emplace(key, Receipt{signature, result});
        return result;
    }

    ChangeSet changes;
    changes.base_revision = current_->revision;
    changes.new_revision = current_->revision + 1;
    changes.op_key = key;
    changes.operator_id = actor;
    changes.entries = std::move(entries);
    changes.before_sources = current_->sources;
    changes.after_sources = after_sources ? after_sources : current_->sources;

    const auto reservations_before = reservations_;
    auto next = std::make_shared<DocumentState>(*current_);
    next->store = current_->store->clone();
    next->revision = changes.new_revision;
    next->sources = changes.after_sources;

    uint64_t fingerprint = current_->fingerprint;

    for (auto& e : changes.entries) {
        bool ok = false;
        switch (e.op) {
        case ChangeEntry::Op::Insert:
            ok = next->store->insert_at(e.id, *e.after);
            if (!ok)
                ok = next->store->restore(e.id, *e.after);
            break;
        case ChangeEntry::Op::Delete:
            ok = next->store->erase(e.id, e.type);
            break;
        case ChangeEntry::Op::Modify:
            ok = next->store->replace(e.id, *e.after);
            break;
        }
        if (!ok)
            return {false, current_->revision, "store rejected " + e.id.to_string(), CommitResult::Status::Rejected};

        if (e.before)
            fingerprint ^= content_hash(*e.before);
        if (e.after)
            fingerprint ^= content_hash(*e.after);

        const auto collect = [&](const std::optional<EntityPayload>& payload) {
            visit_payload(payload, [&](const auto& v) {
                if (v.header.definition_id.valid())
                    changes.affected_definitions.push_back(v.header.definition_id);
                if constexpr (std::is_base_of_v<FeatureHeader, std::decay_t<decltype(v.header)>>) {
                    if (!v.header.layer.empty())
                        changes.affected_layers.push_back(v.header.layer);
                    if (v.header.net)
                        changes.affected_nets.push_back(*v.header.net);
                }
            });
        };
        collect(e.before);
        collect(e.after);
    }
    const auto unique = [](auto& v) {
        std::sort(v.begin(), v.end());
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    unique(changes.affected_layers);
    unique(changes.affected_nets);
    unique(changes.affected_definitions);

    next->fingerprint = fingerprint;

    // 依据变更后的历史栈重建“缺失但可撤销”的槽保留集合。
    CommitRecord record{changes.new_revision, changes};
    std::vector<const CommitRecord*> future;
    if (mode == Mode::Edit) {
        for (const auto& previous : undo_)
            future.push_back(&previous);
        future.push_back(&record);
    } else if (mode == Mode::Undo) {
        for (size_t i = 0; i + 1 < undo_.size(); ++i)
            future.push_back(&undo_[i]);
        for (const auto& previous : redo_)
            future.push_back(&previous);
        if (!undo_.empty())
            future.push_back(&undo_.back());
    } else {
        for (const auto& previous : undo_)
            future.push_back(&previous);
        if (!redo_.empty())
            future.push_back(&redo_.back());
        for (size_t i = 0; i + 1 < redo_.size(); ++i)
            future.push_back(&redo_[i]);
    }
    sync_reservations(*next->store, future);

    try {
        next->indexes = build_indexes(*next->store);
    } catch (...) {
        reservations_ = reservations_before;
        return {false, current_->revision, "index rebuild failed", CommitResult::Status::Rejected};
    }

    if (prepare) {
        try {
            prepare(*next, changes);
        } catch (const std::exception& e) {
            reservations_ = reservations_before;
            return {false, current_->revision, std::string("validation failed: ") + e.what(),
                    CommitResult::Status::Rejected};
        } catch (...) {
            reservations_ = reservations_before;
            return {false, current_->revision, "validation failed", CommitResult::Status::Rejected};
        }
    }

    const CommitResult result{true, changes.new_revision, {}, CommitResult::Status::Committed};

    // 一次交换根。
    current_ = std::move(next);
    last_ = std::move(changes);

    if (mode == Mode::Edit) {
        redo_.clear();
        undo_.push_back(std::move(record));
    } else if (mode == Mode::Undo) {
        redo_.push_back(std::move(undo_.back()));
        undo_.pop_back();
    } else {
        undo_.push_back(std::move(redo_.back()));
        redo_.pop_back();
    }

    receipts_.emplace(key, Receipt{signature, result});
    return result;
}

std::shared_ptr<DocumentState> TransactionStore::overlay(const std::vector<ChangeEntry>& entries,
                                                         RevisionId revision) const {
    auto state = std::make_shared<DocumentState>(*current_);
    state->store = current_->store->clone();
    state->revision = revision ? revision : current_->revision + 1;
    for (const auto& e : entries) {
        switch (e.op) {
        case ChangeEntry::Op::Insert:
            if (e.after) {
                if (!state->store->insert_at(e.id, *e.after))
                    state->store->restore(e.id, *e.after);
            }
            break;
        case ChangeEntry::Op::Delete:
            state->store->erase(e.id, e.type);
            break;
        case ChangeEntry::Op::Modify:
            if (e.after)
                state->store->replace(e.id, *e.after);
            break;
        }
    }
    state->indexes = build_indexes(*state->store);
    return state;
}

} // namespace easydrc::db

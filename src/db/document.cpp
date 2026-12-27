#include "document.hpp"

#include <algorithm>
#include <variant>

namespace easydrc::db {
namespace {

bool same_feature_rendering(const EntityPayload& before, const EntityPayload& after) {
    const auto* a = feature_header(before);
    const auto* b = feature_header(after);
    if (!a || !b || a->definition_id != b->definition_id || a->layer_id != b->layer_id ||
        a->layer != b->layer || a->draw_order != b->draw_order || a->polarity != b->polarity)
        return false;

    return std::visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        const auto& next = std::get<T>(after);
        if constexpr (std::is_same_v<T, Flash>) {
            return value.location == next.location && value.symbol_id == next.symbol_id &&
                   value.mirror == next.mirror && value.rotation_deg == next.rotation_deg && value.scale == next.scale;
        } else if constexpr (std::is_same_v<T, LineStroke>) {
            return value.seg == next.seg && value.symbol_id == next.symbol_id && value.width_mm == next.width_mm;
        } else if constexpr (std::is_same_v<T, ArcStroke>) {
            return value.arc.start == next.arc.start && value.arc.end == next.arc.end &&
                   value.arc.center == next.arc.center && value.arc.clockwise == next.arc.clockwise &&
                   value.symbol_id == next.symbol_id && value.width_mm == next.width_mm;
        } else if constexpr (std::is_same_v<T, Surface>) {
            return value.outline == next.outline && value.role == next.role;
        }
        return false;
    }, before);
}

} // namespace


PcbDocument::PcbDocument(PoolConfig config) : txn_(std::make_shared<TransactionStore>(config)) {}
PcbDocument::~PcbDocument() = default;

CommitResult PcbDocument::transact(
    const std::function<CommitResult(const TransactionStore::Publish&)>& action) {
    std::list<DocumentChanged> events;
    CommitResult result;
    {
        const auto token = access_->write();
        result = action([&](const ChangeSet& changes) { events.push_back(make_event(changes)); });
        if (result.ok) {
            std::lock_guard<std::mutex> lock(events_mutex_);
            pending_.splice(pending_.end(), events);
        }
    }
    dispatch_events();
    return result;
}

CommitResult PcbDocument::commit(RevisionId expected, const OperationKey& key, const std::string& actor,
                                 std::vector<ChangeEntry> entries,
                                 std::shared_ptr<const SourceRecordStore> sources) {
    return transact([&](const auto& publish) {
        return txn_->commit(expected, key, actor, std::move(entries), {}, std::move(sources), publish);
    });
}

CommitResult PcbDocument::undo(const OperationKey& key, const std::string& actor) {
    return transact([&](const auto& publish) { return txn_->undo(key, actor, {}, publish); });
}

CommitResult PcbDocument::redo(const OperationKey& key, const std::string& actor) {
    return transact([&](const auto& publish) { return txn_->redo(key, actor, {}, publish); });
}

CommitResult PcbDocument::insert_payload(EntityPayload payload, const std::string& actor) {
    const auto key = make_key(actor, "insert");
    return transact([&](const auto& publish) {
        const auto type = payload_type(payload);
        const auto id = txn_->store().pool(type).next_id();
        auto& header = mutable_header(payload);
        header.id = id;
        header.type = type;
        ChangeEntry entry;
        entry.op = ChangeEntry::Op::Insert;
        entry.id = id;
        entry.type = type;
        entry.after = std::move(payload);
        std::vector<ChangeEntry> entries;
        entries.push_back(std::move(entry));
        return txn_->commit(txn_->current_revision(), key, actor, std::move(entries), {}, {}, publish);
    });
}

CommitResult PcbDocument::adopt(std::shared_ptr<Store> store,
                                std::shared_ptr<const SourceRecordStore> sources, ProjectManifest manifest) {
    std::shared_ptr<DocumentState> prepared;
    try {
        prepared = TransactionStore::prepare_install(std::move(store), std::move(sources), std::move(manifest));
    } catch (const std::exception& e) {
        return {false, current_revision(), e.what(), CommitResult::Status::Rejected};
    }

    std::list<DocumentChanged> events(1);
    RevisionId revision;
    {
        const auto token = access_->write();
        auto& change = events.front();
        change.document_id = project_id_;
        change.session_id = session_id_;
        change.base_revision = txn_->current_revision();
        change.new_revision = prepared->revision = change.base_revision + 1;
        revision = prepared->manifest.root_revision = prepared->revision;
        change.impact = ChangeImpact::All;
        change.replaced = true;
        txn_->install(prepared);
        saved_fingerprint_ = prepared->fingerprint;
        std::lock_guard<std::mutex> lock(events_mutex_);
        pending_.splice(pending_.end(), events);
    }
    dispatch_events();
    return {true, revision, {}, CommitResult::Status::Committed};
}

void PcbDocument::set_manifest(ProjectManifest manifest) {
    const auto token = access_->write();
    txn_->state()->manifest = std::move(manifest);
}

void PcbDocument::set_source_origin(const std::string& origin) {
    const auto token = access_->write();
    auto sources = std::make_shared<SourceRecordStore>(*txn_->state()->sources);
    sources->set_origin(origin);
    txn_->state()->sources = std::move(sources);
}

DocumentChanged PcbDocument::make_event(const ChangeSet& cs) const {
    DocumentChanged event;
    event.document_id = project_id_;
    event.session_id = session_id_;
    event.base_revision = cs.base_revision;
    event.new_revision = cs.new_revision;
    event.operation = cs.op_key;
    event.affected_definitions = cs.affected_definitions;
    event.affected_layers = cs.affected_layers;
    event.affected_nets = cs.affected_nets;
    event.old_bbox = Box{};
    event.new_bbox = Box{};
    for (const auto& e : cs.entries) {
        (e.op == ChangeEntry::Op::Insert ? event.inserted : e.op == ChangeEntry::Op::Delete ? event.removed
                                                                                            : event.modified)
            .push_back(e.id);
        event.old_bbox = event.old_bbox + e.old_bbox;
        event.new_bbox = event.new_bbox + e.new_bbox;
        ChangeImpact impact = ChangeImpact::Geometry;
        switch (e.type) {
        case EntityType::Component:
            impact = ChangeImpact::Metadata;
            if (!e.before || !e.after)
                impact = ChangeImpact::Placement | ChangeImpact::Models;
            else {
                const auto& a = std::get<Component>(*e.before);
                const auto& b = std::get<Component>(*e.after);
                if (a.location != b.location || a.rotation_deg != b.rotation_deg || a.mirror != b.mirror ||
                    a.mirror_text != b.mirror_text || a.footprint_id != b.footprint_id || a.layer_id != b.layer_id)
                    impact = impact | ChangeImpact::Placement;
                if (a.part_name != b.part_name || a.part_number != b.part_number ||
                    a.bom_internal_part_number != b.bom_internal_part_number ||
                    a.footprint_name != b.footprint_name)
                    impact = impact | ChangeImpact::Models;
            }
            break;
        case EntityType::ModelAsset:
        case EntityType::ModelBinding:
            impact = ChangeImpact::Models;
            break;
        case EntityType::StepDefinition:
        case EntityType::Drill:
        case EntityType::StepInstance:
            impact = ChangeImpact::Board;
            break;
        case EntityType::NetIntent:
            impact = ChangeImpact::Network;
            break;
        case EntityType::Pin:
            impact = ChangeImpact::Placement | ChangeImpact::Network;
            break;
        case EntityType::SpatialConstraint:
            impact = ChangeImpact::Constraints;
            break;
        case EntityType::LayerDefinition:
            impact = ChangeImpact::Layers;
            break;
        default:
            break;
        }
        if (e.before && e.after && same_feature_rendering(*e.before, *e.after)) {
            impact = ChangeImpact::Metadata;
            if (feature_header(*e.before)->net != feature_header(*e.after)->net)
                impact = impact | ChangeImpact::Network;
        }
        if (e.type == EntityType::Surface && has_impact(impact, ChangeImpact::Geometry)) {
            const auto profile = [](const std::optional<EntityPayload>& value) {
                return value && std::get<Surface>(*value).role == SurfaceRole::BoardProfile;
            };
            if (profile(e.before) || profile(e.after))
                impact = impact | ChangeImpact::Board;
        }
        const auto location = [](const std::optional<EntityPayload>& value, const Box& bounds) {
            DocumentChanged::ObjectChange::Location result;
            if (value) {
                result.step = header_of(*value).definition_id;
                if (const auto* header = feature_header(*value))
                    result.layer = header->layer_id;
                else if (const auto* c = std::get_if<Component>(&*value))
                    result.layer = c->layer_id;
                result.bounds = bounds;
            }
            return result;
        };
        event.objects.push_back({e.op, {e.type, e.id}, impact,
                                 location(e.before, e.old_bbox), location(e.after, e.new_bbox)});
        event.impact = event.impact | impact;
    }
    for (const auto& dependent : cs.dependent_geometry) {
        event.old_bbox += dependent.old_bbox;
        event.new_bbox += dependent.new_bbox;
        event.objects.push_back({ChangeEntry::Op::Modify, dependent.ref, ChangeImpact::Geometry,
                                 {dependent.step, dependent.layer, dependent.old_bbox},
                                 {dependent.step, dependent.layer, dependent.new_bbox}});
    }
    return event;
}

void PcbDocument::dispatch_events() noexcept {
    std::unique_lock<std::mutex> lock(events_mutex_);
    if (dispatching_)
        return;
    dispatching_ = true;
    while (!pending_.empty()) {
        std::list<DocumentChanged> events;
        decltype(subscribers_) callbacks;
        try {
            callbacks = subscribers_;
        } catch (...) {
            break;
        }
        events.splice(events.end(), pending_);
        lock.unlock();
        for (const auto& event : events)
            for (const auto& item : callbacks)
                try {
                    item.second(event);
                } catch (...) {
                }
        lock.lock();
    }
    dispatching_ = false;
}

} // namespace easydrc::db

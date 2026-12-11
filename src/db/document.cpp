#include "document.hpp"

#include <algorithm>
#include <variant>

namespace easydrc::db {

PcbDocument::PcbDocument(PoolConfig config) : txn_(config) {
    access_->released = [this] { dispatch_events(); };
}

PcbDocument::~PcbDocument() {
    if (access_)
        access_->released = nullptr;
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
        event.objects.push_back({e.op, {e.type, e.id}});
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
                if (a.location != b.location || a.rotation_deg != b.rotation_deg || a.mirror != b.mirror)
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
        event.impact = event.impact | impact;
    }
    return event;
}

void PcbDocument::dispatch_events() noexcept {
    std::list<PendingEvent> events;
    std::map<Subscription, std::function<void(const DocumentChanged&)>> callbacks;
    try {
        {
            std::lock_guard<std::mutex> lock(events_mutex_);
            events.splice(events.end(), pending_);
            callbacks = subscribers_;
        }
        for (const auto& event : events)
            for (const auto& item : callbacks) {
                try {
                    item.second(event.change);
                } catch (...) {
                }
            }
    } catch (...) {
    }
}

} // namespace easydrc::db

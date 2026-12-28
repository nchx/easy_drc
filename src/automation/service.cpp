#include "service.hpp"
#include "db/feature_bounds.hpp"
#include "dfm/ops/geometry.hpp"
#include "io/odb_importer.hpp"
#include <QFileInfo>
#include <QStandardPaths>
#include <charconv>

namespace easydrc::ipc {
namespace {
using db::EntityType;
void error(Response& out, const std::string& code, const std::string& message) {
    out.Clear();
    out.mutable_error()->set_code(code);
    out.mutable_error()->set_message(message);
}
const std::vector<db::EntityId>& ids(const db::ReadView& v, EntityType type) {
    static const std::vector<db::EntityId> empty;
    auto list = v.by_type(type);
    return list ? *list : empty;
}
std::string key(const std::string& scope, EntityType type, db::EntityId id) {
    return scope + "/" + db::to_string(type) + ":" + id.to_string();
}
db::EntityId parseId(const std::string& text) {
    db::EntityId id;
    const auto start = text.find(':');
    const auto end = text.data() + text.size();
    if (start != std::string::npos) {
        auto slot = std::from_chars(text.data() + start + 1, end, id.slot);
        if (slot.ptr != end && *slot.ptr == '.')
            std::from_chars(slot.ptr + 1, end, id.generation);
    }
    return id;
}
template<class T>
const T& lookup(const db::ReadView& v, db::EntityId step, const std::string& scope,
                EntityType type, const std::string& text) {
    auto id = parseId(text);
    auto p = id.valid() && key(scope, type, id) == text ? v.find<T>(id) : nullptr;
    require(p && p->header.definition_id == step, "OBJECT_NOT_FOUND", "Parent not in bound Step");
    return *p;
}
void describe(const Target& t, Project& out) {
    auto v = t.doc->read();
    require(v.valid(), "DOCUMENT_CLOSED", "Document closed");
    out.set_id(t.doc->session_id());
    out.set_name(t.name);
    out.set_active(t.active);
    out.set_dirty(t.doc->dirty());
    out.set_unknown_records(t.unknownRecords);
    out.set_revision(v.revision());
    for (auto id : ids(v, EntityType::StepDefinition)) {
        auto s = v.find<db::StepDefinition>(id);
        out.add_steps(s->name);
        if (id == t.step) out.set_step(s->name);
    }
}
void point(Point* target, db::Point p) {
    target->set_x(p.x());
    target->set_y(p.y());
}
void object(const db::ReadView& v, db::EntityId step, const std::string& scope, db::EntityRef ref, Object& o) {
    o.set_id(key(scope, ref.type, ref.id));
    o.set_type(db::to_string(ref.type));
    o.set_conflict(v.net_conflict(ref));
    auto get = [&](auto* p) -> const auto& {
        require(p && p->header.definition_id == step, "INCOMPLETE_INPUT", "Missing or foreign member");
        return *p;
    };
    auto layer = [&](db::EntityId id) {
        if (auto l = v.find<db::LayerDefinition>(id)) o.set_layer(l->name);
    };
    auto feature = [&](const db::FeatureHeader& h) {
        o.set_layer(h.layer);
        if (h.net) o.set_net(*h.net);
        o.set_negative(h.polarity == db::Polarity::Negative);
    };
    switch (ref.type) {
    case EntityType::Component: {
        const auto& c = get(v.find<db::Component>(ref.id));
        o.set_name(c.refdes);
        layer(c.layer_id);
        point(o.mutable_position(), c.location);
        break;
    }
    case EntityType::Pin: {
        const auto& p = get(v.find<db::Pin>(ref.id));
        o.set_name(p.name);
        o.set_component_id(key(scope, EntityType::Component, p.component_id));
        if (p.net_known) o.set_net(p.net);
        point(o.mutable_position(), p.location);
        break;
    }
    case EntityType::Drill: {
        const auto& d = get(v.find<db::Drill>(ref.id));
        point(o.mutable_position(), d.location);
        if (d.diameter_mm > 0) o.set_diameter_mm(d.diameter_mm);
        o.set_start_layer(d.start_layer);
        o.set_end_layer(d.end_layer);
        o.set_span_confirmed(d.span_confirmed);
        o.set_plating(d.plating == db::Plating::Plated ? "plated" :
                      d.plating == db::Plating::Unplated ? "unplated" : "unknown");
        break;
    }
    case EntityType::LineStroke: {
        const auto& l = get(v.find<db::LineStroke>(ref.id));
        feature(l.header);
        point(o.mutable_position(), l.seg.p1());
        point(o.mutable_end(), l.seg.p2());
        o.set_width_mm(db::circular_width(l.width_mm, v.find<db::SymbolDefinition>(l.symbol_id)));
        break;
    }
    case EntityType::ArcStroke: {
        const auto& a = get(v.find<db::ArcStroke>(ref.id));
        feature(a.header);
        point(o.mutable_position(), a.arc.start);
        point(o.mutable_end(), a.arc.end);
        point(o.mutable_center(), a.arc.center);
        o.set_clockwise(a.arc.clockwise);
        o.set_width_mm(db::circular_width(a.width_mm, v.find<db::SymbolDefinition>(a.symbol_id)));
        break;
    }
    case EntityType::Flash: {
        const auto& f = get(v.find<db::Flash>(ref.id));
        feature(f.header);
        point(o.mutable_position(), f.location);
        o.set_name(f.symbol_name);
        break;
    }
    case EntityType::Surface: feature(get(v.find<db::Surface>(ref.id)).header); break;
    case EntityType::TextGraphic: feature(get(v.find<db::TextGraphic>(ref.id)).header); break;
    case EntityType::NetIntent: o.set_name(get(v.find<db::NetIntent>(ref.id)).net_name); break;
    default: throw Failure{"INCOMPLETE_INPUT", "Unsupported object type"};
    }
}
} // namespace

db::EntityRef parseObject(const std::string& scope, const std::string& text) {
    const auto id = parseId(text);
    if (id.valid() && text.size() > scope.size()) {
        const auto start = scope.size() + 1;
        const auto typeName = std::string_view(text).substr(start, text.find(':') - start);
        for (auto type : {EntityType::Component, EntityType::Pin, EntityType::Drill, EntityType::LineStroke,
                          EntityType::ArcStroke, EntityType::Flash, EntityType::Surface, EntityType::NetIntent,
                          EntityType::TextGraphic}) {
            if (typeName == db::to_string(type) && key(scope, type, id) == text)
                return {type, id};
        }
    }
    throw Failure{"OBJECT_NOT_FOUND", "Unknown object in this context"};
}

void writeDistance(const dfm::Measurement& d, Distance& out) {
    out.set_value_mm(d.value * db::kQ_MM);
    out.set_ax_mm(d.a.x() * db::kQ_MM);
    out.set_ay_mm(d.a.y() * db::kQ_MM);
    out.set_bx_mm(d.b.x() * db::kQ_MM);
    out.set_by_mm(d.b.y() * db::kQ_MM);
}

db::ReadView Service::snapshot(const std::string& contextId) const {
    require(!context_.id().empty() && contextId == context_.id(), "CONTEXT_EXPIRED", "Bind again");
    auto doc = bound_.lock();
    require(doc && doc->state() == db::DocumentAccess::State::Open, "DOCUMENT_CLOSED", "Document closed");
    auto v = doc->read();
    require(v.revision() == context_.revision(), "REVISION_CONFLICT", "Design changed, bind again");
    return v;
}

void Service::query(const Query& q, Page& page) const {
    auto v = snapshot(q.context_id());
    auto step = v.find<db::StepDefinition>(step_);
    require(q.limit() > 0 && q.limit() <= 2048, "INVALID_ARGUMENT", "Page size must be 1..2048");
    // Offset indexes the underlying sequence, even with a prefix filter.
    auto visit = [&](const auto& list, auto append) {
        size_t i = q.offset();
        unsigned count = 0;
        while (i < list.size() && count < q.limit() && i - q.offset() < 8192) {
            if (append(list[i])) ++count;
            ++i;
        }
        if (i < list.size()) page.set_next_offset(i);
    };
    switch (q.kind()) {
    case Query::LAYERS:
        visit(ids(v, EntityType::LayerDefinition), [&](auto id) {
            auto l = v.find<db::LayerDefinition>(id);
            auto item = page.add_layers();
            item->set_id(key(context_.id(), EntityType::LayerDefinition, id));
            item->set_name(l->name);
            item->set_type(db::layer_type_name(l->matrix_type));
            item->set_row(l->row);
            item->set_negative(l->polarity == db::Polarity::Negative);
            return true;
        });
        break;
    case Query::STACKUP:
        visit(step->layer_stack, [&](const db::LayerStackSlice& slice) {
            auto item = page.add_stackup();
            item->set_name(slice.layer_name);
            item->set_type(db::layer_type_name(slice.layer_type));
            item->set_row(slice.row);
            if (slice.thickness_confirmed) item->set_thickness_mm(slice.thickness_mm);
            if (step->thickness_confirmed) {
                item->set_top_z_mm(slice.top_z_mm);
                item->set_bottom_z_mm(slice.bottom_z_mm);
            }
            return true;
        });
        break;
    case Query::NETS:
        visit(ids(v, EntityType::NetIntent), [&](auto id) {
            auto n = v.find<db::NetIntent>(id);
            if (n->header.definition_id != step_ || n->net_name.compare(0, q.prefix().size(), q.prefix())) return false;
            auto item = page.add_nets();
            item->set_id(key(context_.id(), EntityType::NetIntent, id));
            item->set_name(n->net_name);
            item->set_complete(n->complete);
            item->set_member_count(n->members.size());
            return true;
        });
        break;
    case Query::MEMBERS: {
        const auto& net = lookup<db::NetIntent>(v, step_, context_.id(), EntityType::NetIntent, q.parent_id());
        visit(net.members, [&](const db::NetMember& m) {
            auto item = page.add_objects();
            object(v, step_, context_.id(), {m.object_type, m.object_id}, *item);
            item->set_via(m.via);
            item->set_conflict(m.conflict || item->conflict());
            return true;
        });
        break;
    }
    case Query::COMPONENTS:
        visit(ids(v, EntityType::Component), [&](auto id) {
            if (v.find<db::Component>(id)->header.definition_id != step_) return false;
            object(v, step_, context_.id(), {EntityType::Component, id}, *page.add_objects());
            return true;
        });
        break;
    case Query::PINS: {
        const auto& c = lookup<db::Component>(v, step_, context_.id(), EntityType::Component, q.parent_id());
        visit(v.pins_for_component(c.header.id), [&](auto id) {
            object(v, step_, context_.id(), {EntityType::Pin, id}, *page.add_objects());
            return true;
        });
        break;
    }
    case Query::DRILLS:
        if (auto drills = v.drills_of(step_)) visit(*drills, [&](auto id) {
            object(v, step_, context_.id(), {EntityType::Drill, id}, *page.add_objects());
            return true;
        });
        break;
    case Query::SELECTION:
        require(selection_.has_value(), "NO_SELECTION_SNAPSHOT", "Bind with capture_selection=True");
        visit(*selection_, [&](auto ref) {
            object(v, step_, context_.id(), ref, *page.add_objects());
            return true;
        });
        break;
    default: throw Failure{"INVALID_ARGUMENT", "Unknown query"};
    }
}

void Service::control(const Action& input, Receipt& out) {
    require(bool(control_), "ACCESS_DENIED", "Desktop control is disabled");
    auto q = input;
    if (q.op() == Action::COMMIT) {
        require(!q.preview_id().empty() && q.preview_id() == preview_.preview_id() &&
                q.context_id() == preview_.context_id(), "PREVIEW_EXPIRED", "Preview the edit first");
        q = preview_;
        q.set_op(Action::COMMIT);
    }
    std::vector<db::EntityRef> refs;
    {
        auto v = snapshot(q.context_id());
        auto target = [&](const std::string& text) {
            const auto ref = parseObject(context_.id(), text);
            require(ref.type != EntityType::TextGraphic, "OBJECT_NOT_FOUND", "Unsupported desktop target");
            Object item;
            object(v, step_, context_.id(), ref, item);
            refs.push_back(ref);
        };
        switch (q.op()) {
        case Action::PREVIEW_WIDTH:
        case Action::COMMIT:
            require(q.width_mm() >= db::kQ_MM && q.width_mm() <= 100, "INVALID_ARGUMENT", "Width outside 2 nm .. 100 mm");
            target(q.object_id());
            require(refs.front().type == EntityType::LineStroke, "UNSUPPORTED_SCOPE", "Expected a straight track");
            break;
        case Action::LOCATE:
        case Action::HIGHLIGHT: target(q.object_id()); break;
        case Action::PUBLISH:
            require(!q.title().empty() && q.title().size() <= 256 && q.findings_size() && q.findings_size() <= 256,
                    "INVALID_ARGUMENT", "Expected title and 1..256 findings");
            for (auto& f : q.findings()) {
                require(f.has_value() && std::isfinite(f.value()) && !f.metric().empty() && !f.unit().empty(),
                        "INVALID_ARGUMENT", "Expected metric, finite value and unit");
                target(f.target_id());
            }
            break;
        case Action::CLEAR: case Action::UNDO: case Action::REDO: break;
        default: throw Failure{"INVALID_ARGUMENT", "Unknown desktop action"};
        }
    }
    out.set_id(db::DocSessionId::generate().to_string());
    control_(q, context_, step_, refs, out);
    if (q.op() == Action::PREVIEW_WIDTH) {
        preview_ = q;
        preview_.set_preview_id(out.id());
    } else if (q.op() == Action::COMMIT) preview_.Clear();
}

void Service::dispatch(const Request& request, Response& out) {
    if (request.has_hello()) {
        require(request.hello().major() == 1, "VERSION_MISMATCH", "Expected IPC v1");
        require(request.hello().token() == token_, "ACCESS_DENIED", "Incorrect instance token");
        ready_ = true;
        out.mutable_welcome()->set_major(1);
        out.mutable_welcome()->set_desktop(bool(desktop_));
        out.mutable_welcome()->set_dbu_nm(2);
        return;
    }
    require(ready_, "ACCESS_DENIED", "Handshake required");
    if (request.has_query()) return query(request.query(), *out.mutable_page());
    if (request.has_geometry()) return geometry(request.geometry(), *out.mutable_geometry());
    if (request.has_desktop()) return control(request.desktop(), *out.mutable_receipt());
    if (request.has_measure()) {
        const auto& m = request.measure();
        auto v = snapshot(m.context_id());
        const auto& a = lookup<db::LineStroke>(v, step_, context_.id(), EntityType::LineStroke, m.a());
        const auto& b = lookup<db::LineStroke>(v, step_, context_.id(), EntityType::LineStroke, m.b());
        require(a.header.layer_id.valid() && a.header.layer_id == b.header.layer_id,
                "UNSUPPORTED_SCOPE", "Two straight tracks on the same layer are required");
        auto d = dfm::measurePair(a.seg, b.seg, dfm::IntersectionMode::Continuous);
        writeDistance(d, *out.mutable_distance());
        return;
    }
    if (request.has_projects() || request.has_bind()) {
        auto targets = desktop_ ? desktop_(request.has_bind() ? &request.bind() : nullptr)
                                : std::vector<Target>{offline_};
        if (request.has_projects()) {
            auto list = out.mutable_projects();
            for (auto& t : targets) if (t.doc) describe(t, *list->add_items());
            return;
        }
        const auto& b = request.bind();
        for (auto& t : targets) {
            if (!t.doc || !(b.project_id().empty() ? t.active : b.project_id() == t.doc->session_id())) continue;
            auto v = t.doc->read();
            require(v.valid(), "DOCUMENT_CLOSED", "Document closed");
            auto step = t.step;
            if (!b.step().empty()) {
                step = {};
                for (auto id : ids(v, EntityType::StepDefinition))
                    if (QString::fromStdString(v.find<db::StepDefinition>(id)->name).compare(
                            QString::fromStdString(b.step()), Qt::CaseInsensitive) == 0) {
                        require(!step.valid(), "AMBIGUOUS_TARGET", "Multiple matching Steps");
                        step = id;
                    }
            }
            auto s = v.find<db::StepDefinition>(step);
            require(s, "STEP_NOT_FOUND", "Missing Step");
            if (b.capture_selection())
                require(desktop_ && t.active && step == t.step && !t.nestedSelection, "UNSUPPORTED_SCOPE",
                        "Selection requires the active desktop Step without nested occurrences");
            selection_.reset();
            regions_.reset();
            preview_.Clear();
            if (b.capture_selection()) selection_ = std::move(t.selection);
            bound_ = t.doc;
            step_ = step;
            context_.set_id(db::DocSessionId::generate().to_string());
            context_.set_project_id(t.doc->session_id());
            context_.set_step(s->name);
            context_.set_revision(v.revision());
            const auto instances = v.instances_of(step);
            context_.set_has_instances(instances && !instances->empty());
            *out.mutable_context() = context_;
            return;
        }
        throw Failure{"DOCUMENT_CLOSED", "Project unavailable"};
    }
    require(!desktop_, "ACCESS_DENIED", "This operation requires an offline engine");
    if (request.has_open()) {
        require(!offline_.doc, "BUSY", "Close the current document first");
        QFileInfo file(QString::fromStdString(request.open().path()));
        require(file.isAbsolute() && file.exists(), "INVALID_ARGUMENT", "Expected existing absolute input path");
        auto doc = std::make_shared<db::PcbDocument>();
        auto path = file.absoluteFilePath().toStdWString();
        auto cache = QFileInfo(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filesystemFilePath();
        auto result = file.isDir() ? io::import_odb_directory(*doc, path, "importer", {}, cache)
                                   : io::import_odb_archive(*doc, path, "importer", {}, cache);
        require(result.ok, "IMPORT_FAILED", result.error);
        offline_ = {doc, doc->read().root_step(), file.fileName().toStdString(), true, {}, false, result.unknown_records};
        describe(offline_, *out.mutable_projects()->add_items());
    } else if (request.has_close()) {
        worker_.reset();
        regions_.reset();
        if (offline_.doc) offline_.doc->close();
        offline_ = {};
        bound_.reset();
        context_.Clear();
        out.mutable_closed();
    } else if (request.has_check() || request.has_job()) {
        check(request, out);
    } else throw Failure{"INVALID_ARGUMENT", "Unknown action"};
}

std::string Service::handle(const std::string& frame) {
    Request request;
    Response out;
    try {
        require(request.ParseFromString(frame), "INVALID_ARGUMENT", "Malformed request");
        dispatch(request, out);
        require(out.ByteSizeLong() <= maxFrame, "LIMIT_EXCEEDED", "Response exceeds 64 MiB");
    } catch (const Failure& x) {
        error(out, x.code, x.message);
    } catch (const std::exception& x) {
        error(out, "INTERNAL_ERROR", x.what());
    }
    return out.SerializeAsString();
}
} // namespace easydrc::ipc

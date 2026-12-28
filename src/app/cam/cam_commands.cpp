#include "session/project_session.hpp"
#include "canvas.hpp"
#include "cam_geometry.hpp"
#include "db/feature_bounds.hpp"

#include <QUuid>
#include <algorithm>
#include <cmath>

namespace easydrc::app {
namespace {
using db::ChangeEntry;
using Shape = db::SymbolDefinition::Shape;

bool rectangle(const db::Surface& surface) {
    const auto& islands = surface.outline->islands();
    if (islands.size() != 1 || !islands.front().holes.empty() || islands.front().outer.size() != 4)
        return false;
    for (const auto& part : islands.front().outer) {
        const auto* e = std::get_if<db::Edge>(&part);
        if (!e || e->p1() == e->p2() || (e->p1().x() != e->p2().x() && e->p1().y() != e->p2().y()))
            return false;
    }
    return true;
}

QVariantMap arcPreview(const db::Arc& arc) {
    const auto [start, sweep] = arc.angles();
    return {{"center", cam::world(arc.center)}, {"radius", arc.radius() * db::kQ_MM},
            {"start", start}, {"sweep", sweep}, {"end", cam::world(arc.end)}};
}
} // namespace

bool ProjectSession::editableLayer(const db::LayerDefinition* layer) {
    if (!layer || !layer->valid) return false;
    using Type = db::LayerType;
    switch (layer->matrix_type) {
    case Type::Signal: case Type::PowerGround: case Type::Mixed:
    case Type::SolderMask: case Type::SolderPaste: case Type::SilkScreen:
        return true;
    default: return false;
    }
}

double ProjectSession::camPresetMm(double displayed) const {
    const auto mm = displayUnit().scaleFromMillimeters(displayed);
    if (mm < db::kQ_MM || !db::coord_quantizable(mm)) return 0;
    return db::coord_to_mm(db::round_mm_to_coord(mm));
}

QPointF ProjectSession::camPoint(QPointF mm) const {
    if (!db::coord_quantizable(mm.x()) || !db::coord_quantizable(mm.y())) return mm;
    return cam::world(cam::grid(mm));
}

QVariantMap ProjectSession::camArc(QPointF start, QPointF via, QPointF end) const try {
    return arcPreview(cam::threePoints(cam::grid(start), cam::grid(via), cam::grid(end)));
} catch (const std::exception& e) {
    return {{"error", QString::fromUtf8(e.what())}};
}

QVariantMap ProjectSession::camCenterArc(QPointF center, QPointF start, QPointF end, bool clockwise) const try {
    return arcPreview(cam::centered(cam::grid(center), cam::grid(start), cam::grid(end), clockwise));
} catch (const std::exception& e) {
    return {{"error", QString::fromUtf8(e.what())}};
}

QVariantMap ProjectSession::camSelection() const {
    if (!documentOpen() || !picked_ || pickedNet_.valid()) return {{"error", "请先选择可编辑的图形。"}};
    // Component overlays deliberately have no editable CAM objects.
    if (!picked_->components.empty()) return {{"error", "器件只读，可查看放置和封装信息。"}};
    if (!picked_->selectedPath.empty()) return {{"error", "请切换到子板 Step 后编辑，修改会应用到它的所有实例。"}};
    const auto& [ref, value] = *picked_->objects.begin();
    const auto snapshot = view();
    if (!editableLayer(snapshot.find<db::LayerDefinition>(snapshot.layer_id(pickedLayer_.toStdString()))))
        return {{"error", "仅支持铜、阻焊、锡膏和丝印图层。"}};
    if (!layers_.editable(layers_.rowOf(pickedLayer_))) return {{"error", "参考层只读，请设为工作层或参与层。"}};
    const auto unit = displayUnit();
    const auto key = QString::fromStdString(document_->session_id() + db::to_string(ref.type) + ref.id.to_string())
                     + revisionLabel() + unit.name + QString::number(selectionEpoch_);
    if (pickedCount() > 1) {
        QVariantMap batch{{"target", key}, {"kind", "batch"}, {"dx", 0.}, {"dy", 0.}};
        if (pickedPolarity_ >= 0) batch["negative"] = pickedPolarity_ == 1;
        // Batch width is meaningful only when every selected stroke has a circular brush.
        if (!(pickedKind_ & ~3) && std::all_of(picked_->symbols.begin(), picked_->symbols.end(),
                [](const auto& entry) { return entry.second.shape == Shape::Circle; }))
            batch["width"] = QString();
        return batch;
    }
    QVariantMap fields{{"target", key}, {"layer", pickedLayer_}, {"negative", pickedPolarity_ == 1}};
    auto position = [&](db::Point p) { fields["x"] = unit.length(p.x()); fields["y"] = unit.length(p.y()); };
    auto end = [&](db::Point p) { fields["x2"] = unit.length(p.x()); fields["y2"] = unit.length(p.y()); };
    auto stroke = [&](const auto& item) {
        const auto* symbol = snapshot.find<db::SymbolDefinition>(item.symbol_id);
        if (!symbol || symbol->shape == Shape::Circle)
            fields["width"] = unit.fromMillimeters(db::circular_width(item.width_mm, symbol));
    };
    if (auto* line = std::get_if<db::LineStroke>(&value)) {
        fields["kind"] = "line";
        position(line->seg.p1());
        end(line->seg.p2());
        stroke(*line);
    } else if (auto* arc = std::get_if<db::ArcStroke>(&value)) {
        fields["kind"] = "arc";
        position(arc->arc.center);
        fields["x1"] = unit.length(arc->arc.start.x());
        fields["y1"] = unit.length(arc->arc.start.y());
        end(arc->arc.end);
        fields["radius"] = unit.length(arc->arc.radius());
        const auto [start, sweep] = arc->arc.angles();
        fields["start"] = start * 180 / db::kPi;
        fields["sweep"] = sweep * 180 / db::kPi;
        stroke(*arc);
    } else if (auto* pad = std::get_if<db::Flash>(&value)) {
        position(pad->location);
        fields["rotation"] = pad->rotation_deg;
        const auto* s = snapshot.find<db::SymbolDefinition>(pad->symbol_id);
        if (s && s->shape != Shape::Outline) {
            fields["kind"] = s->shape == Shape::Circle ? "circle" : "pad";
            fields["width"] = unit.fromMillimeters(s->width_mm * pad->scale);
            if (s->shape == Shape::Rectangle) fields["height"] = unit.fromMillimeters(s->height_mm * pad->scale);
        } else {
            fields["kind"] = "custom";
            fields["scale"] = pad->scale;
        }
    } else if (auto* surface = std::get_if<db::Surface>(&value)) {
        if (surface->role != db::SurfaceRole::Artwork) return {{"error", "不能编辑板框。"}};
        if (rectangle(*surface)) {
            fields["kind"] = "rect";
            position(surface->bbox().p1());
            end(surface->bbox().p2());
        } else {
            fields["kind"] = "surface";
            fields["dx"] = fields["dy"] = 0.;
        }
    }
    return fields;
}

QString ProjectSession::automationWidth(db::EntityRef ref, double width, bool commit, double& previous) {
    if (const auto error = camEditError(); !error.isEmpty()) return error;
    std::vector<db::ChangeEntry> changes;
    {
        auto snapshot = view();
        auto value = snapshot.store().copy_payload(ref.id, ref.type);
        auto line = value ? std::get_if<db::LineStroke>(&*value) : nullptr;
        if (!line || line->header.definition_id != step_ ||
            !layers_.editable(layers_.rowOf(QString::fromStdString(line->header.layer)))) return "请先激活可编辑走线层。";
        auto symbol = snapshot.find<db::SymbolDefinition>(line->symbol_id);
        if (line->symbol_id.valid() && (!symbol || !symbol->decode_ok || symbol->shape != Shape::Circle))
            return "仅支持圆形光圈走线。";
        previous = db::circular_width(line->width_mm, symbol);
        line->width_mm = width;
        line->symbol_id = {};
        if (!cam::validBounds(db::payload_bbox(*value, snapshot.store()))) return "走线超出范围。";
        changes.push_back({db::ChangeEntry::Op::Modify, ref.id, ref.type, {}, std::move(value)});
    }
    if (!commit) return {};
    return commitCamChanges(std::move(changes), true);
}

QString ProjectSession::camEditError() const {
    if (!documentOpen()) return "请先打开工程。";
    if (dfmBusy() || board3DBusy()) return "请等待检查或建模完成后再编辑。";
    return {};
}

QString ProjectSession::finishCamEdit(const db::CommitResult& result, std::set<db::EntityRef> selection) {
    if (!result.ok) return "编辑失败：" + QString::fromStdString(result.error);
    refreshRevision(result.revision, std::move(selection));
    return {};
}

QString ProjectSession::commitCamChanges(std::vector<ChangeEntry> changes, bool selectResult) try {
    std::set<db::EntityRef> selection;
    if (selectResult) {
        // Resizing a pad can insert a symbol alongside the actual editable feature.
        for (const auto& change : changes)
            if (change.after && db::feature_header(*change.after)) selection.insert({change.type, change.id});
    }
    db::OperationKey key{document_->project_id(), "user", "cam", QUuid::createUuid().toString().toStdString()};
    return finishCamEdit(document_->commit(revision_, key, "user", std::move(changes)), std::move(selection));
} catch (const std::exception& error) {
    return QString::fromUtf8(error.what());
}

QString ProjectSession::camEdit(const QString& action, const QVariantMap& fields) try {
    if (const auto error = camEditError(); !error.isEmpty()) return error;
    if (action == "undo") return finishCamEdit(document_->undo());
    if (action == "redo") return finishCamEdit(document_->redo());
    std::vector<ChangeEntry> changes;
    const auto error = prepareCamChanges(action, fields, changes);
    return error.isEmpty() ? commitCamChanges(std::move(changes), false) : error;
} catch (const std::exception& error) {
    return QString::fromUtf8(error.what());
}

QString ProjectSession::applyCamFields(const QVariantMap& fields) {
    if (const auto error = camEditError(); !error.isEmpty()) return error;
    std::vector<ChangeEntry> changes;
    const auto error = prepareCamChanges("modify", fields, changes);
    return error.isEmpty() ? commitCamChanges(std::move(changes), true) : error;
}

void ProjectSession::previewCamFields(const QVariantMap& fields) {
    // Build the same geometry as the final edit, but only replace the selection overlay.
    std::shared_ptr<view::LayerInput> preview;
    std::vector<ChangeEntry> changes;
    if (!fields.isEmpty() && documentOpen() && picked_ &&
        prepareCamChanges("modify", fields, changes).isEmpty()) {
        preview = std::make_shared<view::LayerInput>();
        preview->root = step_;
        preview->symbols = picked_->symbols;
        const auto snapshot = view();
        for (auto& change : changes) {
            auto& value = *change.after;
            if (auto* symbol = std::get_if<db::SymbolDefinition>(&value)) {
                preview->symbols[change.id] = std::move(*symbol);
                continue;
            }
            if (const auto* pad = std::get_if<db::Flash>(&value); pad && !preview->symbols.count(pad->symbol_id)) {
                if (auto* symbol = snapshot.find<db::SymbolDefinition>(pad->symbol_id))
                    preview->symbols.emplace(pad->symbol_id, *symbol);
            }
            db::feature_header(value)->polarity = db::Polarity::Positive;
            preview->objects.emplace(db::EntityRef{change.type, change.id}, std::move(value));
        }
    }
    if (!preview && !camPreview_) return;
    camPreview_ = std::move(preview);
    Q_EMIT camPreviewChanged();
}

} // namespace easydrc::app

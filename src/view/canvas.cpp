#include "canvas.hpp"
#include "db/feature_bounds.hpp"
#include "render_node.hpp"
#include <QPointer>

#include <cmath>

namespace easydrc::view {
Canvas::Canvas(QQuickItem* parent) : QQuickItem(parent) { setFlag(ItemHasContents); }
Canvas::~Canvas() { if (doc_) doc_->unsubscribe(subscription_); }

void Canvas::bind(std::shared_ptr<db::PcbDocument> doc, db::EntityId step, std::string layer) {
    if (doc_) doc_->unsubscribe(subscription_);
    relay_.reset();
    doc_ = std::move(doc);
    step_ = step;
    layer_ = std::move(layer);
    changed_.clear();
    pendingChanges_.clear();
    source_ = {};
    pending_ = {};
    rebuild_ = true;
    boardCenter_ = {};
    hasBoardCenter_ = false;
    if (doc_) {
        relay_ = std::shared_ptr<QObject>(new QObject, [](QObject* object) { object->deleteLater(); });
        const std::weak_ptr<QObject> weak = relay_;
        const QPointer<Canvas> self(this);
        subscription_ = doc_->subscribe([weak,self](const db::DocumentChanged& event) {
            if (auto relay = weak.lock()) {
                QMetaObject::invokeMethod(relay.get(), [weak,self,event] {
                    if (!self || weak.expired() || weak.lock() != self->relay_) return;
                    if (event.new_revision <= self->notifiedRevision_) return;
                    self->rebuild_ |= event.replaced || self->notifiedRevision_ != event.base_revision;
                    self->notifiedRevision_ = event.new_revision;
                    for (const auto& change : event.objects) {
                        if (db::has_impact(change.impact, db::ChangeImpact::Geometry) ||
                            db::has_impact(change.impact, db::ChangeImpact::Layers) ||
                            db::has_impact(change.impact, db::ChangeImpact::Board))
                            self->changed_.insert(change.ref);
                        self->rebuild_ |= change.ref.type == db::EntityType::StepDefinition ||
                                          change.ref.type == db::EntityType::StepInstance ||
                                          change.ref.type == db::EntityType::LayerDefinition ||
                                          (change.ref.type == db::EntityType::Surface &&
                                           db::has_impact(change.impact, db::ChangeImpact::Board));
                    }
                    if (self->rebuild_ || !self->changed_.empty()) self->collect();
                }, Qt::QueuedConnection);
            }
        });
        collect();
    } else {
        notifiedRevision_ = 0;
        refreshFilm(false);
        update();
    }
}

void Canvas::collect() {
    LayerInput input;
    if (!doc_ || doc_->state() != db::DocumentAccess::State::Open)
        return;
    bool full = rebuild_;
    try {
        const auto view = doc_->read();
        full |= notifiedRevision_ != view.revision();
        notifiedRevision_ = view.revision();
        const auto board_box = db::board_feature_bounds(view, step_);
        hasBoardCenter_ = !board_box.empty();
        if (hasBoardCenter_) {
            boardCenter_ = QPointF(
                (db::coord_to_mm(board_box.left()) +
                 db::coord_to_mm(board_box.right())) /
                    2.0,
                (db::coord_to_mm(board_box.bottom()) +
                 db::coord_to_mm(board_box.top())) /
                    2.0);
        }
        input = readLayer(view, step_, layer_, full ? nullptr : &changed_);
    } catch (const std::runtime_error&) {
        if (doc_->state() == db::DocumentAccess::State::Open) throw;
        return;
    }

    if (full) {
        source_ = std::move(input);
        pending_ = {};
        pendingChanges_.clear();
        ++sourceEpoch_;
    } else {
        for (auto ref : changed_) {
            pendingChanges_.insert(ref);
            source_.objects.erase(ref);
            pending_.objects.erase(ref);
        }
        for (auto id : input.changedSymbols) {
            source_.symbols.erase(id);
            pending_.symbols.erase(id);
            pending_.changedSymbols.insert(id);
        }
        for (const auto& [id, symbol] : input.symbols)
            source_.symbols.insert_or_assign(id, symbol);
        for (auto& [id, symbol] : input.symbols)
            pending_.symbols.insert_or_assign(id, std::move(symbol));
        for (const auto& [ref, value] : input.objects)
            source_.objects.insert_or_assign(ref, value);
        for (auto& [ref, value] : input.objects)
            pending_.objects.insert_or_assign(ref, std::move(value));
    }
    changed_.clear();
    rebuild_ = false;
    refreshFilm(source_.negative);
    update();
}

void Canvas::refreshFilm(bool negative) {
    if (negative != negative_) { negative_ = negative; Q_EMIT filmChanged(); }
}
void Canvas::camera(QPointF center, double zoom) {
    const auto next = std::clamp(zoom, 0.001, 1000000.0);
    if (center == center_ && qFuzzyCompare(next, zoom_))
        return;
    center_ = center;
    zoom_ = next;
    Q_EMIT viewChanged();
    update();
}
void Canvas::setMirrored(bool mirrored) {
    if (mirrored_ == mirrored)
        return;
    mirrored_ = mirrored;
    Q_EMIT viewChanged();
    update();
}
QPointF Canvas::worldAt(QPointF pixel) const {
    const double x = pixel.x() - width() / 2;
    return center_ + QPointF(mirrored_ ? -x : x, height() / 2 - pixel.y()) / zoom_;
}
QPointF Canvas::screenAt(QPointF point) const {
    const auto delta = (point - center_) * zoom_;
    return QPointF(width() / 2 + (mirrored_ ? -delta.x() : delta.x()), height() / 2 - delta.y());
}
void Canvas::pan(double dx, double dy) {
    camera(center_ + QPointF(mirrored_ ? dx : -dx, dy) / zoom_, zoom_);
}
QPointF Canvas::boardCenter() const {
    return hasBoardCenter_ ? boardCenter_ : center_;
}
void Canvas::zoomCentered(double factor) {
    if (!std::isfinite(factor) || factor <= 0.0)
        return;
    camera(boardCenter(), zoom_ * factor);
}
QSGNode* Canvas::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<RenderNode*>(old);
    if (!doc_ || doc_->state() != db::DocumentAccess::State::Open) { delete node; return nullptr; }
    if (!node || syncedEpoch_ != sourceEpoch_) {
        delete node;
        node = new RenderNode(window());
        node->counter = bytes_;
        node->replaceLayer(source_);
        syncedEpoch_ = sourceEpoch_;
    } else if (!pendingChanges_.empty()) {
        node->updateLayer(std::move(pending_), std::move(pendingChanges_));
    }
    pending_ = {};
    pendingChanges_.clear();
    node->center = center_;
    node->scale = zoom_;
    node->mirrored = mirrored_;
    node->itemSize = size();
    node->markDirty(QSGNode::DirtyMaterial);
    return node;
}
}

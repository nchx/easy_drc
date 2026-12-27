#include "canvas.hpp"
#include "db/feature_bounds.hpp"
#include "render_node.hpp"
#include <QPointer>
#include <QQuickWindow>
#include <QElapsedTimer>
#include <QThreadPool>

#include <cmath>

namespace easydrc::view {
namespace {
// GUI-thread scheduling hint only. A stale hint falls back to RenderNode's
// revision-checked lookup and never authorizes reuse or retains geometry.
struct PackedHint {
    QPointer<QQuickWindow> window;
    std::weak_ptr<db::PcbDocument> document;
    db::EntityId step;
    db::RevisionId revision{};
    std::string layer;
};
thread_local PackedHint lastPacked;
}
Canvas::Canvas(QQuickItem* parent) : QQuickItem(parent) { setFlag(ItemHasContents); }
Canvas::~Canvas() {
    if (doc_) doc_->unsubscribe(subscription_);
    if (source_ && source_->objects.size() >= 512)
        QThreadPool::globalInstance()->start([retired=std::move(source_)] {});
}

void Canvas::bind(std::shared_ptr<db::PcbDocument> doc, db::EntityId step, std::string layer) {
    if (doc_) doc_->unsubscribe(subscription_);
    relay_.reset();
    ++captureEpoch_;
    prepared_.reset();
    metrics_->collecting = metrics_->uploading = false;
    metrics_->captureNs = metrics_->compileNs = metrics_->uploadNs = metrics_->drawNs = 0;
    metrics_->uploadFrames = metrics_->peakBytes = 0;
    metrics_->poolHits = metrics_->cacheHits = metrics_->completedFrames = 0;
    metrics_->poolBytes = metrics_->cachedMeshBytes = 0;
    doc_ = std::move(doc);
    step_ = step;
    layer_ = std::move(layer);
    changed_.clear();
    pendingChanges_.clear();
    // A large map can itself take milliseconds to destroy during layer switching.
    if (source_ && source_->objects.size() >= 512)
        QThreadPool::globalInstance()->start([retired=std::move(source_)] {});
    source_ = {};
    componentOverlay_ = updateComponentOverlay(*this, componentOverlay_, nullptr, false);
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
                                          change.ref.type == db::EntityType::Component ||
                                          change.ref.type == db::EntityType::Pin ||
                                          change.ref.type == db::EntityType::FootprintDefinition ||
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

void Canvas::captureAsync() {
    const auto epoch = ++captureEpoch_;
    metrics_->collecting = true;
    const std::weak_ptr<QObject> weak = relay_;
    const bool mayHit=lastPacked.window==window() && lastPacked.document.lock()==doc_ &&
        lastPacked.step==step_ && lastPacked.revision==notifiedRevision_ && lastPacked.layer==layer_;
    QThreadPool::globalInstance()->start([weak,epoch,mayHit,doc=doc_,step=step_,layer=layer_,self=QPointer<Canvas>(this)] {
        if (weak.expired()) return;
        QElapsedTimer timer;
        timer.start();
        LayerInput data;
        db::Box box;
        db::RevisionId revision = 0;
        bool ok = false;
        try {
            const auto view = doc->read();
            revision = view.revision();
            box = db::board_feature_bounds(view,step);
            data = readLayer(view,step,layer);
            ok = true;
        } catch (...) {
            qWarning("PCB layer capture interrupted");
        }
        // No read token during tessellation. Leave candidates for the window's
        // packed-layer cache to RenderNode, which can avoid compiling them at all.
        const auto elapsed=timer.nsecsElapsed();
        std::shared_ptr<LayerCache> prepared;
        qint64 compileNs=0;
        if (!mayHit && ok && !weak.expired()) {
            timer.restart();
            try {
                prepared=std::make_shared<LayerCache>();
                prepared->prepare2D(data);
                if (weak.expired()) return;
                compileNs=timer.nsecsElapsed();
            } catch (...) {
                prepared.reset(); // keep the original asynchronous retry path
            }
        }
        if (auto relay = weak.lock()) {
            QMetaObject::invokeMethod(relay.get(),[weak,epoch,self,revision,box,ok,elapsed,compileNs,prepared=std::move(prepared),
                                                   data=std::move(data)]() mutable {
                if (!self || weak.expired() || self->captureEpoch_ != epoch) return;
                self->metrics_->collecting = false;
                if (!ok || self->doc_->state()!=db::DocumentAccess::State::Open) return;
                if (self->notifiedRevision_ > revision) { self->collect(); return; }
                self->notifiedRevision_ = revision;
                self->metrics_->captureNs = elapsed;
                self->publish(std::move(data),box,true);
                if (self->captureEpoch_==epoch && prepared) {
                    if (prepared->packedCount()>=128 && self->source_ && self->source_->objects.size()<=8192)
                        lastPacked={self->window(),self->doc_,self->step_,revision,self->layer_};
                    self->prepared_=std::move(prepared);
                    self->metrics_->compileNs=compileNs;
                    ++self->metrics_->initialJobs;
                }
            },Qt::QueuedConnection);
        }
    });
    update();
}

void Canvas::collect() {
    LayerInput input;
    if (!doc_ || doc_->state() != db::DocumentAccess::State::Open)
        return;
    if (metrics_->collecting) return; // completion will recheck the notified revision
    QElapsedTimer timer;
    timer.start();
    db::Box box;
    bool full = rebuild_;
    try {
        const auto view = doc_->read();
        full |= notifiedRevision_ != view.revision();
        notifiedRevision_ = view.revision();
        if (full) {
            const auto* named = view.by_layer(step_,layer_);
            const auto id = view.layer_id(layer_);
            const auto* indexed = view.by_layer(step_,id);
            const auto* components = view.components_by_layer(step_,id);
            const auto* children = view.instances_of(step_);
            if ((named && named->size()>=512) || (indexed && indexed->size()>=512) ||
                (components && components->size()>=512) || (children && !children->empty())) {
                rebuild_ = true;
                if (const auto* definition=view.find<db::LayerDefinition>(id))
                    refreshFilm(definition->polarity==db::Polarity::Negative);
                captureAsync();
                return;
            }
        }
        box = db::board_feature_bounds(view,step_);
        input = readLayer(view, step_, layer_, full ? nullptr : &changed_);
    } catch (const std::runtime_error&) {
        if (doc_->state() == db::DocumentAccess::State::Open) throw;
        return;
    }

    metrics_->captureNs = timer.nsecsElapsed();
    publish(std::move(input),box,full);
}

void Canvas::publish(LayerInput input, db::Box box, bool full) {
    hasBoardCenter_ = !box.empty();
    if (hasBoardCenter_) {
        boardCenter_ = QPointF((db::coord_to_mm(box.left())+db::coord_to_mm(box.right()))/2,
                               (db::coord_to_mm(box.bottom())+db::coord_to_mm(box.top()))/2);
    }
    prepared_.reset();
    if (full) {
        source_ = std::make_shared<LayerInput>(std::move(input));
        componentOverlay_ = updateComponentOverlay(*this, componentOverlay_, source_.get(), false);
        pending_ = {};
        pendingChanges_.clear();
        ++sourceEpoch_;
    } else {
        // A background compiler can still be reading the previous snapshot.
        if (!source_.unique()) source_ = std::make_shared<LayerInput>(*source_);
        for (auto ref : changed_) {
            pendingChanges_.insert(ref);
            source_->objects.erase(ref);
            pending_.objects.erase(ref);
        }
        for (auto id : input.changedSymbols) {
            source_->symbols.erase(id);
            pending_.symbols.erase(id);
            pending_.changedSymbols.insert(id);
        }
        for (const auto& [id, symbol] : input.symbols)
            source_->symbols.insert_or_assign(id, symbol);
        for (auto& [id, symbol] : input.symbols)
            pending_.symbols.insert_or_assign(id, std::move(symbol));
        for (const auto& [ref, value] : input.objects)
            source_->objects.insert_or_assign(ref, value);
        for (auto& [ref, value] : input.objects)
            pending_.objects.insert_or_assign(ref, std::move(value));
    }
    changed_.clear();
    rebuild_ = false;
    refreshFilm(source_->negative);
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
void Canvas::showSelection(std::shared_ptr<LayerInput> input) {
    if (source_ == input) return;
    source_ = std::move(input);
    componentOverlay_ = updateComponentOverlay(*this, componentOverlay_, source_.get(), true);
    ++sourceEpoch_;
    update();
}

QSGNode* Canvas::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<RenderNode*>(old);
    if (!source_ || (doc_ && doc_->state() != db::DocumentAccess::State::Open)) { delete node; return nullptr; }
    if (!node || syncedEpoch_ != sourceEpoch_) {
        delete node;
        node = new RenderNode(window());
        node->counter = bytes_;
        node->metrics = metrics_;
        node->owner = this;
        if (doc_) node->enableReuse({doc_,notifiedRevision_,step_,layer_});
        if (prepared_) node->adoptPrepared(std::move(*prepared_),source_->objects.size()<=8192 && source_->children.empty());
        else node->replaceLayer(source_);
        prepared_.reset();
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

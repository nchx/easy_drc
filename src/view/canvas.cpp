#include "canvas.hpp"
#include "render_node.hpp"
#include <QPointer>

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
    rebuild_ = true;
    if (doc_) {
        relay_ = std::shared_ptr<QObject>(new QObject, [](QObject* object) { object->deleteLater(); });
        const std::weak_ptr<QObject> weak = relay_;
        const QPointer<Canvas> self(this);
        subscription_ = doc_->subscribe([weak,self](const db::DocumentChanged& event) {
            if (auto relay = weak.lock()) {
                QMetaObject::invokeMethod(relay.get(), [weak,self,event] {
                    if (!self || weak.expired() || weak.lock() != self->relay_) return;
                    auto view = self->doc_->read();
                    self->rebuild_ |= event.replaced || self->notifiedRevision_ != event.base_revision;
                    self->notifiedRevision_ = event.new_revision;
                    for (auto& change : event.objects) self->changed_.insert(change.ref);
                    self->snapshot_ = std::move(view);
                    self->refreshFilm();
                    self->update();
                }, Qt::QueuedConnection);
            }
        });
        snapshot_ = doc_->read();
    } else snapshot_ = {};
    notifiedRevision_ = snapshot_.revision();
    refreshFilm();
    update();
}
void Canvas::refreshFilm() {
    bool negative = false;
    if (auto ids = snapshot_.by_type(db::EntityType::LayerDefinition))
        for (auto id : *ids) {
            auto* layer = snapshot_.find<db::LayerDefinition>(id);
            if (layer->name == layer_) negative = layer->polarity == db::Polarity::Negative;
        }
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
void Canvas::pan(double dx, double dy) { camera(center_ + QPointF(-dx,dy)/zoom_, zoom_); }
void Canvas::zoomAt(double x, double y, double factor) {
    const auto next = std::clamp(zoom_*factor, 0.001, 1000000.0);
    camera(center_ + QPointF(x-width()/2,height()/2-y)*(1/zoom_-1/next),next);
}
QSGNode* Canvas::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
    auto* node = static_cast<RenderNode*>(old);
    if (!doc_) { delete node; return nullptr; }
    if (!node || rebuild_ || notifiedRevision_ != snapshot_.revision()) {
        delete node;
        node = new RenderNode(window());
        node->counter = bytes_;
        node->cache.reset(snapshot_, step_, layer_);
    } else node->cache.update(snapshot_, changed_);
    changed_.clear();
    rebuild_ = false;
    node->center = center_;
    node->scale = zoom_;
    node->itemSize = size();
    node->markDirty(QSGNode::DirtyMaterial);
    return node;
}
}

#pragma once
#include "layer_cache.hpp"
#include <QQuickItem>
#include <set>

namespace easydrc::view {
class Canvas : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool negativeFilm READ negativeFilm NOTIFY filmChanged)
    Q_PROPERTY(QPointF center READ center WRITE setCenter NOTIFY viewChanged)
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY viewChanged)
    Q_PROPERTY(bool mirrored READ mirrored WRITE setMirrored NOTIFY viewChanged)
public:
    explicit Canvas(QQuickItem* parent = nullptr);
    ~Canvas() override;
    void bind(std::shared_ptr<db::PcbDocument> doc, db::EntityId step, std::string layer);
    bool negativeFilm() const { return negative_; }
    QPointF center() const { return center_; }
    double zoom() const { return zoom_; }
    bool mirrored() const { return mirrored_; }
    void setMirrored(bool mirrored);
    void setCenter(QPointF center) { camera(center, zoom_); }
    void setZoom(double zoom) { camera(center_, zoom); }
    void camera(QPointF center, double zoom);
    Q_INVOKABLE void pan(double dx, double dy);
    Q_INVOKABLE void zoomCentered(double factor);
    Q_INVOKABLE QPointF boardCenter() const;
    Q_INVOKABLE QPointF worldAt(QPointF pixel) const;
    Q_INVOKABLE QPointF screenAt(QPointF point) const;
    quint64 uploadedBytes() const { return bytes_->load(); }
    const RenderMetrics& renderMetrics() const { return *metrics_; }
    void setFastLoadForTests(bool enabled) { fastLoad_ = enabled; }
    void setResourceReuseForTests(bool enabled) { reuse_ = enabled; }
    void setReferenceRenderingForTests(bool value) {
        reference_ = value;
        ++sourceEpoch_;
        update();
    }
Q_SIGNALS:
    void filmChanged();
    void viewChanged();
protected:
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;
private:
    uint64_t captureEpoch_ = 0;
    void captureAsync();
    void publish(LayerInput input, db::Box box, bool full);
    void refreshFilm(bool negative);
    void collect();
    std::shared_ptr<db::PcbDocument> doc_;
    db::PcbDocument::Subscription subscription_{};
    std::shared_ptr<QObject> relay_;
    db::RevisionId notifiedRevision_ = 0;
    db::EntityId step_;
    std::string layer_;
    bool reference_ = false;
    bool reuse_ = true, fastLoad_ = true;
    std::shared_ptr<LayerCache> prepared_;
    std::shared_ptr<RenderMetrics> metrics_ = std::make_shared<RenderMetrics>();
    bool negative_ = false, rebuild_ = true;
    std::set<db::EntityRef> changed_, pendingChanges_;
    std::shared_ptr<LayerInput> source_;
    LayerInput pending_;
    uint64_t sourceEpoch_ = 0, syncedEpoch_ = 0;
    QPointF center_;
    QPointF boardCenter_;
    bool hasBoardCenter_ = false;
    double zoom_ = 10;
    bool mirrored_ = false;
    std::shared_ptr<std::atomic<quint64>> bytes_ = std::make_shared<std::atomic<quint64>>(0);
};
}

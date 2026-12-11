#pragma once
#include "db/document.hpp"
#include <QQuickItem>
#include <set>

namespace easydrc::view {
class Canvas : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool negativeFilm READ negativeFilm NOTIFY filmChanged)
    Q_PROPERTY(QPointF center READ center NOTIFY viewChanged)
    Q_PROPERTY(double zoom READ zoom NOTIFY viewChanged)
public:
    explicit Canvas(QQuickItem* parent = nullptr);
    ~Canvas() override;
    void bind(std::shared_ptr<db::PcbDocument> doc, db::EntityId step, std::string layer);
    bool negativeFilm() const { return negative_; }
    QPointF center() const { return center_; }
    double zoom() const { return zoom_; }
    void camera(QPointF center, double zoom);
    Q_INVOKABLE void pan(double dx, double dy);
    Q_INVOKABLE void zoomAt(double x, double y, double factor);
    quint64 uploadedBytes() const { return bytes_->load(); }
Q_SIGNALS:
    void filmChanged();
    void viewChanged();
protected:
    QSGNode* updatePaintNode(QSGNode*, UpdatePaintNodeData*) override;
private:
    void refreshFilm();
    std::shared_ptr<db::PcbDocument> doc_;
    db::PcbDocument::Subscription subscription_{};
    std::shared_ptr<QObject> relay_;
    db::ReadView snapshot_;
    db::RevisionId notifiedRevision_ = 0;
    db::EntityId step_;
    std::string layer_;
    bool negative_ = false, rebuild_ = true;
    std::set<db::EntityRef> changed_;
    QPointF center_;
    double zoom_ = 10;
    std::shared_ptr<std::atomic<quint64>> bytes_ = std::make_shared<std::atomic<quint64>>(0);
};
}

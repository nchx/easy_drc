#pragma once

#include "board3d/board.hpp"
#include "board_geometry.hpp"
#include "board_surface.hpp"

#include <QObject>
#include <QString>
#include <QVariantMap>

namespace easydrc::app {

class Board3DModelPresentation final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString stepName READ stepName NOTIFY presentationChanged)
    Q_PROPERTY(QString state READ state NOTIFY presentationChanged)
    Q_PROPERTY(QString status READ status NOTIFY presentationChanged)
    Q_PROPERTY(QString error READ error NOTIFY presentationChanged)
    Q_PROPERTY(bool building READ building NOTIFY presentationChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY presentationChanged)
    Q_PROPERTY(bool preview READ preview NOTIFY presentationChanged)
    Q_PROPERTY(bool stale READ stale NOTIFY presentationChanged)
    Q_PROPERTY(easydrc::view::BoardGeometry* geometry READ geometry NOTIFY geometryChanged)
    Q_PROPERTY(QQuick3DTextureData* topTextureData READ topTextureData
                   NOTIFY textureChanged)
    Q_PROPERTY(QQuick3DTextureData* bottomTextureData READ bottomTextureData
                   NOTIFY textureChanged)
    Q_PROPERTY(bool topTextureAvailable READ topTextureAvailable
                   NOTIFY textureChanged)
    Q_PROPERTY(bool bottomTextureAvailable READ bottomTextureAvailable
                   NOTIFY textureChanged)
    Q_PROPERTY(QVariantMap cameraState READ cameraState WRITE setCameraState
                   NOTIFY cameraStateChanged)

public:
    explicit Board3DModelPresentation(QObject* parent = nullptr);

    QString stepName() const { return stepName_; }
    QString state() const { return state_; }
    QString status() const { return status_; }
    QString error() const { return error_; }
    bool building() const { return building_; }
    bool ready() const { return ready_; }
    bool preview() const { return preview_; }
    bool stale() const { return stale_; }
    view::BoardGeometry* geometry() const { return geometry_; }
    QQuick3DTextureData* topTextureData() const { return topTexture_; }
    QQuick3DTextureData* bottomTextureData() const { return bottomTexture_; }
    bool topTextureAvailable() const;
    bool bottomTextureAvailable() const;
    QVariantMap cameraState() const { return cameraState_; }

    void setInfo(const QString& stepName, const QString& state,
                 const QString& status, const QString& error, bool building,
                 bool ready, bool preview, bool stale);
    void setResources(const board3d::BoardMeshPtr& mesh,
                      const view::BoardSurfaceImages& surfaces);
    void setCameraState(const QVariantMap& state);

Q_SIGNALS:
    void presentationChanged();
    void geometryChanged();
    void textureChanged();
    void cameraStateChanged();

private:
    QString stepName_;
    QString state_;
    QString status_;
    QString error_;
    bool building_ = false;
    bool ready_ = false;
    bool preview_ = false;
    bool stale_ = false;
    view::BoardGeometry* geometry_ = nullptr;
    view::BoardSurfaceTextureData* topTexture_ = nullptr;
    view::BoardSurfaceTextureData* bottomTexture_ = nullptr;
    qint64 topTextureCacheKey_ = 0;
    qint64 bottomTextureCacheKey_ = 0;
    QVariantMap cameraState_;
};

} // namespace easydrc::app

Q_DECLARE_METATYPE(easydrc::app::Board3DModelPresentation*)

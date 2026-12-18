#include "board3d/board_model_presentation.hpp"

namespace easydrc::app {
namespace {

bool sync_texture(view::BoardSurfaceTextureData& texture, bool available,
                  const QImage& image, qint64& displayed_cache_key) {
    if (available && !image.isNull()) {
        const qint64 cache_key = image.cacheKey();
        if (!texture.available() || displayed_cache_key != cache_key) {
            texture.setImage(image);
            displayed_cache_key = texture.available() ? cache_key : 0;
            return true;
        }
        return false;
    }

    if (texture.available() || displayed_cache_key != 0) {
        texture.clear();
        displayed_cache_key = 0;
        return true;
    }
    return false;
}

} // namespace

Board3DModelPresentation::Board3DModelPresentation(QObject* parent)
    : QObject(parent),
      geometry_(new view::BoardGeometry()),
      topTexture_(new view::BoardSurfaceTextureData()),
      bottomTexture_(new view::BoardSurfaceTextureData()) {
    geometry_->setParent(this);
    topTexture_->setParent(this);
    bottomTexture_->setParent(this);
}

bool Board3DModelPresentation::topTextureAvailable() const {
    return topTexture_ && topTexture_->available();
}

bool Board3DModelPresentation::bottomTextureAvailable() const {
    return bottomTexture_ && bottomTexture_->available();
}

void Board3DModelPresentation::setInfo(
    const QString& stepName, const QString& state, const QString& status,
    const QString& error, bool building, bool ready, bool preview, bool stale) {
    const bool changed = stepName_ != stepName || state_ != state ||
                         status_ != status || error_ != error ||
                         building_ != building || ready_ != ready ||
                         preview_ != preview || stale_ != stale;
    if (!changed)
        return;

    stepName_ = stepName;
    state_ = state;
    status_ = status;
    error_ = error;
    building_ = building;
    ready_ = ready;
    preview_ = preview;
    stale_ = stale;
    Q_EMIT presentationChanged();
}

void Board3DModelPresentation::setResources(
    const board3d::BoardMeshPtr& mesh,
    const view::BoardSurfaceImages& surfaces) {
    if (geometry_->boardMesh() != mesh) {
        geometry_->setBoardMesh(mesh);
        Q_EMIT geometryChanged();
    }

    const bool top_changed =
        sync_texture(*topTexture_, surfaces.topAvailable, surfaces.top,
                     topTextureCacheKey_);
    const bool bottom_changed =
        sync_texture(*bottomTexture_, surfaces.bottomAvailable, surfaces.bottom,
                     bottomTextureCacheKey_);
    if (top_changed || bottom_changed)
        Q_EMIT textureChanged();
}

void Board3DModelPresentation::setCameraState(const QVariantMap& state) {
    if (cameraState_ == state)
        return;
    cameraState_ = state;
    Q_EMIT cameraStateChanged();
}

} // namespace easydrc::app

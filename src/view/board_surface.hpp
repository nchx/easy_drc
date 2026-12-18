#pragma once

#include "board3d/board.hpp"
#include "layer_cache.hpp"

#include <QImage>
#include <QQuick3DTextureData>
#include <QSize>
#include <QStringList>

#include <vector>

namespace easydrc::view {

inline constexpr double kDefaultPixelsPerMm = 24.0;

enum class BoardSurfaceLayerRole {
    TopCopper,
    BottomCopper,
    TopSolderMask,
    BottomSolderMask,
    TopSilkscreen,
    BottomSilkscreen
};

struct BoardSurfaceLayer {
    BoardSurfaceLayerRole role = BoardSurfaceLayerRole::TopCopper;
    LayerInput input;
};

// capture_board_surface_input() runs under the document read lock. The
// returned LayerInput values own all geometry needed by the texture worker.
struct BoardSurfaceInput {
    board3d::BoardMeshPtr mesh;
    std::vector<BoardSurfaceLayer> layers;
    QStringList diagnostics;
};

struct BoardSurfaceOptions {
    double pixelsPerMm = kDefaultPixelsPerMm;
    int maxDimension = 4096;
    qint64 maxPixels = 16LL * 1024 * 1024;
};

struct BoardSurfaceImages {
    QImage top;
    QImage bottom;
    QSize size;
    double pixelsPerMm = 0.0;
    QStringList diagnostics;
    bool topAvailable = false;
    bool bottomAvailable = false;
};

// Selects outermost copper, solder-mask, and silkscreen layers by BOARD matrix
// type and ROW. It must be called while the supplied ReadView is valid.
BoardSurfaceInput capture_board_surface_input(
    const db::ReadView& view, db::EntityId step);

// Pure CPU work. Both images use the same board-space orientation: row 0 is
// the low-Y board edge, matching the geometry's UV v=0 convention. The bottom
// image is not mirrored; viewing it from below is the camera's responsibility.
// cancelled is polled between heavy raster stages and while drawing instances.
BoardSurfaceImages render_board_surfaces(
    const BoardSurfaceInput& input,
    const BoardSurfaceOptions& options = {},
    board3d::CancelCheck cancelled = {});

// Stable Quick 3D adapter owned by the UI thread. Background jobs produce
// BoardSurfaceImages by value, then the UI thread calls setImage()/clear().
class BoardSurfaceTextureData final : public QQuick3DTextureData {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY imageChanged)

public:
    explicit BoardSurfaceTextureData(QQuick3DObject* parent = nullptr);

    void setImage(const QImage& image);
    void clear();

    bool available() const { return available_; }

Q_SIGNALS:
    void imageChanged();

private:
    bool available_ = false;
};

} // namespace easydrc::view

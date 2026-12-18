#include "board_surface.hpp"

#include <QByteArray>
#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QThread>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <optional>
#include <tuple>

namespace easydrc::view {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMinimumPixelsPerMm = 1.0;
constexpr double kMaximumPixelsPerMm = 96.0;
constexpr int kMinimumTextureDimension = 32;
constexpr int kMaximumTextureDimension = 4096;
constexpr qint64 kMinimumTexturePixels = 64LL * 64LL;
constexpr qint64 kMaximumTexturePixels = 16LL * 1024LL * 1024LL;

const QColor kSubstrateColor(QStringLiteral("#21352c"));
const QColor kCopperUnderMaskColor(QStringLiteral("#b98f52"));
const QColor kExposedCopperColor(QStringLiteral("#e1c071"));
const QColor kSolderMaskColor(11, 103, 70, 242);
const QColor kSolderMaskBackgroundColor(11, 103, 70);
const QColor kSilkscreenColor(QStringLiteral("#f0edda"));

struct LayerCandidate {
    db::EntityId id;
    std::string name;
    int row = -1;
};

struct LayerCoverage {
    QImage positive;
    QImage profile;
    bool valid = true;
};

enum class LayerCoverageMode {
    Material,
    Openings
};

QString role_name(BoardSurfaceLayerRole role) {
    switch (role) {
    case BoardSurfaceLayerRole::TopCopper:
        return QStringLiteral("顶层铜");
    case BoardSurfaceLayerRole::BottomCopper:
        return QStringLiteral("底层铜");
    case BoardSurfaceLayerRole::TopSolderMask:
        return QStringLiteral("顶层阻焊");
    case BoardSurfaceLayerRole::BottomSolderMask:
        return QStringLiteral("底层阻焊");
    case BoardSurfaceLayerRole::TopSilkscreen:
        return QStringLiteral("顶层丝印");
    case BoardSurfaceLayerRole::BottomSilkscreen:
        return QStringLiteral("底层丝印");
    }
    return QStringLiteral("未知表面层");
}

void append_diagnostic(QStringList& diagnostics, const QString& message) {
    if (!message.isEmpty() && !diagnostics.contains(message))
        diagnostics.push_back(message);
}

bool is_cancelled(const board3d::CancelCheck& cancelled) {
    return cancelled && cancelled();
}

void append_cancelled_diagnostic(QStringList& diagnostics) {
    append_diagnostic(diagnostics, QStringLiteral("外观生成已取消"));
}

bool board_copper(const db::LayerDefinition& layer) {
    return layer.matrix_context == db::LayerContext::Board && layer.valid &&
           (layer.matrix_type == db::LayerType::Signal ||
            layer.matrix_type == db::LayerType::Mixed ||
            layer.matrix_type == db::LayerType::PowerGround);
}

bool board_layer(const db::LayerDefinition& layer, db::LayerType type) {
    return layer.matrix_context == db::LayerContext::Board && layer.valid &&
           layer.matrix_type == type;
}

void sort_candidates(std::vector<LayerCandidate>& candidates) {
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const LayerCandidate& lhs, const LayerCandidate& rhs) {
                         return std::tie(lhs.row, lhs.name, lhs.id.slot,
                                         lhs.id.generation) <
                                std::tie(rhs.row, rhs.name, rhs.id.slot,
                                         rhs.id.generation);
                     });
}

std::optional<LayerCandidate> nearest_top(
    const std::vector<LayerCandidate>& candidates, int first_copper_row) {
    std::optional<LayerCandidate> result;
    for (const auto& candidate : candidates) {
        if (candidate.row >= first_copper_row)
            continue;
        if (!result || candidate.row > result->row)
            result = candidate;
    }
    return result;
}

std::optional<LayerCandidate> nearest_bottom(
    const std::vector<LayerCandidate>& candidates, int last_copper_row) {
    std::optional<LayerCandidate> result;
    for (const auto& candidate : candidates) {
        if (candidate.row <= last_copper_row)
            continue;
        if (!result || candidate.row < result->row)
            result = candidate;
    }
    return result;
}

void append_layer(BoardSurfaceInput& output, const db::ReadView& view,
                  db::EntityId step, const std::optional<LayerCandidate>& candidate,
                  BoardSurfaceLayerRole role) {
    if (!candidate)
        return;
    try {
        output.layers.push_back({role, readLayer(view, step, candidate->name)});
    } catch (const std::exception& exception) {
        append_diagnostic(
            output.diagnostics,
            QStringLiteral("%1 %2 读取失败：%3")
                .arg(role_name(role), QString::fromStdString(candidate->name),
                     QString::fromUtf8(exception.what())));
    }
}

const LayerInput* layer_for(const BoardSurfaceInput& input,
                            BoardSurfaceLayerRole role) {
    for (const auto& layer : input.layers) {
        if (layer.role == role)
            return &layer.input;
    }
    return nullptr;
}

bool has_role(const BoardSurfaceInput& input, BoardSurfaceLayerRole role) {
    return layer_for(input, role) != nullptr;
}

QTransform layer_transform(const board3d::BoardMesh& mesh, const QSize& size) {
    const double width =
        double(mesh.bounds_mm.maximum.x) - double(mesh.bounds_mm.minimum.x);
    const double height =
        double(mesh.bounds_mm.maximum.y) - double(mesh.bounds_mm.minimum.y);
    const double sx = std::max(1, size.width() - 1) / width;
    const double sy = std::max(1, size.height() - 1) / height;
    // Geometry v=0 is the low-Y board edge. Raw TextureData has no implicit
    // vertical flip, so image row 0 is also the low-Y edge.
    return QTransform(sx, 0, 0, sy,
                      -double(mesh.bounds_mm.minimum.x) * sx,
                      -double(mesh.bounds_mm.minimum.y) * sy);
}

QPainterPath mesh_path(const LayerCache& cache, const PageKey& page,
                       const Instance& instance, const board3d::BoardMesh& board,
                       const board3d::CancelCheck& cancelled,
                       bool& was_cancelled) {
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    const auto mesh_it = cache.meshes.find(page.mesh);
    if (mesh_it == cache.meshes.end())
        return path;

    const auto& mesh = mesh_it->second;
    const double page_x = double(page.tileX) * LayerCache::tileMm;
    const double page_y = double(page.tileY) * LayerCache::tileMm;
    const double origin_x = double(instance.ax) + page_x - board.origin_mm.x;
    const double origin_y = double(instance.ay) + page_y - board.origin_mm.y;
    const double scale = double(instance.bx);
    const double cosine = std::cos(instance.angle);
    const double sine = std::sin(instance.angle);
    const double y_sign = instance.mirror ? -1.0 : 1.0;
    const QTransform transform(cosine, y_sign * sine,
                               -sine, y_sign * cosine,
                               origin_x, origin_y);
    for (size_t index = 0; index + 2 < mesh.indices.size(); index += 3) {
        if ((index & 0x0fffU) == 0 && is_cancelled(cancelled)) {
            was_cancelled = true;
            return {};
        }
        const uint32_t i0 = mesh.indices[index];
        const uint32_t i1 = mesh.indices[index + 1];
        const uint32_t i2 = mesh.indices[index + 2];
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            continue;
        }
        const auto point = [&](uint32_t vertex_index) {
            const auto& vertex = mesh.vertices[vertex_index];
            return transform.map(
                QPointF(double(vertex[0]) * scale, double(vertex[1]) * scale));
        };
        path.moveTo(point(i0));
        path.lineTo(point(i1));
        path.lineTo(point(i2));
        path.closeSubpath();
    }
    return path;
}

QPainterPath rectangle_path(const PageKey& page, const Instance& instance,
                            const board3d::BoardMesh& board) {
    const double page_x = double(page.tileX) * LayerCache::tileMm;
    const double page_y = double(page.tileY) * LayerCache::tileMm;
    const double x = page_x + double(instance.ax) - board.origin_mm.x;
    const double y = page_y + double(instance.ay) - board.origin_mm.y;
    const double half_width = std::abs(double(instance.bx));
    const double half_height = std::abs(double(instance.by));
    if (!(half_width > 0.0) || !(half_height > 0.0))
        return {};

    QPainterPath local;
    local.addRect(QRectF(-half_width, -half_height,
                         half_width * 2.0, half_height * 2.0));
    const double cosine = std::cos(instance.angle);
    const double sine = std::sin(instance.angle);
    const double y_sign = instance.mirror ? -1.0 : 1.0;
    QTransform transform(cosine, y_sign * sine,
                         -sine, y_sign * cosine,
                         x, y);
    return transform.map(local);
}

bool draw_instances(QPainter& painter, const LayerCache& cache, const Draw& draw,
                    const board3d::BoardMesh& board,
                    const board3d::CancelCheck& cancelled) {
    const auto page_it = cache.pages.find(draw.page);
    if (page_it == cache.pages.end())
        return true;
    const auto& page = page_it->second;
    if (draw.first > page.instances.size() ||
        draw.count > page.instances.size() - draw.first) {
        return true;
    }

    painter.setBrush(Qt::white);
    painter.setPen(Qt::NoPen);
    for (uint32_t offset = 0; offset < draw.count; ++offset) {
        if ((offset & 0x3fU) == 0 && is_cancelled(cancelled))
            return false;
        const auto& instance = page.instances[draw.first + offset];
        const double page_x = double(draw.page.tileX) * LayerCache::tileMm;
        const double page_y = double(draw.page.tileY) * LayerCache::tileMm;
        const QPointF anchor(page_x + double(instance.ax) - board.origin_mm.x,
                             page_y + double(instance.ay) - board.origin_mm.y);
        switch (instance.kind) {
        case Kind::Line: {
            const double width = std::max(0.0, double(instance.halfWidth) * 2.0);
            if (!(width > 0.0))
                break;
            const QPointF end(page_x + double(instance.bx) - board.origin_mm.x,
                              page_y + double(instance.by) - board.origin_mm.y);
            QPen pen(Qt::white, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(pen);
            painter.drawLine(anchor, end);
            painter.setPen(Qt::NoPen);
            break;
        }
        case Kind::Circle: {
            const double radius = double(instance.bx);
            if (radius > 0.0)
                painter.drawEllipse(anchor, radius, radius);
            break;
        }
        case Kind::Rectangle:
            if (auto path = rectangle_path(draw.page, instance, board); !path.isEmpty())
                painter.fillPath(path, Qt::white);
            break;
        case Kind::Arc: {
            const double radius = double(instance.bx);
            const double width = std::max(0.0, double(instance.halfWidth) * 2.0);
            if (!(radius > 0.0) || !(width > 0.0))
                break;
            // QPainterPath uses the usual visual convention where positive
            // angles turn upward. The surface image deliberately keeps world
            // +Y pointing down, so reverse both arc angles for this mapping.
            const double start_degrees = -double(instance.by) * 180.0 / kPi;
            const double sweep_degrees = -double(instance.angle) * 180.0 / kPi;
            const QRectF bounds(anchor.x() - radius, anchor.y() - radius,
                                radius * 2.0, radius * 2.0);
            QPainterPath arc;
            arc.arcMoveTo(bounds, start_degrees);
            arc.arcTo(bounds, start_degrees, sweep_degrees);
            QPen pen(Qt::white, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            painter.setPen(pen);
            painter.drawPath(arc);
            painter.setPen(Qt::NoPen);
            break;
        }
        case Kind::Mesh: {
            bool was_cancelled = false;
            auto path = mesh_path(cache, draw.page, instance, board, cancelled,
                                  was_cancelled);
            if (was_cancelled)
                return false;
            if (!path.isEmpty()) {
                painter.fillPath(path, Qt::white);
            }
            break;
        }
        }
    }
    return true;
}

LayerCoverage render_layer_coverage(const BoardSurfaceLayer& layer,
                                    const board3d::BoardMesh& board,
                                    const QSize& size,
                                    const QTransform& image_transform,
                                    LayerCoverageMode mode,
                                    QStringList& diagnostics,
                                    const board3d::CancelCheck& cancelled) {
    LayerCoverage coverage;
    if (is_cancelled(cancelled)) {
        coverage.valid = false;
        append_cancelled_diagnostic(diagnostics);
        return coverage;
    }
    coverage.positive = QImage(size, QImage::Format_ARGB32_Premultiplied);
    coverage.positive.fill(Qt::transparent);
    if (coverage.positive.isNull()) {
        append_diagnostic(diagnostics,
                          QStringLiteral("%1 外观遮罩分配失败")
                              .arg(role_name(layer.role)));
        coverage.valid = false;
        return coverage;
    }

    LayerCache cache;
    try {
        cache.reset(layer.input);
        const auto& draws = cache.draws();
        bool has_profile_draw = false;
        for (const auto& draw : draws) {
            if (is_cancelled(cancelled)) {
                coverage.valid = false;
                append_cancelled_diagnostic(diagnostics);
                return coverage;
            }
            if (draw.exposure == Exposure::Profile &&
                mode == LayerCoverageMode::Openings) {
                continue;
            }
            if (draw.exposure == Exposure::Profile && coverage.profile.isNull()) {
                coverage.profile =
                    QImage(size, QImage::Format_ARGB32_Premultiplied);
                if (coverage.profile.isNull()) {
                    append_diagnostic(diagnostics,
                                      QStringLiteral("%1 负片 Profile 遮罩分配失败")
                                          .arg(role_name(layer.role)));
                    coverage.valid = false;
                    return coverage;
                }
                coverage.profile.fill(Qt::transparent);
            }
            QImage& target = draw.exposure == Exposure::Profile
                                 ? coverage.profile
                                 : coverage.positive;
            QPainter painter(&target);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setTransform(image_transform);
            painter.setCompositionMode(draw.exposure == Exposure::Clear
                                           ? QPainter::CompositionMode_DestinationOut
                                           : QPainter::CompositionMode_SourceOver);
            if (!draw_instances(painter, cache, draw, board, cancelled)) {
                coverage.valid = false;
                append_cancelled_diagnostic(diagnostics);
                return coverage;
            }
            has_profile_draw = has_profile_draw || draw.exposure == Exposure::Profile;
        }

        if (mode == LayerCoverageMode::Openings) {
            coverage.profile = {};
            return coverage;
        }

        if (!layer.input.negative)
            return coverage;

        if (!layer.input.profileComplete) {
            append_diagnostic(
                diagnostics,
                QStringLiteral("%1 为负片，但板框数据不完整，未生成该层外观")
                    .arg(role_name(layer.role)));
            coverage.positive.fill(Qt::transparent);
            coverage.profile = {};
            coverage.valid = false;
            return coverage;
        }
        if (!has_profile_draw || coverage.profile.isNull()) {
            append_diagnostic(
                diagnostics,
                QStringLiteral("%1 为负片，但未找到可绘制的 Profile，未生成该层外观")
                    .arg(role_name(layer.role)));
            coverage.positive.fill(Qt::transparent);
            coverage.profile = {};
            coverage.valid = false;
            return coverage;
        }
    } catch (const std::exception& exception) {
        append_diagnostic(
            diagnostics,
            QStringLiteral("%1 外观生成失败：%2")
                .arg(role_name(layer.role), QString::fromUtf8(exception.what())));
        coverage.valid = false;
    }

    if (!coverage.valid)
        return coverage;

    if (is_cancelled(cancelled)) {
        coverage.valid = false;
        append_cancelled_diagnostic(diagnostics);
        return coverage;
    }
    QPainter painter(&coverage.profile);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
    painter.drawImage(0, 0, coverage.positive);
    painter.end();
    coverage.positive = coverage.profile;
    coverage.profile = {};
    return coverage;
}

QImage colored_mask(const QImage& mask, const QColor& color) {
    QImage result(mask.size(), QImage::Format_ARGB32_Premultiplied);
    result.fill(color);
    QPainter painter(&result);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(0, 0, mask);
    return result;
}

QImage intersect_masks(const QImage& lhs, const QImage& rhs) {
    QImage result = lhs;
    QPainter painter(&result);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    painter.drawImage(0, 0, rhs);
    return result;
}

QPainterPath board_clip_path(const board3d::BoardMesh& mesh,
                             board3d::MeshGroupKind face,
                             const board3d::CancelCheck& cancelled,
                             bool& was_cancelled) {
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    for (const auto& group : mesh.groups) {
        if (is_cancelled(cancelled)) {
            was_cancelled = true;
            return {};
        }
        if (group.kind != face ||
            group.first_index >= mesh.indices.size()) {
            continue;
        }
        const size_t end =
            std::min(mesh.indices.size(), group.first_index + group.index_count);
        for (size_t index = group.first_index; index + 2 < end; index += 3) {
            if (((index - group.first_index) & 0x0fffU) == 0 &&
                is_cancelled(cancelled)) {
                was_cancelled = true;
                return {};
            }
            const uint32_t i0 = mesh.indices[index];
            const uint32_t i1 = mesh.indices[index + 1];
            const uint32_t i2 = mesh.indices[index + 2];
            if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
                i2 >= mesh.vertices.size()) {
                continue;
            }
            const auto point = [&](uint32_t vertex_index) {
                const auto& value = mesh.vertices[vertex_index];
                return QPointF(value.px, value.py);
            };
            path.moveTo(point(i0));
            path.lineTo(point(i1));
            path.lineTo(point(i2));
            path.closeSubpath();
        }
    }
    return path;
}

QImage board_mask(const QPainterPath& path, const QSize& size,
                  const QTransform& transform) {
    QImage mask(size, QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    QPainter painter(&mask);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setTransform(transform);
    painter.fillPath(path, Qt::white);
    return mask;
}

QImage render_face(const BoardSurfaceInput& input, const board3d::BoardMesh& mesh,
                   const QSize& size, const QTransform& transform,
                   const QImage& clip, bool top, QStringList& diagnostics,
                   const board3d::CancelCheck& cancelled, bool& was_cancelled) {
    if (is_cancelled(cancelled)) {
        was_cancelled = true;
        append_cancelled_diagnostic(diagnostics);
        return {};
    }
    const auto copper_role =
        top ? BoardSurfaceLayerRole::TopCopper : BoardSurfaceLayerRole::BottomCopper;
    const auto mask_role = top ? BoardSurfaceLayerRole::TopSolderMask
                               : BoardSurfaceLayerRole::BottomSolderMask;
    const auto silk_role = top ? BoardSurfaceLayerRole::TopSilkscreen
                               : BoardSurfaceLayerRole::BottomSilkscreen;
    const auto* copper = layer_for(input, copper_role);
    LayerCoverage copper_coverage;
    if (copper) {
        copper_coverage =
            render_layer_coverage({copper_role, *copper}, mesh, size, transform,
                                  LayerCoverageMode::Material, diagnostics,
                                  cancelled);
        if (is_cancelled(cancelled)) {
            was_cancelled = true;
            append_cancelled_diagnostic(diagnostics);
            return {};
        }
        if (!copper_coverage.valid)
            return {};
    }

    QImage result(size, QImage::Format_ARGB32_Premultiplied);
    result.fill(Qt::transparent);
    {
        QPainter output(&result);
        output.drawImage(0, 0, colored_mask(clip, kSubstrateColor));

        if (copper && copper_coverage.valid)
            output.drawImage(
                0, 0,
                colored_mask(copper_coverage.positive, kCopperUnderMaskColor));

        QImage openings(size, QImage::Format_ARGB32_Premultiplied);
        openings.fill(Qt::transparent);
        if (const auto* solder_mask = layer_for(input, mask_role)) {
            const auto coverage =
                render_layer_coverage({mask_role, *solder_mask}, mesh, size,
                                      transform, LayerCoverageMode::Openings,
                                      diagnostics, cancelled);
            if (is_cancelled(cancelled)) {
                was_cancelled = true;
                append_cancelled_diagnostic(diagnostics);
                return {};
            }
            if (!coverage.valid)
                return {};
            openings = coverage.positive;
        }

        {
            QImage coat(size, QImage::Format_ARGB32_Premultiplied);
            coat.fill(kSolderMaskColor);
            QPainter painter(&coat);
            painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
            painter.drawImage(0, 0, openings);
            painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            painter.drawImage(0, 0, clip);
            painter.end();
            output.drawImage(0, 0, coat);
        }

        if (copper && copper_coverage.valid) {
            const auto exposed =
                intersect_masks(copper_coverage.positive, openings);
            output.drawImage(0, 0, colored_mask(exposed, kExposedCopperColor));
        }
        copper_coverage = {};
        openings = {};

        if (const auto* silkscreen = layer_for(input, silk_role)) {
            const auto coverage =
                render_layer_coverage({silk_role, *silkscreen}, mesh, size,
                                      transform, LayerCoverageMode::Material,
                                      diagnostics, cancelled);
            if (is_cancelled(cancelled)) {
                was_cancelled = true;
                append_cancelled_diagnostic(diagnostics);
                return {};
            }
            if (!coverage.valid)
                return {};
            output.drawImage(
                0, 0, colored_mask(coverage.positive, kSilkscreenColor));
        }
    }

    {
        QPainter painter(&result);
        painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.drawImage(0, 0, clip);
    }

    // The mesh already clips the silhouette. Keeping the bounding rectangle's
    // background opaque prevents linear/mipmap filtering from producing dark
    // fringes along irregular board edges.
    QImage opaque(size, QImage::Format_ARGB32_Premultiplied);
    opaque.fill(kSolderMaskBackgroundColor);
    {
        QPainter painter(&opaque);
        painter.drawImage(0, 0, result);
    }
    result = {};
    if (is_cancelled(cancelled)) {
        was_cancelled = true;
        append_cancelled_diagnostic(diagnostics);
        return {};
    }
    return opaque.convertToFormat(QImage::Format_RGBA8888);
}

bool valid_mesh(const board3d::BoardMeshPtr& mesh) {
    if (!mesh || !mesh->valid() || mesh->vertices.empty() || mesh->indices.empty())
        return false;
    const double width =
        double(mesh->bounds_mm.maximum.x) - double(mesh->bounds_mm.minimum.x);
    const double height =
        double(mesh->bounds_mm.maximum.y) - double(mesh->bounds_mm.minimum.y);
    return std::isfinite(width) && std::isfinite(height) && width > 0.0 &&
           height > 0.0;
}

QSize target_size(const board3d::BoardMesh& mesh,
                  const BoardSurfaceOptions& options, double& pixels_per_mm) {
    const double width =
        double(mesh.bounds_mm.maximum.x) - double(mesh.bounds_mm.minimum.x);
    const double height =
        double(mesh.bounds_mm.maximum.y) - double(mesh.bounds_mm.minimum.y);
    const double requested =
        std::clamp(std::isfinite(options.pixelsPerMm) ? options.pixelsPerMm
                                                      : kDefaultPixelsPerMm,
                   kMinimumPixelsPerMm, kMaximumPixelsPerMm);
    const int max_dimension =
        std::clamp(options.maxDimension, kMinimumTextureDimension,
                   kMaximumTextureDimension);
    const qint64 max_pixels =
        std::clamp(options.maxPixels, kMinimumTexturePixels, kMaximumTexturePixels);

    double density = requested;
    density = std::min(density, double(max_dimension) / width);
    density = std::min(density, double(max_dimension) / height);
    density = std::min(
        density, std::sqrt(double(max_pixels) / (width * height)));
    density = std::max(density, 1e-6);

    int image_width = static_cast<int>(
        std::clamp(std::ceil(width * density), 2.0,
                   double(std::numeric_limits<int>::max())));
    int image_height = static_cast<int>(
        std::clamp(std::ceil(height * density), 2.0,
                   double(std::numeric_limits<int>::max())));
    while (qint64(image_width) * image_height > max_pixels ||
           image_width > max_dimension || image_height > max_dimension) {
        density *= 0.98;
        image_width = std::max(2, static_cast<int>(std::ceil(width * density)));
        image_height = std::max(2, static_cast<int>(std::ceil(height * density)));
    }
    pixels_per_mm = density;
    return QSize(image_width, image_height);
}

} // namespace

BoardSurfaceInput capture_board_surface_input(
    const db::ReadView& view, db::EntityId step) {
    BoardSurfaceInput output;
    if (!view.valid() || !step.valid()) {
        output.diagnostics.push_back(QStringLiteral("无效的 Step，无法采集双面外观层"));
        return output;
    }

    std::vector<LayerCandidate> copper;
    std::vector<LayerCandidate> solder_masks;
    std::vector<LayerCandidate> silkscreens;
    if (const auto* ids = view.by_type(db::EntityType::LayerDefinition)) {
        for (const auto id : *ids) {
            const auto* layer = view.find<db::LayerDefinition>(id);
            if (!layer || layer->name.empty())
                continue;
            const QString name = QString::fromStdString(layer->name);
            if (name.startsWith(QStringLiteral("PANEL"), Qt::CaseInsensitive) ||
                name.startsWith(QStringLiteral("OUTLINE"), Qt::CaseInsensitive)) {
                continue;
            }
            if (layer->row < 0 &&
                (board_copper(*layer) ||
                 board_layer(*layer, db::LayerType::SolderMask) ||
                 board_layer(*layer, db::LayerType::SilkScreen))) {
                append_diagnostic(
                    output.diagnostics,
                    QStringLiteral("图层 %1 的矩阵 ROW 无效，未参与双面外观")
                        .arg(name));
                continue;
            }
            const LayerCandidate candidate{id, layer->name, layer->row};
            if (board_copper(*layer))
                copper.push_back(candidate);
            if (board_layer(*layer, db::LayerType::SolderMask))
                solder_masks.push_back(candidate);
            if (board_layer(*layer, db::LayerType::SilkScreen))
                silkscreens.push_back(candidate);
        }
    }

    sort_candidates(copper);
    sort_candidates(solder_masks);
    sort_candidates(silkscreens);
    if (copper.empty()) {
        output.diagnostics.push_back(
            QStringLiteral("未找到 BOARD 矩阵外层铜，双面外观不可用"));
        return output;
    }

    const auto& top_copper = copper.front();
    const auto& bottom_copper = copper.back();
    append_layer(output, view, step, top_copper,
                 BoardSurfaceLayerRole::TopCopper);
    if (copper.size() > 1) {
        append_layer(output, view, step, bottom_copper,
                     BoardSurfaceLayerRole::BottomCopper);
    } else {
        output.diagnostics.push_back(
            QStringLiteral("只找到一层外层铜，仅生成顶层外观"));
    }

    const auto top_mask = nearest_top(solder_masks, top_copper.row);
    const auto bottom_mask =
        copper.size() > 1 ? nearest_bottom(solder_masks, bottom_copper.row)
                          : std::nullopt;
    const auto top_silk = nearest_top(silkscreens, top_copper.row);
    const auto bottom_silk =
        copper.size() > 1 ? nearest_bottom(silkscreens, bottom_copper.row)
                          : std::nullopt;
    append_layer(output, view, step, top_mask,
                 BoardSurfaceLayerRole::TopSolderMask);
    append_layer(output, view, step, bottom_mask,
                 BoardSurfaceLayerRole::BottomSolderMask);
    append_layer(output, view, step, top_silk,
                 BoardSurfaceLayerRole::TopSilkscreen);
    append_layer(output, view, step, bottom_silk,
                 BoardSurfaceLayerRole::BottomSilkscreen);

    if (!top_mask)
        append_diagnostic(output.diagnostics,
                          QStringLiteral("未找到顶层阻焊开窗层，顶层使用完整绿油"));
    if (copper.size() > 1 && !bottom_mask)
        append_diagnostic(output.diagnostics,
                          QStringLiteral("未找到底层阻焊开窗层，底层使用完整绿油"));
    if (!top_silk)
        append_diagnostic(output.diagnostics,
                          QStringLiteral("未找到顶层丝印层"));
    if (copper.size() > 1 && !bottom_silk)
        append_diagnostic(output.diagnostics,
                          QStringLiteral("未找到底层丝印层"));
    return output;
}

BoardSurfaceImages render_board_surfaces(
    const BoardSurfaceInput& input, const BoardSurfaceOptions& options,
    board3d::CancelCheck cancelled) {
    BoardSurfaceImages output;
    output.diagnostics = input.diagnostics;
    if (is_cancelled(cancelled)) {
        append_cancelled_diagnostic(output.diagnostics);
        return output;
    }
    if (!valid_mesh(input.mesh)) {
        append_diagnostic(output.diagnostics,
                          QStringLiteral("板体网格无效，无法生成双面外观"));
        return output;
    }
    if (!has_role(input, BoardSurfaceLayerRole::TopCopper)) {
        append_diagnostic(output.diagnostics,
                          QStringLiteral("缺少顶层铜，双面外观不可用"));
        return output;
    }

    const auto& mesh = *input.mesh;
    const QSize size = target_size(mesh, options, output.pixelsPerMm);
    if (is_cancelled(cancelled)) {
        append_cancelled_diagnostic(output.diagnostics);
        return output;
    }
    if (size.width() < 2 || size.height() < 2) {
        append_diagnostic(output.diagnostics,
                          QStringLiteral("外观贴图目标尺寸无效"));
        return output;
    }

    const QTransform transform = layer_transform(mesh, size);

    bool face_cancelled = false;
    const auto render_face_independently = [&](bool top) {
        const QString face_name =
            top ? QStringLiteral("顶层") : QStringLiteral("底层");
        try {
            bool clip_cancelled = false;
            const auto board_path =
                board_clip_path(mesh,
                                top ? board3d::MeshGroupKind::TopFace
                                    : board3d::MeshGroupKind::BottomFace,
                                cancelled, clip_cancelled);
            if (clip_cancelled || is_cancelled(cancelled)) {
                face_cancelled = true;
                append_cancelled_diagnostic(output.diagnostics);
                return QImage{};
            }
            if (board_path.isEmpty()) {
                append_diagnostic(
                    output.diagnostics,
                    QStringLiteral("板体%1三角形为空，无法生成%1外观")
                        .arg(face_name));
                return QImage{};
            }
            const QImage clip = board_mask(board_path, size, transform);
            if (is_cancelled(cancelled)) {
                face_cancelled = true;
                append_cancelled_diagnostic(output.diagnostics);
                return QImage{};
            }
            if (clip.isNull()) {
                append_diagnostic(
                    output.diagnostics,
                    QStringLiteral("板体%1轮廓遮罩生成失败").arg(face_name));
                return QImage{};
            }
            return render_face(input, mesh, size, transform, clip, top,
                               output.diagnostics, cancelled, face_cancelled);
        } catch (const std::exception& exception) {
            append_diagnostic(
                output.diagnostics,
                QStringLiteral("%1外观生成异常：%2")
                    .arg(face_name, QString::fromUtf8(exception.what())));
        } catch (...) {
            append_diagnostic(
                output.diagnostics,
                QStringLiteral("%1外观生成发生未知异常").arg(face_name));
        }
        return QImage{};
    };

    output.top = render_face_independently(true);
    output.topAvailable = !output.top.isNull();
    if (!face_cancelled &&
        has_role(input, BoardSurfaceLayerRole::BottomCopper)) {
        output.bottom = render_face_independently(false);
        output.bottomAvailable = !output.bottom.isNull();
    }

    if (face_cancelled || is_cancelled(cancelled)) {
        output.top = {};
        output.bottom = {};
        output.topAvailable = false;
        output.bottomAvailable = false;
        output.size = {};
        output.pixelsPerMm = 0.0;
        append_cancelled_diagnostic(output.diagnostics);
        return output;
    }

    if (output.topAvailable || output.bottomAvailable)
        output.size = size;
    if (!output.topAvailable) {
        output.top = {};
        append_diagnostic(output.diagnostics,
                          QStringLiteral("顶层外观不可用，回退到单色板体"));
    }
    if (has_role(input, BoardSurfaceLayerRole::BottomCopper) &&
        !output.bottomAvailable) {
        output.bottom = {};
        append_diagnostic(output.diagnostics,
                          QStringLiteral("底层外观不可用，回退到单色板体"));
    }
    return output;
}

BoardSurfaceTextureData::BoardSurfaceTextureData(QQuick3DObject* parent)
    : QQuick3DTextureData(parent) {}

void BoardSurfaceTextureData::setImage(const QImage& source) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (thread() != QThread::currentThread())
        return;
    if (source.isNull()) {
        clear();
        return;
    }

    const QImage image = source.convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull()) {
        clear();
        return;
    }

    const qint64 rowBytes = qint64(image.width()) * 4;
    constexpr qint64 maximumTextureBytes =
        std::numeric_limits<quint32>::max();
    if (image.width() <= 0 || image.height() <= 0 || rowBytes <= 0 ||
        qint64(image.bytesPerLine()) != rowBytes ||
        qint64(image.height()) > maximumTextureBytes / rowBytes) {
        clear();
        return;
    }
    const qint64 expectedBytes = rowBytes * qint64(image.height());
    if (qint64(image.sizeInBytes()) != expectedBytes) {
        clear();
        return;
    }
    const QByteArray bytes(
        reinterpret_cast<const char*>(image.constBits()),
        image.sizeInBytes());
    if (qint64(bytes.size()) != expectedBytes) {
        clear();
        return;
    }

    setSize(image.size());
    setDepth(0);
    setFormat(QQuick3DTextureData::RGBA8);
    setHasTransparency(false);
    setTextureData(bytes);

    available_ = true;
    Q_EMIT imageChanged();
}

void BoardSurfaceTextureData::clear() {
    Q_ASSERT(thread() == QThread::currentThread());
    if (thread() != QThread::currentThread())
        return;
    const bool changed = available_;
    available_ = false;
    setSize({});
    setDepth(0);
    setFormat(QQuick3DTextureData::None);
    setHasTransparency(false);
    setTextureData({});
    if (changed)
        Q_EMIT imageChanged();
}

} // namespace easydrc::view

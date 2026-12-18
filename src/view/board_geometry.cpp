#include "board_geometry.hpp"

#include <QByteArray>
#include <QThread>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <type_traits>

namespace easydrc::view {
namespace {

QString material_role(board3d::MeshGroupKind kind) {
    switch (kind) {
    case board3d::MeshGroupKind::TopFace:
        return QStringLiteral("top");
    case board3d::MeshGroupKind::BottomFace:
        return QStringLiteral("bottom");
    case board3d::MeshGroupKind::OuterWall:
        return QStringLiteral("outer-wall");
    case board3d::MeshGroupKind::HoleWall:
        return QStringLiteral("hole-wall");
    }
    return QStringLiteral("unknown");
}

} // namespace

BoardGeometry::BoardGeometry(QQuick3DObject* parent) : QQuick3DGeometry(parent) {}

void BoardGeometry::setBoardMesh(board3d::BoardMeshPtr mesh) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (thread() != QThread::currentThread())
        return;
    QQuick3DGeometry::clear();
    mesh_ = std::move(mesh);
    materialRoles_.clear();
    meshBoundsMin_ = {};
    meshBoundsMax_ = {};

    if (!mesh_ || !mesh_->valid() || mesh_->vertices.empty() || mesh_->indices.empty()) {
        Q_EMIT meshChanged();
        return;
    }
    if (mesh_->vertices.size() > static_cast<size_t>(std::numeric_limits<int>::max()) ||
        mesh_->indices.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        mesh_.reset();
        Q_EMIT meshChanged();
        return;
    }

    constexpr qsizetype vertexStride = static_cast<qsizetype>(sizeof(board3d::MeshVertex));
    static_assert(std::is_standard_layout_v<board3d::MeshVertex>);
    static_assert(offsetof(board3d::MeshVertex, px) == 0);
    static_assert(offsetof(board3d::MeshVertex, nx) == sizeof(float) * 3);
    static_assert(offsetof(board3d::MeshVertex, u) == sizeof(float) * 6);

    const qsizetype vertexBytes = static_cast<qsizetype>(mesh_->vertices.size()) * vertexStride;
    const qsizetype indexBytes =
        static_cast<qsizetype>(mesh_->indices.size()) * static_cast<qsizetype>(sizeof(uint32_t));
    if (vertexBytes < 0 || indexBytes < 0) {
        mesh_.reset();
        Q_EMIT meshChanged();
        return;
    }

    setVertexData(QByteArray(reinterpret_cast<const char*>(mesh_->vertices.data()), vertexBytes));
    setIndexData(QByteArray(reinterpret_cast<const char*>(mesh_->indices.data()), indexBytes));
    setStride(static_cast<int>(vertexStride));
    setPrimitiveType(QQuick3DGeometry::PrimitiveType::Triangles);
    setBounds(QVector3D(mesh_->bounds_mm.minimum.x, mesh_->bounds_mm.minimum.y,
                        mesh_->bounds_mm.minimum.z),
              QVector3D(mesh_->bounds_mm.maximum.x, mesh_->bounds_mm.maximum.y,
                        mesh_->bounds_mm.maximum.z));
    addAttribute(QQuick3DGeometry::Attribute::PositionSemantic,
                 static_cast<int>(offsetof(board3d::MeshVertex, px)),
                 QQuick3DGeometry::Attribute::F32Type);
    addAttribute(QQuick3DGeometry::Attribute::NormalSemantic,
                 static_cast<int>(offsetof(board3d::MeshVertex, nx)),
                 QQuick3DGeometry::Attribute::F32Type);
    addAttribute(QQuick3DGeometry::Attribute::TexCoordSemantic,
                 static_cast<int>(offsetof(board3d::MeshVertex, u)),
                 QQuick3DGeometry::Attribute::F32Type);
    addAttribute(QQuick3DGeometry::Attribute::IndexSemantic, 0,
                 QQuick3DGeometry::Attribute::U32Type);

    for (const auto& group : mesh_->groups) {
        if (group.vertex_count == 0 || group.index_count == 0 ||
            (group.index_count % 3) != 0 ||
            group.first_vertex > mesh_->vertices.size() ||
            group.vertex_count > mesh_->vertices.size() - group.first_vertex ||
            group.first_index > mesh_->indices.size() ||
            group.index_count > mesh_->indices.size() - group.first_index) {
            continue;
        }

        QVector3D minimum(std::numeric_limits<float>::max(),
                          std::numeric_limits<float>::max(),
                          std::numeric_limits<float>::max());
        QVector3D maximum(std::numeric_limits<float>::lowest(),
                          std::numeric_limits<float>::lowest(),
                          std::numeric_limits<float>::lowest());
        for (size_t index = group.first_vertex;
             index < group.first_vertex + group.vertex_count; ++index) {
            const auto& vertex = mesh_->vertices[index];
            minimum.setX(std::min(minimum.x(), vertex.px));
            minimum.setY(std::min(minimum.y(), vertex.py));
            minimum.setZ(std::min(minimum.z(), vertex.pz));
            maximum.setX(std::max(maximum.x(), vertex.px));
            maximum.setY(std::max(maximum.y(), vertex.py));
            maximum.setZ(std::max(maximum.z(), vertex.pz));
        }

        addSubset(static_cast<int>(group.first_index),
                  static_cast<int>(group.index_count), minimum, maximum,
                  QString::fromStdString(group.id));
        materialRoles_.push_back(material_role(group.kind));
    }

    if (materialRoles_.isEmpty()) {
        QQuick3DGeometry::clear();
        mesh_.reset();
        Q_EMIT meshChanged();
        return;
    }

    meshBoundsMin_ = QVector3D(mesh_->bounds_mm.minimum.x, mesh_->bounds_mm.minimum.y,
                               mesh_->bounds_mm.minimum.z);
    meshBoundsMax_ = QVector3D(mesh_->bounds_mm.maximum.x, mesh_->bounds_mm.maximum.y,
                               mesh_->bounds_mm.maximum.z);
    Q_EMIT meshChanged();
}

} // namespace easydrc::view

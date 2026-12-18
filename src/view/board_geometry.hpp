#pragma once

#include "board3d/board.hpp"

#include <QQuick3DGeometry>
#include <QStringList>
#include <QVector3D>

#include <memory>

namespace easydrc::view {

// Qt Quick 3D adapter for the immutable board3d mesh. The object stays alive
// across rebuilds so QML can bind one Model.geometry property to it.
class BoardGeometry final : public QQuick3DGeometry {
    Q_OBJECT
    Q_PROPERTY(QStringList materialRoles READ materialRoles NOTIFY meshChanged)
    Q_PROPERTY(QVector3D meshBoundsMin READ meshBoundsMin NOTIFY meshChanged)
    Q_PROPERTY(QVector3D meshBoundsMax READ meshBoundsMax NOTIFY meshChanged)

public:
    explicit BoardGeometry(QQuick3DObject* parent = nullptr);

    void setBoardMesh(board3d::BoardMeshPtr mesh);

    QStringList materialRoles() const { return materialRoles_; }
    QVector3D meshBoundsMin() const { return meshBoundsMin_; }
    QVector3D meshBoundsMax() const { return meshBoundsMax_; }
    board3d::BoardMeshPtr boardMesh() const { return mesh_; }

Q_SIGNALS:
    void meshChanged();

private:
    board3d::BoardMeshPtr mesh_;
    QStringList materialRoles_;
    QVector3D meshBoundsMin_;
    QVector3D meshBoundsMax_;
};

} // namespace easydrc::view

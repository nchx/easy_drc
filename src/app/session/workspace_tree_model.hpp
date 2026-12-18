// ============================================================================
// src/app/session/workspace_tree_model.hpp — 多工程聚合树模型
//
// “工程”面板需要同时显示所有已打开工程，但只展开活动工程的树内容。
// 每个活动工程仍复用 ProjectTreeModel 的展开、选中和徽标状态；本模型只
// 负责把“所有工程根节点 + 活动工程当前可见行”拼成一个可滚动列表。
// ============================================================================
#pragma once

#include "project_tree_model.hpp"

#include <QAbstractListModel>
#include <QMetaObject>
#include <QVector>

namespace easydrc::app {

class ProjectWorkspace;

class WorkspaceTreeModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        LabelRole = ProjectTreeModel::LabelRole,
        BadgeRole = ProjectTreeModel::BadgeRole,
        KindRole = ProjectTreeModel::KindRole,
        DepthRole = ProjectTreeModel::DepthRole,
        ExpandedRole = ProjectTreeModel::ExpandedRole,
        ExpandableRole = ProjectTreeModel::ExpandableRole,
        SelectedRole = ProjectTreeModel::SelectedRole,
        MutedRole = ProjectTreeModel::MutedRole,
        DotRole = ProjectTreeModel::DotRole,
        KeyRole = ProjectTreeModel::KeyRole,
        ProjectActiveRole,
        ProjectIndexRole
    };
    Q_ENUM(Roles)

    explicit WorkspaceTreeModel(ProjectWorkspace* workspace, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void close(int row);

public Q_SLOTS:
    void refresh();

private:
    struct Row {
        int project = -1;
        int treeRow = -1;
        bool root = false;
    };

    ProjectTreeModel* activeTree() const;
    void bindActiveTree();
    void activeTreeDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight,
                               const QList<int>& roles);
    void activeTreeRowsChanged();

    ProjectWorkspace* workspace_ = nullptr;
    ProjectTreeModel* boundTree_ = nullptr;
    QVector<QMetaObject::Connection> treeConnections_;
    QVector<Row> rows_;
};

} // namespace easydrc::app

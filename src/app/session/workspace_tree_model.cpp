#include "workspace_tree_model.hpp"

#include "project_session.hpp"
#include "project_workspace.hpp"

#include <QAbstractItemModel>

namespace easydrc::app {

WorkspaceTreeModel::WorkspaceTreeModel(ProjectWorkspace* workspace, QObject* parent)
    : QAbstractListModel(parent), workspace_(workspace) {}

int WorkspaceTreeModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

ProjectTreeModel* WorkspaceTreeModel::activeTree() const {
    auto* session = workspace_ ? workspace_->currentSession() : nullptr;
    return session && session->hasProject() ? session->tree() : nullptr;
}

QVariant WorkspaceTreeModel::data(const QModelIndex& index, int role) const {
    if (!workspace_ || !index.isValid() || index.row() < 0 || index.row() >= rows_.size())
        return {};

    const auto& row = rows_.at(index.row());
    auto* session = workspace_->sessionAt(row.project);
    auto* tree = session ? session->tree() : nullptr;
    if (!tree || row.treeRow < 0 || row.treeRow >= tree->rowCount())
        return {};

    if (role == ProjectActiveRole)
        return row.project == workspace_->activeIndex();
    if (role == ProjectIndexRole)
        return row.project;
    if (role == ExpandedRole && row.root && row.project != workspace_->activeIndex())
        return false;
    return tree->index(row.treeRow, 0).data(role);
}

QHash<int, QByteArray> WorkspaceTreeModel::roleNames() const {
    return {
        {LabelRole, "label"},
        {BadgeRole, "badge"},
        {KindRole, "kind"},
        {DepthRole, "depth"},
        {ExpandedRole, "expanded"},
        {ExpandableRole, "expandable"},
        {SelectedRole, "selected"},
        {MutedRole, "muted"},
        {DotRole, "dot"},
        {KeyRole, "key"},
        {ProjectActiveRole, "projectActive"},
        {ProjectIndexRole, "projectIndex"},
    };
}

void WorkspaceTreeModel::refresh() {
    if (!workspace_)
        return;

    beginResetModel();
    rows_.clear();
    const int active = workspace_->activeIndex();
    for (int project = 0; project < workspace_->projectCount(); ++project) {
        auto* session = workspace_->sessionAt(project);
        auto* tree = session ? session->tree() : nullptr;
        if (!tree || tree->rowCount() <= 0)
            continue;

        rows_.push_back({project, 0, true});
        if (project != active)
            continue;
        for (int row = 1; row < tree->rowCount(); ++row)
            rows_.push_back({project, row, false});
    }
    endResetModel();
    bindActiveTree();
}

void WorkspaceTreeModel::bindActiveTree() {
    auto* tree = activeTree();
    if (tree == boundTree_)
        return;

    for (const auto& connection : treeConnections_)
        disconnect(connection);
    treeConnections_.clear();
    boundTree_ = tree;
    if (!boundTree_)
        return;

    treeConnections_.push_back(connect(boundTree_, &QAbstractItemModel::dataChanged, this,
        [this](const QModelIndex& topLeft, const QModelIndex& bottomRight,
               const QList<int>& roles) {
            activeTreeDataChanged(topLeft, bottomRight, roles);
        }));
    treeConnections_.push_back(connect(boundTree_, &QAbstractItemModel::modelReset, this,
        [this] { activeTreeRowsChanged(); }));
    treeConnections_.push_back(connect(boundTree_, &QAbstractItemModel::rowsInserted, this,
        [this] { activeTreeRowsChanged(); }));
    treeConnections_.push_back(connect(boundTree_, &QAbstractItemModel::rowsRemoved, this,
        [this] { activeTreeRowsChanged(); }));
    treeConnections_.push_back(connect(boundTree_, &QAbstractItemModel::rowsMoved, this,
        [this] { activeTreeRowsChanged(); }));
}

void WorkspaceTreeModel::activeTreeDataChanged(const QModelIndex& topLeft,
                                               const QModelIndex& bottomRight,
                                               const QList<int>& roles) {
    if (!topLeft.isValid() || !bottomRight.isValid())
        return;

    const int active = workspace_->activeIndex();
    int first = -1;
    int last = -1;
    for (int row = 0; row < rows_.size(); ++row) {
        const auto& entry = rows_.at(row);
        if (entry.project != active || entry.treeRow < topLeft.row() ||
            entry.treeRow > bottomRight.row())
            continue;
        if (first < 0)
            first = row;
        last = row;
    }
    if (first < 0)
        return;
    Q_EMIT dataChanged(index(first), index(last), roles);
}

void WorkspaceTreeModel::activeTreeRowsChanged() {
    refresh();
}

void WorkspaceTreeModel::toggle(int row) {
    if (!workspace_ || row < 0 || row >= rows_.size())
        return;

    const auto entry = rows_.at(row);
    if (entry.root) {
        if (entry.project != workspace_->activeIndex()) {
            workspace_->activateProject(entry.project);
            return;
        }
        if (auto* session = workspace_->sessionAt(entry.project))
            session->tree()->toggle(entry.treeRow);
        return;
    }

    if (entry.project != workspace_->activeIndex())
        return;
    if (auto* session = workspace_->sessionAt(entry.project))
        session->tree()->toggle(entry.treeRow);
}

void WorkspaceTreeModel::close(int row) {
    if (!workspace_ || row < 0 || row >= rows_.size())
        return;
    workspace_->closeProject(rows_.at(row).project);
}

} // namespace easydrc::app

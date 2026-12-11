#include "project_tree_model.hpp"

namespace easydrc::app {

ProjectTreeModel::ProjectTreeModel(QObject* parent) : QAbstractListModel(parent) {}

int ProjectTreeModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : rows_.size();
}

QVariant ProjectTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size())
        return {};
    const auto& row = rows_.at(index.row());
    const auto* node = row.node;
    switch (role) {
    case LabelRole: return node->label;
    case DetailRole: return node->detail;
    case BadgeRole: return node->badge;
    case KindRole: return node->kind;
    case DepthRole: return row.depth;
    case ExpandedRole: return node->expanded;
    case ExpandableRole: return node->expandable;
    case SelectedRole: return node->selected;
    case MutedRole: return node->muted;
    case DotRole: return node->dot;
    case KeyRole: return node->key;
    default: return {};
    }
}

QHash<int, QByteArray> ProjectTreeModel::roleNames() const {
    return {
        {LabelRole, "label"},
        {DetailRole, "detail"},
        {BadgeRole, "badge"},
        {KindRole, "kind"},
        {DepthRole, "depth"},
        {ExpandedRole, "expanded"},
        {ExpandableRole, "expandable"},
        {SelectedRole, "selected"},
        {MutedRole, "muted"},
        {DotRole, "dot"},
        {KeyRole, "key"},
    };
}

void ProjectTreeModel::setRoots(QVector<Node> roots) {
    beginResetModel();
    roots_ = std::move(roots);
    rows_.clear();
    for (auto& root : roots_)
        appendVisible(root, 0, rows_);
    endResetModel();
}

void ProjectTreeModel::rebuild() {
    rows_.clear();
    for (auto& root : roots_)
        appendVisible(root, 0, rows_);
}

void ProjectTreeModel::appendVisible(Node& node, int depth, QVector<Row>& rows) {
    rows.push_back({&node, depth});
    if (!node.expanded)
        return;
    for (auto& child : node.children)
        appendVisible(child, depth + 1, rows);
}

int ProjectTreeModel::visibleDescendants(const Node& node) {
    int count = 0;
    for (const auto& child : node.children) {
        ++count;
        if (child.expanded)
            count += visibleDescendants(child);
    }
    return count;
}

void ProjectTreeModel::toggle(int row) {
    if (row < 0 || row >= rows_.size())
        return;
    auto* node = rows_.at(row).node;
    if (!node->expandable || node->children.isEmpty())
        return;
    if (!node->expanded) {
        const int count = visibleDescendants(*node);
        if (count <= 0)
            return;
        QVector<Row> added;
        for (auto& child : node->children)
            appendVisible(child, rows_.at(row).depth + 1, added);
        beginInsertRows(QModelIndex(), row + 1, row + count);
        node->expanded = true;
        int offset = 0;
        for (const auto& entry : added)
            rows_.insert(row + 1 + offset++, entry);
        endInsertRows();
    } else {
        const int count = visibleDescendants(*node);
        if (count <= 0)
            return;
        beginRemoveRows(QModelIndex(), row + 1, row + count);
        node->expanded = false;
        rows_.remove(row + 1, count);
        endRemoveRows();
    }
}

ProjectTreeModel::Node* ProjectTreeModel::find(QVector<Node>& nodes, const QString& key) {
    for (auto& node : nodes) {
        if (node.key == key)
            return &node;
        if (auto* found = find(node.children, key))
            return found;
    }
    return nullptr;
}

const ProjectTreeModel::Node* ProjectTreeModel::find(const QVector<Node>& nodes,
                                                    const QString& key) const {
    for (const auto& node : nodes) {
        if (node.key == key)
            return &node;
        if (const auto* found = find(node.children, key))
            return found;
    }
    return nullptr;
}

void ProjectTreeModel::setSelected(const QString& key) {
    bool changed = false;
    for (auto& root : roots_)
        changed = clearSelected(root) || changed;
    if (auto* node = find(roots_, key)) {
        node->selected = true;
        changed = true;
    }
    if (changed && !rows_.isEmpty())
        Q_EMIT dataChanged(index(0), index(rows_.size() - 1), {SelectedRole});
}

bool ProjectTreeModel::clearSelected(Node& node) {
    bool changed = node.selected;
    node.selected = false;
    for (auto& child : node.children)
        changed = clearSelected(child) || changed;
    return changed;
}

void ProjectTreeModel::setBadge(const QString& key, const QString& badge) {
    auto* node = find(roots_, key);
    if (!node || node->badge == badge)
        return;
    node->badge = badge;
    for (int row = 0; row < rows_.size(); ++row) {
        if (rows_.at(row).node == node) {
            const auto changed = index(row);
            Q_EMIT dataChanged(changed, changed, {BadgeRole});
            break;
        }
    }
}

} // namespace easydrc::app

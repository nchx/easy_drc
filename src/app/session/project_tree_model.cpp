#include "project_tree_model.hpp"

#include <QHash>

namespace easydrc::app {
namespace {

void collect_tree_state(const QVector<ProjectTreeModel::Node>& nodes,
                        QHash<QString, bool>& expansion, QString& selected) {
    for (const auto& node : nodes) {
        if (node.expandable && !node.key.isEmpty())
            expansion.insert(node.key, node.expanded);
        if (node.selected && !node.key.isEmpty())
            selected = node.key;
        collect_tree_state(node.children, expansion, selected);
    }
}

void restore_tree_state(ProjectTreeModel::Node& node,
                        const QHash<QString, bool>& expansion,
                        const QHash<QString, bool>& userExpansion,
                        const QString& selected,
                        bool restoreSelection) {
    if (node.expandable && node.key == QStringLiteral("job")) {
        if (userExpansion.contains(node.key))
            node.expanded = userExpansion.value(node.key);
    } else if (node.expandable && node.key == QStringLiteral("models")) {
        if (userExpansion.contains(node.key))
            node.expanded = userExpansion.value(node.key);
    } else if (node.expandable && expansion.contains(node.key)) {
        node.expanded = expansion.value(node.key);
    }
    if (restoreSelection)
        node.selected = !selected.isEmpty() && node.key == selected;
    for (auto& child : node.children)
        restore_tree_state(child, expansion, userExpansion, selected,
                           restoreSelection);
}

bool contains_key(const QVector<ProjectTreeModel::Node>& nodes, const QString& key) {
    for (const auto& node : nodes) {
        if (!key.isEmpty() && node.key == key)
            return true;
        if (contains_key(node.children, key))
            return true;
    }
    return false;
}

} // namespace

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
    QHash<QString, bool> expansion;
    QString selected;
    collect_tree_state(roots_, expansion, selected);
    beginResetModel();
    roots_ = std::move(roots);
    const bool restoreSelection = !selected.isEmpty() && contains_key(roots_, selected);
    for (auto& root : roots_)
        restore_tree_state(root, expansion, userExpansion_, selected,
                           restoreSelection);
    rows_.clear();
    for (auto& root : roots_)
        appendVisible(root, 0, rows_);
    endResetModel();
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
        userExpansion_.insert(node->key, true);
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
        userExpansion_.insert(node->key, false);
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

bool ProjectTreeModel::updateNode(const QString& key, const QString& label,
                                  const QString& badge, bool muted, bool dot) {
    auto* node = find(roots_, key);
    if (!node)
        return false;
    const bool changed = node->label != label || node->badge != badge ||
                         node->muted != muted || node->dot != dot;
    node->label = label;
    node->badge = badge;
    node->muted = muted;
    node->dot = dot;
    if (!changed)
        return true;
    for (int row = 0; row < rows_.size(); ++row) {
        if (rows_.at(row).node != node)
            continue;
        const auto changedIndex = index(row);
        Q_EMIT dataChanged(changedIndex, changedIndex,
                           {LabelRole, BadgeRole, MutedRole, DotRole});
        break;
    }
    return true;
}

bool ProjectTreeModel::setExpanded(const QString& key, bool expanded) {
    auto* node = find(roots_, key);
    if (!node || !node->expandable || node->children.isEmpty() || node->expanded == expanded)
        return node != nullptr;

    int row = -1;
    for (int current = 0; current < rows_.size(); ++current) {
        if (rows_.at(current).node == node) {
            row = current;
            break;
        }
    }
    if (row < 0)
        return false;

    const int count = visibleDescendants(*node);
    if (count <= 0)
        return true;
    if (expanded) {
        QVector<Row> added;
        for (auto& child : node->children)
            appendVisible(child, rows_.at(row).depth + 1, added);
        beginInsertRows(QModelIndex(), row + 1, row + count);
        node->expanded = true;
        userExpansion_.insert(node->key, true);
        int offset = 0;
        for (const auto& entry : added)
            rows_.insert(row + 1 + offset++, entry);
        endInsertRows();
    } else {
        beginRemoveRows(QModelIndex(), row + 1, row + count);
        node->expanded = false;
        userExpansion_.insert(node->key, false);
        rows_.remove(row + 1, count);
        endRemoveRows();
    }
    return true;
}

} // namespace easydrc::app

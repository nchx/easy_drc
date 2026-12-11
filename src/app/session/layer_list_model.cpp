#include "layer_list_model.hpp"

namespace easydrc::app {

LayerListModel::LayerListModel(QObject* parent) : QAbstractListModel(parent) {}

int LayerListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : entries_.size();
}

QVariant LayerListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= entries_.size())
        return {};
    const auto& entry = entries_.at(index.row());
    switch (role) {
    case NameRole: return entry.name.toLower();
    case TypeRole: return entry.type;
    case ColorRole: return entry.color;
    case VisibleRole: return entry.visible;
    case ActiveRole: return entry.name == active_;
    case CountRole: return entry.featureCount;
    default: return {};
    }
}

QHash<int, QByteArray> LayerListModel::roleNames() const {
    return {
        {NameRole, "name"},
        {TypeRole, "type"},
        {ColorRole, "color"},
        {VisibleRole, "visible"},
        {ActiveRole, "active"},
        {CountRole, "count"},
    };
}

void LayerListModel::reset(QVector<LayerEntry> entries, const QString& active) {
    beginResetModel();
    entries_ = std::move(entries);
    active_ = active;
    if (rowOf(active_) < 0)
        active_.clear();
    endResetModel();
}

void LayerListModel::setVisible(int row, bool visible) {
    if (row < 0 || row >= entries_.size())
        return;
    auto& entry = entries_[row];
    if (entry.visible == visible)
        return;
    entry.visible = visible;
    const auto changed = index(row);
    Q_EMIT dataChanged(changed, changed, {VisibleRole});
    Q_EMIT visibilityChanged(entry.name, visible);
}

void LayerListModel::setAllVisible(bool visible) {
    for (int row = 0; row < entries_.size(); ++row) {
        if (entries_[row].visible == visible)
            continue;
        entries_[row].visible = visible;
        const auto changed = index(row);
        Q_EMIT dataChanged(changed, changed, {VisibleRole});
        Q_EMIT visibilityChanged(entries_[row].name, visible);
    }
}

void LayerListModel::invertVisibility() {
    for (int row = 0; row < entries_.size(); ++row) {
        entries_[row].visible = !entries_[row].visible;
        const auto changed = index(row);
        Q_EMIT dataChanged(changed, changed, {VisibleRole});
        Q_EMIT visibilityChanged(entries_[row].name, entries_[row].visible);
    }
}

void LayerListModel::setActive(const QString& name) {
    if (name == active_)
        return;
    const int oldRow = rowOf(active_);
    const int newRow = rowOf(name);
    active_ = newRow >= 0 ? name : QString();
    if (oldRow >= 0) {
        const auto changed = index(oldRow);
        Q_EMIT dataChanged(changed, changed, {ActiveRole});
    }
    if (newRow >= 0) {
        const auto changed = index(newRow);
        Q_EMIT dataChanged(changed, changed, {ActiveRole});
    }
}

int LayerListModel::rowOf(const QString& name) const {
    if (name.isEmpty())
        return -1;
    for (int row = 0; row < entries_.size(); ++row)
        if (entries_.at(row).name == name)
            return row;
    return -1;
}

QString LayerListModel::nameAt(int row) const {
    return row >= 0 && row < entries_.size() ? entries_.at(row).name : QString();
}

bool LayerListModel::visibleAt(int row) const {
    return row >= 0 && row < entries_.size() ? entries_.at(row).visible : false;
}

} // namespace easydrc::app

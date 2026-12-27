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
    case KeyRole: return entry.name;
    case AffectedRole: return entry.affected;
    case ArtworkRole: return entry.artwork;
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
        {KeyRole, "key"},
        {AffectedRole, "affected"},
        {ArtworkRole, "artwork"},
    };
}

void LayerListModel::reset(QVector<LayerEntry> entries, const QString& active) {
    QHash<QString, bool> previousVisibility;
    for (const auto& entry : entries_)
        previousVisibility.insert(entry.name, entry.visible);
    for (auto& entry : entries)
        entry.visible = previousVisibility.value(entry.name, entries_.isEmpty() && entry.name == active);

    beginResetModel();
    entries_ = std::move(entries);
    active_ = active;
    if (rowOf(active_) < 0)
        active_.clear();
    endResetModel();
}

void LayerListModel::updateCounts(const QVector<LayerEntry>& entries) {
    for (const auto& item : entries) {
        const int row = rowOf(item.name);
        if (row < 0 || entries_[row].featureCount == item.featureCount)
            continue;
        entries_[row].featureCount = item.featureCount;
        Q_EMIT dataChanged(index(row), index(row), {CountRole});
    }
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
}

void LayerListModel::setAllVisible(bool visible) {
    int first = -1, last = -1;
    for (int row = 0; row < entries_.size(); ++row) {
        auto& entry = entries_[row];
        if (entry.visible != visible) {
            entry.visible = visible;
            if (first < 0)
                first = row;
            last = row;
        }
    }
    if (first >= 0)
        Q_EMIT dataChanged(index(first), index(last), {VisibleRole});
}

void LayerListModel::invertVisibility() {
    for (auto& entry : entries_)
        entry.visible = !entry.visible;
    if (!entries_.isEmpty())
        Q_EMIT dataChanged(index(0), index(entries_.size() - 1), {VisibleRole});
}

bool LayerListModel::editable(int row) const {
    if (row < 0 || row >= entries_.size()) return false;
    const auto& e = entries_[row];
    return e.artwork && e.visible && (e.affected || e.name == active_);
}

void LayerListModel::setAffected(int row, bool affected) {
    if (row < 0 || row >= entries_.size() || !entries_[row].artwork) return;
    if (affected) setVisible(row, true);
    if (entries_[row].affected == affected) return;
    entries_[row].affected = affected;
    Q_EMIT dataChanged(index(row), index(row), {AffectedRole});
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

} // namespace easydrc::app

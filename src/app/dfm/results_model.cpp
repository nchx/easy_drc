#include "results_model.hpp"

#include "dfm/files.hpp"
#include "session/project_session.hpp"

#include <QColor>
#include <QDir>
#include <QPointer>
#include <QSet>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace easydrc::app {
using namespace dfm;

namespace {

QString number(double value) {
    return value != 0 && std::abs(value) < .0001 ? QString::number(value, 'g', 5)
                                                 : QString::number(value, 'f', 4);
}

QString coord(const Evidence& evidence, const DisplayUnit& unit) {
    return QStringLiteral("(%1, %2)").arg(number(unit.length(evidence.point.x())),
                                           number(unit.length(evidence.point.y())));
}

QString source(const Evidence& evidence) {
    if (!evidence.ref.valid())
        return {};
    return QStringLiteral("%1 %2 · %3 #%4")
        .arg(to_string(evidence.ref.type), qs(evidence.ref.id.to_string()), qs(evidence.source.file))
        .arg(evidence.source.ordinal);
}

QString compare(const Record& oldRecord, const Record& current) {
    if (!oldRecord.complete || !current.complete || oldRecord.content != current.content ||
        oldRecord.groupId != current.groupId || oldRecord.groupRevision != current.groupRevision)
        return QStringLiteral("不可比");
    auto issues = [](const Record& record) {
        QSet<QString> keys;
        for (const auto& rule : record.rules)
            for (const auto& layer : rule.layers)
                for (const auto& finding : layer.findings)
                    keys.insert(qs(rule.entry.key + "/" + finding.key));
        return keys;
    };
    const auto before = issues(oldRecord);
    const auto after = issues(current);
    return QStringLiteral("新增 %1 · 已消失 %2").arg((after - before).size()).arg((before - after).size());
}

QString layerText(const LayerResult& layer) {
    return layer.layer.empty() ? QStringLiteral("孔槽")
                               : qs(layer.layer + (layer.target.empty() ? "" : " → " + layer.target));
}

QString minimumLayerText(const LayerResult& layer, const Entry& entry, const DisplayUnit& unit) {
    if (presenceCheck(entry))
        return QStringLiteral("违规 %1 处").arg(layer.grades[0]);
    auto length = [&](double value) { return number(unit.length(value)) + " " + unit.name; };
    const bool filtered = filteredWidth(entry);
    if (!layer.minimum) {
        if (filtered && layer.status != Status::Empty)
            return QStringLiteral("面积过滤后无保留结果（不据此宣称无更窄铜）");
        if (layer.complete && layer.lower)
            return QStringLiteral("最小 ≥ ") + length(*layer.lower);
        return layer.complete ? QStringLiteral("最小 —") : QStringLiteral("已测 —");
    }
    if (filtered)
        return QStringLiteral("过滤后测得 ") + length(layer.minimum->value);
    if (layer.complete && !hasMinimumPoint(layer))
        return QStringLiteral("最小 ≥ ") + length(*layer.lower);
    return (layer.complete ? QStringLiteral("最小 ") : QStringLiteral("已测 ")) +
           length(layer.minimum->value);
}

QString ruleName(const Entry& entry) {
    const auto* definition = lookup(entry.id);
    return qs(definition ? definition->name : entry.id);
}

class DfmFindingsTableModel final : public QAbstractTableModel {
public:
    enum Column {
        Position,
        GradeColumn,
        Rule,
        Step,
        Layer,
        Measured,
        Limit,
        Delta,
        Area,
        Kind,
        Coordinates,
        Columns
    };
    enum Filter { ByRule, All, RedYellow, Red };
    struct Row {
        const RuleResult* rule = nullptr;
        const LayerResult* layer = nullptr;
        const Finding* finding = nullptr;
    };

    void reset(std::shared_ptr<const Record> record, const LayerResult* scope, DisplayUnit unit, int filter) {
        beginResetModel();
        record_ = std::move(record);
        items.clear();
        this->unit = std::move(unit);
        if (record_) {
            for (const auto& rule : record_->rules) {
                const auto& entry = rule.entry;
                const auto maxGrade = filter == Red || (filter == ByRule && entry.redOnly)
                                          ? Grade::Red
                                      : filter == RedYellow || (filter == ByRule && entry.redYellow)
                                          ? Grade::Yellow
                                          : Grade::Green;
                for (const auto& layer : rule.layers) {
                    if (scope && &layer != scope)
                        continue;
                    for (const auto& finding : layer.findings) {
                        if (finding.grade <= maxGrade)
                            items.push_back({&rule, &layer, &finding});
                    }
                }
            }
        }
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(items.size());
    }

    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : Columns;
    }

    void sortRows(int column, Qt::SortOrder order) {
        if (column < 0 || column >= Columns)
            return;
        beginResetModel();
        auto less = [column](const Row& left, const Row& right) {
            const auto& x = *left.finding;
            const auto& y = *right.finding;
            const auto& entry = left.rule->entry;
            const auto& otherEntry = right.rule->entry;
            switch (column) {
            case Position:
                return x.number < y.number;
            case GradeColumn:
                return x.grade < y.grade;
            case Kind:
                return findingKindText(entry, x) < findingKindText(otherEntry, y);
            case Rule:
                return left.rule != right.rule && ruleName(entry) < ruleName(otherEntry);
            case Step:
                return left.layer->step < right.layer->step;
            case Layer:
                return std::tie(left.layer->layer, left.layer->target) <
                       std::tie(right.layer->layer, right.layer->target);
            case Area:
                return x.areaDbu2 < y.areaDbu2;
            case Limit:
                return findingLimit(entry, x) < findingLimit(otherEntry, y);
            case Delta:
                return x.value - findingLimit(entry, x) < y.value - findingLimit(otherEntry, y);
            case Coordinates:
                return x.a.point.x() < y.a.point.x();
            default:
                return x.value < y.value;
            }
        };
        std::stable_sort(items.begin(), items.end(), [&](const Row& left, const Row& right) {
            return order == Qt::AscendingOrder ? less(left, right) : less(right, left);
        });
        endResetModel();
    }

    const Row* rowAt(int row) const {
        return row >= 0 && row < int(items.size()) ? &items[row] : nullptr;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (orientation == Qt::Horizontal && role == Qt::TextAlignmentRole && section >= Measured &&
            section <= Area)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole || section < 0 || section >= Columns)
            return {};
        return QStringList{QStringLiteral("编号"),
                           QStringLiteral("判定"),
                           QStringLiteral("检查规则"),
                           QStringLiteral("Step"),
                           QStringLiteral("图层"),
                           QStringLiteral("实测 ") + unit.name,
                           QStringLiteral("限值 ") + unit.name,
                           QStringLiteral("差值 ") + unit.name,
                           QStringLiteral("面积 ") + unit.areaName(),
                           QStringLiteral("类型"),
                           QStringLiteral("坐标 A → B ") + unit.name}[section];
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= int(items.size()))
            return {};
        const auto& row = items[index.row()];
        const auto& finding = *row.finding;
        const auto& entry = row.rule->entry;
        if (role == Qt::ToolTipRole) {
            QStringList lines{
                ruleName(entry) + QStringLiteral(" · ") + qs(entry.id + "@" + entry.version),
                qs(row.layer->step) + QStringLiteral(" / ") + layerText(*row.layer) + QStringLiteral(" · ") +
                    statusText(row.layer->status),
                presenceCheck(entry) ? QStringLiteral("命中即违规") : QStringLiteral("红 %1 · 黄 %2 · 绿 %3 %4")
                    .arg(unit.length(entry.bands.red))
                    .arg(unit.length(entry.bands.yellow))
                    .arg(unit.length(entry.bands.green))
                    .arg(unit.name),
                finding.angleDeg > 0 ? QStringLiteral("凹角 %1° · 上限 %2°").arg(finding.angleDeg).arg(entry.maxAngleDeg) : QString(),
                presenceCheck(entry) ? QString() : QStringLiteral("搜索范围 %1 %2")
                    .arg(unit.length(row.layer->search))
                    .arg(unit.name),
                finding.widthKind == WidthKind::None && finding.region.empty()
                    ? QString()
                    : QStringLiteral("%1 · 面积 %2 %3 · 阈值 %4 %5 · 区域 %6 · 孔 %7")
                          .arg(findingKindText(entry, finding))
                          .arg(unit.area(finding.areaDbu2))
                          .arg(unit.areaName())
                          .arg(unit.length(finding.limitDbu))
                          .arg(unit.name)
                          .arg(qint64(finding.region.size()))
                          .arg([&] {
                              unsigned holes = 0;
                              for (const auto& polygon : finding.region)
                                  holes += polygon.holes();
                              return holes;
                          }()),
                coord(finding.a, unit) +
                    (finding.line ? QStringLiteral(" → ") + coord(finding.b, unit) : QString()) +
                    QStringLiteral(" ") + unit.name,
                source(finding.a),
                source(finding.b)};
            lines.removeAll(QString());
            return lines.join(QStringLiteral("\n"));
        }
        if (role == Qt::ForegroundRole) {
            if (index.column() == GradeColumn)
                return QColor(QStringList{QStringLiteral("#ff858c"), QStringLiteral("#eac372"),
                                          QStringLiteral("#6cc7a8"), QStringLiteral("#a3b1bb")}
                                  .value(int(finding.grade)));
            return {};
        }
        if (role == Qt::TextAlignmentRole) {
            if (index.column() >= Measured && index.column() <= Area)
                return int(Qt::AlignRight | Qt::AlignVCenter);
            return {};
        }
        if (role != Qt::DisplayRole)
            return {};
        switch (index.column()) {
        case Position:
            return QStringLiteral("#") + QString::number(finding.number);
        case GradeColumn:
            return gradeText(finding.grade);
        case Kind:
            return findingKindText(entry, finding);
        case Rule:
            return ruleName(entry);
        case Step:
            return qs(row.layer->step);
        case Layer:
            return layerText(*row.layer);
        case Measured:
            return presenceCheck(entry) ? QStringLiteral("—") : number(unit.length(finding.value));
        case Area:
            return finding.widthKind == WidthKind::None && finding.region.empty() ? QString()
                                                        : QString::number(unit.area(finding.areaDbu2), 'g', 8);
        case Limit:
            return presenceCheck(entry) ? QStringLiteral("—") : number(unit.length(findingLimit(entry, finding)));
        case Delta:
            return presenceCheck(entry) ? QStringLiteral("—") : number(unit.length(finding.value - findingLimit(entry, finding)));
        default:
            return coord(finding.a, unit) + (finding.line ? QStringLiteral(" → ") + coord(finding.b, unit)
                                                          : QString());
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        return {{Qt::DisplayRole, "display"},
                {Qt::ToolTipRole, "tooltip"},
                {Qt::ForegroundRole, "foreground"}};
    }

    DisplayUnit unit;

private:
    std::shared_ptr<const Record> record_;
    std::vector<Row> items;
};

} // namespace

struct DfmResultsModel::Private {
    QPointer<ProjectSession> session;
    QPointer<DfmController> controller;
    std::vector<std::shared_ptr<const Record>> runs;
    std::vector<std::pair<const RuleResult*, const LayerResult*>> rows;
    std::shared_ptr<const Record> record;
    std::unique_ptr<DfmFindingsTableModel> findingsModel;
    QStringList histories;
    QVariantList scopes;
    int historyIndex = -1;
    int scopeIndex = 0;
    int filterIndex = 0;
    QString summary;
    QString summaryTooltip;
    QString countText;
    QString overview;
    QString minimumText = QStringLiteral("定位最小值");
    QString lastError;
    bool minimumVisible = false;
    bool minimumEnabled = false;
    int sortColumn = DfmFindingsTableModel::Measured;
    bool sortAscending = true;

    QMetaObject::Connection unitConnection;
    QMetaObject::Connection revisionConnection;
    QMetaObject::Connection projectConnection;
    QMetaObject::Connection changedConnection;

    Private() : findingsModel(std::make_unique<DfmFindingsTableModel>()) {}
};

DfmResultsModel::DfmResultsModel(ProjectSession* session, QObject* parent)
    : QObject(parent), d(std::make_unique<Private>()) {
    d->session = session;
    bindSession();
    refresh();
}

DfmResultsModel::~DfmResultsModel() = default;

QStringList DfmResultsModel::histories() const {
    return d->histories;
}

QVariantList DfmResultsModel::scopes() const {
    return d->scopes;
}

QStringList DfmResultsModel::filters() const {
    return {QStringLiteral("按规则"), QStringLiteral("全部"), QStringLiteral("红黄"),
            QStringLiteral("仅红")};
}

int DfmResultsModel::historyIndex() const {
    return d->historyIndex;
}

int DfmResultsModel::scopeIndex() const {
    return d->scopeIndex;
}

int DfmResultsModel::filterIndex() const {
    return d->filterIndex;
}

QString DfmResultsModel::summary() const {
    return d->summary;
}

QString DfmResultsModel::summaryTooltip() const {
    return d->summaryTooltip;
}

QString DfmResultsModel::countText() const {
    return d->countText;
}

QString DfmResultsModel::overview() const {
    return d->overview;
}

bool DfmResultsModel::minimumVisible() const {
    return d->minimumVisible;
}

bool DfmResultsModel::minimumEnabled() const {
    return d->minimumEnabled;
}

QString DfmResultsModel::minimumText() const {
    return d->minimumText;
}

QString DfmResultsModel::lastError() const {
    return d->lastError;
}

QUrl DfmResultsModel::suggestedExportBaseUrl() const {
    if (!d->record)
        return {};
    QString folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (folder.isEmpty())
        folder = QDir::homePath();
    return QUrl::fromLocalFile(QDir(folder).filePath(QStringLiteral("dfm-%1").arg(d->record->run)));
}

int DfmResultsModel::sortColumn() const {
    return d->sortColumn;
}

bool DfmResultsModel::sortAscending() const {
    return d->sortAscending;
}

QAbstractTableModel* DfmResultsModel::findings() const {
    return d->findingsModel.get();
}

void DfmResultsModel::setHistoryIndex(int index) {
    if (index < -1)
        index = -1;
    if (index >= int(d->runs.size()))
        index = int(d->runs.size()) - 1;
    if (d->historyIndex == index)
        return;
    d->historyIndex = index;
    rebuildRecord();
    Q_EMIT changed();
}

void DfmResultsModel::setScopeIndex(int index) {
    index = std::clamp(index, 0, int(d->rows.size()));
    if (d->scopeIndex == index)
        return;
    d->scopeIndex = index;
    rebuildView();
    Q_EMIT changed();
}

void DfmResultsModel::setFilterIndex(int index) {
    index = std::clamp(index, 0, 3);
    if (d->filterIndex == index)
        return;
    d->filterIndex = index;
    rebuildView();
    Q_EMIT changed();
}

void DfmResultsModel::refresh() {
    if (!d->session) {
        d->runs.clear();
        d->historyIndex = -1;
        clearRecord();
        Q_EMIT changed();
        return;
    }

    auto& currentController = d->session->dfmController();
    if (d->controller != &currentController)
        bindSession();

    const auto& source = currentController.history();
    const bool countChanged = source.size() != d->runs.size();
    d->runs.assign(source.begin(), source.end());
    rebuildHistory();

    if (d->runs.empty()) {
        d->historyIndex = -1;
        clearRecord();
        Q_EMIT changed();
        return;
    }

    if (countChanged || d->historyIndex < 0 || d->historyIndex >= int(d->runs.size()))
        d->historyIndex = 0;
    if (!d->record)
        rebuildRecord();
    else if (countChanged || d->historyIndex == 0 && d->record != d->runs.back())
        rebuildRecord();
    else
        rebuildView();
    Q_EMIT changed();
}

void DfmResultsModel::rebuildHistory() {
    QStringList values;
    for (auto iterator = d->runs.rbegin(); iterator != d->runs.rend(); ++iterator) {
        const auto& record = **iterator;
        values.append(QStringLiteral("#%1 · r%2 · %3")
                          .arg(record.run)
                          .arg(record.revision)
                          .arg(qs(record.groupName)));
    }
    d->histories = std::move(values);
}

void DfmResultsModel::clearRecord() {
    d->record.reset();
    d->rows.clear();
    d->scopes = QVariantList{
        QVariantMap{{QStringLiteral("label"), QStringLiteral("全部范围")},
                    {QStringLiteral("tooltip"), QStringLiteral("按检查规则、Step 和图层筛选")}}};
    d->overview.clear();
    d->summary = QStringLiteral("暂无检查记录");
    d->summaryTooltip.clear();
    d->countText.clear();
    d->minimumText = QStringLiteral("定位最小值");
    d->minimumVisible = false;
    d->minimumEnabled = false;
    d->findingsModel->reset(nullptr, nullptr, d->session ? d->session->displayUnit() : DisplayUnit{}, 0);
}

void DfmResultsModel::rebuildRecord() {
    const auto previous = d->record;
    const int previousScope = d->scopeIndex;
    clearRecord();

    if (!d->session || d->historyIndex < 0 || d->historyIndex >= int(d->runs.size())) {
        return;
    }

    d->record = d->runs[d->runs.size() - 1 - d->historyIndex];
    const auto& record = *d->record;
    const auto unit = d->session->displayUnit();
    uint64_t red = 0;
    uint64_t yellow = 0;
    uint64_t green = 0;
    struct Minimum {
        double measured = std::numeric_limits<double>::infinity();
        double lower = std::numeric_limits<double>::infinity();
        bool applicable = false;
    } gap, notch, widthInfo;
    bool widthFiltered = false;

    d->scopes = QVariantList{
        QVariantMap{{QStringLiteral("label"), QStringLiteral("全部范围")},
                    {QStringLiteral("tooltip"), QStringLiteral("按检查规则、Step 和图层筛选")}}};
    for (const auto& rule : record.rules) {
        for (const auto& layer : rule.layers) {
            d->rows.emplace_back(&rule, &layer);
            if (rule.entry.id == "R2D-001" || rule.entry.id == "R2D-002" || rule.entry.id == "R2D-003") {
                auto& summary = rule.entry.id == "R2D-001" ? widthInfo : rule.entry.id == "R2D-003" ? notch : gap;
                if (layer.status != Status::Empty) {
                    summary.applicable = true;
                    widthFiltered = widthFiltered || filteredWidth(rule.entry);
                }
                if (layer.minimum)
                    summary.measured = std::min(summary.measured, layer.minimum->value);
                if (layer.lower)
                    summary.lower = std::min(summary.lower, *layer.lower);
            }
            red += layer.grades[0];
            yellow += layer.grades[1];
            green += layer.grades[2];
            const auto name = ruleName(rule.entry) + QStringLiteral(" · ") + qs(layer.step) +
                              QStringLiteral(" / ") + layerText(layer);
            const auto coverage =
                layer.units.known ? QStringLiteral("%1/%2")
                                         .arg(layer.units.done() - layer.units.get(Status::Cancelled) -
                                              layer.units.get(Status::Skipped))
                                         .arg(layer.units.planned)
                                   : QStringLiteral("未知");
            d->scopes.append(QVariantMap{
                {QStringLiteral("label"), name + QStringLiteral(" · ") + statusText(layer.status)},
                {QStringLiteral("tooltip"),
                 name + QStringLiteral(" · 覆盖 ") + coverage + QStringLiteral(" · ") +
                      minimumLayerText(layer, rule.entry, unit) + (presenceCheck(rule.entry) ? QString() : QStringLiteral(" · 红线 ") +
                     number(unit.length(rule.entry.bands.red)) + QStringLiteral(" ") + unit.name +
                     QStringLiteral(" · 搜索 ") + number(unit.length(layer.search)) +
                     QStringLiteral(" ") + unit.name)},
            });
        }
    }

    const bool filteredWithoutResult =
        record.complete && widthFiltered && widthInfo.applicable && !std::isfinite(widthInfo.measured);
    QString state;
    if (record.passed)
        state = QStringLiteral("全部通过");
    else if (!record.complete)
        state = qs(record.state) + QStringLiteral(" · 部分结果");
    else if (!record.unmet.empty())
        state = QStringLiteral("必检未满足");
    else if (red)
        state = QStringLiteral("检查完成");
    else
        state = widthInfo.applicable || gap.applicable || notch.applicable ? QStringLiteral("检查完成") : QStringLiteral("无适用对象");

    d->overview = (d->controller && d->controller->current(record) ? QString()
                                                                   : QStringLiteral("过期只读 · ")) +
                  state;
    d->overview += QStringLiteral("  ·  违规 %1  ·  警告 %2  ·  提示 %3").arg(red).arg(yellow).arg(green);
    auto appendGap = [&](const Minimum& result, const QString& label) {
        const auto value = std::min(result.lower, result.measured);
        if (record.complete && result.applicable && std::isfinite(value)) {
            const auto comparator = result.lower < result.measured ? QStringLiteral("≥ ") : QString();
            d->overview += label + comparator + number(unit.length(value)) + QStringLiteral(" ") + unit.name;
        }
    };
    appendGap(gap, QStringLiteral("  ·  铜间距 "));
    appendGap(notch, QStringLiteral("  ·  铜凹槽 "));
    const double width = widthFiltered ? widthInfo.measured : std::min(widthInfo.lower, widthInfo.measured);
    if (record.complete && widthInfo.applicable && std::isfinite(width)) {
        const auto prefix = widthFiltered ? QStringLiteral("过滤后测得 ")
                            : widthInfo.lower < widthInfo.measured ? QStringLiteral("≥ ")
                                                    : QString();
        d->overview += QStringLiteral("  ·  铜宽 ") + prefix + number(unit.length(width)) +
                       QStringLiteral(" ") + unit.name;
    } else if (filteredWithoutResult) {
        d->overview += QStringLiteral("  ·  铜宽面积过滤后无保留结果（不据此宣称无更窄铜）");
    }
    if (d->historyIndex + 1 < int(d->runs.size()))
        d->overview += QStringLiteral("  ·  ") +
                       compare(*d->runs[d->runs.size() - 2 - d->historyIndex], record);

    d->scopeIndex = previous == d->record && previousScope > 0 && previousScope <= int(d->rows.size())
                        ? previousScope
                        : 0;
    rebuildView();
}

void DfmResultsModel::rebuildView() {
    if (!d->session || !d->record) {
        d->findingsModel->reset(nullptr, nullptr, d->session ? d->session->displayUnit() : DisplayUnit{},
                                d->filterIndex);
        return;
    }

    const auto scope = d->scopeIndex > 0 && d->scopeIndex <= int(d->rows.size())
                           ? d->rows[d->scopeIndex - 1].second
                           : nullptr;
    const auto* entry = scope && d->scopeIndex > 0 ? &d->rows[d->scopeIndex - 1].first->entry : nullptr;
    d->minimumVisible = scope != nullptr;
    d->minimumEnabled = scope && d->controller && d->controller->current(*d->record);
    if (scope) {
        d->minimumText = entry && presenceCheck(*entry) && scope->minimum ? QStringLiteral("定位违规")
                         : hasMinimumPoint(*scope)
                             ? QStringLiteral("定位最小值")
                             : QStringLiteral("查看范围");
    } else {
        d->minimumText = QStringLiteral("定位最小值");
    }

    d->findingsModel->reset(d->record, scope, d->session->displayUnit(), d->filterIndex);
    d->findingsModel->sortRows(d->sortColumn, d->sortAscending ? Qt::AscendingOrder : Qt::DescendingOrder);

    size_t total = 0;
    for (const auto& row : d->rows)
        if (!scope || row.second == scope)
            total += row.second->findings.size();

    QString text = d->overview;
    if (scope) {
        text = (d->minimumEnabled ? QString() : QStringLiteral("过期只读 · ")) +
               statusText(scope->status) + (scope->complete ? QString() : QStringLiteral(" · 未完成")) +
               QStringLiteral(" · ") + minimumLayerText(*scope, *entry, d->session->displayUnit()) +
               QStringLiteral(" · 红 %1 · 黄 %2 · 绿 %3")
                   .arg(scope->grades[0])
                   .arg(scope->grades[1])
                   .arg(scope->grades[2]);
    }

    const bool layerFilteredWithoutResult =
        scope && scope->status != Status::Empty && entry && filteredWidth(*entry) && !scope->minimum;
    d->countText = d->findingsModel->rowCount()
                       ? QStringLiteral("显示 %1/%2").arg(d->findingsModel->rowCount()).arg(total)
                   : total ? QStringLiteral("筛选后无记录")
                   : d->rows.empty() ? QStringLiteral("请查看日志")
                   : layerFilteredWithoutResult ? QStringLiteral("面积过滤后无保留结果")
                                                : QStringLiteral("无明细");
    d->summary = text;
    d->summaryTooltip = text;
    for (const auto& diagnostic : d->record->diagnostics)
        d->summaryTooltip += QStringLiteral("\n") +
                             qs(diagnostic.step + " " + diagnostic.layer + " " + diagnostic.message);
}

void DfmResultsModel::bindSession() {
    QObject::disconnect(d->unitConnection);
    QObject::disconnect(d->revisionConnection);
    QObject::disconnect(d->projectConnection);
    QObject::disconnect(d->changedConnection);

    d->controller = nullptr;
    d->runs.clear();
    d->historyIndex = -1;
    d->record.reset();
    if (!d->session) {
        clearRecord();
        return;
    }

    auto& controller = d->session->dfmController();
    d->controller = &controller;
    d->unitConnection = connect(d->session, &ProjectSession::unitChanged, this, [this] {
        if (d->record) {
            rebuildRecord();
            Q_EMIT changed();
        }
    });
    d->revisionConnection = connect(d->session, &ProjectSession::revisionChanged, this, [this] {
        refresh();
    });
    d->projectConnection = connect(d->session, &ProjectSession::projectChanged, this, [this] {
        bindSession();
        refresh();
    });
    d->changedConnection = connect(&controller, &DfmController::changed, this, [this] {
        refresh();
    });
}

void DfmResultsModel::locateRow(int row) {
    if (!d->session || !d->record || !d->controller || !d->controller->current(*d->record))
        return;
    const auto* item = d->findingsModel->rowAt(row);
    if (!item)
        return;
    d->session->locate(*d->record, *item->layer, item->finding,
                       findingLimit(item->rule->entry, *item->finding),
                       findingKindText(item->rule->entry, *item->finding));
}

void DfmResultsModel::locateMinimum() {
    if (!d->session || !d->record || !d->controller || !d->controller->current(*d->record) ||
        d->scopeIndex <= 0 || d->scopeIndex > int(d->rows.size()))
        return;
    const auto& pair = d->rows[d->scopeIndex - 1];
    const auto* layer = pair.second;
    const auto& minimum = layer->minimum;
    const bool exact = hasMinimumPoint(*layer);
    d->session->locate(*d->record, *layer, exact ? &*minimum : nullptr,
                       exact ? findingLimit(pair.first->entry, *minimum) : pair.first->entry.bands.red,
                       exact ? findingKindText(pair.first->entry, *minimum) : QString());
    if (!exact) {
        d->summary = filteredWidth(pair.first->entry) && !minimum
                         ? QStringLiteral("面积过滤后无保留结果（不据此宣称无更窄铜）")
                         : QStringLiteral("无精确测量点，仅查看范围");
        d->summaryTooltip = d->summary;
        Q_EMIT changed();
    }
}

void DfmResultsModel::exportToUrl(const QUrl& url) {
    if (!d->session || !d->record) {
        d->lastError = QStringLiteral("当前没有可导出的检查记录。");
        Q_EMIT errorOccurred(d->lastError);
        Q_EMIT changed();
        return;
    }
    if (!url.isLocalFile()) {
        d->lastError = QStringLiteral("请选择本地导出文件。");
        Q_EMIT errorOccurred(d->lastError);
        Q_EMIT changed();
        return;
    }
    try {
        exportReport(*d->record, url.toLocalFile(), d->session->displayUnit());
        d->lastError.clear();
        Q_EMIT changed();
    } catch (const std::exception& exception) {
        d->lastError = QString::fromUtf8(exception.what());
        Q_EMIT errorOccurred(d->lastError);
        Q_EMIT changed();
    }
}

void DfmResultsModel::sortFindings(int column, bool ascending) {
    if (column < 0 || column >= DfmFindingsTableModel::Columns)
        return;
    d->sortColumn = column;
    d->sortAscending = ascending;
    d->findingsModel->sortRows(column, ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    Q_EMIT changed();
}

} // namespace easydrc::app

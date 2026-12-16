#include "panel.hpp"
#include "files.hpp"
#include "style.hpp"
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QSet>
#include <cmath>
#include <limits>
namespace easydrc::app {
using namespace dfm;
namespace {
QString number(double x) {
    return x != 0 && std::abs(x) < .0001 ? QString::number(x, 'g', 5) : QString::number(x, 'f', 4);
}
QString coord(const Evidence &e, const DisplayUnit &unit) {
    return QString("(%1, %2)").arg(number(unit.length(e.point.x())), number(unit.length(e.point.y())));
}
QString source(const Evidence &e) {
    if (!e.ref.valid())
        return {};
    return QString("%1 %2 · %3 #%4")
        .arg(to_string(e.ref.type), qs(e.ref.id.to_string()), qs(e.source.file))
        .arg(e.source.ordinal);
}
QString compare(const Record &old, const Record &current) {
    if (!old.complete || !current.complete || old.content != current.content || old.groupId != current.groupId ||
        old.groupRevision != current.groupRevision)
        return "不可比";
    auto issues = [](auto &r) {
        QSet<QString> keys;
        for (auto &rule : r.rules)
            for (auto &l : rule.layers)
                for (auto &f : l.findings)
                    keys.insert(qs(rule.entry.key + "/" + f.key));
        return keys;
    };
    auto before = issues(old), after = issues(current);
    return QString("新增 %1 · 已消失 %2").arg((after - before).size()).arg((before - after).size());
}
QString layerText(const LayerResult &l) {
    return l.layer.empty() ? "孔槽" : qs(l.layer + (l.target.empty() ? "" : " → " + l.target));
}
QString minimumText(const LayerResult &l, const Entry &entry, const DisplayUnit &unit) {
    auto length = [&](double value) { return number(unit.length(value)) + " " + unit.name; };
    const bool filtered = filteredWidth(entry);
    if (!l.minimum) {
        if (filtered && l.status != Status::Empty)
            return "面积过滤后无保留结果（不据此宣称无更窄铜）";
        if (l.complete && l.lower)
            return QStringLiteral("最小 ≥ ") + length(*l.lower);
        return l.complete ? "最小 —" : "已测 —";
    }
    if (filtered)
        return QStringLiteral("过滤后测得 ") + length(l.minimum->value);
    if (l.complete && !filteredWidth(entry) && l.lower && (!l.minimum || *l.lower < l.minimum->value))
        return QStringLiteral("最小 ≥ ") + length(*l.lower);
    return (l.complete ? QStringLiteral("最小 ") : QStringLiteral("已测 ")) + length(l.minimum->value);
}
QString ruleName(const Entry &e) {
    auto d = lookup(e.id);
    return qs(d ? d->name : e.id);
}
} // namespace

class DetailModel : public QAbstractTableModel {
  public:
    using QAbstractTableModel::QAbstractTableModel;
    enum Column { Position, GradeColumn, Rule, Step, Layer, Measured, Limit, Delta, Area, Kind, Coordinates, Columns };
    enum Filter { ByRule, All, RedYellow, Red };
    struct Row {
        const RuleResult *rule;
        const LayerResult *layer;
        const Finding *finding;
    };
    std::vector<Row> items;
    DisplayUnit unit;

    // The dock keeps the immutable record alive until all rows have been cleared.
    void reset(const Record *record, const LayerResult *scope, ProjectSession *session, int filter) {
        beginResetModel();
        items.clear();
        if (session)
            unit = session->displayUnit();
        if (record)
            for (auto &r : record->rules) {
                const auto &e = r.entry;
                const auto maxGrade = filter == Red || (filter == ByRule && e.redOnly)           ? Grade::Red
                                      : filter == RedYellow || (filter == ByRule && e.redYellow) ? Grade::Yellow
                                                                                                 : Grade::Green;
                for (auto &l : r.layers)
                    if (!scope || &l == scope)
                        for (auto &f : l.findings)
                            if (f.grade <= maxGrade)
                                items.push_back({&r, &l, &f});
            }
        endResetModel();
    }
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : int(items.size()); }
    int columnCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : Columns; }
    void sort(int column, Qt::SortOrder order) override {
        if (column < 0 || column >= Columns)
            return;
        beginResetModel();
        auto less = [column](const Row &a, const Row &b) {
            auto &x = *a.finding, &y = *b.finding;
            auto &e = a.rule->entry, &f = b.rule->entry;
            switch (column) {
            case Position:
                return x.number < y.number;
            case GradeColumn:
                return x.grade < y.grade;
            case Kind:
                return x.widthKind < y.widthKind;
            case Rule:
                return a.rule != b.rule && lookup(e.id)->name < lookup(f.id)->name;
            case Step:
                return a.layer->step < b.layer->step;
            case Layer:
                return std::tie(a.layer->layer, a.layer->target) < std::tie(b.layer->layer, b.layer->target);
            case Area:
                return x.areaDbu2 < y.areaDbu2;
            case Limit:
                return findingLimit(e, x) < findingLimit(f, y);
            case Delta:
                return x.value - findingLimit(e, x) < y.value - findingLimit(f, y);
            case Coordinates:
                return x.a.point.x() < y.a.point.x();
            default:
                return x.value < y.value;
            }
        };
        std::stable_sort(items.begin(), items.end(), [&](const Row &a, const Row &b) {
            return order == Qt::AscendingOrder ? less(a, b) : less(b, a);
        });
        endResetModel();
    }
    QVariant headerData(int i, Qt::Orientation o, int role) const override {
        if (o == Qt::Horizontal && role == Qt::TextAlignmentRole && i >= Measured && i <= Area)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (o != Qt::Horizontal || role != Qt::DisplayRole || i < 0 || i >= Columns)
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
                           QStringLiteral("坐标 A → B ") + unit.name}[i];
    }
    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() >= int(items.size()))
            return {};
        auto [rule, layer, finding] = items[index.row()];
        auto &f = *finding;
        auto &e = rule->entry;
        if (role == Qt::ToolTipRole) {
            QStringList lines{
                ruleName(e) + " · " + qs(e.id + "@" + e.version),
                qs(layer->step) + " / " + layerText(*layer) + " · " + statusText(layer->status),
                QString("红 %1 · 黄 %2 · 绿 %3 %4").arg(unit.length(e.bands.red)).arg(unit.length(e.bands.yellow))
                    .arg(unit.length(e.bands.green)).arg(unit.name),
                QString("搜索范围 %1 %2").arg(unit.length(layer->search)).arg(unit.name),
                f.widthKind == WidthKind::None
                    ? QString()
                    : QString("%1 · 面积 %2 %3 · 阈值 %4 %5 · 区域 %6 · 孔 %7")
                          .arg(findingKindText(e, f))
                          .arg(unit.area(f.areaDbu2))
                          .arg(unit.areaName())
                          .arg(unit.length(f.limitDbu))
                          .arg(unit.name)
                          .arg(qint64(f.region.size()))
                          .arg([&] {
                              unsigned holes = 0;
                              for (auto &polygon : f.region)
                                  holes += polygon.holes();
                              return holes;
                          }()),
                coord(f.a, unit) +
                    (f.line ? QStringLiteral(" → ") + coord(f.b, unit) : QString()) + QStringLiteral(" ") + unit.name,
                source(f.a),
                source(f.b)};
            lines.removeAll("");
            return lines.join("\n");
        }
        if (role == Qt::ForegroundRole && index.column() == GradeColumn)
            return QColor(QStringList{"#ff858c", "#eac372", "#6cc7a8", "#a3b1bb"}[int(f.grade)]);
        if (role == Qt::TextAlignmentRole && index.column() >= Measured && index.column() <= Area)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (role != Qt::DisplayRole)
            return {};
        switch (index.column()) {
        case Position:
            return QStringLiteral("#") + QString::number(f.number);
        case GradeColumn:
            return gradeText(f.grade);
        case Kind:
            return findingKindText(e, f);
        case Rule:
            return ruleName(e);
        case Step:
            return qs(layer->step);
        case Layer:
            return layerText(*layer);
        case Measured:
            return number(unit.length(f.value));
        case Area:
            return f.widthKind == WidthKind::None ? QString() : QString::number(unit.area(f.areaDbu2), 'g', 8);
        case Limit:
            return number(unit.length(findingLimit(e, f)));
        case Delta:
            return number(unit.length(f.value - findingLimit(e, f)));
        default:
            return coord(f.a, unit) + (f.line ? QStringLiteral(" → ") + coord(f.b, unit) : QString());
        }
    }
};

Results::Results(QWidget *parent) : QDockWidget("检查结果", parent) {
    setObjectName("dfmResults");
    auto body = new QWidget;
    body->setObjectName("dfmBody");
    body->setStyleSheet(dfmStyle());
    setWidget(body);
    auto box = new QVBoxLayout(body);
    box->setContentsMargins(6, 4, 6, 4);
    box->setSpacing(4);
    auto top = new QHBoxLayout;
    top->setSpacing(6);
    box->addLayout(top);
    auto combo = [&](QString name, int width) {
        auto field = new DfmComboBox;
        field->setObjectName(name);
        field->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        field->setMinimumWidth(84);
        field->setMaximumWidth(width);
        field->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        top->addWidget(field, 2);
        return field;
    };
    history = combo("dfmHistory", 175);
    scope = combo("dfmScope", 208);
    scope->view()->setMinimumWidth(330);
    minimum = new QPushButton("定位最小值");
    top->addWidget(minimum);
    summary = new QLabel;
    summary->setObjectName("dfmSummary");
    summary->setTextFormat(Qt::PlainText);
    summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    top->addWidget(summary, 6);
    count = new QLabel;
    count->setProperty("muted", true);
    top->addWidget(count);
    filter = new DfmComboBox;
    filter->setObjectName("dfmFilter");
    filter->addItems({"按规则", "全部", "红黄", "仅红"});
    top->addWidget(filter);
    save = new QPushButton("导出全量");
    top->addWidget(save);

    findings = new QTableView;
    findings->setObjectName("dfmFindings");
    box->addWidget(findings, 1);
    model = new DetailModel(findings);
    findings->setModel(model);
    setupDfmTable(findings, 25);
    const int widths[] = {68, 86, 130, 90, 145, 100, 88, 88, 110, 72, 320};
    for (int i = 0; i < DetailModel::Columns; ++i)
        findings->setColumnWidth(i, widths[i]);
    auto header = findings->horizontalHeader();
    header->setStretchLastSection(true);
    header->setSortIndicator(DetailModel::Measured, Qt::AscendingOrder);
    findings->setSortingEnabled(true);
    connect(history, &QComboBox::currentIndexChanged, this, &Results::showRecord);
    connect(filter, &QComboBox::currentIndexChanged, this, &Results::refresh);
    connect(scope, &QComboBox::currentIndexChanged, this, &Results::refresh);
    connect(minimum, &QPushButton::clicked, this, [this] { locate(-1); });
    connect(findings, &QTableView::clicked, this, [this](auto idx) { locate(idx.row()); });
    connect(findings, &QTableView::activated, this, [this](auto idx) { locate(idx.row()); });
    connect(save, &QPushButton::clicked, this, [this] {
        auto r = record;
        if (!r || !session)
            return;
        const auto display = session->displayUnit();
        auto path = QFileDialog::getSaveFileName(this, "导出全量检查结果",
                                                 QStringLiteral("dfm-") + QString::number(r->run) +
                                                     QStringLiteral(".json"),
                                                 "JSON (*.json);;HTML (*.html);;CSV (*.csv)");
        if (path.isEmpty())
            return;
        try {
            exportReport(*r, path, display);
        } catch (const std::exception &x) {
            QMessageBox::warning(this, "导出失败", QString::fromUtf8(x.what()));
        }
    });
}
void Results::bind(ProjectSession *s) {
    int index = session == s ? history->currentIndex() : 0;
    if (!s || !session || s != session || history->count() != int(s->dfmController().history().size()))
        index = 0;
    session = s;
    QSignalBlocker block(history);
    history->clear();
    if (s) {
        auto &runs = s->dfmController().history();
        for (auto i = runs.rbegin(); i != runs.rend(); ++i)
            history->addItem(QString("#%1 · r%2 · %3").arg((*i)->run).arg((*i)->revision).arg(qs((*i)->groupName)));
    }
    history->setCurrentIndex(index);
    showRecord(history->currentIndex());
}
void Results::showRecord(int index) {
    const QSignalBlocker block(scope);
    auto previous = record;
    int previousScope = scope->currentIndex();
    model->reset(nullptr, nullptr, session, 0);
    record.reset();
    rows.clear();
    scope->clear();
    scope->addItem("全部范围");
    overview.clear();
    summary->setText("暂无检查记录");
    summary->setToolTip({});
    count->clear();
    minimum->hide();
    history->setToolTip(history->currentText());
    scope->setToolTip({});
    const bool valid = session && index >= 0 && index < int(session->dfmController().history().size());
    save->setEnabled(valid);
    scope->setEnabled(valid);
    filter->setEnabled(valid);
    if (!valid)
        return;
    auto &c = session->dfmController();
    auto &runs = c.history();
    record = runs[runs.size() - 1 - index];
    auto &r = *record;
    const auto unit = session->displayUnit();
    uint64_t red = 0, yellow = 0, green = 0;
    double gapMin = std::numeric_limits<double>::infinity();
    double gapLower = std::numeric_limits<double>::infinity();
    double widthMin = std::numeric_limits<double>::infinity();
    double widthLower = std::numeric_limits<double>::infinity();
    bool gapApplicable = false, widthApplicable = false, widthFiltered = false;
    for (auto &rule : r.rules)
        for (auto &l : rule.layers) {
            rows.emplace_back(&rule, &l);
            if (rule.coverage == Coverage::Layer) {
                auto &minimum = rule.entry.id == "R2D-001" ? widthMin : gapMin;
                auto &limit = rule.entry.id == "R2D-001" ? widthLower : gapLower;
                if (l.status != Status::Empty) {
                    if (rule.entry.id == "R2D-001") {
                        widthApplicable = true;
                        widthFiltered = widthFiltered || filteredWidth(rule.entry);
                    } else {
                        gapApplicable = true;
                    }
                }
                if (l.minimum)
                    minimum = std::min(minimum, l.minimum->value);
                if (l.lower)
                    limit = std::min(limit, *l.lower);
            }
            red += l.grades[0];
            yellow += l.grades[1];
            green += l.grades[2];
            auto name = ruleName(rule.entry) + " · " + qs(l.step) + " / " + layerText(l);
            auto coverage =
                l.units.known ? QString("%1/%2")
                                    .arg(l.units.done() - l.units.get(Status::Cancelled) - l.units.get(Status::Skipped))
                                    .arg(l.units.planned)
                              : "未知";
            scope->addItem(name + " · " + statusText(l.status));
            scope->setItemData(scope->count() - 1,
                               name + " · 覆盖 " + coverage + " · " + minimumText(l, rule.entry, unit) +
                                   " · 红线 " + number(unit.length(rule.entry.bands.red)) + " " + unit.name +
                                   " · 搜索 " + number(unit.length(l.search)) + " " + unit.name,
                               Qt::ToolTipRole);
        }
    const bool filteredWithoutResult = r.complete && widthFiltered && widthApplicable && !std::isfinite(widthMin);
    QString state;
    if (filteredWithoutResult)
        state = QStringLiteral("面积过滤后无保留结果（不据此宣称无更窄铜）");
    else if (r.passed)
        state = QStringLiteral("全部通过");
    else if (!r.complete)
        state = qs(r.state) + QStringLiteral(" · 部分结果");
    else if (!r.unmet.empty())
        state = QStringLiteral("必检未满足");
    else if (red)
        state = QStringLiteral("检查完成");
    else
        state = widthApplicable || gapApplicable ? QStringLiteral("检查完成") : QStringLiteral("无适用对象");
    overview = (c.current(r) ? QString() : QStringLiteral("过期只读 · ")) + state;
    overview += QString("  ·  违规 %1  ·  警告 %2  ·  提示 %3").arg(red).arg(yellow).arg(green);
    if (r.complete && gapApplicable && std::isfinite(std::min(gapLower, gapMin))) {
        const QString comparator = gapLower < gapMin ? QStringLiteral("≥ ") : QString();
        overview += QStringLiteral("  ·  铜间距 ") + comparator +
                    number(unit.length(std::min(gapLower, gapMin))) + QStringLiteral(" ") + unit.name;
    }
    const double width = widthFiltered ? widthMin : std::min(widthLower, widthMin);
    if (r.complete && widthApplicable && std::isfinite(width)) {
        const QString prefix =
            widthFiltered ? QStringLiteral("过滤后测得 ")
            : widthLower < widthMin ? QStringLiteral("≥ ")
                                    : QString();
        overview += QStringLiteral("  ·  铜宽 ") + prefix + number(unit.length(width)) + QStringLiteral(" ") + unit.name;
    } else if (filteredWithoutResult) {
        overview += QStringLiteral("  ·  铜宽面积过滤后无保留结果（不据此宣称无更窄铜）");
    }
    if (index + 1 < int(runs.size()))
        overview += QStringLiteral("  ·  ") + compare(*runs[runs.size() - 2 - index], r);
    if (record == previous && previousScope > 0)
        scope->setCurrentIndex(previousScope);
    refresh();
}

void Results::refresh() {
    if (!session || !record)
        return;
    auto i = scope->currentIndex() - 1;
    auto layer = i >= 0 ? rows[i].second : nullptr;
    const Entry *entry = layer ? &rows[i].first->entry : nullptr;
    scope->setToolTip(layer ? scope->currentData(Qt::ToolTipRole).toString() : "按检查规则、Step 和图层筛选");
    minimum->setVisible(layer);
    minimum->setEnabled(layer && session->dfmController().current(*record));
    if (layer)
        minimum->setText(layer->minimum && (!layer->lower || *layer->lower >= layer->minimum->value)
                             ? QStringLiteral("定位最小值")
                             : QStringLiteral("查看范围"));
    model->reset(record.get(), layer, session, filter->currentIndex());
    auto header = findings->horizontalHeader();
    model->sort(header->sortIndicatorSection(), header->sortIndicatorOrder());
    size_t total = 0;
    for (auto [r, l] : rows)
        if (!layer || l == layer)
            total += l->findings.size();
    auto text = overview;
    if (layer) {
        text = (minimum->isEnabled() ? QString() : QStringLiteral("过期只读 · ")) + statusText(layer->status) +
               (layer->complete ? QString() : QStringLiteral(" · 未完成")) + QStringLiteral(" · ") +
               minimumText(*layer, *entry, session->displayUnit()) +
               QString(" · 红 %1 · 黄 %2 · 绿 %3").arg(layer->grades[0]).arg(layer->grades[1]).arg(layer->grades[2]);
    }
    const bool layerFilteredWithoutResult =
        layer && layer->status != Status::Empty && filteredWidth(*entry) && !layer->minimum;
    count->setText(model->rowCount() ? QString("显示 %1/%2").arg(model->rowCount()).arg(total)
                   : total                     ? QStringLiteral("筛选后无记录")
                   : rows.empty()              ? QStringLiteral("请查看日志")
                   : layerFilteredWithoutResult ? QStringLiteral("面积过滤后无保留结果")
                                                : QStringLiteral("无明细"));
    summary->setText(text);
    for (auto &d : record->diagnostics)
        text += QStringLiteral("\n") + qs(d.step + " " + d.layer + " " + d.message);
    summary->setToolTip(text);
}

void Results::locate(int i) {
    if (!session || !record || !session->dfmController().current(*record))
        return;
    if (i >= 0 && i < model->rowCount()) {
        auto [rule, layer, finding] = model->items[i];
        session->locate(*record, *layer, finding, findingLimit(rule->entry, *finding),
                        findingKindText(rule->entry, *finding));
    } else if (i == -1 && scope->currentIndex() > 0) {
        auto [rule, layer] = rows[scope->currentIndex() - 1];
        auto &m = layer->minimum;
        auto exact = m && (!layer->lower || *layer->lower >= m->value);
        session->locate(*record, *layer, exact ? &*m : nullptr,
                        exact ? findingLimit(rule->entry, *m) : rule->entry.bands.red,
                        exact ? findingKindText(rule->entry, *m) : QString());
        if (!exact)
            summary->setText(filteredWidth(rule->entry) && !m
                                 ? QStringLiteral("面积过滤后无保留结果（不据此宣称无更窄铜）")
                                 : QStringLiteral("无精确测量点，仅查看范围"));
    }
}
} // namespace easydrc::app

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
namespace easydrc::app {
using namespace dfm;
namespace {
QString number(double x) {
    return QString::number(x, 'f', 4);
}
QString coord(const Evidence &e, double scale) {
    return QString("(%1, %2)").arg(number(e.point.x() * kQ_MM * scale), number(e.point.y() * kQ_MM * scale));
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
QString minimumText(const LayerResult &l, double scale) {
    if (l.complete && l.lower && (!l.minimum || *l.lower < l.minimum->value))
        return "≥ " + number(*l.lower * scale);
    if (!l.minimum)
        return "—";
    return (l.complete ? "" : "已测 ") + number(l.minimum->value * scale);
}
QString ruleName(const Entry &e) {
    auto d = lookup(e.id);
    return qs(d ? d->name : e.id);
}
} // namespace

class DetailModel : public QAbstractTableModel {
  public:
    using QAbstractTableModel::QAbstractTableModel;
    enum Column { Position, GradeColumn, Rule, Step, Layer, Measured, Limit, Delta, Coordinates, Columns };
    enum Filter { ByRule, All, RedYellow, Red };
    struct Row {
        const RuleResult *rule;
        const LayerResult *layer;
        const Finding *finding;
    };
    std::vector<Row> items;
    double scale = 1;
    QString unit = "mm";

    // The dock keeps the immutable record alive until all rows have been cleared.
    void reset(const Record *record, const LayerResult *scope, ProjectSession *session, int filter) {
        beginResetModel();
        items.clear();
        if (session) {
            scale = session->unitsPerMm();
            unit = session->unit();
        }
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
            case Rule:
                return a.rule != b.rule && lookup(e.id)->name < lookup(f.id)->name;
            case Step:
                return a.layer->step < b.layer->step;
            case Layer:
                return std::tie(a.layer->layer, a.layer->target) < std::tie(b.layer->layer, b.layer->target);
            case Limit:
                return e.bands.red < f.bands.red;
            case Delta:
                return x.value - e.bands.red < y.value - f.bands.red;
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
        if (o == Qt::Horizontal && role == Qt::TextAlignmentRole && i >= Measured && i <= Delta)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (o != Qt::Horizontal || role != Qt::DisplayRole || i < 0 || i >= Columns)
            return {};
        return QStringList{"编号", "判定", "检查规则", "Step", "图层", "实测 " + unit, "限值", "差值", "坐标 A → B"}[i];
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
                QString("红 %1 · 黄 %2 · 绿 %3 mm").arg(e.bands.red).arg(e.bands.yellow).arg(e.bands.green),
                coord(f.a, scale) + (f.line ? " → " + coord(f.b, scale) : "") + " " + unit,
                source(f.a),
                source(f.b)};
            lines.removeAll("");
            return lines.join("\n");
        }
        if (role == Qt::ForegroundRole && index.column() == GradeColumn)
            return QColor(QStringList{"#ff858c", "#eac372", "#6cc7a8", "#a3b1bb"}[int(f.grade)]);
        if (role == Qt::TextAlignmentRole && index.column() >= Measured && index.column() <= Delta)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        if (role != Qt::DisplayRole)
            return {};
        switch (index.column()) {
        case Position:
            return "#" + QString::number(f.number);
        case GradeColumn:
            return gradeText(f.grade);
        case Rule:
            return ruleName(e);
        case Step:
            return qs(layer->step);
        case Layer:
            return layerText(*layer);
        case Measured:
            return number(f.value * scale);
        case Limit:
            return number(e.bands.red * scale);
        case Delta:
            return number((f.value - e.bands.red) * scale);
        default:
            return coord(f.a, scale) + (f.line ? " → " + coord(f.b, scale) : "");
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
    const int widths[] = {68, 86, 130, 90, 145, 100, 88, 88, 320};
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
        if (!r)
            return;
        auto path = QFileDialog::getSaveFileName(this, "导出全量检查结果", "dfm-" + QString::number(r->run) + ".json",
                                                 "JSON (*.json);;HTML (*.html);;CSV (*.csv)");
        if (path.isEmpty())
            return;
        try {
            exportReport(*r, path);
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
    auto scale = session->unitsPerMm();
    auto unit = session->unit();
    uint64_t red = 0, yellow = 0, green = 0;
    double copperMin = INFINITY, lower = INFINITY;
    for (auto &rule : r.rules)
        for (auto &l : rule.layers) {
            rows.emplace_back(&rule, &l);
            if (rule.coverage == Coverage::Layer) {
                if (l.minimum)
                    copperMin = std::min(copperMin, l.minimum->value);
                if (l.lower)
                    lower = std::min(lower, *l.lower);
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
                               name + " · 覆盖 " + coverage + " · 最小 " + minimumText(l, scale) + " " + unit +
                                   " · 限值 " + number(rule.entry.bands.red * scale),
                               Qt::ToolTipRole);
        }
    overview = c.current(r) ? "" : "过期只读 · ";
    overview += r.passed           ? "全部通过"
                : !r.complete      ? qs(r.state) + " · 部分结果"
                : !r.unmet.empty() ? "必检未满足"
                : red              ? "检查完成"
                                   : "无适用对象";
    overview += QString("  ·  违规 %1  ·  警告 %2  ·  提示 %3").arg(red).arg(yellow).arg(green);
    if (r.complete && std::isfinite(std::min(lower, copperMin)))
        overview += "  ·  铜最小 " + QString(lower < copperMin ? "≥ " : "") +
                    number(std::min(lower, copperMin) * scale) + " " + unit;
    if (index + 1 < int(runs.size()))
        overview += "  ·  " + compare(*runs[runs.size() - 2 - index], r);
    if (record == previous && previousScope > 0)
        scope->setCurrentIndex(previousScope);
    refresh();
}

void Results::refresh() {
    if (!session || !record)
        return;
    auto i = scope->currentIndex() - 1;
    auto layer = i >= 0 ? rows[i].second : nullptr;
    scope->setToolTip(layer ? scope->currentData(Qt::ToolTipRole).toString() : "按检查规则、Step 和图层筛选");
    minimum->setVisible(layer);
    minimum->setEnabled(layer && session->dfmController().current(*record));
    if (layer)
        minimum->setText(layer->minimum && (!layer->lower || *layer->lower >= layer->minimum->value) ? "定位最小值"
                                                                                                     : "查看范围");
    model->reset(record.get(), layer, session, filter->currentIndex());
    auto header = findings->horizontalHeader();
    model->sort(header->sortIndicatorSection(), header->sortIndicatorOrder());
    size_t total = 0;
    for (auto [r, l] : rows)
        if (!layer || l == layer)
            total += l->findings.size();
    auto text = overview;
    if (layer) {
        text = (minimum->isEnabled() ? "" : "过期只读 · ") + statusText(layer->status) +
               (layer->complete ? "" : " · 未完成") + " · 最小 " + minimumText(*layer, session->unitsPerMm()) + " " +
               session->unit() +
               QString(" · 红 %1 · 黄 %2 · 绿 %3").arg(layer->grades[0]).arg(layer->grades[1]).arg(layer->grades[2]);
    }
    count->setText(model->rowCount() ? QString("显示 %1/%2").arg(model->rowCount()).arg(total)
                   : total           ? "筛选后无记录"
                   : rows.empty()    ? "请查看日志"
                                     : "无明细");
    summary->setText(text);
    for (auto &d : record->diagnostics)
        text += "\n" + qs(d.step + " " + d.layer + " " + d.message);
    summary->setToolTip(text);
}

void Results::locate(int i) {
    if (!session || !record || !session->dfmController().current(*record))
        return;
    if (i >= 0 && i < model->rowCount()) {
        auto [rule, layer, finding] = model->items[i];
        session->locate(*record, *layer, finding, rule->entry.bands.red);
    } else if (i == -1 && scope->currentIndex() > 0) {
        auto [rule, layer] = rows[scope->currentIndex() - 1];
        auto &m = layer->minimum;
        auto exact = m && (!layer->lower || *layer->lower >= m->value);
        session->locate(*record, *layer, exact ? &*m : nullptr, rule->entry.bands.red);
        if (!exact)
            summary->setText("无精确测量点，仅查看范围");
    }
}
} // namespace easydrc::app

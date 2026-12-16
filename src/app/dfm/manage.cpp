#include "panel.hpp"
#include "files.hpp"
#include "style.hpp"
#include "dfm/plan/plan.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QGridLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QScrollArea>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QTreeWidget>
#include <QMap>
#include <QUuid>
#include <QVBoxLayout>
#include <cmath>
#include <limits>

namespace easydrc::app {
using namespace dfm;
namespace {
QString decimal(double value) {
    return QString::number(value, 'g', QLocale::FloatingPointShortest);
}

std::string newKey() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
}

struct RuleInfo {
    QString category, object, measurement, description;
};
RuleInfo info(const Definition &d) {
    if (d.id == "R2D-001")
        return {"铜层与焊盘", "独立铜区", "最小铜宽",
                "在每个选中层内合并相连铜图形，按过滤区域检查颈缩和尖刺的最小铜宽。"};
    if (d.coverage == Coverage::Layer)
        return {"铜层与焊盘", "独立铜区", "边缘间距",
                "在每个选中层内合并相连的铜图形，检查不同网络的独立铜区之间的间距。"};
    if (d.coverage == Coverage::Pair)
        return {"铜层与焊盘", "SMD 焊盘", "焊盘间距", "逐层检查带有 .smd 属性的焊盘，测量同层两焊盘之间的净距。"};
    if (d.program.back() == "finished_diameter@1")
        return {"钻孔加工", "成品圆孔", "成品直径", "检查所选 Step 中圆孔的成品直径，槽孔不参与此项检查。"};
    return {"钻孔加工", "圆孔与槽孔", "孔边净距", "检查圆孔、槽孔的外缘与板框之间的最小净距。"};
}

// One editable scope can represent several per-layer entries in the existing file format.
struct Draft {
    Entry entry;
    QString red, yellow, green, budget;
    QStringList layers;
    QMap<QString, std::string> keys;
    bool allCopper = false, configured = false;

    Draft(const Entry &e, const DisplayUnit &unit) : entry(e), budget(QString::number(e.budget)) {
        displayBands(unit);
    }
    void displayBands(const DisplayUnit &unit) {
        red = unit.lengthText(entry.bands.red);
        yellow = unit.lengthText(entry.bands.yellow);
        green = unit.lengthText(entry.bands.green);
    }
    bool validBands() const {
        const auto &bands = entry.bands;
        return bands.red > 0 && bands.red <= bands.yellow && bands.yellow <= bands.green && bands.green < kCoordMax / 4.;
    }
    bool sharesParameters(const Entry &e) const {
        auto settings = [](const Entry &x) {
            return std::tie(x.step, x.target, x.mask, x.enabled, x.required, x.allowEmpty, x.redOnly, x.redYellow,
                            x.checkNecks, x.checkSpikes, x.failurePercent, x.budget, x.bands.red, x.bands.yellow,
                            x.bands.green);
        };
        return !e.layer.empty() && !layers.isEmpty() && !layers.contains(qs(e.layer)) && settings(e) == settings(entry);
    }
    QString layerSummary() const {
        if (allCopper)
            return "全部铜层";
        if (layers.size() > 1)
            return QString("%1 层").arg(layers.size());
        return layers.value(0, "未选层");
    }
};

struct CatalogRule {
    const Definition *definition;
    QTreeWidgetItem *item;
    std::vector<Draft> scopes;
    int selected = 0;
    Draft &draft() { return scopes[selected]; }
};

class LayerCheckBox final : public QCheckBox {
    QString layer;

  public:
    explicit LayerCheckBox(QString name) : layer(name) {
        setAccessibleName(layer);
        setFixedHeight(26);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }
    const QString &layerName() const { return layer; }

  private:
    bool hitButton(const QPoint &point) const override { return rect().contains(point); }
    void resizeEvent(QResizeEvent *event) override {
        QCheckBox::resizeEvent(event);
        setText(fontMetrics().elidedText(layer, Qt::ElideMiddle, width() - 40).replace("&", "&&"));
    }
};

QLabel *label(QString text, const char *property = "muted") {
    auto widget = new QLabel(text);
    widget->setProperty(property, true);
    widget->setTextFormat(Qt::PlainText);
    return widget;
}

class RuleManager final : public QDialog {
    ProjectSession &session;
    DfmController &controller;
    std::string groupId;
    std::vector<CatalogRule> catalog;
    int current = 0;
    CatalogRule &rule() { return catalog[current]; }
    Draft &draft() { return rule().draft(); }

    bool loading = false, imported = false, hasError = false;
    QLineEdit *name = new QLineEdit;
    QTreeWidget *list = new QTreeWidget;
    QLabel *total = label("");
    QLabel *version = label(""), *object = label(""), *measurement = label(""), *method = label("");
    QFrame *editor = new QFrame;
    QLabel *title = label("", "title"), *description = label(""), *state = label("");
    QComboBox *step = new DfmComboBox, *scope = new DfmComboBox;
    QCheckBox *scopeEnabled = new QCheckBox("启用");
    QPushButton *remove = new QPushButton("移除");
    QScrollArea *source = new QScrollArea;
    QList<LayerCheckBox *> layerBoxes;
    QLabel *layerCount = label("");
    QPushButton *all = new QPushButton("全选"), *none = new QPushButton("清空");
    QLineEdit *red = new QLineEdit, *yellow = new QLineEdit, *green = new QLineEdit;
    QLabel *caption = new QLabel;
    QLabel *ranges[3] = {label(""), label(""), label("")};
    QComboBox *report = new DfmComboBox;
    QLineEdit *budget = new QLineEdit;
    QWidget *widthOptions = new QWidget;
    QCheckBox *checkNecks = new QCheckBox("颈缩"), *checkSpikes = new QCheckBox("尖刺");
    QLineEdit *failurePercent = new QLineEdit;
    QCheckBox *required = new QCheckBox("必检"), *allowEmpty = new QCheckBox("允许无适用对象");
    QLabel *hint = new QLabel;

  public:
    RuleManager(QWidget *parent, ProjectSession &s) : QDialog(parent), session(s), controller(s.dfmController()) {
        setObjectName("dfmManager");
        setWindowTitle("DFM 规则管理器");
        setStyleSheet(dfmStyle());
        resize(880, 514);
        auto layout = new QVBoxLayout(this);
        layout->setSpacing(10);
        auto top = new QHBoxLayout;
        layout->addLayout(top);
        top->addWidget(new QLabel("规则组"));
        name->setObjectName("groupName");
        name->setPlaceholderText("输入规则组名称");
        connect(name, &QLineEdit::textEdited, this, &RuleManager::clearError);
        top->addWidget(name, 1);
        auto action = [&](QString text, auto callback) {
            auto button = new QPushButton(text);
            button->setAutoDefault(false);
            top->addWidget(button);
            connect(button, &QPushButton::clicked, this, callback);
        };
        action("新建", [this] {
            load({"", "新规则组"});
            name->setFocus();
            name->selectAll();
        });
        action("复制为新组", [this] {
            groupId.clear();
            name->setText(name->text() + " 副本");
            name->setFocus();
            name->selectAll();
        });
        action("导入…", &RuleManager::importGroup);
        action("导出…", &RuleManager::exportGroup);

        auto center = new QHBoxLayout;
        layout->addLayout(center, 1);
        auto left = new QVBoxLayout;
        center->setSpacing(10);
        center->addLayout(left, 1);
        auto heading = new QHBoxLayout;
        heading->addWidget(label("规则目录", "heading"));
        heading->addStretch();
        heading->addWidget(total);
        left->addLayout(heading);
        list->setObjectName("ruleList");
        list->setColumnCount(2);
        list->setHeaderHidden(true);
        list->setIndentation(15);
        list->setRootIsDecorated(false);
        list->setItemsExpandable(false);
        list->setMinimumWidth(260);
        list->setUniformRowHeights(true);
        list->header()->setStretchLastSection(false);
        list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        list->header()->setSectionResizeMode(1, QHeaderView::Fixed);
        list->setColumnWidth(1, 88);
        left->addWidget(list, 1);
        auto attributes = new QFrame;
        attributes->setObjectName("attributes");
        auto grid = new QGridLayout(attributes);
        grid->setColumnStretch(1, 1);
        grid->addWidget(label("规则属性", "heading"), 0, 0, 1, 2);
        grid->addWidget(label("编号与版本"), 1, 0);
        grid->addWidget(version, 1, 1, Qt::AlignRight);
        grid->addWidget(label("检查对象"), 2, 0);
        grid->addWidget(object, 2, 1, Qt::AlignRight);
        grid->addWidget(label("测量属性"), 3, 0);
        grid->addWidget(measurement, 3, 1, Qt::AlignRight);
        grid->addWidget(label("检查方式"), 4, 0);
        grid->addWidget(method, 4, 1, Qt::AlignRight);
        left->addWidget(attributes);
        center->addWidget(editor, 2);
        buildEditor();

        auto footer = new QHBoxLayout;
        layout->addLayout(footer);
        hint->setObjectName("ruleHint");
        hint->setTextFormat(Qt::PlainText);
        hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        footer->addWidget(hint, 1);
        auto cancel = new QPushButton("取消");
        cancel->setAutoDefault(false);
        footer->addWidget(cancel);
        auto save = new QPushButton("保存规则组");
        save->setObjectName("saveGroup");
        save->setDefault(true);
        footer->addWidget(save);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(save, &QPushButton::clicked, this, &RuleManager::saveGroup);
        connect(list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
            if (item && item->parent())
                showRule(item->data(0, Qt::UserRole).toInt());
        });
        connect(list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
            if (!item->parent() || column != 0)
                return;
            auto &row = catalog[item->data(0, Qt::UserRole).toInt()];
            for (auto &d : row.scopes) {
                d.entry.enabled = item->checkState(0) == Qt::Checked;
                d.configured = true;
            }
            list->setCurrentItem(item);
            clearError();
            updateDirectory();
        });
        load(controller.group());
        connect(&session, &ProjectSession::unitChanged, this, [this] {
            const auto unit = session.displayUnit();
            for (auto &row : catalog)
                for (auto &draft : row.scopes)
                    draft.displayBands(unit);
            showRule(current);
            clearError();
        });
    }

  private:
    void buildEditor() {
        editor->setObjectName("editor");
        auto layout = new QVBoxLayout(editor);
        layout->setContentsMargins(14, 12, 14, 12);
        layout->setSpacing(7);
        auto head = new QHBoxLayout;
        head->addWidget(title);
        head->addStretch();
        head->addWidget(state);
        layout->addLayout(head);
        description->setObjectName("ruleDescription");
        description->setWordWrap(true);
        layout->addWidget(description);

        auto fields = new QHBoxLayout;
        auto scopeLabel = label("检查范围", "heading");
        fields->addWidget(scopeLabel);
        scope->setObjectName("ruleScope");
        scope->setToolTip("同一规则可按 Step 或图层分别设置参数。");
        fields->addWidget(scope, 1);
        fields->addWidget(scopeEnabled);
        auto add = new QPushButton("新增范围");
        add->setObjectName("addScope");
        add->setToolTip("为其他图层或 Step 单独配置阈值");
        remove->setObjectName("removeScope");
        fields->addWidget(add);
        fields->addWidget(remove);
        connect(add, &QPushButton::clicked, this, &RuleManager::addScope);
        connect(remove, &QPushButton::clicked, this, [this] {
            auto &r = rule();
            if (r.scopes.size() == 1)
                return;
            r.scopes.erase(r.scopes.begin() + r.selected);
            r.selected = std::min(r.selected, int(r.scopes.size()) - 1);
            showRule(current);
            clearError();
        });
        connect(scope, &QComboBox::currentIndexChanged, this, [this](int index) {
            if (loading || index < 0)
                return;
            rule().selected = index;
            showRule(current);
        });
        layout->addLayout(fields);
        auto row = new QHBoxLayout;
        auto stepLabel = new QLabel("Step");
        stepLabel->setMinimumWidth(scopeLabel->sizeHint().width());
        row->addWidget(stepLabel);
        step->setObjectName("ruleStep");
        step->setToolTip("按 Step 定义检查，不展开拼板实例。");
        row->addWidget(step, 1);
        row->addWidget(layerCount);
        row->addWidget(all);
        row->addWidget(none);
        layout->addLayout(row);
        for (auto button : {add, remove, all, none})
            button->setAutoDefault(false);
        for (auto combo : {scope, step}) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            combo->setMinimumWidth(110);
            combo->view()->setMinimumWidth(245);
        }
        all->setObjectName("selectAllLayers");
        none->setObjectName("clearLayers");
        connect(all, &QPushButton::clicked, this, [this] { selectLayers(true); });
        connect(none, &QPushButton::clicked, this, [this] { selectLayers(false); });
        source->setObjectName("ruleSource");
        source->setWidgetResizable(true);
        source->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        layout->addWidget(source);
        connect(step, &QComboBox::currentIndexChanged, this, [this] {
            if (loading)
                return;
            auto &d = draft();
            d.entry.step = step->currentData().toString().toStdString();
            auto available = availableLayers(d.entry);
            d.layers.removeIf([&](const QString &s) { return !available.contains(s); });
            showLayers();
            edited();
        });
        auto thresholds = new QHBoxLayout;
        layout->addLayout(thresholds);
        caption->setObjectName("bandUnit");
        caption->setProperty("heading", true);
        thresholds->addWidget(caption, 1);
        auto reset = new QPushButton("恢复默认阈值");
        reset->setAutoDefault(false);
        thresholds->addWidget(reset);
        connect(reset, &QPushButton::clicked, this, [this] {
            auto &currentDraft = draft();
            currentDraft.entry.bands = rule().definition->defaults;
            currentDraft.displayBands(session.displayUnit());
            currentDraft.configured = true;
            showRule(current);
            clearError();
        });
        auto bands = new QGridLayout;
        layout->addLayout(bands);
        auto band = [&](int col, QLineEdit *input, QString id, QString label, QString color) {
            auto text = new QLabel(label);
            text->setStyleSheet(QStringLiteral("color: ") + color);
            bands->addWidget(text, 0, col);
            input->setObjectName(id);
            input->setAlignment(Qt::AlignRight);
            bands->addWidget(input, 1, col);
            bands->addWidget(ranges[col], 2, col);
            bands->setColumnStretch(col, 1);
            ranges[col]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        };
        band(0, red, "redLimit", gradeText(Grade::Red), "#ff858c");
        band(1, yellow, "yellowLimit", gradeText(Grade::Yellow), "#eac372");
        band(2, green, "greenLimit", gradeText(Grade::Green), "#6cc7a8");

        red->setToolTip("实测值小于红色阈值时，判为违规。");
        yellow->setToolTip("实测值达到红色阈值但小于黄色阈值时，显示警告。");
        green->setToolTip("实测值达到黄色阈值但小于绿色阈值时，显示提示。达到绿色阈值后不产生明细。");
        auto separator = new QFrame;
        separator->setFixedHeight(1);
        separator->setStyleSheet("background: #31414e;");
        layout->addWidget(separator);
        auto options = new QGridLayout;
        layout->addLayout(options);
        options->setColumnStretch(1, 1);
        options->setColumnStretch(3, 1);
        options->addWidget(new QLabel("报告等级"), 0, 0);
        report->setObjectName("ruleReport");
        report->addItems({"全部", "红黄", "仅红"});
        report->setToolTip("决定结果表在「按规则」模式下显示的等级，不影响全量导出。");
        options->addWidget(report, 0, 1);
        options->addWidget(new QLabel("测量上限"), 0, 2);
        budget->setToolTip("每个检查条目允许的最大测量次数。达到上限后，剩余对象不再测量。");
        options->addWidget(budget, 0, 3);
        options->addWidget(label("控制明细默认显示的等级"), 1, 0, 1, 2);
        options->addWidget(label("超过次数时标记检查未完成"), 1, 2, 1, 2);
        widthOptions->setObjectName("minimumWidthOptions");
        auto widthLayout = new QHBoxLayout(widthOptions);
        widthLayout->setContentsMargins(0, 0, 0, 0);
        widthLayout->setSpacing(8);
        widthLayout->addWidget(checkNecks);
        widthLayout->addWidget(checkSpikes);
        widthLayout->addSpacing(8);
        widthLayout->addWidget(new QLabel("过滤百分比"));
        failurePercent->setObjectName("widthFailurePercent");
        failurePercent->setAlignment(Qt::AlignRight);
        failurePercent->setMaximumWidth(72);
        failurePercent->setToolTip("按缺陷区域面积过滤，0 表示不过滤，允许 0–100。");
        widthLayout->addWidget(failurePercent);
        widthLayout->addWidget(new QLabel("%"));
        widthLayout->addStretch();
        layout->addWidget(widthOptions);
        auto flags = new QHBoxLayout;
        flags->addWidget(required);
        flags->addWidget(allowEmpty);
        flags->addStretch();
        layout->addLayout(flags);
        required->setToolTip("必检项未完成时，整个规则组不能判为全部通过。");
        allowEmpty->setToolTip("允许必检项缺少适用对象，仍需满足其他通过条件。");
        layout->addWidget(label("必检项须完成检查。允许无适用对象时，空范围不影响该项完成判定。"));
        layout->addStretch();
        for (auto input : {red, yellow, green, budget, failurePercent})
            connect(input, &QLineEdit::textChanged, this, &RuleManager::edited);
        for (auto flag : {required, allowEmpty, scopeEnabled, checkNecks, checkSpikes})
            connect(flag, &QCheckBox::toggled, this, &RuleManager::edited);
        connect(report, &QComboBox::currentIndexChanged, this, &RuleManager::edited);
    }

    void message(QString text, bool error = false) {
        hasError = error;
        hint->setText(text);
        hint->setToolTip(text);
        hint->setStyleSheet(error ? "color: #ff858c" : "color: #a3b1bb");
    }
    void clearError() {
        if (hasError)
            message("勾选目录中的规则即可加载，点击名称查看和编辑参数。");
    }
    QStringList availableLayers(const Entry &entry) const {
        auto role = lookup(entry.id)->source;
        if (role == Role::None)
            return {};
        auto v = controller.read();
        QStringList names;
        if (auto ids = v.by_type(db::EntityType::LayerDefinition))
            for (auto id : *ids) {
                auto layer = v.find<db::LayerDefinition>(id);
                if (entry.step != "*" && layer->header.definition_id.valid()) {
                    auto owner = v.find<db::StepDefinition>(layer->header.definition_id);
                    if (!owner || owner->name != entry.step)
                        continue;
                }
                if (matches(*layer, role))
                    names.append(qs(layer->name));
            }
        names.removeDuplicates();
        return names;
    }

    Draft defaultScope(const Definition &def) const {
        Draft d(makeEntry(def, newKey()), session.displayUnit());
        auto currentStep = session.stepName();
        if (!currentStep.isEmpty())
            d.entry.step = currentStep.toStdString();
        d.entry.enabled = false;
        if (def.coverage == Coverage::Pair)
            d.allCopper = true;
        else if (def.source != Role::None) {
            auto options = availableLayers(d.entry);
            if (!options.isEmpty())
                d.layers << (options.contains(session.activeLayer()) ? session.activeLayer() : options.front());
        }
        return d;
    }
    void load(const Group &group) {
        groupId = group.id;
        imported = false;
        name->setText(qs(group.name));
        const QSignalBlocker block(list);
        list->clear();
        catalog.clear();
        QMap<QString, QTreeWidgetItem *> sections;
        int firstEnabled = -1;
        for (auto &def : library()) {
            auto category = info(def).category;
            auto &parent = sections[category];
            if (!parent) {
                parent = new QTreeWidgetItem(list, {category});
                parent->setFlags(Qt::ItemIsEnabled);
                parent->setFirstColumnSpanned(true);
                auto band = new QFrame;
                band->setObjectName("category");
                auto layout = new QHBoxLayout(band);
                layout->setContentsMargins(8, 0, 8, 0);
                layout->addWidget(label(category, "category"));
                layout->addStretch();
                auto counter = label("");
                counter->setObjectName("categoryCount");
                layout->addWidget(counter);
                list->setItemWidget(parent, 0, band);
            }
            auto item = new QTreeWidgetItem(parent, {qs(def.name)});
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            item->setData(0, Qt::UserRole, int(catalog.size()));
            item->setToolTip(0, info(def).description);
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
            CatalogRule row{&def, item};
            for (auto &entry : group.entries) {
                if (entry.id != def.id)
                    continue;
                if (entry.enabled && firstEnabled < 0)
                    firstEnabled = int(catalog.size());
                auto found = std::find_if(row.scopes.begin(), row.scopes.end(),
                                          [&](auto &d) { return d.sharesParameters(entry); });
                auto &d = found == row.scopes.end() ? row.scopes.emplace_back(entry, session.displayUnit()) : *found;
                d.configured = true;
                d.keys[qs(entry.layer)] = entry.key;
                if (!entry.layer.empty())
                    d.layers << qs(entry.layer);
                d.allCopper = def.coverage == Coverage::Pair && entry.layer.empty();
            }
            if (row.scopes.empty())
                row.scopes.push_back(defaultScope(def));
            catalog.push_back(std::move(row));
        }
        list->expandAll();
        current = std::max(0, firstEnabled);
        list->setCurrentItem(rule().item);
        showRule(current);
        message("勾选目录中的规则即可加载，点击名称查看和编辑参数。");
    }

    void updateDirectory() {
        const QSignalBlocker block(list);
        int loaded = 0;
        for (auto &r : catalog) {
            auto count = std::count_if(r.scopes.begin(), r.scopes.end(), [](auto &d) { return d.entry.enabled; });
            loaded += count > 0;
            r.item->setCheckState(0, !count                             ? Qt::Unchecked
                                     : size_t(count) == r.scopes.size() ? Qt::Checked
                                                                        : Qt::PartiallyChecked);
            auto summary = r.scopes.size() > 1                  ? QString("%1 组").arg(r.scopes.size())
                           : r.definition->source == Role::None ? QString("按 Step")
                                                                : r.draft().layerSummary();
            r.item->setText(1, !count ? "—" : list->fontMetrics().elidedText(summary, Qt::ElideRight, 74));
            r.item->setToolTip(1, summary);
            r.item->setForeground(1, QColor(count ? "#6cc7a8" : "#778994"));
        }
        for (int i = 0; i < list->topLevelItemCount(); ++i) {
            auto parent = list->topLevelItem(i);
            int checked = 0;
            for (int j = 0; j < parent->childCount(); ++j)
                checked += parent->child(j)->checkState(0) != Qt::Unchecked;
            auto counter = list->itemWidget(parent, 0)->findChild<QLabel *>("categoryCount");
            counter->setText(QString("%1 / %2").arg(checked).arg(parent->childCount()));
        }
        total->setText(QString("已加载 %1 / %2").arg(loaded).arg(catalog.size()));
        QSignalBlocker guard(scopeEnabled);
        scopeEnabled->setChecked(draft().entry.enabled);
        state->setText(draft().entry.enabled ? "已加载" : "未加载");
        state->setStyleSheet(draft().entry.enabled
                                 ? "color: #6cc7a8; background: #1c3a37; padding: 3px 8px; border-radius: 4px;"
                                 : "color: #a3b1bb; background: #263440; padding: 3px 8px; border-radius: 4px;");
    }

    QString scopeText(int index) {
        auto &d = rule().scopes[index];
        auto text = d.entry.step == "*" ? QString("全部 Step") : qs(d.entry.step);
        if (rule().definition->source != Role::None)
            text += QStringLiteral(" / ") + d.layerSummary();
        if (rule().definition->id == "R2D-001") {
            QStringList types;
            if (d.entry.checkNecks)
                types << "颈缩";
            if (d.entry.checkSpikes)
                types << "尖刺";
            text += QStringLiteral("  ·  ") + types.join(QStringLiteral("+")) +
                    QString("  ·  过滤 %1%").arg(decimal(d.entry.failurePercent));
        }
        return QString("%1  ·  %2").arg(index + 1).arg(text);
    }
    void addScope() {
        auto &r = rule();
        Draft d = draft();
        d.keys.clear();
        d.entry.key = newKey();
        d.layers.clear();
        d.allCopper = false;
        d.configured = true;
        auto available = availableLayers(d.entry);
        for (auto &existing : r.scopes)
            if (existing.entry.step == d.entry.step || existing.entry.step == "*") {
                if (existing.allCopper)
                    available.clear();
                for (auto &layer : existing.layers)
                    available.removeAll(layer);
            }
        if (!available.isEmpty())
            d.layers << available.first();
        r.selected = int(r.scopes.size());
        r.scopes.push_back(std::move(d));
        showRule(current);
        clearError();
    }
    void showRule(int index) {
        QScopedValueRollback guard(loading, true);
        current = index;
        auto &r = rule();
        auto &d = draft();
        auto &e = d.entry;
        auto details = info(*r.definition);
        title->setText(qs(r.definition->name));
        description->setText(details.description);
        object->setText(details.object);
        version->setText(qs(e.id + "  ·  v" + e.version));
        measurement->setText(details.measurement + QStringLiteral("  ·  ") + session.unit());
        caption->setText(QStringLiteral("分级阈值  ·  ") + session.unit());
        method->setText(r.definition->source == Role::None ? "按 Step 读取加工孔" : "逐层独立检查");
        scope->clear();
        for (int i = 0; i < int(r.scopes.size()); ++i)
            scope->addItem(scopeText(i));
        scope->setCurrentIndex(r.selected);
        scopeEnabled->setVisible(r.scopes.size() > 1);
        remove->setEnabled(r.scopes.size() > 1);
        step->clear();
        step->addItem("全部 Step", "*");
        {
            auto view = controller.read();
            if (auto ids = view.by_type(db::EntityType::StepDefinition))
                for (auto id : *ids) {
                    auto text = qs(view.find<db::StepDefinition>(id)->name);
                    step->addItem(text, text);
                }
        }
        if (step->findData(qs(e.step)) < 0)
            step->addItem(qs(e.step) + " (不可用)", qs(e.step));
        step->setCurrentIndex(step->findData(qs(e.step)));
        showLayers();
        red->setText(d.red);
        yellow->setText(d.yellow);
        green->setText(d.green);
        budget->setText(d.budget);
        required->setChecked(e.required);
        allowEmpty->setChecked(e.allowEmpty);
        report->setCurrentIndex(e.redOnly ? 2 : e.redYellow ? 1 : 0);
        widthOptions->setVisible(e.id == "R2D-001");
        checkNecks->setChecked(e.checkNecks);
        checkSpikes->setChecked(e.checkSpikes);
        failurePercent->setText(decimal(e.failurePercent));
        updateDirectory();
        updateRanges();
    }

    void showLayers() {
        layerBoxes.clear();
        bool hasLayers = rule().definition->source != Role::None;
        source->setVisible(hasLayers);
        all->setVisible(hasLayers);
        none->setVisible(hasLayers);
        if (!hasLayers) {
            layerCount->setText("按 Step 读取加工孔，无需选层");
            return;
        }
        auto &d = draft();
        auto available = availableLayers(d.entry);
        QStringList names = available;
        for (auto &layer : d.layers)
            if (!available.contains(layer))
                names << layer;
        auto panel = new QWidget;
        panel->setObjectName("layerChoices");
        auto grid = new QGridLayout(panel);
        grid->setContentsMargins(6, 4, 6, 4);
        grid->setSpacing(4);
        grid->setAlignment(Qt::AlignTop);
        int columns = std::clamp(int(names.size()), 1, 3);
        // Fit up to three full rows. Longer lists scroll without growing the dialog.
        int rows = std::clamp((int(names.size()) + columns - 1) / columns, 1, 3);
        source->setFixedHeight(10 + rows * 26 + (rows - 1) * grid->spacing());
        for (int col = 0; col < columns; ++col)
            grid->setColumnStretch(col, 1);
        for (int i = 0; i < names.size(); ++i) {
            auto layer = names[i];
            bool valid = available.contains(layer);
            auto box = new LayerCheckBox(layer);
            layerBoxes << box;
            box->setProperty("missing", !valid);
            box->setToolTip(valid ? layer : layer + " 不可用，请取消勾选或更换 Step");
            box->setChecked(d.allCopper || d.layers.contains(layer));
            connect(box, &QCheckBox::toggled, this, [this] {
                draft().allCopper = false;
                readLayers();
            });
            grid->addWidget(box, i / columns, i % columns);
        }
        if (names.empty())
            grid->addWidget(label("当前 Step 没有可用的正片铜层"), 0, 0, 1, 3);
        source->setWidget(panel);
        all->setEnabled(!available.empty());
        updateLayerCount();
    }
    void updateLayerCount() {
        auto &d = draft();
        auto n = layerBoxes.size();
        layerCount->setText(QString("铜层  %1 / %2").arg(d.allCopper ? n : d.layers.size()).arg(n));
        none->setEnabled(d.allCopper || !d.layers.empty());
    }
    void selectLayers(bool checked) {
        for (auto box : layerBoxes) {
            QSignalBlocker guard(box);
            box->setChecked(checked && !box->property("missing").toBool());
        }
        draft().allCopper = checked && rule().definition->coverage == Coverage::Pair;
        readLayers();
    }
    void readLayers() {
        auto &d = draft();
        d.layers.clear();
        if (!d.allCopper)
            for (auto box : layerBoxes)
                if (box->isChecked())
                    d.layers << box->layerName();
        updateLayerCount();
        edited();
    }
    void updateRanges() {
        auto &d = draft();
        bool valid = d.validBands();
        ranges[0]->setText(valid ? QStringLiteral("实测 < ") + d.red
                                 : QStringLiteral("要求 0 < 红 ≤ 黄 ≤ 绿"));
        ranges[1]->setText(valid ? d.red + QStringLiteral(" ≤ 实测 < ") + d.yellow : QString());
        ranges[2]->setText(valid ? d.yellow + QStringLiteral(" ≤ 实测 < ") + d.green : QString());
        for (auto text : ranges)
            text->setToolTip(text->text());
    }
    void edited() {
        if (loading)
            return;
        clearError();
        auto &d = draft();
        d.configured = true;
        auto &e = d.entry;
        const auto unit = session.displayUnit();
        auto updateBand = [&](QLineEdit *input, QString &text, double &dbu) {
            const auto converted = unit.editedDbu(input->text(), text, dbu);
            text = input->text();
            dbu = converted ? *converted : std::numeric_limits<double>::quiet_NaN();
        };
        updateBand(red, d.red, e.bands.red);
        updateBand(yellow, d.yellow, e.bands.yellow);
        updateBand(green, d.green, e.bands.green);
        d.budget = budget->text();
        e.enabled = scopeEnabled->isChecked();
        e.required = required->isChecked();
        e.allowEmpty = allowEmpty->isChecked();
        e.redOnly = report->currentIndex() == 2;
        e.redYellow = report->currentIndex() == 1;
        if (rule().definition->id == "R2D-001") {
            e.checkNecks = checkNecks->isChecked();
            e.checkSpikes = checkSpikes->isChecked();
            bool percentOk = false;
            auto percent = failurePercent->text().toDouble(&percentOk);
            e.failurePercent = percentOk ? percent : std::numeric_limits<double>::quiet_NaN();
        }
        scope->setItemText(rule().selected, scopeText(rule().selected));
        updateDirectory();
        updateRanges();
    }

    void focusScope(CatalogRule &row, int index) {
        row.selected = index;
        const QSignalBlocker block(list);
        list->setCurrentItem(row.item);
        showRule(row.item->data(0, Qt::UserRole).toInt());
    }
    std::optional<Group> collect() {
        Group group{groupId, name->text().trimmed().toStdString()};
        if (group.name.empty()) {
            message("请输入规则组名称", true);
            name->setFocus();
            return {};
        }
        for (auto &r : catalog) {
            for (int i = 0; i < int(r.scopes.size()); ++i) {
                auto &d = r.scopes[i];
                if (!d.configured)
                    continue;
                auto e = d.entry;
                if (!d.validBands()) {
                    focusScope(r, i);
                    message(QString("阈值无效，请输入有效的 %1 数值，满足 0 < 红 ≤ 黄 ≤ 绿。").arg(session.unit()), true);
                    red->setFocus();
                    return {};
                }
                bool ok;
                auto limit = d.budget.toLongLong(&ok);
                if (!ok || limit < 0) {
                    focusScope(r, i);
                    message("测量上限必须为非负整数。", true);
                    budget->setFocus();
                    return {};
                }
                e.budget = limit;
                if (r.definition->id == "R2D-001") {
                    if (!std::isfinite(e.failurePercent) || e.failurePercent < 0 || e.failurePercent > 100) {
                        focusScope(r, i);
                        message("过滤百分比须为 0 到 100 之间的有限数值。", true);
                        failurePercent->setFocus();
                        return {};
                    }
                    if (!e.checkNecks && !e.checkSpikes) {
                        focusScope(r, i);
                        message("最小铜宽至少选择颈缩或尖刺中的一种。", true);
                        checkNecks->setFocus();
                        return {};
                    }
                }
                if (r.definition->source != Role::None && !d.allCopper && d.layers.empty()) {
                    if (!e.enabled)
                        continue;
                    focusScope(r, i);
                    message("请至少选择一个有效铜层，或取消加载此规则。", true);
                    return {};
                }
                const auto layers = d.layers.empty() ? QStringList{QString("")} : d.layers;
                for (auto &layer : layers) {
                    if (!d.keys.contains(layer))
                        d.keys.insert(layer, d.keys.empty() ? e.key : newKey());
                    e.layer = layer.toStdString();
                    e.key = d.keys.value(layer);
                    group.entries.push_back(e);
                }
            }
        }
        if (group.entries.empty()) {
            message("请在规则目录中勾选要加载的规则。", true);
            return {};
        }
        return group;
    }
    void importGroup() {
        auto path = QFileDialog::getOpenFileName(this, "导入规则组或声明", {}, "JSON (*.json)");
        if (path.isEmpty())
            return;
        try {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly))
                throw std::runtime_error("文件无法读取");
            QString notice;
            load(decode(f.readAll(), notice));
            imported = true;
            message(notice + "请核对 Step 和图层绑定，保存后生效。");
        } catch (const std::exception &x) {
            message(QString::fromUtf8(x.what()), true);
        }
    }
    void exportGroup() {
        auto group = collect();
        if (!group)
            return;
        auto path = QFileDialog::getSaveFileName(this, "导出规则组", "group.json", "JSON (*.json)");
        if (path.isEmpty())
            return;
        try {
            writeFile(path, QJsonDocument(encode(*group)).toJson());
            message("已导出规则组");
        } catch (const std::exception &x) {
            message(QString::fromUtf8(x.what()), true);
        }
    }
    void saveGroup() {
        auto group = collect();
        if (!group)
            return;
        Job job;
        job.group = std::make_shared<Group>(*group);
        Record result;
        try {
            auto view = controller.read();
            dfm::bind(view, job, result);
        } catch (const std::exception &x) {
            message(QString::fromUtf8(x.what()), true);
            return;
        }
        if (!result.diagnostics.empty()) {
            auto &diag = result.diagnostics.front();
            for (auto &r : catalog)
                for (int i = 0; i < int(r.scopes.size()); ++i)
                    if (r.scopes[i].keys.values().contains(diag.entry))
                        focusScope(r, i);
            message(diag.code == "conflict"
                        ? qs(diag.step + " / " + diag.layer + " 同层规则配置冲突，请取消重复选层或统一参数")
                        : qs(diag.message),
                    true);
            return;
        }
        if (imported &&
            QMessageBox::question(this, "确认绑定", "已核对导入规则的 Step 和图层绑定，确认保存？") != QMessageBox::Yes)
            return;
        controller.save(std::move(*group));
        session.clearMarker();
        accept();
    }
};
} // namespace

void manage(QWidget *parent, ProjectSession *session) {
    if (session && session->hasProject() && !session->dfmController().busy())
        RuleManager(parent, *session).exec();
}
} // namespace easydrc::app

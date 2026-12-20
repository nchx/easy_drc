#include "rule_editor.hpp"

#include "dfm/files.hpp"
#include "dfm/plan/plan.hpp"
#include "session/project_session.hpp"

#include <QAbstractListModel>
#include <QFile>
#include <QJsonDocument>
#include <QLocale>
#include <QMap>
#include <QPointer>
#include <QUuid>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace easydrc::app {
using namespace dfm;

namespace {

const QString kDefaultMessage =
    QStringLiteral("勾选目录中的规则即可加载，点击名称查看和编辑参数。");

QString decimal(double value) {
    return QString::number(value, 'g', QLocale::FloatingPointShortest);
}

std::string newKey() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
}

struct RuleInfo {
    QString category;
    QString object;
    QString measurement;
    QString description;
};

RuleInfo info(const Definition& definition) {
    if (definition.id == "R2D-007")
        return {QStringLiteral("铜层与焊盘"), QStringLiteral("铜边凹角"), QStringLiteral("凹角开口"),
                QStringLiteral("检查外轮廓和内孔的无铜锐角。按较短邻边等长截取两侧，测量开口宽度，忽略超过角度上限的凹角。")};
    if (definition.id == "R2D-008")
        return {QStringLiteral("铜层与焊盘"), QStringLiteral("独立铜区"), QStringLiteral("最小卡尺宽度"),
                QStringLiteral("检查合并后的独立细条和小铜岛。旋转两条平行线，取能夹住整个铜区的最小宽度。局部颈缩请用最小铜宽。")};
    if (definition.id == "R2D-016")
        return {QStringLiteral("钻孔加工"), QStringLiteral("圆孔与直槽"), QStringLiteral("重复记录"),
                QStringLiteral("同一加工文件中，孔位、孔型、尺寸、跨度和已知刀径及镀层一致时，保留首孔并标出每条重复记录。")};
    if (definition.id == "R2D-021")
        return {QStringLiteral("阻焊"), QStringLiteral("外层焊盘"), QStringLiteral("缺少开窗"),
                QStringLiteral("检查焊盘与同面阻焊开窗是否有面积重叠。默认仅检查 .smd，扩展到全部 Flash 时也会检查盖油过孔。")};
    if (definition.id == "R2D-022")
        return {QStringLiteral("丝印"), QStringLiteral("丝印与阻焊开窗"), QStringLiteral("丝印净距"),
                QStringLiteral("测量丝印图形到同面开窗的最小净距。接触或相交记零。未展开为笔画的文字会标为不确定。")};
    if (definition.id == "R2D-001")
        return {QStringLiteral("铜层与焊盘"), QStringLiteral("独立铜区"), QStringLiteral("最小铜宽"),
                QStringLiteral("在每个选中层内合并相连铜图形，按过滤区域检查颈缩和尖刺的最小铜宽。")};
    if (definition.id == "R2D-003")
        return {QStringLiteral("铜层与焊盘"), QStringLiteral("同一铜区"), QStringLiteral("凹槽净宽"),
                QStringLiteral("测量同一连通铜区内相对边之间的无铜间隙，包括封闭的窄开口。同网络也检查。")};
    if (definition.id == "R2D-004")
        return {QStringLiteral("板边与孔铜"), QStringLiteral("独立铜区"), QStringLiteral("铜边净距"),
                QStringLiteral("每个连通铜区取到板框或内开窗的最小净距。铜接触板边或超出板材时记为零。")};
    if (definition.id == "R2D-005")
        return {QStringLiteral("板边与孔铜"), QStringLiteral("非金属化孔槽"), QStringLiteral("孔铜净距"),
                QStringLiteral("在孔槽穿过的选中铜层上，测量非金属化孔槽成品外缘到铜的净距。相交或落在铜内记为零。")};
    if (definition.id == "R2D-006")
        return {QStringLiteral("板边与孔铜"), QStringLiteral("金属化孔槽"), QStringLiteral("端层铜环宽度"),
                QStringLiteral("仅在孔槽起止层测量成品孔边到合并铜区边界的最小余铜。破环或缺铜记为零，铺铜也计入。")};
    if (definition.id == "R2D-020")
        return {QStringLiteral("阻焊"), QStringLiteral("正片阻焊开窗"), QStringLiteral("阻焊桥宽度"),
                QStringLiteral("以正片图形为开窗，合并相连开窗后测量窗间和窗内凹槽的最窄阻焊桥，不按网络过滤。")};
    if (definition.coverage == Coverage::Layer)
        return {QStringLiteral("铜层与焊盘"), QStringLiteral("独立铜区"), QStringLiteral("边缘间距"),
                QStringLiteral("在每个选中层内合并相连的铜图形，检查不同网络的独立铜区之间的间距。")};
    if (definition.coverage == Coverage::Pair)
        return {QStringLiteral("铜层与焊盘"), QStringLiteral("SMD 焊盘"), QStringLiteral("焊盘间距"),
                QStringLiteral("逐层检查带有 .smd 属性的焊盘，测量同层两焊盘之间的净距。")};
    if (!definition.program.empty() && definition.program.back() == "finished_diameter@1")
        return {QStringLiteral("钻孔加工"), QStringLiteral("成品圆孔"), QStringLiteral("成品直径"),
                QStringLiteral("检查所选 Step 中圆孔的成品直径，槽孔不参与此项检查。")};
    if (definition.id == "R2D-014")
        return {QStringLiteral("钻孔加工"), QStringLiteral("圆孔与槽孔"), QStringLiteral("孔间净距"),
                QStringLiteral("测量同一 Step 内成品孔槽外缘之间的净距。相交记为零，已确认深度互不相交的孔对除外。")};
    if (definition.id == "R2D-015")
        return {QStringLiteral("钻孔加工"), QStringLiteral("成品槽孔"), QStringLiteral("成品槽宽"),
                QStringLiteral("检查直槽的成品宽度，圆孔不参与此项检查。")};
    return {QStringLiteral("钻孔加工"), QStringLiteral("圆孔与槽孔"), QStringLiteral("孔边净距"),
            QStringLiteral("检查圆孔、槽孔的外缘与板框之间的最小净距。")};
}

// One editable scope can represent several per-layer entries in the rule file
// format, so the draft keeps scope-level values and expands them on save.
struct Draft {
    Entry entry;
    QString red;
    QString yellow;
    QString green;
    QString budget;
    QString failurePercentText;
    QString angleText;
    QStringList layers;
    QMap<QString, std::string> keys;
    bool allCopper = false;
    bool configured = false;

    Draft(const Entry& source, const DisplayUnit& unit)
        : entry(source), budget(QString::number(source.budget)),
          failurePercentText(decimal(source.failurePercent)), angleText(decimal(source.maxAngleDeg)) {
        displayBands(unit);
    }

    void displayBands(const DisplayUnit& unit) {
        red = unit.lengthText(entry.bands.red);
        yellow = unit.lengthText(entry.bands.yellow);
        green = unit.lengthText(entry.bands.green);
    }

    bool sharesParameters(const Entry& candidate) const {
        return !candidate.layer.empty() && !layers.isEmpty() && entry.step == candidate.step &&
               !layers.contains(qs(candidate.layer)) && sameParameters(entry, candidate);
    }

    QString layerSummary() const {
        if (allCopper)
            return QStringLiteral("全部铜层");
        if (layers.size() > 1)
            return QStringLiteral("%1 层").arg(int(layers.size()));
        return layers.value(0, QStringLiteral("未选层"));
    }
};

struct CatalogRule {
    const Definition* definition = nullptr;
    std::vector<Draft> scopes;
    int selected = 0;
    int checkState = 0;
    QString summary;

    Draft& draft() { return scopes[std::clamp(selected, 0, int(scopes.size()) - 1)]; }
    const Draft& draft() const { return scopes[std::clamp(selected, 0, int(scopes.size()) - 1)]; }
};

CatalogRule* ruleAt(std::vector<CatalogRule>& catalog, int index) {
    return index >= 0 && index < int(catalog.size()) ? &catalog[index] : nullptr;
}

const CatalogRule* ruleAt(const std::vector<CatalogRule>& catalog, int index) {
    return index >= 0 && index < int(catalog.size()) ? &catalog[index] : nullptr;
}

Draft* draftAt(CatalogRule* rule) {
    return rule && !rule->scopes.empty() ? &rule->draft() : nullptr;
}

const Draft* draftAt(const CatalogRule* rule) {
    return rule && !rule->scopes.empty() ? &rule->draft() : nullptr;
}

class DfmRuleCatalogModel final : public QAbstractListModel {
public:
    struct Row {
        int ruleIndex = 0;
        QString name;
        QString category;
        QString summary;
        int checkState = 0;
        bool enabled = false;
    };

    enum Role {
        RuleIndexRole = Qt::UserRole + 1,
        NameRole,
        CategoryRole,
        SummaryRole,
        CheckStateRole,
        EnabledRole,
    };

    void resetRows(std::vector<Row> rows) {
        beginResetModel();
        rows_ = std::move(rows);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(rows_.size());
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= int(rows_.size()))
            return {};
        const auto& row = rows_[index.row()];
        switch (role) {
        case Qt::DisplayRole:
        case NameRole:
            return row.name;
        case RuleIndexRole:
            return row.ruleIndex;
        case CategoryRole:
            return row.category;
        case SummaryRole:
            return row.summary;
        case CheckStateRole:
            return row.checkState;
        case EnabledRole:
            return row.enabled;
        default:
            return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        return {{RuleIndexRole, "ruleIndex"},
                {NameRole, "name"},
                {CategoryRole, "category"},
                {SummaryRole, "summary"},
                {CheckStateRole, "checkState"},
                {EnabledRole, "enabled"}};
    }

    Qt::ItemFlags flags(const QModelIndex& index) const override {
        return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
    }

private:
    std::vector<Row> rows_;
};

class DfmLayerChoicesModel final : public QAbstractListModel {
public:
    struct Row {
        QString name;
        bool selected = false;
        bool missing = false;
    };

    enum Role {
        LayerNameRole = Qt::UserRole + 1,
        SelectedRole,
        MissingRole,
    };

    void resetRows(std::vector<Row> rows) {
        beginResetModel();
        rows_ = std::move(rows);
        endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(rows_.size());
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= int(rows_.size()))
            return {};
        const auto& row = rows_[index.row()];
        switch (role) {
        case Qt::DisplayRole:
        case LayerNameRole:
            return row.name;
        case SelectedRole:
            return row.selected;
        case MissingRole:
            return row.missing;
        default:
            return {};
        }
    }

    QHash<int, QByteArray> roleNames() const override {
        return {{LayerNameRole, "name"}, {SelectedRole, "selected"}, {MissingRole, "missing"}};
    }

private:
    std::vector<Row> rows_;
};

} // namespace

struct DfmRuleEditorModel::Private {
    QPointer<ProjectSession> session;
    QString groupId;
    QString groupName;
    std::vector<CatalogRule> catalog;
    int current = 0;
    bool loading = false;
    bool imported = false;
    bool hasError = false;
    QString message = kDefaultMessage;
    QString focusField;
    QVariantList scopes;
    QVariantList steps;
    std::unique_ptr<DfmRuleCatalogModel> catalogModel;
    std::unique_ptr<DfmLayerChoicesModel> layerModel;

    Private()
        : catalogModel(std::make_unique<DfmRuleCatalogModel>()),
          layerModel(std::make_unique<DfmLayerChoicesModel>()) {}
};

DfmRuleEditorModel::DfmRuleEditorModel(ProjectSession* session, QObject* parent)
    : QObject(parent), d(std::make_unique<Private>()) {
    d->session = session;
    if (d->session) {
        connect(d->session, &ProjectSession::unitChanged, this, [this] {
            if (!d->session)
                return;
            const auto unit = d->session->displayUnit();
            for (auto& rule : d->catalog)
                for (auto& draft : rule.scopes)
                    draft.displayBands(unit);
            clearError();
            refreshAll();
        });
        connect(d->session, &ProjectSession::projectChanged, this, &DfmRuleEditorModel::beginEdit);
    }
    beginEdit();
}

DfmRuleEditorModel::~DfmRuleEditorModel() = default;

QString DfmRuleEditorModel::groupName() const {
    return d->groupName;
}

int DfmRuleEditorModel::currentRule() const {
    return d->current;
}

int DfmRuleEditorModel::currentScope() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule ? rule->selected : -1;
}

QString DfmRuleEditorModel::message() const {
    return d->message;
}

bool DfmRuleEditorModel::error() const {
    return d->hasError;
}

QString DfmRuleEditorModel::focusField() const {
    return d->focusField;
}

QString DfmRuleEditorModel::title() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule ? qs(rule->definition->name) : QString();
}

QString DfmRuleEditorModel::description() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule ? info(*rule->definition).description : QString();
}

QString DfmRuleEditorModel::objectLabel() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule ? info(*rule->definition).object : QString();
}

QString DfmRuleEditorModel::measurementLabel() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    if (rule && presenceOnly())
        return info(*rule->definition).measurement;
    return rule ? info(*rule->definition).measurement + QStringLiteral("  ·  ") + unitName() : QString();
}

QString DfmRuleEditorModel::methodLabel() const {
    if (maskOptionsVisible())
        return QStringLiteral("同面跨层检查");
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule && rule->definition->source == Role::None ? QStringLiteral("按 Step 读取加工孔")
                                                          : QStringLiteral("逐层独立检查");
}

QString DfmRuleEditorModel::versionText() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? qs(draft->entry.id + "  ·  v" + draft->entry.version) : QString();
}

QString DfmRuleEditorModel::stateText() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.enabled ? QStringLiteral("已加载") : QStringLiteral("未加载");
}

bool DfmRuleEditorModel::enabled() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    if (!rule)
        return false;
    return std::any_of(rule->scopes.begin(), rule->scopes.end(), [](const Draft& draft) {
        return draft.entry.enabled;
    });
}

bool DfmRuleEditorModel::scopeEnabled() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.enabled;
}

bool DfmRuleEditorModel::hasLayers() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule && rule->definition->source != Role::None;
}

QString DfmRuleEditorModel::layerCountText() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    const auto* draft = draftAt(rule);
    if (!rule || !draft)
        return {};
    if (rule->definition->source == Role::None)
        return QStringLiteral("按 Step 读取加工孔，无需选层");
    const auto total = d->layerModel->rowCount();
    const auto selected = draft->allCopper ? total : draft->layers.size();
    const auto label = rule->definition->source == Role::SolderMask ? QStringLiteral("阻焊层")
                       : rule->definition->source == Role::SilkScreen ? QStringLiteral("丝印层")
                                                                     : QStringLiteral("铜层");
    return QStringLiteral("%1  %2 / %3").arg(label).arg(selected).arg(total);
}

QVariantList DfmRuleEditorModel::ranges() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return {};
    if (!validBands(draft->entry.bands))
        return QVariantList{QStringLiteral("要求 0 < 红 ≤ 黄 ≤ 绿"), QString(), QString()};
    return QVariantList{QStringLiteral("实测 < ") + draft->red,
                        draft->red + QStringLiteral(" ≤ 实测 < ") + draft->yellow,
                        draft->yellow + QStringLiteral(" ≤ 实测 < ") + draft->green};
}

QString DfmRuleEditorModel::red() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? draft->red : QString();
}

QString DfmRuleEditorModel::yellow() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? draft->yellow : QString();
}

QString DfmRuleEditorModel::green() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? draft->green : QString();
}

QString DfmRuleEditorModel::budget() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? draft->budget : QString();
}

int DfmRuleEditorModel::reportIndex() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return 0;
    return draft->entry.redOnly ? 2 : draft->entry.redYellow ? 1 : 0;
}

bool DfmRuleEditorModel::required() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.required;
}

bool DfmRuleEditorModel::allowEmpty() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.allowEmpty;
}

bool DfmRuleEditorModel::checkNecks() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.checkNecks;
}

bool DfmRuleEditorModel::checkSpikes() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.checkSpikes;
}

QString DfmRuleEditorModel::failurePercent() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? draft->failurePercentText : QString();
}

bool DfmRuleEditorModel::presenceOnly() const {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && presenceCheck(draft->entry);
}

bool DfmRuleEditorModel::angleVisible() const {
    auto rule = ruleAt(d->catalog, d->current);
    return rule && rule->definition->id == "R2D-007";
}

QString DfmRuleEditorModel::maxAngle() const {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    return draft ? draft->angleText : QString();
}

void DfmRuleEditorModel::setMaxAngle(const QString& value) {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft || !angleVisible())
        return;
    draft->angleText = value;
    draft->entry.maxAngleDeg = value.toDouble();
    draft->configured = true;
    clearError();
    Q_EMIT changed();
}

bool DfmRuleEditorModel::maskOptionsVisible() const {
    auto rule = ruleAt(d->catalog, d->current);
    return rule && rule->definition->coverage == Coverage::Feature;
}

bool DfmRuleEditorModel::padOptionsVisible() const {
    auto rule = ruleAt(d->catalog, d->current);
    return rule && rule->definition->id == "R2D-021";
}

bool DfmRuleEditorModel::includeNonSmd() const {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    return draft && draft->entry.includeNonSmd;
}

void DfmRuleEditorModel::setIncludeNonSmd(bool value) {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft || !padOptionsVisible())
        return;
    draft->entry.includeNonSmd = value;
    draft->configured = true;
    clearError();
    Q_EMIT changed();
}

QStringList DfmRuleEditorModel::maskLayers() const {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft || !maskOptionsVisible())
        return {};
    QStringList names = availableLayers(draft->entry, true);
    auto target = qs(draft->entry.target);
    if (!target.isEmpty() && !names.contains(target))
        names << target;
    names.prepend(QStringLiteral("自动匹配同面阻焊层"));
    return names;
}

int DfmRuleEditorModel::maskIndex() const {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    return !draft || draft->entry.target.empty() ? 0 : int(maskLayers().indexOf(qs(draft->entry.target)));
}

void DfmRuleEditorModel::selectMask(int index) {
    auto draft = draftAt(ruleAt(d->catalog, d->current));
    auto names = maskLayers();
    if (!draft || index < 0 || index >= names.size())
        return;
    draft->entry.target = index ? names[index].toStdString() : std::string{};
    draft->configured = true;
    clearError();
    refreshAll();
}

bool DfmRuleEditorModel::widthOptionsVisible() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule && rule->definition->id == "R2D-001";
}

QString DfmRuleEditorModel::totalLoaded() const {
    int loaded = 0;
    for (const auto& rule : d->catalog)
        if (std::any_of(rule.scopes.begin(), rule.scopes.end(), [](const Draft& draft) {
                return draft.entry.enabled;
            }))
            ++loaded;
    return QStringLiteral("已加载 %1 / %2").arg(loaded).arg(int(d->catalog.size()));
}

bool DfmRuleEditorModel::importNeedsConfirmation() const {
    return d->imported;
}

QAbstractListModel* DfmRuleEditorModel::catalog() const {
    return d->catalogModel.get();
}

QAbstractListModel* DfmRuleEditorModel::layers() const {
    return d->layerModel.get();
}

QVariantList DfmRuleEditorModel::scopes() const {
    return d->scopes;
}

QVariantList DfmRuleEditorModel::steps() const {
    return d->steps;
}

int DfmRuleEditorModel::currentStep() const {
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return -1;
    for (int i = 0; i < d->steps.size(); ++i)
        if (d->steps[i].toMap().value(QStringLiteral("value")).toString().toStdString() == draft->entry.step)
            return i;
    return -1;
}

bool DfmRuleEditorModel::canRemoveScope() const {
    const auto* rule = ruleAt(d->catalog, d->current);
    return rule && rule->scopes.size() > 1;
}

QString DfmRuleEditorModel::unitName() const {
    return d->session ? d->session->unit() : QStringLiteral("mm");
}

void DfmRuleEditorModel::beginEdit() {
    if (!d->session)
        return;
    auto& controller = d->session->dfmController();
    if (controller.busy()) {
        setError(QStringLiteral("DFM 检查正在执行，暂时不能编辑规则。"));
        return;
    }
    loadGroup(controller.group());
}

void DfmRuleEditorModel::newGroup() {
    if (!d->session)
        return;
    Group group{std::string(), QStringLiteral("新规则组").toStdString()};
    loadGroup(group);
}

void DfmRuleEditorModel::duplicateGroup() {
    if (!d->session)
        return;
    d->groupId.clear();
    d->groupName += QStringLiteral(" 副本");
    d->imported = false;
    setInfo(kDefaultMessage);
}

void DfmRuleEditorModel::selectRule(int index) {
    auto* rule = ruleAt(d->catalog, index);
    if (!rule)
        return;
    d->current = index;
    rule->selected = std::clamp(rule->selected, 0, int(rule->scopes.size()) - 1);
    refreshAll();
}

bool DfmRuleEditorModel::selectRuleByName(const QString& nameOrIndex) {
    bool numeric = false;
    const int index = nameOrIndex.trimmed().toInt(&numeric);
    if (numeric && ruleAt(d->catalog, index)) {
        selectRule(index);
        return true;
    }
    const QString needle = nameOrIndex.trimmed();
    for (int i = 0; i < int(d->catalog.size()); ++i) {
        const auto& definition = *d->catalog[i].definition;
        if (qs(definition.name) == needle || qs(definition.id) == needle) {
            selectRule(i);
            return true;
        }
    }
    return false;
}

void DfmRuleEditorModel::setRuleEnabled(int index, bool value) {
    auto* rule = ruleAt(d->catalog, index);
    if (!rule)
        return;
    for (auto& draft : rule->scopes) {
        draft.entry.enabled = value;
        draft.configured = true;
    }
    d->current = index;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::selectScope(int index) {
    auto* rule = ruleAt(d->catalog, d->current);
    if (!rule || index < 0 || index >= int(rule->scopes.size()))
        return;
    rule->selected = index;
    refreshAll();
}

void DfmRuleEditorModel::addScope() {
    auto* rule = ruleAt(d->catalog, d->current);
    auto* currentDraft = draftAt(rule);
    if (!rule || !currentDraft)
        return;

    Draft draft = *currentDraft;
    draft.keys.clear();
    draft.entry.key = newKey();
    draft.layers.clear();
    draft.allCopper = false;
    draft.configured = true;

    auto available = availableLayers(draft.entry);
    for (const auto& existing : rule->scopes) {
        if (existing.entry.step == draft.entry.step || existing.entry.step == "*") {
            if (existing.allCopper)
                available.clear();
            for (const auto& layer : existing.layers)
                available.removeAll(layer);
        }
    }
    if (!available.isEmpty())
        draft.layers << available.first();

    rule->selected = int(rule->scopes.size());
    rule->scopes.push_back(std::move(draft));
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::removeScope() {
    auto* rule = ruleAt(d->catalog, d->current);
    if (!rule || rule->scopes.size() <= 1)
        return;
    rule->scopes.erase(rule->scopes.begin() + std::clamp(rule->selected, 0, int(rule->scopes.size()) - 1));
    rule->selected = std::min(rule->selected, int(rule->scopes.size()) - 1);
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::selectStep(int index) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft || index < 0 || index >= d->steps.size())
        return;
    const auto step = d->steps[index].toMap().value(QStringLiteral("value")).toString();
    if (step.isEmpty())
        return;
    draft->entry.step = step.toStdString();
    if (maskOptionsVisible())
        draft->entry.target.clear();
    const auto available = availableLayers(draft->entry);
    draft->layers.removeIf([&](const QString& layer) { return !available.contains(layer); });
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setLayerChecked(int index, bool checked) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft || index < 0)
        return;
    const auto row = d->layerModel->rowCount();
    if (index >= row)
        return;
    const auto name = d->layerModel->data(d->layerModel->index(index), DfmLayerChoicesModel::LayerNameRole).toString();
    if (name.isEmpty())
        return;
    draft->allCopper = false;
    if (checked) {
        if (!draft->layers.contains(name))
            draft->layers << name;
    } else {
        draft->layers.removeAll(name);
    }
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::selectAllLayers() {
    auto* rule = ruleAt(d->catalog, d->current);
    auto* draft = draftAt(rule);
    if (!rule || !draft)
        return;
    const auto available = availableLayers(draft->entry);
    if (rule->definition->coverage == Coverage::Pair) {
        // Pair 规则用空 layer 表示“全部铜层”；不要把可用层展开成逐层条目。
        draft->allCopper = true;
        draft->layers.clear();
    } else {
        draft->allCopper = false;
        draft->layers = available;
    }
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::clearLayers() {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->allCopper = false;
    draft->layers.clear();
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setGroupName(const QString& value) {
    if (d->groupName == value)
        return;
    d->groupName = value;
    clearError();
    Q_EMIT changed();
}

void DfmRuleEditorModel::setRed(const QString& value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    const auto unit = d->session ? d->session->displayUnit() : DisplayUnit{};
    const auto converted = unit.editedDbu(value, draft->red, draft->entry.bands.red);
    draft->red = value;
    draft->entry.bands.red = converted ? *converted : std::numeric_limits<double>::quiet_NaN();
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setYellow(const QString& value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    const auto unit = d->session ? d->session->displayUnit() : DisplayUnit{};
    const auto converted = unit.editedDbu(value, draft->yellow, draft->entry.bands.yellow);
    draft->yellow = value;
    draft->entry.bands.yellow = converted ? *converted : std::numeric_limits<double>::quiet_NaN();
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setGreen(const QString& value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    const auto unit = d->session ? d->session->displayUnit() : DisplayUnit{};
    const auto converted = unit.editedDbu(value, draft->green, draft->entry.bands.green);
    draft->green = value;
    draft->entry.bands.green = converted ? *converted : std::numeric_limits<double>::quiet_NaN();
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setBudget(const QString& value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->budget = value;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setReportIndex(int value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    value = std::clamp(value, 0, 2);
    draft->entry.redOnly = value == 2;
    draft->entry.redYellow = value == 1;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setRequired(bool value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->entry.required = value;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setAllowEmpty(bool value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->entry.allowEmpty = value;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setScopeEnabled(bool value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->entry.enabled = value;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setCheckNecks(bool value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->entry.checkNecks = value;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setCheckSpikes(bool value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->entry.checkSpikes = value;
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::setFailurePercent(const QString& value) {
    auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (!draft)
        return;
    draft->failurePercentText = value;
    bool ok = false;
    const auto parsed = value.toDouble(&ok);
    draft->entry.failurePercent = ok ? parsed : std::numeric_limits<double>::quiet_NaN();
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::resetBands() {
    auto* rule = ruleAt(d->catalog, d->current);
    auto* draft = draftAt(rule);
    if (!rule || !draft)
        return;
    draft->entry.bands = rule->definition->defaults;
    if (angleVisible()) {
        draft->entry.maxAngleDeg = Entry{}.maxAngleDeg;
        draft->angleText = decimal(draft->entry.maxAngleDeg);
    }
    draft->displayBands(d->session ? d->session->displayUnit() : DisplayUnit{});
    draft->configured = true;
    clearError();
    refreshAll();
}

void DfmRuleEditorModel::importFromUrl(const QUrl& url) {
    if (!url.isLocalFile()) {
        setError(QStringLiteral("请选择本地 JSON 规则组文件。"));
        return;
    }
    try {
        QFile file(url.toLocalFile());
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error("文件无法读取");
        QString notice;
        auto group = decode(file.readAll(), notice);
        loadGroup(group);
        d->imported = true;
        const auto text = notice.isEmpty()
                              ? QStringLiteral("规则组已导入。请核对 Step 和图层绑定，保存后生效。")
                              : notice + QStringLiteral("\n请核对 Step 和图层绑定，保存后生效。");
        setInfo(text);
    } catch (const std::exception& exception) {
        setError(QString::fromUtf8(exception.what()));
    }
}

void DfmRuleEditorModel::exportToUrl(const QUrl& url) {
    if (!url.isLocalFile()) {
        setError(QStringLiteral("请选择本地 JSON 规则组文件。"));
        return;
    }
    auto group = collect();
    if (!group)
        return;
    try {
        writeFile(url.toLocalFile(), QJsonDocument(encode(*group)).toJson());
        setInfo(QStringLiteral("已导出规则组"));
    } catch (const std::exception& exception) {
        setError(QString::fromUtf8(exception.what()));
    }
}

bool DfmRuleEditorModel::save() {
    return commit(false);
}

bool DfmRuleEditorModel::confirmSave() {
    return commit(true);
}

void DfmRuleEditorModel::loadGroup(const Group& group) {
    d->loading = true;
    d->groupId = qs(group.id);
    d->groupName = qs(group.name);
    d->imported = false;
    d->hasError = false;
    d->focusField.clear();
    d->message = kDefaultMessage;
    d->catalog.clear();
    d->current = 0;

    int firstEnabled = -1;
    for (const auto& definition : library()) {
        CatalogRule row;
        row.definition = &definition;
        for (const auto& entry : group.entries) {
            if (entry.id != definition.id)
                continue;
            if (entry.enabled && firstEnabled < 0)
                firstEnabled = int(d->catalog.size());
            auto found = std::find_if(row.scopes.begin(), row.scopes.end(), [&](const Draft& draft) {
                return draft.sharesParameters(entry);
            });
            auto& draft = found == row.scopes.end()
                              ? row.scopes.emplace_back(entry, d->session ? d->session->displayUnit() : DisplayUnit{})
                              : *found;
            draft.configured = true;
            draft.keys[qs(entry.layer)] = entry.key;
            if (!entry.layer.empty())
                draft.layers << qs(entry.layer);
            draft.allCopper = definition.coverage == Coverage::Pair && entry.layer.empty();
        }
        if (row.scopes.empty()) {
            Draft draft(makeEntry(definition, newKey()),
                        d->session ? d->session->displayUnit() : DisplayUnit{});
            const auto currentStep = d->session ? d->session->stepName() : QString();
            if (!currentStep.isEmpty())
                draft.entry.step = currentStep.toStdString();
            draft.entry.enabled = false;
            if (definition.coverage == Coverage::Pair) {
                draft.allCopper = true;
            } else if (definition.source != Role::None) {
                const auto options = availableLayers(draft.entry);
                if (!options.isEmpty())
                    draft.layers << (d->session && options.contains(d->session->activeLayer())
                                         ? d->session->activeLayer()
                                         : options.front());
            }
            row.scopes.push_back(std::move(draft));
        }
        d->catalog.push_back(std::move(row));
    }

    d->current = std::max(0, firstEnabled);
    if (auto* rule = ruleAt(d->catalog, d->current))
        rule->selected = std::clamp(rule->selected, 0, int(rule->scopes.size()) - 1);
    d->loading = false;
    refreshAll();
}

void DfmRuleEditorModel::refreshAll() {
    if (d->loading)
        return;
    refreshCatalog();
    refreshScopes();
    refreshSteps();
    refreshLayers();
    Q_EMIT changed();
}

void DfmRuleEditorModel::refreshCatalog() {
    std::vector<DfmRuleCatalogModel::Row> rows;
    rows.reserve(d->catalog.size());
    for (int i = 0; i < int(d->catalog.size()); ++i) {
        auto& rule = d->catalog[i];
        const auto count = std::count_if(rule.scopes.begin(), rule.scopes.end(), [](const Draft& draft) {
            return draft.entry.enabled;
        });
        const bool anyEnabled = count > 0;
        rule.checkState = count == 0 ? 0 : size_t(count) == rule.scopes.size() ? 2 : 1;
        rule.summary = rule.scopes.size() > 1
                           ? QStringLiteral("%1 组").arg(int(rule.scopes.size()))
                           : rule.scopes.empty() ? QStringLiteral("未配置")
                           : rule.definition->source == Role::None ? QStringLiteral("按 Step")
                                                                   : rule.draft().layerSummary();
        rows.push_back({i,
                        qs(rule.definition->name),
                        info(*rule.definition).category,
                        anyEnabled ? rule.summary : QStringLiteral("—"),
                        rule.checkState,
                        anyEnabled});
    }
    d->catalogModel->resetRows(std::move(rows));
}

void DfmRuleEditorModel::refreshScopes() {
    QVariantList values;
    const auto* rule = ruleAt(d->catalog, d->current);
    if (rule) {
        for (int i = 0; i < int(rule->scopes.size()); ++i) {
            values.append(QVariantMap{
                {QStringLiteral("index"), i},
                {QStringLiteral("label"), scopeText(i)},
                {QStringLiteral("enabled"), rule->scopes[i].entry.enabled},
            });
        }
    }
    d->scopes = std::move(values);
}

void DfmRuleEditorModel::refreshSteps() {
    QVariantList values;
    values.append(QVariantMap{{QStringLiteral("label"), QStringLiteral("全部 Step")},
                              {QStringLiteral("value"), QStringLiteral("*")},
                              {QStringLiteral("available"), true}});
    if (d->session) {
        const auto view = d->session->dfmController().read();
        if (auto ids = view.by_type(db::EntityType::StepDefinition)) {
            for (auto id : *ids) {
                const auto* step = view.find<db::StepDefinition>(id);
                if (!step)
                    continue;
                const auto name = qs(step->name);
                values.append(QVariantMap{{QStringLiteral("label"), name},
                                          {QStringLiteral("value"), name},
                                          {QStringLiteral("available"), true}});
            }
        }
    }
    const auto* draft = draftAt(ruleAt(d->catalog, d->current));
    if (draft) {
        const auto current = qs(draft->entry.step);
        const auto found = std::any_of(values.begin(), values.end(), [&](const QVariant& value) {
            return value.toMap().value(QStringLiteral("value")).toString() == current;
        });
        if (!found) {
            values.append(QVariantMap{{QStringLiteral("label"), current + QStringLiteral(" (不可用)")},
                                      {QStringLiteral("value"), current},
                                      {QStringLiteral("available"), false}});
        }
    }
    d->steps = std::move(values);
}

void DfmRuleEditorModel::refreshLayers() {
    std::vector<DfmLayerChoicesModel::Row> rows;
    const auto* rule = ruleAt(d->catalog, d->current);
    const auto* draft = draftAt(rule);
    if (rule && draft && rule->definition->source != Role::None) {
        const auto available = availableLayers(draft->entry);
        QStringList names = available;
        for (const auto& layer : draft->layers)
            if (!available.contains(layer))
                names << layer;
        for (const auto& layer : names) {
            rows.push_back({layer, draft->allCopper || draft->layers.contains(layer), !available.contains(layer)});
        }
    }
    d->layerModel->resetRows(std::move(rows));
}

void DfmRuleEditorModel::setInfo(const QString& text) {
    d->hasError = false;
    d->focusField.clear();
    d->message = text;
    Q_EMIT changed();
}

void DfmRuleEditorModel::setError(const QString& text, const QString& focus) {
    d->hasError = true;
    d->focusField = focus;
    d->message = text;
    Q_EMIT errorOccurred(text);
    Q_EMIT changed();
}

void DfmRuleEditorModel::clearError() {
    if (!d->hasError)
        return;
    d->hasError = false;
    d->focusField.clear();
    d->message = kDefaultMessage;
}

void DfmRuleEditorModel::focusScope(int ruleIndex, int scopeIndex) {
    auto* rule = ruleAt(d->catalog, ruleIndex);
    if (!rule)
        return;
    d->current = ruleIndex;
    rule->selected = std::clamp(scopeIndex, 0, int(rule->scopes.size()) - 1);
    refreshAll();
}

std::optional<Group> DfmRuleEditorModel::collect() {
    Group group{d->groupId.toStdString(), d->groupName.trimmed().toStdString()};
    if (group.name.empty()) {
        setError(QStringLiteral("请输入规则组名称"), QStringLiteral("groupName"));
        return {};
    }
    if (!d->session) {
        setError(QStringLiteral("当前没有可用的工程会话。"));
        return {};
    }

    for (int ruleIndex = 0; ruleIndex < int(d->catalog.size()); ++ruleIndex) {
        auto& rule = d->catalog[ruleIndex];
        for (int scopeIndex = 0; scopeIndex < int(rule.scopes.size()); ++scopeIndex) {
            auto& draft = rule.scopes[scopeIndex];
            if (!draft.configured)
                continue;
            auto entry = draft.entry;
            if (!validBands(draft.entry.bands)) {
                focusScope(ruleIndex, scopeIndex);
                setError(QStringLiteral("阈值无效，请输入有效的 %1 数值，满足 0 < 红 ≤ 黄 ≤ 绿。").arg(unitName()),
                         QStringLiteral("red"));
                return {};
            }
            bool ok = false;
            const auto limit = draft.budget.toLongLong(&ok);
            if (!ok || limit < 0) {
                focusScope(ruleIndex, scopeIndex);
                setError(QStringLiteral("测量上限必须为非负整数。"), QStringLiteral("budget"));
                return {};
            }
            entry.budget = uint64_t(limit);
            if (rule.definition->id == "R2D-007" && !validTrapAngle(entry.maxAngleDeg)) {
                focusScope(ruleIndex, scopeIndex);
                setError(QStringLiteral("酸陷阱角度须大于 0° 且不超过 90°。"), QStringLiteral("maxAngle"));
                return {};
            }
            if (rule.definition->id == "R2D-001") {
                if (!validFailurePercent(entry.failurePercent)) {
                    focusScope(ruleIndex, scopeIndex);
                    setError(QStringLiteral("过滤百分比须为 0 到 100 之间的有限数值。"),
                             QStringLiteral("failurePercent"));
                    return {};
                }
                if (!entry.checkNecks && !entry.checkSpikes) {
                    focusScope(ruleIndex, scopeIndex);
                    setError(QStringLiteral("最小铜宽至少选择颈缩或尖刺中的一种。"),
                             QStringLiteral("checkNecks"));
                    return {};
                }
            }
            if (rule.definition->source != Role::None && !draft.allCopper && draft.layers.empty()) {
                if (!entry.enabled)
                    continue;
                focusScope(ruleIndex, scopeIndex);
                setError(QStringLiteral("请至少选择一个适用图层，或取消加载此规则。"),
                         QStringLiteral("layers"));
                return {};
            }

            const auto layers = draft.layers.empty() ? QStringList{QString()} : draft.layers;
            for (const auto& layer : layers) {
                if (!draft.keys.contains(layer))
                    draft.keys.insert(layer, draft.keys.empty() ? entry.key : newKey());
                entry.layer = layer.toStdString();
                entry.key = draft.keys.value(layer);
                group.entries.push_back(entry);
            }
        }
    }
    if (group.entries.empty()) {
        setError(QStringLiteral("请在规则目录中勾选要加载的规则。"));
        return {};
    }
    return group;
}

bool DfmRuleEditorModel::commit(bool confirmed) {
    if (!d->session || !d->session->hasProject()) {
        setError(QStringLiteral("请打开工程后再保存 DFM 规则组。"));
        return false;
    }
    auto& controller = d->session->dfmController();
    if (controller.busy()) {
        setError(QStringLiteral("DFM 检查正在执行，暂时不能保存规则。"));
        return false;
    }
    auto group = collect();
    if (!group)
        return false;
    if (d->imported && !confirmed) {
        Q_EMIT confirmationRequired();
        setInfo(QStringLiteral("已核对导入规则的 Step 和图层绑定，确认保存？"));
        return false;
    }

    Job job;
    job.group = std::make_shared<Group>(*group);
    Record result;
    try {
        dfm::bind(controller.read(), job, result);
    } catch (const std::exception& exception) {
        setError(QString::fromUtf8(exception.what()));
        return false;
    }
    if (!result.diagnostics.empty()) {
        const auto& diagnostic = result.diagnostics.front();
        for (int ruleIndex = 0; ruleIndex < int(d->catalog.size()); ++ruleIndex) {
            const auto& rule = d->catalog[ruleIndex];
            for (int scopeIndex = 0; scopeIndex < int(rule.scopes.size()); ++scopeIndex) {
                if (rule.scopes[scopeIndex].keys.values().contains(diagnostic.entry)) {
                    focusScope(ruleIndex, scopeIndex);
                    break;
                }
            }
        }
        const auto text = diagnostic.code == "conflict"
                              ? qs(diagnostic.step + " / " + diagnostic.layer +
                                   " 同层规则配置冲突，请取消重复选层或统一参数")
                              : qs(diagnostic.message);
        setError(text, QStringLiteral("layers"));
        return false;
    }

    controller.save(std::move(*group));
    d->imported = false;
    d->session->clearMarker();
    setInfo(QStringLiteral("规则组已保存"));
    Q_EMIT saved();
    return true;
}

QStringList DfmRuleEditorModel::availableLayers(const Entry& entry, bool masks) const {
    if (!d->session)
        return {};
    const auto* definition = lookup(entry.id);
    if (!definition || definition->source == Role::None)
        return {};
    const auto view = d->session->dfmController().read();
    std::vector<BoardSides> boards;
    if (!masks && entry.id == "R2D-021")
        if (auto steps = view.by_type(db::EntityType::StepDefinition))
            for (auto id : *steps)
                if (auto step = view.find<db::StepDefinition>(id); step && (entry.step == "*" || entry.step == step->name))
                    boards.emplace_back(view, *step);
    QStringList names;
    if (auto ids = view.by_type(db::EntityType::LayerDefinition)) {
        for (auto id : *ids) {
            const auto* layer = view.find<db::LayerDefinition>(id);
            if (!layer)
                continue;
            if (entry.step != "*" && layer->header.definition_id.valid()) {
                const auto* owner = view.find<db::StepDefinition>(layer->header.definition_id);
                if (!owner || owner->name != entry.step)
                    continue;
            }
            if (matches(*layer, masks ? Role::SolderMask : definition->source) &&
                std::all_of(boards.begin(), boards.end(), [&](const BoardSides& sides) { return sides.outer(*layer); }))
                names.append(qs(layer->name));
        }
    }
    names.removeDuplicates();
    return names;
}

QString DfmRuleEditorModel::scopeText(int index) const {
    const auto* rule = ruleAt(d->catalog, d->current);
    if (!rule || index < 0 || index >= int(rule->scopes.size()))
        return {};
    const auto& draft = rule->scopes[index];
    auto text = draft.entry.step == "*" ? QStringLiteral("全部 Step") : qs(draft.entry.step);
    if (rule->definition->source != Role::None)
        text += QStringLiteral(" / ") + draft.layerSummary();
    if (rule->definition->coverage == Coverage::Feature)
        text += QStringLiteral(" → ") + (draft.entry.target.empty() ? QStringLiteral("同面阻焊") : qs(draft.entry.target));
    if (rule->definition->id == "R2D-001") {
        QStringList types;
        if (draft.entry.checkNecks)
            types << QStringLiteral("颈缩");
        if (draft.entry.checkSpikes)
            types << QStringLiteral("尖刺");
        text += QStringLiteral("  ·  ") + types.join(QStringLiteral("+")) +
                QStringLiteral("  ·  过滤 %1%").arg(decimal(draft.entry.failurePercent));
    }
    return QStringLiteral("%1  ·  %2").arg(index + 1).arg(text);
}

} // namespace easydrc::app

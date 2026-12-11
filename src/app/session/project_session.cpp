#include "project_session.hpp"

#include "canvas.hpp"
#include "db/entities.hpp"
#include "db/feature_bounds.hpp"
#include "db/units.hpp"

#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace easydrc::app {
namespace {

using db::EntityType;

bool is_panel_layer(const db::LayerDefinition& definition) {
    if (definition.matrix_type == "DIELECTRIC")
        return false;
    if (!definition.matrix_context.empty() && definition.matrix_context != "BOARD")
        return false;
    return definition.valid;
}

QColor layer_color(const db::LayerDefinition& definition, int ordinal) {
    const QString type = QString::fromStdString(definition.matrix_type).toUpper();
    const QString name = QString::fromStdString(definition.name).toUpper();
    if (type == "COMPONENT") return QColor("#f0b15e");
    if (type == "SILK_SCREEN") return QColor("#9ecb63");
    if (type == "SOLDER_PASTE") return QColor("#5fc86f");
    if (type == "SOLDER_MASK") return QColor("#4fc7c1");
    if (type == "POWER_GROUND") return QColor("#6f8fe0");
    if (type == "SIGNAL")
        return name.contains("BOT") || name.contains("BOTTOM") ? QColor("#d16b96")
                                                               : QColor("#7a8ee0");
    if (type == "DRILL") return QColor("#6fc9a6");
    if (type == "BOARD_OUTLINE" || type == "PROFILE") return QColor("#7f9bd8");
    if (type == "ASSEMBLY") return QColor("#a189d8");
    if (type == "DOCUMENT") return QColor("#c97f9a");
    if (type == "MECHANICAL") return QColor("#d69a74");
    if (type == "COMPONENT_SHAPE") return QColor("#b7d36b");
    if (type == "COMPONENT_MARK") return QColor("#8ccf6a");
    if (type == "PIN_SOLDERING") return QColor("#6bc7a1");
    if (type == "ROUT") return QColor("#d8c07a");
    static const QColor fallback[] = {
        QColor("#7a8ee0"), QColor("#d16b96"), QColor("#6fc9a6"), QColor("#e0b15e"),
        QColor("#9ecb63"), QColor("#4fc7c1"), QColor("#a189d8"), QColor("#d69a74"),
    };
    return fallback[ordinal % (sizeof(fallback) / sizeof(fallback[0]))];
}

QString short_name(const std::string& path) {
    const QString value = QString::fromStdString(path);
    if (value.isEmpty())
        return {};
    const auto slash = std::max(value.lastIndexOf('/'), value.lastIndexOf('\\'));
    return slash >= 0 ? value.mid(slash + 1) : value;
}

QString display_part(const db::Component& component) {
    if (!component.part_name.empty())
        return QString::fromStdString(component.part_name);
    const auto number = db::effective_part_number(component);
    return number.empty() ? QString() : QString::fromStdString(number);
}

} // namespace

ProjectSession::ProjectSession(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                               QString displayName, QString sourcePath, QString preferredLayer,
                               QObject* parent)
    : QObject(parent), document_(std::move(document)), step_(step),
      displayName_(std::move(displayName)), sourcePath_(std::move(sourcePath)),
      layers_(this), tree_(this) {
    if (document_)
        revision_ = document_->read().revision();

    // 图层模型与活动层只依赖一次只读快照；Step 切换复用同一入口。
    rebuildLayers(preferredLayer);
    computeStatus();
    computeBounds();
    rebuildTree();

    connect(&layers_, &LayerListModel::visibilityChanged, this,
            [this](const QString& name, bool) {
                if (name == activeLayer_)
                    Q_EMIT activeLayerVisibleChanged();
            });

    if (document_) {
        const QPointer<ProjectSession> guard(this);
        subscription_ = document_->subscribe([guard](const db::DocumentChanged& event) {
            if (!guard)
                return;
            const auto revision = event.new_revision;
            QMetaObject::invokeMethod(
                guard.data(),
                [guard, revision] {
                    if (!guard)
                        return;
                    if (guard->revision_ == revision)
                        return;
                    guard->revision_ = revision;
                    guard->tree_.setBadge(QStringLiteral("job"), guard->revisionLabel());
                    Q_EMIT guard->revisionChanged();
                },
                Qt::QueuedConnection);
        });
    }
}

ProjectSession::~ProjectSession() {
    if (document_ && subscription_ != 0)
        document_->unsubscribe(subscription_);
}

db::ReadView ProjectSession::view() const {
    return document_ ? document_->read() : db::ReadView{};
}

QString ProjectSession::stepName() const {
    const auto snapshot = view();
    if (const auto* definition = snapshot.find<db::StepDefinition>(step_))
        return QString::fromStdString(definition->name);
    return {};
}

bool ProjectSession::activeLayerVisible() const {
    return layers_.visibleAt(layers_.rowOf(activeLayer_));
}

QString ProjectSession::statusSummary() const {
    return QStringLiteral("导入完成: %1 个显示对象; %2 个显示缺失 (见对象诊断)")
        .arg(visibleObjectCount_)
        .arg(missingObjectCount_);
}

QString ProjectSession::ruleButtonText() const {
    if (activeLayer_.isEmpty())
        return ruleGroupName_;
    return ruleGroupName_ + QStringLiteral(" · ") + activeLayer_.toLower();
}

void ProjectSession::setActivePanel(const QString& panel) {
    if (panel != QStringLiteral("工程") && panel != QStringLiteral("图层"))
        return;
    if (activePanel_ == panel)
        return;
    activePanel_ = panel;
    Q_EMIT activePanelChanged();
}

void ProjectSession::setLeftDockVisible(bool visible) {
    if (leftDockVisible_ == visible)
        return;
    leftDockVisible_ = visible;
    Q_EMIT leftDockVisibleChanged();
}

void ProjectSession::setUnit(const QString& unit) {
    const QString normalized = unit.trimmed();
    if (normalized.isEmpty() || unit_ == normalized)
        return;
    unit_ = normalized;
    Q_EMIT unitChanged();
}

void ProjectSession::setRuleGroup(const QString& name) {
    if (name.isEmpty() || ruleGroupName_ == name)
        return;
    ruleGroupName_ = name;
    Q_EMIT ruleChanged();
}

void ProjectSession::attachCanvas(QObject* canvas) {
    auto* layer = qobject_cast<view::Canvas*>(canvas);
    if (canvas_ == layer)
        return;
    canvas_ = layer;
    bindCanvas();
    Q_EMIT canvasAttachedChanged();
}

void ProjectSession::bindCanvas() {
    if (!canvas_ || !document_)
        return;
    canvas_->bind(document_, step_, activeLayer_.toStdString());
}

void ProjectSession::fitView() {
    if (!canvas_ || boardBounds_.isEmpty())
        return;
    const double usableWidth = std::max(1.0, canvas_->width() * 0.9);
    const double usableHeight = std::max(1.0, canvas_->height() * 0.9);
    const double zoom = std::min(usableWidth / boardBounds_.width(), usableHeight / boardBounds_.height());
    canvas_->camera(boardBounds_.center(), zoom);
}

void ProjectSession::activateLayer(int row) {
    const QString name = layers_.nameAt(row);
    if (name.isEmpty() || name == activeLayer_)
        return;
    layers_.setActive(name);
    activeLayer_ = name;
    bindCanvas();
    Q_EMIT activeLayerChanged();
    Q_EMIT activeLayerVisibleChanged();
    Q_EMIT ruleChanged();
}

void ProjectSession::setLayerVisible(int row, bool visible) {
    layers_.setVisible(row, visible);
}

void ProjectSession::showAllLayers() {
    layers_.setAllVisible(true);
}

void ProjectSession::hideAllLayers() {
    layers_.setAllVisible(false);
}

void ProjectSession::invertLayers() {
    layers_.invertVisibility();
}

void ProjectSession::toggleTreeNode(int row) {
    tree_.toggle(row);
}

void ProjectSession::activateStep(const QString& name) {
    const auto snapshot = view();
    db::EntityId target;
    if (auto ids = snapshot.by_type(EntityType::StepDefinition)) {
        for (auto id : *ids) {
            const auto* definition = snapshot.find<db::StepDefinition>(id);
            if (definition && definition->name == name.toStdString()) {
                target = id;
                break;
            }
        }
    }
    if (!target.valid() || target == step_)
        return;
    step_ = target;
    rebuildLayers();
    computeStatus();
    computeBounds();
    tree_.setSelected(QStringLiteral("step:") + name);
    tree_.setBadge(QStringLiteral("job"), revisionLabel());
    Q_EMIT stepChanged();
    Q_EMIT statusChanged();
    bindCanvas();
    QTimer::singleShot(0, this, &ProjectSession::fitView);
}

void ProjectSession::rebuildLayers(const QString& preferred) {
    const auto snapshot = view();
    QVector<LayerEntry> entries;

    QHash<QString, int> counts;
    for (auto type : {EntityType::LineStroke, EntityType::ArcStroke, EntityType::Flash,
                      EntityType::Surface}) {
        if (auto refs = snapshot.by_type(type)) {
            for (auto id : *refs) {
                const auto* header = static_cast<const db::FeatureHeader*>(
                    snapshot.store().payload(id, type));
                if (!header || header->definition_id != step_)
                    continue;
                ++counts[QString::fromStdString(header->layer)];
            }
        }
    }

    if (auto ids = snapshot.by_type(EntityType::LayerDefinition)) {
        struct Ordered {
            const db::LayerDefinition* definition;
            int ordinal;
        };
        QVector<Ordered> ordered;
        for (auto id : *ids) {
            const auto* definition = snapshot.find<db::LayerDefinition>(id);
            if (definition && is_panel_layer(*definition))
                ordered.push_back({definition, static_cast<int>(ordered.size())});
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const Ordered& lhs, const Ordered& rhs) {
            const auto rowOf = [](const db::LayerDefinition* d) { return d->row < 0 ? 1 << 20 : d->row; };
            if (rowOf(lhs.definition) != rowOf(rhs.definition))
                return rowOf(lhs.definition) < rowOf(rhs.definition);
            return lhs.definition->name < rhs.definition->name;
        });
        for (const auto& item : ordered) {
            LayerEntry entry;
            entry.name = QString::fromStdString(item.definition->name);
            entry.type = QString::fromStdString(item.definition->matrix_type);
            entry.color = layer_color(*item.definition, item.ordinal);
            entry.featureCount = counts.value(entry.name);
            entries.push_back(entry);
        }
    }

    const auto hasEntry = [&entries](const QString& name) {
        for (const auto& entry : entries)
            if (entry.name == name)
                return true;
        return false;
    };
    QString active = preferred;
    if (!hasEntry(active))
        active = activeLayer_;
    if (!hasEntry(active)) {
        active.clear();
        for (const auto& entry : entries)
            if (entry.type.compare("SIGNAL", Qt::CaseInsensitive) == 0 && entry.featureCount > 0) {
                active = entry.name;
                break;
            }
        if (active.isEmpty())
            for (const auto& entry : entries)
                if (entry.featureCount > 0) {
                    active = entry.name;
                    break;
                }
        if (active.isEmpty() && !entries.isEmpty())
            active = entries.front().name;
    }
    layers_.reset(entries, active);
    activeLayer_ = layers_.activeName();
    Q_EMIT activeLayerChanged();
    Q_EMIT activeLayerVisibleChanged();
    Q_EMIT ruleChanged();
}

void ProjectSession::computeStatus() {
    const auto snapshot = view();
    int objects = 0;
    int missing = 0;
    const auto stepMatches = [this](const db::EntityHeader& header) {
        return header.definition_id == step_;
    };

    if (auto refs = snapshot.by_type(EntityType::LineStroke)) {
        for (auto id : *refs) {
            const auto* line = snapshot.find<db::LineStroke>(id);
            if (!line || !stepMatches(line->header))
                continue;
            ++objects;
            const auto* symbol = snapshot.find<db::SymbolDefinition>(line->symbol_id);
            const bool swept = symbol && symbol->decode_ok &&
                               symbol->shape != db::SymbolDefinition::Shape::Circle;
            if (!swept && !(line->width_mm > 0))
                ++missing;
        }
    }
    if (auto refs = snapshot.by_type(EntityType::ArcStroke)) {
        for (auto id : *refs) {
            const auto* arc = snapshot.find<db::ArcStroke>(id);
            if (!arc || !stepMatches(arc->header))
                continue;
            ++objects;
            if (!(arc->width_mm > 0))
                ++missing;
        }
    }
    if (auto refs = snapshot.by_type(EntityType::Flash)) {
        for (auto id : *refs) {
            const auto* flash = snapshot.find<db::Flash>(id);
            if (!flash || !stepMatches(flash->header))
                continue;
            ++objects;
            const auto* symbol = snapshot.find<db::SymbolDefinition>(flash->symbol_id);
            if (!symbol || !symbol->decode_ok)
                ++missing;
        }
    }
    if (auto refs = snapshot.by_type(EntityType::Surface)) {
        for (auto id : *refs) {
            const auto* surface = snapshot.find<db::Surface>(id);
            if (!surface || !stepMatches(surface->header))
                continue;
            ++objects;
            if (surface->bbox().empty())
                ++missing;
        }
    }
    visibleObjectCount_ = objects;
    missingObjectCount_ = missing;
    Q_EMIT statusChanged();
}

void ProjectSession::computeBounds() {
    const auto snapshot = view();
    boardBounds_ = QRectF();
    const auto* step = snapshot.find<db::StepDefinition>(step_);
    if (step && !step->profile_bbox.empty()) {
        const auto& box = step->profile_bbox;
        boardBounds_ = QRectF(db::coord_to_mm(box.left()), db::coord_to_mm(box.bottom()),
                              db::coord_to_mm(box.right()) - db::coord_to_mm(box.left()),
                              db::coord_to_mm(box.top()) - db::coord_to_mm(box.bottom()));
        return;
    }

    db::Box box;
    const auto add = [&box](const db::Box& candidate) {
        if (!candidate.empty())
            box += candidate;
    };
    if (auto refs = snapshot.by_type(EntityType::LineStroke)) {
        for (auto id : *refs) {
            const auto* line = snapshot.find<db::LineStroke>(id);
            if (!line || line->header.definition_id != step_)
                continue;
            const auto* symbol = snapshot.find<db::SymbolDefinition>(line->symbol_id);
            add(db::line_bounds(*line, symbol));
        }
    }
    if (auto refs = snapshot.by_type(EntityType::Flash)) {
        for (auto id : *refs) {
            const auto* flash = snapshot.find<db::Flash>(id);
            if (!flash || flash->header.definition_id != step_)
                continue;
            const auto* symbol = snapshot.find<db::SymbolDefinition>(flash->symbol_id);
            add(db::flash_bounds(*flash, symbol));
        }
    }
    if (auto refs = snapshot.by_type(EntityType::Surface)) {
        for (auto id : *refs) {
            const auto* surface = snapshot.find<db::Surface>(id);
            if (!surface || surface->header.definition_id != step_)
                continue;
            add(surface->bbox());
        }
    }
    if (auto refs = snapshot.by_type(EntityType::ArcStroke)) {
        for (auto id : *refs) {
            const auto* arc = snapshot.find<db::ArcStroke>(id);
            if (!arc || arc->header.definition_id != step_)
                continue;
            const double radius = std::hypot(double(arc->arc.start.x() - arc->arc.center.x()),
                                             double(arc->arc.start.y() - arc->arc.center.y()));
            const double reach = radius + arc->width_mm * db::kUnitsPerMm / 2.0;
            const auto left = db::bounded_coord(arc->arc.center.x() - reach);
            const auto right = db::bounded_coord(arc->arc.center.x() + reach);
            const auto bottom = db::bounded_coord(arc->arc.center.y() - reach);
            const auto top = db::bounded_coord(arc->arc.center.y() + reach);
            add(db::Box(left, bottom, right, top));
        }
    }
    if (!box.empty()) {
        boardBounds_ = QRectF(db::coord_to_mm(box.left()), db::coord_to_mm(box.bottom()),
                              db::coord_to_mm(box.right()) - db::coord_to_mm(box.left()),
                              db::coord_to_mm(box.top()) - db::coord_to_mm(box.bottom()));
    }
}

void ProjectSession::rebuildTree() {
    const auto snapshot = view();
    using Node = ProjectTreeModel::Node;

    QVector<Node> roots;
    Node job;
    job.label = displayName_;
    job.kind = QStringLiteral("job");
    job.key = QStringLiteral("job");
    job.badge = revisionLabel();
    job.expandable = true;
    job.expanded = true;

    Node steps;
    steps.label = QStringLiteral("ODB++ Steps");
    steps.kind = QStringLiteral("group");
    steps.key = QStringLiteral("steps");
    steps.expandable = true;
    steps.expanded = true;
    QVector<QString> stepNames;
    if (auto ids = snapshot.by_type(EntityType::StepDefinition)) {
        for (auto id : *ids) {
            const auto* definition = snapshot.find<db::StepDefinition>(id);
            if (definition)
                stepNames.push_back(QString::fromStdString(definition->name));
        }
    }
    std::sort(stepNames.begin(), stepNames.end());
    for (const auto& name : stepNames) {
        Node node;
        node.label = name;
        node.kind = QStringLiteral("step");
        node.key = QStringLiteral("step:") + name;
        node.selected = name == stepName();
        node.dot = true;
        steps.children.push_back(node);
    }

    const auto group = [](const QString& label, const QString& key) {
        Node node;
        node.label = label;
        node.kind = QStringLiteral("group");
        node.key = key;
        node.expandable = true;
        return node;
    };
    const auto placeholder = [] {
        Node node;
        node.label = QStringLiteral("暂无数据");
        node.kind = QStringLiteral("placeholder");
        node.muted = true;
        return node;
    };

    Node components = group(QStringLiteral("器件"), QStringLiteral("components"));
    if (auto ids = snapshot.by_type(EntityType::Component)) {
        QVector<const db::Component*> items;
        for (auto id : *ids)
            if (const auto* component = snapshot.find<db::Component>(id))
                items.push_back(component);
        std::sort(items.begin(), items.end(), [](const db::Component* lhs, const db::Component* rhs) {
            return lhs->refdes < rhs->refdes;
        });
        for (const auto* component : items) {
            Node node;
            node.label = QString::fromStdString(component->refdes);
            if (node.label.isEmpty())
                continue;
            node.detail = display_part(*component);
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("component:") + node.label;
            components.children.push_back(node);
        }
    }
    if (components.children.isEmpty())
        components.children.push_back(placeholder());

    Node nets = group(QStringLiteral("网络"), QStringLiteral("nets"));
    if (auto ids = snapshot.by_type(EntityType::NetIntent)) {
        QVector<QString> names;
        for (auto id : *ids)
            if (const auto* net = snapshot.find<db::NetIntent>(id))
                if (!net->net_name.empty())
                    names.push_back(QString::fromStdString(net->net_name));
        std::sort(names.begin(), names.end());
        names.erase(std::unique(names.begin(), names.end()), names.end());
        for (const auto& name : names) {
            Node node;
            node.label = name;
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("net:") + name;
            nets.children.push_back(node);
        }
    }
    if (nets.children.isEmpty())
        nets.children.push_back(placeholder());

    Node models = group(QStringLiteral("3D 模型"), QStringLiteral("models"));
    if (auto ids = snapshot.by_type(EntityType::ModelAsset)) {
        int index = 0;
        for (auto id : *ids) {
            const auto* asset = snapshot.find<db::ModelAsset>(id);
            if (!asset)
                continue;
            Node node;
            node.label = short_name(asset->source_path);
            if (node.label.isEmpty())
                node.label = QStringLiteral("模型 %1").arg(++index);
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("model:") + node.label + QString::number(index++);
            models.children.push_back(node);
        }
    }
    if (models.children.isEmpty())
        models.children.push_back(placeholder());

    Node references = group(QStringLiteral("参考结构"), QStringLiteral("references"));
    if (auto ids = snapshot.by_type(EntityType::StepInstance)) {
        int index = 0;
        for (auto id : *ids) {
            const auto* instance = snapshot.find<db::StepInstance>(id);
            if (!instance)
                continue;
            Node node;
            node.label = !instance->name.empty() ? QString::fromStdString(instance->name)
                                                 : QString::fromStdString(instance->step_name);
            if (node.label.isEmpty())
                node.label = QStringLiteral("结构 %1").arg(++index);
            node.detail = QStringLiteral("%1×%2").arg(instance->nx).arg(instance->ny);
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("reference:") + node.label + QString::number(index++);
            references.children.push_back(node);
        }
    }
    if (references.children.isEmpty())
        references.children.push_back(placeholder());

    Node constraints = group(QStringLiteral("空间约束"), QStringLiteral("constraints"));
    if (auto ids = snapshot.by_type(EntityType::SpatialConstraint)) {
        int index = 0;
        for (auto id : *ids) {
            const auto* constraint = snapshot.find<db::SpatialConstraint>(id);
            if (!constraint)
                continue;
            Node node;
            node.label = QString::fromStdString(constraint->kind);
            if (node.label.isEmpty())
                node.label = QStringLiteral("约束 %1").arg(++index);
            node.detail = QString::fromStdString(constraint->applies_to);
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("constraint:") + node.label + QString::number(index++);
            constraints.children.push_back(node);
        }
    }
    if (constraints.children.isEmpty())
        constraints.children.push_back(placeholder());

    job.children = {steps, components, nets, models, references, constraints};
    roots.push_back(job);
    tree_.setRoots(roots);
}

} // namespace easydrc::app

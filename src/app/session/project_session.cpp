#include "project_session.hpp"

#include "canvas.hpp"
#include "db/entities.hpp"
#include "db/feature_bounds.hpp"
#include "db/units.hpp"
#include "dfm/results_model.hpp"
#include "dfm/rule_editor.hpp"
#include "io/odb_importer.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace easydrc::app {
namespace {

using db::EntityType;

bool is_panel_layer(const db::LayerDefinition& definition) {
    if (definition.matrix_type == db::LayerType::Dielectric)
        return false;
    if (definition.matrix_context == db::LayerContext::Misc &&
        definition.matrix_type != db::LayerType::Document)
        return false;
    return definition.valid;
}

QColor layer_color(const db::LayerDefinition& definition, int ordinal) {
    const auto type = definition.matrix_type;
    const QString name = QString::fromStdString(definition.name).toUpper();
    if (type == db::LayerType::Component) return QColor("#f0b15e");
    if (type == db::LayerType::SilkScreen) return QColor("#9ecb63");
    if (type == db::LayerType::SolderPaste) return QColor("#5fc86f");
    if (type == db::LayerType::SolderMask) return QColor("#4fc7c1");
    if (type == db::LayerType::PowerGround) return QColor("#6f8fe0");
    if (type == db::LayerType::Signal)
        return name.contains("BOT") || name.contains("BOTTOM") ? QColor("#d16b96")
                                                               : QColor("#7a8ee0");
    if (type == db::LayerType::Drill) return QColor("#6fc9a6");
    if (type == db::LayerType::BoardOutline || type == db::LayerType::Profile) return QColor("#7f9bd8");
    if (type == db::LayerType::Assembly) return QColor("#a189d8");
    if (type == db::LayerType::Document) return QColor("#c97f9a");
    if (type == db::LayerType::Mechanical) return QColor("#d69a74");
    if (type == db::LayerType::ComponentShape) return QColor("#b7d36b");
    if (type == db::LayerType::ComponentMark) return QColor("#8ccf6a");
    if (type == db::LayerType::PinSoldering) return QColor("#6bc7a1");
    if (type == db::LayerType::Rout) return QColor("#d8c07a");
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

} // namespace

ProjectSession::ProjectSession(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                               QString displayName, QString sourcePath, QString preferredLayer,
                               QObject* parent)
    : QObject(parent), layers_(this), tree_(this) {
    setProject(std::move(document), step, std::move(displayName), std::move(sourcePath), preferredLayer);
    results_ = std::make_unique<DfmResultsModel>(this);
    ruleEditor_ = std::make_unique<DfmRuleEditorModel>(this);
}

QString ProjectSession::openProject(const QString& sourcePath, const QString& stepName,
                                    const QString& preferredLayer, QStringList& diagnostics) {
    const QFileInfo source(sourcePath);
    const auto path = std::filesystem::u8path(sourcePath.toUtf8().constData());
    const QFileInfo cacheDirectory(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    const auto cache = cacheDirectory.filesystemFilePath();
    auto document = std::make_shared<db::PcbDocument>();
    const auto result = source.isDir() ? io::import_odb_directory(*document, path, "importer", {}, cache)
                                       : io::import_odb_archive(*document, path, "importer", {}, cache);
    for (const auto& item : result.items)
        if (!item.diagnostic.empty())
            diagnostics.append(QStringLiteral("%1 — %2").arg(QString::fromStdString(item.file),
                                                               QString::fromStdString(item.diagnostic)));

    if (!result.ok)
        return QString::fromStdString(result.error);
    if (result.unknown_records)
        diagnostics.append(QStringLiteral("有 %1 条记录未完整映射，请核对加工信息。").arg(result.unknown_records));

    db::EntityId step;
    {
        const auto snapshot = document->read();
        step = snapshot.root_step();
        if (!stepName.isEmpty()) {
            step = {};
            const auto name = stepName.toStdString();
            if (auto ids = snapshot.by_type(EntityType::StepDefinition)) {
                for (auto id : *ids) {
                    const auto* definition = snapshot.find<db::StepDefinition>(id);
                    if (definition && definition->name == name) {
                        step = id;
                        break;
                    }
                }
            }
        }
        if (!snapshot.find<db::StepDefinition>(step))
            return QStringLiteral("找不到 ODB++ Step：%1").arg(stepName);
    }

    const QString name = QFileInfo(QDir::cleanPath(sourcePath)).fileName();
    setProject(std::move(document), step, name.isEmpty() ? QStringLiteral("未命名工程") : name,
               sourcePath, preferredLayer);
    return {};
}

void ProjectSession::setProject(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                                QString displayName, QString sourcePath, const QString& preferredLayer) {
    if (document_ && subscription_ != 0)
        document_->unsubscribe(subscription_);
    subscription_ = 0;
    clearMarker();
    if (controller_)
        disconnect(controller_.get(), nullptr, this, nullptr);
    controller_.reset();
    document_ = std::move(document);
    controller_ = std::make_unique<DfmController>(document_);
    connect(controller_.get(), &DfmController::changed, this, &ProjectSession::ruleChanged);
    connect(controller_.get(), &DfmController::progressChanged, this, &ProjectSession::ruleChanged);
    connect(controller_.get(), &DfmController::finished, this, &ProjectSession::dfmFinished);
    step_ = step;
    displayName_ = std::move(displayName);
    sourcePath_ = std::move(sourcePath);
    activeLayer_.clear();
    viewZoom_ = 0;
    selectionKey_.clear();
    selectionPoints_.clear();
    Q_EMIT selectionChanged();
    revision_ = document_ ? document_->read().revision() : 0;

    // 图层可见性只在同一工程内保留。
    layers_.reset({}, {});
    rebuildLayers(preferredLayer);
    computeStatus();
    computeBounds();
    rebuildTree();

    if (document_) {
        const QPointer<ProjectSession> guard(this);
        const std::weak_ptr<db::PcbDocument> source = document_;
        subscription_ = document_->subscribe([guard, source](const db::DocumentChanged& event) {
            if (!guard)
                return;
            const auto revision = event.new_revision;
            QMetaObject::invokeMethod(
                guard.data(),
                [guard, source, revision] {
                    if (!guard || source.lock() != guard->document_)
                        return;
                    if (guard->revision_ == revision)
                        return;
                    guard->revision_ = revision;
                    guard->clearMarker();
                    guard->tree_.setBadge(QStringLiteral("job"), guard->revisionLabel());
                    Q_EMIT guard->revisionChanged();
                },
                Qt::QueuedConnection);
        });
    }
    Q_EMIT projectChanged();
    Q_EMIT stepChanged();
    Q_EMIT revisionChanged();
    Q_EMIT ruleChanged();
    if (canvas_)
        QTimer::singleShot(0, this, &ProjectSession::fitView);
}

ProjectSession::~ProjectSession() {
    if (controller_)
        disconnect(controller_.get(), nullptr, this, nullptr);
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

QString ProjectSession::statusSummary() const {
    if (!hasProject())
        return QStringLiteral("未打开工程");
    return QStringLiteral("导入完成: %1 个显示对象; %2 个显示缺失 (见对象诊断)")
        .arg(visibleObjectCount_)
        .arg(missingObjectCount_);
}

QVariantList ProjectSession::ruleGroupChoices() const {
    QVariantList choices;
    if (!controller_)
        return choices;
    for (const auto& group : controller_->groups()) {
        choices.append(QVariantMap{
            {QStringLiteral("name"), QString::fromStdString(group->name)},
            {QStringLiteral("active"), group.get() == &controller_->group()},
        });
    }
    return choices;
}

bool ProjectSession::dfmBusy() const {
    return controller_ && controller_->busy();
}

QString ProjectSession::dfmProgress() const {
    return controller_ ? controller_->progress() : QString();
}

QString ProjectSession::zoomText() const {
    if (!hasProject())
        return {};
    return QStringLiteral("%1 px/%2")
        .arg(displayUnit().scaleFromMillimeters(viewZoom()), 0, 'f', 2)
        .arg(unit_);
}

DfmResultsModel* ProjectSession::results() const {
    return results_.get();
}

DfmRuleEditorModel* ProjectSession::ruleEditor() const {
    return ruleEditor_.get();
}

void ProjectSession::setUnit(const QString& unit) {
    const QString normalized = unit.trimmed();
    if ((normalized != QStringLiteral("mm") && normalized != QStringLiteral("mil") &&
         normalized != QStringLiteral("inch")) || unit_ == normalized)
        return;
    unit_ = normalized;
    Q_EMIT unitChanged();
    Q_EMIT cameraChanged();
    refreshMarkerDisplay();
}

DisplayUnit ProjectSession::displayUnit() const {
    return DisplayUnit::fromName(unit_);
}

double ProjectSession::canvasLengthToDisplay(double value) const {
    return displayUnit().fromMillimeters(value);
}

double ProjectSession::viewZoom() const {
    return canvas_ ? canvas_->zoom() : viewZoom_;
}

void ProjectSession::setLinked(bool linked) {
    if (linked_ == linked)
        return;
    linked_ = linked;
    Q_EMIT linkedChanged();
    focusSelection();
}

void ProjectSession::setRuleGroup(const QString& name) {
    for (size_t i = 0; i < controller_->groups().size(); ++i)
        if (controller_->groups()[i]->name == name.toStdString()) {
            controller_->select(i);
            return;
        }
}

void ProjectSession::closeDocument() {
    controller_->cancel();
    if (document_)
        document_->close();
}

void ProjectSession::clearMarker() {
    if (!hasMarker())
        return;
    for (auto &name : temporaryLayers_)
        layers_.setVisible(layers_.rowOf(name), false);
    temporaryLayers_.clear();
    marker_.clear();
    Q_EMIT markerChanged();
}

void ProjectSession::locate(const dfm::Record &record, const dfm::LayerResult &layer, const dfm::Finding *f,
                            double limitDbu, const QString &kind) {
    clearMarker();
    if (!controller_->current(record))
        return;
    setStep(layer.stepId);
    for (auto &key : {layer.layer, layer.target}) {
        auto name = QString::fromStdString(key);
        int row = layers_.rowOf(name);
        if (row < 0)
            continue;
        if (!layers_.data(layers_.index(row), LayerListModel::VisibleRole).toBool()) {
            temporaryLayers_ << name;
            layers_.setVisible(row, true);
        }
        if (key == layer.layer)
            activateLayer(row);
    }
    if (!f) {
        Q_EMIT markerChanged();
        return;
    }
    auto canvasPoint = [](auto p) { return QPointF(p.x() * db::kQ_MM, p.y() * db::kQ_MM); };
    auto a = canvasPoint(f->a.point), b = f->line ? canvasPoint(f->b.point) : a;
    QVariantList lines;
    if (f->line)
        for (auto side : {&f->a, &f->b})
            if (side->edge.p1() != side->edge.p2())
                lines << QVariantMap{{"a", canvasPoint(side->edge.p1())},
                                     {"b", canvasPoint(side->edge.p2())}};
    const auto unit = displayUnit();
    marker_ = {{"a", a},          {"b", b},
               {"lines", lines},  {"value", unit.length(f->value)},
               {"limit", unit.length(limitDbu)},
               {"value_dbu", f->value},
               {"limit_dbu", limitDbu},
               {"unit", unit.name}};
    if (!kind.isEmpty())
        marker_.insert(QStringLiteral("kind"), kind);
    Q_EMIT markerChanged();
    const double canvasWidth = f->value * db::kQ_MM;
    if (canvas_)
        canvas_->camera((a + b) / 2,
                        std::min(canvas_->width(), canvas_->height()) / std::max(.8, 4 * canvasWidth));
}

void ProjectSession::refreshMarkerDisplay() {
    if (!marker_.contains(QStringLiteral("value_dbu")) || !marker_.contains(QStringLiteral("limit_dbu")))
        return;
    const auto unit = displayUnit();
    marker_[QStringLiteral("value")] = unit.length(marker_.value(QStringLiteral("value_dbu")).toDouble());
    marker_[QStringLiteral("limit")] = unit.length(marker_.value(QStringLiteral("limit_dbu")).toDouble());
    marker_[QStringLiteral("unit")] = unit.name;
    Q_EMIT markerChanged();
}

void ProjectSession::attachCanvas(QObject* canvas) {
    auto* layer = qobject_cast<view::Canvas*>(canvas);
    if (canvas_ == layer)
        return;
    if (canvas_) {
        disconnect(canvas_, &view::Canvas::viewChanged, this, &ProjectSession::cameraChanged);
        if (hasProject()) {
            viewCenter_ = canvas_->center();
            viewZoom_ = canvas_->zoom();
        }
    }
    canvas_ = layer;
    if (canvas_)
        connect(canvas_, &view::Canvas::viewChanged, this, &ProjectSession::cameraChanged);
    Q_EMIT cameraChanged();
}

void ProjectSession::restoreView() {
    if (!canvas_)
        return;
    if (viewZoom_ > 0)
        canvas_->camera(viewCenter_, viewZoom_);
    else if (!boardBounds_.isEmpty())
        fitView();
    else
        canvas_->camera({}, 10);
}

void ProjectSession::bindLayer(QObject* canvas, const QString& layerName) {
    if (auto* layer = qobject_cast<view::Canvas*>(canvas); layer && document_)
        layer->bind(document_, step_, layerName.toStdString());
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

void ProjectSession::activateStep(const QString& name) {
    db::EntityId target;
    {
        const auto snapshot = view();
        if (auto ids = snapshot.by_type(EntityType::StepDefinition)) {
            for (auto id : *ids) {
                const auto* definition = snapshot.find<db::StepDefinition>(id);
                if (definition && definition->name == name.toStdString()) {
                    target = id;
                    break;
                }
            }
        }
    }
    if (!target.valid())
        return;
    selectionKey_.clear();
    selectionPoints_.clear();
    Q_EMIT selectionChanged();
    setStep(target);
    tree_.setSelected(QStringLiteral("step:") + name);
}

void ProjectSession::setStep(db::EntityId step) {
    if (!step.valid() || step == step_)
        return;
    clearMarker();
    step_ = step;
    rebuildLayers();
    computeStatus();
    computeBounds();
    tree_.setBadge(QStringLiteral("job"), revisionLabel());
    Q_EMIT stepChanged();
    fitView();
}

void ProjectSession::selectTreeObject(const QString& key) {
    const auto fields = key.split(QLatin1Char(':'));
    if (fields.size() != 3)
        return;
    bool slotOk = false, generationOk = false;
    const db::EntityId id(fields[1].toUInt(&slotOk), fields[2].toUInt(&generationOk));
    if (!slotOk || !generationOk)
        return;

    db::EntityId step;
    db::Box bounds;
    QVariantList points;
    {
        const auto snapshot = view();
        const auto addPoint = [&](db::Point point) {
            bounds += db::Box(point, point);
            points.append(QPointF(db::coord_to_mm(point.x()), db::coord_to_mm(point.y())));
        };
        if (fields[0] == QStringLiteral("component")) {
            const auto* component = snapshot.find<db::Component>(id);
            if (!component) return;
            step = component->header.definition_id;
            addPoint(component->location);
            for (auto pinId : snapshot.pins_for_component(id))
                if (const auto* pin = snapshot.find<db::Pin>(pinId))
                    bounds += db::Box(pin->location, pin->location);
        } else if (fields[0] == QStringLiteral("net")) {
            const auto* net = snapshot.find<db::NetIntent>(id);
            if (!net) return;
            step = net->header.definition_id;
            for (const auto& point : net->points) addPoint(point.location);
            for (const auto& ref : snapshot.objects_for_net(id)) {
                if (ref.type == EntityType::Pin) {
                    if (const auto* pin = snapshot.find<db::Pin>(ref.id)) addPoint(pin->location);
                } else if (auto payload = snapshot.store().copy_payload(ref.id, ref.type)) {
                    const auto box = db::payload_bbox(*payload, snapshot.store());
                    if (!box.empty()) {
                        bounds += box;
                        if (net->points.empty()) addPoint(box.center());
                    }
                }
            }
        } else {
            return;
        }
    }
    tree_.setSelected(key);
    selectionKey_ = key;
    selectionStep_ = step;
    selectionPoints_ = std::move(points);
    if (!bounds.empty()) {
        selectionBounds_ = QRectF(QPointF(db::coord_to_mm(bounds.left()), db::coord_to_mm(bounds.bottom())),
                                  QPointF(db::coord_to_mm(bounds.right()), db::coord_to_mm(bounds.top())));
    }
    Q_EMIT selectionChanged();
    focusSelection();
}

void ProjectSession::focusSelection() {
    if (!linked_ || selectionKey_.isEmpty())
        return;
    setStep(selectionStep_);
    if (!canvas_ || selectionPoints_.isEmpty())
        return;
    double zoom = canvas_->zoom();
    if (selectionBounds_.width() > 0)
        zoom = std::min(zoom, canvas_->width() * 0.8 / selectionBounds_.width());
    if (selectionBounds_.height() > 0)
        zoom = std::min(zoom, canvas_->height() * 0.8 / selectionBounds_.height());
    canvas_->camera(selectionBounds_.center(), zoom);
}

void ProjectSession::rebuildLayers(const QString& preferred) {
    QVector<LayerEntry> entries;
    {
        const auto snapshot = view();
        std::set<db::EntityId> visited;
        std::vector<db::EntityId> remaining{step_};
        while (!remaining.empty()) {
            const auto step = remaining.back();
            remaining.pop_back();
            if (!visited.insert(step).second)
                continue;
            if (const auto* children = snapshot.instances_of(step))
                for (auto id : *children)
                    if (const auto* child = snapshot.find<db::StepInstance>(id))
                        remaining.push_back(child->step_definition_id);
        }
        const auto drawable = [](db::EntityRef ref) {
            return ref.type == EntityType::LineStroke || ref.type == EntityType::ArcStroke ||
                   ref.type == EntityType::Flash || ref.type == EntityType::Surface;
        };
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
                entry.type = QString::fromLatin1(db::layer_type_name(item.definition->matrix_type));
                entry.color = layer_color(*item.definition, item.ordinal);
                for (auto definition : visited) {
                    if (const auto* refs = snapshot.by_layer(definition, item.definition->header.id)) {
                        entry.featureCount += static_cast<int>(std::count_if(refs->begin(), refs->end(), drawable));
                    } else if (const auto* refs = snapshot.by_layer(definition, item.definition->name)) {
                        entry.featureCount += static_cast<int>(std::count_if(refs->begin(), refs->end(), drawable));
                    }
                }
                entries.push_back(entry);
            }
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
    layers_.reset(std::move(entries), active);
    activeLayer_ = layers_.activeName();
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
            if (!swept && !(symbol && symbol->zero_aperture()) && !(db::circular_width(line->width_mm, symbol) > 0))
                ++missing;
        }
    }
    if (auto refs = snapshot.by_type(EntityType::ArcStroke)) {
        for (auto id : *refs) {
            const auto* arc = snapshot.find<db::ArcStroke>(id);
            if (!arc || !stepMatches(arc->header))
                continue;
            ++objects;
            const auto* symbol = snapshot.find<db::SymbolDefinition>(arc->symbol_id);
            if (!(db::circular_width(arc->width_mm, symbol) > 0) && !(symbol && symbol->decode_ok))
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
    if (const auto box = snapshot.profile_bounds(step_); !box.empty()) {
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
            const auto* symbol = snapshot.find<db::SymbolDefinition>(arc->symbol_id);
            add(db::arc_bounds(*arc, symbol));
        }
    }
    if (!box.empty()) {
        boardBounds_ = QRectF(db::coord_to_mm(box.left()), db::coord_to_mm(box.bottom()),
                              db::coord_to_mm(box.right()) - db::coord_to_mm(box.left()),
                              db::coord_to_mm(box.top()) - db::coord_to_mm(box.bottom()));
    }
}

void ProjectSession::toggleDfm() {
    if (!hasProject() || !controller_)
        return;
    if (controller_->busy()) {
        controller_->cancel();
        return;
    }
    clearMarker();
    controller_->start();
}

void ProjectSession::rebuildTree() {
    if (!hasProject()) {
        tree_.setRoots({});
        return;
    }
    auto snapshot = view();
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
    const auto* active = snapshot.find<db::StepDefinition>(step_);
    const auto activeName = active ? QString::fromStdString(active->name) : QString{};
    for (const auto& name : stepNames) {
        Node node;
        node.label = name;
        node.kind = QStringLiteral("step");
        node.key = QStringLiteral("step:") + name;
        node.selected = name == activeName;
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
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("component:%1:%2").arg(component->header.id.slot)
                                                        .arg(component->header.id.generation);
            components.children.push_back(node);
        }
    }
    if (components.children.isEmpty())
        components.children.push_back(placeholder());

    Node nets = group(QStringLiteral("网络"), QStringLiteral("nets"));
    if (auto ids = snapshot.by_type(EntityType::NetIntent)) {
        QVector<const db::NetIntent*> items;
        for (auto id : *ids)
            if (const auto* net = snapshot.find<db::NetIntent>(id))
                if (!net->net_name.empty())
                    items.push_back(net);
        std::sort(items.begin(), items.end(), [](const db::NetIntent* lhs, const db::NetIntent* rhs) {
            return lhs->net_name < rhs->net_name;
        });
        for (const auto* net : items) {
            Node node;
            node.label = QString::fromStdString(net->net_name);
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("net:%1:%2").arg(net->header.id.slot).arg(net->header.id.generation);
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
            node.kind = QStringLiteral("item");
            node.key = QStringLiteral("constraint:") + node.label + QString::number(index++);
            constraints.children.push_back(node);
        }
    }
    if (constraints.children.isEmpty())
        constraints.children.push_back(placeholder());

    job.children = {steps, components, nets, models, references, constraints};
    roots.push_back(job);
    snapshot = {};
    tree_.setRoots(roots);
}

} // namespace easydrc::app

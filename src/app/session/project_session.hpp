// ============================================================================
// app/session/project_session.hpp — 应用会话（领域对象 → 界面状态）
//
// 这是 QML 唯一需要认识的“工程”对象：
//   - 拥有 db::PcbDocument 的共享所有权、当前 Step 与活动图层；
//   - 把文档内容换算成图层面板模型、工程树模型与状态栏文案；
//   - 负责绑定当前 Step 的图层渲染项，并适配公共相机。
//
// 依赖方向：app → view（渲染项）→ db/io。界面组件不直接接触文档。
// ============================================================================
#pragma once

#include "db/document.hpp"
#include "dfm/controller.hpp"
#include "display_unit.hpp"
#include "layer_list_model.hpp"
#include "project_tree_model.hpp"

#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QVariantList>

namespace easydrc::view {
class Canvas;
}

namespace easydrc::app {

class DfmResultsModel;
class DfmRuleEditorModel;

class ProjectSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString jobName READ jobName NOTIFY projectChanged)
    Q_PROPERTY(QString documentTitle READ documentTitle NOTIFY projectChanged)
    Q_PROPERTY(bool hasProject READ hasProject NOTIFY projectChanged)
    Q_PROPERTY(QString stepName READ stepName NOTIFY stepChanged)
    Q_PROPERTY(QString revisionLabel READ revisionLabel NOTIFY revisionChanged)
    Q_PROPERTY(LayerListModel* layers READ layers CONSTANT)
    Q_PROPERTY(QRectF boardBoundsMm READ boardBoundsMm NOTIFY stepChanged)
    Q_PROPERTY(int visibleObjectCount READ visibleObjectCount NOTIFY statusChanged)
    Q_PROPERTY(int missingObjectCount READ missingObjectCount NOTIFY statusChanged)
    Q_PROPERTY(QString unit READ unit WRITE setUnit NOTIFY unitChanged)
    Q_PROPERTY(bool linked READ linked WRITE setLinked NOTIFY linkedChanged)
    Q_PROPERTY(QVariantList selectionPoints READ selectionPoints NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap marker READ marker NOTIFY markerChanged)
    Q_PROPERTY(QString ruleGroupName READ ruleGroupName NOTIFY ruleChanged)
    Q_PROPERTY(QVariantList ruleGroupChoices READ ruleGroupChoices NOTIFY ruleChanged)
    Q_PROPERTY(bool dfmBusy READ dfmBusy NOTIFY ruleChanged)
    Q_PROPERTY(QString dfmProgress READ dfmProgress NOTIFY ruleChanged)
    Q_PROPERTY(bool hasMarker READ hasMarker NOTIFY markerChanged)
    Q_PROPERTY(QString zoomText READ zoomText NOTIFY cameraChanged)
    Q_PROPERTY(DfmResultsModel* results READ results CONSTANT)
    Q_PROPERTY(DfmRuleEditorModel* ruleEditor READ ruleEditor CONSTANT)

public:
    explicit ProjectSession(QObject* parent = nullptr) : ProjectSession({}, {}, {}, {}, {}, parent) {}
    ProjectSession(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                   QString displayName, QString sourcePath, QString preferredLayer,
                   QObject* parent = nullptr);
    ~ProjectSession() override;

    QString jobName() const { return displayName_; }
    QString documentTitle() const { return hasProject() ? displayName_ + QStringLiteral(" / 2D") : QStringLiteral("EasyDRC"); }
    QString sourcePath() const { return sourcePath_; }
    bool hasProject() const { return document_ != nullptr; }
    QString stepName() const;
    QString revisionLabel() const { return hasProject() ? QStringLiteral("r%1").arg(revision_) : QString(); }
    QString activeLayer() const { return activeLayer_; }
    bool canvasAttached() const { return canvas_ != nullptr; }

    LayerListModel* layers() { return &layers_; }
    ProjectTreeModel* tree() { return &tree_; }

    QRectF boardBoundsMm() const { return boardBounds_; }
    int visibleObjectCount() const { return visibleObjectCount_; }
    int missingObjectCount() const { return missingObjectCount_; }
    QString statusSummary() const;

    QString unit() const { return unit_; }
    void setUnit(const QString& unit);
    DisplayUnit displayUnit() const;
    double viewZoom() const;
    bool linked() const { return linked_; }
    void setLinked(bool linked);
    QVariantList selectionPoints() const { return selectionPoints_; }

    QString ruleGroupName() const { return QString::fromStdString(controller_->group().name); }
    QVariantList ruleGroupChoices() const;
    bool dfmBusy() const;
    QString dfmProgress() const;
    QString zoomText() const;
    DfmResultsModel* results() const;
    DfmRuleEditorModel* ruleEditor() const;
    DfmController &dfmController() const { return *controller_; }
    QVariantMap marker() const { return marker_; }
    bool hasMarker() const { return !marker_.isEmpty() || !temporaryLayers_.isEmpty(); }
    Q_INVOKABLE void clearMarker();
    void locate(const dfm::Record &, const dfm::LayerResult &, const dfm::Finding *, double limitDbu,
                const QString &kind = {});
    void closeDocument();

    // QML 入口 ------------------------------------------------------------
    QString openProject(const QString& sourcePath, const QString& stepName, const QString& preferredLayer,
                        QStringList& diagnostics);
    Q_INVOKABLE void attachCanvas(QObject* canvas);
    Q_INVOKABLE void restoreView();
    Q_INVOKABLE void bindLayer(QObject* canvas, const QString& layerName);
    Q_INVOKABLE void fitView();
    Q_INVOKABLE void activateLayer(int row);
    Q_INVOKABLE void setLayerVisible(int row, bool visible);
    Q_INVOKABLE void showAllLayers();
    Q_INVOKABLE void hideAllLayers();
    Q_INVOKABLE void invertLayers();
    Q_INVOKABLE double canvasLengthToDisplay(double value) const;
    Q_INVOKABLE void activateStep(const QString& name);
    Q_INVOKABLE void selectTreeObject(const QString& key);
    Q_INVOKABLE void setRuleGroup(const QString& name);
    Q_INVOKABLE void toggleDfm();

Q_SIGNALS:
    void projectChanged();
    void stepChanged();
    void revisionChanged();
    void statusChanged();
    void unitChanged();
    void cameraChanged();
    void linkedChanged();
    void selectionChanged();
    void ruleChanged();
    void markerChanged();
    void dfmFinished();

  private:
    void setProject(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                    QString displayName, QString sourcePath, const QString& preferredLayer);
    void rebuildLayers(const QString& preferred = QString());
    void rebuildTree();
    void computeStatus();
    void computeBounds();
    void setStep(db::EntityId step);
    void focusSelection();
    void refreshMarkerDisplay();
    db::ReadView view() const;

    std::shared_ptr<db::PcbDocument> document_;
    db::EntityId step_;
    db::PcbDocument::Subscription subscription_ = 0;
    QPointer<view::Canvas> canvas_;
    QPointF viewCenter_;
    double viewZoom_ = 0;

    QString displayName_;
    QString sourcePath_;
    QString activeLayer_;
    QString unit_ = QStringLiteral("mm");
    bool linked_ = true;
    QString selectionKey_;
    db::EntityId selectionStep_;
    QVariantList selectionPoints_;
    QRectF selectionBounds_;
    std::unique_ptr<DfmController> controller_;
    std::unique_ptr<DfmResultsModel> results_;
    std::unique_ptr<DfmRuleEditorModel> ruleEditor_;
    QVariantMap marker_;
    QStringList temporaryLayers_;
    db::RevisionId revision_ = 0;
    int visibleObjectCount_ = 0;
    int missingObjectCount_ = 0;
    QRectF boardBounds_;
    LayerListModel layers_;
    ProjectTreeModel tree_;
};

} // namespace easydrc::app

Q_DECLARE_METATYPE(easydrc::app::ProjectSession*)
Q_DECLARE_METATYPE(easydrc::app::LayerListModel*)

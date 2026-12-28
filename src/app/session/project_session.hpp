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
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <set>

namespace easydrc::view {
class Canvas;
struct LayerInput;
}

namespace easydrc::app {

class BoardModelController;
class Board3DModelPresentation;
class DfmResultsModel;
class DfmRuleEditorModel;

class ProjectSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString jobName READ jobName NOTIFY projectChanged)
    Q_PROPERTY(bool hasProject READ hasProject NOTIFY projectChanged)
    Q_PROPERTY(QString stepName READ stepName NOTIFY stepChanged)
    Q_PROPERTY(QString revisionLabel READ revisionLabel NOTIFY revisionChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY revisionChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY revisionChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY revisionChanged)
    Q_PROPERTY(QString activeLayer READ activeLayer NOTIFY activeLayerChanged)
    Q_PROPERTY(LayerListModel* layers READ layers CONSTANT)
    Q_PROPERTY(QRectF boardBoundsMm READ boardBoundsMm NOTIFY boundsChanged)
    Q_PROPERTY(int visibleObjectCount READ visibleObjectCount NOTIFY statusChanged)
    Q_PROPERTY(int missingObjectCount READ missingObjectCount NOTIFY statusChanged)
    Q_PROPERTY(QString unit READ unit WRITE setUnit NOTIFY unitChanged)
    Q_PROPERTY(int camLengthDecimals READ camLengthDecimals NOTIFY unitChanged)
    Q_PROPERTY(bool linked READ linked WRITE setLinked NOTIFY linkedChanged)
    Q_PROPERTY(int pickMask READ pickMask WRITE setPickMask NOTIFY pickMaskChanged)
    Q_PROPERTY(bool hasPickedObject READ hasPickedObject NOTIFY pickedChanged)
    Q_PROPERTY(int pickedCount READ pickedCount NOTIFY pickedChanged)
    Q_PROPERTY(int pickedPolarity READ pickedPolarity NOTIFY pickedChanged)
    Q_PROPERTY(QVariantList objectProperties READ objectProperties NOTIFY objectPropertiesChanged)
    Q_PROPERTY(QVariantList selectionPoints READ selectionPoints NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList externalResults READ externalResults NOTIFY externalChanged)
    Q_PROPERTY(QVariantList externalBounds READ externalBounds NOTIFY externalChanged)
    Q_PROPERTY(QVariantMap marker READ marker NOTIFY markerChanged)
    Q_PROPERTY(QString ruleGroupName READ ruleGroupName NOTIFY ruleChanged)
    Q_PROPERTY(QVariantList ruleGroupChoices READ ruleGroupChoices NOTIFY ruleChanged)
    Q_PROPERTY(bool dfmBusy READ dfmBusy NOTIFY ruleChanged)
    Q_PROPERTY(QString dfmProgress READ dfmProgress NOTIFY ruleChanged)
    Q_PROPERTY(bool hasMarker READ hasMarker NOTIFY markerChanged)
    Q_PROPERTY(QString zoomText READ zoomText NOTIFY cameraChanged)
    Q_PROPERTY(DfmResultsModel* results READ results CONSTANT)
    Q_PROPERTY(DfmRuleEditorModel* ruleEditor READ ruleEditor CONSTANT)
    Q_PROPERTY(bool board3DCanCreate READ board3DCanCreate NOTIFY board3DChanged)
    Q_PROPERTY(bool board3DBusy READ board3DBusy NOTIFY board3DChanged)
    Q_PROPERTY(bool board3DStepExportBusy READ board3DStepExportBusy NOTIFY board3DStepExportChanged)
    Q_PROPERTY(bool board3DCanExportStep READ board3DCanExportStep NOTIFY board3DChanged)
    Q_PROPERTY(QString lastBoard3DStepExportPath READ lastBoard3DStepExportPath NOTIFY board3DStepExportChanged)
    Q_PROPERTY(QString lastBoard3DStepExportMessage READ lastBoard3DStepExportMessage NOTIFY board3DStepExportChanged)
    Q_PROPERTY(qint64 lastBoard3DStepExportBytes READ lastBoard3DStepExportBytes NOTIFY board3DStepExportChanged)
    Q_PROPERTY(bool board3DThicknessRequired READ board3DThicknessRequired NOTIFY thicknessPromptChanged)
    Q_PROPERTY(QVariantMap board3DThicknessPrompt READ board3DThicknessPrompt NOTIFY thicknessPromptChanged)
    Q_PROPERTY(QString activeBoardModelKey READ activeBoardModelKey NOTIFY board3DChanged)
    Q_PROPERTY(QString board3DState READ board3DState NOTIFY board3DChanged)
    Q_PROPERTY(QString board3DError READ board3DError NOTIFY board3DChanged)
    Q_PROPERTY(bool board3DReady READ board3DReady NOTIFY board3DChanged)
    Q_PROPERTY(QVariantMap board3DInfo READ board3DInfo NOTIFY board3DChanged)

public:
    explicit ProjectSession(QObject* parent = nullptr) : ProjectSession({}, {}, {}, {}, {}, parent) {}
    ProjectSession(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                   QString displayName, QString sourcePath, QString preferredLayer,
                   QObject* parent = nullptr);
    ~ProjectSession() override;

    QString jobName() const { return displayName_; }
    QString documentTitle() const {
        return hasProject() ? displayName_ : QStringLiteral("EasyDRC");
    }
    QString sourcePath() const { return sourcePath_; }
    std::shared_ptr<db::PcbDocument> exportDocument() const { return document_; }
    db::EntityId exportStepId() const { return step_; }
    db::SourceRecordStore odbExportSnapshot() const {
        if (!documentOpen() || document_->dirty())
            return {};
        return document_->read().sources();
    }
    bool hasProject() const { return document_ != nullptr; }
    QString stepName() const;
    QString revisionLabel() const { return hasProject() ? QStringLiteral("r%1").arg(revision_) : QString(); }
    QString activeLayer() const { return activeLayer_; }
    bool dirty() const { return documentOpen() && document_->dirty(); }
    bool canUndo() const { return documentOpen() && document_->history_size() > 0; }
    bool canRedo() const { return documentOpen() && document_->can_redo(); }
    Q_INVOKABLE QVariantMap camSelection() const;
    Q_INVOKABLE QString camEdit(const QString& action, const QVariantMap& fields);
    Q_INVOKABLE QString applyCamFields(const QVariantMap& fields);
    Q_INVOKABLE void previewCamFields(const QVariantMap& fields);
    int camLengthDecimals() const { return displayUnit().camLengthDecimals(); }
    Q_INVOKABLE double camPresetMm(double displayed) const;
    Q_INVOKABLE QString camLengthText(double displayed) const { return displayUnit().camLengthText(displayed); }
    Q_INVOKABLE QVariantMap camArc(QPointF start, QPointF via, QPointF end) const;
    Q_INVOKABLE QPointF camPoint(QPointF mm) const;
    Q_INVOKABLE QVariantMap camSnap(QPointF point, double zoom, int mask, double gridMm,
                                    QPointF origin, int angleStep) const;
    Q_INVOKABLE QVariantMap camCenterArc(QPointF center, QPointF start, QPointF end, bool clockwise) const;
    Q_INVOKABLE void camPick(QPointF point, double zoom, bool mirrored, int mode);
    Q_INVOKABLE void camBox(QPointF first, QPointF last, int mode, bool crossing = false);
    Q_INVOKABLE void camSelectAll();
    Q_INVOKABLE QString camTransform(const QString& action, QPointF base, QPointF target, double degrees);
    int pickedPolarity() const { return picked_ && !pickedNet_.valid() ? pickedPolarity_ : -1; }
    Q_INVOKABLE void affectAllLayers(bool enabled);
    Q_INVOKABLE void isolateLayer(int row);
    Q_INVOKABLE void affectLayer(int row, bool affected) { layers_.setAffected(row, affected); }
    int pickedCount() const;
    std::optional<std::vector<db::EntityRef>> selectedObjects() const;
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
    QVariantList externalResults() const { return externalResults_; }
    QVariantList externalBounds() const { return externalBounds_; }
    void publishExternal(QVariantList rows, std::vector<db::EntityRef> targets);
    Q_INVOKABLE void locateExternal(int row);
    bool showExternal(db::EntityRef ref, bool locate);
    QString automationWidth(db::EntityRef ref, double width, bool commit, double& previous);

    QString ruleGroupName() const { return QString::fromStdString(controller_->group().name); }
    QVariantList ruleGroupChoices() const;
    bool dfmBusy() const;
    QString dfmProgress() const;
    QString zoomText() const;
    DfmResultsModel* results() const;
    DfmRuleEditorModel* ruleEditor() const;
    DfmController &dfmController() const { return *controller_; }
    BoardModelController* boardModels() const { return boardModels_.get(); }
    bool board3DCanCreate() const;
    bool board3DBusy() const;
    bool board3DStepExportBusy() const;
    bool board3DCanExportStep() const;
    QString lastBoard3DStepExportPath() const;
    QString lastBoard3DStepExportMessage() const;
    qint64 lastBoard3DStepExportBytes() const;
    bool board3DThicknessRequired() const;
    QVariantMap board3DThicknessPrompt() const;
    QString activeBoardModelKey() const;
    QString board3DState() const;
    QString board3DError() const;
    bool board3DReady() const;
    QVariantMap board3DInfo() const;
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
    int pickMask() const { return pickMask_; }
    void setPickMask(int mask);
    bool hasPickedObject() const { return bool(picked_); }
    QVariantList objectProperties() const;
    Q_INVOKABLE void pickObject(QPointF point, double zoom, bool mirrored);
    Q_INVOKABLE void clearPicked();
    Q_INVOKABLE void updateHighlight(QObject* canvas);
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
    Q_INVOKABLE void create3DModel();
    Q_INVOKABLE void submit3DThickness(double thicknessMm, bool preview);
    Q_INVOKABLE void cancel3DThicknessPrompt();
    Q_INVOKABLE void openBoardModel(const QString& key);
    Q_INVOKABLE bool exportBoardModelStep(const QString& key,
                                          const QUrl& targetUrl);
    Q_INVOKABLE bool canExportBoardModelStep(const QString& key) const;
    bool activateBoardModelView(const QString& key);
    Q_INVOKABLE void deleteBoardModel(const QString& key);
    Q_INVOKABLE QVariantMap board3DProperties(const QString& key) const;
    Q_INVOKABLE Board3DModelPresentation* board3DPresentation(const QString& key);

    void setWorkspaceActive(bool active);
    void setBoard3DFocusEpochProvider(std::function<quint64()> provider);
    void setBoardModelPersistenceEnabled(bool enabled);
    void setBoardModelManifestRootForTests(const QString& rootDirectory);

Q_SIGNALS:
    void projectChanged();
    void stepChanged();
    void revisionChanged();
    void activeLayerChanged();
    void boundsChanged();
    void statusChanged();
    void unitChanged();
    void cameraChanged();
    void linkedChanged();
    void selectionChanged();
    void externalChanged();
    void pickedChanged();
    void camPreviewChanged();
    void objectPropertiesChanged();
    void pickMaskChanged();
    void ruleChanged();
    void markerChanged();
    void dfmFinished();
    void board3DChanged();
    void board3DStepExportChanged();
    void board3DStepExportFinished(const QString& key, const QString& path,
                                   bool success, const QString& message,
                                   qint64 byteCount);
    void thicknessPromptChanged();
    void board3DLog(const QString& level, const QString& message);

  private:
    // QML bindings can still refer to this session while the workspace switches tabs.
    bool documentOpen() const {
        return document_ && document_->state() == db::DocumentAccess::State::Open;
    }
    void setProject(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                    QString displayName, QString sourcePath, const QString& preferredLayer);
    void rebuildLayers(const QString& preferred = QString(), bool countsOnly = false);
    void refreshRevision(db::RevisionId revision, std::set<db::EntityRef> selection = {});
    void rebuildTree();
    void computeStatus();
    void computeBounds();
    void setStep(db::EntityId step);
    void syncBoardModelNodes();
    void syncBoardPresentations();
    void focusSelection();
    void refreshMarkerDisplay();
    void refreshPickedNet(const db::ReadView& snapshot);
    void pickImpl(QPointF point, double zoom, bool mirrored, bool editing, int mode);
    void selectCamRefs(const db::ReadView& snapshot, std::set<db::EntityRef> refs, int mode);
    QString camEditError() const;
    QString commitCamChanges(std::vector<db::ChangeEntry> changes, bool selectResult);
    QString finishCamEdit(const db::CommitResult& result, std::set<db::EntityRef> selection = {});
    QString prepareCamChanges(const QString& action, const QVariantMap& fields,
                              std::vector<db::ChangeEntry>& changes) const;
    struct SnapCache;
    mutable std::shared_ptr<SnapCache> snapCache_;
    static bool editableLayer(const db::LayerDefinition* layer);
    quint64 selectionEpoch_ = 0;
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
    int pickMask_ = 15 | 32; // CAM geometry and read-only component placements
    int pickedPolarity_ = -1; // 0 positive, 1 negative, -1 mixed or not applicable
    int pickedKind_ = 0;
    QString pickedLayer_;
    db::EntityId pickedNet_;
    QVariantList pickedNetProperties_;
    std::shared_ptr<view::LayerInput> picked_;
    std::shared_ptr<view::LayerInput> camPreview_;
    QString selectionKey_;
    db::EntityId selectionStep_;
    QVariantList selectionPoints_;
    QVariantList externalResults_, externalBounds_;
    std::vector<db::EntityRef> externalTargets_;
    QRectF selectionBounds_;
    std::unique_ptr<DfmController> controller_;
    std::unique_ptr<DfmResultsModel> results_;
    std::unique_ptr<DfmRuleEditorModel> ruleEditor_;
    QVariantMap marker_;
    QStringList temporaryLayers_;
    std::unique_ptr<BoardModelController> boardModels_;
    QHash<QString, Board3DModelPresentation*> boardPresentations_;
    bool workspaceAttached_ = false;
    bool workspaceActive_ = false;
    bool boardModelPersistenceEnabled_ = true;
    QString boardModelManifestRoot_;
    QSet<QString> boardTreeKeys_;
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

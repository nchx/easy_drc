// ============================================================================
// app/session/project_session.hpp — 应用会话（领域对象 → 界面状态）
//
// 这是 QML 唯一需要认识的“工程”对象：
//   - 拥有 db::PcbDocument 的共享所有权、当前 Step 与活动图层；
//   - 把文档内容换算成图层面板模型、工程树模型与状态栏文案；
//   - 负责把渲染项（BoardLayer）绑定到当前 Step/图层，并做视图适配。
//
// 依赖方向：app → view（渲染项）→ db/io。界面组件不直接接触文档。
// ============================================================================
#pragma once

#include "db/document.hpp"
#include "layer_list_model.hpp"
#include "project_tree_model.hpp"

#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QString>

namespace easydrc::view {
class Canvas;
}

namespace easydrc::app {

class ProjectSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString jobName READ jobName CONSTANT)
    Q_PROPERTY(QString documentTitle READ documentTitle CONSTANT)
    Q_PROPERTY(QString sourcePath READ sourcePath CONSTANT)
    Q_PROPERTY(QString stepName READ stepName NOTIFY stepChanged)
    Q_PROPERTY(QString revisionLabel READ revisionLabel NOTIFY revisionChanged)
    Q_PROPERTY(QString activeLayer READ activeLayer NOTIFY activeLayerChanged)
    Q_PROPERTY(bool activeLayerVisible READ activeLayerVisible NOTIFY activeLayerVisibleChanged)
    Q_PROPERTY(bool canvasAttached READ canvasAttached NOTIFY canvasAttachedChanged)
    Q_PROPERTY(LayerListModel* layers READ layers CONSTANT)
    Q_PROPERTY(ProjectTreeModel* tree READ tree CONSTANT)
    Q_PROPERTY(QString activePanel READ activePanel WRITE setActivePanel NOTIFY activePanelChanged)
    Q_PROPERTY(bool leftDockVisible READ leftDockVisible WRITE setLeftDockVisible NOTIFY leftDockVisibleChanged)
    Q_PROPERTY(QRectF boardBoundsMm READ boardBoundsMm NOTIFY stepChanged)
    Q_PROPERTY(int visibleObjectCount READ visibleObjectCount NOTIFY statusChanged)
    Q_PROPERTY(int missingObjectCount READ missingObjectCount NOTIFY statusChanged)
    Q_PROPERTY(QString statusSummary READ statusSummary NOTIFY statusChanged)
    Q_PROPERTY(QString unit READ unit WRITE setUnit NOTIFY unitChanged)
    Q_PROPERTY(QString ruleGroupName READ ruleGroupName NOTIFY ruleChanged)
    Q_PROPERTY(QString ruleButtonText READ ruleButtonText NOTIFY ruleChanged)

public:
    ProjectSession(std::shared_ptr<db::PcbDocument> document, db::EntityId step,
                   QString displayName, QString sourcePath, QString preferredLayer,
                   QObject* parent = nullptr);
    ~ProjectSession() override;

    QString jobName() const { return displayName_; }
    QString documentTitle() const { return displayName_ + QStringLiteral(" / 2D"); }
    QString sourcePath() const { return sourcePath_; }
    QString stepName() const;
    QString revisionLabel() const { return QStringLiteral("r%1").arg(revision_); }
    QString activeLayer() const { return activeLayer_; }
    bool activeLayerVisible() const;
    bool canvasAttached() const { return canvas_ != nullptr; }

    LayerListModel* layers() { return &layers_; }
    ProjectTreeModel* tree() { return &tree_; }

    QString activePanel() const { return activePanel_; }
    void setActivePanel(const QString& panel);

    bool leftDockVisible() const { return leftDockVisible_; }
    void setLeftDockVisible(bool visible);

    QRectF boardBoundsMm() const { return boardBounds_; }
    int visibleObjectCount() const { return visibleObjectCount_; }
    int missingObjectCount() const { return missingObjectCount_; }
    QString statusSummary() const;

    QString unit() const { return unit_; }
    void setUnit(const QString& unit);

    QString ruleGroupName() const { return ruleGroupName_; }
    QString ruleButtonText() const;

    // QML 入口 ------------------------------------------------------------
    Q_INVOKABLE void attachCanvas(QObject* canvas);
    Q_INVOKABLE void fitView();
    Q_INVOKABLE void activateLayer(int row);
    Q_INVOKABLE void setLayerVisible(int row, bool visible);
    Q_INVOKABLE void showAllLayers();
    Q_INVOKABLE void hideAllLayers();
    Q_INVOKABLE void invertLayers();
    Q_INVOKABLE void toggleTreeNode(int row);
    Q_INVOKABLE void activateStep(const QString& name);
    Q_INVOKABLE void setRuleGroup(const QString& name);

Q_SIGNALS:
    void stepChanged();
    void revisionChanged();
    void activeLayerChanged();
    void activeLayerVisibleChanged();
    void canvasAttachedChanged();
    void activePanelChanged();
    void leftDockVisibleChanged();
    void statusChanged();
    void unitChanged();
    void ruleChanged();

private:
    void rebuildLayers(const QString& preferred = QString());
    void rebuildTree();
    void computeStatus();
    void computeBounds();
    void bindCanvas();
    db::ReadView view() const;
    QString chooseActiveLayer() const;

    std::shared_ptr<db::PcbDocument> document_;
    db::EntityId step_;
    db::PcbDocument::Subscription subscription_ = 0;
    QPointer<view::Canvas> canvas_;

    QString displayName_;
    QString sourcePath_;
    QString activeLayer_;
    QString activePanel_ = QStringLiteral("工程");
    QString unit_ = QStringLiteral("mm");
    QString ruleGroupName_ = QStringLiteral("默认铜间距");
    bool leftDockVisible_ = true;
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
Q_DECLARE_METATYPE(easydrc::app::ProjectTreeModel*)

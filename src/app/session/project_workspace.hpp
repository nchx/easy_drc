#pragma once

#include "project_session.hpp"
#include "workspace_tree_model.hpp"

#include <QUrl>
#include <QVariantList>
#include <QVector>
#include <memory>
#include <vector>

namespace easydrc::app {

class ProjectWorkspace;
bool startIpcServer(ProjectWorkspace& workspace, bool control, bool edit);

class ProjectWorkspace : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool odbExportBusy READ odbExportBusy NOTIFY odbExportBusyChanged)
    Q_PROPERTY(QVariantList documentViews READ documentViews NOTIFY documentViewsChanged)
    Q_PROPERTY(QString activeDocumentViewKey READ activeDocumentViewKey
                   NOTIFY activeDocumentViewChanged)
    Q_PROPERTY(QString activeDocumentViewKind READ activeDocumentViewKind
                   NOTIFY activeDocumentViewChanged)
    Q_PROPERTY(QString tileLayout READ tileLayout WRITE setTileLayout
                   NOTIFY tileLayoutChanged)
    Q_PROPERTY(int projectCount READ projectCount NOTIFY projectsChanged)
    Q_PROPERTY(WorkspaceTreeModel* projectsTree READ projectsTree CONSTANT)
    Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeProjectChanged)
    Q_PROPERTY(ProjectSession* currentSession READ currentSession NOTIFY activeProjectChanged)
    Q_PROPERTY(QString activePanel READ activePanel WRITE setActivePanel NOTIFY activePanelChanged)
    Q_PROPERTY(bool leftDockVisible READ leftDockVisible WRITE setLeftDockVisible NOTIFY leftDockVisibleChanged)
    Q_PROPERTY(bool outputVisible READ outputVisible WRITE setOutputVisible NOTIFY outputVisibleChanged)
    Q_PROPERTY(int outputTab READ outputTab NOTIFY outputTabChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logTextChanged)

public:
    enum OutputTab { LogTab = 0, ResultsTab = 1, ExternalTab = 2 };
    Q_ENUM(OutputTab)

    explicit ProjectWorkspace(QObject* parent = nullptr);

    QVariantList documentViews() const;
    QString activeDocumentViewKey() const;
    QString activeDocumentViewKind() const;
    QString tileLayout() const { return tileLayout_; }
    int activeIndex() const { return activeIndex_; }
    ProjectSession* currentSession();
    int projectCount() const { return static_cast<int>(projects_.size()); }
    WorkspaceTreeModel* projectsTree() { return &projectsTree_; }
    Q_INVOKABLE ProjectSession* sessionAt(int index) const;
    QString activePanel() const { return activePanel_; }
    void setActivePanel(const QString& panel);
    bool leftDockVisible() const { return leftDockVisible_; }
    void setLeftDockVisible(bool visible);
    bool outputVisible() const { return outputVisible_; }
    int outputTab() const { return outputTab_; }
    void setOutputVisible(bool visible);
    QString logText() const { return logEntries_.join(QLatin1Char('\n')); }

    QString openProject(const QString& sourcePath, const QString& stepName = {},
                        const QString& preferredLayer = {});
    bool odbExportBusy() const { return odbExportBusy_; }
    Q_INVOKABLE QVariantList gerberLayers();
    Q_INVOKABLE void exportGerber(ProjectSession*, const QString& step, const QString& revision,
                                  const QUrl& folder, const QVariantList& selected, bool fabrication = false);
    Q_INVOKABLE bool exportOdb(ProjectSession* session, const QUrl& target);
    Q_INVOKABLE QString openProjectUrl(const QUrl& url);
    Q_INVOKABLE void showOutput(int tab);
    Q_INVOKABLE void activateProject(int index);
    Q_INVOKABLE bool activateDocumentView(const QString& viewKey);
    Q_INVOKABLE bool closeDocumentView(const QString& viewKey);
    Q_INVOKABLE bool openDocument2DView(int projectIndex);
    void setTileLayout(const QString& layout);
    Q_INVOKABLE void closeProject(int index);
    Q_INVOKABLE void closeActiveProject() { closeProject(activeIndex_); }
    void setBoardModelPersistenceEnabled(bool enabled);
    void setBoardModelManifestRootForTests(const QString& rootDirectory);

Q_SIGNALS:
    void odbExportBusyChanged();
    void projectsChanged();
    void documentViewsChanged();
    void activeDocumentViewChanged();
    void documentViewFocusRequested();
    void tileLayoutChanged();
    void activeProjectChanged();
    void activePanelChanged();
    void leftDockVisibleChanged();
    void outputVisibleChanged();
    void outputTabChanged();
    void logTextChanged();

private:
    bool odbExportBusy_ = false;
    struct Entry;
    struct DocumentView;

    void setOutputTab(int tab);
    void refreshDocumentViews();
    void reconcileDocumentViews();
    void setActiveDocumentViewKey(const QString& viewKey);
    bool synchronizeActiveDocumentModel(const QString& viewKey);
    void bumpFocusEpoch();
    QString preferredViewKey(int projectIndex) const;
    QString viewKeyFor(const Entry& entry, const QString& kind,
                       const QString& modelKey = {}) const;
    static QString viewKeyForProject(quint64 projectId, const QString& kind,
                                     const QString& modelKey = {});
    bool ensureDocument2DView(Entry& entry);
    bool ensureDocument3DView(Entry& entry, const QString& modelKey);
    void appendLog(const QString& level, const QString& message);
    void dfmLog(const QString& text) { appendLog("DFM", text); Q_EMIT logTextChanged(); }
    void connectSession(ProjectSession* session);
    struct DocumentView {
        QString kind = QStringLiteral("2d");
        QString modelKey;
    };
    struct Entry {
        quint64 id = 0;
        QString canonicalPath;
        std::unique_ptr<ProjectSession> session;
        QVector<DocumentView> views;
        QString focusedViewKey;
    };

    std::vector<Entry> projects_;
    ProjectSession emptySession_{this};
    WorkspaceTreeModel projectsTree_{this};
    int activeIndex_ = -1;
    QString activePanel_ = QStringLiteral("工程");
    bool leftDockVisible_ = true;
    bool outputVisible_ = false;
    bool boardModelPersistenceEnabled_ = true;
    QString boardModelManifestRoot_;
    int outputTab_ = LogTab;
    QStringList logEntries_;
    QString activeDocumentViewKey_;
    QStringList documentViewSignature_;
    QString tileLayout_ = QStringLiteral("auto");
    quint64 nextProjectId_ = 0;
    quint64 focusEpoch_ = 0;
    bool refreshingDocumentViews_ = false;
};

} // namespace easydrc::app

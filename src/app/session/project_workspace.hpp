#pragma once

#include "project_session.hpp"
#include "workspace_tree_model.hpp"

#include <QUrl>
#include <QVariantList>
#include <memory>
#include <vector>

namespace easydrc::app {

class ProjectWorkspace : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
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
    enum OutputTab { LogTab = 0, ResultsTab = 1 };
    Q_ENUM(OutputTab)

    explicit ProjectWorkspace(QObject* parent = nullptr);

    QVariantList projects() const;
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
    Q_INVOKABLE QString openProjectUrl(const QUrl& url);
    Q_INVOKABLE void showOutput(int tab);
    Q_INVOKABLE void activateProject(int index);
    Q_INVOKABLE void closeProject(int index);
    Q_INVOKABLE void closeActiveProject() { closeProject(activeIndex_); }

Q_SIGNALS:
    void projectsChanged();
    void activeProjectChanged();
    void activePanelChanged();
    void leftDockVisibleChanged();
    void outputVisibleChanged();
    void outputTabChanged();
    void logTextChanged();

private:
    void setOutputTab(int tab);
    void appendLog(const QString& level, const QString& message);
    void dfmLog(const QString& text) { appendLog("DFM", text); Q_EMIT logTextChanged(); }
    void connectSession(ProjectSession* session);
    struct Entry {
        QString canonicalPath;
        std::unique_ptr<ProjectSession> session;
    };

    std::vector<Entry> projects_;
    ProjectSession emptySession_{this};
    WorkspaceTreeModel projectsTree_{this};
    int activeIndex_ = -1;
    QString activePanel_ = QStringLiteral("工程");
    bool leftDockVisible_ = true;
    bool outputVisible_ = false;
    int outputTab_ = LogTab;
    QStringList logEntries_;
};

} // namespace easydrc::app

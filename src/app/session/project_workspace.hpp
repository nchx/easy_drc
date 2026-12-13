#pragma once

#include "project_session.hpp"

#include <QUrl>
#include <QVariantList>
#include <memory>
#include <vector>

namespace easydrc::app {

class ProjectWorkspace : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
    Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeProjectChanged)
    Q_PROPERTY(ProjectSession* currentSession READ currentSession NOTIFY activeProjectChanged)
    Q_PROPERTY(QString activePanel READ activePanel WRITE setActivePanel NOTIFY activePanelChanged)
    Q_PROPERTY(bool leftDockVisible READ leftDockVisible WRITE setLeftDockVisible NOTIFY leftDockVisibleChanged)
    Q_PROPERTY(bool logVisible READ logVisible WRITE setLogVisible NOTIFY logVisibleChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logTextChanged)

public:
    explicit ProjectWorkspace(QObject* parent = nullptr) : QObject(parent) {}

    QVariantList projects() const;
    int activeIndex() const { return activeIndex_; }
    ProjectSession* currentSession();
    int projectCount() const { return static_cast<int>(projects_.size()); }
    ProjectSession* sessionAt(int index) const;
    int indexOf(const ProjectSession* session) const;
    QString activePanel() const { return activePanel_; }
    void setActivePanel(const QString& panel);
    bool leftDockVisible() const { return leftDockVisible_; }
    void setLeftDockVisible(bool visible);
    bool logVisible() const { return logVisible_; }
    void setLogVisible(bool visible);
    QString logText() const { return logEntries_.join(QLatin1Char('\n')); }
    void setUnit(const QString& unit);
    void dfmLog(const QString& text) { appendLog("DFM", text); Q_EMIT logTextChanged(); }

    QString openProject(const QString& sourcePath, const QString& stepName = {},
                        const QString& preferredLayer = {});
    Q_INVOKABLE QString openProjectUrl(const QUrl& url);
    Q_INVOKABLE void activateProject(int index);
    Q_INVOKABLE void closeProject(int index);

Q_SIGNALS:
    void projectsChanged();
    void activeProjectChanged();
    void activePanelChanged();
    void leftDockVisibleChanged();
    void logVisibleChanged();
    void logTextChanged();

private:
    void appendLog(const QString& level, const QString& message);
    struct Entry {
        QString canonicalPath;
        std::unique_ptr<ProjectSession> session;
    };

    std::vector<Entry> projects_;
    ProjectSession emptySession_{this};
    int activeIndex_ = -1;
    QString activePanel_ = QStringLiteral("工程");
    bool leftDockVisible_ = true;
    bool logVisible_ = false;
    QStringList logEntries_;
};

} // namespace easydrc::app

#include "project_workspace.hpp"

#include <QFileInfo>
#include <QDateTime>
#include <QVariantMap>
#include <algorithm>

namespace easydrc::app {

void ProjectWorkspace::appendLog(const QString& level, const QString& message) {
    constexpr int maxEntries = 1000;
    if (logEntries_.size() >= maxEntries)
        logEntries_.removeFirst();
    logEntries_.append(QStringLiteral("[%1] [%2] %3").arg(
        QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")), level, message));
}

QVariantList ProjectWorkspace::projects() const {
    QVariantList tabs;
    for (const auto& entry : projects_) {
        tabs.append(QVariantMap{
            {QStringLiteral("title"), entry.session->documentTitle()},
            {QStringLiteral("path"), entry.session->sourcePath()},
        });
    }
    return tabs;
}

ProjectSession* ProjectWorkspace::currentSession() {
    return activeIndex_ < 0 ? &emptySession_ : sessionAt(activeIndex_);
}

ProjectSession* ProjectWorkspace::sessionAt(int index) const {
    return index >= 0 && index < projectCount() ? projects_[index].session.get() : nullptr;
}

int ProjectWorkspace::indexOf(const ProjectSession* session) const {
    const auto found = std::find_if(projects_.begin(), projects_.end(), [session](const Entry& entry) {
        return entry.session.get() == session;
    });
    return found == projects_.end() ? -1 : static_cast<int>(found - projects_.begin());
}

void ProjectWorkspace::setActivePanel(const QString& panel) {
    if (activePanel_ == panel || (panel != QStringLiteral("工程") && panel != QStringLiteral("图层")))
        return;
    activePanel_ = panel;
    Q_EMIT activePanelChanged();
}

void ProjectWorkspace::setLeftDockVisible(bool visible) {
    if (leftDockVisible_ == visible)
        return;
    leftDockVisible_ = visible;
    Q_EMIT leftDockVisibleChanged();
}

void ProjectWorkspace::setLogVisible(bool visible) {
    if (logVisible_ == visible)
        return;
    logVisible_ = visible;
    Q_EMIT logVisibleChanged();
}

void ProjectWorkspace::setUnit(const QString& unit) {
    emptySession_.setUnit(unit);
    for (const auto& entry : projects_)
        entry.session->setUnit(emptySession_.unit());
}

QString ProjectWorkspace::openProject(const QString& sourcePath, const QString& stepName,
                                      const QString& preferredLayer) {
    const QString canonicalPath = QFileInfo(sourcePath).canonicalFilePath();
    const auto existing = std::find_if(projects_.begin(), projects_.end(), [&](const Entry& entry) {
        return !canonicalPath.isEmpty() && entry.canonicalPath == canonicalPath;
    });
    if (existing != projects_.end()) {
        activateProject(static_cast<int>(existing - projects_.begin()));
        return {};
    }

    auto session = std::make_unique<ProjectSession>(this);
    session->setUnit(emptySession_.unit());
    appendLog(QStringLiteral("信息"), QStringLiteral("开始导入 %1").arg(sourcePath));
    QStringList diagnostics;
    const QString error = session->openProject(sourcePath, stepName, preferredLayer, diagnostics);
    for (const auto& diagnostic : diagnostics)
        appendLog(QStringLiteral("警告"), diagnostic);
    if (!error.isEmpty()) {
        appendLog(QStringLiteral("错误"), error);
        Q_EMIT logTextChanged();
        return error;
    }

    appendLog(QStringLiteral("信息"), QStringLiteral("%1 · %2").arg(session->jobName(), session->statusSummary()));
    Q_EMIT logTextChanged();

    projects_.push_back({canonicalPath, std::move(session)});
    activeIndex_ = static_cast<int>(projects_.size()) - 1;
    Q_EMIT activeProjectChanged();
    Q_EMIT projectsChanged();
    return {};
}

QString ProjectWorkspace::openProjectUrl(const QUrl& url) {
    if (!url.isLocalFile()) {
        const auto error = QStringLiteral("请选择本地 ODB++ 目录或归档文件。");
        appendLog(QStringLiteral("错误"), error);
        Q_EMIT logTextChanged();
        return error;
    }
    return openProject(url.toLocalFile());
}

void ProjectWorkspace::activateProject(int index) {
    if (index < 0 || index >= static_cast<int>(projects_.size()) || index == activeIndex_)
        return;

    activeIndex_ = index;
    Q_EMIT activeProjectChanged();
}

void ProjectWorkspace::closeProject(int index) {
    if (index < 0 || index >= static_cast<int>(projects_.size()))
        return;

    // 让 QML 切换会话后再销毁关闭的会话。
    auto closed = std::move(projects_[index].session);
    closed->closeDocument();
    projects_.erase(projects_.begin() + index);
    if (index == activeIndex_) {
        activeIndex_ = std::min(index, static_cast<int>(projects_.size()) - 1);
        Q_EMIT activeProjectChanged();
    } else if (index < activeIndex_) {
        --activeIndex_;
        Q_EMIT activeProjectChanged();
    }
    Q_EMIT projectsChanged();
}

} // namespace easydrc::app

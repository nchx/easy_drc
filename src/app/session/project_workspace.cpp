#include "project_workspace.hpp"

#include "dfm/files.hpp"

#include <QFileInfo>
#include <QDateTime>
#include <QPointer>
#include <QVariantMap>
#include <algorithm>

namespace easydrc::app {

ProjectWorkspace::ProjectWorkspace(QObject* parent) : QObject(parent) {
    connect(this, &ProjectWorkspace::projectsChanged,
            &projectsTree_, &WorkspaceTreeModel::refresh);
    connect(this, &ProjectWorkspace::activeProjectChanged,
            &projectsTree_, &WorkspaceTreeModel::refresh);
    projectsTree_.refresh();
}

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

void ProjectWorkspace::setOutputVisible(bool visible) {
    if (outputVisible_ == visible)
        return;
    outputVisible_ = visible;
    Q_EMIT outputVisibleChanged();
}

void ProjectWorkspace::setOutputTab(int tab) {
    tab = tab == ResultsTab ? ResultsTab : LogTab;
    if (outputTab_ == tab)
        return;
    outputTab_ = tab;
    Q_EMIT outputTabChanged();
}

void ProjectWorkspace::showOutput(int tab) {
    setOutputTab(tab);
    setOutputVisible(true);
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

    auto* opened = session.get();
    connectSession(opened);
    projects_.push_back({canonicalPath, std::move(session)});
    activeIndex_ = static_cast<int>(projects_.size()) - 1;
    Q_EMIT activeProjectChanged();
    Q_EMIT projectsChanged();
    return {};
}

void ProjectWorkspace::connectSession(ProjectSession* session) {
    const QPointer<ProjectSession> guard(session);
    connect(session, &ProjectSession::dfmFinished, this, [this, guard] {
        auto* session = guard.data();
        if (!session)
            return;
        const auto& history = session->dfmController().history();
        if (history.empty())
            return;
        const auto& record = *history.back();
        QStringList lines{session->documentTitle() +
                          QStringLiteral(" · #%1 · %2 · %3 ms")
                              .arg(record.run)
                              .arg(qs(record.state))
                              .arg(record.ended - record.started)};
        for (const auto& diagnostic : record.diagnostics)
            lines << qs(diagnostic.entry + " " + diagnostic.field + " " + diagnostic.step + " " +
                         diagnostic.layer + " " + diagnostic.message + " " + diagnostic.source.source.file);
        for (const auto& stat : record.stats)
            lines << QStringLiteral("%1 / %2 · %3 · %4 → %5 · %6 ms")
                         .arg(qs(stat.step), qs(stat.layer), qs(stat.op))
                         .arg(stat.input)
                         .arg(stat.output)
                         .arg(stat.ms, 0, 'f', 2);
        dfmLog(lines.join(QLatin1Char('\n')));
        if (session == currentSession() && record.complete)
            showOutput(ResultsTab);
    });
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

    // 先释放文档资源，再移除标签并通知 QML 切换活动会话。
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
    if (projects_.empty())
        setOutputVisible(false);
}

} // namespace easydrc::app

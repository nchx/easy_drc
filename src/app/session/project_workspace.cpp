#include "project_workspace.hpp"

#include "board3d/board_model_controller.hpp"
#include "dfm/files.hpp"

#include "io/odb_source.hpp"

#include <QDir>
#include <QFutureWatcher>
#include <QSaveFile>
#include <QtConcurrentRun>
#include <QFileInfo>
#include <QDateTime>
#include <QPointer>
#include <QVariantMap>
#include <algorithm>

namespace easydrc::app {

ProjectWorkspace::ProjectWorkspace(QObject* parent) : QObject(parent) {
    emptySession_.setWorkspaceActive(false);
    connect(this, &ProjectWorkspace::projectsChanged,
            &projectsTree_, &WorkspaceTreeModel::refresh);
    connect(this, &ProjectWorkspace::activeProjectChanged,
            &projectsTree_, &WorkspaceTreeModel::refresh);
    connect(this, &ProjectWorkspace::projectsChanged,
            this, &ProjectWorkspace::refreshDocumentViews);
    connect(this, &ProjectWorkspace::activeProjectChanged,
            this, &ProjectWorkspace::refreshDocumentViews);
    projectsTree_.refresh();
}

void ProjectWorkspace::appendLog(const QString& level, const QString& message) {
    constexpr int maxEntries = 1000;
    if (logEntries_.size() >= maxEntries)
        logEntries_.removeFirst();
    logEntries_.append(QStringLiteral("[%1] [%2] %3").arg(
        QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")), level, message));
}

bool ProjectWorkspace::exportOdb(ProjectSession* session, const QUrl& target) {
    const auto report = [this](const QString& error) {
        appendLog(QStringLiteral("错误"), error);
        Q_EMIT logTextChanged();
        showOutput(LogTab);
        return false;
    };
    if (odbExportBusy_ || !session || session != currentSession() || !session->hasProject())
        return report(QStringLiteral("当前工程已切换或正在导出，请稍后重试。"));
    const auto path = target.toLocalFile();
    if (!target.isLocalFile() || !path.endsWith(QStringLiteral(".tgz"), Qt::CaseInsensitive))
        return report(QStringLiteral("请选择扩展名为 .tgz 的本地文件。"));

    const QFileInfo output(path);
    const auto parent = output.dir().canonicalPath();
    if (parent.isEmpty() || output.isSymLink() || output.isDir())
        return report(QStringLiteral("无效的导出路径：%1").arg(path));
    const auto canonical = QDir(parent).filePath(output.fileName());
    for (int i = 0; i < projectCount(); ++i) {
        const QFileInfo input(sessionAt(i)->sourcePath());
        const auto source = input.canonicalFilePath();
        if (!source.isEmpty() && (input == output ||
            (input.isDir() && canonical.startsWith(source + '/', Qt::CaseInsensitive))))
            return report(QStringLiteral("请在源工程目录外另存，不能覆盖已打开的 ODB++ 源文件。"));
    }

    auto snapshot = session->odbExportSnapshot();
    if (snapshot.files().empty())
        return report(QStringLiteral("工程已修改或缺少源文件，无法安全导出原始 ODB++。"));

    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, path, report] {
        const auto error = watcher->result();
        watcher->deleteLater();
        odbExportBusy_ = false;
        Q_EMIT odbExportBusyChanged();
        if (!error.isEmpty()) {
            report(QStringLiteral("ODB++ 导出失败：%1 · %2").arg(path, error));
            return;
        }
        appendLog(QStringLiteral("信息"), QStringLiteral("ODB++ 导出完成：%1").arg(path));
        Q_EMIT logTextChanged();
        showOutput(LogTab);
    });
    odbExportBusy_ = true;
    Q_EMIT odbExportBusyChanged();
    appendLog(QStringLiteral("信息"), QStringLiteral("正在导出 %1 到 %2").arg(session->jobName(), path));
    Q_EMIT logTextChanged();
    watcher->setFuture(QtConcurrent::run([snapshot = std::move(snapshot), path]() -> QString {
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            return file.errorString();
        try {
            io::write_odb_tgz(snapshot, [&file](const void* block, size_t size) {
                const auto count = static_cast<qint64>(size);
                return file.write(static_cast<const char*>(block), count) == count;
            });
        } catch (const std::exception& error) {
            return file.error() == QFileDevice::NoError
                ? QString::fromUtf8(error.what()) : file.errorString();
        }
        return file.commit() ? QString() : file.errorString();
    }));
    return true;
}

QVariantList ProjectWorkspace::documentViews() const {
    QVariantList views;
    for (int projectIndex = 0; projectIndex < projectCount(); ++projectIndex) {
        const auto& entry = projects_.at(projectIndex);
        auto* session = entry.session.get();
        if (!session || !session->hasProject())
            continue;

        const QString projectTitle = session->jobName();
        const QVariant sessionValue = QVariant::fromValue(session);
        for (const auto& documentView : entry.views) {
            if (documentView.kind == QStringLiteral("2d")) {
                views.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("2d")},
                    {QStringLiteral("title"), projectTitle + QStringLiteral(" · 2D")},
                    {QStringLiteral("toolTip"),
                     session->sourcePath() + QStringLiteral("\n") +
                         session->stepName() + QStringLiteral(" · 2D 视图")},
                    {QStringLiteral("path"), session->sourcePath()},
                    {QStringLiteral("projectIndex"), projectIndex},
                    {QStringLiteral("modelKey"), QString()},
                    {QStringLiteral("stepName"), session->stepName()},
                    {QStringLiteral("state"), QStringLiteral("ready")},
                    {QStringLiteral("viewKey"),
                     viewKeyForProject(entry.id, QStringLiteral("2d"))},
                    {QStringLiteral("session"), sessionValue},
                    {QStringLiteral("closeable"), true},
                });
                continue;
            }

            auto* models = session->boardModels();
            if (!models || documentView.modelKey.isEmpty())
                continue;

            const auto model = models->snapshot(documentView.modelKey);
            if (model.key.isEmpty() || !model.meshReady)
                continue;

            views.append(QVariantMap{
                {QStringLiteral("kind"), QStringLiteral("3d")},
                {QStringLiteral("title"),
                 projectTitle + QStringLiteral(" · 3D · ") + model.stepName},
                {QStringLiteral("toolTip"),
                 session->sourcePath() + QStringLiteral("\n") +
                     model.stepName + QStringLiteral(" · 3D 模型")},
                {QStringLiteral("path"), session->sourcePath()},
                {QStringLiteral("projectIndex"), projectIndex},
                {QStringLiteral("modelKey"), model.key},
                {QStringLiteral("stepName"), model.stepName},
                {QStringLiteral("state"), model.state},
                {QStringLiteral("viewKey"),
                     viewKeyForProject(entry.id, QStringLiteral("3d"), model.key)},
                {QStringLiteral("session"), sessionValue},
                {QStringLiteral("closeable"), true},
            });
        }
    }
    return views;
}

QString ProjectWorkspace::activeDocumentViewKey() const {
    return activeDocumentViewKey_;
}

QString ProjectWorkspace::activeDocumentViewKind() const {
    for (const auto& value : documentViews()) {
        const auto view = value.toMap();
        if (view.value(QStringLiteral("viewKey")).toString() ==
            activeDocumentViewKey_) {
            return view.value(QStringLiteral("kind")).toString();
        }
    }
    return {};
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

void ProjectWorkspace::setTileLayout(const QString& layout) {
    const QString normalized = layout.toLower();
    if (normalized != QStringLiteral("auto") &&
        normalized != QStringLiteral("horizontal") &&
        normalized != QStringLiteral("vertical")) {
        return;
    }
    if (tileLayout_ == normalized)
        return;
    tileLayout_ = normalized;
    Q_EMIT tileLayoutChanged();
}

QString ProjectWorkspace::openProject(const QString& sourcePath, const QString& stepName,
                                      const QString& preferredLayer) {
    const QString canonicalPath = QFileInfo(sourcePath).canonicalFilePath();
    const auto existing = std::find_if(projects_.begin(), projects_.end(), [&](const Entry& entry) {
        return !canonicalPath.isEmpty() && entry.canonicalPath == canonicalPath;
    });
    if (existing != projects_.end()) {
        const int index = static_cast<int>(existing - projects_.begin());
        activateProject(index);
        return {};
    }

    auto session = std::make_unique<ProjectSession>(this);
    session->setBoardModelPersistenceEnabled(boardModelPersistenceEnabled_);
    if (!boardModelManifestRoot_.isEmpty())
        session->setBoardModelManifestRootForTests(boardModelManifestRoot_);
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
    for (auto& project : projects_)
        project.session->setWorkspaceActive(false);
    Entry entry;
    entry.id = nextProjectId_++;
    entry.canonicalPath = canonicalPath;
    entry.session = std::move(session);
    entry.focusedViewKey = viewKeyForProject(entry.id, QStringLiteral("2d"));
    entry.views.push_back({QStringLiteral("2d"), {}});
    projects_.push_back(std::move(entry));
    activeIndex_ = static_cast<int>(projects_.size()) - 1;
    opened->setWorkspaceActive(true);
    setActiveDocumentViewKey(
        viewKeyForProject(projects_.back().id, QStringLiteral("2d")));
    Q_EMIT projectsChanged();
    Q_EMIT activeProjectChanged();
    return {};
}

void ProjectWorkspace::connectSession(ProjectSession* session) {
    const QPointer<ProjectSession> guard(session);
    session->setBoard3DFocusEpochProvider([this] { return focusEpoch_; });
    connect(session, &ProjectSession::stepChanged, this, [this, guard] {
        if (guard && guard.data() == currentSession())
            bumpFocusEpoch();
    });
    connect(session, &ProjectSession::board3DLog, this,
            [this](const QString& level, const QString& message) {
                appendLog(QStringLiteral("板体/%1").arg(level), message);
                Q_EMIT logTextChanged();
            });
    connect(session, &ProjectSession::board3DChanged,
            this, [this] {
                refreshDocumentViews();
            });
    if (auto* models = session->boardModels()) {
        connect(models, &BoardModelController::modelPresented, this,
                [this, guard](const QString& key, bool focusAllowed) {
                    auto* targetSession = guard.data();
                    if (!targetSession)
                        return;
                    const auto found = std::find_if(
                        projects_.begin(), projects_.end(),
                        [targetSession](const Entry& entry) {
                            return entry.session.get() == targetSession;
                        });
                    if (found == projects_.end())
                        return;
                    Entry& entry = *found;
                    const bool added =
                        ensureDocument3DView(entry, key);
                    (void)targetSession->board3DPresentation(key);
                    const QString viewKey =
                        viewKeyFor(entry, QStringLiteral("3d"), key);
                    if (added)
                        refreshDocumentViews();
                    if (focusAllowed)
                        activateDocumentView(viewKey);
                });
    }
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
    if (index < 0 || index >= static_cast<int>(projects_.size()))
        return;

    Entry& target = projects_.at(index);
    const bool projectChanged = index != activeIndex_;
    if (projectChanged) {
        if (auto* current = sessionAt(activeIndex_))
            current->setWorkspaceActive(false);
        activeIndex_ = index;
        if (auto* current = sessionAt(activeIndex_))
            current->setWorkspaceActive(true);
        bumpFocusEpoch();
    }
    const QString preferred = preferredViewKey(index);
    const bool viewChanged = activeDocumentViewKey_ != preferred;
    if (viewChanged)
        target.focusedViewKey = preferred;
    setActiveDocumentViewKey(preferred);
    (void)synchronizeActiveDocumentModel(preferred);
    if (projectChanged)
        Q_EMIT activeProjectChanged();
    if (projectChanged || viewChanged) {
        refreshDocumentViews();
    }
}

bool ProjectWorkspace::activateDocumentView(const QString& viewKey) {
    const auto views = documentViews();
    for (const auto& value : views) {
        const auto view = value.toMap();
        if (view.value(QStringLiteral("viewKey")).toString() != viewKey)
            continue;
        const int projectIndex =
            view.value(QStringLiteral("projectIndex"), -1).toInt();
        if (projectIndex < 0 ||
            projectIndex >= static_cast<int>(projects_.size()))
            return false;
        const bool projectChanged = projectIndex != activeIndex_;
        if (projectChanged) {
            if (auto* current = sessionAt(activeIndex_))
                current->setWorkspaceActive(false);
            activeIndex_ = projectIndex;
            if (auto* current = sessionAt(activeIndex_))
                current->setWorkspaceActive(true);
        }
        projects_[projectIndex].focusedViewKey = viewKey;
        const bool viewChanged = activeDocumentViewKey_ != viewKey;
        setActiveDocumentViewKey(viewKey);
        (void)synchronizeActiveDocumentModel(viewKey);
        if (projectChanged)
            Q_EMIT activeProjectChanged();
        Q_EMIT documentViewFocusRequested();
        return true;
    }
    return false;
}

bool ProjectWorkspace::closeDocumentView(const QString& viewKey) {
    for (auto& entry : projects_) {
        for (int index = 0; index < entry.views.size(); ++index) {
            const auto& view = entry.views.at(index);
            if (viewKeyFor(entry, view.kind, view.modelKey) != viewKey)
                continue;
            const bool activeRemoved = activeDocumentViewKey_ == viewKey;
            entry.views.removeAt(index);
            if (entry.focusedViewKey == viewKey)
                entry.focusedViewKey.clear();
            if (activeRemoved) {
                const QString fallback = preferredViewKey(activeIndex_);
                setActiveDocumentViewKey(fallback);
                (void)synchronizeActiveDocumentModel(fallback);
            }
            refreshDocumentViews();
            Q_EMIT documentViewFocusRequested();
            return true;
        }
    }
    return false;
}

bool ProjectWorkspace::openDocument2DView(int projectIndex) {
    if (projectIndex < 0 || projectIndex >= projectCount())
        return false;
    Entry& entry = projects_.at(projectIndex);
    const bool added = ensureDocument2DView(entry);
    const QString key = viewKeyFor(entry, QStringLiteral("2d"));
    if (added)
        refreshDocumentViews();
    return activateDocumentView(key);
}

void ProjectWorkspace::closeProject(int index) {
    if (index < 0 || index >= static_cast<int>(projects_.size()))
        return;

    const int previousActiveIndex = activeIndex_;
    const bool closedActiveProject = index == previousActiveIndex;
    // 先释放文档资源，再移除标签并通知 QML 切换活动会话。
    auto closed = std::move(projects_[index].session);
    closed->setWorkspaceActive(false);
    closed->closeDocument();
    projects_.erase(projects_.begin() + index);
    const bool activeProjectWasAffected = index <= activeIndex_;
    if (index == activeIndex_) {
        activeIndex_ = std::min(index, static_cast<int>(projects_.size()) - 1);
    } else if (index < activeIndex_) {
        --activeIndex_;
    }
    for (int current = 0; current < projectCount(); ++current)
        projects_[current].session->setWorkspaceActive(current == activeIndex_);
    if (closedActiveProject) {
        const QString preferred =
            projects_.empty() ? QString{} : preferredViewKey(activeIndex_);
        setActiveDocumentViewKey(preferred);
        (void)synchronizeActiveDocumentModel(preferred);
    }
    Q_EMIT projectsChanged();
    if (activeProjectWasAffected || projects_.empty())
        Q_EMIT activeProjectChanged();
    if (projects_.empty())
        setOutputVisible(false);
}

void ProjectWorkspace::setBoardModelPersistenceEnabled(bool enabled) {
    boardModelPersistenceEnabled_ = enabled;
    for (auto& entry : projects_)
        entry.session->setBoardModelPersistenceEnabled(enabled);
}

void ProjectWorkspace::setBoardModelManifestRootForTests(const QString& rootDirectory) {
    boardModelManifestRoot_ = rootDirectory;
    for (auto& entry : projects_)
        entry.session->setBoardModelManifestRootForTests(rootDirectory);
}

void ProjectWorkspace::refreshDocumentViews() {
    if (refreshingDocumentViews_)
        return;
    refreshingDocumentViews_ = true;
    reconcileDocumentViews();
    const auto views = documentViews();
    QStringList signature;
    for (const auto& value : views) {
        const auto view = value.toMap();
        const QStringList fields{
            view.value(QStringLiteral("viewKey")).toString(),
            view.value(QStringLiteral("kind")).toString(),
            view.value(QStringLiteral("title")).toString(),
            view.value(QStringLiteral("toolTip")).toString(),
            view.value(QStringLiteral("path")).toString(),
            QString::number(view.value(QStringLiteral("projectIndex")).toInt()),
            view.value(QStringLiteral("modelKey")).toString(),
            view.value(QStringLiteral("stepName")).toString(),
            view.value(QStringLiteral("state")).toString(),
        };
        signature.append(fields.join(QChar(0x1f)));
    }
    const bool viewsChanged = signature != documentViewSignature_;
    QString fallback = preferredViewKey(activeIndex_);
    bool activeIsValid = false;
    for (const auto& value : views) {
        const auto view = value.toMap();
        if (view.value(QStringLiteral("viewKey")).toString() ==
                activeDocumentViewKey_ &&
            view.value(QStringLiteral("projectIndex")).toInt() ==
                activeIndex_) {
            activeIsValid = true;
            break;
        }
    }
    if (!activeIsValid && fallback != activeDocumentViewKey_) {
        if (activeIndex_ >= 0 &&
            activeIndex_ < static_cast<int>(projects_.size())) {
            projects_[activeIndex_].focusedViewKey = fallback;
        }
        setActiveDocumentViewKey(fallback);
        (void)synchronizeActiveDocumentModel(fallback);
    }
    if (viewsChanged) {
        documentViewSignature_ = signature;
        Q_EMIT documentViewsChanged();
    }
    refreshingDocumentViews_ = false;
}

void ProjectWorkspace::reconcileDocumentViews() {
    for (auto& entry : projects_) {
        auto* models = entry.session ? entry.session->boardModels() : nullptr;
        for (int index = entry.views.size() - 1; index >= 0; --index) {
            auto& view = entry.views[index];
            if (view.kind != QStringLiteral("3d"))
                continue;
            const auto model =
                models ? models->snapshot(view.modelKey)
                       : BoardModelController::Snapshot{};
            if (model.key.isEmpty() || !model.meshReady) {
                const QString key = viewKeyFor(entry, view.kind, view.modelKey);
                if (entry.focusedViewKey == key)
                    entry.focusedViewKey.clear();
                entry.views.removeAt(index);
            }
        }
    }
}

void ProjectWorkspace::setActiveDocumentViewKey(const QString& viewKey) {
    if (activeDocumentViewKey_ == viewKey)
        return;
    activeDocumentViewKey_ = viewKey;
    bumpFocusEpoch();
    Q_EMIT activeDocumentViewChanged();
}

bool ProjectWorkspace::synchronizeActiveDocumentModel(const QString& viewKey) {
    if (viewKey.isEmpty())
        return true;
    for (auto& entry : projects_) {
        for (const auto& view : entry.views) {
            if (viewKeyFor(entry, view.kind, view.modelKey) != viewKey)
                continue;
            if (view.kind != QStringLiteral("3d"))
                return true;
            return entry.session &&
                   entry.session->activateBoardModelView(view.modelKey);
        }
    }
    return false;
}

void ProjectWorkspace::bumpFocusEpoch() {
    ++focusEpoch_;
}

QString ProjectWorkspace::preferredViewKey(int projectIndex) const {
    if (projectIndex < 0 ||
        projectIndex >= static_cast<int>(projects_.size()))
        return {};
    const auto& entry = projects_.at(projectIndex);
    const bool focusedExists = std::any_of(
        entry.views.cbegin(), entry.views.cend(), [&](const DocumentView& view) {
            return viewKeyFor(entry, view.kind, view.modelKey) ==
                   entry.focusedViewKey;
        });
    if (focusedExists)
        return entry.focusedViewKey;
    for (const auto& view : entry.views) {
        if (view.kind == QStringLiteral("2d"))
            return viewKeyFor(entry, view.kind);
    }
    return entry.views.isEmpty()
               ? QString{}
               : viewKeyFor(entry, entry.views.front().kind,
                            entry.views.front().modelKey);
}

QString ProjectWorkspace::viewKeyFor(const Entry& entry,
                                     const QString& kind,
                                     const QString& modelKey) const {
    return viewKeyForProject(entry.id, kind, modelKey);
}

QString ProjectWorkspace::viewKeyForProject(quint64 projectId,
                                            const QString& kind,
                                            const QString& modelKey) {
    QString key = QStringLiteral("p:%1:%2").arg(projectId).arg(kind);
    if (kind == QStringLiteral("3d") && !modelKey.isEmpty())
        key += QLatin1Char(':') + modelKey;
    return key;
}

bool ProjectWorkspace::ensureDocument2DView(Entry& entry) {
    const auto found = std::find_if(
        entry.views.begin(), entry.views.end(), [](const DocumentView& view) {
            return view.kind == QStringLiteral("2d");
        });
    if (found != entry.views.end())
        return false;
    DocumentView view;
    view.kind = QStringLiteral("2d");
    entry.views.prepend(std::move(view));
    return true;
}

bool ProjectWorkspace::ensureDocument3DView(Entry& entry,
                                            const QString& modelKey) {
    if (modelKey.isEmpty())
        return false;
    for (auto& view : entry.views) {
        if (view.kind == QStringLiteral("3d") && view.modelKey == modelKey)
            return false;
    }
    DocumentView view;
    view.kind = QStringLiteral("3d");
    view.modelKey = modelKey;
    entry.views.push_back(std::move(view));
    return true;
}

} // namespace easydrc::app

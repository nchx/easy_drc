#include "main_window.hpp"
#include "session/project_workspace.hpp"
#include "dfm/panel.hpp"
#include "dfm/files.hpp"
#include <QShortcut>

#include <QAction>
#include <QComboBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QQmlEngine>
#include <QQuickWidget>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace easydrc::app {

MainWindow::MainWindow(ProjectWorkspace& workspace, QQmlEngine& engine)
    : workspace_(workspace), engine_(engine) {
    setDockOptions(AnimatedDocks | AllowNestedDocks | AllowTabbedDocks);
    setStyleSheet(QStringLiteral(
        "QMainWindow, QDockWidget { background: #151f29; color: #e8eef2; }"
        "QDockWidget::title { background: #1a2330; padding: 6px 10px; }"
        "QMainWindow::separator { background: #263440; width: 5px; height: 5px; }"
        "QMainWindow::separator:hover { background: #57c9da; }"
        "QMenuBar, QMenu, QStatusBar { background: #1a2330; color: #e8eef2; }"
        "QMenuBar::item { padding: 5px 10px; }"
        "QMenu::item { padding: 5px 22px; }"
        "QMenuBar::item:selected, QMenu::item:selected { background: #2d3e54; }"
        "QMenu::item:disabled { color: #8796a1; }"
        "QStatusBar::item { border: none; }"
        "QStatusBar QLabel { color: #b9c7d1; }"
        "QMenuBar QToolButton, QMenuBar QComboBox {"
        "  background: #202e3d; color: #e8eef2; padding: 3px 8px; }"
        "QMenuBar QToolButton:disabled { color: #8796a1; }"
        "QTabBar::tab { background: #1a2330; color: #a3b1bb; padding: 5px 12px; }"
        "QTabBar::tab:selected { background: #2d3e54; color: #e8eef2; }"
        "QTabBar#documentTabs { background: #151f29; }"
        "QTabBar#documentTabs::tab { margin-right: 2px; border-top-left-radius: 4px;"
        "  border-top-right-radius: 4px; }"));

    auto* documentPane = new QWidget(this);
    auto* documentLayout = new QVBoxLayout(documentPane);
    documentLayout->setContentsMargins(0, 0, 0, 0);
    documentLayout->setSpacing(0);
    documentTabs_ = new QTabBar(documentPane);
    documentTabs_->setObjectName("documentTabs");
    documentTabs_->setDrawBase(false);
    documentTabs_->setExpanding(false);
    documentLayout->addWidget(documentTabs_);
    documents_ = new QMdiArea(documentPane);
    documents_->setObjectName("documentArea");
    documents_->setFrameShape(QFrame::NoFrame);
    documents_->setBackground(QColor("#0e141b"));
    documentLayout->addWidget(documents_, 1);
    setCentralWidget(documentPane);
    const QVariantMap properties{{QStringLiteral("workspace"), QVariant::fromValue(&workspace_)}};
    sidebar_ = quickView(QStringLiteral("panels/LeftDock.qml"), properties, this);
    sidebar_->setMinimumSize(236, 160);
    log_ = quickView(QStringLiteral("panels/LogPanel.qml"), properties, this);
    log_->setMinimumSize(200, 70);

    const auto addPanel = [&](const QString& name, const QString& title, Qt::DockWidgetArea area,
                              QQuickWidget* contents, auto read, auto write, auto changed) {
        auto* dock = new QDockWidget(title, this);
        dock->setObjectName(name);
        dock->setWidget(contents);
        addDockWidget(area, dock);
        if (!(workspace_.*read)()) dock->hide();
        connect(dock->toggleViewAction(), &QAction::toggled, &workspace_, write);
        connect(&workspace_, changed, dock, [this, dock, read] {
            const bool visible = (workspace_.*read)();
            dock->setVisible(visible);
            if (visible) dock->raise();
        });
        return dock;
    };
    using W = ProjectWorkspace;
    auto* left = addPanel("projectDock", QStringLiteral("工程 / 图层"), Qt::LeftDockWidgetArea, sidebar_,
                          &W::leftDockVisible, &W::setLeftDockVisible, &W::leftDockVisibleChanged);
    auto* log = addPanel("logDock", QStringLiteral("日志"), Qt::BottomDockWidgetArea, log_,
                         &W::logVisible, &W::setLogVisible, &W::logVisibleChanged);
    resizeDocks({left}, {268}, Qt::Horizontal);
    resizeDocks({log}, {184}, Qt::Vertical);
    logDock_ = log;
    results_ = new Results(this);
    addDockWidget(Qt::BottomDockWidgetArea, results_);
    tabifyDockWidget(log, results_);
    results_->hide();
    auto *escape = new QShortcut(Qt::Key_Escape, this);
    escape->setEnabled(false);
    connect(escape, &QShortcut::activated, this, [this] { workspace_.currentSession()->clearMarker(); });
    escape->setObjectName("clearDfmMarker");
    buildMenus(left->toggleViewAction(), log->toggleViewAction());

    statusText_ = new QLabel(this);
    zoomText_ = new QLabel(this);
    statusText_->setObjectName("documentStatus");
    zoomText_->setObjectName("documentZoom");
    statusText_->setContentsMargins(8, 0, 0, 0);
    zoomText_->setContentsMargins(8, 0, 8, 0);
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(statusText_, 1);
    statusBar()->addPermanentWidget(zoomText_);

    connect(&workspace_, &W::projectsChanged, this, &MainWindow::syncDocuments);
    connect(&workspace_, &W::activeProjectChanged, this, &MainWindow::syncActiveDocument);
    connect(documentTabs_, &QTabBar::currentChanged, this, [this](int index) {
        auto* session = documentTabs_->tabData(index).value<ProjectSession*>();
        if (session && !syncingDocuments_)
            workspace_.activateProject(workspace_.indexOf(session));
    });
    connect(documents_, &QMdiArea::subWindowActivated, this, [this](QMdiSubWindow* window) {
        if (window && !syncingDocuments_)
            workspace_.activateProject(workspace_.indexOf(windows_.key(window)));
    });
    syncDocuments();
}

QQuickWidget* MainWindow::quickView(const QString& file, const QVariantMap& properties, QWidget* parent) {
    auto* widget = new QQuickWidget(&engine_, parent);
    widget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    widget->setClearColor(QColor("#0e141b"));
    connect(widget, &QQuickWidget::statusChanged, widget, [widget](QQuickWidget::Status status) {
        if (status == QQuickWidget::Error)
            qWarning() << widget->source() << widget->errors();
    });
    widget->setInitialProperties(properties);
    widget->setSource(QUrl(QStringLiteral("qrc:/app/qml/") + file));
    return widget;
}

void MainWindow::buildMenus(QAction* projectDock, QAction* logDock) {
    auto* bar = menuBar();
    auto* file = bar->addMenu(QStringLiteral("文件"));
    auto* view = bar->addMenu(QStringLiteral("视图"));
    auto* help = bar->addMenu(QStringLiteral("帮助"));
    menus_ = {{"file", file}, {"view", view}, {"help", help}};

    auto* directory = file->addAction(QStringLiteral("打开 ODB++ 目录…"), this, [this] { openProject(true); });
    auto* archive = file->addAction(QStringLiteral("打开 ODB++ 归档…"), this, [this] { openProject(false); });
    archive->setShortcut(QKeySequence::Open);
    file->addSeparator();
    file->addAction(QStringLiteral("保存"))->setEnabled(false);
    file->addAction(QStringLiteral("另存为 ODB++"))->setEnabled(false);
    file->addSeparator();
    closeProject_ = file->addAction(QStringLiteral("关闭工程"), this, [this] {
        workspace_.closeProject(workspace_.activeIndex());
    });
    closeProject_->setObjectName("closeProject");
    closeProject_->setShortcut(QKeySequence::Close);

    view->addAction(projectDock);
    view->addAction(logDock);
    view->addAction(results_->toggleViewAction());
    view->addSeparator();
    view->addAction(QStringLiteral("平铺视图"), documents_, &QMdiArea::tileSubWindows);
    view->addAction(QStringLiteral("层叠视图"), documents_, &QMdiArea::cascadeSubWindows);
    view->addAction(QStringLiteral("切换到下一个视图"), documents_, &QMdiArea::activateNextSubWindow);
    help->addAction(QStringLiteral("关于 EasyDRC"), this, [this] {
        QMessageBox::about(this, QStringLiteral("关于 EasyDRC"),
                           QStringLiteral("EasyDRC · ODB++ 查看器"));
    });

    auto* controls = new QWidget(bar);
    auto* row = new QHBoxLayout(controls);
    row->setContentsMargins(0, 2, 8, 2);
    row->setSpacing(6);
    auto* add = new QToolButton(controls);
    add->setText(QStringLiteral("+"));
    add->setToolTip(QStringLiteral("打开工程"));
    auto* open = new QMenu(add);
    open->addAction(directory);
    open->addAction(archive);
    add->setMenu(open);
    add->setPopupMode(QToolButton::InstantPopup);
    row->addWidget(add);

    unit_ = new QComboBox(controls);
    unit_->setObjectName("displayUnit");
    unit_->setToolTip(QStringLiteral("显示单位"));
    unit_->addItems({QStringLiteral("mm"), QStringLiteral("mil"), QStringLiteral("inch")});
    row->addWidget(unit_);
    connect(unit_, &QComboBox::currentTextChanged, this, [this](const QString& unit) {
        workspace_.setUnit(unit);
        updateStatus();
    });

    ruleGroup_ = new QToolButton(controls);
    auto* rules = new QMenu(ruleGroup_);
    connect(rules, &QMenu::aboutToShow, this, [this, rules] {
        rules->clear();
        auto &c = workspace_.currentSession()->dfmController();
        for (size_t i = 0; i < c.groups().size(); ++i) {
            auto a = rules->addAction(qs(c.groups()[i]->name), this, [this, i] {
                auto s = workspace_.currentSession();
                s->clearMarker();
                s->dfmController().select(i);
                results_->bind(s);
            });
            a->setCheckable(true);
            a->setChecked(c.groups()[i].get() == &c.group());
        }
    });
    ruleGroup_->setMenu(rules);
    ruleGroup_->setPopupMode(QToolButton::InstantPopup);
    row->addWidget(ruleGroup_);
    execute_ = new QToolButton(controls);
    execute_->setObjectName("executeDfm");
    manage_ = new QToolButton(controls);
    manage_->setObjectName("manageDfm");
    manage_->setText("规则管理器");
    manage_->setToolTip("配置当前工程的 DFM 规则组、检查范围和阈值");
    row->addWidget(execute_);
    row->addWidget(manage_);
    connect(manage_, &QToolButton::clicked, this, [this] {
        manage(this, workspace_.currentSession());
        results_->bind(workspace_.currentSession());
    });
    connect(execute_, &QToolButton::clicked, this, [this] {
        auto s = workspace_.currentSession();
        auto &c = s->dfmController();
        if (c.busy()) {
            c.cancel();
            updateStatus();
            return;
        }
        s->clearMarker();
        workspace_.setLogVisible(true);
        logDock_->show();
        logDock_->raise();
        workspace_.dfmLog(s->documentTitle() + " · " + c.title() + " · 按 Step 定义检查，不展开拼板");
        c.start();
    });
    bar->setCornerWidget(controls);
}

void MainWindow::openProject(bool directory) {
    const QString path = directory
        ? QFileDialog::getExistingDirectory(this, QStringLiteral("打开 ODB++ 目录"))
        : QFileDialog::getOpenFileName(this, QStringLiteral("打开 ODB++ 归档"), {},
              QStringLiteral("ODB++ 归档 (*.tgz *.tar.gz *.tar *.zip *.gz *.gzip *.Z *.z);;所有文件 (*)"));
    if (!path.isEmpty() && !workspace_.openProject(path).isEmpty())
        workspace_.setLogVisible(true);
}

void MainWindow::syncDocuments() {
    const QScopedValueRollback syncing(syncingDocuments_, true);
    bool changed = false;
    for (int tab = documentTabs_->count() - 1; tab >= 0; --tab) {
        auto* session = documentTabs_->tabData(tab).value<ProjectSession*>();
        if (workspace_.indexOf(session) >= 0)
            continue;
        documentTabs_->removeTab(tab);
        delete windows_.take(session);
        changed = true;
    }
    for (int index = 0; index < workspace_.projectCount(); ++index) {
        auto* session = workspace_.sessionAt(index);
        if (windows_.contains(session))
            continue;
        auto* content = quickView(QStringLiteral("Main.qml"),
            {{QStringLiteral("session"), QVariant::fromValue(session)}}, documents_->viewport());
        content->setMinimumSize(230, 110);
        auto* window = documents_->addSubWindow(content, Qt::FramelessWindowHint);
        windows_.insert(session, window);
        connect(session, &ProjectSession::markerChanged, this, &MainWindow::updateStatus);
        connect(&session->dfmController(), &DfmController::finished, this, [this, session] {
            const auto &r = *session->dfmController().history().back();
            QStringList lines{session->documentTitle() +
                              QString(" · #%1 · %2 · %3 ms").arg(r.run).arg(qs(r.state)).arg(r.ended - r.started)};
            for (auto &d : r.diagnostics)
                lines << qs(d.entry + " " + d.field + " " + d.step + " " + d.layer + " " + d.message + " " +
                            d.source.source.file);
            for (auto &stat : r.stats)
                lines << QString("%1 / %2 · %3 · %4 → %5 · %6 ms")
                             .arg(qs(stat.step), qs(stat.layer), qs(stat.op))
                             .arg(stat.input)
                             .arg(stat.output)
                             .arg(stat.ms, 0, 'f', 2);
            workspace_.dfmLog(lines.join("\n"));
            if (session != workspace_.currentSession())
                return;
            results_->bind(session);
            if (r.state == "完成" && !logDock_->visibleRegion().isEmpty()) {
                results_->show();
                results_->raise();
                resizeDocks({results_}, {224}, Qt::Vertical);
            }
        });
        auto refresh = [this, session] {
            if (session == workspace_.currentSession())
                results_->bind(session);
        };
        connect(session, &ProjectSession::unitChanged, this, refresh);
        connect(session, &ProjectSession::revisionChanged, this, refresh);
        const int tab = documentTabs_->addTab(session->documentTitle());
        documentTabs_->setTabData(tab, QVariant::fromValue(session));
        documentTabs_->setTabToolTip(tab, session->sourcePath());
        window->show();
        changed = true;
        for (auto signal : {&ProjectSession::stepChanged, &ProjectSession::statusChanged,
                            &ProjectSession::cameraChanged, &ProjectSession::unitChanged,
                            &ProjectSession::ruleChanged})
            connect(session, signal, this, &MainWindow::updateStatus);
    }
    documentTabs_->setVisible(documentTabs_->count() > 0);
    if (changed) documents_->tileSubWindows();
    syncActiveDocument();
}

void MainWindow::syncActiveDocument() {
    const QScopedValueRollback syncing(syncingDocuments_, true);
    auto* session = workspace_.currentSession();
    if (auto* window = windows_.value(session)) {
        if (documents_->activeSubWindow() != window)
            documents_->setActiveSubWindow(window);
        const int tab = workspace_.activeIndex();
        if (documentTabs_->tabData(tab).value<ProjectSession*>() == session)
            documentTabs_->setCurrentIndex(tab);
    }
    setWindowTitle(session->hasProject() ? session->documentTitle() + QStringLiteral(" - EasyDRC")
                                         : QStringLiteral("EasyDRC"));
    closeProject_->setEnabled(session->hasProject());
    results_->bind(session);
    updateStatus();
}

void MainWindow::updateStatus() {
    const auto* session = workspace_.currentSession();
    findChild<QShortcut *>("clearDfmMarker")->setEnabled(session->hasMarker());
    const QSignalBlocker block(unit_);
    unit_->setCurrentText(session->unit());
    auto &controller = session->dfmController();
    auto title = session->ruleButtonText();
    ruleGroup_->setToolTip(title);
    ruleGroup_->setText(ruleGroup_->fontMetrics().elidedText(title, Qt::ElideRight, 300));
    execute_->setText(controller.busy() ? "取消" : "执行");
    execute_->setEnabled(session->hasProject());
    manage_->setEnabled(session->hasProject() && !controller.busy());
    ruleGroup_->setEnabled(manage_->isEnabled());
    if (!session->hasProject()) {
        statusText_->setText(QStringLiteral("未打开工程"));
        zoomText_->clear();
        return;
    }
    auto status = QStringLiteral("%1  ·  %2 个对象").arg(session->stepName()).arg(session->visibleObjectCount());
    if (session->missingObjectCount() > 0)
        status += QStringLiteral("  ·  %1 个显示缺失").arg(session->missingObjectCount());
    statusText_->setText(controller.busy() ? controller.progress() : status);
    zoomText_->setText(QStringLiteral("%1 px/%2")
        .arg(session->displayUnit().scaleFromMillimeters(session->viewZoom()), 0, 'f', 2).arg(session->unit()));
}

bool MainWindow::ready() const {
    if (sidebar_->status() != QQuickWidget::Ready || log_->status() != QQuickWidget::Ready)
        return false;
    for (const auto* window : windows_) {
        if (static_cast<const QQuickWidget*>(window->widget())->status() != QQuickWidget::Ready)
            return false;
    }
    return true;
}

QMenu* MainWindow::openMenu(const QString& name) {
    auto* menu = menus_.value(name);
    if (menu) {
        const auto anchor = menuBar()->actionGeometry(menu->menuAction()).bottomLeft();
        menu->popup(menuBar()->mapToGlobal(anchor + QPoint(0, 1)));
    }
    return menu;
}

} // namespace easydrc::app

#include "main_window.hpp"
#include "session/project_workspace.hpp"

#include <QAction>
#include <QComboBox>
#include <QDebug>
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
    for (const auto& name : {QStringLiteral("默认铜间距"), QStringLiteral("电源铜间距"),
                            QStringLiteral("信号线间距")}) {
        rules->addAction(name, this, [this, name] { workspace_.currentSession()->setRuleGroup(name); });
    }
    ruleGroup_->setMenu(rules);
    ruleGroup_->setPopupMode(QToolButton::InstantPopup);
    row->addWidget(ruleGroup_);
    for (const auto& label : {QStringLiteral("执行"), QStringLiteral("规则组管理")}) {
        auto* button = new QToolButton(controls);
        button->setText(label);
        button->setEnabled(false);
        row->addWidget(button);
    }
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
    updateStatus();
}

void MainWindow::updateStatus() {
    const auto* session = workspace_.currentSession();
    const QSignalBlocker block(unit_);
    unit_->setCurrentText(session->unit());
    ruleGroup_->setText(session->ruleButtonText());
    if (!session->hasProject()) {
        statusText_->setText(QStringLiteral("未打开工程"));
        zoomText_->clear();
        return;
    }
    auto status = QStringLiteral("%1  ·  %2 个对象").arg(session->stepName()).arg(session->visibleObjectCount());
    if (session->missingObjectCount() > 0)
        status += QStringLiteral("  ·  %1 个显示缺失").arg(session->missingObjectCount());
    statusText_->setText(status);
    zoomText_->setText(QStringLiteral("%1 px/%2")
        .arg(session->viewZoom() / session->unitsPerMm(), 0, 'f', 2).arg(session->unit()));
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

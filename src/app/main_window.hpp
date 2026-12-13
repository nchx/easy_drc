#pragma once

#include <QMainWindow>
#include <QHash>

class QComboBox;
class QLabel;
class QMenu;
class QMdiArea;
class QMdiSubWindow;
class QQmlEngine;
class QQuickWidget;
class QTabBar;
class QToolButton;

namespace easydrc::app {
class ProjectSession;
class ProjectWorkspace;
class Results;

class MainWindow final : public QMainWindow {
public:
    MainWindow(ProjectWorkspace& workspace, QQmlEngine& engine);
    bool ready() const;
    QMenu* openMenu(const QString& name);

private:
    QQuickWidget* quickView(const QString& file, const QVariantMap& properties, QWidget* parent);
    void buildMenus(QAction* projectDock, QAction* logDock);
    void openProject(bool directory);
    void syncDocuments();
    void syncActiveDocument();
    void updateStatus();

    ProjectWorkspace& workspace_;
    QQmlEngine& engine_;
    QTabBar* documentTabs_;
    QMdiArea* documents_;
    QQuickWidget* sidebar_;
    QQuickWidget* log_;
    QAction* closeProject_;
    QComboBox* unit_;
    QToolButton* ruleGroup_;
    QToolButton* execute_;
    QToolButton* manage_;
    Results* results_;
    QDockWidget* logDock_;
    QLabel* statusText_;
    QLabel* zoomText_;
    QHash<QString, QMenu*> menus_;
    QHash<ProjectSession*, QMdiSubWindow*> windows_;
    bool syncingDocuments_ = false;
};
} // namespace easydrc::app

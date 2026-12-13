// ============================================================================
// src/app/main.cpp — EasyDRC 应用入口
//
// 负责命令行参数、QML 类型注册和原生主窗口启动。
// ============================================================================
#include "canvas.hpp"
#include "session/layer_list_model.hpp"
#include "session/project_workspace.hpp"
#include "session/project_tree_model.hpp"
#include "main_window.hpp"

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QApplication>
#include <QMenu>
#include <QScreen>
#include <QPainter>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QPixmap>
#include <QRegularExpression>
#include <QTimer>

namespace eapp = easydrc::app;
using easydrc::view::Canvas;

namespace {

QSize parse_size(const QString& value, const QSize& fallback) {
    static const QRegularExpression pattern(QStringLiteral("^(\\d+)x(\\d+)$"));
    const auto match = pattern.match(value.trimmed());
    if (!match.hasMatch())
        return fallback;
    return QSize(match.captured(1).toInt(), match.captured(2).toInt());
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("EasyDRC"));
    QApplication::setOrganizationName(QStringLiteral("EasyDRC"));
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("EasyDRC ODB++ 查看器"));
    parser.addHelpOption();
    parser.addPositionalArgument("job", QStringLiteral("ODB++ directories or archives"), QStringLiteral("[job...]"));
    parser.addOption({QStringLiteral("step"), QStringLiteral("Step name (defaults to the root step)"),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("layer"), QStringLiteral("Initial display layer"), QStringLiteral("name")});
    parser.addOption({QStringLiteral("size"), QStringLiteral("Initial window size, e.g. 1600x930"),
                      QStringLiteral("size"), QStringLiteral("1600x930")});
    parser.addOption({QStringLiteral("screenshot"),
                      QStringLiteral("Grab the window to a PNG file after startup and quit"),
                      QStringLiteral("file")});
    parser.addOption({QStringLiteral("panel"), QStringLiteral("Initial sidebar tab (工程|图层)"),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("hide-dock"), QStringLiteral("Start with the sidebar hidden")});
    parser.addOption({QStringLiteral("open-menu"), QStringLiteral("Open a title-bar menu (file|view|help)"),
                      QStringLiteral("menu")});
    parser.process(app);
    const QSize windowSize = parse_size(parser.value(QStringLiteral("size")), QSize(1600, 930));

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(13);
    QApplication::setFont(font);

    qmlRegisterType<Canvas>("EasyDRC", 1, 0, "BoardLayer");
    qmlRegisterUncreatableType<eapp::ProjectSession>(
        "EasyDRC", 1, 0, "ProjectSession", QStringLiteral("ProjectSession is created by the application"));
    qmlRegisterUncreatableType<eapp::ProjectWorkspace>(
        "EasyDRC", 1, 0, "ProjectWorkspace", QStringLiteral("ProjectWorkspace is created by the application"));
    qmlRegisterUncreatableType<eapp::LayerListModel>(
        "EasyDRC", 1, 0, "LayerListModel", QStringLiteral("Read the model from ProjectSession.layers"));
    qmlRegisterUncreatableType<eapp::ProjectTreeModel>(
        "EasyDRC", 1, 0, "ProjectTreeModel", QStringLiteral("Read the model from ProjectSession.tree"));
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/app/qml/Theme.qml")), "EasyDRC", 1, 0, "Theme");

    eapp::ProjectWorkspace workspace;
    for (const auto& path : parser.positionalArguments()) {
        const QString error = workspace.openProject(path,
                                                    parser.value(QStringLiteral("step")),
                                                    parser.value(QStringLiteral("layer")));
        if (!error.isEmpty()) {
            qCritical().noquote() << error;
            return 1;
        }
    }
    if (parser.isSet(QStringLiteral("panel")))
        workspace.setActivePanel(parser.value(QStringLiteral("panel")));
    if (parser.isSet(QStringLiteral("hide-dock")))
        workspace.setLeftDockVisible(false);

    QQmlEngine engine;
    eapp::MainWindow mainWindow(workspace, engine);
    auto* window = &mainWindow;
    const auto available = window->screen()->availableGeometry().size();
    window->resize(windowSize.boundedTo(available * 0.9));
    if (parser.isSet(QStringLiteral("size")))
        window->showNormal();
    else
        window->showMaximized();

    QMenu* screenshotMenu = nullptr;
    if (parser.isSet(QStringLiteral("screenshot"))) {
        const QString file = parser.value(QStringLiteral("screenshot"));
        if (parser.isSet(QStringLiteral("open-menu"))) {
            const QString key = parser.value(QStringLiteral("open-menu")).toLower();
            QTimer::singleShot(900, window, [window, key, &screenshotMenu] {
                screenshotMenu = window->openMenu(key);
            });
        }
        QTimer::singleShot(1800, window, [window, file, &screenshotMenu] {
            QPixmap image = window->grab();
            if (screenshotMenu && screenshotMenu->isVisible()) {
                QPainter painter(&image);
                const auto position = window->mapFromGlobal(screenshotMenu->mapToGlobal(QPoint()));
                painter.drawPixmap(position, screenshotMenu->grab());
            }
            QDir().mkpath(QFileInfo(file).absolutePath());
            if (image.isNull() || !image.save(file))
                qCritical("Failed to save screenshot: %s", qPrintable(file));
            QCoreApplication::quit();
        });
    }
    return app.exec();
}

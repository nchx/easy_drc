// ============================================================================
// src/app/main.cpp — EasyDRC 纯 QML 应用入口
//
// Qt Widgets 不参与应用启动、窗口管理或界面绘制。C++ 只负责注册领域类型、
// 解析命令行、创建工程工作区并加载 qrc:/app/qml/Shell.qml。
// ============================================================================
#include "qml_types.hpp"
#include "session/project_workspace.hpp"

#include <QCommandLineParser>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScreen>
#include <QTimer>

namespace eapp = easydrc::app;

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
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("EasyDRC"));
    QGuiApplication::setOrganizationName(QStringLiteral("EasyDRC"));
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
    parser.addOption({QStringLiteral("show-log"), QStringLiteral("Open the log panel after startup")});
    parser.addOption({QStringLiteral("run-dfm"), QStringLiteral("Run one DFM check after startup")});
    parser.addOption({QStringLiteral("open-menu"), QStringLiteral("Open a title-bar menu (file|view|help)"),
                      QStringLiteral("menu")});
    parser.addOption({QStringLiteral("open-dfm"),
                      QStringLiteral("Open the DFM rule manager after startup")});
    parser.addOption({QStringLiteral("dfm-rule"),
                      QStringLiteral("Select a DFM rule by name or index in the manager"),
                      QStringLiteral("name")});
    parser.process(app);
    const QSize windowSize = parse_size(parser.value(QStringLiteral("size")), QSize(1600, 930));

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(13);
    QGuiApplication::setFont(font);

    eapp::registerQmlTypes();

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
    if (parser.isSet(QStringLiteral("show-log")))
        workspace.showOutput(eapp::ProjectWorkspace::LogTab);

    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("workspace"), QVariant::fromValue(&workspace)}});
    engine.load(QUrl(QStringLiteral("qrc:/app/qml/Shell.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (!window) {
        qCritical("EasyDRC shell root is not a QQuickWindow");
        return 1;
    }

    const auto available = window->screen()->availableGeometry().size();
    window->resize(windowSize.boundedTo(QSize(static_cast<int>(available.width() * 0.9),
                                              static_cast<int>(available.height() * 0.9))));
    if (parser.isSet(QStringLiteral("size")))
        window->showNormal();
    else
        window->showMaximized();
    if (parser.isSet(QStringLiteral("run-dfm"))) {
        QPointer<eapp::ProjectSession> session = workspace.currentSession();
        if (session && session->hasProject()) {
            QTimer::singleShot(600, window, [session] {
                if (session)
                    session->toggleDfm();
            });
        }
    }
    if (parser.isSet(QStringLiteral("open-menu"))) {
        const QString key = parser.value(QStringLiteral("open-menu")).toLower();
        QTimer::singleShot(900, window, [window, key] {
            QMetaObject::invokeMethod(window, "openMenu", Q_ARG(QVariant, key));
        });
    }
    if (parser.isSet(QStringLiteral("open-dfm")) || parser.isSet(QStringLiteral("dfm-rule"))) {
        QTimer::singleShot(900, window, [window] {
            QMetaObject::invokeMethod(window, "openDfmManager");
        });
    }
    if (parser.isSet(QStringLiteral("dfm-rule"))) {
        const QString rule = parser.value(QStringLiteral("dfm-rule"));
        QTimer::singleShot(1200, window, [window, rule] {
            QMetaObject::invokeMethod(window, "selectDfmRule", Q_ARG(QVariant, rule));
        });
    }
    if (parser.isSet(QStringLiteral("screenshot"))) {
        const QString file = parser.value(QStringLiteral("screenshot"));
        const int delay = parser.isSet(QStringLiteral("run-dfm")) ? 5000 : 1800;
        QTimer::singleShot(delay, window, [window, file] {
            const QImage image = window->grabWindow();
            QDir().mkpath(QFileInfo(file).absolutePath());
            if (image.isNull() || !image.save(file))
                qCritical("Failed to save screenshot: %s", qPrintable(file));
            QCoreApplication::quit();
        });
    }
    return app.exec();
}

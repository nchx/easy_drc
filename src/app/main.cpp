// ============================================================================
// src/app/main.cpp — EasyDRC 应用入口
//
// 负责：命令行 → ODB++ 导入 → ProjectSession → QML 壳层。
// 应用壳层（标题栏、工程/图层侧栏、状态栏）全部在 src/app/qml 下，
// 与 src/view 的渲染项、src/db 的内核保持单向依赖。
// ============================================================================
#include "canvas.hpp"
#include "io/odb_importer.hpp"
#include "session/layer_list_model.hpp"
#include "session/project_session.hpp"
#include "session/project_tree_model.hpp"
#include "session/window_helper.hpp"
#include "db/units.hpp"

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTimer>
#include <filesystem>
#include <memory>

namespace edb = easydrc::db;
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

QString job_display_name(const std::filesystem::path& path) {
    auto name = path.filename();
    if (name.empty())
        name = path.parent_path().filename();
    if (name.empty())
        return QStringLiteral("未命名工程");
    return QString::fromStdString(name.string());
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
    parser.addPositionalArgument("job", QStringLiteral("ODB++ directory or archive"));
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
    if (parser.positionalArguments().isEmpty())
        parser.showHelp(1);

    const QSize windowSize = parse_size(parser.value(QStringLiteral("size")), QSize(1600, 930));
    auto document = std::make_shared<edb::PcbDocument>();
    const auto path = std::filesystem::u8path(parser.positionalArguments().front().toUtf8().constData());
    const auto result = std::filesystem::is_directory(path)
                            ? easydrc::io::import_odb_directory(*document, path)
                            : easydrc::io::import_odb_archive(*document, path);
    if (!result.ok) {
        qCritical("%s", result.error.c_str());
        return 1;
    }
    for (const auto& item : result.items)
        if (item.category == edb::RecordCategory::Symbol && !item.diagnostic.empty())
            qWarning("%s", item.diagnostic.c_str());

    auto snapshot = document->read();
    auto step = snapshot.root_step();
    if (parser.isSet(QStringLiteral("step"))) {
        step = {};
        if (auto ids = snapshot.by_type(edb::EntityType::StepDefinition)) {
            for (auto id : *ids) {
                const auto* definition = snapshot.find<edb::StepDefinition>(id);
                if (definition && definition->name == parser.value(QStringLiteral("step")).toStdString()) {
                    step = id;
                    break;
                }
            }
        }
    }
    const auto* stepDefinition = snapshot.find<edb::StepDefinition>(step);
    if (!stepDefinition) {
        qCritical("Unknown step");
        return 1;
    }

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(13);
    QGuiApplication::setFont(font);

    qmlRegisterType<Canvas>("EasyDRC", 1, 0, "BoardLayer");
    qmlRegisterUncreatableType<eapp::ProjectSession>(
        "EasyDRC", 1, 0, "ProjectSession", QStringLiteral("ProjectSession is created by the application"));
    qmlRegisterUncreatableType<eapp::LayerListModel>(
        "EasyDRC", 1, 0, "LayerListModel", QStringLiteral("Read the model from ProjectSession.layers"));
    qmlRegisterUncreatableType<eapp::ProjectTreeModel>(
        "EasyDRC", 1, 0, "ProjectTreeModel", QStringLiteral("Read the model from ProjectSession.tree"));
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/app/qml/Theme.qml")), "EasyDRC", 1, 0, "Theme");
    qmlRegisterSingletonType<eapp::WindowHelper>(
        "EasyDRC", 1, 0, "WindowHelper",
        [](QQmlEngine*, QJSEngine*) -> QObject* { return new eapp::WindowHelper; });

    const QString sourcePath = QString::fromStdString(path.string());
    auto session = std::make_unique<eapp::ProjectSession>(
        document, step, job_display_name(path), sourcePath, parser.value(QStringLiteral("layer")));
    if (parser.isSet(QStringLiteral("panel")))
        session->setActivePanel(parser.value(QStringLiteral("panel")));
    if (parser.isSet(QStringLiteral("hide-dock")))
        session->setLeftDockVisible(false);

    QQmlApplicationEngine engine;
    engine.setInitialProperties({
        {QStringLiteral("session"), QVariant::fromValue(session.get())},
        {QStringLiteral("width"), windowSize.width()},
        {QStringLiteral("height"), windowSize.height()},
    });
    engine.load(QUrl(QStringLiteral("qrc:/app/qml/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    if (!window) {
        qCritical("Root object is not a window");
        return 1;
    }
    if (parser.isSet(QStringLiteral("screenshot"))) {
        const QString file = parser.value(QStringLiteral("screenshot"));
        if (parser.isSet(QStringLiteral("open-menu"))) {
            const QString key = parser.value(QStringLiteral("open-menu")).toLower();
            const QString objectName = key == QLatin1String("view")   ? QStringLiteral("viewMenuButton")
                                       : key == QLatin1String("help") ? QStringLiteral("helpMenuButton")
                                                                      : QStringLiteral("fileMenuButton");
            QTimer::singleShot(900, window, [window, objectName] {
                if (auto* button = window->findChild<QObject*>(objectName))
                    QMetaObject::invokeMethod(button, "openMenu");
            });
        }
        QTimer::singleShot(1800, &app, [window, file] {
            const QImage image = window->grabWindow();
            QDir().mkpath(QFileInfo(file).absolutePath());
            if (image.isNull() || !image.save(file))
                qCritical("Failed to save screenshot: %s", qPrintable(file));
            QCoreApplication::quit();
        });
    }
    return app.exec();
}

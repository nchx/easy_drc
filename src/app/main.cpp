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
#include <QSurfaceFormat>
#include <QTimer>
#include <QtQuick3D/qquick3d.h>

#include <memory>

namespace eapp = easydrc::app;

namespace {

QSize parse_size(const QString& value, const QSize& fallback) {
    static const QRegularExpression pattern(QStringLiteral("^(\\d+)x(\\d+)$"));
    const auto match = pattern.match(value.trimmed());
    if (!match.hasMatch())
        return fallback;
    return QSize(match.captured(1).toInt(), match.captured(2).toInt());
}

bool save_window_screenshot(QQuickWindow* window, const QString& file) {
    const QImage image = window->grabWindow();
    if (!QDir().mkpath(QFileInfo(file).absolutePath())) {
        qCritical("Failed to create screenshot directory: %s",
                  qPrintable(QFileInfo(file).absolutePath()));
        return false;
    }
    if (image.isNull() || !image.save(file)) {
        qCritical("Failed to save screenshot: %s", qPrintable(file));
        return false;
    }
    return true;
}

class ThreeDScreenshotWaiter final : public QObject {
public:
    ThreeDScreenshotWaiter(QQuickWindow* window, eapp::ProjectWorkspace* workspace,
                           QString file, QString viewPreset)
        : QObject(window),
          window_(window),
          workspace_(workspace),
          session_(workspace ? workspace->currentSession() : nullptr),
          file_(std::move(file)),
          viewPreset_(std::move(viewPreset)) {
        timeout_.setSingleShot(true);
        connect(&timeout_, &QTimer::timeout, this, [this] {
            fail(QStringLiteral("Timed out waiting for the 3D model after 60 seconds"));
        });
        connect(session_.data(), &eapp::ProjectSession::board3DChanged,
                this, &ThreeDScreenshotWaiter::inspect);
        connect(workspace_, &eapp::ProjectWorkspace::activeDocumentViewChanged,
                this, &ThreeDScreenshotWaiter::inspect);
        connect(workspace_, &eapp::ProjectWorkspace::documentViewsChanged,
                this, &ThreeDScreenshotWaiter::inspect);
        connect(session_.data(), &QObject::destroyed, this, [this] {
            session_ = nullptr;
            inspect();
        });
    }

    void start() {
        timeout_.start(60000);
        inspect();
    }

private:
    void inspect() {
        if (finished_)
            return;
        if (!workspace_ || !session_ || !window_) {
            fail(QStringLiteral("3D screenshot target project was closed"));
            return;
        }
        const QString state = session_->board3DState();
        if (state == QLatin1String("error") ||
            state == QLatin1String("sourceMissing")) {
            fail(QStringLiteral("3D model build failed: %1").arg(session_->board3DError()));
            return;
        }
        if (session_->board3DThicknessRequired()) {
            fail(QStringLiteral("3D model requires a thickness; automatic screenshots do not "
                                "choose a fallback value"));
            return;
        }
        if (workspace_->activeDocumentViewKind() != QLatin1String("3d") ||
            !session_->board3DReady())
            return;

        finished_ = true;
        timeout_.stop();
        disconnect(session_.data(), nullptr, this, nullptr);
        QVariant viewChanged;
        if (!QMetaObject::invokeMethod(
                window_, "set3DView", Q_RETURN_ARG(QVariant, viewChanged),
                Q_ARG(QVariant, QVariant(viewPreset_))) ||
            !viewChanged.toBool()) {
            qCritical("Unable to apply 3D screenshot preset: %s",
                      qPrintable(viewPreset_));
            QCoreApplication::exit(2);
            deleteLater();
            return;
        }
        // 只等待一次渲染稳定后抓帧；模型就绪本身由信号驱动，不做周期性探测。
        QTimer::singleShot(500, this, [this] {
            const bool saved = save_window_screenshot(window_, file_);
            QCoreApplication::exit(saved ? 0 : 3);
            deleteLater();
        });
    }

    void fail(const QString& message) {
        if (finished_)
            return;
        finished_ = true;
        timeout_.stop();
        qCritical("%s", qPrintable(message));
        QCoreApplication::exit(2);
        deleteLater();
    }

    QPointer<QQuickWindow> window_;
    QPointer<eapp::ProjectWorkspace> workspace_;
    QPointer<eapp::ProjectSession> session_;
    QString file_;
    QString viewPreset_;
    QTimer timeout_;
    bool finished_ = false;
};

} // namespace

int main(int argc, char** argv) {
    QSurfaceFormat::setDefaultFormat(QQuick3D::idealSurfaceFormat());
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("EasyDRC"));
    QGuiApplication::setOrganizationName(QStringLiteral("EasyDRC"));
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("EasyDRC ODB++ 查看器"));
    parser.addHelpOption();
    parser.addOption({QStringLiteral("ipc"), QStringLiteral("Enable read-only EasyDRC SDK access for this user")});
    parser.addOption({QStringLiteral("ipc-control"), QStringLiteral("Enable SDK view control and external results")});
    parser.addOption({QStringLiteral("ipc-edit"), QStringLiteral("Enable SDK view control, CAM edits and undo/redo")});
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
    parser.addOption({QStringLiteral("open-menu"),
                      QStringLiteral("Open a title-bar menu (file|view|tools|help)"),
                      QStringLiteral("menu")});
    parser.addOption({QStringLiteral("create-3d"),
                      QStringLiteral("Trigger Tools > Create 3D Model through the real QML action")});
    parser.addOption({QStringLiteral("3d-view"),
                      QStringLiteral("3D preset used for --create-3d screenshots (oblique|top|bottom)"),
                      QStringLiteral("view"), QStringLiteral("oblique")});
    parser.addOption({QStringLiteral("open-dfm"),
                      QStringLiteral("Open the DFM rule manager after startup")});
    parser.addOption({QStringLiteral("dfm-rule"),
                      QStringLiteral("Select a DFM rule by name or index in the manager"),
                      QStringLiteral("name")});
    parser.process(app);
    const QSize windowSize = parse_size(parser.value(QStringLiteral("size")), QSize(1600, 930));
    const QString requested3DView = parser.value(QStringLiteral("3d-view")).toLower();
    if (requested3DView != QLatin1String("oblique") &&
        requested3DView != QLatin1String("iso") &&
        requested3DView != QLatin1String("top") &&
        requested3DView != QLatin1String("bottom")) {
        qCritical("Invalid --3d-view value: %s", qPrintable(requested3DView));
        return 1;
    }

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPixelSize(13);
    QGuiApplication::setFont(font);

    eapp::registerQmlTypes();

    eapp::ProjectWorkspace workspace;
    if (parser.isSet(QStringLiteral("create-3d")))
        workspace.setBoardModelPersistenceEnabled(false);
    for (const auto& path : parser.positionalArguments()) {
        const QString error = workspace.openProject(path,
                                                    parser.value(QStringLiteral("step")),
                                                    parser.value(QStringLiteral("layer")));
        if (!error.isEmpty()) {
            qCritical().noquote() << error;
            return 1;
        }
    }
    bool edit = parser.isSet(QStringLiteral("ipc-edit"));
    bool control = edit || parser.isSet(QStringLiteral("ipc-control"));
    if ((control || parser.isSet(QStringLiteral("ipc"))) && !eapp::startIpcServer(workspace, control, edit)) {
        qCritical("Cannot start EasyDRC IPC server");
        return 1;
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
    const bool create3D = parser.isSet(QStringLiteral("create-3d"));
    const bool screenshot = parser.isSet(QStringLiteral("screenshot"));
    const QString screenshotFile = parser.value(QStringLiteral("screenshot"));
    const QString viewPreset = requested3DView;

    if (create3D) {
        QTimer::singleShot(900, window, [window, &workspace, screenshot, screenshotFile,
                                         viewPreset] {
            QPointer<eapp::ProjectSession> session = workspace.currentSession();
            std::unique_ptr<ThreeDScreenshotWaiter> waiter;
            if (screenshot) {
                waiter = std::make_unique<ThreeDScreenshotWaiter>(
                    window, &workspace, screenshotFile, viewPreset);
            }
            QVariant triggered;
            const bool invoked = QMetaObject::invokeMethod(
                window, "create3DModel", Q_RETURN_ARG(QVariant, triggered));
            if (!invoked || !triggered.toBool()) {
                qCritical("Create 3D Model action is unavailable");
                if (screenshot)
                    QCoreApplication::exit(2);
                return;
            }
            if (waiter)
                waiter.release()->start();
        });
    } else if (screenshot) {
        const int delay = parser.isSet(QStringLiteral("run-dfm")) ? 5000 : 1800;
        QTimer::singleShot(delay, window, [window, screenshotFile] {
            const bool saved = save_window_screenshot(window, screenshotFile);
            QCoreApplication::exit(saved ? 0 : 3);
        });
    }
    return app.exec();
}

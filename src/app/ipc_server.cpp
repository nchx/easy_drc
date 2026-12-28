#include "automation/service.hpp"
#include "session/project_workspace.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSaveFile>
#include <QTimer>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QtEndian>

namespace easydrc::app {
namespace {
ipc::Control controller(ProjectWorkspace& workspace, bool control, bool edit) {
    if (!control) return {};
    return [&workspace, edit](const ipc::Action& q, const ipc::Context& ctx, db::EntityId step,
                               const std::vector<db::EntityRef>& refs, ipc::Receipt& out) {
        using A = ipc::Action;
        auto session = workspace.currentSession();
        auto doc = session->exportDocument();
        ipc::require(doc && doc->session_id() == ctx.project_id() && session->exportStepId() == step,
                     "UNSUPPORTED_SCOPE", "Active document or Step changed");
        ipc::require(doc->current_revision() == ctx.revision(), "REVISION_CONFLICT", "Bind again");
        if (q.op() == A::PUBLISH) {
            QVariantList rows;
            for (const auto& f : q.findings()) {
                const auto id = f.target_id().substr(f.target_id().find('/') + 1);
                rows.append(QString::fromStdString(q.title() + "    " + id + "    " + f.metric()) +
                            "    " + QString::number(f.value(), 'g', 12) + " " + QString::fromStdString(f.unit()));
            }
            session->publishExternal(std::move(rows), refs);
            workspace.showOutput(ProjectWorkspace::ExternalTab);
        } else if (q.op() == A::CLEAR) {
            session->showExternal({}, false);
        } else if (q.op() == A::LOCATE || q.op() == A::HIGHLIGHT) {
            ipc::require(session->showExternal(refs.front(), q.op() == A::LOCATE),
                         "INCOMPLETE_INPUT", "Missing geometry");
        } else {
            ipc::require(edit, "ACCESS_DENIED", "CAM controls require --ipc-edit");
            QString error;
            if (q.op() == A::UNDO || q.op() == A::REDO) {
                error = session->camEdit(q.op() == A::UNDO ? "undo" : "redo", {});
            } else {
                double previous = 0;
                error = session->automationWidth(refs.front(), q.width_mm(), q.op() == A::COMMIT, previous);
                out.set_previous_width_mm(previous);
            }
            ipc::require(error.isEmpty(), "EDIT_FAILED", error.toStdString());
        }
        out.set_revision(doc->current_revision());
    };
}

class Connection final : public QObject {
    QLocalSocket* socket_;
    std::shared_ptr<ipc::Service> service_;
    QFutureWatcher<std::string> worker_;
    bool busy_ = false;
    quint32 length_ = 0;

    void receive() {
        if (busy_ || socket_->bytesToWrite() || !socket_->isOpen()) return;
        if (!length_) {
            if (socket_->bytesAvailable() < 4) return;
            length_ = qFromLittleEndian<quint32>(socket_->read(4).constData());
            if (!length_ || length_ > 65536) return socket_->abort();
        }
        if (socket_->bytesAvailable() < length_) return;
        auto frame = socket_->read(length_);
        length_ = 0;
        // Serialize each connection, but never run expensive geometry on the GUI thread.
        ipc::Request req;
        if (service_->authenticated() && req.ParseFromArray(frame.data(), int(frame.size())) && req.has_geometry()) {
            busy_ = true;
            worker_.setFuture(QtConcurrent::run([service = service_, frame] {
                return service->handle(frame.toStdString());
            }));
            return;
        }
        send(service_->handle(frame.toStdString()));
    }

    void send(const std::string& reply) {
        QByteArray bytes(4, Qt::Uninitialized);
        qToLittleEndian(quint32(reply.size()), bytes.data());
        bytes.append(reply.data(), qsizetype(reply.size()));
        if (socket_->write(bytes) != bytes.size()) return socket_->abort();
        if (!service_->authenticated()) socket_->disconnectFromServer();
    }
  public:
    Connection(QLocalSocket* socket, ProjectWorkspace& workspace, const std::string& token, bool control, bool edit)
        : QObject(socket), socket_(socket), service_(std::make_shared<ipc::Service>([&workspace](const ipc::Bind* bind) {
            std::vector<ipc::Target> targets;
            for (int i = 0; i < workspace.projectCount(); ++i) {
                auto session = workspace.sessionAt(i);
                ipc::Target t{session->exportDocument(), session->exportStepId(), session->jobName().toStdString(),
                              i == workspace.activeIndex()};
                if (t.active && bind && bind->capture_selection()) {
                    auto refs = session->selectedObjects();
                    if (refs) t.selection = std::move(*refs);
                    else t.nestedSelection = true;
                }
                targets.push_back(std::move(t));
            }
            return targets;
        }, token, controller(workspace, control, edit))) {
        connect(&worker_, &QFutureWatcher<std::string>::finished, this, [this] {
            busy_ = false;
            send(worker_.result());
        });
        socket->setReadBufferSize(65540);
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QLocalSocket::readyRead, this, &Connection::receive);
        connect(socket, &QLocalSocket::bytesWritten, this, &Connection::receive, Qt::QueuedConnection);
        QTimer::singleShot(5000, this, [this] { if (!service_->authenticated()) socket_->abort(); });
        receive();
    }
};
} // namespace

bool startIpcServer(ProjectWorkspace& workspace, bool control, bool edit) {
    const QString root = qEnvironmentVariable("LOCALAPPDATA");
    if (root.isEmpty()) return false;
    const QString dir = qEnvironmentVariable("EASYDRC_IPC_DIR", root + "/EasyDRC/ipc");
    if (!QDir::isAbsolutePath(dir) || !QDir().mkpath(dir)) {
        qCritical() << "Cannot create IPC registry. Set EASYDRC_IPC_DIR to a private writable folder:" << dir;
        return false;
    }
    auto server = new QLocalServer(&workspace);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    const auto id = QString::fromStdString(db::DocSessionId::generate().to_string());
    const auto token = db::DocSessionId::generate().to_string();
    const auto file = dir + '/' + id + ".json";
    if (!server->listen("easydrc-" + id)) {
        qCritical() << server->errorString();
        return false;
    }
    QObject::connect(server, &QLocalServer::newConnection, server, [server, &workspace, token, control, edit] {
        while (auto socket = server->nextPendingConnection()) {
            if (server->findChildren<QLocalSocket*>(Qt::FindDirectChildrenOnly).size() > 8) {
                socket->abort();
                socket->deleteLater();
            } else new Connection(socket, workspace, token, control, edit);
        }
    });
    QSaveFile registry(file);
    auto info = QJsonDocument(QJsonObject{{"pid", QCoreApplication::applicationPid()},
                                          {"token", QString::fromStdString(token)}}).toJson();
    if (!registry.open(QIODevice::WriteOnly) || registry.write(info) != info.size() || !registry.commit()) {
        qCritical() << "Cannot publish IPC endpoint:" << registry.errorString();
        return false;
    }
    QObject::connect(server, &QObject::destroyed, [file] { QFile::remove(file); });
    return true;
}
} // namespace easydrc::app

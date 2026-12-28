#include "service.hpp"
#include <QCoreApplication>
#include <QProcess>
#include <QStandardPaths>
#include <QtEndian>
#include <cstdio>
#include <fcntl.h>
#include <io.h>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().mid(1) != QStringList{"serve", "--stdio"}) {
        auto python = qEnvironmentVariable("EASYDRC_PYTHON", QStandardPaths::findExecutable("python"));
        QProcess cli;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("EASYDRC_CLI", app.applicationFilePath());
        env.insert("PYTHONPATH", app.applicationDirPath() + "/python");
        env.insert("PYTHONSAFEPATH", "1");
        cli.setProcessEnvironment(env);
        cli.setProcessChannelMode(QProcess::ForwardedChannels);
        cli.setInputChannelMode(QProcess::ForwardedInputChannel);
        cli.start(python, QStringList{"-B", "-X", "utf8", "-m", "easydrc"} + app.arguments().mid(1));
        if (!cli.waitForStarted() || !cli.waitForFinished(-1) || cli.exitStatus() != QProcess::NormalExit) {
            std::fprintf(stderr, "Cannot run EasyDRC CLI. Check EASYDRC_PYTHON and install protobuf.\n");
            return 4;
        }
        return cli.exitCode();
    }
    // Reserve the original stdout for frames. Third-party diagnostics must not corrupt it.
    _setmode(_fileno(stdin), _O_BINARY);
    auto output = _fdopen(_dup(_fileno(stdout)), "wb");
    if (!output || _dup2(_fileno(stderr), _fileno(stdout)) != 0) return 4;
    _setmode(_fileno(output), _O_BINARY);
    easydrc::ipc::Service service;
    for (;;) {
        quint32 size;
        auto n = std::fread(&size, 1, sizeof(size), stdin);
        if (!n && std::feof(stdin)) return 0;
        if (n != sizeof(size)) return 4;
        size = qFromLittleEndian(size);
        if (!size || size > easydrc::ipc::maxRequest) return 2;
        std::string frame(size, 0);
        if (std::fread(frame.data(), 1, size, stdin) != size) return 4;
        auto response = service.handle(frame);
        size = qToLittleEndian(quint32(response.size()));
        if (std::fwrite(&size, 1, sizeof(size), output) != sizeof(size) ||
            std::fwrite(response.data(), 1, response.size(), output) != response.size() ||
            std::fflush(output)) return 4;
    }
}

#pragma once

#include "board3d/board.hpp"

#include <QString>
#include <QVector>

namespace easydrc::app {

QString board3d_algorithm_version();

struct BoardModelParameters {
    board3d::ThicknessRequest thickness;

    bool operator==(const BoardModelParameters& other) const;
};

struct BoardModelManifestEntry {
    QString stepName;
    QString modelType = QStringLiteral("board");
    BoardModelParameters parameters;
    QString algorithmVersion;
    QString createdAt;
    QString updatedAt;
};

struct BoardModelManifest {
    QString sourcePath;
    QString sourceFingerprint;
    QVector<BoardModelManifestEntry> models;
};

enum class ManifestLoadStatus {
    NotFound,
    Loaded,
    Corrupt
};

struct BoardModelManifestLoad {
    ManifestLoadStatus status = ManifestLoadStatus::NotFound;
    BoardModelManifest manifest;
    QString error;
};

class BoardModelManifestStore {
public:
    explicit BoardModelManifestStore(QString rootDirectory = {});

    void setRootDirectory(QString rootDirectory);
    QString manifestPath(const QString& sourcePath) const;

    BoardModelManifestLoad load(const QString& sourcePath,
                                const QString& currentSourceFingerprint) const;
    bool save(const BoardModelManifest& manifest, QString* error = nullptr) const;

private:
    QString rootDirectory_;
};

QString normalized_board_source_path(const QString& sourcePath);
QString board_source_digest(const QString& sourcePath);

} // namespace easydrc::app

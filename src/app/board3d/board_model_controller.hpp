#pragma once

#include "board3d/board.hpp"
#include "board_surface.hpp"
#include "db/document.hpp"

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantMap>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>

namespace easydrc::app {

// Owns one project's board models and serializes model builds. The build
// callback is the extension seam for later texture work, which must run in the
// same managed worker before a result is published.
class BoardModelController final : public QObject {
    Q_OBJECT

public:
    using BuildFunction = std::function<board3d::BoardBuildResult(
        const board3d::BoardBuildInput&, const board3d::BoardBuildOptions&,
        board3d::CancelCheck)>;
    using SurfaceFunction = std::function<view::BoardSurfaceImages(
        const view::BoardSurfaceInput&, board3d::CancelCheck)>;
    using StepExportFunction = std::function<board3d::StepExportResult(
        const board3d::BoardBRep&, const std::filesystem::path&)>;

    struct Snapshot {
        QString key;
        QString stepName;
        QString state;
        QString status;
        QString error;
        QString label;
        bool building = false;
        bool meshReady = false;
        bool brepPresent = false;
        bool brepValid = false;
        bool brepClosed = false;
        bool brepReady = false;
        bool preview = false;
        bool stale = false;
        bool sourceMissing = false;
        bool textureAttempted = false;
        bool textureAvailable = false;
        bool topTextureAvailable = false;
        bool bottomTextureAvailable = false;
        bool textureDegraded = false;
        double thicknessMm = 0.0;
        double brepVolumeMm3 = 0.0;
        double brepSurfaceAreaMm2 = 0.0;
        size_t brepSolidCount = 0;
        size_t brepFaceCount = 0;
        double pixelsPerMm = 0.0;
    };

    explicit BoardModelController(std::shared_ptr<db::PcbDocument> document,
                                  QString sourcePath,
                                  QString manifestRoot = {},
                                  QObject* parent = nullptr);
    ~BoardModelController() override;

    BoardModelController(const BoardModelController&) = delete;
    BoardModelController& operator=(const BoardModelController&) = delete;

    void setPersistenceEnabled(bool enabled);
    void setManifestRoot(const QString& rootDirectory);
    void setBuildFunctionForTests(BuildFunction buildFunction);
    void setSurfaceFunctionForTests(SurfaceFunction surfaceFunction);
    void setStepExportFunctionForTests(StepExportFunction exportFunction);
    void setActiveProvider(std::function<bool()> provider);
    void setCurrentStepProvider(std::function<db::EntityId()> provider);
    void setFocusEpochProvider(std::function<quint64()> provider);

    void reloadManifest();
    void requestCreate(db::EntityId step);
    void submitThickness(double thicknessMm, bool preview);
    void cancelThicknessPrompt();
    bool openModel(const QString& key);
    bool selectModel(const QString& key);
    bool deleteModel(const QString& key);
    bool exportModelStep(const QString& key,
                         const std::filesystem::path& targetPath);
    void setCurrentStep(db::EntityId step);
    void documentChanged(db::RevisionId revision);
    void shutdown();

    QString activeKey() const;
    bool busy() const;
    bool canExportStep(const QString& key) const;
    bool exportBusy() const;
    QString lastStepExportPath() const;
    QString lastStepExportMessage() const;
    qint64 lastStepExportBytes() const;
    bool thicknessRequired() const;
    QVariantMap thicknessPrompt() const;
    QList<Snapshot> snapshots() const;
    Snapshot snapshot(const QString& key) const;
    Snapshot snapshotForStep(db::EntityId step) const;
    QVariantMap properties(const QString& key) const;
    db::EntityId stepForKey(const QString& key) const;
    QString keyForStep(db::EntityId step) const;
    board3d::BoardMeshPtr meshFor(const QString& key) const;
    view::BoardSurfaceImages surfacesFor(const QString& key) const;
    board3d::BoardMeshPtr activeMesh() const;
    view::BoardSurfaceImages activeSurfaces() const;

Q_SIGNALS:
    void modelsChanged();
    void activeModelChanged();
    void busyChanged();
    void thicknessPromptChanged();
    void modelPresented(const QString& key, bool focusAllowed);
    void logMessage(const QString& level, const QString& message);
    void stepExportChanged();
    void stepExportFinished(const QString& key, const QString& path,
                            bool success, const QString& message,
                            qint64 byteCount);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;

    void finishBuild();
    void finishStepExport();
};

} // namespace easydrc::app

#include "board3d/board_model_controller.hpp"

#include "board3d/board_model_manifest.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <filesystem>
#include <optional>
#include <utility>

namespace easydrc::app {
namespace {

constexpr uint64_t kDiscardGeneration = 0;

QString fingerprint_text(const db::ReadView& view) {
    return QString::fromStdString(view.manifest().source_fingerprint);
}

QString step_name(const db::ReadView& view, db::EntityId step) {
    if (const auto* definition = view.find<db::StepDefinition>(step))
        return QString::fromStdString(definition->name);
    return {};
}

QString missing_model_key(const QString& name) {
    const auto digest = QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("board:missing:%1").arg(QString::fromLatin1(digest.left(16)));
}

QString diagnostic_severity_name(board3d::DiagnosticSeverity severity) {
    switch (severity) {
    case board3d::DiagnosticSeverity::Info: return QStringLiteral("信息");
    case board3d::DiagnosticSeverity::Warning: return QStringLiteral("警告");
    case board3d::DiagnosticSeverity::Error: return QStringLiteral("错误");
    }
    return QStringLiteral("诊断");
}

QString diagnostics_text(const std::vector<board3d::Diagnostic>& diagnostics,
                         bool includeInfo = false) {
    QStringList lines;
    for (const auto& diagnostic : diagnostics) {
        if (!includeInfo && diagnostic.severity == board3d::DiagnosticSeverity::Info)
            continue;
        QString line = QStringLiteral("[%1] [%2] %3")
                           .arg(diagnostic_severity_name(diagnostic.severity),
                                QString::fromLatin1(
                                    board3d::diagnostic_code_name(diagnostic.code)),
                                QString::fromStdString(diagnostic.message));
        if (diagnostic.entity_id && diagnostic.entity_id->valid()) {
            line += QStringLiteral(" (#%1:%2)")
                        .arg(diagnostic.entity_id->slot)
                        .arg(diagnostic.entity_id->generation);
        }
        lines.push_back(std::move(line));
    }
    return lines.join(QLatin1Char('\n'));
}

QString preview_status(const board3d::BoardBuildResult& result) {
    if (result.thickness.preview || !result.thickness.confirmed)
        return QStringLiteral("预览 · 板厚未确认");
    const auto* input = result.input.get();
    if (input && input->unhandled_rout_features != 0)
        return QStringLiteral("预览 · ROUT 刀路未解释");
    if (input && input->step_instance_count != 0)
        return QStringLiteral("预览 · 子 Step 未展开");
    if (result.stats.skipped_drills != 0)
        return QStringLiteral("预览 · 部分孔槽未解析");
    if (input && !input->machining_complete)
        return QStringLiteral("预览 · 加工信息不完整");
    for (const auto& diagnostic : result.diagnostics) {
        if (diagnostic.severity != board3d::DiagnosticSeverity::Warning)
            continue;
        if (diagnostic.code == board3d::DiagnosticCode::RoutUnhandled)
            return QStringLiteral("预览 · ROUT 刀路未解释");
        if (diagnostic.code == board3d::DiagnosticCode::StepInstanceUnhandled)
            return QStringLiteral("预览 · 子 Step 未展开");
    }
    return QStringLiteral("预览 · 几何信息不完整");
}

bool brep_ready(const board3d::BoardBRepPtr& brep) {
    return brep && brep->present() && brep->valid() && brep->closed() &&
           brep->solid_count() != 0 && brep->face_count() != 0 &&
           std::isfinite(brep->volume_mm3()) && brep->volume_mm3() > 0.0 &&
           std::isfinite(brep->surface_area_mm2()) &&
           brep->surface_area_mm2() > 0.0;
}

qint64 texture_bytes(const view::BoardSurfaceImages& surfaces) {
    qint64 bytes = 0;
    if (!surfaces.top.isNull())
        bytes += surfaces.top.sizeInBytes();
    if (!surfaces.bottom.isNull())
        bytes += surfaces.bottom.sizeInBytes();
    return bytes;
}

QString display_path(const std::filesystem::path& path) {
    if (path.empty())
        return {};
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    return QString::fromStdWString((error ? path : absolute).wstring());
}

std::filesystem::path comparable_path(const std::filesystem::path& path) {
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (error)
        absolute = path;
    auto canonical = std::filesystem::weakly_canonical(absolute, error);
    return error ? absolute.lexically_normal() : canonical;
}

bool same_file_path(const std::filesystem::path& lhs,
                    const std::filesystem::path& rhs) {
    std::error_code error;
    if (std::filesystem::exists(lhs, error) && !error) {
        error.clear();
        if (std::filesystem::exists(rhs, error) && !error) {
            error.clear();
            if (std::filesystem::equivalent(lhs, rhs, error) && !error)
                return true;
        }
    }
    const auto left = comparable_path(lhs);
    const auto right = comparable_path(rhs);
#ifdef Q_OS_WIN
    return QString::fromStdWString(left.native())
               .compare(QString::fromStdWString(right.native()),
                        Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

} // namespace

class BoardModelController::Impl {
public:
    struct BuildOutput {
        board3d::BoardBuildResult board;
        view::BoardSurfaceImages surfaces;
        bool textureAttempted = false;
    };

    struct StepExportOutput {
        bool success = false;
        QString error;
        qint64 byteCount = 0;
    };

    struct Record {
        QString key;
        db::EntityId step;
        QString stepName;
        BoardModelParameters parameters;
        QString state = QStringLiteral("notLoaded");
        QString status;
        QString error;
        QString algorithmVersion;
        QString createdAt;
        QString updatedAt;
        std::shared_ptr<board3d::BoardBuildResult> result;
        view::BoardSurfaceImages surfaces;
        bool textureAttempted = false;
        bool persisted = false;
        bool sourceMissing = false;
    };

    struct Pending {
        uint64_t generation = 0;
        QString session;
        QString key;
        db::EntityId step;
        QString stepName;
        db::RevisionId revision = 0;
        uint64_t contentFingerprint = 0;
        BoardModelParameters parameters;
        bool openOnSuccess = false;
        quint64 focusEpoch = 0;
    };

    struct Prompt {
        bool visible = false;
        QString key;
        db::EntityId step;
        QString stepName;
        QString source;
        QString reason;
        double suggestedMm = board3d::kDefaultThicknessMm;
    };

    struct ExportPending {
        uint64_t generation = 0;
        QString key;
        QString stepName;
        std::filesystem::path targetPath;
        QString displayPath;
        board3d::BoardBRepPtr brep;
        bool stale = false;
    };

    Impl(BoardModelController* owner, std::shared_ptr<db::PcbDocument> document,
         QString sourcePath, QString manifestRoot)
        : owner(owner),
          document(std::move(document)),
          sourcePath(std::move(sourcePath)),
          manifestStore(std::move(manifestRoot)),
          buildFunction([](const board3d::BoardBuildInput& input,
                           const board3d::BoardBuildOptions& options,
                           board3d::CancelCheck cancelled) {
              return board3d::build_board(input, options, std::move(cancelled));
          }),
          surfaceFunction([](const view::BoardSurfaceInput& input,
                             board3d::CancelCheck cancelled) {
              return view::render_board_surfaces(input, {}, std::move(cancelled));
          }),
          stepExportFunction([](const board3d::BoardBRep& brep,
                                const std::filesystem::path& targetPath) {
              return board3d::export_step(brep, targetPath);
          }) {
        if (this->document) {
            const auto view = this->document->read();
            if (view.valid()) {
                documentSession = QString::fromStdString(this->document->session_id());
                sourceFingerprint = fingerprint_text(view);
            }
        }
    }

    Record* recordFor(const QString& key) {
        for (auto& record : records) {
            if (record.key == key)
                return &record;
        }
        return nullptr;
    }

    const Record* recordFor(const QString& key) const {
        for (const auto& record : records) {
            if (record.key == key)
                return &record;
        }
        return nullptr;
    }

    Record* recordForStep(db::EntityId step) {
        for (auto& record : records) {
            if (record.step == step)
                return &record;
        }
        return nullptr;
    }

    const Record* recordForStep(db::EntityId step) const {
        for (const auto& record : records) {
            if (record.step == step)
                return &record;
        }
        return nullptr;
    }

    QString keyForStep(db::EntityId step, const QString& name) const {
        if (step.valid()) {
            return QStringLiteral("board:%1:%2").arg(step.slot).arg(step.generation);
        }
        return missing_model_key(name);
    }

    QString currentDocumentSession() const {
        return document ? QString::fromStdString(document->session_id()) : QString();
    }

    bool projectActive() const {
        return !activeProvider || activeProvider();
    }

    quint64 focusEpoch() const {
        return focusEpochProvider ? focusEpochProvider() : 0;
    }

    db::EntityId currentStep() const {
        return currentStepProvider ? currentStepProvider() : db::EntityId{};
    }

    bool isBuilding(const Record& record) const {
        return pending && pending->key == record.key;
    }

    bool busy() const {
        return watcher || pending.has_value();
    }

    bool exportBusy() const {
        return exportWatcher || exportPending.has_value();
    }

    bool canExportStep(const Record* record) const {
        return record && !closing && record->state != QStringLiteral("error") &&
               record->state != QStringLiteral("sourceMissing") &&
               !record->sourceMissing && record->result &&
               brep_ready(record->result->brep);
    }

    qint64 textureCacheBytes() const {
        qint64 bytes = 0;
        for (const auto& record : records)
            bytes += texture_bytes(record.surfaces);
        return bytes;
    }

    void ensureTimestamps(BoardModelManifestEntry& entry) const {
        if (entry.createdAt.isEmpty())
            entry.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        if (entry.updatedAt.isEmpty())
            entry.updatedAt = entry.createdAt;
    }

    BoardModelManifest manifest() const {
        BoardModelManifest result;
        result.sourcePath = normalized_board_source_path(sourcePath);
        result.sourceFingerprint = sourceFingerprint;
        for (const auto& record : records) {
            if (!record.persisted)
                continue;
            BoardModelManifestEntry entry;
            entry.stepName = record.stepName;
            entry.parameters = record.parameters;
            entry.algorithmVersion = record.algorithmVersion;
            entry.createdAt = record.createdAt;
            entry.updatedAt = record.updatedAt;
            ensureTimestamps(entry);
            result.models.push_back(std::move(entry));
        }
        std::sort(result.models.begin(), result.models.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.stepName < rhs.stepName; });
        return result;
    }

    bool saveManifest() {
        if (!persistenceEnabled || !document)
            return true;
        QString error;
        if (!manifestStore.save(manifest(), &error)) {
            owner->logMessage(QStringLiteral("警告"),
                              QStringLiteral("3D 模型清单保存失败，当前模型仍可使用。%1").arg(error));
            return false;
        }
        return true;
    }

    Snapshot snapshot(const Record& record) const {
        Snapshot result;
        result.key = record.key;
        result.stepName = record.stepName;
        result.building = isBuilding(record);
        result.meshReady = record.result && record.result->mesh;
        result.brepPresent = record.result && record.result->brep &&
                             record.result->brep->present();
        result.brepValid = record.result && record.result->brep &&
                           record.result->brep->valid();
        result.brepClosed = record.result && record.result->brep &&
                            record.result->brep->closed();
        result.brepReady = record.result && brep_ready(record.result->brep);
        if (record.result && record.result->brep) {
            result.brepVolumeMm3 = record.result->brep->volume_mm3();
            result.brepSurfaceAreaMm2 = record.result->brep->surface_area_mm2();
            result.brepSolidCount = record.result->brep->solid_count();
            result.brepFaceCount = record.result->brep->face_count();
        }
        result.textureAttempted = record.textureAttempted;
        result.topTextureAvailable = record.surfaces.topAvailable;
        result.bottomTextureAvailable = record.surfaces.bottomAvailable;
        result.textureAvailable =
            result.topTextureAvailable && result.bottomTextureAvailable;
        result.textureDegraded =
            result.textureAttempted && !result.textureAvailable;
        result.pixelsPerMm = record.surfaces.pixelsPerMm;
        result.state = result.building ? QStringLiteral("building") : record.state;
        result.error = record.error;
        result.label = QStringLiteral("板体实体 · %1").arg(record.stepName);
        result.thicknessMm = record.result && std::isfinite(record.result->thickness.value_mm)
                                 ? record.result->thickness.value_mm
                                 : record.parameters.thickness.value_mm.value_or(
                                       record.parameters.thickness.preview_mm);

        if (result.building) {
            result.status = QStringLiteral("正在构建 OCCT 实体、显示网格与双面贴图…");
        } else if (record.state == QStringLiteral("ready")) {
            result.status = record.status.isEmpty() ? QStringLiteral("就绪") : record.status;
        } else if (record.state == QStringLiteral("preview")) {
            result.status = record.status.isEmpty() ? QStringLiteral("预览") : record.status;
            result.preview = true;
        } else if (record.state == QStringLiteral("stale")) {
            result.status = record.status.isEmpty() ? QStringLiteral("待更新") : record.status;
            result.stale = true;
        } else if (record.state == QStringLiteral("sourceMissing")) {
            result.status = record.status.isEmpty() ? QStringLiteral("来源缺失") : record.status;
            result.sourceMissing = true;
        } else if (record.state == QStringLiteral("error")) {
            result.status = record.status.isEmpty() ? QStringLiteral("构建失败") : record.status;
        } else {
            result.status = record.status.isEmpty() ? QStringLiteral("未加载") : record.status;
        }
        if (record.result && record.result->thickness.preview)
            result.preview = true;
        return result;
    }

    QVariantMap properties(const Record& record) const {
        auto info = snapshot(record);
        QVariantMap result{
            {QStringLiteral("key"), info.key},
            {QStringLiteral("step"), info.stepName},
            {QStringLiteral("stepName"), info.stepName},
            {QStringLiteral("state"), info.state},
            {QStringLiteral("status"), info.status},
            {QStringLiteral("error"), info.error},
            {QStringLiteral("busy"), info.building},
            {QStringLiteral("meshReady"), info.meshReady},
            {QStringLiteral("brepPresent"), info.brepPresent},
            {QStringLiteral("brepValid"), info.brepValid},
            {QStringLiteral("brepClosed"), info.brepClosed},
            {QStringLiteral("brepReady"), info.brepReady},
            {QStringLiteral("preview"), info.preview},
            {QStringLiteral("stale"), info.stale},
            {QStringLiteral("sourceMissing"), info.sourceMissing},
            {QStringLiteral("thicknessMm"), info.thicknessMm},
            {QStringLiteral("algorithmVersion"), record.algorithmVersion},
            {QStringLiteral("currentAlgorithmVersion"), board3d_algorithm_version()},
        };
        result.insert(QStringLiteral("textureAttempted"), info.textureAttempted);
        result.insert(QStringLiteral("textureAvailable"), info.textureAvailable);
        result.insert(QStringLiteral("topTextureAvailable"),
                      info.topTextureAvailable);
        result.insert(QStringLiteral("bottomTextureAvailable"),
                      info.bottomTextureAvailable);
        result.insert(QStringLiteral("textureDegraded"), info.textureDegraded);
        result.insert(QStringLiteral("textureCached"),
                      info.topTextureAvailable || info.bottomTextureAvailable);
        result.insert(QStringLiteral("textureCacheBytes"),
                      texture_bytes(record.surfaces));
        result.insert(QStringLiteral("brepStatus"),
                      !info.brepPresent
                          ? QStringLiteral("未生成")
                          : (info.brepReady ? QStringLiteral("有效且闭合")
                                            : QStringLiteral("无效")));
        QString textureStatus = QStringLiteral("未生成");
        if (info.textureAttempted) {
            if (info.topTextureAvailable && info.bottomTextureAvailable)
                textureStatus = QStringLiteral("双面贴图");
            else if (info.topTextureAvailable)
                textureStatus = QStringLiteral("顶层贴图（底层降级）");
            else if (info.bottomTextureAvailable)
                textureStatus = QStringLiteral("底层贴图（顶层降级）");
            else
                textureStatus = QStringLiteral("单色降级");
        }
        result.insert(QStringLiteral("textureStatus"), textureStatus);
        result.insert(QStringLiteral("texturePixelsPerMm"), info.pixelsPerMm);
        if (record.result) {
            const auto& build = *record.result;
            result.insert(QStringLiteral("thicknessPreview"), build.thickness.preview);
            result.insert(QStringLiteral("thicknessConfirmed"), build.thickness.confirmed);
            result.insert(QStringLiteral("thicknessSource"),
                          QString::fromStdString(build.thickness.source_detail));
            result.insert(QStringLiteral("thicknessMode"),
                          build.thickness.source == board3d::ThicknessSource::Step
                              ? QStringLiteral("源 Step")
                              : (build.thickness.source ==
                                         board3d::ThicknessSource::UserOverride
                                     ? QStringLiteral("用户确认")
                                     : QStringLiteral("预览")));
            result.insert(QStringLiteral("vertices"),
                          QVariant::fromValue<qulonglong>(build.stats.vertices));
            result.insert(QStringLiteral("indices"),
                          QVariant::fromValue<qulonglong>(build.stats.indices));
            result.insert(QStringLiteral("triangles"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.indices / 3));
            result.insert(QStringLiteral("topTriangles"),
                          QVariant::fromValue<qulonglong>(build.stats.top_triangles));
            result.insert(QStringLiteral("bottomTriangles"),
                          QVariant::fromValue<qulonglong>(build.stats.bottom_triangles));
            result.insert(QStringLiteral("wallTriangles"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.wall_triangles));
            result.insert(QStringLiteral("meshGroups"),
                          QVariant::fromValue<qulonglong>(build.stats.mesh_groups));
            result.insert(QStringLiteral("profileSurfaces"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.profile_surfaces));
            result.insert(QStringLiteral("drillRecords"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.drill_records));
            result.insert(QStringLiteral("routLayers"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.rout_layers));
            result.insert(QStringLiteral("resolvedRoutFeatures"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.resolved_rout_features));
            result.insert(QStringLiteral("unhandledRoutFeatures"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.unhandled_rout_features));
            result.insert(QStringLiteral("routProfileEvidenceLayers"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.rout_profile_evidence_layers));
            result.insert(QStringLiteral("resolvedThroughHoles"),
                          QVariant::fromValue<qulonglong>(build.stats.resolved_through_holes));
            result.insert(QStringLiteral("resolvedThroughSlots"),
                          QVariant::fromValue<qulonglong>(build.stats.resolved_through_slots));
            result.insert(QStringLiteral("resolvedBlindHoles"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.resolved_blind_holes));
            result.insert(QStringLiteral("resolvedBuriedHoles"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.resolved_buried_holes));
            result.insert(QStringLiteral("resolvedFiniteDepthSlots"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.resolved_finite_depth_slots));
            result.insert(QStringLiteral("skippedDrills"),
                          QVariant::fromValue<qulonglong>(build.stats.skipped_drills));
            result.insert(QStringLiteral("duplicateDrillsMerged"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.duplicate_drills_merged));
            result.insert(QStringLiteral("elapsedMs"), build.stats.elapsed_ms);
            result.insert(QStringLiteral("degenerateTriangles"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.degenerate_triangles));
            result.insert(QStringLiteral("closedManifold"),
                          build.mesh && build.mesh->closed_manifold);
            result.insert(QStringLiteral("brepWireCount"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.brep_wire_count));
            result.insert(QStringLiteral("brepShellCount"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.brep_shell_count));
            result.insert(QStringLiteral("brepEdgeCount"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.brep_edge_count));
            result.insert(QStringLiteral("brepBadEdgeCount"),
                          QVariant::fromValue<qulonglong>(
                              build.stats.brep_bad_edge_count));
            result.insert(QStringLiteral("brepAnalyzerSkipped"),
                          build.stats.brep_analyzer_skipped);
            result.insert(QStringLiteral("usedDelabellaMesh"),
                          build.stats.used_delabella_mesh);
            if (build.brep) {
                result.insert(QStringLiteral("brepVolumeMm3"),
                              build.brep->volume_mm3());
                result.insert(QStringLiteral("brepSurfaceAreaMm2"),
                              build.brep->surface_area_mm2());
                result.insert(QStringLiteral("brepSolidCount"),
                              QVariant::fromValue<qulonglong>(
                                  build.brep->solid_count()));
                result.insert(QStringLiteral("brepFaceCount"),
                              QVariant::fromValue<qulonglong>(
                                  build.brep->face_count()));
            }
            result.insert(QStringLiteral("diagnostics"), diagnostics_text(build.diagnostics));
            result.insert(QStringLiteral("textureSize"),
                          QVariant::fromValue(record.surfaces.size));
            result.insert(QStringLiteral("textureDiagnostics"),
                          record.surfaces.diagnostics.join(QLatin1Char('\n')));
            QStringList allDiagnostics;
            const auto meshDiagnostics = diagnostics_text(build.diagnostics);
            if (!meshDiagnostics.isEmpty())
                allDiagnostics.push_back(QStringLiteral("网格：\n") + meshDiagnostics);
            if (!record.surfaces.diagnostics.isEmpty()) {
                allDiagnostics.push_back(
                    QStringLiteral("外观：\n") +
                    record.surfaces.diagnostics.join(QLatin1Char('\n')));
            }
            result.insert(QStringLiteral("allDiagnostics"),
                          allDiagnostics.join(QLatin1Char('\n')));
        }
        return result;
    }

    void clearPrompt() {
        if (!prompt.visible)
            return;
        prompt = {};
        owner->thicknessPromptChanged();
    }

    void setPrompt(const Record& record, const board3d::BoardBuildInput& input) {
        prompt.visible = true;
        prompt.key = record.key;
        prompt.step = record.step;
        prompt.stepName = record.stepName;
        prompt.source = QString::fromStdString(input.thickness_source);
        if (prompt.source.isEmpty())
            prompt.source = QStringLiteral("当前 Step 未提供可确认板厚");
        prompt.reason = QStringLiteral("为保证板体厚度可信，请确认输入值或显式使用预览厚度。");
        prompt.suggestedMm = std::isfinite(input.thickness_mm) && input.thickness_mm > 0.0
                                 ? input.thickness_mm
                                 : board3d::kDefaultThicknessMm;
        owner->thicknessPromptChanged();
    }

    void activate(Record& record, bool openRequested) {
        if (!openRequested)
            return;
        const bool focusAllowed = projectActive() && currentStep() == record.step;
        if (focusAllowed) {
            activeKey = record.key;
            owner->activeModelChanged();
        }
        owner->modelPresented(record.key, focusAllowed);
    }

    void startBuild(const QString& key, BoardModelParameters parameters, bool openOnSuccess) {
        if (watcher || pending || !document) {
            owner->logMessage(QStringLiteral("警告"),
                              QStringLiteral("当前工程已有板体任务，请等待完成。"));
            return;
        }
        auto* record = recordFor(key);
        if (!record || !record->step.valid()) {
            owner->logMessage(QStringLiteral("错误"), QStringLiteral("板体模型来源 Step 无效。"));
            return;
        }
        if (parameters.thickness.value_mm &&
            (!std::isfinite(*parameters.thickness.value_mm) ||
             *parameters.thickness.value_mm <= 0.0)) {
            owner->logMessage(QStringLiteral("错误"), QStringLiteral("板厚输入无效。"));
            return;
        }
        if (!std::isfinite(parameters.thickness.preview_mm) ||
            parameters.thickness.preview_mm <= 0.0) {
            owner->logMessage(QStringLiteral("错误"), QStringLiteral("预览板厚输入无效。"));
            return;
        }
        board3d::BoardBuildInput input;
        view::BoardSurfaceInput surfaceInput;
        {
            const auto view = document->read();
            input = board3d::capture_input(view, record->step, documentSession.toStdString());
            if (input.capture_ok)
                surfaceInput = view::capture_board_surface_input(view, record->step);
        }
        if (!input.capture_ok) {
            record->state = QStringLiteral("error");
            record->status = QStringLiteral("无法读取 Step");
            record->error = diagnostics_text(input.diagnostics);
            owner->modelsChanged();
            owner->logMessage(QStringLiteral("错误"),
                              record->error.isEmpty()
                                  ? QStringLiteral("无法读取当前 ODB++ Step。")
                                  : record->error);
            return;
        }

        if (parameters.thickness.mode == board3d::ThicknessMode::Auto &&
            (!input.thickness_confirmed || !std::isfinite(input.thickness_mm) ||
             input.thickness_mm <= 0.0)) {
            setPrompt(*record, input);
            return;
        }

        input.request_generation = ++nextRequestGeneration;
        Pending request;
        request.generation = input.request_generation;
        request.session = documentSession;
        request.key = key;
        request.step = record->step;
        request.stepName = record->stepName;
        request.revision = input.source_revision;
        request.contentFingerprint = input.content_fingerprint;
        request.parameters = parameters;
        request.openOnSuccess = openOnSuccess;
        request.focusEpoch = focusEpoch();

        board3d::BoardBuildOptions options;
        options.thickness = parameters.thickness;
        auto cancelled = std::make_shared<std::atomic_bool>(false);
        pending = request;
        cancelledFlag = cancelled;
        watcher = new QFutureWatcher<BuildOutput>(owner);
        QObject::connect(watcher, &QFutureWatcher<BuildOutput>::finished,
                         owner, [owner = owner] { owner->finishBuild(); });

        const auto builder = buildFunction;
        const auto renderSurfaces = surfaceFunction;
        auto future = QtConcurrent::run(
            [builder, input = std::move(input), surfaceInput = std::move(surfaceInput),
             renderSurfaces, options, cancelled]() mutable {
                BuildOutput output;
                const board3d::CancelCheck cancel = [cancelled] {
                    return cancelled->load(std::memory_order_relaxed);
                };
                try {
                    output.board = builder(input, options, cancel);
                } catch (const std::exception& exception) {
                    output.board.status = board3d::BoardBuildStatus::Failed;
                    output.board.input =
                        std::make_shared<const board3d::BoardBuildInput>(input);
                    output.board.diagnostics.push_back({
                        board3d::DiagnosticSeverity::Error,
                        board3d::DiagnosticCode::MeshInvalid,
                        exception.what(),
                        std::nullopt,
                    });
                } catch (...) {
                    output.board.status = board3d::BoardBuildStatus::Failed;
                    output.board.input =
                        std::make_shared<const board3d::BoardBuildInput>(input);
                    output.board.diagnostics.push_back({
                        board3d::DiagnosticSeverity::Error,
                        board3d::DiagnosticCode::MeshInvalid,
                        "unknown board build exception",
                        std::nullopt,
                    });
                }

                if (output.board.success && output.board.mesh &&
                    brep_ready(output.board.brep) &&
                    !cancelled->load(std::memory_order_relaxed)) {
                    output.textureAttempted = true;
                    surfaceInput.mesh = output.board.mesh;
                    try {
                        if (!cancelled->load(std::memory_order_relaxed))
                            output.surfaces = renderSurfaces(surfaceInput, cancel);
                    } catch (const std::exception& exception) {
                        output.surfaces.diagnostics = surfaceInput.diagnostics;
                        output.surfaces.diagnostics.push_back(
                            QStringLiteral("双面贴图后台异常：%1")
                                .arg(QString::fromUtf8(exception.what())));
                    } catch (...) {
                        output.surfaces.diagnostics = surfaceInput.diagnostics;
                        output.surfaces.diagnostics.push_back(
                            QStringLiteral("双面贴图后台发生未知异常"));
                    }
                }
                return output;
            });
        watcher->setFuture(future);
        owner->busyChanged();
        owner->modelsChanged();
        owner->logMessage(QStringLiteral("信息"),
                          QStringLiteral("开始构建板体网格与双面贴图 · %1")
                              .arg(record->stepName));
    }

    void rejectStepExport(const QString& key, const QString& path,
                          const QString& message) {
        lastStepExportMessage = message;
        owner->stepExportChanged();
        owner->logMessage(QStringLiteral("错误"), message);
        owner->stepExportFinished(key, path, false, message, 0);
    }

    BoardModelController* owner = nullptr;
    std::shared_ptr<db::PcbDocument> document;
    QString sourcePath;
    QString documentSession;
    QString sourceFingerprint;
    BoardModelManifestStore manifestStore;
    BuildFunction buildFunction;
    SurfaceFunction surfaceFunction;
    StepExportFunction stepExportFunction;
    std::function<bool()> activeProvider;
    std::function<db::EntityId()> currentStepProvider;
    std::function<quint64()> focusEpochProvider;
    QVector<Record> records;
    QString activeKey;
    Prompt prompt;
    std::optional<Pending> pending;
    std::shared_ptr<std::atomic_bool> cancelledFlag;
    QFutureWatcher<BuildOutput>* watcher = nullptr;
    std::optional<ExportPending> exportPending;
    QFutureWatcher<StepExportOutput>* exportWatcher = nullptr;
    uint64_t nextRequestGeneration = 0;
    uint64_t nextExportGeneration = 0;
    QString lastStepExportPath;
    QString lastStepExportMessage;
    qint64 lastStepExportBytes = 0;
    bool persistenceEnabled = true;
    bool closing = false;
};

BoardModelController::BoardModelController(std::shared_ptr<db::PcbDocument> document,
                                           QString sourcePath, QString manifestRoot,
                                           QObject* parent)
    : QObject(parent),
      impl_(std::make_unique<Impl>(this, std::move(document), std::move(sourcePath),
                                   std::move(manifestRoot))) {}

BoardModelController::~BoardModelController() {
    shutdown();
}

void BoardModelController::setPersistenceEnabled(bool enabled) {
    impl_->persistenceEnabled = enabled;
}

void BoardModelController::setManifestRoot(const QString& rootDirectory) {
    impl_->manifestStore.setRootDirectory(rootDirectory);
}

void BoardModelController::setBuildFunctionForTests(BuildFunction buildFunction) {
    if (impl_->busy())
        return;
    if (buildFunction)
        impl_->buildFunction = std::move(buildFunction);
}

void BoardModelController::setSurfaceFunctionForTests(SurfaceFunction surfaceFunction) {
    if (impl_->busy())
        return;
    if (surfaceFunction)
        impl_->surfaceFunction = std::move(surfaceFunction);
}

void BoardModelController::setStepExportFunctionForTests(
    StepExportFunction exportFunction) {
    if (impl_->exportBusy())
        return;
    if (exportFunction)
        impl_->stepExportFunction = std::move(exportFunction);
}

void BoardModelController::setActiveProvider(std::function<bool()> provider) {
    impl_->activeProvider = std::move(provider);
}

void BoardModelController::setCurrentStepProvider(
    std::function<db::EntityId()> provider) {
    impl_->currentStepProvider = std::move(provider);
}

void BoardModelController::setFocusEpochProvider(
    std::function<quint64()> provider) {
    impl_->focusEpochProvider = std::move(provider);
}

void BoardModelController::reloadManifest() {
    impl_->records.clear();
    impl_->activeKey.clear();
    impl_->prompt = {};
    if (!impl_->document || impl_->closing || !impl_->persistenceEnabled)
        return;

    QHash<QString, db::EntityId> steps;
    QString currentSourceFingerprint;
    {
        const auto view = impl_->document->read();
        if (!view.valid())
            return;
        impl_->documentSession = QString::fromStdString(impl_->document->session_id());
        currentSourceFingerprint = fingerprint_text(view);
        if (const auto* ids = view.by_type(db::EntityType::StepDefinition)) {
            for (const auto id : *ids) {
                if (const auto* definition = view.find<db::StepDefinition>(id)) {
                    const auto name = QString::fromStdString(definition->name);
                    if (!steps.contains(name))
                        steps.insert(name, id);
                }
            }
        }
    }
    impl_->sourceFingerprint = currentSourceFingerprint;
    const auto loaded = impl_->manifestStore.load(
        impl_->sourcePath, impl_->sourceFingerprint);
    if (loaded.status == ManifestLoadStatus::NotFound) {
        Q_EMIT modelsChanged();
        return;
    }
    if (loaded.status == ManifestLoadStatus::Corrupt) {
        Q_EMIT logMessage(QStringLiteral("警告"),
                          QStringLiteral("%1；2D 数据不受影响。").arg(loaded.error));
        Q_EMIT modelsChanged();
        return;
    }

    for (const auto& entry : loaded.manifest.models) {
        Impl::Record record;
        record.stepName = entry.stepName;
        record.parameters = entry.parameters;
        record.algorithmVersion = entry.algorithmVersion;
        record.createdAt = entry.createdAt;
        record.updatedAt = entry.updatedAt;
        record.persisted = true;
        record.step = steps.value(entry.stepName);
        record.key = impl_->keyForStep(record.step, record.stepName);
        if (!record.step.valid()) {
            record.state = QStringLiteral("sourceMissing");
            record.status = QStringLiteral("当前 ODB++ 中找不到 Step");
            record.sourceMissing = true;
        } else if (record.algorithmVersion != board3d_algorithm_version()) {
            record.state = QStringLiteral("stale");
            record.status = QStringLiteral("算法版本已更新，打开时重建");
        } else if (!loaded.manifest.sourceFingerprint.isEmpty() &&
                   !impl_->sourceFingerprint.isEmpty() &&
                   loaded.manifest.sourceFingerprint != impl_->sourceFingerprint) {
            record.state = QStringLiteral("stale");
            record.status = QStringLiteral("源数据已变化，打开时重建");
        } else {
            record.state = QStringLiteral("notLoaded");
            record.status = QStringLiteral("首次打开时重建");
        }
        impl_->records.push_back(std::move(record));
    }
    Q_EMIT modelsChanged();
}

void BoardModelController::requestCreate(db::EntityId step) {
    if (!impl_->document || !step.valid()) {
        Q_EMIT logMessage(QStringLiteral("错误"), QStringLiteral("当前没有可建模的 ODB++ Step。"));
        return;
    }
    if (impl_->busy()) {
        Q_EMIT logMessage(QStringLiteral("警告"), QStringLiteral("当前工程正在构建板体。"));
        return;
    }

    board3d::BoardBuildInput input;
    QString capturedStepName;
    {
        const auto view = impl_->document->read();
        input = board3d::capture_input(view, step, impl_->documentSession.toStdString());
        capturedStepName = step_name(view, step);
    }
    if (!input.capture_ok) {
        auto* record = impl_->recordForStep(step);
        if (!record) {
            Impl::Record created;
            created.step = step;
            created.stepName = input.step_name.empty() ? capturedStepName
                                                       : QString::fromStdString(input.step_name);
            created.key = impl_->keyForStep(step, created.stepName);
            created.state = QStringLiteral("error");
            created.status = QStringLiteral("输入采集失败");
            created.error = diagnostics_text(input.diagnostics);
            created.algorithmVersion = board3d_algorithm_version();
            created.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
            impl_->records.push_back(std::move(created));
            Q_EMIT modelsChanged();
        } else {
            record->state = QStringLiteral("error");
            record->status = QStringLiteral("输入采集失败");
            record->error = diagnostics_text(input.diagnostics);
            Q_EMIT modelsChanged();
        }
        Q_EMIT logMessage(QStringLiteral("错误"),
                          input.diagnostics.empty()
                              ? QStringLiteral("无法采集板体输入。")
                              : diagnostics_text(input.diagnostics));
        return;
    }

    auto* record = impl_->recordForStep(step);
    if (record) {
        Q_EMIT logMessage(
            QStringLiteral("信息"),
            QStringLiteral("按“创建3D模型”命令重新构建 · %1")
                .arg(record->stepName));
        impl_->startBuild(record->key, record->parameters, true);
        return;
    }

    Impl::Record created;
    created.step = step;
    created.stepName = input.step_name.empty() ? capturedStepName
                                               : QString::fromStdString(input.step_name);
    created.key = impl_->keyForStep(step, created.stepName);
    created.state = QStringLiteral("notLoaded");
    created.status = QStringLiteral("等待板厚参数");
    created.error = diagnostics_text(input.diagnostics);
    created.algorithmVersion = board3d_algorithm_version();
    created.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    impl_->records.push_back(std::move(created));
    record = impl_->recordForStep(step);
    Q_EMIT modelsChanged();

    if (input.thickness_confirmed && std::isfinite(input.thickness_mm) &&
        input.thickness_mm > 0.0) {
        BoardModelParameters parameters;
        parameters.thickness.mode = board3d::ThicknessMode::Auto;
        impl_->startBuild(record->key, parameters, true);
        return;
    }

    impl_->setPrompt(*record, input);
}

void BoardModelController::submitThickness(double thicknessMm, bool preview) {
    if (!impl_->prompt.visible) {
        Q_EMIT logMessage(QStringLiteral("警告"), QStringLiteral("当前没有待确认的板厚输入。"));
        return;
    }
    if (!std::isfinite(thicknessMm) || thicknessMm <= 0.0) {
        Q_EMIT logMessage(QStringLiteral("错误"), QStringLiteral("板厚必须是有限正数。"));
        return;
    }

    auto* record = impl_->recordFor(impl_->prompt.key);
    if (!record) {
        impl_->clearPrompt();
        Q_EMIT logMessage(QStringLiteral("错误"), QStringLiteral("板体模型已不存在。"));
        return;
    }
    BoardModelParameters parameters;
    if (preview) {
        parameters.thickness.mode = board3d::ThicknessMode::Preview;
        parameters.thickness.preview_mm = thicknessMm;
    } else {
        parameters.thickness.mode = board3d::ThicknessMode::Override;
        parameters.thickness.value_mm = thicknessMm;
    }
    const auto key = record->key;
    impl_->clearPrompt();
    impl_->startBuild(key, parameters, true);
}

void BoardModelController::cancelThicknessPrompt() {
    if (!impl_->prompt.visible)
        return;
    if (auto* record = impl_->recordFor(impl_->prompt.key)) {
        if (!record->persisted && !record->result) {
            const auto key = record->key;
            for (int index = 0; index < impl_->records.size(); ++index) {
                if (impl_->records[index].key == key) {
                    impl_->records.removeAt(index);
                    break;
                }
            }
            Q_EMIT modelsChanged();
        }
    }
    impl_->prompt = {};
    Q_EMIT thicknessPromptChanged();
}

bool BoardModelController::openModel(const QString& key) {
    auto* record = impl_->recordFor(key);
    if (!record) {
        Q_EMIT logMessage(QStringLiteral("错误"), QStringLiteral("板体模型不存在。"));
        return false;
    }
    if ((!record->result || !record->result->mesh ||
         !brep_ready(record->result->brep)) &&
        (record->sourceMissing || !record->step.valid())) {
        Q_EMIT logMessage(QStringLiteral("错误"),
                          QStringLiteral("板体来源 Step 已缺失，可删除该模型。"));
        return false;
    }

    // Opening or restoring a View is a presentation-only operation. OCCT,
    // mesh, and retained surface pixels are never rebuilt from this path.
    if (record->result && record->result->mesh &&
        brep_ready(record->result->brep)) {
        impl_->activate(*record, true);
        return true;
    }
    Q_EMIT logMessage(
        QStringLiteral("信息"),
        QStringLiteral("板体模型尚未构建；请使用“工具 → 创建3D模型”生成 · %1")
            .arg(record->stepName));
    return false;
}

bool BoardModelController::selectModel(const QString& key) {
    auto* record = impl_->recordFor(key);
    if (!record || !record->result || !record->result->mesh ||
        record->sourceMissing || !record->step.valid()) {
        return false;
    }
    const bool changed = impl_->activeKey != key;
    impl_->activeKey = key;
    if (changed)
        Q_EMIT activeModelChanged();
    return true;
}

void BoardModelController::setCurrentStep(db::EntityId step) {
    if (impl_->closing || impl_->activeKey.isEmpty())
        return;
    auto* record = impl_->recordFor(impl_->activeKey);
    if (!record || record->step == step)
        return;
    impl_->activeKey.clear();
    Q_EMIT activeModelChanged();
}

bool BoardModelController::deleteModel(const QString& key) {
    int index = -1;
    for (int current = 0; current < impl_->records.size(); ++current) {
        if (impl_->records[current].key == key) {
            index = current;
            break;
        }
    }
    if (index < 0)
        return false;

    auto removed = impl_->records.takeAt(index);
    if (!impl_->saveManifest()) {
        impl_->records.insert(index, std::move(removed));
        Q_EMIT logMessage(QStringLiteral("错误"),
                          QStringLiteral("3D 模型清单保存失败，删除已回滚。"));
        return false;
    }
    if (impl_->pending && impl_->pending->key == key) {
        if (impl_->cancelledFlag)
            impl_->cancelledFlag->store(true, std::memory_order_relaxed);
        impl_->pending->generation = kDiscardGeneration;
    }
    if (impl_->activeKey == key) {
        impl_->activeKey.clear();
        Q_EMIT activeModelChanged();
    }
    Q_EMIT modelsChanged();
    Q_EMIT logMessage(QStringLiteral("信息"), QStringLiteral("已删除板体模型。"));
    return true;
}

bool BoardModelController::exportModelStep(
    const QString& key, const std::filesystem::path& targetPath) {
    const auto targetText = display_path(targetPath);
    if (impl_->closing) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("工程正在关闭，STEP 导出未启动。"));
        return false;
    }
    if (impl_->exportBusy()) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("当前工程已有 STEP 导出任务，请等待完成。"));
        return false;
    }

    const auto* record = impl_->recordFor(key);
    if (!record) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("找不到要导出的 3D 板体模型。"));
        return false;
    }
    if (record->state == QStringLiteral("error")) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("3D 模型处于错误状态，不能导出 STEP。"
                           "请使用“工具 → 创建3D模型”重新构建。"));
        return false;
    }
    if (record->sourceMissing || !record->step.valid()) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("3D 模型的来源 Step 已缺失，不能导出 STEP。"));
        return false;
    }
    if (!impl_->canExportStep(record)) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("模型没有有效且闭合的 OCCT B-Rep，不能导出 STEP。"));
        return false;
    }
    if (targetPath.empty()) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("STEP 导出路径为空，请选择一个本地文件名。"));
        return false;
    }
    if (!impl_->sourcePath.isEmpty() &&
        same_file_path(targetPath,
                       std::filesystem::path(impl_->sourcePath.toStdWString()))) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("STEP 导出目标不能覆盖当前工程的 ODB++ 源路径。"));
        return false;
    }
    std::error_code pathError;
    if (std::filesystem::is_directory(targetPath, pathError)) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("STEP 导出目标是目录，请选择文件路径。"));
        return false;
    }
    if (targetPath.filename().empty()) {
        impl_->rejectStepExport(
            key, targetText,
            QStringLiteral("STEP 导出路径缺少文件名，请选择文件路径。"));
        return false;
    }

    Impl::ExportPending request;
    request.generation = ++impl_->nextExportGeneration;
    request.key = record->key;
    request.stepName = record->stepName;
    request.targetPath = targetPath;
    request.displayPath = targetText;
    request.brep = record->result->brep;
    request.stale = record->state == QStringLiteral("stale");
    impl_->exportPending = request;
    impl_->lastStepExportMessage =
        request.stale
            ? QStringLiteral("正在导出上次构建的 STEP · %1")
                  .arg(record->stepName)
            : QStringLiteral("正在导出 STEP · %1").arg(record->stepName);

    auto* watcher = new QFutureWatcher<Impl::StepExportOutput>(this);
    impl_->exportWatcher = watcher;
    QObject::connect(watcher, &QFutureWatcher<Impl::StepExportOutput>::finished,
                     this, [this] { finishStepExport(); });

    const auto exporter = impl_->stepExportFunction;
    auto future = QtConcurrent::run(
        [exporter, brep = std::move(request.brep),
         targetPath = std::move(request.targetPath)]() mutable {
            Impl::StepExportOutput output;
            try {
                const auto exported = exporter(*brep, targetPath);
                output.success = exported.success;
                output.error = QString::fromUtf8(exported.error.c_str());
                output.byteCount = static_cast<qint64>(exported.byte_count);
            } catch (const std::exception& exception) {
                output.error =
                    QStringLiteral("STEP 导出后台异常：%1")
                        .arg(QString::fromUtf8(exception.what()));
            } catch (...) {
                output.error = QStringLiteral("STEP 导出后台发生未知异常。");
            }
            return output;
        });
    watcher->setFuture(future);
    Q_EMIT stepExportChanged();
    if (request.stale) {
        Q_EMIT logMessage(
            QStringLiteral("警告"),
            QStringLiteral("3D 模型已过期，导出的 STEP 将保留上次成功构建的几何；"
                           "如需包含最新源数据，请先使用“工具 → 创建3D模型”。"));
    }
    Q_EMIT logMessage(
        QStringLiteral("信息"),
        QStringLiteral("开始导出 STEP · %1 · %2")
            .arg(record->stepName, request.displayPath));
    return true;
}

void BoardModelController::documentChanged(db::RevisionId revision) {
    Q_UNUSED(revision);
    if (!impl_->document || impl_->closing)
        return;
    {
        const auto view = impl_->document->read();
        if (!view.valid())
            return;
        impl_->sourceFingerprint = fingerprint_text(view);
        for (auto& record : impl_->records) {
            if (!record.persisted && !record.result)
                continue;
            if (!view.find<db::StepDefinition>(record.step)) {
                record.state = QStringLiteral("sourceMissing");
                record.status = QStringLiteral("当前 ODB++ 中找不到 Step");
                record.sourceMissing = true;
            } else {
                record.state = QStringLiteral("stale");
                record.status =
                    QStringLiteral("工程已修改，下次创建3D模型时更新");
                record.sourceMissing = false;
            }
        }
    }
    Q_EMIT modelsChanged();
}

void BoardModelController::shutdown() {
    if (!impl_ || impl_->closing)
        return;
    impl_->closing = true;
    ++impl_->nextRequestGeneration;
    ++impl_->nextExportGeneration;
    if (impl_->cancelledFlag)
        impl_->cancelledFlag->store(true, std::memory_order_relaxed);
    if (impl_->watcher) {
        disconnect(impl_->watcher, nullptr, this, nullptr);
        impl_->watcher->deleteLater();
        impl_->watcher = nullptr;
    }
    impl_->pending.reset();
    impl_->cancelledFlag.reset();
    if (impl_->exportWatcher) {
        disconnect(impl_->exportWatcher, nullptr, this, nullptr);
        impl_->exportWatcher->deleteLater();
        impl_->exportWatcher = nullptr;
    }
    impl_->exportPending.reset();
    impl_->prompt = {};
    impl_->activeKey.clear();
}

QString BoardModelController::activeKey() const {
    return impl_->activeKey;
}

bool BoardModelController::busy() const {
    return impl_->watcher != nullptr || impl_->pending.has_value();
}

bool BoardModelController::canExportStep(const QString& key) const {
    return impl_->canExportStep(impl_->recordFor(key));
}

bool BoardModelController::exportBusy() const {
    return impl_->exportBusy();
}

QString BoardModelController::lastStepExportPath() const {
    return impl_->lastStepExportPath;
}

QString BoardModelController::lastStepExportMessage() const {
    return impl_->lastStepExportMessage;
}

qint64 BoardModelController::lastStepExportBytes() const {
    return impl_->lastStepExportBytes;
}

bool BoardModelController::thicknessRequired() const {
    return impl_->prompt.visible;
}

QVariantMap BoardModelController::thicknessPrompt() const {
    if (!impl_->prompt.visible)
        return {};
    return {
        {QStringLiteral("visible"), true},
        {QStringLiteral("key"), impl_->prompt.key},
        {QStringLiteral("stepName"), impl_->prompt.stepName},
        {QStringLiteral("suggestedMm"), impl_->prompt.suggestedMm},
        {QStringLiteral("source"), impl_->prompt.source},
        {QStringLiteral("reason"), impl_->prompt.reason},
    };
}

QList<BoardModelController::Snapshot> BoardModelController::snapshots() const {
    QList<Snapshot> result;
    for (const auto& record : impl_->records)
        result.push_back(impl_->snapshot(record));
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.stepName != rhs.stepName)
            return lhs.stepName < rhs.stepName;
        return lhs.key < rhs.key;
    });
    return result;
}

BoardModelController::Snapshot BoardModelController::snapshot(const QString& key) const {
    if (const auto* record = impl_->recordFor(key))
        return impl_->snapshot(*record);
    return {};
}

BoardModelController::Snapshot BoardModelController::snapshotForStep(db::EntityId step) const {
    if (const auto* record = impl_->recordForStep(step))
        return impl_->snapshot(*record);
    return {};
}

QVariantMap BoardModelController::properties(const QString& key) const {
    const auto* record = impl_->recordFor(key);
    return record ? impl_->properties(*record) : QVariantMap{};
}

db::EntityId BoardModelController::stepForKey(const QString& key) const {
    const auto* record = impl_->recordFor(key);
    return record ? record->step : db::EntityId{};
}

QString BoardModelController::keyForStep(db::EntityId step) const {
    const auto* record = impl_->recordForStep(step);
    if (record)
        return record->key;
    if (!impl_->document)
        return impl_->keyForStep(step, {});
    const auto view = impl_->document->read();
    return impl_->keyForStep(step, step_name(view, step));
}

board3d::BoardMeshPtr BoardModelController::meshFor(const QString& key) const {
    const auto* record = impl_->recordFor(key);
    if (!record || !record->result)
        return {};
    return record->result->mesh;
}

view::BoardSurfaceImages BoardModelController::surfacesFor(
    const QString& key) const {
    const auto* record = impl_->recordFor(key);
    return record ? record->surfaces : view::BoardSurfaceImages{};
}

board3d::BoardMeshPtr BoardModelController::activeMesh() const {
    return meshFor(impl_->activeKey);
}

view::BoardSurfaceImages BoardModelController::activeSurfaces() const {
    return surfacesFor(impl_->activeKey);
}

void BoardModelController::finishBuild() {
    auto* completedWatcher = impl_->watcher;
    if (!completedWatcher || !impl_->pending)
        return;
    const auto request = *impl_->pending;

    Impl::BuildOutput completed;
    try {
        completed = completedWatcher->result();
    } catch (const std::exception& exception) {
        completed.board.status = board3d::BoardBuildStatus::Failed;
        completed.board.diagnostics.push_back({
            board3d::DiagnosticSeverity::Error,
            board3d::DiagnosticCode::MeshInvalid,
            exception.what(),
            std::nullopt,
        });
    } catch (...) {
        completed.board.status = board3d::BoardBuildStatus::Failed;
        completed.board.diagnostics.push_back({
            board3d::DiagnosticSeverity::Error,
            board3d::DiagnosticCode::MeshInvalid,
            "unknown board build result error",
            std::nullopt,
        });
    }
    auto result = std::move(completed.board);

    disconnect(completedWatcher, nullptr, this, nullptr);
    completedWatcher->deleteLater();
    impl_->watcher = nullptr;
    impl_->pending.reset();
    impl_->cancelledFlag.reset();
    Q_EMIT busyChanged();

    auto* record = impl_->recordFor(request.key);
    if (!record || request.generation == kDiscardGeneration) {
        Q_EMIT modelsChanged();
        return;
    }
    if (impl_->closing)
        return;

    bool documentTargetValid = false;
    bool resultIdentityValid = false;
    QString completedSourceFingerprint;
    {
        const auto view = impl_->document ? impl_->document->read() : db::ReadView{};
        documentTargetValid =
            view.valid() && impl_->currentDocumentSession() == request.session &&
            view.revision() == request.revision &&
            view.content_fingerprint() == request.contentFingerprint &&
            view.find<db::StepDefinition>(request.step);
        if (view.valid())
            completedSourceFingerprint = fingerprint_text(view);

        const bool matchingInput =
            result.input && result.input->request_generation == request.generation &&
            QString::fromStdString(result.input->document_session) == request.session &&
            result.input->step_id == request.step &&
            QString::fromStdString(result.input->step_name) == request.stepName &&
            result.input->source_revision == request.revision &&
            result.input->content_fingerprint == request.contentFingerprint;
        // 传输层异常可能没有 input，但错误文本仍属于当前请求，必须显示。
        resultIdentityValid =
            documentTargetValid && (matchingInput || (!result.input && !result.success));
    }

    if (!documentTargetValid) {
        record->state = record->result ? QStringLiteral("stale") : QStringLiteral("error");
        record->status = record->result ? QStringLiteral("工程已变化，旧模型未替换")
                                        : QStringLiteral("工程已变化，未发布结果");
        record->error = QStringLiteral("板体任务返回时，文档会话、Step 或修订已变化。");
        Q_EMIT modelsChanged();
        Q_EMIT logMessage(QStringLiteral("警告"), record->error);
        return;
    }

    if (!resultIdentityValid) {
        record->state = record->result ? QStringLiteral("stale") : QStringLiteral("error");
        record->status = record->result ? QStringLiteral("任务结果不匹配，旧模型未替换")
                                        : QStringLiteral("任务结果不匹配");
        record->error = result.input
                            ? QStringLiteral("板体任务结果与当前文档会话、Step 或修订不一致。")
                            : QStringLiteral("板体任务未返回输入快照，无法安全发布结果。");
        const auto diagnostics = diagnostics_text(result.diagnostics);
        if (!diagnostics.isEmpty())
            record->error += QLatin1Char('\n') + diagnostics;
        Q_EMIT modelsChanged();
        Q_EMIT logMessage(QStringLiteral("警告"), record->error);
        return;
    }

    if (result.success && result.mesh && !brep_ready(result.brep)) {
        result.success = false;
        result.status = board3d::BoardBuildStatus::Failed;
        result.diagnostics.push_back({
            board3d::DiagnosticSeverity::Error,
            board3d::DiagnosticCode::MeshInvalid,
            "构建成功结果缺少有效、闭合的 OCCT B-Rep",
            std::nullopt,
        });
    }

    if (!result.success || !result.reusable() || !result.mesh) {
        if (result.status == board3d::BoardBuildStatus::Cancelled) {
            if (!record->result) {
                record->state = QStringLiteral("error");
                record->status = QStringLiteral("构建已取消");
                record->error = QStringLiteral("板体构建已取消。");
            }
            Q_EMIT modelsChanged();
            Q_EMIT logMessage(QStringLiteral("信息"), QStringLiteral("板体构建已取消。"));
            return;
        }
        record->state = QStringLiteral("error");
        record->status = record->result ? QStringLiteral("构建失败，保留上次可用模型")
                                        : QStringLiteral("构建失败");
        record->error = diagnostics_text(result.diagnostics);
        if (record->error.isEmpty())
            record->error = QStringLiteral("板体构建失败，未发布网格。");
        Q_EMIT modelsChanged();
        if (record->key == impl_->activeKey)
            Q_EMIT activeModelChanged();
        Q_EMIT logMessage(QStringLiteral("错误"),
                          QStringLiteral("%1 · %2\n%3")
                              .arg(record->stepName, record->status, record->error));
        return;
    }

    record->result = std::make_shared<board3d::BoardBuildResult>(std::move(result));
    record->surfaces = std::move(completed.surfaces);
    record->textureAttempted = completed.textureAttempted;
    record->parameters = request.parameters;
    record->state = record->result->status == board3d::BoardBuildStatus::Preview
                        ? QStringLiteral("preview")
                        : QStringLiteral("ready");
    record->status = record->result->status == board3d::BoardBuildStatus::Preview
                         ? preview_status(*record->result)
                         : QStringLiteral("就绪");
    record->error.clear();
    record->algorithmVersion = board3d_algorithm_version();
    record->updatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    record->persisted = true;
    record->sourceMissing = false;
    impl_->sourceFingerprint = std::move(completedSourceFingerprint);
    (void)impl_->saveManifest();

    const bool focusAllowed =
        request.openOnSuccess && impl_->projectActive() &&
        impl_->currentStep() == request.step &&
        impl_->focusEpoch() == request.focusEpoch;
    if (focusAllowed)
        impl_->activeKey = record->key;

    const auto& stats = record->result->stats;
    const auto meshDiagnostics =
        diagnostics_text(record->result->diagnostics);
    const auto textureDiagnostics =
        record->surfaces.diagnostics.join(QLatin1Char('\n'));
    QString diagnostics;
    if (!meshDiagnostics.isEmpty())
        diagnostics += QStringLiteral("网格：\n") + meshDiagnostics;
    if (!textureDiagnostics.isEmpty()) {
        if (!diagnostics.isEmpty())
            diagnostics += QLatin1Char('\n');
        diagnostics += QStringLiteral("外观：\n") + textureDiagnostics;
    }
    QString log =
        QStringLiteral("%1 · %2 · %3 mm · %4 个顶点 · %5 个索引 · %6 ms")
            .arg(record->stepName, record->status)
            .arg(record->result->thickness.value_mm, 0, 'f', 4)
            .arg(static_cast<qulonglong>(stats.vertices))
            .arg(static_cast<qulonglong>(stats.indices))
            .arg(stats.elapsed_ms, 0, 'f', 1);
    if (record->result->brep) {
        log += QStringLiteral(" · OCCT B-Rep · %1 个实体 · %2 个面 · %3 mm³")
                   .arg(static_cast<qulonglong>(
                            record->result->brep->solid_count()))
                   .arg(static_cast<qulonglong>(
                            record->result->brep->face_count()))
                   .arg(record->result->brep->volume_mm3(), 0, 'f', 4);
    }
    if (!diagnostics.isEmpty())
        log += QStringLiteral("\n诊断：\n") + diagnostics;
    Q_EMIT logMessage(
        (record->state == QStringLiteral("preview") ||
         (record->textureAttempted &&
          !(record->surfaces.topAvailable && record->surfaces.bottomAvailable)))
            ? QStringLiteral("警告")
            : QStringLiteral("信息"),
        log);
    Q_EMIT modelsChanged();

    if (focusAllowed)
        Q_EMIT activeModelChanged();
    else if (record->key == impl_->activeKey)
        Q_EMIT activeModelChanged();
    if (request.openOnSuccess)
        Q_EMIT modelPresented(record->key, focusAllowed);
}

void BoardModelController::finishStepExport() {
    auto* completedWatcher = impl_->exportWatcher;
    if (!completedWatcher || !impl_->exportPending)
        return;
    const auto request = *impl_->exportPending;

    Impl::StepExportOutput completed;
    try {
        completed = completedWatcher->result();
    } catch (const std::exception& exception) {
        completed.error =
            QStringLiteral("读取 STEP 导出结果失败：%1")
                .arg(QString::fromUtf8(exception.what()));
    } catch (...) {
        completed.error = QStringLiteral("读取 STEP 导出结果时发生未知异常。");
    }

    disconnect(completedWatcher, nullptr, this, nullptr);
    completedWatcher->deleteLater();
    impl_->exportWatcher = nullptr;
    impl_->exportPending.reset();

    if (impl_->closing ||
        request.generation != impl_->nextExportGeneration) {
        return;
    }

    const bool success = completed.success && completed.error.isEmpty();
    if (success) {
        impl_->lastStepExportPath = request.displayPath;
        impl_->lastStepExportBytes = completed.byteCount;
        impl_->lastStepExportMessage =
            request.stale
                ? QStringLiteral("STEP 导出完成（上次构建模型） · %1 · %2 字节")
                      .arg(request.stepName)
                      .arg(completed.byteCount)
                : QStringLiteral("STEP 导出完成 · %1 · %2 字节")
                      .arg(request.stepName)
                      .arg(completed.byteCount);
    } else {
        impl_->lastStepExportMessage =
            completed.error.isEmpty()
                ? QStringLiteral("STEP 导出失败，未提供错误详情。")
                : QStringLiteral("STEP 导出失败：%1").arg(completed.error);
    }

    Q_EMIT stepExportChanged();
    Q_EMIT stepExportFinished(
        request.key, request.displayPath, success,
        impl_->lastStepExportMessage, success ? completed.byteCount : 0);
    Q_EMIT logMessage(!success ? QStringLiteral("错误")
                               : (request.stale ? QStringLiteral("警告")
                                                : QStringLiteral("信息")),
                      impl_->lastStepExportMessage);
}

} // namespace easydrc::app

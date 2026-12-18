#include "board3d/board_model_manifest.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace easydrc::app {
namespace {

constexpr int kManifestSchema = 1;
constexpr auto kManifestSchemaName = "easydrc.board-models/1";

QString thickness_mode_name(board3d::ThicknessMode mode) {
    switch (mode) {
    case board3d::ThicknessMode::Auto: return QStringLiteral("auto");
    case board3d::ThicknessMode::Override: return QStringLiteral("override");
    case board3d::ThicknessMode::Preview: return QStringLiteral("preview");
    }
    return QStringLiteral("auto");
}

std::optional<board3d::ThicknessMode> parse_thickness_mode(const QString& value) {
    if (value == QStringLiteral("auto"))
        return board3d::ThicknessMode::Auto;
    if (value == QStringLiteral("override"))
        return board3d::ThicknessMode::Override;
    if (value == QStringLiteral("preview"))
        return board3d::ThicknessMode::Preview;
    return std::nullopt;
}

bool valid_positive(double value) {
    return std::isfinite(value) && value > 0.0;
}

bool valid_parameters(const BoardModelParameters& parameters) {
    if (parameters.thickness.value_mm && !valid_positive(*parameters.thickness.value_mm))
        return false;
    if (!valid_positive(parameters.thickness.preview_mm))
        return false;
    if (parameters.thickness.mode == board3d::ThicknessMode::Override &&
        !parameters.thickness.value_mm)
        return false;
    return true;
}

QJsonObject parameters_to_json(const BoardModelParameters& parameters) {
    QJsonObject object;
    object.insert(QStringLiteral("mode"), thickness_mode_name(parameters.thickness.mode));
    if (parameters.thickness.value_mm)
        object.insert(QStringLiteral("valueMm"), *parameters.thickness.value_mm);
    object.insert(QStringLiteral("previewMm"), parameters.thickness.preview_mm);
    return object;
}

BoardModelParameters parameters_from_json(const QJsonObject& object, bool* ok) {
    BoardModelParameters parameters;
    const auto mode = parse_thickness_mode(object.value(QStringLiteral("mode")).toString());
    *ok = mode.has_value();
    if (!*ok)
        return parameters;
    parameters.thickness.mode = *mode;
    if (object.contains(QStringLiteral("valueMm")))
        parameters.thickness.value_mm = object.value(QStringLiteral("valueMm")).toDouble();
    const auto preview = object.value(QStringLiteral("previewMm"));
    if (!preview.isUndefined())
        parameters.thickness.preview_mm = preview.toDouble(board3d::kDefaultThicknessMm);
    *ok = valid_parameters(parameters);
    return parameters;
}

QJsonObject entry_to_json(const BoardModelManifestEntry& entry) {
    return {
        {QStringLiteral("step"), entry.stepName},
        {QStringLiteral("type"), entry.modelType},
        {QStringLiteral("parameters"), parameters_to_json(entry.parameters)},
        {QStringLiteral("algorithm"), entry.algorithmVersion},
        {QStringLiteral("createdAt"), entry.createdAt},
        {QStringLiteral("updatedAt"), entry.updatedAt},
    };
}

std::optional<BoardModelManifestEntry> entry_from_json(const QJsonObject& object) {
    BoardModelManifestEntry entry;
    entry.stepName = object.value(QStringLiteral("step")).toString().trimmed();
    entry.modelType = object.value(QStringLiteral("type")).toString(QStringLiteral("board"));
    entry.algorithmVersion = object.value(QStringLiteral("algorithm")).toString();
    entry.createdAt = object.value(QStringLiteral("createdAt")).toString();
    entry.updatedAt = object.value(QStringLiteral("updatedAt")).toString();
    if (entry.stepName.isEmpty() || entry.modelType != QStringLiteral("board"))
        return std::nullopt;
    bool parametersOk = false;
    entry.parameters = parameters_from_json(
        object.value(QStringLiteral("parameters")).toObject(), &parametersOk);
    if (!parametersOk)
        return std::nullopt;
    return entry;
}

QString now_utc() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

} // namespace

QString board3d_algorithm_version() {
    return QStringLiteral("board-occt.v1");
}

bool BoardModelParameters::operator==(const BoardModelParameters& other) const {
    const auto& lhs = thickness;
    const auto& rhs = other.thickness;
    return lhs.mode == rhs.mode && lhs.value_mm == rhs.value_mm &&
           lhs.preview_mm == rhs.preview_mm;
}

BoardModelManifestStore::BoardModelManifestStore(QString rootDirectory) {
    setRootDirectory(std::move(rootDirectory));
}

void BoardModelManifestStore::setRootDirectory(QString rootDirectory) {
    if (rootDirectory.trimmed().isEmpty()) {
        rootDirectory_ = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                             .filePath(QStringLiteral("board-models"));
    } else {
        rootDirectory_ = QDir::cleanPath(QFileInfo(rootDirectory).absoluteFilePath());
    }
}

QString BoardModelManifestStore::manifestPath(const QString& sourcePath) const {
    return QDir(rootDirectory_)
        .filePath(board_source_digest(sourcePath) + QStringLiteral(".json"));
}

BoardModelManifestLoad BoardModelManifestStore::load(
    const QString& sourcePath, const QString& currentSourceFingerprint) const {
    BoardModelManifestLoad result;
    result.manifest.sourcePath = normalized_board_source_path(sourcePath);
    result.manifest.sourceFingerprint = currentSourceFingerprint;

    QFile file(manifestPath(sourcePath));
    if (!file.exists()) {
        result.status = ManifestLoadStatus::NotFound;
        return result;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        result.status = ManifestLoadStatus::Corrupt;
        result.error = QStringLiteral("无法读取 3D 模型清单：%1").arg(file.errorString());
        return result;
    }

    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        result.status = ManifestLoadStatus::Corrupt;
        result.error = QStringLiteral("3D 模型清单不是有效 JSON：%1").arg(parseError.errorString());
        return result;
    }

    const auto root = document.object();
    if (root.value(QStringLiteral("schema")).toString() != QLatin1String(kManifestSchemaName) ||
        root.value(QStringLiteral("version")).toInt() != kManifestSchema) {
        result.status = ManifestLoadStatus::Corrupt;
        result.error = QStringLiteral("3D 模型清单版本不受支持");
        return result;
    }

    const auto storedSource = normalized_board_source_path(
        root.value(QStringLiteral("sourcePath")).toString());
    if (storedSource != result.manifest.sourcePath) {
        result.status = ManifestLoadStatus::Corrupt;
        result.error = QStringLiteral("3D 模型清单与源路径摘要不一致");
        return result;
    }

    result.manifest.sourceFingerprint =
        root.value(QStringLiteral("sourceFingerprint")).toString();
    QSet<QString> seen;
    for (const auto& value : root.value(QStringLiteral("models")).toArray()) {
        if (!value.isObject())
            continue;
        auto entry = entry_from_json(value.toObject());
        if (!entry || seen.contains(entry->stepName))
            continue;
        seen.insert(entry->stepName);
        result.manifest.models.push_back(std::move(*entry));
    }
    result.status = ManifestLoadStatus::Loaded;
    return result;
}

bool BoardModelManifestStore::save(const BoardModelManifest& manifest, QString* error) const {
    if (error)
        error->clear();
    if (manifest.sourcePath.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("3D 模型清单缺少源路径");
        return false;
    }

    QJsonArray models;
    QSet<QString> seen;
    for (const auto& entry : manifest.models) {
        if (entry.stepName.trimmed().isEmpty() || !valid_parameters(entry.parameters) ||
            seen.contains(entry.stepName))
            continue;
        seen.insert(entry.stepName);
        models.append(entry_to_json(entry));
    }

    QJsonObject root{
        {QStringLiteral("schema"), QLatin1String(kManifestSchemaName)},
        {QStringLiteral("version"), kManifestSchema},
        {QStringLiteral("sourcePath"), normalized_board_source_path(manifest.sourcePath)},
        {QStringLiteral("sourceFingerprint"), manifest.sourceFingerprint},
        {QStringLiteral("algorithm"), board3d_algorithm_version()},
        {QStringLiteral("updatedAt"), now_utc()},
        {QStringLiteral("models"), models},
    };

    QDir directory(rootDirectory_);
    if (!directory.exists() && !directory.mkpath(QStringLiteral("."))) {
        if (error)
            *error = QStringLiteral("无法创建 3D 模型清单目录：%1").arg(rootDirectory_);
        return false;
    }

    QSaveFile file(manifestPath(manifest.sourcePath));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("无法写入 3D 模型清单：%1").arg(file.errorString());
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error)
            *error = QStringLiteral("无法提交 3D 模型清单：%1").arg(file.errorString());
        return false;
    }
    return true;
}

QString normalized_board_source_path(const QString& sourcePath) {
    if (sourcePath.trimmed().isEmpty())
        return {};
    QFileInfo info(sourcePath);
    QString normalized = info.canonicalFilePath();
    if (normalized.isEmpty())
        normalized = info.absoluteFilePath();
    normalized = QDir::cleanPath(normalized);
#ifdef Q_OS_WIN
    normalized = normalized.toCaseFolded();
#endif
    return normalized;
}

QString board_source_digest(const QString& sourcePath) {
    const auto normalized = normalized_board_source_path(sourcePath);
    return QString::fromLatin1(
        QCryptographicHash::hash(normalized.toUtf8(), QCryptographicHash::Sha256).toHex());
}

} // namespace easydrc::app

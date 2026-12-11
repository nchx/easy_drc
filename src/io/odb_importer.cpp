// ============================================================================
// easydrc/io/odb_importer.cpp — ODB++ 导入（OdbDesign FileModel）
//
// 不再自行解析 ODB++ 记录：目录/归档加载、matrix/stephdr/profile/features/
// components/netlists/eda 全部由 OdbDesign 的 FileModel 解析，本文件只做
// “OdbDesign 类型化模型 → EasyDRC db 实体”的映射、单位量化、实例/网络关联
// 与来源账本。
// ============================================================================
#include "odb_importer.hpp"
#include "odb_source.hpp"
#include "../db/builder.hpp"
#include "../db/geometry_types.hpp"

#include <OdbDesign.h>
#include <dbRegion.h>
#include <regex>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace easydrc::io {

namespace fs = std::filesystem;
namespace odb = Odb::Lib::FileModel::Design;

namespace {

std::string lower_ascii(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return text;
}

double unit_factor(const std::string& units) {
    const auto key = lower_ascii(units);
    return key == "inch" || key == "in" ? 25.4 : 1.0;
}

db::Coord to_coord(double value, double factor) {
    const double mm = value * factor;
    if (!db::coord_quantizable(mm))
        throw std::runtime_error("source coordinate exceeds quantization range");
    return db::round_mm_to_coord(mm);
}

db::Point to_point(double x, double y, double factor) {
    return db::Point(to_coord(x, factor), to_coord(y, factor));
}

db::Polarity to_polarity(Odb::Lib::Polarity polarity) {
    return polarity == Odb::Lib::Polarity::Negative ? db::Polarity::Negative
                                                    : db::Polarity::Positive;
}

db::RecordCategory category_for_path(const std::string& path) {
    const auto text = lower_ascii(path);
    if (text.find("matrix") != std::string::npos)
        return db::RecordCategory::Matrix;
    if (text.find("stephdr") != std::string::npos)
        return db::RecordCategory::StepHeader;
    if (text.find("profile") != std::string::npos)
        return db::RecordCategory::Profile;
    if (text.find("components") != std::string::npos)
        return db::RecordCategory::Components;
    if (text.find("features") != std::string::npos)
        return db::RecordCategory::Features;
    if (text.find("netlist") != std::string::npos || text.find("netlists") != std::string::npos)
        return db::RecordCategory::Netlist;
    if (text.find("/eda/") != std::string::npos || text.find("\\eda\\") != std::string::npos)
        return db::RecordCategory::EdaData;
    if (text.find("attrlist") != std::string::npos)
        return db::RecordCategory::AttrList;
    if (text.find("symbols") != std::string::npos)
        return db::RecordCategory::Symbol;
    if (text.find("misc") != std::string::npos || text.find("fonts") != std::string::npos)
        return db::RecordCategory::MiscInfo;
    return db::RecordCategory::MiscInfo;
}

std::string matrix_type_name(odb::MatrixFile::LayerRecord::Type type) {
    switch (type) {
    case odb::MatrixFile::LayerRecord::Type::Signal:
        return "SIGNAL";
    case odb::MatrixFile::LayerRecord::Type::PowerGround:
        return "POWER_GROUND";
    case odb::MatrixFile::LayerRecord::Type::Dielectric:
        return "DIELECTRIC";
    case odb::MatrixFile::LayerRecord::Type::Mixed:
        return "MIXED";
    case odb::MatrixFile::LayerRecord::Type::SolderMask:
        return "SOLDER_MASK";
    case odb::MatrixFile::LayerRecord::Type::SolderPaste:
        return "SOLDER_PASTE";
    case odb::MatrixFile::LayerRecord::Type::SilkScreen:
        return "SILK_SCREEN";
    case odb::MatrixFile::LayerRecord::Type::Drill:
        return "DRILL";
    case odb::MatrixFile::LayerRecord::Type::Rout:
        return "ROUT";
    case odb::MatrixFile::LayerRecord::Type::Document:
        return "DOCUMENT";
    case odb::MatrixFile::LayerRecord::Type::Component:
        return "COMPONENT";
    case odb::MatrixFile::LayerRecord::Type::Mask:
        return "MASK";
    case odb::MatrixFile::LayerRecord::Type::ConductivePaste:
        return "CONDUCTIVE_PASTE";
    }
    return "UNKNOWN";
}

std::string matrix_context_name(odb::MatrixFile::LayerRecord::Context context) {
    return context == odb::MatrixFile::LayerRecord::Context::Misc ? "MISC" : "BOARD";
}

std::vector<db::Point> contour_points(const odb::ContourPolygon& contour, double factor) {
    std::vector<db::Point> points;
    points.push_back(to_point(contour.xStart, contour.yStart, factor));
    for (const auto& part : contour.m_polygonParts) {
        if (!part)
            continue;
        const auto end = to_point(part->endX, part->endY, factor);
        if (part->type == odb::ContourPolygon::PolygonPart::Type::Segment) {
            points.push_back(end);
            continue;
        }
        // 圆弧按弦高/角度预算离散；保留端点。
        const auto start = points.back();
        const auto center = to_point(part->xCenter, part->yCenter, factor);
        const double cx = center.x(), cy = center.y();
        const double sx = start.x(), sy = start.y();
        const double ex = end.x(), ey = end.y();
        const double radius = std::hypot(sx - cx, sy - cy);
        double a0 = std::atan2(sy - cy, sx - cx);
        double a1 = std::atan2(ey - cy, ex - cx);
        double sweep = a1 - a0;
        const double pi = 3.14159265358979323846;
        if (part->isClockwise) {
            while (sweep >= 0)
                sweep -= 2 * pi;
        } else {
            while (sweep <= 0)
                sweep += 2 * pi;
        }
        int segments = static_cast<int>(std::ceil(std::abs(sweep) / (db::kMaxArcAngle * pi / 180.0)));
        segments = std::max(2, std::min(segments, db::kMaxSegments));
        for (int i = 1; i < segments; ++i) {
            const double angle = a0 + sweep * (double(i) / double(segments));
            points.emplace_back(static_cast<db::Coord>(std::llround(cx + radius * std::cos(angle))),
                                static_cast<db::Coord>(std::llround(cy + radius * std::sin(angle))));
        }
        points.push_back(end);
    }
    return points;
}

db::Polygon to_polygon(const odb::ContourPolygon& contour, double factor) {
    db::Polygon polygon;
    const auto points = contour_points(contour, factor);
    if (!points.empty())
        polygon.assign_hull(points.begin(), points.end(), false, false, false);
    return polygon;
}

void read_contours(db::Surface& surface, const odb::FeaturesFile::FeatureRecord& feature, double factor) {
    db::Polygon* island = nullptr;
    for (const auto& contour : feature.m_contourPolygons) {
        if (!contour) continue;
        auto polygon = to_polygon(*contour, factor);
        if (contour->type == odb::ContourPolygon::Type::Hole) {
            if (island)
                island->insert_hole(polygon.begin_hull(), polygon.end_hull(), false, false, false);
        } else if (!island) {
            surface.polygon = std::move(polygon);
            island = &surface.polygon;
        } else {
            surface.additional_contours.push_back(std::move(polygon));
            island = &surface.additional_contours.back();
        }
    }
}

// Decode each aperture in its declared units once, including all islands of custom surfaces.
db::SymbolDefinition decode_symbol(const std::string& name, double unit,
                                   const odb::SymbolsDirectory::StringMap& custom) {
    db::SymbolDefinition def;
    def.name = name;
    def.units = "MM";
    const auto found = custom.find(name);
    if (found != custom.end() && found->second) {
        const auto& file = found->second->GetFeaturesFile();
        const double factor = file.GetUnits().empty() ? unit : unit_factor(file.GetUnits());
        ::db::Region material;
        bool complete = true;
        for (const auto& feature : file.GetFeatureRecords()) {
            if (!feature || feature->type != odb::FeaturesFile::FeatureRecord::Type::Surface) {
                complete = false;
                break;
            }
            ::db::Region area;
            for (const auto& contour : feature->m_contourPolygons) {
                if (!contour) { complete = false; break; }
                const ::db::Region ring(to_polygon(*contour, factor));
                if (contour->type == odb::ContourPolygon::Type::Hole)
                    area -= ring;
                else
                    area |= ring;
            }
            if (to_polarity(feature->polarity) == db::Polarity::Negative)
                material -= area;
            else
                material |= area;
        }
        if (complete) {
            for (auto it = material.begin_merged(); !it.at_end(); ++it) {
                if (def.outline.hull().size() == 0)
                    def.outline = *it;
                else
                    def.additional_contours.push_back(*it);
            }
            if (def.outline.hull().size())
                return def;
        }
    } else {
        static const std::regex roundOrSquare(R"(^(r|s)([0-9]+(?:\.[0-9]+)?)$)");
        static const std::regex rectangle(R"(^rect([0-9]+(?:\.[0-9]+)?)x([0-9]+(?:\.[0-9]+)?)$)");
        std::smatch parts;
        const auto key = lower_ascii(name);
        if (std::regex_match(key, parts, roundOrSquare)) {
            def.shape = parts[1] == "r" ? db::SymbolDefinition::Shape::Circle : db::SymbolDefinition::Shape::Rectangle;
            def.width_mm = def.height_mm = std::strtod(parts[2].str().c_str(), nullptr) * unit / 1000;
        } else if (std::regex_match(key, parts, rectangle)) {
            def.shape = db::SymbolDefinition::Shape::Rectangle;
            def.width_mm = std::strtod(parts[1].str().c_str(), nullptr) * unit / 1000;
            def.height_mm = std::strtod(parts[2].str().c_str(), nullptr) * unit / 1000;
        }
        if (def.width_mm > 0 && def.height_mm > 0 &&
            db::coord_quantizable(def.width_mm) && db::coord_quantizable(def.height_mm))
            return def;
    }
    def.decode_ok = false;
    def.diagnostic = "Unsupported or empty aperture: " + name;
    return def;
}

struct ImportedFeature {
    db::EntityRef ref;
};

struct ImportedPin {
    db::EntityId pin_id;
    db::EntityId component_id;
    unsigned int net_number = 0;
    unsigned int subnet_number = 0;
    std::string name;
};

struct ImportedComponent {
    db::EntityId id;
    bool bottom = false;
    unsigned int index = 0;
};

struct StepBuild {
    db::EntityId step_id;
    std::string name;
    std::vector<std::pair<db::EntityId, std::shared_ptr<odb::StepHdrFile::StepRepeatRecord>>> repeats;
};

} // namespace

ImportResult import_odb_directory(db::PcbDocument& doc,
                                  const fs::path& root,
                                  const std::string& operator_id,
                                  CancelCheck cancelled) {
    ImportResult res;
    const auto stop = [&] {
        if (cancelled && cancelled()) {
            res.error = "cancelled";
            return true;
        }
        return false;
    };
    if (stop())
        return res;

    odb::FileArchive archive(root.string());
    auto remove_extracted = [&] {
        const fs::path extracted = archive.GetRootDir().empty() ? fs::path{} : fs::path(archive.GetRootDir());
        if (!extracted.empty() && extracted != root) {
            std::error_code ec;
            fs::remove_all(extracted, ec);
        }
    };
    try {
        if (!archive.ParseFileModel()) {
            res.error = "OdbDesign failed to parse ODB++ source: " + root.string();
            remove_extracted();
            return res;
        }
    } catch (const Odb::Lib::FileModel::parse_error& e) {
        res.error = std::string("OdbDesign parse error: ") + e.what();
        remove_extracted();
        return res;
    } catch (const std::exception& e) {
        res.error = std::string("OdbDesign parse error: ") + e.what();
        remove_extracted();
        return res;
    }
    struct TempCleanup {
        fs::path extracted;
        ~TempCleanup() {
            if (!extracted.empty()) {
                std::error_code ec;
                fs::remove_all(extracted, ec);
            }
        }
    } cleanup;
    const fs::path source_root = archive.GetRootDir().empty() ? root : fs::path(archive.GetRootDir());
    // 目录源不能删除用户目录；归档源/临时归档的提取目录随导入结束清理。
    if (!source_root.empty() && source_root != root)
        cleanup.extracted = source_root;
    db::SourceRecordStore::Files source_files;
    try {
        source_files = capture_odb_source(source_root);
    } catch (const std::exception& e) {
        res.error = e.what();
        return res;
    }
    const auto fingerprint = package_fingerprint(source_files);

    db::DocumentBuilder builder;
    std::map<std::pair<std::string, double>, db::EntityId> symbol_ids;
    db::ProjectManifest manifest;
    manifest.schema = 1;
    manifest.units = archive.GetMiscInfoFile().GetUnits().empty() ? "MM"
                                                                  : archive.GetMiscInfoFile().GetUnits();
    manifest.product_model_name = archive.GetMiscInfoFile().GetProductModelName();
    const double factor = unit_factor(manifest.units);

    for (const auto& [path, file] : source_files) {
        const auto category = category_for_path(path);
        db::SourceRecord record;
        record.locator = {fingerprint, path, category};
        record.status = db::ParseStatus::Ok;
        builder.sources.record(std::move(record));
        res.items.push_back({path, category, db::ParseStatus::Ok, {}});
    }

    // ── matrix → LayerDefinition ─────────────────────────────────────────
    std::unordered_map<std::string, const odb::MatrixFile::LayerRecord*> matrix_layers;
    for (const auto& record : archive.GetMatrixFile().GetLayerRecords()) {
        if (!record)
            continue;
        const auto key = lower_ascii(record->name);
        if (matrix_layers.count(key)) {
            res.error = "ambiguous matrix layer names (case-insensitive): " + record->name;
            return res;
        }
        matrix_layers.emplace(key, record.get());

        db::LayerDefinition layer;
        layer.name = record->name;
        layer.matrix_type = matrix_type_name(record->type);
        layer.matrix_context = matrix_context_name(record->context);
        layer.polarity = to_polarity(record->polarity);
        layer.row = record->row;
        builder.add(db::EntityPayload{std::move(layer)});
        ++res.layers;
    }

    // ── steps ────────────────────────────────────────────────────────────
    std::map<std::string, db::EntityId> step_ids;
    std::vector<StepBuild> step_builds;
    std::map<std::string, std::vector<ImportedPin>> pins_by_step;

    for (const auto& [step_name, step_ptr] : archive.GetStepsByName()) {
        if (stop())
            return res;
        if (!step_ptr) {
            ++res.unknown_records;
            continue;
        }
        const auto step_key = lower_ascii(step_name);
        if (step_ids.count(step_key)) {
            res.error = "ambiguous step names (case-insensitive): " + step_name;
            return res;
        }

        db::StepDefinition step;
        step.name = step_name;
        step.units = manifest.units;
        const auto step_id = builder.add(db::EntityPayload{step});
        if (!step_id.valid()) {
            res.error = "builder rejected step " + step_name;
            return res;
        }
        step_ids.emplace(step_key, step_id);
        StepBuild build;
        build.step_id = step_id;
        build.name = step_name;

        // 板框
        const auto& profile = step_ptr->GetProfileFile();
        const double profileFactor = profile.GetUnits().empty() ? factor : unit_factor(profile.GetUnits());
        for (const auto& feature : profile.GetFeatureRecords()) {
            if (!feature || feature->type != odb::FeaturesFile::FeatureRecord::Type::Surface)
                continue;
            db::Surface surface;
            surface.header.type = db::EntityType::Surface;
            surface.header.definition_id = step_id;
            surface.header.source = {fingerprint, const_cast<odb::FeaturesFile&>(profile).GetPath().string(), db::RecordCategory::Profile};
            surface.header.polarity = to_polarity(feature->polarity);
            read_contours(surface, *feature, profileFactor);
            if (surface.polygon.hull().size() == 0)
                continue;
            const auto profile_id = builder.add(db::EntityPayload{std::move(surface)});
            if (!profile_id.valid())
                continue;
            auto* current = builder.store().find<db::StepDefinition>(step_id);
            if (current) {
                auto updated = *current;
                const auto* stored = builder.store().find<db::Surface>(profile_id);
                if (stored) {
                    updated.profiles.push_back(stored->polygon);
                    updated.profiles.insert(updated.profiles.end(), stored->additional_contours.begin(), stored->additional_contours.end());
                    updated.profile_bbox += stored->bbox();
                }
                updated.profile_complete = !updated.profiles.empty();
                builder.store().replace(step_id, db::EntityPayload{std::move(updated)});
            }
        }

        // 叠层厚度（attrlist）：只累加首末铜层之间的铜厚/介电厚，缺项不猜。
        double thickness = 0.0;
        bool thickness_complete = false;
        std::string thickness_source;
        {
            struct StackLayer {
                double dielectric = 0.0;
                double copper = 0.0;
                bool valid = false;
                std::string file;
            };
            std::map<std::string, StackLayer> stack;
            for (const auto& [layer_name, layer_ptr] : step_ptr->GetLayersByName()) {
                if (!layer_ptr)
                    continue;
                std::map<std::string, std::string> attrs;
                for (const auto& [key, value] : layer_ptr->GetAttrListFile().GetAttributes())
                    attrs[lower_ascii(key)] = value;
                const auto units = lower_ascii(layer_ptr->GetAttrListFile().GetUnits());
                const bool inch = units == "inch";
                const bool mm = units == "mm";
                StackLayer value;
                value.file = const_cast<odb::LayerDirectory&>(*layer_ptr).GetPath().string();
                try {
                    const double dielectric = std::stod(attrs[".layer_dielectric"]);
                    const double copper = std::stod(attrs[".copper_weight"]);
                    value.dielectric = dielectric * (inch ? 25.4 : 1.0);
                    value.copper = inch ? copper * 0.0343 : copper / 1000.0;
                    value.valid = (inch || mm) && dielectric >= 0 && copper >= 0 &&
                                  !attrs[".layer_dielectric"].empty() && !attrs[".copper_weight"].empty();
                } catch (...) {
                    value.valid = false;
                }
                stack[lower_ascii(layer_name)] = value;
            }

            const auto& records = archive.GetMatrixFile().GetLayerRecords();
            std::vector<const odb::MatrixFile::LayerRecord*> copper_layers;
            for (const auto& record : records) {
                if (!record || record->context != odb::MatrixFile::LayerRecord::Context::Board)
                    continue;
                if (record->type != odb::MatrixFile::LayerRecord::Type::Signal &&
                    record->type != odb::MatrixFile::LayerRecord::Type::Mixed &&
                    record->type != odb::MatrixFile::LayerRecord::Type::PowerGround)
                    continue;
                const auto found = stack.find(lower_ascii(record->name));
                if (found == stack.end() || !found->second.valid || found->second.copper <= 0)
                    continue;
                copper_layers.push_back(record.get());
            }
            std::sort(copper_layers.begin(), copper_layers.end(),
                      [](const auto* a, const auto* b) { return a->row < b->row; });
            if (copper_layers.size() >= 2) {
                double sum = 0.0;
                bool complete = true;
                const int first_row = copper_layers.front()->row;
                const int last_row = copper_layers.back()->row;
                for (const auto& record : records) {
                    if (!record || record->row < first_row || record->row > last_row)
                        continue;
                    if (record->type != odb::MatrixFile::LayerRecord::Type::Signal &&
                        record->type != odb::MatrixFile::LayerRecord::Type::Mixed &&
                        record->type != odb::MatrixFile::LayerRecord::Type::PowerGround &&
                        record->type != odb::MatrixFile::LayerRecord::Type::Dielectric)
                        continue;
                    const auto found = stack.find(lower_ascii(record->name));
                    if (found == stack.end() || !found->second.valid ||
                        (record->type != odb::MatrixFile::LayerRecord::Type::Dielectric &&
                         found->second.copper <= 0)) {
                        complete = false;
                        break;
                    }
                    sum += record->type == odb::MatrixFile::LayerRecord::Type::Dielectric
                               ? found->second.dielectric
                               : found->second.copper;
                    if (!thickness_source.empty())
                        thickness_source += "; ";
                    thickness_source += found->second.file;
                }
                if (complete && sum > 0.1 && sum < 20.0) {
                    thickness = sum;
                    thickness_complete = true;
                }
            }
        }
        if (auto* current = builder.store().find<db::StepDefinition>(step_id)) {
            auto updated = *current;
            updated.thickness_mm = thickness;
            updated.thickness_confirmed = thickness_complete && thickness > 0.1 && thickness < 20.0;
            updated.thickness_source = thickness_source;
            builder.store().replace(step_id, db::EntityPayload{std::move(updated)});
        }

        // stephdr step-repeat：读取 OdbDesign 已解析的记录（不重新解析）。
        for (const auto& repeat : step_ptr->GetStepHdrFile().GetStepRepeatRecords())
            if (repeat)
                build.repeats.emplace_back(step_id, repeat);

        // 层 + 特征 + 器件
        std::unordered_map<std::string, std::vector<db::EntityRef>> features_by_layer;
        std::vector<ImportedComponent> components;
        std::vector<db::Drill> machining;
        bool machining_complete = true;
        std::map<std::tuple<bool, unsigned int, unsigned int>, db::EntityId> toeprint_pins; // bottom, comp, toe
        for (const auto& [directory_name, layer_ptr] : step_ptr->GetLayersByName()) {
            if (stop())
                return res;
            if (!layer_ptr)
                continue;
            const auto lookup_key = lower_ascii(directory_name);
            const auto matched = matrix_layers.find(lookup_key);
            const std::string layer_name = matched != matrix_layers.end() ? matched->second->name : directory_name;
            const auto polarity = matched != matrix_layers.end() ? to_polarity(matched->second->polarity)
                                                                 : db::Polarity::Positive;
            const bool drill_layer = matched != matrix_layers.end() &&
                                     matched->second->type == odb::MatrixFile::LayerRecord::Type::Drill;

            const auto& features = layer_ptr->GetFeaturesFile();
            const double layer_factor = features.GetUnits().empty() ? factor : unit_factor(features.GetUnits());
            auto& layer_refs = features_by_layer[lookup_key];
            const auto records = features.GetFeatureRecords();
            std::unordered_map<int, std::string> symbols_by_index;
            std::map<int, db::EntityId> definitions;
            for (const auto& symbol : odb::collect_symbols(features)) {
                if (symbol) {
                    symbols_by_index.emplace(symbol->GetIndex(), symbol->GetName());
                    const double unit = symbol->GetUnitType() == Odb::Lib::UnitType::Imperial ? 25.4 :
                        symbol->GetUnitType() == Odb::Lib::UnitType::Metric ? 1.0 : layer_factor;
                    auto& id = symbol_ids[{symbol->GetName(), unit}];
                    if (!id.valid()) {
                        auto def = decode_symbol(symbol->GetName(), unit, archive.GetSymbolsDirectoriesByName());
                        if (!def.decode_ok)
                            res.items.push_back({symbol->GetName(), db::RecordCategory::Symbol,
                                                 db::ParseStatus::OkWithUnknown, def.diagnostic});
                        id = builder.add(std::move(def));
                    }
                    definitions.emplace(symbol->GetIndex(), id);
                }
            }
            const auto symbol_name = [&](int index) -> std::string {
                const auto it = symbols_by_index.find(index);
                return it == symbols_by_index.end() ? std::string{} : it->second;
            };
            layer_refs.resize(records.size());
            for (size_t index = 0; index < records.size(); ++index) {
                const auto& feature = records[index];
                if (!feature)
                    continue;
                db::EntityPayload payload;
                bool produced = false;
                const auto feature_source = db::SourceLocator{
                    fingerprint, const_cast<odb::FeaturesFile&>(features).GetPath().string(), db::RecordCategory::Features,
                    static_cast<int64_t>(index), -1, -1};
                switch (feature->type) {
                case odb::FeaturesFile::FeatureRecord::Type::Line: {
                    db::LineStroke line;
                    line.header.type = db::EntityType::LineStroke;
                    line.header.definition_id = step_id;
                    line.header.source = feature_source;
                    line.header.layer = layer_name;
                    line.header.polarity = to_polarity(feature->polarity);
                    line.seg = db::Edge(to_point(feature->xs, feature->ys, layer_factor),
                                        to_point(feature->xe, feature->ye, layer_factor));
                    line.symbol_id = definitions[feature->sym_num];
                    if (auto* def = builder.store().find<db::SymbolDefinition>(line.symbol_id);
                        def && def->decode_ok && def->shape == db::SymbolDefinition::Shape::Circle)
                        line.width_mm = def->width_mm;
                    payload = std::move(line);
                    produced = true;
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Arc: {
                    db::ArcStroke arc;
                    arc.header.type = db::EntityType::ArcStroke;
                    arc.header.definition_id = step_id;
                    arc.header.source = feature_source;
                    arc.header.layer = layer_name;
                    arc.header.polarity = to_polarity(feature->polarity);
                    arc.arc.start = to_point(feature->xs, feature->ys, layer_factor);
                    arc.arc.end = to_point(feature->xe, feature->ye, layer_factor);
                    arc.arc.center = to_point(feature->xc, feature->yc, layer_factor);
                    arc.arc.clockwise = feature->cw;
                    const auto* brush = builder.store().find<db::SymbolDefinition>(definitions[feature->sym_num]);
                    arc.width_mm = brush && brush->decode_ok && brush->shape == db::SymbolDefinition::Shape::Circle ? brush->width_mm : 0.0;
                    payload = std::move(arc);
                    produced = true;
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Pad: {
                    db::Flash flash;
                    flash.header.type = db::EntityType::Flash;
                    flash.header.definition_id = step_id;
                    flash.header.source = feature_source;
                    flash.header.layer = layer_name;
                    flash.header.polarity = to_polarity(feature->polarity);
                    flash.location = to_point(feature->x, feature->y, layer_factor);
                    flash.symbol_id = definitions[feature->sym_num];
                    flash.symbol_name = symbol_name(feature->sym_num);
                    flash.scale = 1.0;
                    const int orientation = feature->orient_def;
                    if (orientation >= 0 && orientation <= 7) {
                        flash.mirror = orientation >= 4;
                        flash.rotation_deg = (orientation % 4) * 90.0;
                    } else if (orientation == 8 || orientation == 9) {
                        flash.mirror = orientation == 9;
                        flash.rotation_deg = feature->orient_def_rotation;
                    }
                    payload = std::move(flash);
                    produced = true;
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Surface: {
                    db::Surface surface;
                    surface.header.type = db::EntityType::Surface;
                    surface.header.definition_id = step_id;
                    surface.header.source = feature_source;
                    surface.header.layer = layer_name;
                    surface.header.polarity = to_polarity(feature->polarity);
                    read_contours(surface, *feature, layer_factor);
                    if (surface.polygon.hull().size() == 0)
                        break;
                    payload = std::move(surface);
                    produced = true;
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Text: {
                    db::TextGraphic text;
                    text.header.type = db::EntityType::TextGraphic;
                    text.header.definition_id = step_id;
                    text.header.source = feature_source;
                    text.header.layer = layer_name;
                    text.header.polarity = to_polarity(feature->polarity);
                    text.text = feature->text;
                    text.font = feature->font;
                    text.xsize_mm = feature->xsize * layer_factor;
                    text.ysize_mm = feature->ysize * layer_factor;
                    text.width_factor = feature->width_factor;
                    text.location = to_point(feature->x, feature->y, layer_factor);
                    text.rotation_deg = feature->orient_def_rotation;
                    text.mirror = feature->orient_def == 9;
                    payload = std::move(text);
                    produced = true;
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Barcode:
                    ++res.unknown_records;
                    break;
                }
                if (!produced)
                    continue;
                const auto entity_type = db::payload_type(payload);
                const auto id = builder.add(std::move(payload));
                if (!id.valid())
                    continue;
                layer_refs[index] = db::EntityRef{entity_type, id};
                if (++res.features % 4096 == 0 && stop())
                    return res;

                if (drill_layer) {
                    db::Drill drill;
                    drill.header.type = db::EntityType::Drill;
                    drill.header.definition_id = step_id;
                    drill.header.source = feature_source;
                    drill.start_layer = matched != matrix_layers.end() ? matched->second->startName : "";
                    drill.end_layer = matched != matrix_layers.end() ? matched->second->endName : "";
                    if (feature->type == odb::FeaturesFile::FeatureRecord::Type::Pad) {
                        drill.location = to_point(feature->x, feature->y, layer_factor);
                        const auto* brush = builder.store().find<db::SymbolDefinition>(definitions[feature->sym_num]);
                        drill.diameter_mm = brush && brush->decode_ok && brush->shape == db::SymbolDefinition::Shape::Circle ? brush->width_mm : 0.0;
                        drill.kind = db::DrillKind::Through;
                    } else if (feature->type == odb::FeaturesFile::FeatureRecord::Type::Line) {
                        const auto a = to_point(feature->xs, feature->ys, layer_factor);
                        const auto b = to_point(feature->xe, feature->ye, layer_factor);
                        drill.location = db::Point((a.x() / 2 + b.x() / 2), (a.y() / 2 + b.y() / 2));
                        const double dx = db::coord_to_mm(b.x() - a.x());
                        const double dy = db::coord_to_mm(b.y() - a.y());
                        const auto* brush = builder.store().find<db::SymbolDefinition>(definitions[feature->sym_num]);
                        drill.slot_width_mm = brush && brush->decode_ok && brush->shape == db::SymbolDefinition::Shape::Circle ? brush->width_mm : 0.0;
                        drill.slot_height_mm = std::hypot(dx, dy) + drill.slot_width_mm;
                        drill.rotation_deg = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846 - 90.0;
                        drill.kind = db::DrillKind::Slot;
                    }
                    if (drill.kind == db::DrillKind::Unknown) {
                        ++res.unknown_records;
                        machining_complete = false;
                    }
                    machining.push_back(drill);
                    builder.add(db::EntityPayload{std::move(drill)});
                    ++res.drills;
                }
            }

            // components
            const auto& component_file = layer_ptr->GetComponentsFile();
            const auto component_records = component_file.GetComponentRecords();
            const bool bottom = lower_ascii(component_file.GetLayerName()).find("bot") != std::string::npos;
            for (size_t component_index = 0; component_index < component_records.size(); ++component_index) {
                const auto& record = component_records[component_index];
                if (!record)
                    continue;
                db::Component component;
                component.header.type = db::EntityType::Component;
                component.header.definition_id = step_id;
                component.header.source = {fingerprint, const_cast<odb::ComponentsFile&>(component_file).GetPath().string(),
                                           db::RecordCategory::Components,
                                           static_cast<int64_t>(component_index), -1, -1};
                component.refdes = record->compName;
                component.part_name = record->partName;
                component.package_ref = std::to_string(record->pkgRef);
                component.footprint_name = component.part_name;
                component.location = to_point(record->locationX, record->locationY, factor);
                component.rotation_deg = record->rotation;
                component.mirror = bottom;
                component.mirror_text = record->mirror ? "M" : "N";
                for (const auto& property : record->m_propertyRecords) {
                    if (!property)
                        continue;
                    db::ComponentProperty value;
                    value.name = property->name;
                    value.value = property->value;
                    for (double number : property->floatValues)
                        value.numbers.push_back(std::to_string(number));
                    const auto key = lower_ascii(property->name);
                    if (key == "part_number")
                        component.part_number = property->value;
                    else if (key == "device")
                        component.device_name = property->value;
                    else if (key == "footprint" && !db::blank_field(property->value)) {
                        if (component.legacy_footprint_name.empty())
                            component.legacy_footprint_name = component.footprint_name;
                        component.footprint_name = property->value;
                    }
                    component.properties.push_back(std::move(value));
                }
                const auto component_id = builder.add(db::EntityPayload{std::move(component)});
                if (!component_id.valid())
                    continue;
                components.push_back({component_id, bottom, static_cast<unsigned int>(component_index)});
                ++res.components;

                for (const auto& toeprint : record->m_toeprintRecords) {
                    if (!toeprint)
                        continue;
                    db::Pin pin;
                    pin.header.type = db::EntityType::Pin;
                    pin.header.definition_id = step_id;
                    pin.header.source = {fingerprint, const_cast<odb::ComponentsFile&>(component_file).GetPath().string(),
                                         db::RecordCategory::Components,
                                         static_cast<int64_t>(component_index), -1, -1};
                    pin.component_id = component_id;
                    pin.name = toeprint->name;
                    pin.location = to_point(toeprint->locationX, toeprint->locationY, factor);
                    const auto pin_id = builder.add(db::EntityPayload{std::move(pin)});
                    if (!pin_id.valid())
                        continue;
                    toeprint_pins.emplace(std::make_tuple(bottom, static_cast<unsigned int>(component_index),
                                                           static_cast<unsigned int>(toeprint->pinNumber)),
                                          pin_id);
                    pins_by_step[step_key].push_back({pin_id, component_id, toeprint->netNumber,
                                                      toeprint->subnetNumber, toeprint->name});
                }
            }
        }

        // ── netlists + eda 网络 ──────────────────────────────────────────
        std::map<std::string, db::EntityId> nets_by_name;
        std::vector<db::EntityId> net_ids;
        const auto add_net = [&](db::NetIntent net) {
            const auto name = net.net_name;
            auto existing = nets_by_name.find(name);
            if (existing != nets_by_name.end()) {
                auto* current = builder.store().find<db::NetIntent>(existing->second);
                if (current) {
                    auto merged = *current;
                    merged.members.insert(merged.members.end(), net.members.begin(), net.members.end());
                    if (!net.attribute_text.empty()) {
                        merged.attribute_text = net.attribute_text;
                        merged.attributes = net.attributes;
                    }
                    merged.complete = merged.complete && net.complete;
                    builder.store().replace(existing->second, db::EntityPayload{std::move(merged)});
                }
                return existing->second;
            }
            const auto id = builder.add(db::EntityPayload{net});
            if (id.valid()) {
                nets_by_name.emplace(name, id);
                net_ids.push_back(id);
            }
            return id;
        };

        // CAD netlist
        for (const auto& [netlist_name, netlist] : step_ptr->GetNetlistsByName()) {
            if (!netlist)
                continue;
            const auto key = lower_ascii(netlist_name);
            if (key.find("cadnet") == std::string::npos && !net_ids.empty())
                continue; // 优先 CAD 网表，保留 refnet 作为兜底
            for (const auto& record : netlist->GetNetRecords()) {
                if (!record)
                    continue;
                db::NetIntent net;
                net.header.type = db::EntityType::NetIntent;
                net.header.definition_id = step_id;
                net.header.source = {fingerprint, const_cast<odb::NetlistFile&>(*netlist).GetPath().string(),
                                     db::RecordCategory::Netlist,
                                     static_cast<int64_t>(record->serialNumber), -1, -1};
                net.net_name = record->netName;
                net.serial_number = record->serialNumber;
                net.complete = true;
                add_net(std::move(net));
            }
            for (const auto& point : netlist->GetNetPointRecords()) {
                if (!point)
                    continue;
                // 找同 serial 的 net（按 netNumber）
                for (const auto& id : net_ids) {
                    auto* current = builder.store().find<db::NetIntent>(id);
                    if (!current || current->serial_number != static_cast<int64_t>(point->netNumber))
                        continue;
                    auto updated = *current;
                    db::NetPoint converted;
                    converted.location = to_point(point->x, point->y, factor);
                    converted.radius_mm = point->radius * factor;
                    converted.width_mm = point->width * factor;
                    converted.height_mm = point->height * factor;
                    converted.side = static_cast<char>(point->side == odb::NetlistFile::NetPointRecord::Down
                                                           ? 'D'
                                                           : point->side == odb::NetlistFile::NetPointRecord::Both ? 'B'
                                                                                                                   : 'T');
                    converted.endpoint = point->epoint;
                    converted.exposure = point->exp;
                    updated.points.push_back(converted);
                    builder.store().replace(id, db::EntityPayload{std::move(updated)});
                    break;
                }
            }
            break;
        }

        // EDA networks
        const auto& eda = step_ptr->GetEdaDataFile();
        const auto eda_layers = eda.GetLayerNames();
        std::vector<db::EntityId> eda_net_ids;
        for (const auto& record : eda.GetNetRecords()) {
            if (!record)
                continue;
            db::NetIntent net;
            net.header.type = db::EntityType::NetIntent;
            net.header.definition_id = step_id;
            net.header.source = {fingerprint, const_cast<odb::EdaDataFile&>(eda).GetPath().string(), db::RecordCategory::EdaData,
                                 static_cast<int64_t>(record->index), -1, -1};
            net.net_name = record->name;
            net.serial_number = record->index;
            net.complete = true;
            for (const auto& subnet : record->m_subnetRecords) {
                if (!subnet)
                    continue;
                if (subnet->type == odb::EdaDataFile::NetRecord::SubnetRecord::Type::Toeprint) {
                    const auto bottom = subnet->side == Odb::Lib::BoardSide::Bottom;
                    const auto toe = toeprint_pins.find(std::make_tuple(
                        bottom, subnet->componentNumber, subnet->toeprintNumber));
                    if (toe == toeprint_pins.end())
                        continue;
                    net.members.push_back({toe->second, db::EntityType::Pin, db::NetMemberRole::Pin,
                                           static_cast<int64_t>(subnet->index), false,
                                           net.header.source, false});
                    continue;
                }
                for (const auto& feature_id : subnet->m_featureIdRecords) {
                    if (!feature_id || feature_id->layerNumber >= eda_layers.size())
                        continue;
                    const auto layer_key = lower_ascii(eda_layers[feature_id->layerNumber]);
                    const auto found = features_by_layer.find(layer_key);
                    if (found == features_by_layer.end() ||
                        feature_id->featureNumber >= found->second.size())
                        continue;
                    const auto ref = found->second[feature_id->featureNumber];
                    if (!ref.id.valid())
                        continue;
                    net.members.push_back({ref.id, ref.type,
                                           feature_id->type == odb::EdaDataFile::FeatureIdRecord::Type::Hole
                                               ? db::NetMemberRole::Hole
                                               : db::NetMemberRole::Copper,
                                           static_cast<int64_t>(subnet->index), subnet->type ==
                                                                                     odb::EdaDataFile::NetRecord::SubnetRecord::Type::Via,
                                           net.header.source, false});
                }
            }
            const auto id = add_net(std::move(net));
            if (id.valid())
                eda_net_ids.push_back(id);
        }
        res.nets += net_ids.size();

        // 引脚网络名回填
        for (const auto& pin : pins_by_step[step_key]) {
            auto* current = builder.store().find<db::Pin>(pin.pin_id);
            if (!current)
                continue;
            auto updated = *current;
            if (pin.net_number < eda.GetNetRecords().size()) {
                const auto& net = eda.GetNetRecords()[pin.net_number];
                if (net && !net->name.empty()) {
                    updated.net = net->name;
                    updated.net_known = true;
                }
            }
            builder.store().replace(pin.pin_id, db::EntityPayload{std::move(updated)});
        }

        // 父 Step 的实例由后续统一创建
        auto* step_current = builder.store().find<db::StepDefinition>(step_id);
        if (step_current) {
            auto updated = *step_current;
            updated.machining = std::move(machining);
            updated.machining_complete = machining_complete;
            builder.store().replace(step_id, db::EntityPayload{std::move(updated)});
        }
        step_builds.push_back(std::move(build));
        (void)components;
    }

    // ── STEP-REPEAT 实例 ─────────────────────────────────────────────────
    for (const auto& build : step_builds) {
        int order = 0;
        for (const auto& [parent, repeat] : build.repeats) {
            if (!repeat)
                continue;
            const auto child = step_ids.find(lower_ascii(repeat->name));
            if (child == step_ids.end()) {
                ++res.unknown_records;
                continue;
            }
            db::StepInstance instance;
            instance.header.type = db::EntityType::StepInstance;
            instance.header.definition_id = parent;
            instance.header.source = {fingerprint, "steps/" + build.name + "/stephdr",
                                      db::RecordCategory::StepHeader, order, -1, -1};
            instance.step_definition_id = child->second;
            instance.step_name = repeat->name;
            instance.name = build.name + "/" + repeat->name + "#" + std::to_string(order);
            instance.origin = to_point(repeat->x, repeat->y, factor);
            instance.dx_mm = repeat->dx * factor;
            instance.dy_mm = repeat->dy * factor;
            instance.nx = repeat->nx > 0 ? static_cast<uint32_t>(repeat->nx) : 1u;
            instance.ny = repeat->ny > 0 ? static_cast<uint32_t>(repeat->ny) : 1u;
            instance.angle_deg = repeat->angle;
            instance.mirror = repeat->mirror;
            instance.flip = repeat->flip;
            instance.order = order++;
            const auto nx = instance.nx;
            const auto ny = instance.ny;
            const auto id = builder.add(db::EntityPayload{std::move(instance)});
            if (id.valid())
                res.instances += size_t(nx) * size_t(ny);
        }
    }

    // 回填父 Step 的有序实例清单并检测环
    {
        std::map<db::EntityId, std::vector<db::EntityId>> graph;
        std::map<db::EntityId, std::vector<std::pair<int, db::EntityId>>> ordered;
        builder.store().for_each([&](db::EntityPayloadRef ref) {
            std::visit([&](const auto& wrapped) {
                const auto& value = wrapped.get();
                using U = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<U, db::StepInstance>) {
                    graph[value.header.definition_id].push_back(value.step_definition_id);
                    ordered[value.header.definition_id].emplace_back(value.order, value.header.id);
                }
            },
                       ref);
        });
        std::set<db::EntityId> visiting, finished;
        std::function<bool(db::EntityId)> visit = [&](db::EntityId step) -> bool {
            if (finished.count(step))
                return true;
            if (!visiting.insert(step).second)
                return false;
            auto it = graph.find(step);
            if (it != graph.end())
                for (const auto& child : it->second)
                    if (!visit(child))
                        return false;
            visiting.erase(step);
            finished.insert(step);
            return true;
        };
        for (const auto& build : step_builds) {
            if (!visit(build.step_id)) {
                res.error = "recursive step reference detected";
                return res;
            }
        }
        for (const auto& build : step_builds) {
            const auto* step = builder.store().find<db::StepDefinition>(build.step_id);
            if (!step)
                continue;
            auto copy = *step;
            copy.instances.clear();
            auto it = ordered.find(build.step_id);
            if (it != ordered.end()) {
                std::sort(it->second.begin(), it->second.end());
                for (const auto& [order, id] : it->second) {
                    (void)order;
                    copy.instances.push_back(id);
                }
            }
            builder.store().replace(build.step_id, db::EntityPayload{std::move(copy)});
        }
    }

    if (!res.error.empty())
        return res;

    manifest.source_fingerprint = fingerprint;
    builder.sources.set_fingerprint(fingerprint);
    builder.sources.set_files(std::move(source_files));
    builder.sources.set_origin(fs::absolute(root).lexically_normal().string());
    auto sources = std::make_shared<const db::SourceRecordStore>(std::move(builder.sources));
    const auto commit = doc.adopt(builder.finish(), std::move(sources), manifest);
    if (!commit.ok) {
        res.error = commit.error;
        return res;
    }
    res.ok = true;
    return res;
}

ImportResult import_odb_archive(db::PcbDocument& doc,
                                const fs::path& archive,
                                const std::string& operator_id,
                                CancelCheck cancelled) {
    ImportResult res;
    if (!fs::is_regular_file(archive)) {
        res.error = "archive not found: " + archive.string();
        return res;
    }
    res = import_odb_directory(doc, archive, operator_id, cancelled);
    if (res.ok)
        doc.set_source_origin(fs::absolute(archive).lexically_normal().string());
    return res;
}

} // namespace easydrc::io

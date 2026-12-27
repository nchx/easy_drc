// ============================================================================
// easydrc/io/odb_importer.cpp — ODB++ 导入（OdbDesign FileModel）
//
// libarchive 准备目录或归档，OdbDesign FileModel 解析 ODB++ 记录。
// 本文件完成类型化模型到 EasyDRC 实体的映射和来源账本登记。
// ============================================================================
#include "odb_importer.hpp"
#include "odb_source.hpp"
#include "odb_standard_symbols.hpp"
#include "../db/builder.hpp"
#include "../db/geometry_types.hpp"

#include <OdbDesign.h>
#include <dbPolygonTools.h>
#include <dbRegion.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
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

db::Units parse_units(const std::string& units) {
    const auto key = lower_ascii(units);
    if (key == "inch" || key == "in") return db::Units::Inches;
    if (key == "mm") return db::Units::Millimeters;
    return db::Units::Unknown;
}

double unit_factor(const std::string& units) {
    return parse_units(units) == db::Units::Inches ? 25.4 : 1.0;
}

std::string trim_ascii(std::string text) {
    const auto first = std::find_if_not(text.begin(), text.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    });
    const auto last = std::find_if_not(text.rbegin(), text.rend(), [](unsigned char c) {
                          return std::isspace(c) != 0;
                      }).base();
    if (first >= last)
        return {};
    return std::string(first, last);
}

std::string declared_tool_units(const db::SourceRecordStore::Files& files,
                                const std::string& layer_directory,
                                const std::string& parsed_units) {
    const auto parent = fs::path(layer_directory).lexically_normal().generic_string();
    for (const char* filename : {"tools", "tools.Z", "tools.z", "tools.gz"}) {
        const auto key = parent.empty() ? std::string(filename)
                                        : parent + "/" + filename;
        const auto file = files.find(key);
        if (file == files.end() || !file->second.text)
            continue;
        std::istringstream input(*file->second.text);
        for (std::string line; std::getline(input, line);) {
            line = trim_ascii(std::move(line));
            const auto separator = line.find('=');
            if (separator == std::string::npos ||
                lower_ascii(trim_ascii(line.substr(0, separator))) != "units")
                continue;
            return lower_ascii(trim_ascii(line.substr(separator + 1)));
        }
        return {};
    }
    return lower_ascii(parsed_units);
}

using AttributeNames = std::map<std::string, std::string>;
AttributeNames attribute_names(const db::SourceRecordStore::Files& files, const std::string& path) {
    AttributeNames names;
    auto file = files.find(path);
    if (file == files.end() || !file->second.text)
        return names;
    std::istringstream input(*file->second.text);
    for (std::string line; std::getline(input, line);) {
        if (line.empty() || line.front() != '@')
            continue;
        std::istringstream row(line.substr(1));
        std::string id, name;
        if (row >> id >> name)
            names[id] = lower_ascii(name);
    }
    return names;
}

db::FeatureAttributes read_attributes(const odb::FeaturesFile::FeatureRecord& feature, const AttributeNames& names = {}) {
    const auto& assignments = feature.GetAttributeLookupTable();
    if (assignments.empty())
        return {};
    std::vector<db::FeatureAttribute> attributes;
    attributes.reserve(assignments.size());
    // OdbDesign exposes the assignments, while the source tables carry value types.
    // Keep unexpanded IDs and values verbatim for traceability.
    for (const auto& [name, value] : assignments) {
        attributes.push_back({name, value});
        auto it = names.find(name);
        if (it != names.end() && it->second == ".smd") {
            if (value.empty() || value == "1" || lower_ascii(value) == "true")
                attributes.push_back({".smd", true});
            else if (value == "0" || lower_ascii(value) == "false")
                attributes.push_back({".smd", false});
            else
                attributes.push_back({".smd", value});
        } else if (it == names.end() && !name.empty() && name.find_first_not_of("0123456789") == std::string::npos)
            attributes.push_back({".unresolved", name});
    }
    return std::make_shared<const std::vector<db::FeatureAttribute>>(std::move(attributes));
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
    const auto has_component = [&](const std::string& component) {
        size_t position = 0;
        while ((position = text.find(component, position)) != std::string::npos) {
            const bool left =
                position == 0 || text[position - 1] == '/' || text[position - 1] == '\\';
            const size_t end = position + component.size();
            const bool right =
                end == text.size() || text[end] == '/' || text[end] == '\\';
            if (left && right)
                return true;
            position = end;
        }
        return false;
    };
    for (const char* component : {"tools", "tools.z", "tools.gz"})
        if (has_component(component))
            return db::RecordCategory::Tools;
    if (text.find("symbols") != std::string::npos)
        return db::RecordCategory::Symbol;
    return db::RecordCategory::MiscInfo;
}

db::LayerType matrix_type(odb::MatrixFile::LayerRecord::Type type) {
    using Source = odb::MatrixFile::LayerRecord::Type;
    using Layer = db::LayerType;
    switch (type) {
    case Source::Signal: return Layer::Signal;
    case Source::PowerGround: return Layer::PowerGround;
    case Source::Dielectric: return Layer::Dielectric;
    case Source::Mixed: return Layer::Mixed;
    case Source::SolderMask: return Layer::SolderMask;
    case Source::SolderPaste: return Layer::SolderPaste;
    case Source::SilkScreen: return Layer::SilkScreen;
    case Source::Drill: return Layer::Drill;
    case Source::Rout: return Layer::Rout;
    case Source::Document: return Layer::Document;
    case Source::Component: return Layer::Component;
    case Source::Mask: return Layer::Mask;
    case Source::ConductivePaste: return Layer::ConductivePaste;
    }
    return Layer::Unknown;
}

db::LayerContext matrix_context(odb::MatrixFile::LayerRecord::Context context) {
    using Source = odb::MatrixFile::LayerRecord::Context;
    switch (context) {
    case Source::Misc: return db::LayerContext::Misc;
    case Source::Board: return db::LayerContext::Board;
    }
    return db::LayerContext::Unknown;
}

bool stack_layer_type(odb::MatrixFile::LayerRecord::Type type) {
    using Type = odb::MatrixFile::LayerRecord::Type;
    return type == Type::Signal || type == Type::PowerGround ||
           type == Type::Dielectric || type == Type::Mixed;
}

bool copper_layer_type(odb::MatrixFile::LayerRecord::Type type) {
    using Type = odb::MatrixFile::LayerRecord::Type;
    return type == Type::Signal || type == Type::PowerGround || type == Type::Mixed;
}

bool strict_double(const std::string& text, double& value) {
    if (text.empty())
        return false;
    try {
        size_t used = 0;
        const double parsed = std::stod(text, &used);
        while (used < text.size() && std::isspace(static_cast<unsigned char>(text[used])))
            ++used;
        if (used != text.size() || !std::isfinite(parsed))
            return false;
        value = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

struct ComputedLayerStack {
    std::vector<db::LayerStackSlice> slices;
    std::unordered_map<std::string, size_t> copper_by_name;
    size_t first_outer = std::numeric_limits<size_t>::max();
    size_t last_outer = std::numeric_limits<size_t>::max();
    bool complete = false;
    double thickness_mm = 0.0;
    std::string thickness_source;
};

ComputedLayerStack compute_layer_stack(const odb::StepDirectory& step,
                                       const odb::MatrixFile& matrix,
                                       const std::filesystem::path& source_root) {
    ComputedLayerStack result;
    std::unordered_map<std::string, const odb::LayerDirectory*> layer_directories;
    std::set<std::string> ambiguous_directories;
    for (const auto& [name, layer] : step.GetLayersByName()) {
        if (!layer)
            continue;
        const auto key = lower_ascii(name);
        if (!layer_directories.emplace(key, layer.get()).second)
            ambiguous_directories.insert(key);
    }

    std::vector<const odb::MatrixFile::LayerRecord*> stack_records;
    std::vector<const odb::MatrixFile::LayerRecord*> copper_records;
    for (const auto& record : matrix.GetLayerRecords()) {
        if (!record || record->context != odb::MatrixFile::LayerRecord::Context::Board ||
            !stack_layer_type(record->type))
            continue;
        stack_records.push_back(record.get());
        if (copper_layer_type(record->type))
            copper_records.push_back(record.get());
    }
    const auto by_row = [](const auto* a, const auto* b) {
        if (a->row != b->row)
            return a->row < b->row;
        return lower_ascii(a->name) < lower_ascii(b->name);
    };
    std::sort(stack_records.begin(), stack_records.end(), by_row);
    std::sort(copper_records.begin(), copper_records.end(), by_row);

    const bool has_outer_copper = copper_records.size() >= 2;
    const int first_row = has_outer_copper ? copper_records.front()->row : -1;
    const int last_row = has_outer_copper ? copper_records.back()->row : -1;
    std::set<int> rows;
    bool rows_unique = true;
    bool all_thicknesses_confirmed = true;
    double total_thickness = 0.0;

    for (const auto* record : stack_records) {
        if (has_outer_copper && (record->row < first_row || record->row > last_row))
            continue;
        db::LayerStackSlice slice;
        slice.layer_name = record->name;
        slice.layer_type = matrix_type(record->type);
        slice.row = record->row;
        rows_unique &= rows.insert(record->row).second;

        const auto key = lower_ascii(record->name);
        const auto directory = layer_directories.find(key);
        if (directory != layer_directories.end() &&
            directory->second != nullptr &&
            !ambiguous_directories.count(key)) {
            const auto& attrlist = directory->second->GetAttrListFile();
            std::map<std::string, std::string> attrs;
            for (const auto& [name, value] : attrlist.GetAttributes())
                attrs[lower_ascii(name)] = value;
            const auto units = parse_units(attrlist.GetUnits());

            const bool dielectric_layer =
                record->type ==
                odb::MatrixFile::LayerRecord::Type::Dielectric;
            double source_thickness = 0.0;
            const bool has_relevant_thickness = strict_double(
                attrs[dielectric_layer ? ".layer_dielectric"
                                       : ".copper_weight"],
                source_thickness);
            const double thickness =
                dielectric_layer
                    ? (units == db::Units::Inches
                           ? source_thickness * 25.4
                           : source_thickness)
                    : (units == db::Units::Inches
                           ? source_thickness * 0.0343
                           : source_thickness / 1000.0);
            if (has_relevant_thickness && source_thickness >= 0.0 &&
                units != db::Units::Unknown &&
                std::isfinite(thickness) && thickness > 0.0) {
                slice.thickness_mm = thickness;
                slice.thickness_confirmed = true;
                total_thickness += thickness;
            }
            if (!result.thickness_source.empty())
                result.thickness_source += "; ";
            const auto relative =
                directory->second->GetPath().lexically_relative(source_root);
            result.thickness_source +=
                (relative.empty() ? directory->second->GetPath().filename()
                                  : relative)
                    .generic_string();
        }
        all_thicknesses_confirmed &= slice.thickness_confirmed;

        const auto index = result.slices.size();
        if (copper_layer_type(record->type))
            result.copper_by_name.emplace(key, index);
        if (copper_layer_type(record->type) && record->row == first_row)
            result.first_outer = index;
        if (copper_layer_type(record->type) && record->row == last_row)
            result.last_outer = index;
        result.slices.push_back(std::move(slice));
    }

    bool dielectric_between_adjacent_copper = true;
    std::optional<size_t> previous_copper;
    bool dielectric_since_previous = false;
    for (size_t i = 0; i < result.slices.size(); ++i) {
        const auto& slice = result.slices[i];
        if (slice.layer_type == db::LayerType::Dielectric) {
            dielectric_since_previous = true;
        } else if (slice.layer_type == db::LayerType::Signal ||
                   slice.layer_type == db::LayerType::Mixed ||
                   slice.layer_type == db::LayerType::PowerGround) {
            if (previous_copper && !dielectric_since_previous)
                dielectric_between_adjacent_copper = false;
            previous_copper = i;
            dielectric_since_previous = false;
        }
    }

    result.complete =
        has_outer_copper && result.slices.size() >= 3 && rows_unique &&
        all_thicknesses_confirmed && dielectric_between_adjacent_copper &&
        result.first_outer != std::numeric_limits<size_t>::max() &&
        result.last_outer != std::numeric_limits<size_t>::max() &&
        std::isfinite(total_thickness) && total_thickness > 0.0;
    if (result.complete) {
        result.thickness_mm = total_thickness;
        double z = 0.0;
        for (auto& slice : result.slices) {
            slice.top_z_mm = z;
            z -= slice.thickness_mm;
            slice.bottom_z_mm = z;
        }
    }
    return result;
}

struct DrillSpan {
    db::DrillKind kind = db::DrillKind::Unknown;
    bool confirmed = false;
    double z_min_mm = 0.0;
    double z_max_mm = 0.0;
};

DrillSpan infer_drill_span(const ComputedLayerStack& stack,
                           const std::string& start_name,
                           const std::string& end_name) {
    if (!stack.complete || start_name.empty() || end_name.empty())
        return {};
    const auto start_key = lower_ascii(start_name);
    const auto end_key = lower_ascii(end_name);
    if (start_key == end_key)
        return {};
    const auto start = stack.copper_by_name.find(start_key);
    const auto end = stack.copper_by_name.find(end_key);
    if (start == stack.copper_by_name.end() || end == stack.copper_by_name.end())
        return {};

    const auto& a = stack.slices[start->second];
    const auto& b = stack.slices[end->second];
    const double z_min = std::min(a.bottom_z_mm, b.bottom_z_mm);
    const double z_max = std::max(a.top_z_mm, b.top_z_mm);
    if (!std::isfinite(z_min) || !std::isfinite(z_max) || z_max <= z_min)
        return {};

    DrillSpan span;
    span.confirmed = true;
    span.z_min_mm = z_min;
    span.z_max_mm = z_max;
    const bool start_outer =
        start->second == stack.first_outer || start->second == stack.last_outer;
    const bool end_outer =
        end->second == stack.first_outer || end->second == stack.last_outer;
    const bool through =
        (start->second == stack.first_outer && end->second == stack.last_outer) ||
        (start->second == stack.last_outer && end->second == stack.first_outer);
    if (through)
        span.kind = db::DrillKind::Through;
    else if (start_outer || end_outer)
        span.kind = db::DrillKind::Blind;
    else
        span.kind = db::DrillKind::Buried;
    return span;
}

struct DrillToolMatch {
    db::Plating plating = db::Plating::Unknown;
    double drill_diameter_mm = 0.0;
};

class DrillToolIndex {
public:
    DrillToolIndex() = default;

    DrillToolIndex(const odb::ToolsFile& tools, double source_unit_factor,
                   const std::string& units_text) {
        const auto tools_units = lower_ascii(units_text);
        const auto units = parse_units(tools_units);
        // The bundled OdbDesign parser exposes its UNITS header token instead
        // of the value for some tools files. Raw source parsing above supplies
        // the actual unit; this fallback keeps those files on the layer's unit.
        const bool inherit_source_units =
            tools_units.empty() || tools_units == "units";
        if (inherit_source_units) {
            if (!std::isfinite(source_unit_factor) ||
                source_unit_factor <= 0.0)
                return;
        } else if (units == db::Units::Unknown) {
            return;
        }
        const double factor =
            inherit_source_units ? source_unit_factor : unit_factor(tools_units);
        const double scale = factor / 1000.0;
        entries_.reserve(tools.GetTools().size());
        for (const auto& [number, tool] : tools.GetTools()) {
            (void)number;
            if (!tool)
                continue;
            const double match_size =
                tool->finishSize > 0.0 ? tool->finishSize : tool->drillSize;
            if (!std::isfinite(match_size) || match_size <= 0.0)
                continue;

            DrillToolEntry entry;
            entry.match_size_mm = match_size * scale;
            if (!std::isfinite(entry.match_size_mm) ||
                entry.match_size_mm <= 0.0)
                continue;
            using ToolType = odb::ToolsFile::ToolsRecord::Type;
            switch (tool->type) {
            case ToolType::Plated:
            case ToolType::Via:
                entry.plating = db::Plating::Plated;
                break;
            case ToolType::NonPlated:
                entry.plating = db::Plating::Unplated;
                break;
            }
            if (std::isfinite(tool->drillSize) && tool->drillSize > 0.0 &&
                std::isfinite(tool->drillSize * scale)) {
                entry.has_cutter = true;
                entry.cutter_mm = tool->drillSize * scale;
            }
            entries_.push_back(entry);
        }
        std::sort(entries_.begin(), entries_.end(),
                  [](const DrillToolEntry& left,
                     const DrillToolEntry& right) {
                      return left.match_size_mm < right.match_size_mm;
                  });
    }

    DrillToolMatch match(double finished_diameter_mm) const {
        DrillToolMatch match;
        if (!std::isfinite(finished_diameter_mm) ||
            finished_diameter_mm <= 0.0 || entries_.empty())
            return match;

        // Metric feature apertures can be rounded to 0.01 um while the tool
        // table retains 0.0001 um. Never pick the nearest of competing tools.
        const double tolerance = 0.000005 + 1e-12;
        const double lower = finished_diameter_mm - tolerance;
        const double upper = finished_diameter_mm + tolerance;
        const auto begin = std::upper_bound(
            entries_.begin(), entries_.end(), lower,
            [](double value, const DrillToolEntry& entry) {
                return value < entry.match_size_mm;
            });
        const auto end = std::lower_bound(
            begin, entries_.end(), upper,
            [](const DrillToolEntry& entry, double value) {
                return entry.match_size_mm < value;
            });
        if (begin == end)
            return match;

        // Require an exact decimal round-trip for sizes outside half a DBU.
        // This fallback affects tool identification only, not the hit geometry.
        for (auto it = begin; it != end; ++it) {
            if (it->match_size_mm != begin->match_size_mm) return match;
            if (std::abs(it->match_size_mm - finished_diameter_mm) < db::kQ_MM / 2) continue;
            if (std::abs(std::floor(it->match_size_mm * 1e5 + 0.50000001) / 1e5 - finished_diameter_mm) > 1e-10)
                return match;
        }

        std::set<db::Plating> platings;
        std::set<double> cutters;
        bool cutters_complete = true;
        for (auto entry = begin; entry != end; ++entry) {
            platings.insert(entry->plating);
            if (entry->has_cutter)
                cutters.insert(entry->cutter_mm);
            else
                cutters_complete = false;
        }
        if (platings.size() == 1)
            match.plating = *platings.begin();
        if (cutters_complete && cutters.size() == 1 &&
            *cutters.begin() > 0.0)
            match.drill_diameter_mm = *cutters.begin();
        return match;
    }

private:
    struct DrillToolEntry {
        double match_size_mm = 0.0;
        db::Plating plating = db::Plating::Unknown;
        bool has_cutter = false;
        double cutter_mm = 0.0;
    };

    std::vector<DrillToolEntry> entries_;
};

db::Contour read_ring(const odb::ContourPolygon& contour, double factor) {
    db::Contour ring;
    const auto origin = to_point(contour.xStart, contour.yStart, factor);
    auto start = origin;
    for (const auto& part : contour.m_polygonParts) {
        if (!part)
            throw std::invalid_argument("missing surface contour segment");
        const auto end = to_point(part->endX, part->endY, factor);
        if (part->type == odb::ContourPolygon::PolygonPart::Type::Segment) {
            if (start != end)
                ring.emplace_back(db::Edge(start, end));
        } else {
            ring.emplace_back(db::Arc{start, end, to_point(part->xCenter, part->yCenter, factor), part->isClockwise});
        }
        start = end;
    }
    // The end-contour record closes the ring.
    if (start != origin)
        ring.emplace_back(db::Edge(start, origin));
    return ring;
}

bool degenerate_ring(const db::Contour& ring) {
    if (ring.empty())
        return true;
    db::Box box;
    db::Point initial;
    db::Point previous;
    bool first = true;
    for (const auto& segment : ring) {
        const auto* edge = std::get_if<db::Edge>(&segment);
        const auto* arc = std::get_if<db::Arc>(&segment);
        if (!edge && !arc)
            return true;
        const auto start = edge ? edge->p1() : arc->start;
        const auto end = edge ? edge->p2() : arc->end;
        if (!first && start != previous)
            return true;
        if (arc && arc->start == arc->center)
            return true;
        box += edge ? edge->bbox() : arc->bbox();
        previous = end;
        if (first)
            initial = start;
        first = false;
    }
    return first || previous != initial || box.left() == box.right() || box.bottom() == box.top();
}

template<class Record>
db::Outline read_contours(const Record& feature, double factor) {
    std::vector<db::SurfaceIsland> islands;
    bool have_outer = false;
    bool current_island_valid = false;
    for (const auto& contour : feature.m_contourPolygons) {
        if (!contour)
            throw std::invalid_argument("missing surface contour");
        auto ring = read_ring(*contour, factor);
        if (contour->type == odb::ContourPolygon::Type::Hole) {
            if (!have_outer)
                throw std::invalid_argument("surface hole has no outer contour");
            if (current_island_valid && !degenerate_ring(ring))
                islands.back().holes.push_back(std::move(ring));
        } else {
            have_outer = true;
            current_island_valid = !degenerate_ring(ring);
            if (current_island_valid)
                islands.push_back({std::move(ring), {}});
        }
    }
    return islands.empty() ? nullptr : std::make_shared<const db::OutlineBlock>(std::move(islands));
}

using Package = odb::EdaDataFile::PackageRecord;

db::Outline package_outline(const Package::OutlineRecord& record, double factor) {
    using Type = Package::OutlineRecord::Type;
    if (record.type == Type::Contour) return read_contours(record, factor);
    db::Contour ring;
    if (record.type == Type::Circle) {
        if (!(record.radius > 0)) return {};
        const auto center = to_point(record.xCenter, record.yCenter, factor);
        const auto start = to_point(record.xCenter + record.radius, record.yCenter, factor);
        ring.emplace_back(db::Arc{start, start, center, true});
    } else {
        const bool square = record.type == Type::Square;
        const double x = square ? record.xCenter - record.halfSide : record.lowerLeftX;
        const double y = square ? record.yCenter - record.halfSide : record.lowerLeftY;
        const double w = square ? 2 * record.halfSide : record.width;
        const double h = square ? 2 * record.halfSide : record.height;
        if (!(w > 0 && h > 0)) return {};
        const auto a = to_point(x, y, factor), b = to_point(x+w, y+h, factor);
        const db::Point c(a.x(), b.y()), d(b.x(), a.y());
        ring = {db::Edge(a,c), db::Edge(c,b), db::Edge(b,d), db::Edge(d,a)};
    }
    if (degenerate_ring(ring)) return {};
    std::vector<db::SurfaceIsland> islands;
    islands.push_back({std::move(ring), {}});
    return std::make_shared<const db::OutlineBlock>(std::move(islands));
}

db::FootprintDefinition read_package(const Package& record, const std::string& units) {
    db::FootprintDefinition fp;
    fp.header.type = db::EntityType::FootprintDefinition;
    fp.name = record.name;
    fp.units = units;
    const auto factor = unit_factor(units);
    fp.pitch_mm = record.pitch * factor;
    fp.declared_bounds = db::Box(to_point(record.xMin, record.yMin, factor),
                                 to_point(record.xMax, record.yMax, factor));
    const auto outlines = [&](const Package::OutlineRecord::Vector& records, std::vector<db::Outline>& out) {
        for (const auto& item : records) {
            db::Outline shape;
            try {
                if (item) shape = package_outline(*item, factor);
            } catch (const std::logic_error&) {
                // Bad optional contours must not suppress unrelated pins or copper.
            }
            if (shape) out.push_back(std::move(shape));
            else fp.geometry_complete = false;
        }
        if (out.empty()) fp.geometry_complete = false;
    };
    outlines(record.m_outlineRecords, fp.outlines);
    fp.pins.resize(record.m_pinRecords.size());
    for (size_t i = 0; i < fp.pins.size(); ++i) {
        const auto& src = record.m_pinRecords[i];
        if (!src) { fp.geometry_complete = false; continue; }
        auto& pin = fp.pins[i];
        pin.name = src->name;
        pin.center = to_point(src->xCenter, src->yCenter, factor);
        outlines(src->m_outlineRecords, pin.outlines);
    }
    return fp;
}

template <class Iterator>
db::Contour ring_from_points(Iterator first, Iterator last) {
    db::Contour ring;
    if (first == last)
        return ring;
    const db::Point start = *first;
    db::Point previous = start;
    for (++first; first != last; ++first) {
        if (*first != previous) {
            ring.emplace_back(db::Edge(previous, *first));
            previous = *first;
        }
    }
    if (previous != start)
        ring.emplace_back(db::Edge(previous, start));
    return ring;
}

db::Outline outline_from_polygons(const std::vector<db::Polygon>& polygons) {
    std::vector<db::SurfaceIsland> islands;
    for (const auto& polygon : polygons) {
        auto outer = ring_from_points(polygon.begin_hull(), polygon.end_hull());
        if (outer.empty())
            continue;
        db::SurfaceIsland island{std::move(outer), {}};
        for (unsigned int hole = 0; hole < polygon.holes(); ++hole) {
            auto ring = ring_from_points(polygon.begin_hole(hole), polygon.end_hole(hole));
            if (!ring.empty())
                island.holes.push_back(std::move(ring));
        }
        islands.push_back(std::move(island));
    }
    if (islands.empty())
        throw std::invalid_argument("empty custom aperture region");
    return std::make_shared<const db::OutlineBlock>(std::move(islands));
}

db::Outline outline_from_region(const ::db::Region& region) {
    std::vector<db::Polygon> polygons;
    for (auto it = region.begin_merged(); !it.at_end(); ++it)
        polygons.push_back(*it);
    return outline_from_polygons(polygons);
}

db::Polygon disk_polygon(double diameter_mm) {
    const auto radius = db::round_mm_to_coord(diameter_mm / 2);
    if (radius <= 0)
        throw std::invalid_argument("non-positive circular aperture");
    auto samples = db::tessellate_arc(
        db::Arc{db::Point(radius, 0), db::Point(radius, 0), {}, false},
        db::kOutlineToleranceMm);
    if (samples.size() > 1 && samples.front() == samples.back())
        samples.pop_back();
    if (samples.size() < 3)
        throw std::invalid_argument("degenerate circular aperture");
    db::Polygon polygon;
    polygon.assign_hull(samples.begin(), samples.end());
    return polygon;
}

::db::Region symbol_material(const db::SymbolDefinition& symbol) {
    if (!symbol.decode_ok)
        throw std::invalid_argument("referenced aperture is not decoded");
    if (symbol.zero_aperture())
        return {};
    ::db::Region material;
    switch (symbol.shape) {
    case db::SymbolDefinition::Shape::Circle:
        if (!(symbol.width_mm > 0))
            throw std::invalid_argument("invalid circular aperture width");
        material.insert(disk_polygon(symbol.width_mm));
        break;
    case db::SymbolDefinition::Shape::Rectangle: {
        const auto x = db::round_mm_to_coord(symbol.width_mm / 2);
        const auto y = db::round_mm_to_coord(symbol.height_mm / 2);
        if (x <= 0 || y <= 0)
            throw std::invalid_argument("invalid rectangular aperture size");
        material.insert(db::Box(-x, -y, x, y));
        break;
    }
    case db::SymbolDefinition::Shape::Outline:
        for (const auto& exposure : symbol.exposures) {
            if (!exposure.outline)
                continue;
            ::db::Region part;
            for (const auto& polygon : exposure.outline->polygons())
                part.insert(polygon);
            if (exposure.polarity == db::Polarity::Negative)
                material -= part;
            else
                material += part;
        }
        break;
    }
    if (material.empty())
        throw std::invalid_argument("empty referenced aperture");
    material.merge();
    return material;
}

::db::Region sweep(const ::db::Region& brush, const db::Edge& spine) {
    ::db::Region result;
    for (auto it = brush.begin_merged(); !it.at_end(); ++it)
        result.insert(::db::minkowski_sum(*it, spine));
    return result;
}

// Decode custom apertures by composing their Line/Arc/Pad/Surface records.
// drill_symbol* in vendor jobs are stroke-font glyphs made of round lines,
// so rejecting every non-Surface record drops the complete symbol.
db::SymbolDefinition decode_symbol(const std::string& name, double unit,
                                   const odb::SymbolsDirectory::StringMap& custom) {
    db::SymbolDefinition def;
    def.name = name;
    def.units = unit == 25.4 ? db::Units::Inches : db::Units::Millimeters;
    const auto found = custom.find(name);
    if (found != custom.end() && found->second) {
        const auto& file = found->second->GetFeaturesFile();
        const double factor = file.GetUnits().empty() ? unit : unit_factor(file.GetUnits());
        def.units = factor == 25.4 ? db::Units::Inches : db::Units::Millimeters;
        try {
            std::unordered_map<int, db::SymbolDefinition> brushes;
            for (const auto& symbol : odb::collect_symbols(file)) {
                if (!symbol)
                    continue;
                db::SymbolDefinition brush;
                if (!standard_symbols::decode(lower_ascii(symbol->GetName()), factor, brush)) {
                    brush.decode_ok = false;
                    brush.diagnostic = "Unsupported custom aperture brush: " + symbol->GetName();
                }
                brushes.emplace(symbol->GetIndex(), std::move(brush));
            }
            const auto brush_for = [&](int index) -> const db::SymbolDefinition& {
                const auto it = brushes.find(index);
                if (it == brushes.end())
                    throw std::invalid_argument("custom aperture references unknown brush: " +
                                                std::to_string(index));
                if (!it->second.decode_ok)
                    throw std::invalid_argument(it->second.diagnostic);
                return it->second;
            };

            ::db::Region material;
            const auto apply = [&](::db::Region part, db::Polarity polarity) {
                if (part.empty())
                    return;
                if (polarity == db::Polarity::Negative)
                    material -= part;
                else
                    material += part;
            };
            for (const auto& feature : file.GetFeatureRecords()) {
                if (!feature)
                    throw std::invalid_argument("missing custom aperture feature");
                const auto polarity = to_polarity(feature->polarity);
                switch (feature->type) {
                case odb::FeaturesFile::FeatureRecord::Type::Line: {
                    const auto& brush = brush_for(feature->sym_num);
                    const auto shape = sweep(symbol_material(brush),
                                             db::Edge(to_point(feature->xs, feature->ys, factor),
                                                      to_point(feature->xe, feature->ye, factor)));
                    apply(shape, polarity);
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Arc: {
                    const auto& brush = brush_for(feature->sym_num);
                    const auto arc = db::Arc{to_point(feature->xs, feature->ys, factor),
                                             to_point(feature->xe, feature->ye, factor),
                                             to_point(feature->xc, feature->yc, factor),
                                             feature->cw};
                    const auto points = db::tessellate_arc(arc, db::kOutlineToleranceMm);
                    ::db::Region shape;
                    for (size_t i = 1; i < points.size(); ++i) {
                        auto segment = sweep(symbol_material(brush), db::Edge(points[i - 1], points[i]));
                        shape += segment;
                    }
                    apply(std::move(shape), polarity);
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Pad: {
                    const auto& brush = brush_for(feature->sym_num);
                    auto shape = symbol_material(brush);
                    const int orientation = feature->orient_def;
                    double rotation = 0;
                    bool mirror = false;
                    if (orientation >= 0 && orientation <= 7) {
                        mirror = orientation >= 4;
                        rotation = (orientation % 4) * 90.0;
                    } else if (orientation == 8 || orientation == 9) {
                        mirror = orientation == 9;
                        rotation = feature->orient_def_rotation;
                    }
                    const double scale =
                        feature->apt_def_symbol_num < 0 && feature->apt_def_resize_factor > 0
                            ? feature->apt_def_resize_factor : 1.0;
                    shape.transform(::db::ICplxTrans(scale, mirror ? -rotation : rotation, mirror,
                                                    to_point(feature->x, feature->y, factor) -
                                                        db::Point()));
                    apply(std::move(shape), polarity);
                    break;
                }
                case odb::FeaturesFile::FeatureRecord::Type::Surface: {
                    auto outline = read_contours(*feature, factor);
                    if (!outline)
                        throw std::invalid_argument("empty custom aperture contour");
                    ::db::Region shape;
                    for (const auto& polygon : outline->polygons())
                        shape.insert(polygon);
                    apply(std::move(shape), polarity);
                    break;
                }
                default:
                    throw std::invalid_argument("unsupported custom aperture feature");
                }
            }
            if (material.empty())
                throw std::invalid_argument("empty custom aperture");
            def.shape = db::SymbolDefinition::Shape::Outline;
            def.exposures.push_back({outline_from_region(material), db::Polarity::Positive});
            const auto box = def.exposures.front().outline->bbox();
            def.width_mm = db::coord_to_mm(box.width());
            def.height_mm = db::coord_to_mm(box.height());
            return def;
        } catch (const std::exception& e) {
            def.diagnostic = e.what();
        }
        def.exposures.clear();
    } else {
        try {
            if (standard_symbols::decode(lower_ascii(name), unit, def))
                return def;
        } catch (const std::invalid_argument& error) {
            def.diagnostic = name + ": " + error.what();
        }
    }
    def.decode_ok = false;
    if (def.diagnostic.empty())
        def.diagnostic = "Unsupported or empty aperture: " + name;
    return def;
}

struct ImportedPin {
    db::EntityId pin_id;
    unsigned int net_number = 0;
};

struct StepBuild {
    std::string name;
    std::vector<std::pair<db::EntityId, std::shared_ptr<odb::StepHdrFile::StepRepeatRecord>>> repeats;
};

} // namespace

ImportResult import_odb_directory(db::PcbDocument& doc,
                                  const fs::path& root,
                                  const std::string& operator_id,
                                  CancelCheck cancelled,
                                  const fs::path& temporary_fallback) try {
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

    OdbInput input;
    const auto parser_root = input.prepare(root, temporary_fallback);
    auto parser = std::make_unique<odb::FileArchive>(parser_root.string());
    auto& archive = *parser;
    try {
        if (!archive.ParseFileModel()) {
            res.error = "OdbDesign failed to parse ODB++ source: " + root.string();
            return res;
        }
    } catch (const Odb::Lib::FileModel::parse_error& e) {
        const auto& info = e.getParseInfo();
        auto file = info.dataFile.lexically_relative(parser_root);
        if (file.empty()) file = info.dataFile;
        res.error = "OdbDesign parse error: " + file.generic_u8string() + ":" + std::to_string(info.dataLineNumber)
                    + " [" + info.dataToken.substr(0, 60) + "] " + info.dataLine.substr(0, 180);
        return res;
    } catch (const std::exception& e) {
        res.error = std::string("OdbDesign parse error: ") + e.what();
        return res;
    }
    if (stop())
        return res;
    auto& source_files = input.files;
    const auto fingerprint = package_fingerprint(source_files);
    const auto source_file = [&](const fs::path& path) {
        const auto relative = path.lexically_relative(parser_root).generic_string();
        if (relative.empty() || source_files.count(relative))
            return relative;
        for (const char* suffix : {".Z", ".z", ".gz"})
            if (source_files.count(relative + suffix))
                return relative + suffix;
        return relative;
    };

    db::DocumentBuilder builder;
    std::map<std::pair<std::string, double>, db::EntityId> symbol_ids;
    db::ProjectManifest manifest;
    manifest.schema = 1;
    manifest.source_units = archive.GetMiscInfoFile().GetUnits().empty() ? "MM"
                                                                  : archive.GetMiscInfoFile().GetUnits();
    manifest.product_model_name = archive.GetMiscInfoFile().GetProductModelName();
    manifest.units = parse_units(manifest.source_units);
    const double factor = unit_factor(manifest.source_units);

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
    std::unordered_map<std::string, db::LayerId> layer_ids;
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
        layer.matrix_type = matrix_type(record->type);
        layer.matrix_context = matrix_context(record->context);
        layer.polarity = to_polarity(record->polarity);
        layer.row = record->row;
        layer_ids.emplace(key, builder.add(db::EntityPayload{std::move(layer)}));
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
        build.name = step_name;

        // 板框
        const auto& profile = step_ptr->GetProfileFile();
        const double profileFactor = profile.GetUnits().empty() ? factor : unit_factor(profile.GetUnits());
        db::DrawOrder profile_order = 0;
        for (const auto& feature : profile.GetFeatureRecords()) {
            if (!feature || feature->type != odb::FeaturesFile::FeatureRecord::Type::Surface)
                continue;
            db::Surface surface;
            surface.header.type = db::EntityType::Surface;
            surface.header.definition_id = step_id;
            surface.header.source = {fingerprint, source_file(const_cast<odb::FeaturesFile&>(profile).GetPath()), db::RecordCategory::Profile};
            surface.header.polarity = to_polarity(feature->polarity);
            surface.role = db::SurfaceRole::BoardProfile;
            surface.header.draw_order = profile_order++;
            surface.header.attributes = read_attributes(*feature);
            surface.outline = read_contours(*feature, profileFactor);
            if (!surface.outline)
                continue;
            const auto profile_id = builder.add(db::EntityPayload{std::move(surface)});
            if (!profile_id.valid())
                continue;
            auto* current = builder.store().find<db::StepDefinition>(step_id);
            if (current) {
                auto updated = *current;
                updated.profile_complete = true;
                builder.store().replace(step_id, db::EntityPayload{std::move(updated)});
            }
        }

        // 叠层厚度（attrlist）：统一计算逐层切片和从顶面向下的 Z。
        const auto layer_stack =
            compute_layer_stack(*step_ptr, archive.GetMatrixFile(), parser_root);
        if (auto* current = builder.store().find<db::StepDefinition>(step_id)) {
            auto updated = *current;
            updated.thickness_mm = layer_stack.thickness_mm;
            updated.thickness_confirmed = layer_stack.complete;
            updated.thickness_source = layer_stack.thickness_source;
            updated.layer_stack = layer_stack.slices;
            builder.store().replace(step_id, db::EntityPayload{std::move(updated)});
        }

        // stephdr step-repeat：读取 OdbDesign 已解析的记录（不重新解析）。
        for (const auto& repeat : step_ptr->GetStepHdrFile().GetStepRepeatRecords())
            if (repeat)
                build.repeats.emplace_back(step_id, repeat);

        // CMP references are ordinals in this Step's EDA package list.
        const auto& eda = step_ptr->GetEdaDataFile();
        const auto& packages = eda.GetPackageRecords();
        std::vector<db::EntityId> package_ids(packages.size());
        for (size_t i = 0; i < packages.size(); ++i) {
            if (stop()) return res;
            if (!packages[i]) continue;
            auto fp = read_package(*packages[i], eda.GetUnits().empty() ? manifest.source_units : eda.GetUnits());
            fp.header.definition_id = step_id;
            fp.header.source = {fingerprint, source_file(const_cast<odb::EdaDataFile&>(eda).GetPath()),
                                db::RecordCategory::EdaData, static_cast<int64_t>(i), -1, -1};
            package_ids[i] = builder.add(db::EntityPayload{std::move(fp)});
        }

        // 层 + 特征 + 器件
        std::unordered_map<std::string, std::vector<db::EntityRef>> features_by_layer;
        bool machining_complete = true;
        std::set<std::string> incomplete_layers;
        std::map<std::tuple<bool, unsigned int, unsigned int>, db::EntityId> toeprint_pins; // bottom, comp, toe
        for (const auto& [directory_name, layer_ptr] : step_ptr->GetLayersByName()) {
            if (stop())
                return res;
            if (!layer_ptr)
                continue;
            const auto lookup_key = lower_ascii(directory_name);
            const auto matched = matrix_layers.find(lookup_key);
            const auto layer_id = matched != matrix_layers.end() ? layer_ids.at(lookup_key) : db::LayerId{};
            const std::string layer_name = matched != matrix_layers.end() ? matched->second->name : directory_name;
            const auto polarity = matched != matrix_layers.end() ? to_polarity(matched->second->polarity)
                                                                 : db::Polarity::Positive;
            const bool drill_layer = matched != matrix_layers.end() &&
                                     matched->second->type == odb::MatrixFile::LayerRecord::Type::Drill;
            const auto drill_span =
                drill_layer ? infer_drill_span(layer_stack,
                                               matched->second->startName,
                                               matched->second->endName)
                            : DrillSpan{};

            const auto& features = layer_ptr->GetFeaturesFile();
            const auto feature_path = source_file(const_cast<odb::FeaturesFile&>(features).GetPath());
            const auto names =
                attribute_names(source_files, feature_path);
            const double layer_factor =
                features.GetUnits().empty() ? factor
                                            : unit_factor(features.GetUnits());
            const DrillToolIndex drill_tools = [&] {
                if (!drill_layer)
                    return DrillToolIndex{};
                const auto layer_source_path =
                    layer_ptr->GetPath()
                        .lexically_relative(parser_root)
                        .generic_string();
                const auto tool_units = declared_tool_units(
                    source_files, layer_source_path,
                    layer_ptr->GetToolsFile().GetUnits());
                return DrillToolIndex(layer_ptr->GetToolsFile(), layer_factor,
                                      tool_units);
            }();
            auto& layer_refs = features_by_layer[lookup_key];
            const auto& records = features.GetFeatureRecords();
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
                if (!feature) {
                    incomplete_layers.insert(layer_name);
                    if (drill_layer)
                        machining_complete = false;
                    continue;
                }
                db::EntityPayload payload;
                bool produced = false;
                const auto feature_source = db::SourceLocator{
                    fingerprint, feature_path, db::RecordCategory::Features,
                    static_cast<int64_t>(index), -1, -1};
                switch (feature->type) {
                case odb::FeaturesFile::FeatureRecord::Type::Line: {
                    db::LineStroke line;
                    line.header.type = db::EntityType::LineStroke;
                    line.header.definition_id = step_id;
                    line.header.source = feature_source;
                    line.header.layer = layer_name;
                    line.header.layer_id = layer_id;
                    line.header.draw_order = static_cast<db::DrawOrder>(index);
                    line.header.polarity = to_polarity(feature->polarity);
                    line.seg = db::Edge(to_point(feature->xs, feature->ys, layer_factor),
                                        to_point(feature->xe, feature->ye, layer_factor));
                    line.symbol_id = definitions[feature->sym_num];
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
                    arc.header.layer_id = layer_id;
                    arc.header.draw_order = static_cast<db::DrawOrder>(index);
                    arc.header.polarity = to_polarity(feature->polarity);
                    arc.arc.start = to_point(feature->xs, feature->ys, layer_factor);
                    arc.arc.end = to_point(feature->xe, feature->ye, layer_factor);
                    arc.arc.center = to_point(feature->xc, feature->yc, layer_factor);
                    arc.arc.clockwise = feature->cw;
                    arc.symbol_id = definitions[feature->sym_num];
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
                    flash.header.layer_id = layer_id;
                    flash.header.draw_order = static_cast<db::DrawOrder>(index);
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
                    surface.header.layer_id = layer_id;
                    surface.header.draw_order = static_cast<db::DrawOrder>(index);
                    surface.header.polarity = to_polarity(feature->polarity);
                    surface.outline = read_contours(*feature, layer_factor);
                    if (!surface.outline)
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
                    text.header.layer_id = layer_id;
                    text.header.draw_order = static_cast<db::DrawOrder>(index);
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
                if (!produced) {
                    incomplete_layers.insert(layer_name);
                    if (drill_layer)
                        machining_complete = false;
                    continue;
                }
                if (auto* header = db::feature_header(payload))
                    header->attributes = read_attributes(*feature, names);
                const auto entity_type = db::payload_type(payload);
                const auto id = builder.add(std::move(payload));
                if (!id.valid()) {
                    incomplete_layers.insert(layer_name);
                    if (drill_layer)
                        machining_complete = false;
                    continue;
                }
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
                    bool recognized_drill_shape = false;
                    if (feature->type == odb::FeaturesFile::FeatureRecord::Type::Pad) {
                        drill.location = to_point(feature->x, feature->y, layer_factor);
                        const auto* brush = builder.store().find<db::SymbolDefinition>(definitions[feature->sym_num]);
                        recognized_drill_shape =
                            brush && brush->decode_ok &&
                            brush->shape == db::SymbolDefinition::Shape::Circle &&
                            std::isfinite(brush->width_mm) && brush->width_mm > 0.0;
                        drill.diameter_mm = recognized_drill_shape ? brush->width_mm : 0.0;
                        const auto tool = drill_tools.match(drill.diameter_mm);
                        drill.plating = tool.plating;
                        drill.drill_diameter_mm = tool.drill_diameter_mm;
                        drill.kind = recognized_drill_shape && drill_span.confirmed
                                         ? drill_span.kind
                                         : db::DrillKind::Unknown;
                    } else if (feature->type == odb::FeaturesFile::FeatureRecord::Type::Line) {
                        const auto a = to_point(feature->xs, feature->ys, layer_factor);
                        const auto b = to_point(feature->xe, feature->ye, layer_factor);
                        drill.location = db::Point(db::rounded_coord((double(a.x()) + b.x()) / 2),
                                                   db::rounded_coord((double(a.y()) + b.y()) / 2));
                        const double dx = (double(b.x()) - a.x()) * db::kQ_MM;
                        const double dy = (double(b.y()) - a.y()) * db::kQ_MM;
                        const auto* brush = builder.store().find<db::SymbolDefinition>(definitions[feature->sym_num]);
                        recognized_drill_shape =
                            brush && brush->decode_ok &&
                            brush->shape == db::SymbolDefinition::Shape::Circle &&
                            std::isfinite(brush->width_mm) && brush->width_mm > 0.0;
                        drill.slot_width_mm =
                            recognized_drill_shape ? brush->width_mm : 0.0;
                        drill.slot_height_mm = std::hypot(dx, dy) + drill.slot_width_mm;
                        drill.rotation_deg = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846 - 90.0;
                        const auto tool = drill_tools.match(drill.slot_width_mm);
                        drill.plating = tool.plating;
                        drill.drill_diameter_mm = tool.drill_diameter_mm;
                        drill.kind = recognized_drill_shape ? db::DrillKind::Slot
                                                            : db::DrillKind::Unknown;
                    }
                    if (drill_span.confirmed) {
                        drill.span_confirmed = true;
                        drill.z_min_mm = drill_span.z_min_mm;
                        drill.z_max_mm = drill_span.z_max_mm;
                    } else {
                        incomplete_layers.insert(layer_name);
                        machining_complete = false;
                    }
                    if (!recognized_drill_shape) {
                        drill.kind = db::DrillKind::Unknown;
                        ++res.unknown_records;
                        incomplete_layers.insert(layer_name);
                        machining_complete = false;
                    }
                    builder.add(db::EntityPayload{std::move(drill)});
                    ++res.drills;
                }
            }

            // EDA references use layer_refs from here on. The document owns the
            // converted primitives and the source ledger retains the input files.
            layer_ptr->ReleaseFeatureRecords();

            // components
            const auto& component_file = layer_ptr->GetComponentsFile();
            const auto component_records = component_file.GetComponentRecords();
            const auto component_units = component_file.GetUnits();
            const auto component_factor = component_units.empty() ? factor : unit_factor(component_units);
            const bool bottom = lower_ascii(component_file.GetLayerName()).find("bot") != std::string::npos;
            for (size_t component_index = 0; component_index < component_records.size(); ++component_index) {
                const auto& record = component_records[component_index];
                if (!record)
                    continue;
                db::Component component;
                component.header.type = db::EntityType::Component;
                component.header.definition_id = step_id;
                component.header.source = {fingerprint, source_file(const_cast<odb::ComponentsFile&>(component_file).GetPath()),
                                           db::RecordCategory::Components,
                                           static_cast<int64_t>(component_index), -1, -1};
                component.refdes = record->compName;
                component.part_name = record->partName;
                component.package_ref = std::to_string(record->pkgRef);
                component.layer_id = layer_id;
                if (record->pkgRef < package_ids.size())
                    component.footprint_id = package_ids[record->pkgRef];
                component.footprint_name = component.part_name;
                component.location = to_point(record->locationX, record->locationY, component_factor);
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
                ++res.components;

                for (const auto& toeprint : record->m_toeprintRecords) {
                    if (!toeprint)
                        continue;
                    db::Pin pin;
                    pin.header.type = db::EntityType::Pin;
                    pin.header.definition_id = step_id;
                    pin.header.source = {fingerprint, source_file(const_cast<odb::ComponentsFile&>(component_file).GetPath()),
                                         db::RecordCategory::Components,
                                         static_cast<int64_t>(component_index), -1, -1};
                    pin.component_id = component_id;
                    pin.name = toeprint->name;
                    pin.location = to_point(toeprint->locationX, toeprint->locationY, component_factor);
                    pin.package_pin_index = toeprint->pinNumber;
                    pin.rotation_deg = toeprint->rotation;
                    pin.mirror = toeprint->mirror;
                    const auto pin_id = builder.add(db::EntityPayload{std::move(pin)});
                    if (!pin_id.valid())
                        continue;
                    toeprint_pins.emplace(std::make_tuple(bottom, static_cast<unsigned int>(component_index),
                                                           static_cast<unsigned int>(toeprint->pinNumber)),
                                          pin_id);
                    pins_by_step[step_key].push_back({pin_id, toeprint->netNumber});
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
                    if (net.eda_source) merged.eda_source = net.eda_source;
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
                net.header.source = {fingerprint, source_file(const_cast<odb::NetlistFile&>(*netlist).GetPath()),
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
        const auto eda_layers = eda.GetLayerNames();
        for (const auto& record : eda.GetNetRecords()) {
            if (!record)
                continue;
            db::NetIntent net;
            net.header.type = db::EntityType::NetIntent;
            net.header.definition_id = step_id;
            net.header.source = {fingerprint, source_file(const_cast<odb::EdaDataFile&>(eda).GetPath()), db::RecordCategory::EdaData,
                                 static_cast<int64_t>(record->index), -1, -1};
            net.net_name = record->name;
            net.eda_source = net.header.source;
            net.attribute_text = record->attributeText;
            // Preserve assignment order, including boolean attributes and the final ID.
            for (size_t pos = 1; pos < net.attribute_text.size();) {
                const auto end = net.attribute_text.find_first_of(",;", pos);
                const auto item = net.attribute_text.substr(pos, end - pos);
                const auto eq = item.find('=');
                if (!item.empty())
                    net.attributes.push_back({item.substr(0, eq), eq == std::string::npos ? "" : item.substr(eq + 1)});
                if (end == std::string::npos) break;
                pos = end + 1;
            }
            net.serial_number = record->index;
            net.complete = true;
            for (const auto& subnet : record->m_subnetRecords) {
                if (!subnet)
                    continue;
                if (subnet->type == odb::EdaDataFile::NetRecord::SubnetRecord::Type::Toeprint) {
                    const auto bottom = subnet->side == Odb::Lib::BoardSide::Bottom;
                    const auto toe = toeprint_pins.find(std::make_tuple(
                        bottom, subnet->componentNumber, subnet->toeprintNumber));
                    if (toe != toeprint_pins.end())
                        net.members.push_back({toe->second, db::EntityType::Pin, db::NetMemberRole::Pin,
                                               static_cast<int64_t>(subnet->index), false,
                                               net.header.source, false});
                    // A toeprint can also carry FIDs for its pad artwork, even without a component.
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
            add_net(std::move(net));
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
            updated.machining_complete = machining_complete;
            updated.incomplete_layers.assign(incomplete_layers.begin(), incomplete_layers.end());
            builder.store().replace(step_id, db::EntityPayload{std::move(updated)});
        }
        step_builds.push_back(std::move(build));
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
    if (!res.error.empty())
        return res;

    step_builds.clear();
    matrix_layers.clear();
    parser.reset(); // avoid overlapping the parser graph with index construction
    manifest.source_fingerprint = fingerprint;
    builder.sources.set_fingerprint(fingerprint);
    builder.sources.set_files(std::move(source_files));
    builder.sources.set_directories(std::move(input.directories));
    builder.sources.set_origin(fs::absolute(root).lexically_normal().string());
    auto sources = std::make_shared<const db::SourceRecordStore>(std::move(builder.sources));
    const auto commit = doc.adopt(builder.finish(), std::move(sources), manifest);
    if (!commit.ok) {
        res.error = commit.error;
        return res;
    }
    res.ok = true;
    return res;
} catch (const std::exception& e) {
    ImportResult failure;
    failure.error = e.what();
    return failure;
}

ImportResult import_odb_archive(db::PcbDocument& doc,
                                const fs::path& archive,
                                const std::string& operator_id,
                                CancelCheck cancelled,
                                const fs::path& temporary_fallback) {
    ImportResult res;
    if (!fs::is_regular_file(archive)) {
        res.error = "archive not found: " + archive.string();
        return res;
    }
    return import_odb_directory(doc, archive, operator_id, std::move(cancelled), temporary_fallback);
}

} // namespace easydrc::io

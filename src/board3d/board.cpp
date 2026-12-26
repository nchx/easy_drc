#include "board3d/board.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <dbPolygonTools.h>
#include <dbRegion.h>

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepAlgoAPI_BuilderAlgo.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Shell.hxx>
#include <BRepCheck_Status.hxx>
#include <BRepGProp.hxx>
#include <BRepGProp_Face.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <DESTEP_Parameters.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IMeshTools_MeshAlgoType.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Poly_Triangulation.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <STEPControl_Writer.hxx>
#include <TCollection_AsciiString.hxx>
#include <TopAbs.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_TShape.hxx>
#include <TopoDS_Wire.hxx>
#include <TopTools_ListOfShape.hxx>
#include <UnitsMethods_LengthUnit.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace easydrc::board3d {

struct BoardBRepData {
    TopoDS_Shape shape;
    bool valid = false;
    bool closed = false;
    double volume_mm3 = 0.0;
    double surface_area_mm2 = 0.0;
    size_t solid_count = 0;
    size_t face_count = 0;
};

namespace {

namespace edb = easydrc::db;
namespace kdb = ::db;

constexpr double kPi = 3.14159265358979323846;
constexpr double kGeometryEpsilon = 1e-9;
constexpr size_t kStrictAnalyzerWireLimit = 128;

std::mutex& step_writer_mutex() {
    static std::mutex mutex;
    return mutex;
}

const char* ifselect_status_name(IFSelect_ReturnStatus status) {
    switch (status) {
    case IFSelect_RetVoid: return "no result";
    case IFSelect_RetDone: return "done";
    case IFSelect_RetError: return "input error";
    case IFSelect_RetFail: return "execution failed";
    case IFSelect_RetStop: return "stopped";
    }
    return "unknown status";
}

StepExportResult export_failure(std::string message) {
    StepExportResult result;
    result.error = std::move(message);
    return result;
}

bool replace_export_file(const std::filesystem::path& source,
                         const std::filesystem::path& target,
                         std::string& error) {
#ifdef _WIN32
    if (MoveFileExW(source.c_str(), target.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    const DWORD code = GetLastError();
    error = std::error_code(static_cast<int>(code), std::system_category()).message();
    return false;
#else
    std::error_code code;
    std::filesystem::rename(source, target, code);
    if (!code)
        return true;
    error = code.message();
    return false;
#endif
}

class TemporaryExportFile final {
public:
    explicit TemporaryExportFile(std::filesystem::path path)
        : path_(std::move(path)) {}

    ~TemporaryExportFile() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }

    TemporaryExportFile(const TemporaryExportFile&) = delete;
    TemporaryExportFile& operator=(const TemporaryExportFile&) = delete;

    const std::filesystem::path& path() const noexcept { return path_; }
    void release() noexcept { path_.clear(); }

private:
    std::filesystem::path path_;
};

bool finite_positive(double value) {
    return std::isfinite(value) && value > 0.0;
}

std::string lower_ascii(std::string value) {
    for (char& c : value)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return value;
}

bool same_name(const std::string& a, const std::string& b) {
    return !a.empty() && !b.empty() && lower_ascii(a) == lower_ascii(b);
}

Diagnostic diagnostic(DiagnosticSeverity severity, DiagnosticCode code,
                      std::string message,
                      std::optional<edb::EntityId> entity = std::nullopt) {
    Diagnostic value;
    value.severity = severity;
    value.code = code;
    value.message = std::move(message);
    value.entity_id = entity;
    return value;
}

bool check_cancelled(const CancelCheck& cancelled) {
    return cancelled && cancelled();
}

BoardBuildResult failed_result(const std::shared_ptr<const BoardBuildInput>& input,
                               ThicknessPlan thickness,
                               std::vector<Diagnostic> diagnostics,
                               DiagnosticCode code,
                               const std::string& message,
                               BoardBuildStatus status = BoardBuildStatus::Failed) {
    BoardBuildResult result;
    result.success = false;
    result.status = status;
    result.input = input;
    result.thickness = std::move(thickness);
    result.diagnostics = std::move(diagnostics);
    result.diagnostics.push_back(diagnostic(DiagnosticSeverity::Error, code, message));
    return result;
}

kdb::Point rounded_point(double x, double y) {
    return kdb::Point(edb::rounded_coord(x), edb::rounded_coord(y));
}

std::vector<kdb::Point> append_arc(std::vector<kdb::Point>& points,
                                   kdb::Point center, double radius,
                                   double angle, double sweep,
                                   double tolerance_dbu) {
    if (!(radius >= 0.5) || !finite_positive(tolerance_dbu))
        return {};
    const double step = std::min(kPi / 12.0,
        4.0 * std::asin(std::sqrt(std::min(0.5, tolerance_dbu / (2.0 * radius)))));
    const double count_value = std::ceil(std::abs(sweep) / std::max(step, 1e-6));
    if (!std::isfinite(count_value) || count_value <= 0.0 ||
        count_value > double(edb::kMaxSegments))
        return {};
    const int count = std::max(1, static_cast<int>(count_value));
    std::vector<kdb::Point> result;
    result.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const double t = angle + sweep * i / count;
        result.push_back(rounded_point(center.x() + radius * std::cos(t),
                                       center.y() + radius * std::sin(t)));
    }
    points.insert(points.end(), result.begin(), result.end());
    return result;
}

bool make_capsule(kdb::Point a, kdb::Point b, double width_dbu,
                  double tolerance_dbu, kdb::Region& output,
                  std::string& error) {
    const double radius = width_dbu * 0.5;
    if (!(radius >= 0.5) || !std::isfinite(width_dbu)) {
        error = "孔槽宽度在 DBU 量化后无效";
        return false;
    }
    const double angle = std::atan2(double(b.y()) - a.y(), double(b.x()) - a.x());
    std::vector<kdb::Point> points;
    if (!append_arc(points, b, radius, angle - kPi * 0.5, kPi, tolerance_dbu).empty() &&
        !append_arc(points, a, radius, angle + kPi * 0.5, kPi, tolerance_dbu).empty()) {
        // The two half-circles above already contain each tangent endpoint.
    } else {
        error = "孔槽圆弧超出分段预算";
        return false;
    }
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() > 1 && points.front() == points.back())
        points.pop_back();
    if (points.size() < 3) {
        error = "孔槽轮廓退化";
        return false;
    }
    kdb::Polygon polygon;
    polygon.assign_hull(points.begin(), points.end());
    if (polygon.area2() <= 0) {
        error = "孔槽轮廓无效";
        return false;
    }
    output = kdb::Region(polygon);
    return true;
}

bool make_cutter(const edb::Drill& drill, double tolerance_dbu,
                 kdb::Region& cutter, std::string& error) {
    if (!std::isfinite(drill.rotation_deg) || !std::isfinite(drill.diameter_mm) ||
        !std::isfinite(drill.slot_width_mm) || !std::isfinite(drill.slot_height_mm)) {
        error = "孔槽参数不是有限数";
        return false;
    }
    if (drill.kind == edb::DrillKind::Through ||
        drill.kind == edb::DrillKind::Blind ||
        drill.kind == edb::DrillKind::Buried) {
        if (!finite_positive(drill.diameter_mm)) {
            error = "圆孔缺少有效成品孔径";
            return false;
        }
        return make_capsule(drill.location, drill.location,
                            drill.diameter_mm * edb::kUnitsPerMm,
                            tolerance_dbu, cutter, error);
    }
    if (drill.kind != edb::DrillKind::Slot) {
        error = "孔类型不是已确认的贯通孔槽";
        return false;
    }
    if (!finite_positive(drill.slot_width_mm) ||
        !finite_positive(drill.slot_height_mm) ||
        drill.slot_height_mm + kGeometryEpsilon < drill.slot_width_mm) {
        error = "槽长或槽宽无效";
        return false;
    }
    const double half = (drill.slot_height_mm - drill.slot_width_mm) * 0.5;
    const double angle = drill.rotation_deg * kPi / 180.0;
    const double dx = -std::sin(angle) * half * edb::kUnitsPerMm;
    const double dy = std::cos(angle) * half * edb::kUnitsPerMm;
    const kdb::Point a = rounded_point(double(drill.location.x()) - dx,
                                       double(drill.location.y()) - dy);
    const kdb::Point b = rounded_point(double(drill.location.x()) + dx,
                                       double(drill.location.y()) + dy);
    return make_capsule(a, b, drill.slot_width_mm * edb::kUnitsPerMm,
                        tolerance_dbu, cutter, error);
}

kdb::Region outline_region(const edb::Outline& outline, double tolerance_mm) {
    if (!outline)
        throw std::runtime_error("empty outline");
    kdb::Region result;
    for (const auto& polygon : outline->polygons(tolerance_mm))
        result.insert(polygon);
    result.merge();
    if (result.empty())
        throw std::runtime_error("outline has no material");
    return result;
}

template <typename Iterator>
std::vector<kdb::Point> cleaned_contour(Iterator begin, Iterator end);

double region_area_mm2(const kdb::Region& region) {
    long double area2_dbu = 0.0L;
    for (auto polygon = region.begin(); !polygon.at_end(); ++polygon)
        area2_dbu += static_cast<long double>(polygon->area2());
    return static_cast<double>(
        area2_dbu / (2.0L * edb::kUnitsPerMm * edb::kUnitsPerMm));
}

struct RoutFeatureEvidence {
    bool profile_evidence = false;
    bool has_material_core = false;
};

class RoutEvidenceIndex {
public:
    explicit RoutEvidenceIndex(const kdb::Region& material) {
        for (auto polygon = material.begin(); !polygon.at_end(); ++polygon) {
            material_polygons_.push_back(
                std::make_unique<PolygonProbe>(*polygon));
            for (auto edge = polygon->begin_edge();
                 !edge.at_end(); ++edge)
                add_material_edge(*edge);
        }
        edge_generations_.assign(material_edges_.size(), 0);
    }

    bool has_material_point(const kdb::Polygon& polygon,
                            kdb::Point point) const {
        if (kdb::inside_poly(polygon.begin_edge(), point) <= 0)
            return false;
        for (const auto& probe : material_polygons_) {
            if (probe->bbox.contains(point) &&
                (*probe->inside)(point) > 0)
                return true;
        }
        return false;
    }

    bool has_material_inside(const kdb::Region& region) const {
        for (auto polygon = region.begin(); !polygon.at_end(); ++polygon) {
            const kdb::Box box = polygon->box();
            if (box.empty())
                continue;

            const kdb::Coord left = box.left();
            const kdb::Coord right = box.right();
            const kdb::Coord bottom = box.bottom();
            const kdb::Coord top = box.top();
            const kdb::Coord center_x = left + (right - left) / 2;
            const kdb::Coord center_y = bottom + (top - bottom) / 2;
            const std::array<kdb::Point, 5> probes{{
                box.center(),
                kdb::Point(left + (right - left) / 4, center_y),
                kdb::Point(left + (right - left) * 3 / 4, center_y),
                kdb::Point(center_x, bottom + (top - bottom) / 4),
                kdb::Point(center_x, bottom + (top - bottom) * 3 / 4)
            }};
            for (const kdb::Point& point : probes) {
                if (kdb::inside_poly(
                        polygon->begin_edge(), point) > 0 &&
                    has_material_point(*polygon, point))
                    return true;
            }
        }
        return false;
    }

    bool has_material_edge_near(const kdb::Region& region) const {
        const kdb::Box query_box = region.bbox();
        if (query_box.empty())
            return false;

        ++query_generation_;
        if (query_generation_ == 0) {
            edge_generations_.assign(material_edges_.size(), 0);
            query_generation_ = 1;
        }

        const int64_t x0 = tile_index(query_box.left());
        const int64_t x1 = tile_index(query_box.right());
        const int64_t y0 = tile_index(query_box.bottom());
        const int64_t y1 = tile_index(query_box.top());
        for (int64_t y = y0; y <= y1; ++y) {
            for (int64_t x = x0; x <= x1; ++x) {
                const auto tile = edge_tiles_.find({x, y});
                if (tile == edge_tiles_.end())
                    continue;
                for (const size_t index : tile->second) {
                    if (edge_generations_[index] == query_generation_)
                        continue;
                    edge_generations_[index] = query_generation_;
                    if (edge_intersects_region(
                            material_edges_[index], region))
                        return true;
                }
            }
        }
        return false;
    }

private:
    struct PolygonProbe {
        explicit PolygonProbe(const kdb::Polygon& polygon)
            : bbox(polygon.box()),
              inside(std::make_unique<
                     kdb::inside_poly_test<kdb::Polygon>>(polygon)) {}

        kdb::Box bbox;
        std::unique_ptr<kdb::inside_poly_test<kdb::Polygon>> inside;
    };

    static int64_t floor_div(int64_t value, int64_t divisor) {
        int64_t quotient = value / divisor;
        const int64_t remainder = value % divisor;
        if (remainder < 0)
            --quotient;
        return quotient;
    }

    static int64_t tile_index(kdb::Coord coordinate) {
        constexpr int64_t tile_size =
            int64_t(2) * int64_t(edb::kUnitsPerMm);
        return floor_div(int64_t(coordinate), tile_size);
    }

    void add_material_edge(const kdb::Edge& edge) {
        const size_t index = material_edges_.size();
        material_edges_.push_back(edge);
        const kdb::Box bbox = edge.bbox();
        const int64_t x0 = tile_index(bbox.left());
        const int64_t x1 = tile_index(bbox.right());
        const int64_t y0 = tile_index(bbox.bottom());
        const int64_t y1 = tile_index(bbox.top());
        for (int64_t y = y0; y <= y1; ++y) {
            for (int64_t x = x0; x <= x1; ++x)
                edge_tiles_[{x, y}].push_back(index);
        }
    }

    static bool edge_intersects_region(const kdb::Edge& edge,
                                       const kdb::Region& region) {
        const kdb::Box edge_box = edge.bbox();
        for (auto polygon = region.begin(); !polygon.at_end(); ++polygon) {
            if (!polygon->box().touches(edge_box))
                continue;
            if (kdb::inside_poly(polygon->begin_edge(), edge.p1()) >= 0 ||
                kdb::inside_poly(polygon->begin_edge(), edge.p2()) >= 0 ||
                kdb::inside_poly(polygon->begin_edge(),
                                 edge_box.center()) >= 0)
                return true;
            for (auto other = polygon->begin_edge();
                 !other.at_end(); ++other) {
                if (edge.intersect(*other))
                    return true;
            }
        }
        return false;
    }

    std::vector<std::unique_ptr<PolygonProbe>> material_polygons_;
    std::vector<kdb::Edge> material_edges_;
    std::map<std::pair<int64_t, int64_t>, std::vector<size_t>> edge_tiles_;
    mutable std::vector<uint64_t> edge_generations_;
    mutable uint64_t query_generation_ = 0;
};

RoutFeatureEvidence classify_rout_feature(
    const kdb::Region& feature_cutter, const RoutEvidenceIndex& evidence_index,
    double tolerance_dbu) {
    RoutFeatureEvidence evidence;
    evidence.has_material_core =
        evidence_index.has_material_inside(feature_cutter);
    if (evidence.has_material_core)
        return evidence;

    const double evidence_margin_dbu =
        std::max(2.0, std::ceil(tolerance_dbu * 2.0));
    const kdb::Region near_cutter =
        feature_cutter.sized(
            static_cast<kdb::Coord>(evidence_margin_dbu));
    evidence.profile_evidence =
        evidence_index.has_material_edge_near(near_cutter);
    return evidence;
}

kdb::Point flash_transform_point(const RoutFeatureRecord& feature,
                                 double local_x, double local_y) {
    const double angle = feature.rotation_deg * kPi / 180.0;
    const double cosine = std::cos(angle) * feature.scale;
    const double sine = std::sin(angle) * feature.scale;
    const double x = cosine * local_x - sine * local_y;
    double y = sine * local_x + cosine * local_y;
    if (feature.mirror)
        y = -y;
    return rounded_point(double(feature.flash_location.x()) + x,
                         double(feature.flash_location.y()) + y);
}

kdb::Polygon transformed_polygon(const kdb::Polygon& source,
                                 const RoutFeatureRecord& feature) {
    std::vector<kdb::Point> outer;
    for (auto point = source.begin_hull(); point != source.end_hull(); ++point) {
        outer.push_back(flash_transform_point(
            feature, double((*point).x()), double((*point).y())));
    }
    outer = cleaned_contour(outer.begin(), outer.end());
    if (outer.size() < 3)
        throw std::runtime_error("ROUT Flash 外轮廓退化");

    kdb::Polygon result;
    result.assign_hull(outer.begin(), outer.end());
    for (uint32_t hole_index = 0; hole_index < source.holes(); ++hole_index) {
        std::vector<kdb::Point> hole;
        for (auto point = source.begin_hole(hole_index);
             point != source.end_hole(hole_index); ++point) {
            hole.push_back(flash_transform_point(
                feature, double((*point).x()), double((*point).y())));
        }
        hole = cleaned_contour(hole.begin(), hole.end());
        if (hole.size() >= 3)
            result.insert_hole(hole.begin(), hole.end());
    }
    return result;
}

kdb::Region transformed_region(const kdb::Region& source,
                               const RoutFeatureRecord& feature) {
    kdb::Region result;
    for (auto polygon = source.begin(); !polygon.at_end(); ++polygon)
        result.insert(transformed_polygon(*polygon, feature));
    result.merge();
    return result;
}

bool make_flash_cutter(const RoutFeatureRecord& feature,
                       double tolerance_dbu, kdb::Region& output,
                       std::string& error) {
    if (!finite_positive(feature.scale) ||
        !std::isfinite(feature.rotation_deg)) {
        error = "ROUT Flash 的缩放或旋转无效";
        return false;
    }
    if (feature.flash_shape == edb::SymbolDefinition::Shape::Circle) {
        if (!finite_positive(feature.width_mm)) {
            error = "ROUT Flash 圆形刀具缺少有效直径";
            return false;
        }
        return make_capsule(feature.flash_location, feature.flash_location,
                            feature.width_mm * feature.scale *
                                edb::kUnitsPerMm,
                            tolerance_dbu, output, error);
    }
    if (feature.flash_shape == edb::SymbolDefinition::Shape::Rectangle) {
        if (!finite_positive(feature.width_mm) ||
            !finite_positive(feature.height_mm)) {
            error = "ROUT Flash 矩形刀具缺少有效尺寸";
            return false;
        }
        const double half_width =
            feature.width_mm * edb::kUnitsPerMm * 0.5;
        const double half_height =
            feature.height_mm * edb::kUnitsPerMm * 0.5;
        std::array<kdb::Point, 4> points{
            flash_transform_point(feature, -half_width, -half_height),
            flash_transform_point(feature, half_width, -half_height),
            flash_transform_point(feature, half_width, half_height),
            flash_transform_point(feature, -half_width, half_height)
        };
        kdb::Polygon polygon;
        polygon.assign_hull(points.begin(), points.end());
        if (polygon.area2() <= 0) {
            error = "ROUT Flash 矩形在量化后退化";
            return false;
        }
        output = kdb::Region(polygon);
        return true;
    }

    if (feature.flash_exposures.empty()) {
        error = "ROUT Flash Outline 没有可解释的曝光轮廓";
        return false;
    }
    kdb::Region local;
    try {
        for (const auto& exposure : feature.flash_exposures) {
            if (!exposure.outline)
                continue;
            kdb::Region part =
                outline_region(
                    exposure.outline,
                    tolerance_dbu / edb::kUnitsPerMm);
            if (exposure.polarity == edb::Polarity::Negative)
                local -= part;
            else
                local += part;
        }
        local.merge();
        output = transformed_region(local, feature);
    } catch (const std::exception& ex) {
        error = std::string("ROUT Flash Outline 无效: ") + ex.what();
        return false;
    }
    if (output.empty()) {
        error = "ROUT Flash Outline 没有材料";
        return false;
    }
    return true;
}

bool make_arc_cutter(const RoutFeatureRecord& feature,
                     double tolerance_dbu, kdb::Region& output,
                     std::string& error) {
    if (!finite_positive(feature.width_mm)) {
        error = "ROUT 圆弧缺少来自符号定义的有效刀径";
        return false;
    }
    if (!(feature.arc.radius() >= 0.5) ||
        !std::isfinite(feature.arc.radius())) {
        error = "ROUT 圆弧半径无效";
        return false;
    }
    const auto [angle, sweep] = feature.arc.angles();
    if (!std::isfinite(angle) || !std::isfinite(sweep) || sweep == 0.0) {
        error = "ROUT 圆弧角度跨度无效";
        return false;
    }

    // A closed circular sweep has concentric boundaries. Buffering its chords
    // separately creates very short edges at fine database resolutions.
    if (feature.arc.start == feature.arc.end) {
        const auto center = feature.arc.center;
        const double diameter = 2 * feature.arc.radius();
        const double width = feature.width_mm * edb::kUnitsPerMm;
        if (!make_capsule(center, center, diameter + width, tolerance_dbu, output, error))
            return false;
        if (diameter - width >= 1) {
            kdb::Region hole;
            if (!make_capsule(center, center, diameter - width, tolerance_dbu, hole, error))
                return false;
            output -= hole;
        }
        return true;
    }
    std::vector<kdb::Point> spine;
    if (append_arc(spine, feature.arc.center, feature.arc.radius(),
                   angle, sweep, tolerance_dbu).empty()) {
        error = "ROUT 圆弧超出分段预算或无法离散";
        return false;
    }
    spine.push_back(feature.arc.end);
    spine.erase(std::unique(spine.begin(), spine.end()), spine.end());
    if (spine.empty()) {
        error = "ROUT 圆弧中心线为空";
        return false;
    }

    const double width_dbu = feature.width_mm * edb::kUnitsPerMm;
    kdb::Region result;
    if (spine.size() == 1) {
        kdb::Region cap;
        if (!make_capsule(spine.front(), spine.front(), width_dbu,
                          tolerance_dbu, cap, error))
            return false;
        result += cap;
    } else {
        const size_t segment_count = spine.size() - 1;
        for (size_t index = 0; index < segment_count; ++index) {
            const size_t next = (index + 1) % spine.size();
            kdb::Region segment;
            if (!make_capsule(spine[index], spine[next], width_dbu,
                              tolerance_dbu, segment, error))
                return false;
            result += segment;
        }
    }
    result.merge();
    if (result.empty()) {
        error = "ROUT 圆弧扫掠没有材料";
        return false;
    }
    output = std::move(result);
    return true;
}

bool make_rout_feature_cutter(const RoutFeatureRecord& feature,
                              double tolerance_mm, kdb::Region& output,
                              std::string& error) {
    const double tolerance_dbu = tolerance_mm * edb::kUnitsPerMm;
    try {
        switch (feature.kind) {
        case RoutFeatureKind::Line:
            if (!finite_positive(feature.width_mm)) {
                error = "ROUT 直线缺少来自符号定义的有效刀径";
                return false;
            }
            return make_capsule(feature.line.p1(), feature.line.p2(),
                                feature.width_mm * edb::kUnitsPerMm,
                                tolerance_dbu, output, error);
        case RoutFeatureKind::Arc:
            return make_arc_cutter(feature, tolerance_dbu, output, error);
        case RoutFeatureKind::Flash:
            return make_flash_cutter(feature, tolerance_dbu, output, error);
        case RoutFeatureKind::Surface:
            if (!feature.surface) {
                error = "ROUT Surface 缺少轮廓";
                return false;
            }
            output = outline_region(feature.surface, tolerance_mm);
            return true;
        }
    } catch (const std::exception& ex) {
        error = std::string("ROUT 图元几何失败: ") + ex.what();
        return false;
    }
    error = "ROUT 图元类型未知";
    return false;
}

enum class ThroughVerdict {
    Through,
    FiniteDepth,
    Unknown,
    Conflict
};

struct SpanEvidence {
    ThroughVerdict verdict = ThroughVerdict::Unknown;
    std::string message;
};

SpanEvidence through_evidence(const edb::Drill& drill,
                              const std::vector<CopperLayerRecord>& copper,
                              double thickness_mm) {
    SpanEvidence evidence;
    if (drill.kind != edb::DrillKind::Through &&
        drill.kind != edb::DrillKind::Slot &&
        drill.kind != edb::DrillKind::Blind &&
        drill.kind != edb::DrillKind::Buried) {
        evidence.message = "孔类型未知";
        return evidence;
    }

    const bool has_z = drill.span_confirmed &&
                       std::isfinite(drill.z_min_mm) &&
                       std::isfinite(drill.z_max_mm) &&
                       drill.z_max_mm - drill.z_min_mm > 1e-6;
    const double tolerance = std::max(1e-7, thickness_mm * 1e-7);
    if (has_z) {
        if (drill.z_min_mm < -thickness_mm - tolerance ||
            drill.z_max_mm > tolerance) {
            return {ThroughVerdict::Conflict,
                    "已确认的 Z 跨度超出板厚范围"};
        }
        if (drill.kind == edb::DrillKind::Blind ||
            drill.kind == edb::DrillKind::Buried)
            return {ThroughVerdict::FiniteDepth, {}};
        const bool z_through =
            drill.z_min_mm <= -thickness_mm + tolerance &&
            drill.z_max_mm >= -tolerance;
        if (drill.kind == edb::DrillKind::Slot && !z_through)
            return {ThroughVerdict::FiniteDepth, {}};
        if (!z_through)
            return {ThroughVerdict::Conflict, "已确认的 Z 跨度未覆盖全板厚"};
        return {ThroughVerdict::Through, {}};
    }
    if (drill.span_confirmed &&
        std::isfinite(drill.z_min_mm) &&
        std::isfinite(drill.z_max_mm)) {
        return {ThroughVerdict::Conflict,
                "已确认的 Z 跨度为零、反向或不足以形成刀具"};
    }
    if (drill.span_confirmed ||
        drill.kind == edb::DrillKind::Blind ||
        drill.kind == edb::DrillKind::Buried) {
        return {ThroughVerdict::Unknown,
                "盲孔、埋孔或有限深度槽缺少有效且已确认的 Z 跨度"};
    }

    if (copper.size() < 2) {
        evidence.message = "缺少两端外层铜层，无法确认贯通跨度";
        return evidence;
    }

    const int first_row = copper.front().row;
    const int last_row = copper.back().row;
    const CopperLayerRecord* start = nullptr;
    const CopperLayerRecord* end = nullptr;
    for (const auto& layer : copper) {
        if (same_name(layer.name, drill.start_layer)) {
            if (start)
                return {ThroughVerdict::Conflict, "钻孔起始层名称不唯一"};
            start = &layer;
        }
        if (same_name(layer.name, drill.end_layer)) {
            if (end)
                return {ThroughVerdict::Conflict, "钻孔终止层名称不唯一"};
            end = &layer;
        }
    }

    const bool has_names =
        !drill.start_layer.empty() && !drill.end_layer.empty();
    if (has_names) {
        if (!start || !end)
            return {ThroughVerdict::Unknown,
                    "钻孔起止层未在上/下铜层栈中唯一解析"};
        const bool names_through =
            (start->row == first_row && end->row == last_row) ||
            (start->row == last_row && end->row == first_row);
        if (!names_through)
            return {ThroughVerdict::Conflict,
                    "钻孔起止层未覆盖外层铜层首尾"};
        return {ThroughVerdict::Through, {}};
    }

    evidence.message = "起止层或 Z 跨度无法证明贯通";
    return evidence;
}

long double signed_area2(const std::vector<kdb::Point>& points) {
    long double area = 0.0;
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& a = points[i];
        const auto& b = points[(i + 1) % points.size()];
        area += static_cast<long double>(a.x()) * b.y() -
                static_cast<long double>(b.x()) * a.y();
    }
    return area;
}

template <typename Iterator>
std::vector<kdb::Point> cleaned_contour(Iterator begin, Iterator end) {
    std::vector<kdb::Point> points(begin, end);
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() > 1 && points.front() == points.back())
        points.pop_back();
    return points;
}

TopoDS_Wire polygon_wire(const std::vector<kdb::Point>& points, bool outer) {
    if (points.size() < 3)
        throw std::runtime_error("板框或孔洞轮廓少于三个顶点");
    const long double area2 = signed_area2(points);
    if (area2 == 0.0L)
        throw std::runtime_error("板框或孔洞轮廓面积为零");

    BRepBuilderAPI_MakePolygon builder;
    for (const auto& point : points)
        builder.Add(gp_Pnt(edb::coord_to_mm(point.x()),
                           edb::coord_to_mm(point.y()), 0.0));
    builder.Close();
    if (!builder.IsDone())
        throw std::runtime_error("OpenCASCADE 无法闭合板框或孔洞轮廓");

    TopoDS_Wire wire = builder.Wire();
    const bool positive = area2 > 0.0L;
    if (positive != outer)
        wire = TopoDS::Wire(wire.Reversed());
    return wire;
}

using HoleBoundsKey = std::array<int32_t, 4>;

template <typename Iterator>
HoleBoundsKey contour_bounds(Iterator begin, Iterator end) {
    if (begin == end)
        throw std::runtime_error("孔洞轮廓为空");
    std::array<int32_t, 4> result{
        std::numeric_limits<int32_t>::max(),
        std::numeric_limits<int32_t>::max(),
        std::numeric_limits<int32_t>::lowest(),
        std::numeric_limits<int32_t>::lowest()
    };
    for (auto it = begin; it != end; ++it) {
        result[0] = std::min(result[0], (*it).x());
        result[1] = std::min(result[1], (*it).y());
        result[2] = std::max(result[2], (*it).x());
        result[3] = std::max(result[3], (*it).y());
    }
    return result;
}

HoleBoundsKey box_bounds(const kdb::Box& box) {
    return {box.left(), box.bottom(), box.right(), box.top()};
}

bool bounds_touch(const HoleBoundsKey& a, const HoleBoundsKey& b) {
    return !(a[2] < b[0] || b[2] < a[0] ||
             a[3] < b[1] || b[3] < a[1]);
}

struct AcceptedCutter {
    edb::Drill drill;
    kdb::Box bounds;
};

using ExactHoleMap = std::map<HoleBoundsKey, edb::Drill>;

ExactHoleMap isolated_round_holes(const std::vector<AcceptedCutter>& cutters) {
    std::vector<HoleBoundsKey> bounds;
    bounds.reserve(cutters.size());
    for (const auto& cutter : cutters)
        bounds.push_back(box_bounds(cutter.bounds));

    std::vector<bool> isolated(cutters.size(), true);
    for (size_t i = 0; i < cutters.size(); ++i) {
        if (cutters[i].drill.kind != edb::DrillKind::Through)
            continue;
        for (size_t j = 0; j < cutters.size(); ++j) {
            if (i == j)
                continue;
            if (bounds_touch(bounds[i], bounds[j])) {
                isolated[i] = false;
                break;
            }
        }
    }

    ExactHoleMap result;
    for (size_t i = 0; i < cutters.size(); ++i) {
        if (isolated[i] && cutters[i].drill.kind == edb::DrillKind::Through)
            result.emplace(bounds[i], cutters[i].drill);
    }
    return result;
}

TopoDS_Wire exact_circle_hole(const edb::Drill& drill) {
    const double radius_mm = drill.diameter_mm * 0.5;
    if (!finite_positive(radius_mm) || radius_mm <= Precision::Confusion())
        throw std::runtime_error("孤立圆孔半径不足以构造 OCCT 圆弧");
    const gp_Circ circle(
        gp_Ax2(gp_Pnt(edb::coord_to_mm(drill.location.x()),
                      edb::coord_to_mm(drill.location.y()), 0.0),
               gp_Dir(0.0, 0.0, 1.0)),
        radius_mm);
    BRepBuilderAPI_MakeEdge edge_builder(circle);
    if (!edge_builder.IsDone())
        throw std::runtime_error("OpenCASCADE 无法构造孤立圆孔圆弧");
    BRepBuilderAPI_MakeWire wire_builder(edge_builder.Edge());
    if (!wire_builder.IsDone())
        throw std::runtime_error("OpenCASCADE 无法闭合孤立圆孔圆弧");
    return TopoDS::Wire(wire_builder.Wire().Reversed());
}

template <typename Iterator>
bool contour_matches_circle(Iterator begin, Iterator end,
                            const edb::Drill& drill) {
    const double radius_dbu =
        drill.diameter_mm * 0.5 * edb::kUnitsPerMm;
    if (!finite_positive(radius_dbu))
        return false;
    constexpr double tolerance_dbu = 2.5;
    size_t count = 0;
    for (auto it = begin; it != end; ++it) {
        const double dx = double((*it).x()) - drill.location.x();
        const double dy = double((*it).y()) - drill.location.y();
        if (std::abs(std::hypot(dx, dy) - radius_dbu) > tolerance_dbu)
            return false;
        ++count;
    }
    return count >= 8;
}

struct FloorFace {
    TopoDS_Face face;
    std::vector<TopoDS_Wire> outer_wires;
    std::vector<TopoDS_Wire> hole_wires;
};

FloorFace build_floor_face(const kdb::Polygon& polygon,
                           const ExactHoleMap& exact_holes) {
    FloorFace result;
    const auto outer_points =
        cleaned_contour(polygon.begin_hull(), polygon.end_hull());
    TopoDS_Wire outer = polygon_wire(outer_points, true);
    BRepBuilderAPI_MakeFace face_builder(
        gp_Pln(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)),
        outer, true);
    if (!face_builder.IsDone())
        throw std::runtime_error("OpenCASCADE 无法构造板材平面");
    result.outer_wires.push_back(outer);

    for (uint32_t hole_index = 0; hole_index < polygon.holes(); ++hole_index) {
        const auto begin = polygon.begin_hole(hole_index);
        const auto end = polygon.end_hole(hole_index);
        TopoDS_Wire hole;
        const auto exact = exact_holes.find(contour_bounds(begin, end));
        if (exact != exact_holes.end() &&
            contour_matches_circle(begin, end, exact->second))
            hole = exact_circle_hole(exact->second);
        else
            hole = polygon_wire(cleaned_contour(begin, end), false);
        face_builder.Add(hole);
        if (!face_builder.IsDone())
            throw std::runtime_error("OpenCASCADE 无法把孔洞加入板材平面");
        result.hole_wires.push_back(hole);
    }
    result.face = face_builder.Face();
    if (result.face.IsNull())
        throw std::runtime_error("OpenCASCADE 返回了空板材平面");
    return result;
}

using FaceKindMap = std::map<const TopoDS_TShape*, MeshGroupKind>;

void tag_generated_faces(const TopTools_ListOfShape& generated,
                         MeshGroupKind kind,
                         FaceKindMap& kinds) {
    bool found = false;
    for (const auto& shape : generated) {
        if (shape.ShapeType() == TopAbs_FACE) {
            kinds[shape.TShape().get()] = kind;
            found = true;
            continue;
        }
        for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
            kinds[face.Current().TShape().get()] = kind;
            found = true;
        }
    }
    if (!found)
        throw std::runtime_error("OpenCASCADE 拉伸没有生成可追踪的壁面");
}

void tag_faces_in_shape(const TopoDS_Shape& shape, MeshGroupKind kind,
                        FaceKindMap& kinds) {
    if (shape.IsNull())
        return;
    if (shape.ShapeType() == TopAbs_FACE) {
        kinds[shape.TShape().get()] = kind;
        return;
    }
    for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next())
        kinds[face.Current().TShape().get()] = kind;
}

void seed_cut_face_kinds(const TopoDS_Shape& cut_shape,
                         FaceKindMap& kinds) {
    for (TopExp_Explorer face(cut_shape, TopAbs_FACE); face.More(); face.Next())
        kinds[face.Current().TShape().get()] = MeshGroupKind::HoleWall;
}

void propagate_cut_face_kinds(
    const TopoDS_Shape& old_shape, const TopoDS_Shape& new_shape,
    BRepAlgoAPI_BuilderAlgo& history, const FaceKindMap& old_kinds,
    FaceKindMap& new_kinds) {
    seed_cut_face_kinds(new_shape, new_kinds);
    std::set<const TopoDS_TShape*> new_face_shapes;
    for (TopExp_Explorer face(new_shape, TopAbs_FACE);
         face.More(); face.Next())
        new_face_shapes.insert(face.Current().TShape().get());

    for (TopExp_Explorer explorer(old_shape, TopAbs_FACE);
         explorer.More(); explorer.Next()) {
        const TopoDS_Face old_face = TopoDS::Face(explorer.Current());
        const auto tagged = old_kinds.find(old_face.TShape().get());
        if (tagged == old_kinds.end())
            continue;
        const MeshGroupKind kind = tagged->second;
        if (new_face_shapes.count(old_face.TShape().get()))
            new_kinds[old_face.TShape().get()] = kind;
        if (history.IsDeleted(old_face))
            continue;
        const auto inherit = [&](const TopTools_ListOfShape& faces) {
            for (const auto& shape : faces)
                tag_faces_in_shape(shape, kind, new_kinds);
        };
        inherit(history.Modified(old_face));
        inherit(history.Generated(old_face));
    }
}

void tag_generated_wall(BRepPrimAPI_MakePrism& prism, const TopoDS_Wire& wire,
                        MeshGroupKind kind, FaceKindMap& kinds) {
    for (TopExp_Explorer edge(wire, TopAbs_EDGE); edge.More(); edge.Next())
        tag_generated_faces(prism.Generated(edge.Current()), kind, kinds);
}

TopoDS_Shape build_brep_shape(const kdb::Region& material, double thickness_mm,
                              const ExactHoleMap& exact_holes,
                              FaceKindMap& face_kinds) {
    std::vector<TopoDS_Shape> islands;
    for (auto it = material.begin(); !it.at_end(); ++it) {
        FloorFace floor = build_floor_face(*it, exact_holes);
        BRepPrimAPI_MakePrism prism(floor.face,
                                    gp_Vec(0.0, 0.0, -thickness_mm));
        if (!prism.IsDone())
            throw std::runtime_error("OpenCASCADE 板材拉伸失败");
        const TopoDS_Shape island = prism.Shape();
        if (island.IsNull())
            throw std::runtime_error("OpenCASCADE 拉伸返回空实体");
        tag_faces_in_shape(prism.FirstShape(), MeshGroupKind::TopFace,
                           face_kinds);
        tag_faces_in_shape(prism.LastShape(), MeshGroupKind::BottomFace,
                           face_kinds);
        for (const auto& wire : floor.outer_wires)
            tag_generated_wall(prism, wire, MeshGroupKind::OuterWall, face_kinds);
        for (const auto& wire : floor.hole_wires)
            tag_generated_wall(prism, wire, MeshGroupKind::HoleWall, face_kinds);
        islands.push_back(island);
    }
    if (islands.empty())
        throw std::runtime_error("OpenCASCADE 没有收到任何板材岛");
    if (islands.size() == 1)
        return islands.front();

    TopoDS_Compound compound;
    BRep_Builder builder;
    builder.MakeCompound(compound);
    for (const auto& island : islands)
        builder.Add(compound, island);
    return compound;
}

struct FiniteDepthCutter {
    edb::Drill drill;
    kdb::Region region;
    double z_min_mm = 0.0;
    double z_max_mm = 0.0;
};

using DepthGroupKey = std::pair<int64_t, int64_t>;

DepthGroupKey depth_group_key(const FiniteDepthCutter& cutter) {
    return {
        static_cast<int64_t>(std::llround(cutter.z_min_mm / 1e-6)),
        static_cast<int64_t>(std::llround(cutter.z_max_mm / 1e-6))
    };
}

TopoDS_Shape make_compound(const std::vector<TopoDS_Shape>& shapes) {
    if (shapes.empty())
        throw std::runtime_error("OCCT 复合刀具为空");
    if (shapes.size() == 1)
        return shapes.front();
    TopoDS_Compound compound;
    BRep_Builder builder;
    builder.MakeCompound(compound);
    for (const auto& shape : shapes) {
        if (shape.IsNull())
            throw std::runtime_error("OCCT 复合刀具包含空实体");
        builder.Add(compound, shape);
    }
    return compound;
}

TopoDS_Shape finite_depth_cutter_shape(const FiniteDepthCutter& cutter,
                                       double thickness_mm,
                                       const kdb::Box& board_box) {
    const double tolerance = std::max(1e-7, thickness_mm * 1e-7);
    constexpr double opening_epsilon_mm = 1e-3;
    double z_min = cutter.z_min_mm;
    double z_max = cutter.z_max_mm;
    if (std::abs(z_max) <= tolerance)
        z_max += opening_epsilon_mm;
    if (std::abs(z_min + thickness_mm) <= tolerance)
        z_min -= opening_epsilon_mm;
    if (!(z_max - z_min > 1e-6))
        throw std::runtime_error("有限深度刀具有效 Z 高度不足");

    if (cutter.drill.kind == edb::DrillKind::Blind ||
        cutter.drill.kind == edb::DrillKind::Buried) {
        const double radius_mm = cutter.drill.diameter_mm * 0.5;
        if (!finite_positive(radius_mm) ||
            radius_mm <= Precision::Confusion())
            throw std::runtime_error("有限深度圆孔半径无法构造 OCCT 圆柱");
        const gp_Ax2 axis(
            gp_Pnt(edb::coord_to_mm(cutter.drill.location.x()),
                   edb::coord_to_mm(cutter.drill.location.y()), z_min),
            gp_Dir(0.0, 0.0, 1.0));
        BRepPrimAPI_MakeCylinder cylinder(axis, radius_mm,
                                          z_max - z_min);
        if (!cylinder.IsDone())
            throw std::runtime_error("OpenCASCADE 无法构造有限深度圆孔");
        return cylinder.Shape();
    }

    if (cutter.drill.kind != edb::DrillKind::Slot)
        throw std::runtime_error("有限深度刀具类型不是圆孔或槽");

    kdb::Region slot_region = cutter.region;
    const kdb::Box cutter_box = slot_region.bbox();
    const bool touches_board_edge =
        cutter_box.left() <= board_box.left() ||
        cutter_box.bottom() <= board_box.bottom() ||
        cutter_box.right() >= board_box.right() ||
        cutter_box.top() >= board_box.top();
    if (touches_board_edge) {
        constexpr double side_epsilon_mm = 1e-4;
        const double half = std::max(
            0.0,
            (cutter.drill.slot_height_mm -
             cutter.drill.slot_width_mm) * 0.5 +
                side_epsilon_mm);
        const double angle = cutter.drill.rotation_deg * kPi / 180.0;
        const double dx =
            -std::sin(angle) * half * edb::kUnitsPerMm;
        const double dy =
            std::cos(angle) * half * edb::kUnitsPerMm;
        const kdb::Point a = rounded_point(
            double(cutter.drill.location.x()) - dx,
            double(cutter.drill.location.y()) - dy);
        const kdb::Point b = rounded_point(
            double(cutter.drill.location.x()) + dx,
            double(cutter.drill.location.y()) + dy);
        std::string extension_error;
        kdb::Region extended;
        if (!make_capsule(
                a, b,
                cutter.drill.slot_width_mm * edb::kUnitsPerMm,
                side_epsilon_mm * edb::kUnitsPerMm,
                extended, extension_error)) {
            throw std::runtime_error(
                "无法构造板边有限深度槽延伸: " + extension_error);
        }
        slot_region = std::move(extended);
    }

    std::vector<TopoDS_Shape> prisms;
    for (auto polygon = slot_region.begin(); !polygon.at_end(); ++polygon) {
        FloorFace floor = build_floor_face(*polygon, {});
        BRepPrimAPI_MakePrism prism(
            floor.face, gp_Vec(0.0, 0.0, z_max - z_min));
        if (!prism.IsDone() || prism.Shape().IsNull())
            throw std::runtime_error("OpenCASCADE 无法拉伸有限深度槽");
        gp_Trsf translation;
        translation.SetTranslation(gp_Vec(0.0, 0.0, z_min));
        prisms.push_back(prism.Shape().Moved(TopLoc_Location(translation)));
    }
    return make_compound(prisms);
}

TopoDS_Shape finite_depth_circle_prism_fallback(
    const FiniteDepthCutter& cutter, double thickness_mm) {
    const double tolerance = std::max(1e-7, thickness_mm * 1e-7);
    constexpr double opening_epsilon_mm = 1e-3;
    double z_min = cutter.z_min_mm;
    double z_max = cutter.z_max_mm;
    if (std::abs(z_max) <= tolerance)
        z_max += opening_epsilon_mm;
    if (std::abs(z_min + thickness_mm) <= tolerance)
        z_min -= opening_epsilon_mm;
    if (!(z_max - z_min > 1e-6))
        throw std::runtime_error("有限深度圆孔备用刀具有效 Z 高度不足");

    const double radius_mm = cutter.drill.diameter_mm * 0.5;
    if (!finite_positive(radius_mm) ||
        radius_mm <= Precision::Confusion())
        throw std::runtime_error("有限深度圆孔备用刀半径无效");

    const gp_Circ circle(
        gp_Ax2(gp_Pnt(edb::coord_to_mm(cutter.drill.location.x()),
                      edb::coord_to_mm(cutter.drill.location.y()), z_min),
               gp_Dir(0.0, 0.0, 1.0)),
        radius_mm);
    BRepBuilderAPI_MakeEdge edge(circle);
    if (!edge.IsDone())
        throw std::runtime_error("OpenCASCADE 无法构造圆形刀具边界");
    BRepBuilderAPI_MakeWire wire(edge.Edge());
    if (!wire.IsDone())
        throw std::runtime_error("OpenCASCADE 无法闭合圆形刀具边界");
    BRepBuilderAPI_MakeFace face(wire.Wire());
    if (!face.IsDone())
        throw std::runtime_error("OpenCASCADE 无法构造圆形刀具端面");
    BRepPrimAPI_MakePrism prism(
        face.Face(), gp_Vec(0.0, 0.0, z_max - z_min));
    if (!prism.IsDone() || prism.Shape().IsNull())
        throw std::runtime_error("OpenCASCADE 无法拉伸圆形备用刀具");
    return prism.Shape();
}

std::vector<TopoDS_Shape> finite_depth_cutter_candidates(
    const FiniteDepthCutter& cutter, double thickness_mm,
    const kdb::Box& board_box) {
    std::vector<TopoDS_Shape> tools;
    std::vector<std::string> errors;
    const auto remember_failure = [&](const char* message) {
        errors.emplace_back(
            message && *message ? message : "OpenCASCADE 刀具构造异常");
    };
    try {
        tools.push_back(finite_depth_cutter_shape(
            cutter, thickness_mm, board_box));
    } catch (const Standard_Failure& failure) {
        remember_failure(failure.GetMessageString());
    } catch (const std::exception& ex) {
        errors.emplace_back(ex.what());
    }

    if (cutter.drill.kind == edb::DrillKind::Blind ||
        cutter.drill.kind == edb::DrillKind::Buried) {
        try {
            tools.push_back(finite_depth_circle_prism_fallback(
                cutter, thickness_mm));
        } catch (const Standard_Failure& failure) {
            remember_failure(failure.GetMessageString());
        } catch (const std::exception& ex) {
            errors.emplace_back(ex.what());
        }
    }

    if (tools.empty()) {
        std::ostringstream message;
        message << "有限深度刀具所有构造方式均失败";
        for (const std::string& error : errors)
            message << "；" << error;
        throw std::runtime_error(message.str());
    }
    return tools;
}

void seed_unpropagated_cut_face_kinds(
    const TopoDS_Shape& old_shape, const TopoDS_Shape& new_shape,
    const FaceKindMap& old_kinds, FaceKindMap& new_kinds) {
    seed_cut_face_kinds(new_shape, new_kinds);
    std::set<const TopoDS_TShape*> retained;
    for (TopExp_Explorer face(new_shape, TopAbs_FACE);
         face.More(); face.Next())
        retained.insert(face.Current().TShape().get());
    for (TopExp_Explorer face(old_shape, TopAbs_FACE);
         face.More(); face.Next()) {
        const TopoDS_TShape* identity = face.Current().TShape().get();
        const auto tagged = old_kinds.find(identity);
        if (tagged != old_kinds.end() && retained.count(identity))
            new_kinds[identity] = tagged->second;
    }
}

bool cut_brep_once(TopoDS_Shape& board_shape, const TopoDS_Shape& cutter,
                   FaceKindMap& face_kinds, std::string& error) {
    struct Attempt {
        bool parallel;
        double fuzzy;
    };
    const std::array<Attempt, 4> attempts{{
        {true, Precision::Confusion()},
        {false, Precision::Confusion()},
        {false, 1e-6},
        {false, 1e-5}
    }};
    std::vector<std::string> failures;
    failures.reserve(attempts.size());
    const TopoDS_Shape original_shape = board_shape;
    const FaceKindMap original_face_kinds = face_kinds;
    for (const Attempt& attempt : attempts) {
        try {
            BRepAlgoAPI_Cut cut(original_shape, cutter);
            cut.SetFuzzyValue(attempt.fuzzy);
            cut.SetRunParallel(attempt.parallel ? Standard_True
                                                : Standard_False);
            cut.SetToFillHistory(Standard_True);
            cut.Build();
            if (!cut.IsDone() || cut.Shape().IsNull()) {
                std::ostringstream detail;
                detail << "OpenCASCADE 布尔切削未完成";
                if (cut.HasErrors())
                    detail << "（算法错误）";
                cut.DumpErrors(detail);
                failures.push_back(detail.str());
                continue;
            }
            const TopoDS_Shape result = cut.Shape();
            if (!BRepCheck_Analyzer(result, false).IsValid()) {
                failures.push_back(
                    "OpenCASCADE 布尔结果未通过临时有效性检查");
                continue;
            }
            FaceKindMap propagated;
            try {
                propagate_cut_face_kinds(
                    original_shape, result, cut, original_face_kinds,
                    propagated);
            } catch (...) {
                propagated.clear();
                seed_unpropagated_cut_face_kinds(
                    original_shape, result, original_face_kinds,
                    propagated);
            }
            board_shape = result;
            face_kinds = std::move(propagated);
            return true;
        } catch (const Standard_Failure& failure) {
            const char* message = failure.GetMessageString();
            failures.push_back(
                message && *message ? message
                                    : "OpenCASCADE 布尔切削异常");
        } catch (const std::exception& ex) {
            failures.push_back(ex.what());
        }
    }
    std::ostringstream combined;
    for (size_t index = 0; index < failures.size(); ++index) {
        if (index)
            combined << "；重试: ";
        combined << failures[index];
    }
    error = combined.str();
    return false;
}

struct BrepMeasurements {
    bool valid = false;
    bool closed = false;
    bool structure_valid = false;
    bool analyzer_skipped = false;
    bool shells_closed = false;
    bool edges_closed = false;
    double volume_mm3 = 0.0;
    double surface_area_mm2 = 0.0;
    size_t solid_count = 0;
    size_t shell_count = 0;
    size_t face_count = 0;
    size_t edge_count = 0;
    size_t bad_edge_count = 0;
    size_t wire_count = 0;
    std::string error;
};

BrepMeasurements measure_brep(const TopoDS_Shape& shape) {
    BrepMeasurements result;
    if (shape.IsNull()) {
        result.error = "OCCT 返回了空板体";
        return result;
    }

    TopTools_IndexedMapOfShape wires;
    TopExp::MapShapes(shape, TopAbs_WIRE, wires);
    result.wire_count = static_cast<size_t>(wires.Extent());
    result.structure_valid = true;
    if (result.wire_count <= kStrictAnalyzerWireLimit) {
        result.structure_valid = BRepCheck_Analyzer(shape, false).IsValid();
    } else {
        result.analyzer_skipped = true;
    }
    result.valid = result.structure_valid;
    if (!result.structure_valid) {
        result.error = "BRepCheck_Analyzer 结构检查判定板体无效";
        return result;
    }

    GProp_GProps volume;
    BRepGProp::VolumeProperties(shape, volume);
    result.volume_mm3 = volume.Mass();
    GProp_GProps surface;
    BRepGProp::SurfaceProperties(shape, surface);
    result.surface_area_mm2 = surface.Mass();

    result.shells_closed = true;
    for (TopExp_Explorer solid(shape, TopAbs_SOLID); solid.More(); solid.Next()) {
        ++result.solid_count;
        size_t solid_shell_count = 0;
        for (TopExp_Explorer shell(solid.Current(), TopAbs_SHELL);
             shell.More(); shell.Next()) {
            ++solid_shell_count;
            ++result.shell_count;
            BRepCheck_Shell checker(TopoDS::Shell(shell.Current()));
            const BRepCheck_Status closed = checker.Closed(false);
            if (closed != BRepCheck_NoError) {
                result.shells_closed = false;
                result.error = "OCCT 实体包含开放壳";
            } else {
                const BRepCheck_Status oriented = checker.Orientation(false);
                if (oriented != BRepCheck_NoError) {
                    result.shells_closed = false;
                    result.error = "OCCT 实体包含方向错误的壳";
                }
            }
        }
        if (solid_shell_count == 0) {
            result.shells_closed = false;
            if (result.error.empty())
                result.error = "OCCT 实体不包含闭合壳";
        }
    }
    if (result.solid_count == 0) {
        result.shells_closed = false;
        if (result.error.empty())
            result.error = "OCCT 板体不包含实体";
    }

    result.edges_closed = true;
    TopTools_IndexedDataMapOfShapeListOfShape edge_faces;
    TopExp::MapShapesAndAncestors(shape, TopAbs_EDGE, TopAbs_FACE, edge_faces);
    for (Standard_Integer i = 1; i <= edge_faces.Extent(); ++i) {
        ++result.edge_count;
        const auto& adjacent = edge_faces.FindFromIndex(i);
        bool valid_incidence = adjacent.Extent() == 2;
        if (!valid_incidence && adjacent.Extent() == 1) {
            const TopoDS_Edge& edge = TopoDS::Edge(edge_faces.FindKey(i));
            const TopoDS_Face& face = TopoDS::Face(adjacent.First());
            valid_incidence = BRep_Tool::IsClosed(edge, face) ||
                              BRep_Tool::Degenerated(edge);
        }
        if (!valid_incidence) {
            ++result.bad_edge_count;
            result.edges_closed = false;
        }
    }
    if (!result.edges_closed && result.error.empty())
        result.error = "OCCT 边拓扑不是闭合二面关系";

    result.closed = result.shells_closed && result.edges_closed;
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    result.face_count = static_cast<size_t>(faces.Extent());
    return result;
}

struct RawMeshGroup {
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    size_t triangles = 0;
};

size_t mesh_kind_index(MeshGroupKind kind) {
    return static_cast<size_t>(kind);
}

MeshGroupKind classify_face(const TopoDS_Face& face,
                            const Handle(Poly_Triangulation)& triangulation,
                            const TopLoc_Location& location,
                            const FaceKindMap& face_kinds,
                            double thickness_mm) {
    const auto tagged = face_kinds.find(face.TShape().get());

    double minimum_z = std::numeric_limits<double>::infinity();
    double maximum_z = -std::numeric_limits<double>::infinity();
    for (Standard_Integer index = 1; index <= triangulation->NbNodes(); ++index) {
        const double z =
            triangulation->Node(index).Transformed(location.Transformation()).Z();
        minimum_z = std::min(minimum_z, z);
        maximum_z = std::max(maximum_z, z);
    }
    const double tolerance =
        std::max(Precision::Confusion() * 10.0, thickness_mm * 1e-7);
    if (minimum_z >= -tolerance && maximum_z <= tolerance)
        return MeshGroupKind::TopFace;
    if (minimum_z >= -thickness_mm - tolerance &&
        maximum_z <= -thickness_mm + tolerance)
        return MeshGroupKind::BottomFace;
    if (tagged != face_kinds.end())
        return tagged->second;
    // Cuts create internal horizontal floors and cylindrical walls. Unless a
    // boolean history explicitly propagated an outer/top/bottom owner, these
    // faces are machining surfaces and must not receive board textures.
    return MeshGroupKind::HoleWall;
}

Vec3 normalized(const Vec3& value, const Vec3& fallback = {0.0f, 0.0f, 0.0f}) {
    const double length = std::sqrt(double(value.x) * value.x +
                                    double(value.y) * value.y +
                                    double(value.z) * value.z);
    if (!(length > 1e-20))
        return fallback;
    return {static_cast<float>(value.x / length),
            static_cast<float>(value.y / length),
            static_cast<float>(value.z / length)};
}

void append_face_mesh(const TopoDS_Face& face,
                      const FaceKindMap& face_kinds, double thickness_mm,
                      const kdb::Box& board_box, double center_x, double center_y,
                      double width_mm, double height_mm,
                      std::array<RawMeshGroup, 4>& groups) {
    TopLoc_Location location;
    const Handle(Poly_Triangulation) triangulation =
        BRep_Tool::Triangulation(face, location);
    if (triangulation.IsNull() || !triangulation->HasGeometry())
        throw std::runtime_error("OCCT 面没有可读取的三角网格");
    if (!triangulation->HasUVNodes())
        throw std::runtime_error("OCCT 三角网格缺少参数坐标");

    const MeshGroupKind kind =
        classify_face(face, triangulation, location, face_kinds, thickness_mm);
    RawMeshGroup& group = groups[mesh_kind_index(kind)];

    std::vector<gp_Pnt> points;
    points.reserve(static_cast<size_t>(triangulation->NbNodes()));
    std::vector<Vec3> normal_sums(static_cast<size_t>(triangulation->NbNodes()));
    for (Standard_Integer index = 1; index <= triangulation->NbNodes(); ++index) {
        points.push_back(
            triangulation->Node(index).Transformed(location.Transformation()));
    }

    BRepGProp_Face surface(face);
    const uint32_t base = static_cast<uint32_t>(group.vertices.size());
    if (base + static_cast<size_t>(triangulation->NbNodes()) >
        std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("OCCT 网格顶点超过 32 位索引范围");
    }

    for (Standard_Integer index = 1; index <= triangulation->NbTriangles(); ++index) {
        Standard_Integer first = 0;
        Standard_Integer second = 0;
        Standard_Integer third = 0;
        triangulation->Triangle(index).Get(first, second, third);
        if (first < 1 || second < 1 || third < 1 ||
            first > triangulation->NbNodes() ||
            second > triangulation->NbNodes() ||
            third > triangulation->NbNodes()) {
            throw std::runtime_error("OCCT 三角网格索引越界");
        }

        const gp_Pnt& a = points[static_cast<size_t>(first - 1)];
        gp_Pnt b = points[static_cast<size_t>(second - 1)];
        gp_Pnt c = points[static_cast<size_t>(third - 1)];
        Standard_Integer emitted_second = second;
        Standard_Integer emitted_third = third;
        gp_Vec edge1(a, b);
        gp_Vec edge2(a, c);
        gp_Vec triangle_normal = edge1.Crossed(edge2);
        if (triangle_normal.SquareMagnitude() <= 1e-24)
            throw std::runtime_error("OCCT 三角网格包含零面积面片");

        const gp_Pnt2d uv =
            triangulation->UVNode(static_cast<Standard_Integer>(first));
        gp_Pnt surface_point;
        gp_Vec face_normal;
        surface.Normal(uv.X(), uv.Y(), surface_point, face_normal);
        if (face_normal.SquareMagnitude() <= 1e-20)
            throw std::runtime_error("OCCT 面法线无法计算");
        if (triangle_normal.Dot(face_normal) < 0.0) {
            std::swap(b, c);
            std::swap(emitted_second, emitted_third);
            triangle_normal.Reverse();
        }

        const Vec3 geometric = normalized({
            static_cast<float>(triangle_normal.X()),
            static_cast<float>(triangle_normal.Y()),
            static_cast<float>(triangle_normal.Z())
        });
        auto add_normal = [&](Standard_Integer node) {
            Vec3& sum = normal_sums[static_cast<size_t>(node - 1)];
            sum.x += geometric.x;
            sum.y += geometric.y;
            sum.z += geometric.z;
        };
        add_normal(first);
        add_normal(second);
        add_normal(third);

        group.indices.push_back(base + static_cast<uint32_t>(first - 1));
        group.indices.push_back(base + static_cast<uint32_t>(emitted_second - 1));
        group.indices.push_back(base + static_cast<uint32_t>(emitted_third - 1));
        ++group.triangles;
    }

    for (Standard_Integer index = 1; index <= triangulation->NbNodes(); ++index) {
        const gp_Pnt& world = points[static_cast<size_t>(index - 1)];
        const gp_Pnt2d uv = triangulation->UVNode(index);
        gp_Pnt uv_point;
        gp_Vec face_normal;
        surface.Normal(uv.X(), uv.Y(), uv_point, face_normal);
        Vec3 fallback = normalized({
            static_cast<float>(face_normal.X()),
            static_cast<float>(face_normal.Y()),
            static_cast<float>(face_normal.Z())
        });
        const Vec3 normal =
            normalized(normal_sums[static_cast<size_t>(index - 1)], fallback);

        MeshVertex out;
        out.px = static_cast<float>(world.X() - center_x);
        out.py = static_cast<float>(world.Y() - center_y);
        out.pz = static_cast<float>(world.Z());
        out.nx = normal.x;
        out.ny = normal.y;
        out.nz = normal.z;
        out.u = static_cast<float>(std::clamp(
            (world.X() - edb::coord_to_mm(board_box.left())) / width_mm,
            0.0, 1.0));
        out.v = static_cast<float>(std::clamp(
            (world.Y() - edb::coord_to_mm(board_box.bottom())) / height_mm,
            0.0, 1.0));
        group.vertices.push_back(out);
    }
}

void append_group(BoardMesh& mesh, RawMeshGroup&& raw, MeshGroupKind kind,
                  std::string id) {
    if (raw.vertices.empty() || raw.indices.empty())
        return;
    MeshGroup group;
    group.kind = kind;
    group.id = std::move(id);
    group.first_vertex = mesh.vertices.size();
    group.vertex_count = raw.vertices.size();
    group.first_index = mesh.indices.size();
    group.index_count = raw.indices.size();
    const uint32_t offset = static_cast<uint32_t>(group.first_vertex);
    mesh.vertices.insert(mesh.vertices.end(), raw.vertices.begin(), raw.vertices.end());
    for (uint32_t index : raw.indices)
        mesh.indices.push_back(offset + index);
    mesh.groups.push_back(std::move(group));
}

struct WeldedVertexKey {
    int64_t x = 0;
    int64_t y = 0;
    int64_t z = 0;

    bool operator==(const WeldedVertexKey& other) const noexcept {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct WeldedVertexKeyHash {
    static uint64_t mix(uint64_t value) noexcept {
        value += 0x9e3779b97f4a7c15ULL;
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
        return value ^ (value >> 31);
    }

    size_t operator()(const WeldedVertexKey& key) const noexcept {
        uint64_t hash = mix(static_cast<uint64_t>(key.x));
        hash ^= mix(static_cast<uint64_t>(key.y) + 0x517cc1b727220a95ULL);
        hash ^= mix(static_cast<uint64_t>(key.z) + 0x6eed0e9da4d94a4fULL);
        return static_cast<size_t>(hash);
    }
};

uint64_t directed_edge_key(uint32_t from, uint32_t to) noexcept {
    return (static_cast<uint64_t>(from) << 32U) | to;
}

bool verify_closed_manifold(const BoardMesh& mesh, std::string& error) {
    if (mesh.indices.size() % 3 != 0) {
        error = "索引数量不是三角形倍数";
        return false;
    }
    std::unordered_map<WeldedVertexKey, uint32_t, WeldedVertexKeyHash> welded;
    welded.reserve(mesh.vertices.size());
    std::vector<uint32_t> remap(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& value = mesh.vertices[i];
        const double x = double(value.px) + mesh.origin_mm.x;
        const double y = double(value.py) + mesh.origin_mm.y;
        const WeldedVertexKey key{
            static_cast<int64_t>(std::llround(x / edb::kQ_MM)),
            static_cast<int64_t>(std::llround(y / edb::kQ_MM)),
            static_cast<int64_t>(std::llround(double(value.pz) / 1e-6))
        };
        if (welded.size() >=
            static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
            error = "焊接顶点超过 32 位索引范围";
            return false;
        }
        const auto inserted =
            welded.emplace(key, static_cast<uint32_t>(welded.size()));
        remap[i] = inserted.first->second;
    }

    std::unordered_map<uint64_t, uint32_t> directed;
    directed.reserve(mesh.indices.size());
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const uint32_t tri[3]{
            remap[mesh.indices[i]],
            remap[mesh.indices[i + 1]],
            remap[mesh.indices[i + 2]]
        };
        if (tri[0] == tri[1] || tri[1] == tri[2] || tri[2] == tri[0]) {
            error = "索引形成零面积焊接三角形";
            return false;
        }
        for (size_t e = 0; e < 3; ++e) {
            ++directed[directed_edge_key(tri[e], tri[(e + 1) % 3])];
        }
    }
    for (const auto& [edge, count] : directed) {
        const uint32_t from = static_cast<uint32_t>(edge >> 32U);
        const uint32_t to = static_cast<uint32_t>(edge & 0xffffffffULL);
        const auto reverse =
            directed.find(directed_edge_key(to, from));
        if (count != 1 || reverse == directed.end() || reverse->second != 1) {
            error = "焊接网格存在开放边、重叠面或方向冲突";
            return false;
        }
    }
    return true;
}

} // namespace

void verify_profile_routing(const BoardBuildInput& input) {
    if (input.unhandled_rout_features)
        throw std::runtime_error("存在无法解析的 ROUT 记录");
    if (input.rout_layers.empty()) return;
    constexpr double tolerance = 0.0005;
    kdb::Region material;
    for (const auto& profile : input.profiles) {
        auto part = outline_region(profile.outline, tolerance);
        if (profile.polarity == edb::Polarity::Negative) material -= part;
        else material += part;
    }
    material.merge();
    const RoutEvidenceIndex index(material);
    for (const auto& layer : input.rout_layers) {
        for (const auto& feature : layer.features) {
            kdb::Region cutter;
            std::string error;
            if (layer.polarity == edb::Polarity::Negative || feature.polarity == edb::Polarity::Negative ||
                !make_rout_feature_cutter(feature, tolerance, cutter, error) ||
                !classify_rout_feature(cutter, index, tolerance * edb::kUnitsPerMm).profile_evidence)
                throw std::runtime_error(layer.name + " #" + feature.source_id.to_string() +
                                         " 刀路无法由板框确认，需独立铣削资料 " + error);
        }
    }
}

const char* diagnostic_code_name(DiagnosticCode code) noexcept {
    switch (code) {
    case DiagnosticCode::InvalidStep: return "invalid_step";
    case DiagnosticCode::MissingProfile: return "missing_profile";
    case DiagnosticCode::ProfileIncomplete: return "profile_incomplete";
    case DiagnosticCode::ProfileInvalid: return "profile_invalid";
    case DiagnosticCode::BooleanFailed: return "boolean_failed";
    case DiagnosticCode::ThicknessMissing: return "thickness_missing";
    case DiagnosticCode::ThicknessInvalid: return "thickness_invalid";
    case DiagnosticCode::HoleInvalid: return "hole_invalid";
    case DiagnosticCode::HoleSpanUnknown: return "hole_span_unknown";
    case DiagnosticCode::HoleSpanMismatch: return "hole_span_mismatch";
    case DiagnosticCode::DuplicateHoleMerged: return "duplicate_hole_merged";
    case DiagnosticCode::RoutUnhandled: return "rout_unhandled";
    case DiagnosticCode::StepInstanceUnhandled: return "step_instance_unhandled";
    case DiagnosticCode::MachiningIncomplete: return "machining_incomplete";
    case DiagnosticCode::BrepBuildFailed: return "brep_build_failed";
    case DiagnosticCode::BrepInvalid: return "brep_invalid";
    case DiagnosticCode::BrepMeshFailed: return "brep_mesh_failed";
    case DiagnosticCode::MeshInvalid: return "mesh_invalid";
    case DiagnosticCode::Cancelled: return "cancelled";
    }
    return "unknown";
}

bool Bounds3::valid() const noexcept {
    return std::isfinite(minimum.x) && std::isfinite(minimum.y) && std::isfinite(minimum.z) &&
           std::isfinite(maximum.x) && std::isfinite(maximum.y) && std::isfinite(maximum.z) &&
           maximum.x > minimum.x && maximum.y > minimum.y && maximum.z > minimum.z;
}

bool BoardBRep::valid() const noexcept {
    return data_ && data_->valid;
}

bool BoardBRep::closed() const noexcept {
    return data_ && data_->closed;
}

double BoardBRep::volume_mm3() const noexcept {
    return data_ ? data_->volume_mm3 : 0.0;
}

double BoardBRep::surface_area_mm2() const noexcept {
    return data_ ? data_->surface_area_mm2 : 0.0;
}

size_t BoardBRep::solid_count() const noexcept {
    return data_ ? data_->solid_count : 0;
}

size_t BoardBRep::face_count() const noexcept {
    return data_ ? data_->face_count : 0;
}

StepExportResult export_step(const BoardBRep& brep,
                             const std::filesystem::path& target_path) {
    if (!brep.data_ || !brep.data_->valid || !brep.data_->closed ||
        brep.data_->shape.IsNull() || brep.data_->solid_count == 0 ||
        brep.data_->face_count == 0 || !(brep.data_->volume_mm3 > 0.0) ||
        !(brep.data_->surface_area_mm2 > 0.0)) {
        return export_failure("无法导出 STEP：B-Rep 缺失、无效或不闭合");
    }
    if (target_path.empty()) {
        return export_failure("无法导出 STEP：目标路径为空");
    }

    std::error_code filesystem_error;
    filesystem_error.clear();
    const std::filesystem::path target =
        std::filesystem::absolute(target_path, filesystem_error);
    if (filesystem_error) {
        return export_failure("无法解析 STEP 目标路径：" +
                              filesystem_error.message());
    }

    filesystem_error.clear();
    const bool target_exists =
        std::filesystem::exists(target, filesystem_error);
    if (filesystem_error) {
        return export_failure("无法检查 STEP 目标路径：" +
                              filesystem_error.message());
    }
    if (target_exists) {
        filesystem_error.clear();
        const bool target_is_directory =
            std::filesystem::is_directory(target, filesystem_error);
        if (filesystem_error) {
            return export_failure("无法检查 STEP 目标路径：" +
                                  filesystem_error.message());
        }
        if (target_is_directory)
            return export_failure("无法导出 STEP：目标路径是目录");

        filesystem_error.clear();
        const bool target_is_regular_file =
            std::filesystem::is_regular_file(target, filesystem_error);
        if (filesystem_error) {
            return export_failure("无法检查 STEP 目标文件：" +
                                  filesystem_error.message());
        }
        if (!target_is_regular_file)
            return export_failure("无法导出 STEP：目标不是普通文件");
    }

    const std::filesystem::path parent = target.parent_path();
    if (parent.empty())
        return export_failure("无法导出 STEP：目标目录不存在");
    filesystem_error.clear();
    const bool parent_is_directory =
        std::filesystem::is_directory(parent, filesystem_error);
    if (filesystem_error) {
        if (filesystem_error == std::errc::no_such_file_or_directory)
            return export_failure("无法导出 STEP：目标目录不存在");
        return export_failure("无法检查 STEP 目标目录：" +
                              filesystem_error.message());
    }
    if (!parent_is_directory)
        return export_failure("无法导出 STEP：目标目录不存在");

    const auto stamp = static_cast<uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    std::filesystem::path temporary_path;
    for (uint64_t attempt = 0; attempt < 100; ++attempt) {
        std::ostringstream name;
        name << ".easydrc-step-" << std::hex << stamp << '-'
             << attempt << ".partial";
        temporary_path = parent / name.str();
        filesystem_error.clear();
        if (!std::filesystem::exists(temporary_path, filesystem_error) &&
            !filesystem_error) {
            break;
        }
        if (attempt == 99)
            return export_failure("无法创建 STEP 临时文件名");
    }
    TemporaryExportFile temporary(temporary_path);

    try {
        std::lock_guard<std::mutex> serialize(step_writer_mutex());

        DESTEP_Parameters parameters;
        parameters.WriteModelType = STEPControl_AsIs;
        parameters.WriteSchema =
            DESTEP_Parameters::WriteMode_StepSchema_AP242DIS;
        parameters.WriteUnit = UnitsMethods_LengthUnit_Millimeter;
        parameters.WriteAssembly =
            DESTEP_Parameters::WriteMode_Assembly_Auto;
        parameters.WritePrecisionMode =
            DESTEP_Parameters::WriteMode_PrecisionMode_Greatest;
        parameters.WritePrecisionVal = 1e-6;
        parameters.WriteTessellated =
            DESTEP_Parameters::RWMode_Tessellated_Off;
        parameters.WriteColor = false;
        parameters.WriteLayer = false;
        parameters.WriteName = true;
        parameters.WriteProps = true;
        parameters.WriteNonmanifold = false;
        parameters.WriteProductName =
            TCollection_AsciiString("EasyDRC Board");

        std::ofstream output(temporary.path(),
                             std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            return export_failure("无法打开 STEP 临时文件");
        }

        STEPControl_Writer writer;
        const auto transfer_status = writer.Transfer(
            brep.data_->shape, STEPControl_AsIs, parameters, Standard_True);
        if (transfer_status != IFSelect_RetDone) {
            return export_failure(
                std::string("OCCT STEP 几何转换失败：") +
                ifselect_status_name(transfer_status));
        }

        const auto write_status = writer.WriteStream(output);
        if (write_status != IFSelect_RetDone) {
            return export_failure(
                std::string("OCCT STEP 文件写入失败：") +
                ifselect_status_name(write_status));
        }

        output.flush();
        if (!output.good())
            return export_failure("STEP 临时文件刷新失败");
        output.close();
        if (output.fail())
            return export_failure("STEP 临时文件关闭失败");

        filesystem_error.clear();
        const auto byte_count =
            std::filesystem::file_size(temporary.path(), filesystem_error);
        if (filesystem_error || byte_count == 0) {
            return export_failure(
                filesystem_error
                    ? "无法检查 STEP 临时文件：" + filesystem_error.message()
                    : "STEP 临时文件为空");
        }

        std::string replace_error;
        if (!replace_export_file(temporary.path(), target, replace_error))
            return export_failure("无法替换 STEP 目标文件：" + replace_error);
        temporary.release();

        StepExportResult result;
        result.success = true;
        result.byte_count = static_cast<uint64_t>(byte_count);
        return result;
    } catch (const Standard_Failure& failure) {
        const char* message = failure.GetMessageString();
        return export_failure(
            message && *message ? message : "OCCT STEP 导出异常");
    } catch (const std::exception& exception) {
        return export_failure(exception.what());
    } catch (...) {
        return export_failure("STEP 导出发生未知异常");
    }
}

bool BoardMesh::valid() const noexcept {
    if (vertices.empty() || indices.empty() || groups.empty() ||
        indices.size() % 3 != 0 || !bounds_mm.valid() ||
        degenerate_triangle_count != 0 || !(material_area_mm2 > 0.0) ||
        !(surface_area_mm2 > 0.0) || !(volume_mm3 > 0.0))
        return false;
    size_t next_vertex = 0;
    size_t next_index = 0;
    for (const auto& group : groups)
        if (group.vertex_count == 0 || group.index_count == 0 ||
            group.index_count % 3 != 0 ||
            group.first_vertex != next_vertex ||
            group.first_index != next_index ||
            group.first_vertex + group.vertex_count > vertices.size() ||
            group.first_index + group.index_count > indices.size())
            return false;
        else {
            next_vertex += group.vertex_count;
            next_index += group.index_count;
        }
    if (next_vertex != vertices.size() || next_index != indices.size())
        return false;
    for (uint32_t index : indices)
        if (index >= vertices.size())
            return false;
    return closed_manifold;
}

BoardBuildInput capture_input(const edb::PcbDocument& document,
                              edb::EntityId step_id) {
    auto view = document.read();
    return capture_input(view, step_id, document.session_id());
}

BoardBuildInput capture_input(const edb::ReadView& view,
                              edb::EntityId step_id,
                              std::string document_session) {
    BoardBuildInput input;
    input.document_session = std::move(document_session);
    if (!step_id.valid())
        step_id = view.root_step();
    input.step_id = step_id;
    input.source_revision = view.revision();
    input.content_fingerprint = view.content_fingerprint();

    const auto* step = view.find<edb::StepDefinition>(step_id);
    if (!step) {
        input.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Error, DiagnosticCode::InvalidStep,
            "目标 ODB++ Step 不存在或已失效", step_id));
        return input;
    }
    input.capture_ok = true;
    input.step_name = step->name;
    input.units = step->units;
    input.profile_complete = step->profile_complete;
    input.machining_complete = step->machining_complete;
    input.thickness_confirmed = step->thickness_confirmed;
    input.thickness_mm = step->thickness_mm;
    input.thickness_source = step->thickness_source;

    if (const auto* profiles = view.profiles_of(step_id)) {
        input.profiles.reserve(profiles->size());
        for (edb::EntityId id : *profiles) {
            const auto* surface = view.find<edb::Surface>(id);
            if (!surface) {
                input.diagnostics.push_back(diagnostic(
                    DiagnosticSeverity::Error, DiagnosticCode::ProfileInvalid,
                    "板框索引引用了不存在的 Surface", id));
                continue;
            }
            input.profiles.push_back({
                surface->outline, surface->header.polarity,
                surface->header.draw_order
            });
        }
    }
    std::stable_sort(input.profiles.begin(), input.profiles.end(),
                     [](const ProfileRecord& a, const ProfileRecord& b) {
                         return a.draw_order < b.draw_order;
                     });

    if (const auto* drills = view.drills_of(step_id)) {
        input.drills.reserve(drills->size());
        for (edb::EntityId id : *drills)
            if (const auto* drill = view.find<edb::Drill>(id))
                input.drills.push_back(*drill);
    }

    if (const auto* layer_ids = view.by_type(edb::EntityType::LayerDefinition)) {
        for (edb::EntityId id : *layer_ids) {
            const auto* layer = view.find<edb::LayerDefinition>(id);
            if (!layer)
                continue;
            const auto* references = view.by_layer(step_id, layer->name);
            const bool has_features = references && !references->empty();
            const bool copper =
                layer->matrix_context == edb::LayerContext::Board &&
                layer->valid &&
                (layer->matrix_type == edb::LayerType::Signal ||
                 layer->matrix_type == edb::LayerType::Mixed ||
                 layer->matrix_type == edb::LayerType::PowerGround);
            if (copper) {
                input.copper_layers.push_back({
                    id, layer->name, layer->row
                });
            }
            if (layer->matrix_context == edb::LayerContext::Board &&
                layer->matrix_type == edb::LayerType::Rout && has_features) {
                if (!layer->valid) {
                    input.unhandled_rout_features += references->size();
                    input.diagnostics.push_back(diagnostic(
                        DiagnosticSeverity::Warning,
                        DiagnosticCode::RoutUnhandled,
                        "ROUT 层定义无效，图元未解释", id));
                    continue;
                }
                RoutLayerRecord rout;
                rout.layer_id = id;
                rout.name = layer->name;
                rout.row = layer->row;
                rout.polarity = layer->polarity;
                rout.features.reserve(references->size());

                for (const auto& reference : *references) {
                    RoutFeatureRecord feature;
                    feature.source_id = reference.id;
                    bool produced = false;
                    if (reference.type == edb::EntityType::LineStroke) {
                        if (const auto* value =
                                view.find<edb::LineStroke>(reference.id)) {
                            feature.kind = RoutFeatureKind::Line;
                            feature.draw_order = value->header.draw_order;
                            feature.polarity = value->header.polarity;
                            feature.line = value->seg;
                            if (const auto* symbol =
                                    view.find<edb::SymbolDefinition>(
                                        value->symbol_id)) {
                                if (symbol->decode_ok) {
                                    feature.width_mm = symbol->width_mm;
                                    feature.height_mm = symbol->height_mm;
                                }
                            }
                            produced = true;
                        }
                    } else if (reference.type ==
                               edb::EntityType::ArcStroke) {
                        if (const auto* value =
                                view.find<edb::ArcStroke>(reference.id)) {
                            feature.kind = RoutFeatureKind::Arc;
                            feature.draw_order = value->header.draw_order;
                            feature.polarity = value->header.polarity;
                            feature.arc = value->arc;
                            if (const auto* symbol =
                                    view.find<edb::SymbolDefinition>(
                                        value->symbol_id)) {
                                if (symbol->decode_ok) {
                                    feature.width_mm = symbol->width_mm;
                                    feature.height_mm = symbol->height_mm;
                                }
                            }
                            produced = true;
                        }
                    } else if (reference.type == edb::EntityType::Flash) {
                        if (const auto* value =
                                view.find<edb::Flash>(reference.id)) {
                            feature.kind = RoutFeatureKind::Flash;
                            feature.draw_order = value->header.draw_order;
                            feature.polarity = value->header.polarity;
                            feature.flash_location = value->location;
                            feature.rotation_deg = value->rotation_deg;
                            feature.mirror = value->mirror;
                            feature.scale = value->scale;
                            if (const auto* symbol =
                                    view.find<edb::SymbolDefinition>(
                                        value->symbol_id)) {
                                if (symbol->decode_ok) {
                                    feature.flash_shape = symbol->shape;
                                    feature.width_mm = symbol->width_mm;
                                    feature.height_mm = symbol->height_mm;
                                    feature.flash_exposures =
                                        symbol->exposures;
                                }
                            }
                            produced = true;
                        }
                    } else if (reference.type == edb::EntityType::Surface) {
                        if (const auto* value =
                                view.find<edb::Surface>(reference.id)) {
                            feature.kind = RoutFeatureKind::Surface;
                            feature.draw_order = value->header.draw_order;
                            feature.polarity = value->header.polarity;
                            feature.surface = value->outline;
                            produced = true;
                        }
                    }

                    if (!produced) {
                        ++input.unhandled_rout_features;
                        input.diagnostics.push_back(diagnostic(
                            DiagnosticSeverity::Warning,
                            DiagnosticCode::RoutUnhandled,
                            "ROUT 层引用的图元缺失或类型无法读取",
                            reference.id));
                        continue;
                    }
                    rout.features.push_back(std::move(feature));
                }
                std::stable_sort(
                    rout.features.begin(), rout.features.end(),
                    [](const RoutFeatureRecord& a,
                       const RoutFeatureRecord& b) {
                        return a.draw_order < b.draw_order;
                    });
                input.rout_layers.push_back(std::move(rout));
            }
        }
    }
    std::stable_sort(input.copper_layers.begin(), input.copper_layers.end(),
                     [](const CopperLayerRecord& a, const CopperLayerRecord& b) {
                         return std::tie(a.row, a.name, a.layer_id.slot,
                                         a.layer_id.generation) <
                                std::tie(b.row, b.name, b.layer_id.slot,
                                         b.layer_id.generation);
                     });
    std::stable_sort(input.rout_layers.begin(), input.rout_layers.end(),
                     [](const RoutLayerRecord& a,
                        const RoutLayerRecord& b) {
                         return std::tie(a.row, a.name, a.layer_id.slot,
                                         a.layer_id.generation) <
                                std::tie(b.row, b.name, b.layer_id.slot,
                                         b.layer_id.generation);
                     });

    if (const auto* instances = view.instances_of(step_id))
        input.step_instance_count = instances->size();

    if (!input.profile_complete)
        input.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Error, DiagnosticCode::ProfileIncomplete,
            "ODB++ Step 板框完整性未确认", step_id));
    if (input.profiles.empty())
        input.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Error, DiagnosticCode::MissingProfile,
            "ODB++ Step 没有板框 Surface", step_id));
    if (!input.machining_complete)
        input.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Warning, DiagnosticCode::MachiningIncomplete,
            "ODB++ Step 存在未完整解码的加工记录", step_id));
    if (input.step_instance_count)
        input.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Warning, DiagnosticCode::StepInstanceUnhandled,
            "首版未展开子 Step 实例，结果仅标为预览", step_id));
    return input;
}

ThicknessPlan resolve_thickness(const BoardBuildInput& input,
                                const ThicknessRequest& request) {
    ThicknessPlan plan;
    auto valid_plan = [&](double value, ThicknessSource source,
                          bool confirmed, bool preview,
                          std::string detail) {
        plan.usable = true;
        plan.value_mm = value;
        plan.source = source;
        plan.confirmed = confirmed;
        plan.preview = preview;
        plan.source_detail = std::move(detail);
        return plan;
    };

    if (request.mode == ThicknessMode::Override) {
        if (!request.value_mm || !finite_positive(*request.value_mm)) {
            plan.diagnostics.push_back(diagnostic(
                DiagnosticSeverity::Error, DiagnosticCode::ThicknessInvalid,
                "用户板厚必须是有限正数"));
            return plan;
        }
        return valid_plan(*request.value_mm, ThicknessSource::UserOverride,
                          true, false, "用户输入，仅作用于当前模型");
    }

    if (request.mode == ThicknessMode::Preview) {
        const double value = request.value_mm.value_or(request.preview_mm);
        if (!finite_positive(value)) {
            plan.diagnostics.push_back(diagnostic(
                DiagnosticSeverity::Error, DiagnosticCode::ThicknessInvalid,
                "预览板厚必须是有限正数"));
            return plan;
        }
        return valid_plan(value, ThicknessSource::PreviewDefault,
                          false, true, "显示预览，未回写 ODB++ Step");
    }

    if (input.thickness_confirmed && finite_positive(input.thickness_mm)) {
        return valid_plan(input.thickness_mm, ThicknessSource::Step,
                          true, false,
                          input.thickness_source.empty() ? "ODB++ Step 板厚"
                                                         : input.thickness_source);
    }

    if (finite_positive(request.preview_mm)) {
        plan.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Warning, DiagnosticCode::ThicknessMissing,
            "源板厚缺失或未确认，使用 1.6 mm 预览"));
        return valid_plan(request.preview_mm, ThicknessSource::PreviewDefault,
                          false, true, "显示预览，未回写 ODB++ Step");
    }

    plan.diagnostics.push_back(diagnostic(
        DiagnosticSeverity::Error, DiagnosticCode::ThicknessInvalid,
        "源板厚缺失且预览板厚无效"));
    return plan;
}

BoardBuildResult build_board(BoardBuildInput input,
                             BoardBuildOptions options,
                             CancelCheck cancelled) {
    const auto started = std::chrono::steady_clock::now();
    auto input_ptr = std::make_shared<const BoardBuildInput>(std::move(input));
    BoardBuildResult result;
    result.input = input_ptr;
    result.diagnostics = input_ptr->diagnostics;
    result.thickness = resolve_thickness(*input_ptr, options.thickness);
    result.diagnostics.insert(result.diagnostics.end(),
                              result.thickness.diagnostics.begin(),
                              result.thickness.diagnostics.end());

    if (check_cancelled(cancelled)) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::Cancelled, "板体构建已取消",
                                   BoardBuildStatus::Cancelled);
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    if (!input_ptr->capture_ok || !input_ptr->step_id.valid())
        return failed_result(input_ptr, result.thickness, result.diagnostics,
                             DiagnosticCode::InvalidStep, "输入 Step 无效");
    if (input_ptr->units == edb::Units::Unknown)
        return failed_result(input_ptr, result.thickness, result.diagnostics,
                             DiagnosticCode::InvalidStep,
                             "ODB++ Step 单位无法确定");
    if (!input_ptr->profile_complete)
        return failed_result(input_ptr, result.thickness, result.diagnostics,
                             DiagnosticCode::ProfileIncomplete,
                             "板框完整性未确认，拒绝生成矩形替代板体");
    if (input_ptr->profiles.empty())
        return failed_result(input_ptr, result.thickness, result.diagnostics,
                             DiagnosticCode::MissingProfile, "没有可用板框");
    if (!result.thickness.usable)
        return failed_result(input_ptr, result.thickness, result.diagnostics,
                             DiagnosticCode::ThicknessInvalid, "板厚策略不可用");
    if (!finite_positive(options.outline_tolerance_mm))
        return failed_result(input_ptr, result.thickness, result.diagnostics,
                             DiagnosticCode::ProfileInvalid,
                             "轮廓弧线容差必须是有限正数");

    result.stats.profile_surfaces = input_ptr->profiles.size();
    result.stats.drill_records = input_ptr->drills.size();
    result.stats.rout_layers = input_ptr->rout_layers.size();
    result.stats.unhandled_rout_features =
        input_ptr->unhandled_rout_features;
    kdb::Region material;
    try {
        for (const auto& profile : input_ptr->profiles) {
            if (check_cancelled(cancelled)) {
                auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                           DiagnosticCode::Cancelled, "板体构建已取消",
                                           BoardBuildStatus::Cancelled);
                value.stats = result.stats;
                value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - started).count();
                return value;
            }
            kdb::Region part = outline_region(profile.outline,
                                              options.outline_tolerance_mm);
            if (profile.polarity == edb::Polarity::Negative)
                material -= part;
            else
                material += part;
        }
        material.merge();
    } catch (const std::exception& ex) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::ProfileInvalid,
                                   std::string("板框布尔失败: ") + ex.what());
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    if (material.empty()) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::BooleanFailed,
                                   "板框正负极性合成后没有材料");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }

    try {
        if (!input_ptr->rout_layers.empty()) {
            // ROUT often repeats drill-defined hole edges as closed tool paths.
            // Classify against a local reference that contains Profile material
            // plus confirmed through cuts, while keeping the actual subtract on
            // the original Profile material below.
            kdb::Region rout_reference_material = material;
            const double raster_tolerance_dbu =
                options.outline_tolerance_mm * edb::kUnitsPerMm;
            kdb::Region reference_cutters;
            for (const edb::Drill& drill : input_ptr->drills) {
                const SpanEvidence span = through_evidence(
                    drill, input_ptr->copper_layers,
                    result.thickness.value_mm);
                if (span.verdict != ThroughVerdict::Through)
                    continue;
                kdb::Region reference_cutter;
                std::string ignored_error;
                if (make_cutter(drill, raster_tolerance_dbu,
                                reference_cutter, ignored_error))
                    reference_cutters += reference_cutter;
            }
            if (!reference_cutters.empty()) {
                reference_cutters.merge();
                rout_reference_material -= reference_cutters;
                rout_reference_material.merge();
            }
            const RoutEvidenceIndex rout_evidence_index(
                rout_reference_material);
            kdb::Region rout_cut_swept;
            for (const auto& rout_layer : input_ptr->rout_layers) {
                if (check_cancelled(cancelled)) {
                    auto value = failed_result(
                        input_ptr, result.thickness, result.diagnostics,
                        DiagnosticCode::Cancelled, "板体构建已取消",
                        BoardBuildStatus::Cancelled);
                    value.stats = result.stats;
                    value.stats.elapsed_ms =
                        std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - started).count();
                    return value;
                }

                kdb::Region layer_cut;
                bool layer_profile_evidence = false;
                for (const auto& feature : rout_layer.features) {
                    if (check_cancelled(cancelled)) {
                        auto value = failed_result(
                            input_ptr, result.thickness, result.diagnostics,
                            DiagnosticCode::Cancelled, "板体构建已取消",
                            BoardBuildStatus::Cancelled);
                        value.stats = result.stats;
                        value.stats.elapsed_ms =
                            std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - started).count();
                        return value;
                    }
                    kdb::Region feature_cutter;
                    std::string error;
                    if (!make_rout_feature_cutter(
                            feature, options.outline_tolerance_mm,
                            feature_cutter, error)) {
                        ++result.stats.unhandled_rout_features;
                        result.diagnostics.push_back(diagnostic(
                            DiagnosticSeverity::Warning,
                            DiagnosticCode::RoutUnhandled, error,
                            feature.source_id));
                        continue;
                    }
                    if (feature.polarity == edb::Polarity::Negative) {
                        ++result.stats.resolved_rout_features;
                        layer_cut -= feature_cutter;
                        continue;
                    }

                    RoutFeatureEvidence evidence;
                    try {
                        evidence = classify_rout_feature(
                            feature_cutter, rout_evidence_index,
                            raster_tolerance_dbu);
                    } catch (const Standard_Failure& failure) {
                        ++result.stats.unhandled_rout_features;
                        const char* message = failure.GetMessageString();
                        result.diagnostics.push_back(diagnostic(
                            DiagnosticSeverity::Warning,
                            DiagnosticCode::RoutUnhandled,
                            std::string("ROUT 局部证据判定失败: ") +
                                (message && *message ? message
                                                     : "OpenCASCADE 异常"),
                            feature.source_id));
                        continue;
                    } catch (const std::exception& ex) {
                        ++result.stats.unhandled_rout_features;
                        result.diagnostics.push_back(diagnostic(
                            DiagnosticSeverity::Warning,
                            DiagnosticCode::RoutUnhandled,
                            std::string("ROUT 局部证据判定失败: ") +
                                ex.what(),
                            feature.source_id));
                        continue;
                    }
                    ++result.stats.resolved_rout_features;
                    if (evidence.profile_evidence) {
                        layer_profile_evidence = true;
                        continue;
                    }
                    if (!evidence.has_material_core)
                        continue;
                    layer_cut += feature_cutter;
                }
                layer_cut.merge();
                if (layer_profile_evidence)
                    ++result.stats.rout_profile_evidence_layers;
                if (rout_layer.polarity == edb::Polarity::Negative)
                    rout_cut_swept -= layer_cut;
                else
                    rout_cut_swept += layer_cut;
            }
            rout_cut_swept.merge();
            if (!rout_cut_swept.empty()) {
                material -= rout_cut_swept;
                material.merge();
                if (material.empty()) {
                    auto value = failed_result(
                        input_ptr, result.thickness, result.diagnostics,
                        DiagnosticCode::BooleanFailed,
                        "ROUT 刀路切削后没有剩余板材");
                    value.stats = result.stats;
                    value.stats.elapsed_ms =
                        std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - started).count();
                    return value;
                }
            }
        }
    } catch (const std::exception& ex) {
        auto value = failed_result(
            input_ptr, result.thickness, result.diagnostics,
            DiagnosticCode::BooleanFailed,
            std::string("ROUT 刀路布尔失败: ") + ex.what());
        value.stats = result.stats;
        value.stats.elapsed_ms =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started).count();
        return value;
    }

    kdb::Region cutters;
    std::vector<AcceptedCutter> accepted_cutters;
    accepted_cutters.reserve(input_ptr->drills.size());
    std::vector<FiniteDepthCutter> finite_depth_cutters;
    finite_depth_cutters.reserve(input_ptr->drills.size());
    std::set<std::tuple<int32_t, int32_t, int64_t, int64_t, int64_t, int,
                        int64_t, int64_t>>
        cutter_keys;
    for (const auto& drill : input_ptr->drills) {
        if (check_cancelled(cancelled)) {
            auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                       DiagnosticCode::Cancelled, "板体构建已取消",
                                       BoardBuildStatus::Cancelled);
            value.stats = result.stats;
            value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started).count();
            return value;
        }
        const SpanEvidence span = through_evidence(
            drill, input_ptr->copper_layers, result.thickness.value_mm);
        if (span.verdict == ThroughVerdict::Unknown ||
            span.verdict == ThroughVerdict::Conflict) {
            ++result.stats.skipped_drills;
            result.diagnostics.push_back(diagnostic(
                DiagnosticSeverity::Warning,
                span.verdict == ThroughVerdict::Conflict
                    ? DiagnosticCode::HoleSpanMismatch
                    : DiagnosticCode::HoleSpanUnknown,
                span.message, drill.header.id));
            continue;
        }

        const double tolerance_dbu =
            options.outline_tolerance_mm * edb::kUnitsPerMm;
        kdb::Region cutter;
        std::string error;
        if (!make_cutter(drill, tolerance_dbu, cutter, error)) {
            ++result.stats.skipped_drills;
            result.diagnostics.push_back(diagnostic(
                DiagnosticSeverity::Warning, DiagnosticCode::HoleInvalid,
                error, drill.header.id));
            continue;
        }

        const int64_t width_or_diameter =
            std::llround((drill.kind == edb::DrillKind::Slot
                              ? drill.slot_width_mm
                              : drill.diameter_mm) / edb::kQ_MM);
        const int64_t height =
            std::llround((drill.kind == edb::DrillKind::Slot
                              ? drill.slot_height_mm
                              : drill.diameter_mm) / edb::kQ_MM);
        const bool finite_depth =
            span.verdict == ThroughVerdict::FiniteDepth;
        const int64_t z_min_key =
            finite_depth
                ? static_cast<int64_t>(
                      std::llround(drill.z_min_mm / 1e-6))
                : std::numeric_limits<int64_t>::lowest();
        const int64_t z_max_key =
            finite_depth
                ? static_cast<int64_t>(
                      std::llround(drill.z_max_mm / 1e-6))
                : std::numeric_limits<int64_t>::lowest();
        const auto key = std::make_tuple(
            drill.location.x(), drill.location.y(), width_or_diameter, height,
            std::llround(drill.rotation_deg * 1e6),
            static_cast<int>(drill.kind), z_min_key, z_max_key);
        if (!cutter_keys.insert(key).second) {
            ++result.stats.duplicate_drills_merged;
            result.diagnostics.push_back(diagnostic(
                DiagnosticSeverity::Info, DiagnosticCode::DuplicateHoleMerged,
                "重复孔槽已合并", drill.header.id));
            continue;
        }
        if (finite_depth) {
            finite_depth_cutters.push_back({
                drill, std::move(cutter), drill.z_min_mm, drill.z_max_mm
            });
        } else {
            cutters += cutter;
            accepted_cutters.push_back({drill, cutter.bbox()});
            if (drill.kind == edb::DrillKind::Slot)
                ++result.stats.resolved_through_slots;
            else
                ++result.stats.resolved_through_holes;
        }
    }

    if (check_cancelled(cancelled)) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::Cancelled, "板体构建已取消",
                                   BoardBuildStatus::Cancelled);
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    if (!cutters.empty()) {
        cutters.merge();
        material -= cutters;
        material.merge();
    }
    if (material.empty()) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::BooleanFailed,
                                   "孔槽切削后没有剩余板材");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    result.stats.source_material_area_mm2 = region_area_mm2(material);

    const kdb::Box board_box = material.bbox();
    if (board_box.empty()) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::ProfileInvalid, "板体边界为空");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    const double center_x =
        (edb::coord_to_mm(board_box.left()) + edb::coord_to_mm(board_box.right())) * 0.5;
    const double center_y =
        (edb::coord_to_mm(board_box.bottom()) + edb::coord_to_mm(board_box.top())) * 0.5;
    const double width_mm =
        edb::coord_to_mm(board_box.right()) - edb::coord_to_mm(board_box.left());
    const double height_mm =
        edb::coord_to_mm(board_box.top()) - edb::coord_to_mm(board_box.bottom());
    if (!finite_positive(width_mm) || !finite_positive(height_mm)) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::ProfileInvalid, "板体 XY 边界无效");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }

    size_t material_islands = 0;
    for (auto it = material.begin(); !it.at_end(); ++it)
        ++material_islands;

    enum class BrepStage {
        Build,
        Validate,
        Mesh,
        Readback,
        Manifold
    };
    BrepStage stage = BrepStage::Build;
    double stage_started_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    bool stage_recorded = false;
    TopoDS_Shape shape;
    FaceKindMap face_kinds;
    BrepMeasurements measurements;
    std::array<RawMeshGroup, 4> raw_groups{};
    std::vector<edb::Drill> resolved_depth_cutters;
    resolved_depth_cutters.reserve(finite_depth_cutters.size());

    const auto elapsed_ms = [&started]() {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
    };
    const auto begin_stage = [&](BrepStage next) {
        stage = next;
        stage_started_ms = elapsed_ms();
        stage_recorded = false;
    };
    const auto record_stage = [&]() {
        if (stage_recorded)
            return;
        const double stage_ms = elapsed_ms() - stage_started_ms;
        switch (stage) {
        case BrepStage::Build:
            result.stats.build_ms = stage_ms;
            break;
        case BrepStage::Validate:
            result.stats.validate_ms = stage_ms;
            break;
        case BrepStage::Mesh:
            result.stats.mesh_ms = stage_ms;
            break;
        case BrepStage::Readback:
            result.stats.readback_ms = stage_ms;
            break;
        case BrepStage::Manifold:
            result.stats.manifold_ms = stage_ms;
            break;
        }
        stage_recorded = true;
    };

    try {
        const ExactHoleMap exact_holes =
            isolated_round_holes(accepted_cutters);
        shape = build_brep_shape(material, result.thickness.value_mm,
                                 exact_holes, face_kinds);

        struct PreparedDepthCutter {
            FiniteDepthCutter cutter;
            std::vector<TopoDS_Shape> tools;
        };
        std::map<DepthGroupKey, std::vector<PreparedDepthCutter>>
            depth_groups;
        for (auto& cutter : finite_depth_cutters) {
            if (check_cancelled(cancelled)) {
                record_stage();
                auto value = failed_result(
                    input_ptr, result.thickness, result.diagnostics,
                    DiagnosticCode::Cancelled, "板体构建已取消",
                    BoardBuildStatus::Cancelled);
                value.stats = result.stats;
                value.stats.elapsed_ms =
                    std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - started).count();
                return value;
            }
            try {
                const DepthGroupKey group_key =
                    depth_group_key(cutter);
                std::vector<TopoDS_Shape> tools =
                    finite_depth_cutter_candidates(
                        cutter, result.thickness.value_mm, board_box);
                PreparedDepthCutter prepared{
                    std::move(cutter), std::move(tools)};
                depth_groups[group_key].push_back(std::move(prepared));
            } catch (const Standard_Failure& failure) {
                ++result.stats.skipped_drills;
                const char* message = failure.GetMessageString();
                result.diagnostics.push_back(diagnostic(
                    DiagnosticSeverity::Warning, DiagnosticCode::HoleInvalid,
                    message && *message ? message
                                        : "有限深度刀具构造失败",
                    cutter.drill.header.id));
            } catch (const std::exception& ex) {
                ++result.stats.skipped_drills;
                result.diagnostics.push_back(diagnostic(
                    DiagnosticSeverity::Warning, DiagnosticCode::HoleInvalid,
                    std::string("有限深度刀具构造失败: ") + ex.what(),
                    cutter.drill.header.id));
            }
        }

        const auto count_resolved = [&](const edb::Drill& drill) {
            resolved_depth_cutters.push_back(drill);
        };

        for (auto& [z_span, group] : depth_groups) {
            (void)z_span;
            if (group.empty())
                continue;
            if (check_cancelled(cancelled)) {
                record_stage();
                auto value = failed_result(
                    input_ptr, result.thickness, result.diagnostics,
                    DiagnosticCode::Cancelled, "板体构建已取消",
                    BoardBuildStatus::Cancelled);
                value.stats = result.stats;
                value.stats.elapsed_ms =
                    std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - started).count();
                return value;
            }

            size_t max_tool_count = 1;
            for (const auto& cutter : group)
                max_tool_count =
                    std::max(max_tool_count, cutter.tools.size());

            std::vector<std::string> group_errors;
            bool group_cut = false;
            for (size_t tool_index = 0;
                 tool_index < max_tool_count && !group_cut; ++tool_index) {
                std::vector<TopoDS_Shape> tools;
                tools.reserve(group.size());
                for (const auto& cutter : group) {
                    const size_t index =
                        std::min(tool_index, cutter.tools.size() - 1);
                    tools.push_back(cutter.tools[index]);
                }
                std::string error;
                if (cut_brep_once(shape, make_compound(tools), face_kinds,
                                  error)) {
                    group_cut = true;
                } else {
                    group_errors.push_back(std::move(error));
                }
            }
            if (group_cut) {
                for (const auto& cutter : group)
                    count_resolved(cutter.cutter.drill);
                continue;
            }

            for (const auto& cutter : group) {
                if (check_cancelled(cancelled)) {
                    record_stage();
                    auto value = failed_result(
                        input_ptr, result.thickness, result.diagnostics,
                        DiagnosticCode::Cancelled, "板体构建已取消",
                        BoardBuildStatus::Cancelled);
                    value.stats = result.stats;
                    value.stats.elapsed_ms =
                        std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - started).count();
                    return value;
                }
                bool single_cut = false;
                std::string single_error;
                for (const TopoDS_Shape& tool : cutter.tools) {
                    if (cut_brep_once(shape, tool, face_kinds,
                                      single_error)) {
                        single_cut = true;
                        break;
                    }
                }
                if (single_cut) {
                    count_resolved(cutter.cutter.drill);
                    continue;
                }
                if (!group_errors.empty()) {
                    single_error =
                        "组合刀组失败: " + group_errors.front() +
                        "；单刀重试: " + single_error;
                }
                ++result.stats.skipped_drills;
                result.diagnostics.push_back(diagnostic(
                    DiagnosticSeverity::Warning,
                    DiagnosticCode::BooleanFailed,
                    "有限深度孔槽布尔失败，已跳过该刀具: " +
                        single_error,
                    cutter.cutter.drill.header.id));
            }
        }

        if (check_cancelled(cancelled)) {
            record_stage();
            auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                       DiagnosticCode::Cancelled, "板体构建已取消",
                                       BoardBuildStatus::Cancelled);
            value.stats = result.stats;
            value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started).count();
            return value;
        }
        record_stage();

        begin_stage(BrepStage::Validate);
        measurements = measure_brep(shape);
        result.stats.brep_wire_count = measurements.wire_count;
        result.stats.brep_shell_count = measurements.shell_count;
        result.stats.brep_face_count = measurements.face_count;
        result.stats.brep_edge_count = measurements.edge_count;
        result.stats.brep_bad_edge_count = measurements.bad_edge_count;
        result.stats.brep_analyzer_skipped = measurements.analyzer_skipped;
        record_stage();
        if (!measurements.valid) {
            throw std::runtime_error(
                measurements.error.empty() ? "BRepCheck_Analyzer 判定板体无效"
                                           : measurements.error);
        }
        if (!measurements.closed) {
            throw std::runtime_error(
                measurements.error.empty() ? "OCCT 实体拓扑不闭合"
                                           : measurements.error);
        }
        if (!std::isfinite(measurements.volume_mm3) ||
            !std::isfinite(measurements.surface_area_mm2) ||
            !(measurements.volume_mm3 > 0.0) ||
            !(measurements.surface_area_mm2 > 0.0)) {
            throw std::runtime_error("BRepGProp 返回的体积或表面积无效");
        }
        if (measurements.solid_count != material_islands)
            throw std::runtime_error("OCCT 实体数量与板材岛数量不一致");
        if (measurements.face_count < material_islands * 2)
            throw std::runtime_error("OCCT 实体缺少顶面、底面或侧壁");

        begin_stage(BrepStage::Mesh);
        IMeshTools_Parameters mesh_parameters;
        mesh_parameters.MeshAlgo = IMeshTools_MeshAlgoType_Delabella;
        mesh_parameters.Deflection = options.outline_tolerance_mm;
        mesh_parameters.Angle = 0.35;
        mesh_parameters.InParallel = Standard_True;
        BRepMesh_IncrementalMesh mesher(shape, mesh_parameters);
        if (!mesher.IsDone()) {
            record_stage();
            throw std::runtime_error("BRepMesh_IncrementalMesh 未完成");
        }
        result.stats.used_delabella_mesh = true;
        if (check_cancelled(cancelled)) {
            record_stage();
            auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                       DiagnosticCode::Cancelled, "板体构建已取消",
                                       BoardBuildStatus::Cancelled);
            value.stats = result.stats;
            value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - started).count();
            return value;
        }
        record_stage();

        begin_stage(BrepStage::Readback);
        for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
            append_face_mesh(TopoDS::Face(face.Current()), face_kinds,
                             result.thickness.value_mm, board_box,
                             center_x, center_y, width_mm, height_mm, raw_groups);
        }
        result.stats.top_triangles = raw_groups[mesh_kind_index(
            MeshGroupKind::TopFace)].triangles;
        result.stats.bottom_triangles = raw_groups[mesh_kind_index(
            MeshGroupKind::BottomFace)].triangles;
        result.stats.wall_triangles =
            raw_groups[mesh_kind_index(MeshGroupKind::OuterWall)].triangles +
            raw_groups[mesh_kind_index(MeshGroupKind::HoleWall)].triangles;
        record_stage();
    } catch (const Standard_Failure& failure) {
        record_stage();
        const char* message = failure.GetMessageString();
        const std::string detail =
            message ? message : "OpenCASCADE 未提供错误详情";
        DiagnosticCode code = DiagnosticCode::BrepBuildFailed;
        std::string prefix = "OCCT B-Rep 构造失败";
        if (stage == BrepStage::Validate) {
            code = DiagnosticCode::BrepInvalid;
            prefix = "OCCT B-Rep 有效性校验失败";
        } else if (stage == BrepStage::Mesh || stage == BrepStage::Readback) {
            code = DiagnosticCode::BrepMeshFailed;
            prefix = "OCCT B-Rep 三角化或网格读回失败";
        }
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   code, prefix + ": " + detail);
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    } catch (const std::exception& ex) {
        record_stage();
        DiagnosticCode code = DiagnosticCode::BrepBuildFailed;
        std::string prefix = "OCCT B-Rep 构造失败";
        if (stage == BrepStage::Validate) {
            code = DiagnosticCode::BrepInvalid;
            prefix = "OCCT B-Rep 有效性校验失败";
        } else if (stage == BrepStage::Mesh || stage == BrepStage::Readback) {
            code = DiagnosticCode::BrepMeshFailed;
            prefix = "OCCT B-Rep 三角化或网格读回失败";
        }
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   code, prefix + ": " + ex.what());
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }

    size_t total_vertices = 0;
    size_t total_indices = 0;
    for (const auto& raw : raw_groups) {
        total_vertices += raw.vertices.size();
        total_indices += raw.indices.size();
    }
    if (total_vertices == 0 || total_indices == 0) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::BrepMeshFailed,
                                   "OCCT 三角化没有生成任何可读面片");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    if (total_vertices > std::numeric_limits<uint32_t>::max()) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::BrepMeshFailed,
                                   "OCCT 网格顶点超过 32 位索引范围");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }

    BoardMesh mesh;
    mesh.origin_mm = {
        static_cast<float>(center_x),
        static_cast<float>(center_y),
        0.0f
    };
    mesh.bounds_mm.minimum = {
        static_cast<float>(edb::coord_to_mm(board_box.left()) - center_x),
        static_cast<float>(edb::coord_to_mm(board_box.bottom()) - center_y),
        static_cast<float>(-result.thickness.value_mm)
    };
    mesh.bounds_mm.maximum = {
        static_cast<float>(edb::coord_to_mm(board_box.right()) - center_x),
        static_cast<float>(edb::coord_to_mm(board_box.top()) - center_y),
        0.0f
    };
    mesh.vertices.reserve(total_vertices);
    mesh.indices.reserve(total_indices);
    append_group(mesh, std::move(raw_groups[mesh_kind_index(
                    MeshGroupKind::TopFace)]),
                 MeshGroupKind::TopFace, "board-top");
    append_group(mesh, std::move(raw_groups[mesh_kind_index(
                    MeshGroupKind::BottomFace)]),
                 MeshGroupKind::BottomFace, "board-bottom");
    append_group(mesh, std::move(raw_groups[mesh_kind_index(
                    MeshGroupKind::OuterWall)]),
                 MeshGroupKind::OuterWall, "board-edge");
    append_group(mesh, std::move(raw_groups[mesh_kind_index(
                    MeshGroupKind::HoleWall)]),
                 MeshGroupKind::HoleWall, "board-hole");
    result.stats.vertices = mesh.vertices.size();
    result.stats.indices = mesh.indices.size();
    result.stats.mesh_groups = mesh.groups.size();

    mesh.material_area_mm2 =
        measurements.volume_mm3 / result.thickness.value_mm;
    mesh.surface_area_mm2 = measurements.surface_area_mm2;
    mesh.volume_mm3 = measurements.volume_mm3;

    std::string manifold_error;
    begin_stage(BrepStage::Manifold);
    mesh.closed_manifold = verify_closed_manifold(mesh, manifold_error);
    record_stage();
    if (!mesh.closed_manifold) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::MeshInvalid, manifold_error);
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }
    if (!mesh.valid()) {
        auto value = failed_result(input_ptr, result.thickness, result.diagnostics,
                                   DiagnosticCode::MeshInvalid,
                                   "板体网格结构校验失败");
        value.stats = result.stats;
        value.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return value;
    }

    for (const edb::Drill& drill : resolved_depth_cutters) {
        switch (drill.kind) {
        case edb::DrillKind::Blind:
            ++result.stats.resolved_blind_holes;
            break;
        case edb::DrillKind::Buried:
            ++result.stats.resolved_buried_holes;
            break;
        case edb::DrillKind::Slot:
            ++result.stats.resolved_finite_depth_slots;
            break;
        default:
            break;
        }
    }

    auto brep_data = std::make_shared<BoardBRepData>();
    brep_data->shape = shape;
    brep_data->valid = measurements.valid;
    brep_data->closed = measurements.closed && mesh.closed_manifold;
    brep_data->volume_mm3 = measurements.volume_mm3;
    brep_data->surface_area_mm2 = measurements.surface_area_mm2;
    brep_data->solid_count = measurements.solid_count;
    brep_data->face_count = measurements.face_count;

    result.stats.degenerate_triangles = mesh.degenerate_triangle_count;
    result.stats.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    result.mesh = std::make_shared<const BoardMesh>(std::move(mesh));
    result.brep = std::make_shared<const BoardBRep>(
        std::shared_ptr<const BoardBRepData>(std::move(brep_data)));
    result.success = true;
    const bool preview =
        result.thickness.preview ||
        !input_ptr->machining_complete ||
        result.stats.skipped_drills != 0 ||
        result.stats.unhandled_rout_features != 0 ||
        input_ptr->step_instance_count != 0;
    result.status = preview ? BoardBuildStatus::Preview : BoardBuildStatus::Ready;
    if (preview)
        result.diagnostics.push_back(diagnostic(
            DiagnosticSeverity::Warning, DiagnosticCode::MachiningIncomplete,
            "板体可显示，但加工或板厚仅达到预览完整性"));
    return result;
}

} // namespace easydrc::board3d

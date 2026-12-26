// ============================================================================
// easydrc/board3d/board.hpp — 2D PCB 数据到 OCCT B-Rep 与显示网格的唯一公共接口
//
// 本模块不依赖 Qt。调用方在短时 ReadView 内完成采集或使用 PcbDocument
// 便捷入口，之后可在线程池中构建。BoardBuildResult::mesh 为不可变共享对象，
// BoardBuildResult::brep 为不可变 OCCT 实体句柄；二者可跨渲染会话并发读取。
// ============================================================================
#ifndef EASYDRC_BOARD3D_BOARD_HPP
#define EASYDRC_BOARD3D_BOARD_HPP

#include "db/document.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace easydrc::board3d {

inline constexpr double kDefaultThicknessMm = 1.6;
inline constexpr double kOutlineToleranceMm = db::kOutlineToleranceMm;

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Bounds3 {
    Vec3 minimum;
    Vec3 maximum;

    bool valid() const noexcept;
};

enum class DiagnosticSeverity {
    Info,
    Warning,
    Error
};

enum class DiagnosticCode {
    InvalidStep,
    MissingProfile,
    ProfileIncomplete,
    ProfileInvalid,
    BooleanFailed,
    ThicknessMissing,
    ThicknessInvalid,
    HoleInvalid,
    HoleSpanUnknown,
    HoleSpanMismatch,
    DuplicateHoleMerged,
    RoutUnhandled,
    StepInstanceUnhandled,
    MachiningIncomplete,
    BrepBuildFailed,
    BrepInvalid,
    BrepMeshFailed,
    MeshInvalid,
    Cancelled
};

const char* diagnostic_code_name(DiagnosticCode code) noexcept;

struct Diagnostic {
    DiagnosticSeverity severity = DiagnosticSeverity::Info;
    DiagnosticCode code = DiagnosticCode::ProfileInvalid;
    std::string message;
    std::optional<db::EntityId> entity_id;
};

enum class ThicknessMode {
    Auto,       // 使用已确认源厚度，否则 1.6 mm 预览
    Override,   // 使用调用方提供的值，作为该模型的确认参数
    Preview     // 始终使用指定的预览值，不回写源 Step
};

enum class ThicknessSource {
    Step,
    UserOverride,
    PreviewDefault
};

struct ThicknessRequest {
    ThicknessMode mode = ThicknessMode::Auto;
    std::optional<double> value_mm;
    double preview_mm = kDefaultThicknessMm;
};

struct ThicknessPlan {
    bool usable = false;
    double value_mm = 0.0;
    ThicknessSource source = ThicknessSource::PreviewDefault;
    bool confirmed = false;
    bool preview = true;
    std::string source_detail;
    std::vector<Diagnostic> diagnostics;
};

struct ProfileRecord {
    db::Outline outline;
    db::Polarity polarity = db::Polarity::Positive;
    db::DrawOrder draw_order = -1;
};

struct CopperLayerRecord {
    db::EntityId layer_id;
    std::string name;
    int row = -1;
};

enum class RoutFeatureKind {
    Line,
    Arc,
    Flash,
    Surface
};

// ReadView 内复制为纯值。线弧和 Flash 的刀径来自 SymbolDefinition，
// Surface 保留不可变 Outline 句柄。EntityId 仅用于诊断和来源追踪。
struct RoutFeatureRecord {
    RoutFeatureKind kind = RoutFeatureKind::Line;
    db::EntityId source_id;
    db::DrawOrder draw_order = -1;
    db::Polarity polarity = db::Polarity::Positive;
    db::SymbolDefinition::Shape flash_shape =
        db::SymbolDefinition::Shape::Outline;
    double width_mm = 0.0;
    double height_mm = 0.0;
    double rotation_deg = 0.0;
    bool mirror = false;
    double scale = 1.0;
    db::Edge line;
    db::Arc arc;
    db::Point flash_location;
    std::vector<db::SymbolDefinition::Exposure> flash_exposures;
    db::Outline surface;
};

struct RoutLayerRecord {
    db::EntityId layer_id;
    std::string name;
    int row = -1;
    db::Polarity polarity = db::Polarity::Positive;
    std::vector<RoutFeatureRecord> features;
};

// ReadView 内只复制值、钻孔记录与不可变 Outline。返回后不借用文档存储。
struct BoardBuildInput {
    bool capture_ok = false;
    std::string document_session;
    db::EntityId step_id;
    std::string step_name;
    db::RevisionId source_revision = 0;
    uint64_t content_fingerprint = 0;
    uint64_t request_generation = 0;

    db::Units units = db::Units::Unknown;
    bool profile_complete = false;
    bool machining_complete = true;
    bool thickness_confirmed = false;
    double thickness_mm = 0.0;
    std::string thickness_source;

    std::vector<ProfileRecord> profiles;
    std::vector<db::Drill> drills;
    std::vector<CopperLayerRecord> copper_layers;
    std::vector<RoutLayerRecord> rout_layers;

    // 仅记录采集阶段真正丢失的 ROUT 引用。图元解释结果在 BuildStats 中报告。
    size_t unhandled_rout_features = 0;
    size_t step_instance_count = 0;
    std::vector<Diagnostic> diagnostics;
};

// PcbDocument 入口在一次内部 ReadView 内采集。ReadView 入口要求调用方持有
// 有效读锁；二者返回后均不再持有文档指针。
BoardBuildInput capture_input(const db::PcbDocument& document,
                              db::EntityId step_id = {});
BoardBuildInput capture_input(const db::ReadView& view,
                              db::EntityId step_id,
                              std::string document_session = {});

ThicknessPlan resolve_thickness(const BoardBuildInput& input,
                                const ThicknessRequest& request = {});

// Reject routing that cannot be accounted for by the exported board profile.
void verify_profile_routing(const BoardBuildInput& input);

enum class MeshGroupKind {
    TopFace,
    BottomFace,
    OuterWall,
    HoleWall
};

// 紧密交错布局，字段顺序即 GPU 顶点布局。board3d 不链接 Qt；
// QQuick3DGeometry 适配层可直接从 vertices.data() 上传，无需再拆分数组。
struct MeshVertex {
    float px = 0.0f;
    float py = 0.0f;
    float pz = 0.0f;
    float nx = 0.0f;
    float ny = 0.0f;
    float nz = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
};

// groups 按材质覆盖全部 indices，且各分组均为连续区间。最多四组：
// 顶面、底面、外壁、孔壁。多个岛合并到外壁组，多个孔合并到孔壁组，
// 避免按孔创建数千次 draw call。
struct MeshGroup {
    MeshGroupKind kind = MeshGroupKind::TopFace;
    std::string id;
    size_t first_vertex = 0;
    size_t vertex_count = 0;
    size_t first_index = 0;
    size_t index_count = 0;
};

struct BoardMesh {
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MeshGroup> groups;
    // 顶点存放相对 origin_mm 的局部 mm 坐标，顶面 z=0、底面 z=-T。
    // origin_mm.xy 为板框中心，z 为 0；渲染相机使用局部 bounds_mm。
    Vec3 origin_mm;
    Bounds3 bounds_mm;
    double material_area_mm2 = 0.0;
    double surface_area_mm2 = 0.0;
    double volume_mm3 = 0.0;
    size_t degenerate_triangle_count = 0;
    bool closed_manifold = false;

    bool valid() const noexcept;
};

using BoardMeshPtr = std::shared_ptr<const BoardMesh>;

// OCCT B-Rep 的不透明、不可变共享句柄。头文件不暴露 TopoDS 或 Qt 类型，
// 因而调用方可以在渲染线程之外持有它，同时 board3d 保持无 Qt 依赖。
// 小图由 BRepCheck_Analyzer 做结构校验；超过 wire 阈值的大图改用逐实体
// Shell Closed/Orientation、边面入射和 BRepGProp 校验，避免大型单面 Analyzer
// 的非线性成本。校验和测量始终作用于 OCCT 实体，不作用于显示三角网格。
struct BoardBRepData;
struct StepExportResult {
    bool success = false;
    std::string error;
    uint64_t byte_count = 0;
};

class BoardBRep final {
public:
    BoardBRep() noexcept = default;
    explicit BoardBRep(std::shared_ptr<const BoardBRepData> data) noexcept
        : data_(std::move(data)) {}

    bool present() const noexcept { return static_cast<bool>(data_); }
    bool valid() const noexcept;
    bool closed() const noexcept;
    double volume_mm3() const noexcept;
    double surface_area_mm2() const noexcept;
    size_t solid_count() const noexcept;
    size_t face_count() const noexcept;

private:
    friend StepExportResult export_step(
        const BoardBRep& brep, const std::filesystem::path& target_path);

    std::shared_ptr<const BoardBRepData> data_;
};

using BoardBRepPtr = std::shared_ptr<const BoardBRep>;

StepExportResult export_step(const BoardBRep& brep,
                             const std::filesystem::path& target_path);

struct BoardBuildOptions {
    ThicknessRequest thickness;
    double outline_tolerance_mm = kOutlineToleranceMm;
};

using CancelCheck = std::function<bool()>;

struct BuildStats {
    size_t profile_surfaces = 0;
    size_t drill_records = 0;
    size_t rout_layers = 0;
    size_t resolved_rout_features = 0;
    size_t unhandled_rout_features = 0;
    size_t rout_profile_evidence_layers = 0;
    size_t resolved_through_holes = 0;
    size_t resolved_through_slots = 0;
    size_t resolved_blind_holes = 0;
    size_t resolved_buried_holes = 0;
    size_t resolved_finite_depth_slots = 0;
    size_t skipped_drills = 0;
    size_t duplicate_drills_merged = 0;
    size_t top_triangles = 0;
    size_t bottom_triangles = 0;
    size_t wall_triangles = 0;
    size_t vertices = 0;
    size_t indices = 0;
    size_t mesh_groups = 0;
    size_t degenerate_triangles = 0;
    // 以下拓扑计数均来自权威 OCCT B-Rep，不来自显示网格。
    size_t brep_wire_count = 0;
    size_t brep_shell_count = 0;
    size_t brep_face_count = 0;
    size_t brep_edge_count = 0;
    size_t brep_bad_edge_count = 0;
    bool brep_analyzer_skipped = false;
    bool used_delabella_mesh = false;
    // KLayout 合并材料区的独立参考面积，不用于替换 OCCT 几何或测量。
    double source_material_area_mm2 = 0.0;
    // 各阶段累计耗时；失败结果会保留失败前已完成的阶段。
    double build_ms = 0.0;
    double validate_ms = 0.0;
    double mesh_ms = 0.0;
    double readback_ms = 0.0;
    double manifold_ms = 0.0;
    double elapsed_ms = 0.0;
};

enum class BoardBuildStatus {
    Ready,
    Preview,
    Failed,
    Cancelled
};

struct BoardBuildResult {
    bool success = false;
    BoardBuildStatus status = BoardBuildStatus::Failed;
    std::shared_ptr<const BoardBuildInput> input;
    ThicknessPlan thickness;
    BoardMeshPtr mesh;
    BoardBRepPtr brep;
    BuildStats stats;
    std::vector<Diagnostic> diagnostics;

    bool reusable() const noexcept {
        return input && input->step_id.valid() && (status == BoardBuildStatus::Ready ||
                                                   status == BoardBuildStatus::Preview);
    }
};

// 同步入口。可在任意非 QML/QObject 工作线程调用；所有输入均为值语义，
// 不访问文档、QML 或渲染对象。取消仅作为协作式检查。
BoardBuildResult build_board(BoardBuildInput input,
                             BoardBuildOptions options = {},
                             CancelCheck cancelled = {});

// 后台任务由控制器使用 QtConcurrent 或受生命周期管理的线程池启动，
// 不在本库内创建 detach 线程。

} // namespace easydrc::board3d

#endif // EASYDRC_BOARD3D_BOARD_HPP

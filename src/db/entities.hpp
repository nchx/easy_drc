// ============================================================================
// easydrc/db/entities.hpp — 类型化实体载荷与公共头（技术方案 §2）
//
// 数据结构沿用老工程 EasyDRC 的 db 实体定义；身份从 128 位 UUID 改为
// 技术方案要求的 64 位 {slot, generation}。EntityHeader 包含 EntityId、类型、
// 所属定义、实体版本、来源引用、关键状态。Feature 增加图层、载荷类型、
// 几何状态与局部包围盒。载荷按类型紧凑存储在各自的对象池中。
// ============================================================================
#ifndef EASYDRC_DB_ENTITIES_HPP
#define EASYDRC_DB_ENTITIES_HPP

#include "identity.hpp"
#include "source.hpp"
#include "outline.hpp"

#include <algorithm>
#include <optional>
#include <array>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace easydrc::db {

// 极性（ODB++ Polarity）
enum class Polarity {
    Positive,
    Negative
};
enum class LayerContext : uint8_t { Unknown, Board, Misc };
enum class LayerType : uint8_t {
    Unknown, Signal, PowerGround, Dielectric, Mixed, SolderMask, SolderPaste,
    SilkScreen, Drill, Rout, Document, Component, Mask, ConductivePaste,
    BoardOutline, Profile, Assembly, Mechanical, ComponentShape, ComponentMark, PinSoldering
};

inline const char* layer_type_name(LayerType type) {
    constexpr const char* names[] = {
        "UNKNOWN", "SIGNAL", "POWER_GROUND", "DIELECTRIC", "MIXED", "SOLDER_MASK",
        "SOLDER_PASTE", "SILK_SCREEN", "DRILL", "ROUT", "DOCUMENT", "COMPONENT", "MASK",
        "CONDUCTIVE_PASTE", "BOARD_OUTLINE", "PROFILE", "ASSEMBLY", "MECHANICAL",
        "COMPONENT_SHAPE", "COMPONENT_MARK", "PIN_SOLDERING"
    };
    const auto index = static_cast<size_t>(type);
    return index < std::size(names) ? names[index] : names[0];
}

enum class Units : uint8_t { Unknown, Millimeters, Inches };
enum class SurfaceRole : uint8_t { Artwork, BoardProfile };
enum class Plating : uint8_t { Unknown, Plated, Unplated };

using LayerId = EntityId;
using DrawOrder = int64_t;

using AttributeValue = std::variant<int64_t, double, bool, std::string>;
struct FeatureAttribute {
    std::string name;
    AttributeValue value;
};
using FeatureAttributes = std::shared_ptr<const std::vector<FeatureAttribute>>;

// 钻孔类型（通孔/盲埋孔/槽——未知不猜）
enum class DrillKind {
    Through,
    Blind,
    Buried,
    Slot,
    Unknown
};

// ── 公共头 ─────────────────────────────────────────────────────────────
struct EntityHeader {
    EntityId id;
    EntityType type = EntityType::Unknown;
    EntityId definition_id;           // 所属定义（StepDefinition 等）
    SourceLocator source;             // 来源引用
};

// Feature 公共扩展头（线/弧/焊盘/面/文本等）
struct FeatureHeader : EntityHeader {
    LayerId layer_id;
    std::string layer; // Source layer name and fallback for standalone objects.
    DrawOrder draw_order = -1;
    FeatureAttributes attributes;
    Polarity polarity = Polarity::Positive;   // 极性
    std::optional<std::string> net;           // 已知网络（可选，未知为 nullopt）
};

// ── LineStroke（起终点、符号/宽度、端帽、极性）───────────────────────
struct LineStroke {
    FeatureHeader header;
    Edge seg;               // 起终点（db unit）
    double width_mm = 0.0;  // 宽度语义（mm；量化见几何层）
    EntityId symbol_id;
};

// ── ArcStroke（起终点、圆心、方向、符号/宽度、端帽）───────────────────
struct ArcStroke {
    FeatureHeader header;
    Arc arc;                    // 精确弧参数（db unit）
    double width_mm = 0.0;
    EntityId symbol_id;
};

// ── Flash（SymbolId、位置、旋转、镜像、缩放）──────────────────────────
struct Flash {
    FeatureHeader header;
    std::string symbol_name;  // SymbolDefinition name（原符号名保留）
    Point location;           // db unit
    double rotation_deg = 0.0;
    bool mirror = false;
    double scale = 1.0; // 缩放/单位转换因子
    EntityId symbol_id;
};

// ── Surface（有序外轮廓/孔洞，线弧段，极性/填充关系）──────────────────
struct Surface {
    FeatureHeader header;
    SurfaceRole role = SurfaceRole::Artwork;
    Outline outline;

    Box bbox() const { return outline ? outline->bbox() : Box{}; }
};

// ── TextGraphic（源文本/字体/笔画、原图元组与变换）────────────────────
struct TextGraphic {
    FeatureHeader header;
    std::string text; // 源文本（无字符串时为空=图形，不反推）
    std::string font;
    double xsize_mm = 0.0;
    double ysize_mm = 0.0;
    double width_factor = 1.0;
    Point location; // db unit
    double rotation_deg = 0.0;
    bool mirror = false;
};

// ── Drill/Slot（物理孔槽，跨层加工实体，不在每层复制）─────────────────
struct Drill {
    EntityHeader header;
    DrillKind kind = DrillKind::Unknown;
    Point location;       // 中心（db unit）
    double diameter_mm = 0.0;       // 成品孔径语义
    double drill_diameter_mm = 0.0; // 钻刀径（与成品径分别存储）
    double slot_width_mm = 0.0;     // 槽宽（Slot 用）
    double slot_height_mm = 0.0;    // 槽长（Slot 用）
    std::string start_layer;        // 起层（跨度，空 = 未确认）
    std::string end_layer;          // 止层
    Plating plating = Plating::Unknown;
    double rotation_deg = 0.0;
    bool span_confirmed = false;
    double z_min_mm = 0.0, z_max_mm = 0.0; // blind/buried: confirmed layer stack
};

// ODB++ PRP — Component Property Record
//   PRP <name> '<string value>' [<numeric parameter> ...]
// name/value/numbers 均保留源拼写；numbers 使用字符串而不是 double，避免
// "6.0" 在显示层被重新序列化成 "6"。同名记录按源顺序逐条保留，不做合并。
struct ComponentProperty {
    std::string name;
    std::string value;
    std::vector<std::string> numbers;
};

// ── Component / Pin（CMP 固定字段、PRP 属性、引脚与网络）───────────────
struct Component {
    EntityHeader header;
    std::string refdes;      // CMP comp_name：位号（仅标签，非身份）
    std::string package_ref; // CMP pkg_ref：eda/data 中的封装引用
    // CMP part_name：器件所引用的 Part 名称/标识符，界面中仅作为“器件名”展示。
    // 它不等于 BOM 料号；BOM 料号来自 PRP PART_NUMBER（part_number）。
    std::string part_name;
    // PRP PART_NUMBER：BOM 分组 / 模型匹配使用的源料号。
    std::string part_number;
    // EasyDRC BOM 内部料号：源料号缺失时用于 BOM 分组和模型匹配。
    std::string bom_internal_part_number;
    // 派生显示字段：优先 PRP FOOTPRINT，缺失时沿用 CMP part_name 作为封装键。
    std::string footprint_name;
    std::string device_name; // PRP DEVICE
    // The previous importer used the CMP part token as the footprint key.
    std::string legacy_footprint_name;
    // CMP mirror 原文（N/M）。mirror 布尔值表示放置面，二者来源不同：
    // 例：ODB++ 底面 components 文件中的 CMP 仍可能写 N。
    std::string mirror_text;
    std::vector<ComponentProperty> properties; // PRP 记录，按文件原始顺序
    bool mirror = false;                       // 面别（mirror=底面）
    Point location;                  // db unit
    double rotation_deg = 0.0;
    LayerId layer_id;
    EntityId footprint_id; // Step-local PKG reference resolved during import
};

// 空值和纯空白使用同一判据；有效值比较保留原字段内容。
inline bool blank_field(const std::string& value) {
    return value.find_first_not_of(" \t\r\n") == std::string::npos;
}
// 源料号（PRP PART_NUMBER）非空时优先使用它，缺失时使用内部料号。
// CMP part_name 只是器件名，不参与 BOM 料号推导。
inline std::string effective_part_number(const Component& component) {
    return blank_field(component.part_number) ? component.bom_internal_part_number : component.part_number;
}

inline bool matches_footprint(const Component& component, const std::string& name) {
    return !blank_field(name) && (name == component.footprint_name || name == component.legacy_footprint_name);
}

struct Pin {
    EntityHeader header;
    EntityId component_id; // 所属 Component
    std::string name;      // 引脚名
    std::string net;       // 网络意图（未知用空 + completeness 表达）
    Point location; // db unit
    bool net_known = false;
    std::optional<uint32_t> package_pin_index; // TOP ordinal, not the pin name
    double rotation_deg = 0;
    bool mirror = false;
};

// ── SpatialConstraint（区域/实体、有效高度、适用对象、关系、来源）──────
struct SpatialConstraint {
    EntityHeader header;
    std::string kind;         // 限高/禁布/保留空间
    Polygon region; // 适用区域（db unit）
    double height_mm = 0.0;   // 有效高度
    std::string applies_to;   // 适用对象描述
    double z_min_mm = 0.0, z_max_mm = 0.0;
    EntityId model_asset_id; // optional STEP reference volume
    std::string provenance;
};

// ── 定义对象（DefinitionStore）────────────────────────────────────────
// ODB++ 板级叠层切片。row 及 Z 方向均按矩阵顺序，从顶层 0 向下递减。
struct LayerStackSlice {
    std::string layer_name;
    LayerType layer_type = LayerType::Unknown;
    int row = -1;
    double thickness_mm = 0.0;
    double top_z_mm = 0.0;    // 仅在 StepDefinition.thickness_confirmed 时有效
    double bottom_z_mm = 0.0; // 缺任一叠层厚度时保持 0，不推算
    bool thickness_confirmed = false;
};

// StepDefinition 表示一个 ODB++ Step 的本地设计/制造单元。
struct StepDefinition {
    EntityHeader header;
    std::string name;                        // step 名（如 pcb）
    Units units = Units::Unknown;
    double thickness_mm = 0.0;               // 板厚（来自有来源的有效厚度，0=未确认）
    bool profile_complete = false;
    bool thickness_confirmed = false;
    std::string thickness_source;
    bool machining_complete = true;
    std::vector<std::string> incomplete_layers;
    std::vector<LayerStackSlice> layer_stack; // 铜/介电层切片；逐层确认状态见切片
    // 层次：父 StepDefinition 通过 header.definition_id 表达（根为空）。
};

// LayerDefinition：源矩阵索引、用途、面别、顺序、复合语义、有效性。
struct LayerDefinition {
    EntityHeader header;
    std::string name;           // 源 layer 名（如 top）
    LayerContext matrix_context = LayerContext::Unknown;
    LayerType matrix_type = LayerType::Unknown;
    Polarity polarity = Polarity::Positive;
    int row = -1;      // 源矩阵 ROW
    bool valid = true; // 有效性
    // 材料合成由几何和规则层解析，此处保留源字段。
};

// SymbolDefinition：ODB++ 符号（规范轮廓；未知符号可诊断但非正式空几何）。
struct SymbolDefinition {
    enum class Shape { Outline, Circle, Rectangle };
    struct Exposure {
        Outline outline;
        Polarity polarity = Polarity::Positive;
    };
    EntityHeader header;
    std::string name;
    Units units = Units::Millimeters;
    std::vector<Exposure> exposures;
    bool decode_ok = true;     // 解码成功；失败保留诊断
    std::string diagnostic;
    Shape shape = Shape::Outline;
    double width_mm = 0, height_mm = 0;

    bool zero_aperture() const { return decode_ok && shape == Shape::Circle && width_mm == 0; }
};

// PIN outlines, like the package body, are expressed in package coordinates.
struct FootprintPin {
    std::string name;
    Point center;
    std::vector<Outline> outlines;
};

struct FootprintDefinition {
    EntityHeader header;
    std::string name;
    std::string units;
    std::vector<EntityId> pads; // Flash 实体（焊盘）
    double pitch_mm = 0;
    Box declared_bounds;
    std::vector<Outline> outlines;
    std::vector<FootprintPin> pins; // source order must be preserved
    bool geometry_complete = true;
};

// 单实例稀疏覆盖：只影响该阵列单元内目标图元的增量（技术方案 §4“仅此实例”）。
struct InstanceEdit {
    EntityId target; // 子 Step 内被覆盖的实体
    int unit_x = 0;  // 阵列单元下标（nx）
    int unit_y = 0;  // 阵列单元下标（ny）
    int32_t dx = 0;  // 平移增量（db unit）
    int32_t dy = 0;
    double width_delta_mm = 0.0; // 线宽增量（0 = 未覆盖）
    EntityType target_type = EntityType::Unknown;
    std::vector<PlacementRef> descendants; // 从本单元到目标所在定义的相对路径

    bool matches(EntityRef ref, int x, int y, const PlacementRef* suffix = nullptr, size_t depth = 0) const {
        return ref.valid() && target_type == ref.type && target == ref.id &&
               unit_x == x && unit_y == y && descendants.size() == depth &&
               (!depth || (suffix && std::equal(descendants.begin(), descendants.end(), suffix)));
    }
};

// ── StepInstance（ODB++ stephdr STEP-REPEAT，技术方案 §2 有序子 Step 实例）──
// 首实例锚点 (X,Y)，随后沿 X 方向 NX 次位移 DX，再沿 Y 方向 NY 次位移 DY；
// ANGLE/MIRROR/FLIP 按纸面矩阵逐级合成。header.definition_id = 父 Step。
struct StepInstance {
    EntityHeader header;
    EntityId step_definition_id; // 被重复的子 StepDefinition
    std::string step_name;       // 源 NAME（诊断用）
    std::string name;            // 实例/阵列名（可空）
    Point origin;      // 首实例锚点（db unit）
    double dx_mm = 0.0;
    double dy_mm = 0.0;
    uint32_t nx = 1;
    uint32_t ny = 1;
    double angle_deg = 0.0;
    bool mirror = false;
    bool flip = false;
    int order = 0; // 父 Step 内的绘制/实例顺序
    // 稀疏覆盖：阵列单元只改目标绑定，不复制整份定义。
    std::vector<InstanceEdit> edits;
};

// ── ModelAsset / ModelBinding（immutable source assets; no serialized OCCT handles）
struct ModelNode {
    std::string path, parent, name;
    std::array<double, 12> local_transform{}; // row-major 3x4, translations in mm
    std::array<double, 4> color{0.72, 0.74, 0.78, 1.0};
    bool leaf = false, valid = false;
};
struct Installation {
    std::array<double, 3> offset_mm{0, 0, 0};
    std::array<double, 3> rotation_deg{0, 0, 0}; // Rz * Ry * Rx
    double manual_scale = 1.0;                   // STEP unit conversion is performed only during import
    bool confirmed = false;
    std::string provenance;
};
struct ModelAsset {
    EntityHeader header;
    Fingerprint content_fingerprint; // 原 STEP 字节指纹
    std::string units;
    int geometric_grade = -1; // G0-G3（-1=未评估）
    bool valid = false;       // OCCT 有效性
    std::string source_path, kernel_version, import_options;
    std::shared_ptr<const std::string> source_bytes; // immutable bytes shared by revisions/history
    bool units_confirmed = false;
    std::string provenance;
    std::vector<ModelNode> nodes;
    std::vector<std::string> diagnostics;
};

enum class BindingScope {
    Occurrence,
    Component,
    Part,
    Footprint,
    Reference,
    PartFootprint
};
// 绑定引用的库物料与校准版本（技术方案 §5.3）。库不可用时保留字段并标
// "库依赖缺失"，不删除绑定；asset_sha256 必须等于该绑定资产的内容指纹。
struct BindingLibrary {
    EntityId part;
    int part_version = 0;
    std::string ipn;
    EntityId calibration;
    int calibration_version = 0;
    std::string asset_sha256;
};
struct ModelBinding {
    EntityHeader header;
    EntityId asset_id;     // ModelAsset
    EntityId component_id; // 器件关联（可为空）
    BindingScope scope = BindingScope::Component;
    OccurrenceRef occurrence;
    std::string match_key;
    Installation installation;
    std::string name;
    bool bottom = false;         // reference structure side (components use source side)
    std::string match_footprint; // PartFootprint only; match_key is the part name (may be empty)
    // 可选溯源：库物料/校准与 BOM 行。旧快照没有这两个字段，行为不变。
    std::optional<BindingLibrary> library;
    std::string bom_row_id, bom_item;
};

// ── NetIntent（网络意图）──────────────────────────────────────────────
struct NetPoint {
    Point location;
    double radius_mm = 0, width_mm = 0, height_mm = 0;
    char side = '\0', endpoint = '\0', exposure = '\0';
    // Byte range in the same decoded file as the parent net declaration.
    int64_t byte_begin = -1, byte_end = -1;
};
enum class NetMemberRole {
    Pin,
    Copper,
    Hole
};
struct NetMember {
    EntityId object_id;
    // 同槽号可跨池出现；网络成员必须携带对象类型才能唯一解析。
    EntityType object_type = EntityType::Unknown;
    NetMemberRole role = NetMemberRole::Copper;
    int64_t subnet = -1;
    bool via = false;
    SourceLocator source;
    bool conflict = false;
};
// Raw NET-record attribute assignment. ODB++ encodes attributes as
// `;name=value,...;ID=...`; names may be numeric ids resolved by the source
// attribute tables, so keep both the parsed pair and the original text.
struct NetAttribute {
    std::string name;
    std::string value;
};
struct NetIntent {
    EntityHeader header;
    std::string net_name; // 已知网络名
    std::vector<NetMember> members;
    bool complete = false; // 完整性：未知归属是显式状态
    int64_t serial_number = -1;
    std::vector<NetPoint> points;
    std::string attribute_text;              // NET 行名称之后的原文（含首个 ';'），用于无损保留
    std::vector<NetAttribute> attributes;    // 解析出的 name/value，按源顺序（包含 ID）
    std::optional<SourceLocator> eda_source; // NET record; header.source can point to the CAD netlist.
};

// 类型化载荷变体（用于 ChangeEntry / 来源账本 / 池内类型擦除）
using EntityPayload = std::variant<
    LineStroke,
    ArcStroke,
    Flash,
    Surface,
    TextGraphic,
    Drill,
    Component,
    Pin,
    SpatialConstraint,
    StepDefinition,
    LayerDefinition,
    SymbolDefinition,
    FootprintDefinition,
    ModelAsset,
    ModelBinding,
    NetIntent,
    StepInstance>;

// 载荷变体下标 → 实体类型（与 variant 顺序一一对应）
inline EntityType payload_type(const EntityPayload& p) {
    switch (p.index()) {
    case 0:
        return EntityType::LineStroke;
    case 1:
        return EntityType::ArcStroke;
    case 2:
        return EntityType::Flash;
    case 3:
        return EntityType::Surface;
    case 4:
        return EntityType::TextGraphic;
    case 5:
        return EntityType::Drill;
    case 6:
        return EntityType::Component;
    case 7:
        return EntityType::Pin;
    case 8:
        return EntityType::SpatialConstraint;
    case 9:
        return EntityType::StepDefinition;
    case 10:
        return EntityType::LayerDefinition;
    case 11:
        return EntityType::SymbolDefinition;
    case 12:
        return EntityType::FootprintDefinition;
    case 13:
        return EntityType::ModelAsset;
    case 14:
        return EntityType::ModelBinding;
    case 15:
        return EntityType::NetIntent;
    case 16:
        return EntityType::StepInstance;
    default:
        return EntityType::Unknown;
    }
}

inline EntityHeader& mutable_header(EntityPayload& p) {
    return std::visit([](auto& v) -> EntityHeader& { return v.header; }, p);
}
inline const EntityHeader& header_of(const EntityPayload& p) {
    return std::visit([](const auto& v) -> const EntityHeader& { return v.header; }, p);
}

// 引用包装的载荷变体（遍历时不复制几何）
using EntityPayloadRef = std::variant<
    std::reference_wrapper<const LineStroke>,
    std::reference_wrapper<const ArcStroke>,
    std::reference_wrapper<const Flash>,
    std::reference_wrapper<const Surface>,
    std::reference_wrapper<const TextGraphic>,
    std::reference_wrapper<const Drill>,
    std::reference_wrapper<const Component>,
    std::reference_wrapper<const Pin>,
    std::reference_wrapper<const SpatialConstraint>,
    std::reference_wrapper<const StepDefinition>,
    std::reference_wrapper<const LayerDefinition>,
    std::reference_wrapper<const SymbolDefinition>,
    std::reference_wrapper<const FootprintDefinition>,
    std::reference_wrapper<const ModelAsset>,
    std::reference_wrapper<const ModelBinding>,
    std::reference_wrapper<const NetIntent>,
    std::reference_wrapper<const StepInstance>>;

template <class Payload>
auto* feature_header(Payload& payload) {
    using Header = std::conditional_t<std::is_const_v<Payload>, const FeatureHeader, FeatureHeader>;
    return std::visit([](auto& value) -> Header* {
        if constexpr (std::is_base_of_v<FeatureHeader, std::decay_t<decltype(value.header)>>)
            return &value.header;
        return nullptr;
    }, payload);
}

} // namespace easydrc::db

#endif // EASYDRC_DB_ENTITIES_HPP

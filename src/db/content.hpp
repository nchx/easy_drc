// ============================================================================
// easydrc/db/content.hpp — 规范化字段编码（技术方案 §4）
//
// 用于命令参数等值比较、空操作判定和内容指纹（保存点）。
// 编码不包含结构体填充、指针、分配器状态或实体版本。
// ============================================================================
#ifndef EASYDRC_DB_CONTENT_HPP
#define EASYDRC_DB_CONTENT_HPP
#include "entities.hpp"
#include <cstring>
#include <type_traits>

namespace easydrc::db {

struct Content {
    std::string bytes;

    template <class... T>
    void fields(const T&... v) {
        (put(v), ...);
    }

    template <class T, std::enable_if_t<std::is_arithmetic_v<T> || std::is_enum_v<T>, int> = 0>
    void put(const T& v) {
        bytes.append(reinterpret_cast<const char*>(&v), sizeof(v));
    }
    void put(const std::string& v) {
        put(uint64_t(v.size()));
        bytes += v;
    }
    template <class T>
    void put(const std::vector<T>& v) {
        put(uint64_t(v.size()));
        for (const auto& x : v)
            put(x);
    }
    template <class T, size_t N>
    void put(const std::array<T, N>& v) {
        for (const auto& x : v)
            put(x);
    }
    template <class T>
    void put(const std::optional<T>& v) {
        put(bool(v));
        if (v)
            put(*v);
    }
    void put(const EntityId& v) {
        put(v.slot);
        put(v.generation);
    }
    void put(const DocSessionId& v) {
        put(v.high);
        put(v.low);
    }
    void put(const SourceLocator& v) {
        fields(v.fingerprint, v.file, v.category, v.ordinal, v.byte_begin, v.byte_end);
    }
    void put(const EntityHeader& v) {
        fields(v.id, v.type, v.definition_id, v.source);
    }
    void put(const FeatureHeader& v) {
        put(static_cast<const EntityHeader&>(v));
        fields(v.layer_id, v.layer, v.draw_order, v.polarity, v.net, v.attributes);
    }
    void put(const FeatureAttribute& v) {
        fields(v.name, uint8_t(v.value.index()));
        std::visit([&](const auto& value) { put(value); }, v.value);
    }
    void put(const FeatureAttributes& v) {
        put(bool(v));
        if (v) put(*v);
    }
    void put(const Point& v) {
        fields(v.x(), v.y());
    }
    void put(const Box& v) {
        fields(v.p1().x(), v.p1().y(), v.p2().x(), v.p2().y());
    }
    void put(const Edge& v) {
        fields(v.p1(), v.p2());
    }
    void put(const Arc& v) {
        fields(v.start, v.end, v.center, v.clockwise);
    }
    void put(const CurveSegment& v) {
        put(uint8_t(v.index()));
        std::visit([&](const auto& segment) { put(segment); }, v);
    }
    void put(const SurfaceIsland& v) { fields(v.outer, v.holes); }
    void put(const Outline& v) {
        put(bool(v));
        if (v)
            put(v->islands());
    }
    void put(const Polygon& v) {
        put(uint64_t(v.hull().size()));
        for (const auto& point : v.hull())
            put(point);
        put(uint64_t(v.holes()));
        for (unsigned int h = 0; h < v.holes(); ++h) {
            uint64_t count = 0;
            for (auto it = v.begin_hole(h); it != v.end_hole(h); ++it)
                ++count;
            put(count);
            for (auto it = v.begin_hole(h); it != v.end_hole(h); ++it)
                put(*it);
        }
    }
    void put(const LineStroke& v) {
        fields(v.header, v.seg, v.width_mm, v.symbol_id);
    }
    void put(const ArcStroke& v) {
        fields(v.header, v.arc, v.width_mm, v.symbol_id);
    }
    void put(const Flash& v) {
        fields(v.header, v.symbol_name, v.location, v.rotation_deg, v.mirror, v.scale, v.symbol_id);
    }
    void put(const Surface& v) {
        fields(v.header, v.role, v.outline);
    }
    void put(const TextGraphic& v) {
        fields(v.header, v.text, v.font, v.xsize_mm, v.ysize_mm, v.width_factor, v.location, v.rotation_deg, v.mirror);
    }
    void put(const Drill& v) {
        fields(v.header, v.kind, v.location, v.diameter_mm, v.drill_diameter_mm, v.slot_width_mm, v.slot_height_mm, v.start_layer, v.end_layer, v.plating, v.rotation_deg, v.span_confirmed, v.z_min_mm, v.z_max_mm);
    }
    void put(const ComponentProperty& v) {
        fields(v.name, v.value, v.numbers);
    }
    void put(const Component& v) {
        fields(v.header, v.refdes, v.package_ref, v.part_name, v.part_number, v.bom_internal_part_number,
               v.footprint_name, v.device_name, v.legacy_footprint_name, v.mirror_text, v.properties, v.mirror,
               v.location, v.rotation_deg, v.layer_id, v.footprint_id);
    }
    void put(const Pin& v) {
        fields(v.header, v.component_id, v.name, v.net, v.location, v.net_known,
               v.package_pin_index, v.rotation_deg, v.mirror);
    }
    void put(const SpatialConstraint& v) {
        fields(v.header, v.kind, v.region, v.height_mm, v.applies_to, v.z_min_mm, v.z_max_mm, v.model_asset_id, v.provenance);
    }
    void put(const LayerStackSlice& v) {
        fields(v.layer_name, v.layer_type, v.row, v.thickness_mm,
               v.top_z_mm, v.bottom_z_mm, v.thickness_confirmed);
    }
    void put(const StepDefinition& v) {
        fields(v.header, v.name, v.units, v.thickness_mm, v.profile_complete,
               v.thickness_confirmed, v.thickness_source, v.machining_complete,
               v.incomplete_layers, v.layer_stack);
    }
    void put(const LayerDefinition& v) {
        fields(v.header, v.name, v.matrix_context, v.matrix_type, v.polarity, v.row, v.valid);
    }
    void put(const SymbolDefinition::Exposure& v) { fields(v.outline, v.polarity); }
    void put(const SymbolDefinition& v) {
        fields(v.header, v.name, v.units, v.exposures, v.decode_ok, v.diagnostic,
               v.shape, v.width_mm, v.height_mm);
    }
    void put(const FootprintPin& v) { fields(v.name, v.center, v.outlines); }
    void put(const FootprintDefinition& v) {
        fields(v.header, v.name, v.units, v.pads, v.pitch_mm, v.declared_bounds,
               v.outlines, v.pins, v.geometry_complete);
    }
    void put(const PlacementRef& v) {
        fields(v.instance, v.ix, v.iy);
    }
    void put(const InstanceEdit& v) {
        fields(v.target, v.unit_x, v.unit_y, v.dx, v.dy, v.width_delta_mm, v.target_type, v.descendants);
    }
    void put(const StepInstance& v) {
        fields(v.header, v.step_definition_id, v.step_name, v.name, v.origin, v.dx_mm, v.dy_mm, v.nx, v.ny, v.angle_deg, v.mirror, v.flip, v.order, v.edits);
    }
    void put(const ModelNode& v) {
        fields(v.path, v.parent, v.name, v.local_transform, v.color, v.leaf, v.valid);
    }
    void put(const ModelAsset& v) {
        fields(v.header, v.content_fingerprint, v.units, v.geometric_grade, v.valid, v.source_path, v.kernel_version, v.import_options, v.units_confirmed, v.provenance, v.nodes, v.diagnostics);
    }
    void put(const Installation& v) {
        fields(v.offset_mm, v.rotation_deg, v.manual_scale, v.confirmed, v.provenance);
    }
    void put(const OccurrenceRef& v) {
        fields(v.root, v.path, v.local.type, v.local.id);
    }
    void put(const ModelBinding& v) {
        fields(v.header, v.asset_id, v.component_id, v.scope, v.occurrence, v.match_key, v.installation, v.name, v.bottom);
        if (v.scope == BindingScope::PartFootprint)
            fields(v.match_footprint);
    }
    void put(const NetMember& v) {
        fields(v.object_id, v.object_type, v.role, v.subnet, v.via, v.source, v.conflict);
    }
    void put(const NetPoint& v) {
        fields(v.location, v.radius_mm, v.width_mm, v.height_mm, v.side, v.endpoint, v.exposure, v.byte_begin, v.byte_end);
    }
    void put(const NetAttribute& v) {
        fields(v.name, v.value);
    }
    void put(const NetIntent& v) {
        fields(v.header, v.net_name, v.members, v.complete, v.serial_number, v.points, v.attribute_text, v.attributes, v.eda_source);
    }
    void put(const EntityPayload& v) {
        put(uint64_t(v.index()));
        std::visit([&](const auto& p) {
            put(p);
        },
                   v);
    }
};

inline std::string content_key(const EntityPayload& payload) {
    Content c;
    c.put(payload);
    return std::move(c.bytes);
}

inline uint64_t content_hash(const EntityPayload& payload) {
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char b : content_key(payload)) {
        hash ^= b;
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace easydrc::db

#endif // EASYDRC_DB_CONTENT_HPP

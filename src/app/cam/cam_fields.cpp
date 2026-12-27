#include "session/project_session.hpp"
#include "canvas.hpp"
#include "cam_geometry.hpp"
#include "db/feature_bounds.hpp"

#include <algorithm>
#include <cmath>

namespace easydrc::app {
namespace {
using db::EntityType;
using db::ChangeEntry;
using Shape = db::SymbolDefinition::Shape;

struct Input {
    const QVariantMap& fields;
    const QVariantMap& original;
    DisplayUnit unit;

    bool changed(const QString& key) const {
        return original.isEmpty() || number(key) != original.value(key).toDouble();
    }
    void polarity(db::FeatureHeader& header) const {
        if (fields.contains("negative"))
            header.polarity = fields.value("negative").toBool() ? db::Polarity::Negative : db::Polarity::Positive;
    }

    double number(const QString& key) const {
        bool ok = false;
        const auto value = fields.value(key).toDouble(&ok);
        if (!ok || !std::isfinite(value)) throw std::invalid_argument("请填写有效的数字。");
        return value;
    }
    db::Coord coord(const QString& key) const {
        const double mm = unit.scaleFromMillimeters(number(key));
        if (!db::coord_quantizable(mm)) throw std::out_of_range("坐标超出范围。");
        return db::round_mm_to_coord(mm);
    }
    double size(const QString& key) const {
        const auto value = coord(key);
        if (value <= 0) throw std::invalid_argument("尺寸必须为正，且不能小于数据库网格。");
        return db::coord_to_mm(value);
    }
    db::Point position() const { return {coord("x"), coord("y")}; }
    db::Point end() const { return {coord("x2"), coord("y2")}; }
};

// Reuse identical apertures, never resize a definition shared by other pads.
const db::SymbolDefinition& setAperture(const db::ReadView& view, db::Flash& pad, Shape shape,
                                        double w, double h, std::vector<ChangeEntry>& changes) {
    pad.scale = 1;
    if (auto ids = view.by_type(EntityType::SymbolDefinition)) {
        for (auto id : *ids) {
            const auto* s = view.find<db::SymbolDefinition>(id);
            if (s && s->decode_ok && s->shape == shape && s->width_mm == w && s->height_mm == h) {
                pad.symbol_id = id;
                pad.symbol_name = s->name;
                return *s;
            }
        }
    }
    db::SymbolDefinition symbol;
    symbol.header.id = view.store().pool(EntityType::SymbolDefinition).next_id();
    symbol.shape = shape;
    symbol.width_mm = w;
    symbol.height_mm = h;
    symbol.name = "cam_" + symbol.header.id.to_string();
    pad.symbol_id = symbol.header.id;
    pad.symbol_name = symbol.name;
    changes.push_back({ChangeEntry::Op::Insert, symbol.header.id, EntityType::SymbolDefinition, {}, symbol});
    return std::get<db::SymbolDefinition>(*changes.back().after);
}

// Several selected features can belong to the same net. Rewrite it once.
void deleteSelection(const db::ReadView& view, const view::LayerInput& picked, std::vector<ChangeEntry>& changes) {
    std::set<db::EntityId> nets;
    for (const auto& [ref, overlay] : picked.objects) {
        for (auto net : view.nets_for_object(ref)) nets.insert(net.id);
        changes.push_back({ChangeEntry::Op::Delete, ref.id, ref.type});
    }
    for (auto id : nets) {
        auto value = *view.find<db::NetIntent>(id);
        auto& members = value.members;
        members.erase(std::remove_if(members.begin(), members.end(), [&](const db::NetMember& member) {
            auto type = member.object_type;
            if (type == EntityType::Unknown) {
                const auto found = view.store().find_any(member.object_id);
                if (!found) return false;
                type = found->first;
            }
            return picked.objects.count({type, member.object_id}) != 0;
        }), members.end());
        value.complete = false;
        changes.push_back({ChangeEntry::Op::Modify, id, EntityType::NetIntent, {}, std::move(value)});
    }
}

void modifyBatch(const db::ReadView& view, const view::LayerInput& picked, const Input& input,
                 std::vector<ChangeEntry>& changes) {
    const db::Point delta(input.coord("dx"), input.coord("dy"));
    const bool resize = !input.fields.value("width").toString().trimmed().isEmpty();
    if (resize && !input.original.contains("width"))
        throw std::invalid_argument("仅圆形光圈的走线支持批量修改线宽。");
    const auto width = resize ? input.size("width") : 0.;
    for (const auto& [ref, overlay] : picked.objects) {
        auto value = view.store().copy_payload(ref.id, ref.type);
        if (!value || db::header_of(*value).definition_id != picked.root)
            throw std::invalid_argument("图形已改变，请重新选择。");
        input.polarity(*db::feature_header(*value));
        if (resize) {
            auto setWidth = [width](auto& item) {
                item.width_mm = width;
                item.symbol_id = {};
            };
            if (auto* line = std::get_if<db::LineStroke>(&*value)) setWidth(*line);
            if (auto* arc = std::get_if<db::ArcStroke>(&*value)) setWidth(*arc);
        }
        cam::translate(*value, {}, delta, view.store());
        if (!cam::validBounds(db::payload_bbox(*value, view.store()))) throw std::out_of_range("图形超出范围。");
        changes.push_back({ChangeEntry::Op::Modify, ref.id, ref.type, {}, std::move(value)});
    }
}

db::EntityPayload newFeature(const QString& kind) {
    if (kind == "line") return db::LineStroke{};
    if (kind == "arc" || kind == "arc3" || kind == "centerArc") return db::ArcStroke{};
    if (kind == "circle" || kind == "pad") return db::Flash{};
    if (kind == "rect" || kind == "contour") return db::Surface{};
    throw std::invalid_argument("未知图形类型。");
}

void updateArc(db::Arc& arc, const QString& kind, const Input& input) {
    const auto& fields = input.fields;
    if (kind == "centerArc" || kind == "arc3") {
        const auto first = cam::inputPoint(fields, "first");
        const auto via = cam::inputPoint(fields, "via");
        const auto end = cam::inputPoint(fields, "end");
        arc = kind == "arc3" ? cam::threePoints(first, via, end)
                             : cam::centered(first, via, end, fields.value("clockwise").toBool());
        return;
    }
    const auto center = input.position();
    const bool polar = input.changed("radius") || input.changed("start") || input.changed("sweep");
    if (!input.original.isEmpty() && (input.changed("x1") || input.changed("y1") ||
                                      input.changed("x2") || input.changed("y2"))) {
        if (polar) throw std::invalid_argument("端点坐标与半径、角度请分开修改。");
        arc = {{input.coord("x1"), input.coord("y1")}, input.end(), center, arc.clockwise};
        if (!cam::validArc(arc)) throw std::invalid_argument("起点和终点须在以当前圆心为中心的同一圆上。");
        return;
    }
    if (!polar) {
        // A center-only edit is an exact translation. Reconstructing from angles can move an end by a DBU.
        cam::moveCenter(arc, center);
        return;
    }
    const double radius = input.unit.toDbu(input.number("radius"));
    const double start = std::remainder(input.number("start"), 360.);
    const double sweep = input.number("sweep");
    if (radius < 1 || radius > db::kCoordMax || !sweep || std::abs(sweep) > 360)
        throw std::invalid_argument("请检查半径，扫角须在 ±360° 内且不为零。");
    auto at = [&](double degrees) {
        const auto angle = degrees * db::kPi / 180;
        return db::Point(db::rounded_coord(center.x() + radius * std::cos(angle)),
                         db::rounded_coord(center.y() + radius * std::sin(angle)));
    };
    const auto a = at(start), b = std::abs(sweep) == 360 ? a : at(start + sweep);
    if (a == b && std::abs(sweep) < 360) throw std::invalid_argument("圆弧端点在当前网格上重合。");
    arc = {a, b, center, sweep < 0};
    if (!cam::validArc(arc)) throw std::out_of_range("圆弧超出坐标范围。");
}
} // namespace

QString ProjectSession::prepareCamChanges(const QString& action, const QVariantMap& fields,
                                          std::vector<ChangeEntry>& changes) const try {
    const bool adding = action == "add";
    if (!adding && action != "modify" && action != "delete") return "未知编辑操作。";
    const auto original = adding ? QVariantMap{} : camSelection();
    if (original.contains("error")) return original.value("error").toString();
    if (!adding && (original.value("target") != fields.value("target") || original.value("kind") != fields.value("kind")))
        return "选择已改变，请重新选择图形。";
    const auto snapshot = view();
    if (snapshot.revision() != revision_) return "工程已改变，请重试。";
    const Input input{fields, original, displayUnit()};
    if (action == "delete") {
        deleteSelection(snapshot, *picked_, changes);
        return {};
    }
    if (!adding && pickedCount() > 1) {
        modifyBatch(snapshot, *picked_, input, changes);
        return {};
    }

    const auto kind = fields.value("kind").toString();
    db::EntityPayload value;
    if (adding) {
        const auto layerId = snapshot.layer_id(activeLayer_.toStdString());
        if (!editableLayer(snapshot.find<db::LayerDefinition>(layerId)))
            return "请选择铜、阻焊、锡膏或丝印图层。";
        if (!layers_.editable(layers_.rowOf(activeLayer_))) return "请先在图层面板中显示目标图层。";
        value = newFeature(kind);
        auto* h = db::feature_header(value);
        h->id = snapshot.store().pool(db::payload_type(value)).next_id();
        h->definition_id = step_;
        h->layer_id = layerId;
        h->layer = activeLayer_.toStdString();
    } else {
        // Start from the stored feature, since the overlay omits source data and forces positive polarity.
        const auto ref = picked_->objects.begin()->first;
        auto stored = snapshot.store().copy_payload(ref.id, ref.type);
        if (!stored || db::header_of(*stored).definition_id != step_) return "请重新选择当前 Step 的图形。";
        value = std::move(*stored);
    }
    auto* h = db::feature_header(value);
    input.polarity(*h);
    const db::EntityRef ref{db::payload_type(value), h->id};
    db::Box box;
    auto stroke = [&](auto& item) {
        if ((adding || original.contains("width")) && input.changed("width")) {
            item.width_mm = input.size("width");
            item.symbol_id = {};
        }
    };
    if (auto* line = std::get_if<db::LineStroke>(&value)) {
        line->seg = db::Edge(input.position(), input.end());
        if (line->seg.p1() == line->seg.p2()) return "直线起终点不能重合。";
        stroke(*line);
    } else if (auto* arc = std::get_if<db::ArcStroke>(&value)) {
        stroke(*arc);
        updateArc(arc->arc, kind, input);
    } else if (auto* pad = std::get_if<db::Flash>(&value)) {
        pad->location = input.position();
        pad->rotation_deg = input.number("rotation");
        if (input.changed("rotation")) pad->rotation_deg = std::fmod(pad->rotation_deg, 360.);
        if (kind == "custom") {
            pad->scale = input.number("scale");
            if (!(pad->scale > 0)) return "缩放比例必须大于零。";
        } else if (input.changed("width") || (kind == "pad" && input.changed("height"))) {
            const auto w = input.size("width");
            const auto circle = kind == "circle";
            const auto& aperture = setAperture(snapshot, *pad, circle ? Shape::Circle : Shape::Rectangle,
                                               w, circle ? w : input.size("height"), changes);
            box = db::flash_bounds(*pad, &aperture);
        }
    } else if (auto* surface = std::get_if<db::Surface>(&value)) {
        if (kind == "contour") {
            surface->outline = cam::contour(fields);
        } else if (kind == "surface") {
            cam::translate(value, {}, {input.coord("dx"), input.coord("dy")}, snapshot.store());
        } else {
            box = db::Box(input.position(), input.end());
            if (box.left() == box.right() || box.bottom() == box.top()) return "矩形的宽和高必须大于零。";
            if (adding || box != surface->bbox())
                surface->outline = db::OutlineBlock::from_polygon(db::Polygon(box));
        }
    }
    if (box.empty()) box = db::payload_bbox(value, snapshot.store());
    if (!cam::validBounds(box))
        return "图形为空或超出坐标范围。";
    changes.push_back({adding ? ChangeEntry::Op::Insert : ChangeEntry::Op::Modify,
                       ref.id, ref.type, {}, std::move(value)});
    return {};
} catch (const std::exception& error) {
    return QString::fromUtf8(error.what());
}
} // namespace easydrc::app

#include "session/project_session.hpp"
#include "cam_geometry.hpp"
#include "canvas.hpp"
#include <algorithm>

namespace easydrc::app {
namespace {
struct Transform {
    db::Point base, target;
    double degrees;
    bool reflect;
    const double cosine = std::cos(degrees * db::kPi / 180);
    const double sine = std::sin(degrees * db::kPi / 180);

    db::Point operator()(db::Point p) const {
        const double x = double(p.x()) - base.x();
        const double y = (double(p.y()) - base.y()) * (reflect ? -1 : 1);
        const double px = target.x() + x * cosine - y * sine;
        const double py = target.y() + x * sine + y * cosine;
        if (px < db::kCoordMin || px > db::kCoordMax || py < db::kCoordMin || py > db::kCoordMax)
            throw std::out_of_range("变换后坐标超出范围。");
        return {db::rounded_coord(px), db::rounded_coord(py)};
    }
    void edge(db::Edge& e) const {
        const db::Edge result((*this)(e.p1()), (*this)(e.p2()));
        if (result.p1() == result.p2() && e.p1() != e.p2())
            throw std::invalid_argument("变换后线段端点在当前网格上重合。");
        e = result;
    }
    void arc(db::Arc& a) const {
        const bool full = a.start == a.end;
        a = {(*this)(a.start), (*this)(a.end), (*this)(a.center), a.clockwise != reflect};
        if ((degrees || reflect) && ((!full && a.start == a.end) || !cam::validArc(a)))
            throw std::invalid_argument("此角度无法在当前网格下保持圆弧精度。");
    }
    void ring(db::Contour& contour) const {
        for (auto& segment : contour) {
            if (auto* e = std::get_if<db::Edge>(&segment)) edge(*e);
            else arc(std::get<db::Arc>(segment));
        }
    }
    void apply(db::EntityPayload& value, const db::Store& store) const {
        auto checkBrush = [&](db::EntityId id) {
            if (!reflect && !degrees) return;
            const auto* s = store.find<db::SymbolDefinition>(id);
            if (s && s->shape != db::SymbolDefinition::Shape::Circle)
                throw std::invalid_argument("非圆形光圈的走线暂不支持旋转或镜像。");
        };
        if (auto* line = std::get_if<db::LineStroke>(&value)) {
            checkBrush(line->symbol_id);
            edge(line->seg);
        } else if (auto* a = std::get_if<db::ArcStroke>(&value)) {
            checkBrush(a->symbol_id);
            arc(a->arc);
        } else if (auto* pad = std::get_if<db::Flash>(&value)) {
            pad->location = (*this)(pad->location);
            pad->mirror ^= reflect;
            pad->rotation_deg += pad->mirror ? -degrees : degrees;
        } else if (auto* surface = std::get_if<db::Surface>(&value)) {
            auto islands = surface->outline->islands();
            for (auto& island : islands) {
                ring(island.outer);
                for (auto& hole : island.holes) ring(hole);
            }
            surface->outline = std::make_shared<db::OutlineBlock>(std::move(islands));
        }
    }
};
} // namespace

void cam::moveCenter(db::Arc& arc, db::Point center) {
    if (center != arc.center) Transform{arc.center, center, 0, false}.arc(arc);
}

void cam::translate(db::EntityPayload& value, db::Point base, db::Point target, const db::Store& store) {
    if (base != target) Transform{base, target, 0, false}.apply(value, store);
}

QString ProjectSession::camTransform(const QString& action, QPointF base, QPointF target, double degrees) try {
    if (const auto error = camEditError(); !error.isEmpty()) return error;
    const auto selection = camSelection();
    if (selection.contains("error")) return selection.value("error").toString();
    const bool copy = action == "copy", translate = action == "move" || copy;
    const bool mirror = action == "mirrorX" || action == "mirrorY";
    if (!translate && !mirror && action != "rotate") return "未知变换。";
    if (!std::isfinite(degrees)) return "旋转角度无效。";
    Transform transform{cam::grid(base), cam::grid(translate ? target : base),
                        action == "rotate" ? std::fmod(degrees, 360.) : action == "mirrorY" ? 180. : 0., mirror};
    if (translate && transform.base == transform.target) return "请选择不同的目标点。";
    std::vector<db::ChangeEntry> changes;
    changes.reserve(picked_->objects.size());
    {
        const auto snapshot = view();
        if (snapshot.revision() != revision_) return "工程已改变，请重试。";
        std::map<db::EntityType, size_t> inserted;
        for (const auto& [ref, overlay] : picked_->objects) {
            auto value = snapshot.store().copy_payload(ref.id, ref.type);
            if (!value) return "图形已改变，请重新选择。";
            auto* h = db::feature_header(*value);
            if (!h || h->definition_id != step_) return "请选择当前 Step 的图形。";
            transform.apply(*value, snapshot.store());
            if (!cam::validBounds(db::payload_bbox(*value, snapshot.store()))) return "图形超出范围。";
            if (copy) {
                // Append slots per pool. The transaction checks the base revision
                // and stages inserts in ascending typed ID order.
                const auto slot = snapshot.store().pool(ref.type).slot_count() + inserted[ref.type]++;
                if (slot > UINT32_MAX) return "图形数量超出容量。";
                h->id = {uint32_t(slot), 1};
                h->source = {};
                h->net.reset();
            }
            changes.push_back({copy ? db::ChangeEntry::Op::Insert : db::ChangeEntry::Op::Modify,
                               h->id, ref.type, {}, std::move(value)});
        }
        if (copy) {
            std::stable_sort(changes.begin(), changes.end(), [](const auto& a, const auto& b) {
                return db::feature_header(*a.after)->draw_order < db::feature_header(*b.after)->draw_order;
            });
            for (auto& change : changes) db::feature_header(*change.after)->draw_order = -1;
        }
    }
    return commitCamChanges(std::move(changes), true);
} catch (const std::exception& e) {
    return QString::fromUtf8(e.what());
}
} // namespace easydrc::app

#pragma once

#include "db/feature_bounds.hpp"
#include <QPointF>
#include <QVariantMap>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace easydrc::app::cam {

inline db::Point grid(QPointF point) {
    if (!db::coord_quantizable(point.x()) || !db::coord_quantizable(point.y()))
        throw std::out_of_range("坐标超出数据库范围。");
    return {db::round_mm_to_coord(point.x()), db::round_mm_to_coord(point.y())};
}
inline QPointF world(db::Point p) { return {db::coord_to_mm(p.x()), db::coord_to_mm(p.y())}; }

inline bool validArc(const db::Arc& arc) {
    // The two ends and center are independently rounded to the 2 nm grid.
    const double r = arc.radius();
    const double end = std::hypot(double(arc.end.x()) - arc.center.x(), double(arc.end.y()) - arc.center.y());
    return r > 0 && r <= db::kCoordMax && end > 0 && std::abs(r - end) <= 2;
}

// Work relative to the start to avoid cancellation far from the origin.
inline db::Arc threePoints(db::Point a, db::Point via, db::Point b) {
    const double ux = double(via.x()) - a.x(), uy = double(via.y()) - a.y();
    const double vx = double(b.x()) - a.x(), vy = double(b.y()) - a.y();
    const double cross = ux * vy - uy * vx;
    if (cross == 0) throw std::invalid_argument("圆弧需要三个不同且不共线的点。");
    const double u2 = ux * ux + uy * uy, v2 = vx * vx + vy * vy;
    const double x = a.x() + (u2 * vy - v2 * uy) / (2 * cross);
    const double y = a.y() + (v2 * ux - u2 * vx) / (2 * cross);
    if (x < db::kCoordMin || x > db::kCoordMax || y < db::kCoordMin || y > db::kCoordMax)
        throw std::out_of_range("圆心超出范围，请调整弧上点。");
    db::Arc arc{a, b, {db::rounded_coord(x), db::rounded_coord(y)}, cross < 0};
    if (!validArc(arc))
        throw std::invalid_argument("无法在当前网格上构造该圆弧。");
    return arc;
}

inline db::Arc centered(db::Point center, db::Point start, db::Point direction, bool clockwise) {
    if (center == start || center == direction) throw std::invalid_argument("圆心不能与取点重合。");
    db::Arc arc{start, start, center, clockwise};
    const auto angle = std::atan2(double(direction.y()) - center.y(), double(direction.x()) - center.x());
    const auto r = arc.radius();
    if (r > db::kCoordMax) throw std::out_of_range("圆弧半径超出范围。");
    arc.end = {db::rounded_coord(center.x() + r * std::cos(angle)),
               db::rounded_coord(center.y() + r * std::sin(angle))};
    if (!validArc(arc))
        throw std::out_of_range("圆弧超出范围。");
    return arc;
}

inline bool validBounds(const db::Box& box) {
    return !box.empty() && box.left() > db::kCoordMin && box.bottom() > db::kCoordMin &&
           box.right() < db::kCoordMax && box.top() < db::kCoordMax &&
           int64_t(box.right()) - box.left() <= db::kCoordMax && int64_t(box.top()) - box.bottom() <= db::kCoordMax;
}

inline db::Point inputPoint(const QVariantMap& values, const QString& key) {
    const auto value = values.value(key);
    if (!value.canConvert<QPointF>()) throw std::invalid_argument("缺少取点坐标。");
    return grid(value.toPointF());
}

// Validation uses sampled chords only. The stored contour keeps its exact arcs.
inline db::Outline contour(const QVariantMap& fields) {
    const auto start = inputPoint(fields, "first");
    auto tail = start;
    db::SurfaceIsland island;
    std::vector<db::Edge> edges;
    for (const auto& item : fields.value("segments").toList()) {
        const auto part = item.toMap();
        const auto end = inputPoint(part, "end");
        if (tail == end) throw std::invalid_argument("请移除重复的轮廓点。");
        if (part.contains("via")) {
            const auto arc = threePoints(tail, inputPoint(part, "via"), end);
            island.outer.emplace_back(arc);
            auto points = db::tessellate_arc(arc, db::kOutlineToleranceMm);
            for (size_t i = 1; i < points.size(); ++i)
                if (points[i-1] != points[i]) edges.emplace_back(points[i-1], points[i]);
        } else {
            edges.emplace_back(tail, end);
            island.outer.emplace_back(edges.back());
        }
        tail = end;
    }
    if (tail != start) {
        edges.emplace_back(tail, start);
        island.outer.emplace_back(edges.back());
    }
    if (edges.size() < 3) throw std::invalid_argument("请继续绘制轮廓。");
    double area = 0;
    for (size_t i = 0; i < edges.size(); ++i) {
        const auto a = edges[i].p1(), b = edges[i].p2();
        area += (double(a.x()) - start.x()) * (double(b.y()) - start.y()) -
                (double(a.y()) - start.y()) * (double(b.x()) - start.x());
        for (size_t j = i + 2; j < edges.size(); ++j) {
            if (i == 0 && j == edges.size() - 1) continue;
            if (edges[i].intersect(edges[j])) throw std::invalid_argument("轮廓有自交，请回退后重新取点。");
        }
    }
    if (!area) throw std::invalid_argument("轮廓面积不能为零。");
    return std::make_shared<db::OutlineBlock>(std::vector<db::SurfaceIsland>{std::move(island)});
}

// Property edits and canvas moves share the same DBU transform, including holes and arcs.
void moveCenter(db::Arc& arc, db::Point center);
void translate(db::EntityPayload& value, db::Point base, db::Point target, const db::Store& store);
} // namespace easydrc::app::cam

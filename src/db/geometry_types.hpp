// ============================================================================
// easydrc/db/geometry_types.hpp — 几何类型别名
//
// Point/Box/Edge/Polygon 直接使用 KLayout db 模块，不在本仓库重复定义。
// 仅补充 KLayout 未提供的精确圆弧参数 Arc，供 ODB++ 编辑/写出保留原始方向。
// ============================================================================
#ifndef EASYDRC_DB_GEOMETRY_TYPES_HPP
#define EASYDRC_DB_GEOMETRY_TYPES_HPP

#include "units.hpp"

#include <dbBox.h>
#include <dbEdge.h>
#include <dbPoint.h>
#include <dbPolygon.h>
#include <dbVector.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace easydrc::db {

using Point = ::db::Point;
using Box = ::db::Box;
using Edge = ::db::Edge;
using Vector = ::db::Vector;
using Polygon = ::db::Polygon;
inline constexpr double kPi = 3.14159265358979323846;

inline Coord rounded_coord(double value) {
    if (std::isnan(value)) return 0;
    return static_cast<Coord>(std::clamp(std::round(value), double(kCoordMin), double(kCoordMax)));
}

// Coincident endpoints express a full turn in ODB++.
struct Arc {
    Point start;
    Point end;
    Point center;
    bool clockwise = false;

    double radius() const {
        return std::hypot(double(start.x()) - center.x(), double(start.y()) - center.y());
    }
    std::pair<double, double> angles() const {
        const double first = std::atan2(double(start.y()) - center.y(), double(start.x()) - center.x());
        double sweep = std::atan2(double(end.y()) - center.y(), double(end.x()) - center.x()) - first;
        if (clockwise && sweep >= 0) sweep -= 2 * kPi;
        if (!clockwise && sweep <= 0) sweep += 2 * kPi;
        return {first, sweep};
    }

    Box bbox() const {
        Box box(start, end);
        const auto [first, sweep] = angles();
        const auto r = radius();
        for (int i = 0; i < 4; ++i) {
            const double a = i * kPi / 2;
            const double delta = std::fmod(2 * kPi + (clockwise ? first - a : a - first), 2 * kPi);
            if (delta > std::abs(sweep))
                continue;
            constexpr int xs[] = {1, 0, -1, 0};
            constexpr int ys[] = {0, 1, 0, -1};
            const double x = center.x() + r * xs[i], y = center.y() + r * ys[i];
            box += Box(rounded_coord(std::floor(x)), rounded_coord(std::floor(y)),
                       rounded_coord(std::ceil(x)), rounded_coord(std::ceil(y)));
        }
        return box;
    }
};

} // namespace easydrc::db

#endif // EASYDRC_DB_GEOMETRY_TYPES_HPP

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

#include <cmath>

namespace easydrc::db {

using Point = ::db::Point;
using Box = ::db::Box;
using Edge = ::db::Edge;
using Vector = ::db::Vector;
using Polygon = ::db::Polygon;

// ODB++ 圆弧的精确参数；KLayout db 没有精确弧类型，Surface 离散为 Polygon。
struct Arc {
    Point start;
    Point end;
    Point center;
    bool clockwise = false;

    Area radius2() const {
        const Area dx = static_cast<Area>(center.x()) - start.x();
        const Area dy = static_cast<Area>(center.y()) - start.y();
        return dx * dx + dy * dy;
    }

    Box bbox() const {
        Box box(start, end);
        const auto radius = static_cast<Coord>(std::sqrt(static_cast<double>(radius2())) + 1.0);
        return box.enlarged(Vector(radius, radius));
    }
};

} // namespace easydrc::db

#endif // EASYDRC_DB_GEOMETRY_TYPES_HPP

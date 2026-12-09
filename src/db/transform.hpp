// ============================================================================
// easydrc/db/transform.hpp — Step 实例变换（技术方案 §2/§4）
//
// 定义局部坐标 → 父 Step 坐标 → 板坐标。实例序列沿命中路径从叶到根合成：
// 稀疏覆盖平移 → 镜像/翻转 → 旋转 → 平移 + 阵列下标位移。
// 坐标使用 KLayout db::Point/db::Coord。
// ============================================================================
#ifndef EASYDRC_DB_TRANSFORM_HPP
#define EASYDRC_DB_TRANSFORM_HPP

#include "document.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

namespace easydrc::db {

inline constexpr double kPi = 3.14159265358979323846;

inline Point transform_local_to_parent(const StepInstance& instance,
                                       const Point& local,
                                       int ix = 0,
                                       int iy = 0,
                                       EntityId target = {}) {
    double x = static_cast<double>(local.x());
    double y = static_cast<double>(local.y());
    // 该单元上的稀疏覆盖（平移/线宽）先于实例变换应用于局部坐标。
    for (const auto& edit : instance.edits) {
        if (edit.unit_x != ix || edit.unit_y != iy)
            continue;
        if (target.valid() && edit.target != target)
            continue;
        x += edit.dx;
        y += edit.dy;
    }
    if (instance.mirror)
        x = -x; // 以 Y 轴镜像
    if (instance.flip)
        y = -y; // 反面翻转
    const double radians = instance.angle_deg * kPi / 180.0;
    if (radians != 0.0) {
        const double c = std::cos(radians), s = std::sin(radians);
        const double rx = x * c - y * s;
        const double ry = x * s + y * c;
        x = rx;
        y = ry;
    }
    const double dx = static_cast<double>(ix) * instance.dx_mm * kUnitsPerMm;
    const double dy = static_cast<double>(iy) * instance.dy_mm * kUnitsPerMm;
    const double px = x + static_cast<double>(instance.origin.x()) + dx;
    const double py = y + static_cast<double>(instance.origin.y()) + dy;
    return Point(static_cast<Coord>(std::llround(px)), static_cast<Coord>(std::llround(py)));
}

// 命中路径中的一级实例与阵列下标（根 → 叶顺序）。
struct PlacementRef {
    EntityId instance;
    int ix = 0;
    int iy = 0;
};

// 将叶 Step 的局部坐标合成为根 Step（板）坐标。
template <class View>
Point transform_to_root(const View& view, const std::vector<PlacementRef>& path,
                        const Point& local, EntityId target = {}) {
    Point point = local;
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        const auto* instance = view.template find<StepInstance>(it->instance);
        if (!instance)
            return {};
        point = transform_local_to_parent(*instance, point, it->ix, it->iy, target);
    }
    return point;
}

} // namespace easydrc::db

#endif // EASYDRC_DB_TRANSFORM_HPP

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

inline Point transform_local_to_parent(const StepInstance& instance,
                                       const Point& local,
                                       int ix = 0,
                                       int iy = 0,
                                       EntityRef target = {}, const PlacementRef* suffix = nullptr, size_t depth = 0) {
    double x = static_cast<double>(local.x());
    double y = static_cast<double>(local.y());
    // 该单元上的稀疏覆盖（平移/线宽）先于实例变换应用于局部坐标。
    for (const auto& edit : instance.edits) {
        if (!edit.matches(target, ix, iy, suffix, depth))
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
    return Point(rounded_coord(px), rounded_coord(py));
}

// DB 和自持的 View 数据通过不同的查找函数复用同一套路径及覆盖规则。
template <class Lookup>
Point transform_path(const std::vector<PlacementRef>& path, Point point, EntityRef target, Lookup lookup) {
    for (size_t n = path.size(); n > 0; --n) {
        const auto& cell = path[n-1];
        const auto* instance = lookup(cell.instance);
        if (!instance || cell.ix < 0 || cell.iy < 0 ||
            uint32_t(cell.ix) >= instance->nx || uint32_t(cell.iy) >= instance->ny)
            return {};
        point = transform_local_to_parent(*instance, point, cell.ix, cell.iy, target,
                                          path.data() + n, path.size() - n);
    }
    return point;
}

// 将叶 Step 的局部坐标合成为根 Step（板）坐标。
template <class View>
Point transform_to_root(const View& view, const std::vector<PlacementRef>& path,
                        const Point& local, EntityRef target = {}) {
    return transform_path(path, local, target, [&](EntityId id) { return view.template find<StepInstance>(id); });
}

} // namespace easydrc::db

#endif // EASYDRC_DB_TRANSFORM_HPP

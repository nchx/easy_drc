// ============================================================================
// easydrc/db/units.hpp — 坐标 ABI、单位换算与量化策略
//
// 坐标直接使用 KLayout 的 db::Coord（Windows/MSVC 下为 int32_t）；
// 量化步长 2 nm；mm 与 db unit 的换算集中在此。
// ============================================================================
#ifndef EASYDRC_DB_UNITS_HPP
#define EASYDRC_DB_UNITS_HPP

#include <dbTypes.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace easydrc::db {

using Coord = ::db::Coord;
using Area = int64_t;

// Windows/MSVC 下 KLayout 必须为 32 位坐标（64 位依赖 __int128）。
static_assert(sizeof(Coord) == 4, "EasyDRC db requires 32-bit db::Coord (MSVC/HAVE_64BIT_COORD=0)");

inline constexpr double kQ_MM = 2.0e-6;            // 2 nm / db unit
inline constexpr double kUnitsPerMm = 1.0 / kQ_MM; // 500000 db units / mm

inline constexpr int64_t kCoordMax = int64_t(std::numeric_limits<Coord>::max());
inline constexpr int64_t kCoordMin = int64_t(std::numeric_limits<Coord>::min());

inline constexpr double kMaxArcAngle = 15.0; // 每段最大 15°
inline constexpr int kMaxSegments = 8192;    // 单弧最大分段数

// mm → db unit，四舍五入（半格向离零方向）。
inline Coord round_mm_to_coord(double mm) {
    const double scaled = mm * kUnitsPerMm;
    // Decimal source values exactly on a half-grid boundary can land one
    // binary ULP below it after unit conversion (e.g. 66.543945 mm).
    const double half = std::floor(scaled) + .5;
    const double epsilon = 2 * std::numeric_limits<double>::epsilon() * std::abs(scaled);
    const double value = std::round(std::abs(scaled - half) <= epsilon ? half : scaled);
    if (!(value >= kCoordMin && value <= kCoordMax))
        throw std::out_of_range("coordinate outside 2 nm DB grid");
    return static_cast<Coord>(value);
}

inline double coord_to_mm(Coord coord) {
    return static_cast<double>(coord) * kQ_MM;
}

inline bool coord_quantizable(double mm) {
    const double value = mm * kUnitsPerMm;
    return value >= static_cast<double>(kCoordMin) && value <= static_cast<double>(kCoordMax);
}

} // namespace easydrc::db

#endif // EASYDRC_DB_UNITS_HPP

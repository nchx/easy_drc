#pragma once

#include "geometry_types.hpp"

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <variant>
#include <vector>

namespace easydrc::db {

using CurveSegment = std::variant<Edge, Arc>;
using Contour = std::vector<CurveSegment>;

struct SurfaceIsland {
    Contour outer;
    std::vector<Contour> holes;
};

inline constexpr double kOutlineToleranceMm = 0.005;

inline std::vector<Point> tessellate_arc(const Arc& arc, double tolerance_mm) {
    if (!(tolerance_mm > 0) || !std::isfinite(tolerance_mm))
        throw std::invalid_argument("arc tolerance must be finite and positive");
    const auto angles = arc.angles();
    const double radius = arc.radius();
    if (radius == 0)
        return {arc.start, arc.end};
    // asin form avoids cancellation for small sagitta / radius.
    const double chord_angle = 4 * std::asin(std::sqrt(std::min(1.0, tolerance_mm / kQ_MM / (2 * radius))));
    const double max_angle = std::min(chord_angle, kMaxArcAngle * kPi / 180.0);
    const double count = std::ceil(std::abs(angles.second) / max_angle);
    if (!std::isfinite(count) || count > kMaxSegments)
        throw std::range_error("arc exceeds outline segment budget");
    const auto n = std::max(2, static_cast<int>(count));
    std::vector<Point> result;
    result.reserve(n + 1);
    result.push_back(arc.start);
    for (int i = 1; i < n; ++i) {
        const auto angle = angles.first + angles.second * i / n;
        result.emplace_back(rounded_coord(arc.center.x() + radius * std::cos(angle)),
                            rounded_coord(arc.center.y() + radius * std::sin(angle)));
    }
    result.push_back(arc.end);
    return result;
}

class OutlineBlock {
  public:
    explicit OutlineBlock(std::vector<SurfaceIsland> islands) : islands_(std::move(islands)) {
        for (const auto& island : islands_) {
            bounds_ += contour_bounds(island.outer);
            for (const auto& hole : island.holes)
                contour_bounds(hole);
        }
    }

    const std::vector<SurfaceIsland>& islands() const { return islands_; }
    const Box& bbox() const { return bounds_; }

    std::vector<Polygon> polygons(double tolerance_mm = kOutlineToleranceMm) const {
        if (!(tolerance_mm > 0) || !std::isfinite(tolerance_mm))
            throw std::invalid_argument("outline tolerance must be finite and positive");
        std::vector<Polygon> result;
        result.reserve(islands_.size());
        for (const auto& island : islands_) {
            const auto hull = points(island.outer, tolerance_mm);
            Polygon polygon;
            polygon.assign_hull(hull.begin(), hull.end());
            for (const auto& ring : island.holes) {
                const auto hole = points(ring, tolerance_mm);
                polygon.insert_hole(hole.begin(), hole.end());
            }
            result.push_back(std::move(polygon));
        }
        return result;
    }

    static std::shared_ptr<const OutlineBlock> from_polygon(const Polygon& polygon) {
        SurfaceIsland island{straight_ring(polygon.begin_hull(), polygon.end_hull()), {}};
        for (unsigned h = 0; h < polygon.holes(); ++h)
            island.holes.push_back(straight_ring(polygon.begin_hole(h), polygon.end_hole(h)));
        return std::make_shared<const OutlineBlock>(std::vector<SurfaceIsland>{std::move(island)});
    }

  private:
    template <class Iterator>
    static Contour straight_ring(Iterator first, Iterator end) {
        Contour ring;
        if (first == end)
            return ring;
        const Point start = *first;
        auto tail = start;
        for (++first; first != end; ++first) {
            ring.emplace_back(Edge(tail, *first));
            tail = *first;
        }
        if (tail != start)
            ring.emplace_back(Edge(tail, start));
        return ring;
    }

    static Box contour_bounds(const Contour& contour) {
        Box box;
        Point initial, last;
        bool first = true;
        for (const auto& segment : contour) {
            const auto* line = std::get_if<Edge>(&segment);
            const auto* arc = std::get_if<Arc>(&segment);
            const auto start = line ? line->p1() : arc->start;
            if (first)
                initial = start;
            else if (last != start)
                throw std::invalid_argument("disconnected surface contour");
            last = line ? line->p2() : arc->end;
            if (arc && arc->start == arc->center)
                throw std::invalid_argument("zero-radius surface arc");
            box += line ? line->bbox() : arc->bbox();
            first = false;
        }
        if (first || last != initial || box.left() == box.right() || box.bottom() == box.top())
            throw std::invalid_argument("empty, open, or degenerate surface contour");
        return box;
    }

    static std::vector<Point> points(const Contour& contour, double tolerance_mm) {
        std::vector<Point> result;
        for (const auto& segment : contour) {
            if (const auto* line = std::get_if<Edge>(&segment)) {
                result.push_back(line->p1());
            } else {
                const auto& arc = std::get<Arc>(segment);
                const auto samples = tessellate_arc(arc, tolerance_mm);
                result.insert(result.end(), samples.begin(), std::prev(samples.end()));
            }
        }
        result.erase(std::unique(result.begin(), result.end()), result.end());
        if (result.size() > 1 && result.front() == result.back())
            result.pop_back();
        return result;
    }

    std::vector<SurfaceIsland> islands_;
    Box bounds_;
};

using Outline = std::shared_ptr<const OutlineBlock>;

} // namespace easydrc::db

#pragma once

#include "../db/entities.hpp"

#include <charconv>
#include <regex>

namespace easydrc::io::standard_symbols {

// ODB++ corner numbers run counterclockwise from the upper right.
// The same four arcs form a capsule when the radius reaches half the short side.
inline db::Outline rounded_rectangle(double width, double height, double radius, const std::string& corners) {
    const auto x = db::round_mm_to_coord(width / 2);
    const auto y = db::round_mm_to_coord(height / 2);
    const auto r = db::round_mm_to_coord(radius);
    if (r <= 0 || r > std::min(x, y) || radius > std::min(width, height) / 2)
        throw std::invalid_argument("invalid corner radius");

    db::Contour ring;
    const auto connect = [&](db::Point a, db::Point b) {
        if (a != b)
            ring.emplace_back(db::Edge(a, b));
    };
    db::Point first, last;
    constexpr int sx[] = {1, -1, -1, 1};
    constexpr int sy[] = {1, 1, -1, -1};
    for (int i = 0; i < 4; ++i) {
        const int dx = sx[i], dy = sy[i];
        const bool rounded = corners.empty() || corners.find(char('1' + i)) != std::string::npos;
        const auto inset = rounded ? r : 0;
        db::Point start(dx*x, dy*(y-inset)), end(dx*(x-inset), dy*y);
        if (i % 2) std::swap(start, end);
        if (i == 0) first = start;
        else connect(last, start);
        if (rounded)
            ring.emplace_back(db::Arc{start, end, {dx*(x-r), dy*(y-r)}, false});
        last = end;
    }
    connect(last, first);
    return std::make_shared<const db::OutlineBlock>(std::vector<db::SurfaceIsland>{{std::move(ring), {}}});
}

// xc chamfers each selected corner by cutting the adjacent edges at distance
// `size`. Corner numbering follows the ODB++ convention documented above.
inline db::Outline chamfered_rectangle(double width, double height, double size, const std::string& corners) {
    const auto x = db::round_mm_to_coord(width / 2);
    const auto y = db::round_mm_to_coord(height / 2);
    const auto c = db::round_mm_to_coord(size);
    if (c <= 0 || c > std::min(x, y) || size > std::min(width, height) / 2)
        throw std::invalid_argument("invalid chamfer size");

    std::vector<db::Point> vertices;
    constexpr int sx[] = {1, -1, -1, 1};
    constexpr int sy[] = {1, 1, -1, -1};
    for (int i = 0; i < 4; ++i) {
        const int dx = sx[i], dy = sy[i];
        const bool chamfered = corners.empty() || corners.find(char('1' + i)) != std::string::npos;
        if (!chamfered)
            vertices.emplace_back(dx * x, dy * y);
        else if (i == 0)
            vertices.insert(vertices.end(), {{x, y - c}, {x - c, y}});
        else if (i == 1)
            vertices.insert(vertices.end(), {{-x + c, y}, {-x, y - c}});
        else if (i == 2)
            vertices.insert(vertices.end(), {{-x, -y + c}, {-x + c, -y}});
        else
            vertices.insert(vertices.end(), {{x - c, -y}, {x, -y + c}});
    }
    db::Contour ring;
    for (size_t i = 0; i < vertices.size(); ++i) {
        const auto& start = vertices[i];
        const auto& end = vertices[(i + 1) % vertices.size()];
        if (start != end)
            ring.emplace_back(db::Edge(start, end));
    }
    if (ring.size() < 3)
        throw std::invalid_argument("degenerate chamfered rectangle");
    return std::make_shared<const db::OutlineBlock>(std::vector<db::SurfaceIsland>{{std::move(ring), {}}});
}

// ths has straight, parallel gap edges. The two radii therefore subtend
// different angles at the edge of the same gap.
inline db::Outline thermal(double od, double id, double degrees, int count, double gap) {
    if (!(id > 0 && id < od && count > 0 && count <= db::kMaxSegments && gap > 0 && gap < id))
        throw std::invalid_argument("invalid thermal dimensions");
    const double pitch = 2 * db::kPi / count;
    const double outer = std::asin(gap / od), inner = std::asin(gap / id);
    if (2 * inner >= pitch)
        throw std::invalid_argument("overlapping thermal gaps");
    const auto point = [](double diameter, double angle) {
        const double r = diameter * db::kUnitsPerMm / 2;
        return db::Point(db::rounded_coord(r * std::cos(angle)), db::rounded_coord(r * std::sin(angle)));
    };
    const double angle = std::fmod(degrees, 360.0) * db::kPi / 180;
    std::vector<db::SurfaceIsland> islands;
    for (int i = 0; i < count; ++i) {
        const double a = angle + i * pitch, b = a + pitch;
        const auto p = point(od, a + outer), q = point(od, b - outer);
        const auto s = point(id, b - inner), t = point(id, a + inner);
        if (p == q || s == t || q == s || t == p)
            throw std::invalid_argument("thermal below coordinate resolution");
        islands.push_back({{db::Arc{p, q, {}, false}, db::Edge(q, s),
                            db::Arc{s, t, {}, true}, db::Edge(t, p)}, {}});
    }
    return std::make_shared<const db::OutlineBlock>(std::move(islands));
}

// Standard dimensions are in thousandths of the symbol's own unit.
// Keep explicit arcs and islands in the DB, using the normal outline mesh path.
inline bool decode(const std::string& key, double unit, db::SymbolDefinition& def) {
    using Shape = db::SymbolDefinition::Shape;
    static const std::string number = R"(([0-9]+(?:\.[0-9]+)?))";
    static const std::regex basic("(r|s)" + number);
    static const std::regex rect("(rect|oval)" + number + "x" + number +
                                 "(?:xr" + number + "(?:x([1-4]{1,4}))?|xc" + number +
                                 "(?:x([1-4]{1,4}))?)?");
    static const std::regex ths("ths" + number + "x" + number + "x" + number + "x([0-9]+)x" + number);
    std::smatch fields;
    const auto parse = [&](int index) {
        const auto text = fields[index].str();
        double value = 0;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || !std::isfinite(value))
            throw std::invalid_argument("invalid symbol parameter");
        return value;
    };
    const auto length = [&](int index) {
        const double mm = parse(index) * unit / 1000;
        if (!db::coord_quantizable(mm) || db::round_mm_to_coord(mm / 2) <= 0)
            throw std::invalid_argument("symbol dimension outside coordinate range");
        return mm;
    };
    if (std::regex_match(key, fields, basic)) {
        def.shape = fields[1] == "r" ? Shape::Circle : Shape::Rectangle;
        if (def.shape == Shape::Circle && parse(2) == 0)
            return true; // r0 carries source identity but exposes no area.
        if (def.shape == Shape::Circle && parse(2) * unit / 1000 < db::kQ_MM)
            return true; // A sub-resolution round aperture has no visible area.
        def.width_mm = def.height_mm = length(2);
        return true;
    }
    db::Outline outline;
    if (std::regex_match(key, fields, rect)) {
        const double w = length(2), h = length(3);
        def.width_mm = w;
        def.height_mm = h;
        if (fields[1] == "oval") {
            if (fields[4].matched || fields[6].matched) return false;
            outline = rounded_rectangle(w, h, std::min(w, h) / 2, {});
        } else if (fields[4].matched) {
            const auto corners = fields[5].str();
            if (std::adjacent_find(corners.begin(), corners.end(), std::greater_equal<char>()) != corners.end())
                return false;
            outline = rounded_rectangle(w, h, length(4), corners);
        } else if (fields[6].matched) {
            const auto corners = fields[7].str();
            if (std::adjacent_find(corners.begin(), corners.end(), std::greater_equal<char>()) != corners.end())
                return false;
            outline = chamfered_rectangle(w, h, length(6), corners);
        } else {
            def.shape = Shape::Rectangle;
            return true;
        }
    } else if (std::regex_match(key, fields, ths)) {
        const double count = parse(4);
        if (count > db::kMaxSegments) return false;
        def.width_mm = def.height_mm = length(1);
        outline = thermal(def.width_mm, length(2), parse(3), int(count), length(5));
    } else {
        return false;
    }
    def.shape = Shape::Outline;
    def.exposures.push_back({std::move(outline), db::Polarity::Positive});
    return true;
}

} // namespace easydrc::io::standard_symbols

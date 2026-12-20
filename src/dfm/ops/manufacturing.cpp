#include "geometry.hpp"
#include <algorithm>

namespace easydrc::dfm {
namespace {
using P = kl::DPoint;
double cross(kl::DVector a, kl::DVector b) { return a.x() * b.y() - a.y() * b.x(); }

template <class Iterator>
void traps(Iterator begin, Iterator end, const CopperInput &input, const Entry &entry, const Job &job,
           Stat &stat, const Emit &emitFinding) {
    std::vector<Point> points(begin, end);
    for (size_t i = 0; i < points.size(); ++i) {
        check(job);
        ++stat.input;
        auto tip = points[i], prev = points[(i + points.size() - 1) % points.size()],
             next = points[(i + 1) % points.size()];
        auto a = P(prev) - P(tip), b = P(next) - P(tip);
        // KLayout directs both outer and hole contours with material on the right.
        // A left turn along the boundary is a recess in copper.
        double turn = cross(a, b);
        if (turn >= 0)
            continue;
        double angle = std::atan2(-turn, a.x() * b.x() + a.y() * b.y()) * 180 / kPi;
        if (angle > entry.maxAngleDeg)
            continue;
        double la = a.double_length(), lb = b.double_length(), reach = std::min(la, lb);
        // Measure the opening at equal distances from the apex, ending at
        // the first bend of either flank. Never extrapolate a short flank.
        P p = P(tip) + a * (reach / la), q = P(tip) + b * (reach / lb);
        double width = (q - p).double_length();
        if (width >= entry.bands.green)
            continue;
        auto f = Measurement{width, p, q, Edge(prev, tip), Edge(tip, next)}.result();
        f.angleDeg = angle;
        input.sources.bind(f, input.material, SourceMatch::Point);
        emitFinding(std::move(f));
        ++stat.output;
    }
}

// Minimum caliper width of one island, independent of its rotation. Construct
// the convex hull in CCW order, then advance the opposing support vertex once.
Measurement caliper(const Polygon &poly, const Job &job) {
    std::vector<Point> points(poly.begin_hull(), poly.end_hull()), hull;
    std::sort(points.begin(), points.end(), [](Point a, Point b) {
        return a.x() == b.x() ? a.y() < b.y() : a.x() < b.x();
    });
    auto append = [&](Point p, size_t base) {
        while (hull.size() >= base + 2) {
            auto h = P(hull[hull.size() - 2]);
            if (cross(P(hull.back()) - h, P(p) - h) > 0)
                break;
            hull.pop_back();
        }
        hull.push_back(p);
    };
    for (auto p : points)
        append(p, 0);
    if (hull.size() < 2)
        throw std::runtime_error("铜区轮廓退化");
    size_t base = hull.size() - 1;
    for (size_t i = points.size() - 1; i > 0; --i)
        append(points[i - 1], base);
    hull.pop_back();
    if (hull.size() < 3)
        throw std::runtime_error("铜区轮廓没有面积");
    Measurement best;
    size_t j = 1;
    for (size_t i = 0; i < hull.size(); ++i) {
        check(job);
        Edge edge(hull[i], hull[(i + 1) % hull.size()]);
        auto a = P(edge.p1()), b = P(edge.p2());
        auto height = [&](size_t k) { return cross(b - a, P(hull[k]) - a); };
        while (height((j + 1) % hull.size()) > height(j))
            j = (j + 1) % hull.size();
        double width = height(j) / (b - a).double_length();
        if (width < best.value) {
            auto q = P(hull[j]);
            best = {width, project(q, edge), q, edge, Edge(hull[j], hull[(j + 1) % hull.size()])};
        }
    }
    return best;
}

void identify(Evidence &side, const Object &o) {
    side.ref = o.evidence.ref;
    side.source = o.evidence.source;
}
} // namespace

void copperDefects(const CopperInput &input, const Entry &entry, const Job &job, Stat &stat, const Emit &emitFinding) {
    for (auto p = input.copper.begin(); !p.at_end(); ++p) {
        check(job);
        if (stat.op == "acid_trap@1") {
            traps(p->begin_hull(), p->end_hull(), input, entry, job, stat, emitFinding);
            for (unsigned h = 0; h < p->holes(); ++h)
                traps(p->begin_hole(h), p->end_hole(h), input, entry, job, stat, emitFinding);
        } else {
            ++stat.input;
            auto m = caliper(*p, job);
            if (m.value >= entry.bands.green)
                continue;
            auto f = m.result();
            f.areaDbu2 = p->area2() * .5;
            f.region.push_back(*p);
            input.sources.bind(f, input.material, SourceMatch::Point);
            emitFinding(std::move(f));
            ++stat.output;
        }
    }
}

void maskChecks(const Material &source, const Material &mask, const Entry &e, const Job &job,
                LayerResult &layer, Stat &stat, const ReportIssue &issue, const std::function<void()> &spend,
                const Emit &emitFinding) {
    const bool missing = e.id == "R2D-021";
    std::vector<std::pair<Box, size_t>> boxes;
    boxes.reserve(mask.objects.size());
    for (size_t i = 0; i < mask.objects.size(); ++i) {
        check(job);
        boxes.emplace_back(mask.objects[i].box, i);
    }
    Index index(std::move(boxes));
    auto &units = layer.units;
    units.known = true;
    units.planned = source.objects.size() + source.unresolvedText;
    units.add(Status::Unknown, source.unresolvedText);
    Coord margin = missing ? 0 : Coord(std::ceil(e.bands.green));
    layer.search = margin;
    for (const auto &o : source.objects) {
        check(job);
        if (missing && !(e.includeNonSmd && o.evidence.ref.type == EntityType::Flash) && o.smd <= 0) {
            if (o.smd < 0) {
                issue("无法解析焊盘 .smd 属性", o.evidence);
                units.add(Status::Unknown);
            } else {
                units.add(Status::Empty);
            }
            continue;
        }
        spend();
        std::optional<Finding> best;
        bool exposed = false;
        index.query(o.box.enlarged(Vector(margin, margin)), [&](size_t i) {
            check(job);
            auto &window = mask.objects[i];
            if (missing) {
                if (!exposed)
                    exposed = !(o.shape & window.shape).empty();
                return;
            }
            if (best && best->value == 0)
                return;
            auto f = distance(o.shape, window.shape, false, job);
            if (f.value < e.bands.green && (!best || f.value < best->value)) {
                identify(f.a, o);
                identify(f.b, window);
                best = std::move(f);
            }
        });
        if (missing && !exposed) {
            best.emplace();
            best->line = false;
            best->a = o.evidence;
            best->a.point = P(o.box.center());
        }
        if (best) {
            emitFinding(std::move(*best));
            ++stat.output;
        } else {
            units.add(Status::Pass);
            if (!missing && !mask.objects.empty())
                layer.lower = e.bands.green;
        }
    }
}
} // namespace easydrc::dfm

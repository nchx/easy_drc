#include "geometry.hpp"
#include <cctype>
#include <map>
#include <tuple>

namespace easydrc::dfm {
namespace {
// Circles and straight slots are disks swept along a (possibly zero length)
// axis. Offset the nearest points on the axes to obtain finished-edge witnesses.
Finding offset(Measurement m, double a, double b) {
    if (m.value <= a + b) {
        if (m.value > 0)
            m.a += (m.b - m.a) * std::min(1., a / m.value);
        m.b = m.a;
        m.value = 0;
    } else {
        auto direction = (m.b - m.a) * (1 / m.value);
        m.a += direction * a;
        m.b -= direction * b;
        m.value -= a + b;
    }
    return m.result();
}
bool sameLayerName(const std::string &a, const std::string &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}
} // namespace

Evidence drillEvidence(const Drill &d) {
    return {{EntityType::Drill, d.header.id}, d.header.source, {}, kl::DPoint(d.location)};
}

void duplicateDrills(const ReadView &v, EntityId step, const Job &job, Counts &units, Stat &stat,
                     const ReportIssue &issue, const Emit &emitFinding) {
    auto ids = v.drills_of(step);
    if (!ids)
        return;
    // A straight slot is unchanged by swapping its endpoints. Keep NC source,
    // span, plating and cutter separate even when the two centres coincide.
    auto key = [](const Drill &d) {
        auto shape = drillShape(d);
        auto a = shape.axis.p1(), b = shape.axis.p2();
        if (std::make_pair(a.x(), a.y()) > std::make_pair(b.x(), b.y()))
            std::swap(a, b);
        if (!std::isfinite(d.drill_diameter_mm) || !std::isfinite(d.z_min_mm) || !std::isfinite(d.z_max_mm))
            throw std::runtime_error("钻刀尺寸或加工跨度无效");
        return std::make_tuple(d.header.source.file, d.start_layer, d.end_layer, d.kind, d.plating,
                               d.span_confirmed, d.z_min_mm, d.z_max_mm, d.drill_diameter_mm, shape.radius,
                               a.x(), a.y(), b.x(), b.y());
    };
    using Key = decltype(key(Drill{}));
    std::map<Key, const Drill *> first;
    for (auto id : *ids) {
        check(job);
        auto &d = *v.find<Drill>(id);
        Key k;
        try {
            k = key(d);
        } catch (const std::runtime_error &x) {
            issue(x.what(), drillEvidence(d));
            units.add(Status::Unknown);
            continue;
        }
        auto [it, inserted] = first.try_emplace(std::move(k), &d);
        if (inserted) {
            units.add(Status::Pass);
            continue;
        }
        Finding f;
        f.a = drillEvidence(*it->second);
        f.b = drillEvidence(d);
        emitFinding(std::move(f));
        ++stat.output;
    }
}

Finding drillSpacing(const DrillShape &a, const DrillShape &b) {
    auto m = measurePair(a.axis, b.axis, IntersectionMode::Continuous);
    m.first = m.second = {}; // the axes are not physical edges
    return offset(m, a.radius, b.radius);
}

bool drillApplies(const Drill &d, const StepDefinition &step, const LayerDefinition &layer, bool ring) {
    if (d.plating == (ring ? Plating::Unplated : Plating::Plated))
        return false;
    const bool terminal = sameLayerName(layer.name, d.start_layer) || sameLayerName(layer.name, d.end_layer);
    if (!terminal && ring) {
        if (d.start_layer.empty() || d.end_layer.empty())
            throw std::runtime_error("未确认金属化孔的起止层");
        return false;
    }
    if (!terminal && !ring && d.kind != DrillKind::Through) {
        if (!d.span_confirmed || !step.thickness_confirmed || !(d.z_min_mm < d.z_max_mm))
            throw std::runtime_error("未确认孔槽的加工跨度");
        auto slice = std::find_if(step.layer_stack.begin(), step.layer_stack.end(),
                                  [&](const auto &s) { return sameLayerName(s.layer_name, layer.name); });
        if (slice == step.layer_stack.end() || !(slice->bottom_z_mm < slice->top_z_mm))
            throw std::runtime_error("未确认铜层的叠层位置");
        if (slice->top_z_mm <= d.z_min_mm || slice->bottom_z_mm >= d.z_max_mm)
            return false;
    }
    if (d.plating == Plating::Unknown)
        throw std::runtime_error("未确认孔槽的金属化属性");
    return true;
}

std::optional<Finding> BoundaryIndex::drillClearance(const DrillShape &d, bool ring, double limit,
                                                   const Job &job) const {
    // If the start is on the wrong side, even a completely contained hole
    // (or a missing pad with no nearby edges) has zero clearance.
    if (contains(d.axis.p1(), Coord(-kCoordMax / 2)) != ring) {
        Finding f;
        f.a.point = kl::DPoint(d.axis.p1());
        f.line = false;
        return f;
    }
    Coord margin = Coord(std::ceil(limit));
    Measurement best;
    tree.query(d.bounds().enlarged(Vector(margin, margin)), [&](size_t i) {
        check(job);
        auto m = measurePair(d.axis, edges[i], IntersectionMode::Continuous);
        if (m.value < best.value)
            best = m;
    });
    // Outside the search radius there may be a closer unvisited edge.
    // Report a lower bound rather than an exact minimum in that case.
    if (best.value - d.radius >= limit)
        return {};
    best.first = {};
    return offset(best, d.radius, 0);
}
} // namespace easydrc::dfm

#include "dfm/dfm.hpp"
#include "dfm/ops/geometry.hpp"
#include "dfm/runtime/scheduler.hpp"
#include "db/builder.hpp"
#include "io/odb_importer.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <utility>
#include "odb_fixture.hpp"
#include <future>
namespace {
using namespace easydrc::dfm;
using namespace easydrc::db;
struct Board {
    DocumentBuilder b;
    EntityId step;
    int order = 0;
    Board() {
        StepDefinition s;
        s.name = "pcb";
        s.profile_complete = true;
        step = b.add(EntityPayload{s});
    }
    EntityId layer(std::string name, LayerType type = LayerType::Signal) {
        LayerDefinition l;
        l.name = name;
        l.matrix_type = type;
        l.matrix_context = LayerContext::Board;
        return b.add(EntityPayload{l});
    }
    EntityId add(EntityId id, Box box, bool negative = false, std::string net = {}) {
        Surface s;
        s.header.layer_id = id;
        s.header.definition_id = step;
        s.header.draw_order = order++;
        if (!id.valid())
            s.role = SurfaceRole::BoardProfile;
        else
            s.header.layer = b.store().find<LayerDefinition>(id)->name;
        if (negative)
            s.header.polarity = Polarity::Negative;
        if (!net.empty())
            s.header.net = std::move(net);
        s.outline = OutlineBlock::from_polygon(Polygon(box));
        return b.add(EntityPayload{s});
    }
    std::shared_ptr<PcbDocument> document() {
        auto d = std::make_shared<PcbDocument>();
        auto result = d->adopt(b.finish(), std::make_shared<const SourceRecordStore>(), b.manifest);
        EXPECT_TRUE(result.ok) << result.error;
        return d;
    }
};
Record run(std::shared_ptr<PcbDocument> d, Group g) {
    Job job{d, std::make_shared<Group>(std::move(g)), 1, d->read().revision(), 1};
    return execute(job);
}
Box box(int left, int bottom, int right, int top) {
    return Box(Coord(left), Coord(bottom), Coord(right), Coord(top));
}
kl::Region rect(int left, int bottom, int right, int top) {
    return kl::Region(box(left, bottom, right, top));
}
kl::Region polygon(std::initializer_list<kl::DPoint> points) {
    std::vector<Point> hull;
    for (auto p : points)
        hull.emplace_back(Coord(std::llround(p.x())), Coord(std::llround(p.y())));
    Polygon poly;
    poly.assign_hull(hull.begin(), hull.end());
    return kl::Region(poly);
}
kl::Region merged(std::vector<kl::Region> parts) {
    kl::Region result;
    for (auto &part : parts)
        result += part;
    result.merge(false);
    return result;
}
double point_to_edge_distance(kl::DPoint point, const kl::Edge &edge) {
    kl::DPoint a(edge.p1()), b(edge.p2());
    kl::DVector direction = b - a;
    double length2 = direction.sq_double_length();
    if (!(length2 > 0))
        return (point - a).double_length();
    kl::DVector offset = point - a;
    double t = std::clamp((offset.x() * direction.x() + offset.y() * direction.y()) / length2, 0.0, 1.0);
    return (point - (a + direction * t)).double_length();
}
Entry width_entry(double red = 1500, double yellow = 2000, double green = 2500, double failure = 50) {
    auto entry = makeEntry(*lookup("R2D-001"), "width");
    entry.bands = {red, yellow, green};
    entry.failurePercent = failure;
    return entry;
}
Material width_material(const std::vector<kl::Region> &shapes) {
    Material material;
    for (size_t i = 0; i < shapes.size(); ++i) {
        Object object;
        object.evidence.ref = {EntityType::Surface, EntityId(uint32_t(i + 1), 1)};
        object.evidence.source.file = "synthetic";
        object.shape = shapes[i];
        object.box = object.shape.bbox();
        material.objects.push_back(std::move(object));
    }
    material.source.ref = {EntityType::Surface, EntityId(1, 1)};
    material.source.source.file = "synthetic";
    return material;
}
void scanSerialWidth(const kl::Region &copper, const Material &material, const Entry &entry, const Job &job,
                     Stat &stat, const Emit &emit) {
    Scheduler scheduler(1);
    SourceEdges sources(material, job);
    widths({copper, material, sources, scheduler}, entry, job, stat, emit);
}
std::vector<Finding> width_scan(const kl::Region &copper, Entry entry, std::vector<kl::Region> shapes = {}) {
    if (shapes.empty())
        shapes.push_back(copper);
    auto material = width_material(shapes);
    Job job;
    Stat stat;
    std::vector<Finding> findings;
    scanSerialWidth(copper, material, entry, job, stat, [&](Finding finding) { findings.push_back(std::move(finding)); });
    return findings;
}
kl::Region disk(int radius, int segments = 96) {
    std::vector<kl::DPoint> points;
    for (int i = 0; i < segments; ++i) {
        double angle = 2 * kPi * i / segments;
        points.emplace_back(radius * cos(angle), radius * sin(angle));
    }
    std::vector<Point> hull;
    for (auto p : points)
        hull.emplace_back(Coord(std::llround(p.x())), Coord(std::llround(p.y())));
    Polygon poly;
    poly.assign_hull(hull.begin(), hull.end());
    return kl::Region(poly);
}
kl::Region stadium(int halfLength, int halfWidth, int segments = 32) {
    std::vector<kl::DPoint> points;
    for (int i = 0; i <= segments; ++i) {
        double angle = -kPi * .5 + kPi * i / segments;
        points.emplace_back(halfLength + halfWidth * cos(angle), halfWidth * sin(angle));
    }
    for (int i = 0; i <= segments; ++i) {
        double angle = kPi * .5 + kPi * i / segments;
        points.emplace_back(-halfLength + halfWidth * cos(angle), halfWidth * sin(angle));
    }
    std::vector<Point> hull;
    for (auto p : points)
        hull.emplace_back(Coord(std::llround(p.x())), Coord(std::llround(p.y())));
    Polygon poly;
    poly.assign_hull(hull.begin(), hull.end());
    return kl::Region(poly);
}
kl::Region roundEndedTrace(int halfLength, int halfWidth, int segments = 32) {
    std::vector<kl::DPoint> points;
    points.emplace_back(-halfLength, -halfWidth);
    for (int i = 0; i <= segments; ++i) {
        double angle = -kPi * .5 + kPi * i / segments;
        points.emplace_back(halfWidth * cos(angle), halfWidth * sin(angle));
    }
    points.emplace_back(-halfLength, halfWidth);
    std::vector<Point> hull;
    for (auto p : points)
        hull.emplace_back(Coord(std::llround(p.x())), Coord(std::llround(p.y())));
    Polygon poly;
    poly.assign_hull(hull.begin(), hull.end());
    return kl::Region(poly);
}
kl::Region wedge(double angleDegrees) {
    double apexX = 40000, reach = 40000;
    double angle = angleDegrees * kPi / 180;
    auto top = kl::DPoint(apexX - reach * cos(angle * .5), reach * sin(angle * .5));
    auto bottom = kl::DPoint(apexX - reach * cos(angle * .5), -reach * sin(angle * .5));
    auto tip = polygon({kl::DPoint(apexX, 0), top, bottom});
    auto body = rect(-20000, -15000, int(std::llround(top.x())) - 20000, 15000);
    return merged({tip, body});
}
TEST(Dfm, LocalGaps) {
    Board b;
    auto a = b.layer("top"), bot = b.layer("bottom");
    b.add(a, {0, 0, 30000, 30000});
    b.add(a, {10000, 10000, 11000, 31000}, true);
    b.add(a, {31200, 0, 40000, 30000});
    b.add(a, {41800, 0, 50000, 30000});
    b.add(bot, {0, 0, 10000, 10000});
    auto d = b.document();
    auto g = defaults(d->read());
    ASSERT_EQ(g.entries.size(), 1);
    auto e = g.entries[0];
    e.key = "2";
    e.layer = "bottom";
    g.entries.push_back(e);
    auto out = run(d, g);
    ASSERT_EQ(out.rules.size(), 2);
    ASSERT_TRUE(out.complete);
    EXPECT_FALSE(out.passed);
    auto &l = out.rules[0].layers.at(0);
    EXPECT_EQ(l.units.get(Status::Fail), 1);
    // The 1000 DBU slot is a notch inside one merged copper pour. Copper
    // spacing only measures distinct copper regions, so only the 1200 DBU and
    // 1800 DBU region-to-region gaps remain.
    ASSERT_EQ(l.findings.size(), 2);
    EXPECT_EQ(l.grades[0], 1);
    EXPECT_EQ(l.grades[1], 1);
    EXPECT_DOUBLE_EQ(l.minimum->value, 1200);
    EXPECT_DOUBLE_EQ(l.findings[0].value, 1200);
    EXPECT_DOUBLE_EQ(l.findings[1].value, 1800);
    EXPECT_DOUBLE_EQ(l.findings[0].limitDbu, 1500);
    EXPECT_DOUBLE_EQ(l.findings[1].limitDbu, 2000);
    EXPECT_TRUE(l.minimum->a.ref.valid());
    EXPECT_TRUE(l.minimum->b.ref.valid());
    auto &other = out.rules[1].layers.at(0);
    EXPECT_FALSE(other.minimum);
    EXPECT_EQ(other.lower, 2500);
}
TEST(Dfm, CopperMergeKissingCorners) {
    Board b;
    auto a = b.layer("top");
    // Two rectangles share only one corner. Minimum-coherence merge must
    // treat them as one copper pour before spacing is measured.
    b.add(a, {0, 0, 10000, 10000});
    b.add(a, {10000, 10000, 20000, 20000});
    auto d = b.document();
    auto out = run(d, defaults(d->read()));
    auto stat = std::find_if(out.stats.begin(), out.stats.end(),
                             [](const Stat &s) { return s.op == "merge@1"; });
    ASSERT_NE(stat, out.stats.end());
    EXPECT_EQ(stat->output, 1u);
    auto &l = out.rules.front().layers.front();
    EXPECT_TRUE(l.findings.empty());
    EXPECT_FALSE(l.minimum);
    ASSERT_TRUE(l.lower);
    EXPECT_EQ(*l.lower, 2500);
}
TEST(Dfm, SameNetNotCopperSpacing) {
    Board b;
    auto a = b.layer("top");
    b.add(a, {0, 0, 10000, 10000}, false, "GND");
    b.add(a, {11000, 0, 20000, 10000}, false, "GND");
    b.add(a, {22000, 0, 32000, 10000}, false, "VCC");
    auto d = b.document();
    auto out = run(d, defaults(d->read()));
    EXPECT_TRUE(out.complete);
    EXPECT_TRUE(out.passed);
    auto &l = out.rules.front().layers.front();
    ASSERT_TRUE(l.minimum);
    EXPECT_DOUBLE_EQ(l.minimum->value, 2000);
    EXPECT_EQ(l.minimum->grade, Grade::Green);
    ASSERT_EQ(l.findings.size(), 1u);
    EXPECT_DOUBLE_EQ(l.findings.front().value, 2000);
}
TEST(Dfm, GroupedGapReplayAndBudget) {
    Board b;
    auto layer = b.layer("top");
    // Each row has two equal gaps with a third island between the outer
    // two. A separate gap just above green must still be measured.
    for (int y : {-60000, -20000, 20000, 60000}) {
        b.add(layer, {-15100, y, -1100, y + 12000});
        b.add(layer, {0, y, 100, y + 12000});
        b.add(layer, {1200, y, 16000, y + 12000});
        b.add(layer, {18510, y, 23000, y + 12000});
    }
    auto doc = b.document();
    auto group = defaults(doc->read());
    auto measure = [&](GapMerge mode, unsigned workers) {
        Job job{doc, std::make_shared<Group>(group), 1, doc->current_revision(), 1};
        job.gap = {mode, workers, mode == GapMerge::Grouped};
        return execute(job);
    };
    for (auto budget : {100u, 3u}) {
        group.entries[0].budget = budget;
        auto reference = measure(GapMerge::Global, 1);
        auto &a = reference.rules.at(0).layers.at(0);
        ASSERT_EQ(a.complete, budget == 100);
        if (a.complete) {
            EXPECT_EQ(a.grades[0], 8u);
            EXPECT_EQ(a.grades[3], 4u);
        }
        for (auto workers : {1u, 2u, 4u}) {
            auto result = measure(GapMerge::Grouped, workers);
            ASSERT_TRUE(result.stats.back().gap);
            auto &stats = *result.stats.back().gap;
            EXPECT_GE(stats.groups, 4u);
            EXPECT_EQ(stats.workers, workers);
            EXPECT_TRUE(stats.fallback.empty());
            auto &c = result.rules.at(0).layers.at(0);
            EXPECT_EQ(a.complete, c.complete);
            EXPECT_EQ(a.units.count, c.units.count);
            EXPECT_EQ(a.grades, c.grades);
            ASSERT_TRUE(a.minimum && c.minimum);
            EXPECT_EQ(a.minimum->key, c.minimum->key);
            ASSERT_EQ(a.findings.size(), c.findings.size());
            for (size_t i = 0; i < a.findings.size(); ++i) {
                auto &x = a.findings[i], &y = c.findings[i];
                EXPECT_EQ(x.number, y.number);
                EXPECT_EQ(x.key, y.key);
                EXPECT_EQ(x.value, y.value);
                EXPECT_TRUE(x.a.edge == y.a.edge && x.b.edge == y.b.edge);
                EXPECT_TRUE(x.a.source == y.a.source && x.b.source == y.b.source);
            }
        }
    }
}
TEST(Dfm, MarkerGridBoundariesAndFallback) {
    Job job;
    Scheduler scheduler(2);
    std::vector<Polygon> polys;
    // Bridge the first two groups with a late, long polygon. The fourth
    // touches only at a corner and the last is an independent component.
    for (Box box : {Box(-420, -10, -390, 20), Box(390, 0, 420, 20), Box(-400, -4, 400, 2),
                    Box(420, 20, 450, 40), Box(1000, 0, 1030, 2)})
        polys.emplace_back(box);
    auto compare = [&](GapMerge mode, Coord width) {
        GapStats stats, baseline;
        kl::Region grouped, global;
        mergeGapMarkers(polys, width, job, mode, stats, grouped, scheduler);
        mergeGapMarkers(polys, width, job, GapMerge::Global, baseline, global, scheduler);
        EXPECT_TRUE((grouped ^ global).empty());
        EXPECT_EQ(grouped.count(), global.count());
        return stats;
    };
    auto stats = compare(GapMerge::Grouped, 100);
    EXPECT_EQ(stats.groups, 2u);
    EXPECT_EQ(stats.largestGroup, 4u);
    EXPECT_TRUE(stats.fallback.empty());
    EXPECT_EQ(compare(GapMerge::Auto, 100).fallback, "small-input");
    EXPECT_EQ(compare(GapMerge::Grouped, 2000).fallback, "dominant-group");
    polys.emplace_back(Box(-1000000, 0, 1000000, 1));
    EXPECT_EQ(compare(GapMerge::Grouped, 1).fallback, "grid-budget");
    job.cancel = true;
    EXPECT_THROW(compare(GapMerge::Grouped, 100), Cancelled);
}
TEST(Dfm, SeparateGapsOnSameSourcePair) {
    Board b;
    auto layer = b.layer("top");
    b.add(layer, {-20000, 0, 0, 60000});
    b.add(layer, {1200, 0, 20000, 60000});
    // Recess the middle of the right pour without severing it. Both gaps
    // have identical source objects but must survive as distinct witnesses.
    b.add(layer, {1000, 10000, 12000, 50000}, true);
    b.add(layer, {-10000, -20000, 0, -10000}, false, "GND");
    b.add(layer, {1, -20000, 10000, -10000}); // unknown net, one DBU
    auto doc = b.document();
    Job job{doc, std::make_shared<Group>(defaults(doc->read())), 1, doc->current_revision(), 1};
    job.gap = {GapMerge::Grouped, 2, true};
    auto result = execute(job);
    ASSERT_TRUE(result.complete);
    auto &findings = result.rules.at(0).layers.at(0).findings;
    ASSERT_EQ(findings.size(), 3u);
    EXPECT_DOUBLE_EQ(findings[0].value, 1);
    EXPECT_DOUBLE_EQ(findings[1].value, 1200);
    EXPECT_DOUBLE_EQ(findings[2].value, 1200);
    EXPECT_NE(findings[1].key, findings[2].key);
    EXPECT_TRUE(findings[1].a.ref == findings[2].a.ref && findings[1].b.ref == findings[2].b.ref);
}
TEST(Dfm, AutomaticGapMergeWithSlantedMarkers) {
    // Exercise Auto above the threshold with overlapping, angled edges and
    // integer intersections. Every cluster crosses multiple grid cells.
    std::vector<Polygon> polys;
    for (int i = -32; i < 32; ++i) {
        int x = i * 1000;
        for (int j = 0; j < 65; ++j) {
            Point pts[] = {{x, -70 + j}, {x + 40, 90 - j}, {x + 140, 60 + j}, {x + 110, -40 - j}};
            Polygon p;
            p.assign_hull(pts, pts + 4);
            polys.push_back(p);
        }
    }
    Job job;
    Scheduler scheduler(4);
    GapStats stats, original;
    kl::Region grouped, global;
    mergeGapMarkers(polys, 100, job, GapMerge::Auto, stats, grouped, scheduler);
    mergeGapMarkers(polys, 100, job, GapMerge::Global, original, global, scheduler);
    EXPECT_EQ(stats.groups, 64u);
    EXPECT_EQ(stats.workers, 4u);
    EXPECT_EQ(stats.largestGroup, 65u);
    EXPECT_EQ(grouped.count(), global.count());
    EXPECT_TRUE((grouped ^ global).empty());
}
TEST(Dfm, ExposureConflictAndBudget) {
    Board b;
    auto a = b.layer("top");
    b.add(a, {0, 0, 30000, 30000});
    b.add(a, {10000, -100, 15000, 31000}, true);
    b.add(a, {11000, 0, 14000, 30000});
    auto d = b.document();
    auto g = defaults(d->read());
    auto out = run(d, g);
    ASSERT_EQ(out.rules.at(0).layers.at(0).findings.size(), 2);
    g.entries[0].budget = 1;
    out = run(d, g);
    EXPECT_FALSE(out.complete);
    g.entries.push_back(g.entries.front());
    g.entries.back().key = "other";
    g.entries.back().enabled = false;
    EXPECT_EQ(run(d, g).state, "阻塞");
    EXPECT_EQ(classify(.149, {}), Grade::Red);
    EXPECT_EQ(classify(1500, {}), Grade::Yellow);
    EXPECT_EQ(classify(1501, {}), Grade::Yellow);
    EXPECT_EQ(classify(2000, {}), Grade::Green);
    EXPECT_EQ(classify(2500, {}), Grade::Clear);
    EXPECT_DOUBLE_EQ(assignedLimit(1499, {}), 1500);
    EXPECT_DOUBLE_EQ(assignedLimit(1500, {}), 2000);
    EXPECT_DOUBLE_EQ(assignedLimit(2000, {}), 2500);
    EXPECT_DOUBLE_EQ(assignedLimit(2500, {}), 0);
}
TEST(Dfm, HolesAndIsolation) {
    Board b;
    b.add({}, {0, 0, 50000, 50000});
    Drill d;
    d.header.definition_id = b.step;
    d.kind = DrillKind::Through;
    d.diameter_mm = .1;
    d.location = {1500, 10000};
    b.b.add(EntityPayload{d});
    auto doc = b.document();
    Group g;
    for (auto id : {"R2D-002", "R2D-012", "R2D-013"})
        g.entries.push_back(makeEntry(*lookup(id), id));
    auto out = run(doc, g);
    EXPECT_FALSE(out.complete);
    for (int i : {1, 2}) {
        auto &l = out.rules.at(i).layers.at(0);
        ASSERT_TRUE(l.minimum);
        EXPECT_DOUBLE_EQ(l.minimum->value, 1000);
        EXPECT_DOUBLE_EQ(l.minimum->limitDbu, 1500);
    }
}
TEST(Dfm, MissingAndCancellation) {
    Board b;
    auto id = b.layer("top");
    Flash f;
    f.header.definition_id = b.step;
    f.header.layer_id = id;
    f.header.layer = "top";
    b.b.add(EntityPayload{f});
    auto doc = b.document();
    auto g = defaults(doc->read());
    auto out = run(doc, g);
    EXPECT_FALSE(out.complete);
    EXPECT_FALSE(out.passed);
    EXPECT_FALSE(out.diagnostics.empty());
    Job j{doc, std::make_shared<Group>(g), 2, doc->read().revision(), 1};
    j.progress = [&](Progress) { j.cancel = true; };
    EXPECT_EQ(execute(j).state, "取消");
}
TEST(Dfm, AttributeDictionaryAndPairs) {
    auto job = fixture::make_f1("dfm-attributes");
    auto path = job / "steps/pcb/layers/top/features";
    for (auto suffix : {"0", "0=0", "0=unknown"}) {
        fixture::write_file(path, std::string("UNITS=MM\n$1 r1000\n@0 .smd\nP 1 1 1 P 0 0;0;ID=1\nP 2.1 1 1 P 0 0;") +
                                      suffix + ";ID=2\nP 2.15 1 1 P 0 0;\n");
        auto d = std::make_shared<PcbDocument>();
        ASSERT_TRUE(easydrc::io::import_odb_directory(*d, job).ok);
        auto g = defaults(d->read());
        auto e = makeEntry(*lookup("R2D-011"), "smd");
        e.layer = "top";
        g.entries.push_back(e);
        auto out = run(d, g);
        auto &r = out.rules.at(1);
        if (std::string(suffix) == "0") {
            EXPECT_EQ(r.units.planned, 1);
            EXPECT_EQ(r.units.get(Status::Fail), 1);
        } else if (std::string(suffix) == "0=0") {
            EXPECT_EQ(r.units.planned, 0);
            EXPECT_TRUE(r.complete);
        } else
            EXPECT_FALSE(r.complete);
        EXPECT_EQ(std::count_if(out.stats.begin(), out.stats.end(),
                                [](auto &stat) { return stat.op == "resolve_material@1"; }),
                  1);
    }
}
TEST(Dfm, SilkSpacingRuleRemoved) {
    EXPECT_EQ(lookup("R2D-010"), nullptr);
    EXPECT_TRUE(std::none_of(library().begin(), library().end(),
                             [](const Definition &d) { return d.id == "R2D-010"; }));
}
TEST(Dfm, WriterWaitsForCancellation) {
    using namespace std::chrono_literals;
    Board b;
    auto a = b.layer("top");
    b.add(a, {0, 0, 10000, 10000});
    auto doc = b.document();
    auto g = defaults(doc->read());
    Job job{doc, std::make_shared<Group>(g), 1, doc->current_revision(), 1};
    std::promise<void> ready, release;
    auto wait = release.get_future().share();
    job.progress = [&](Progress) {
        ready.set_value();
        wait.wait();
    };
    auto worker = std::async(std::launch::async, [&] { return execute(job); });
    if (ready.get_future().wait_for(5s) != std::future_status::ready) {
        release.set_value();
        FAIL() << "DFM did not reach the first operator";
    }
    EXPECT_TRUE(doc->read().valid());
    auto writer = std::async(std::launch::async, [&] {
        LineStroke l;
        l.header.definition_id = b.step;
        l.header.layer_id = a;
        l.header.layer = "top";
        l.width_mm = .2;
        l.seg = Edge(Point(0, 0), Point(100, 100));
        return doc->insert(l);
    });
    EXPECT_EQ(writer.wait_for(30ms), std::future_status::timeout);
    job.cancel = true;
    release.set_value();
    EXPECT_EQ(worker.get().state, "取消");
    EXPECT_TRUE(writer.get().ok);
}
TEST(Dfm, MinimumWidthNeckPreservesPositiveCrossSection) {
    auto copper =
        merged({rect(-10000, -5000, 0, 5000), rect(0, -600, 10000, 600), rect(10000, -5000, 20000, 5000)});
    auto findings = width_scan(copper, width_entry());
    ASSERT_EQ(findings.size(), 1u);
    EXPECT_EQ(findings[0].widthKind, WidthKind::Neck);
    EXPECT_TRUE(findings[0].line);
    EXPECT_DOUBLE_EQ(findings[0].value, 1200);
    EXPECT_DOUBLE_EQ(findings[0].limitDbu, 1500);
    EXPECT_GT(findings[0].areaDbu2, 0);
    EXPECT_FALSE(findings[0].region.empty());
    EXPECT_TRUE(findings[0].a.ref.valid());
    EXPECT_TRUE(findings[0].b.ref.valid());
}
TEST(Dfm, MinimumWidthIsolatedTraceIsNeck) {
    auto copper = rect(-10000, -600, 10000, 600);
    auto findings = width_scan(copper, width_entry());
    ASSERT_EQ(findings.size(), 1u);
    EXPECT_EQ(findings[0].widthKind, WidthKind::Neck);
    EXPECT_TRUE(findings[0].line);
    EXPECT_DOUBLE_EQ(findings[0].value, 1200);
}
TEST(Dfm, MinimumWidthSpikeClassifiesBeforeSwitches) {
    auto neck = rect(-30000, -600, -20000, 600);
    auto tongue = merged({rect(-10000, -5000, 0, 5000), rect(0, -600, 10000, 600)});
    auto copper = merged({neck, tongue});
    auto entry = width_entry(1500, 2000, 2500, 0);
    auto both = width_scan(copper, entry);
    EXPECT_NE(std::find_if(both.begin(), both.end(), [](auto &f) { return f.widthKind == WidthKind::Neck; }),
              both.end());
    EXPECT_NE(std::find_if(both.begin(), both.end(), [](auto &f) { return f.widthKind == WidthKind::Spike; }),
              both.end());

    entry.checkNecks = false;
    auto spikes = width_scan(copper, entry);
    ASSERT_FALSE(spikes.empty());
    EXPECT_TRUE(std::all_of(spikes.begin(), spikes.end(), [](auto &f) { return f.widthKind == WidthKind::Spike; }));

    entry.checkNecks = true;
    entry.checkSpikes = false;
    auto necks = width_scan(copper, entry);
    ASSERT_FALSE(necks.empty());
    EXPECT_TRUE(std::all_of(necks.begin(), necks.end(), [](auto &f) { return f.widthKind == WidthKind::Neck; }));
}
TEST(Dfm, MinimumWidthFlatEndedTongueIsSpike) {
    auto copper = merged({rect(-10000, -5000, 0, 5000), rect(0, -600, 10000, 600)});
    auto findings = width_scan(copper, width_entry());
    auto spike = std::find_if(findings.begin(), findings.end(),
                              [](auto &finding) { return finding.widthKind == WidthKind::Spike; });
    ASSERT_NE(spike, findings.end());
    EXPECT_TRUE(spike->line);
    EXPECT_DOUBLE_EQ(spike->value, 1200);

    auto body = rect(-10000, -5000, 0, 5000);
    auto split = polygon({kl::DPoint(0, -600), kl::DPoint(10000, -600), kl::DPoint(10001, 0),
                          kl::DPoint(10000, 600), kl::DPoint(0, 600)});
    auto splitFindings = width_scan(merged({body, split}), width_entry(1500, 2000, 2500, 0));
    EXPECT_NE(std::find_if(splitFindings.begin(), splitFindings.end(),
                           [](auto &finding) { return finding.widthKind == WidthKind::Spike; }),
              splitFindings.end());
}
TEST(Dfm, MinimumWidthPointSpikeUsesFailureArea) {
    auto acute = width_scan(wedge(45), width_entry());
    auto tip = std::find_if(acute.begin(), acute.end(),
                            [](auto &finding) { return finding.widthKind == WidthKind::Spike; });
    ASSERT_NE(tip, acute.end());
    EXPECT_FALSE(tip->line);
    EXPECT_NEAR(tip->value, 0, 1e-12);

    EXPECT_TRUE(width_scan(wedge(60), width_entry()).empty());
    EXPECT_FALSE(width_scan(wedge(60), width_entry(1500, 2000, 2500, 0)).empty());
}
TEST(Dfm, MinimumWidthSingleBandNestedRingsAndMultipleTips) {
    auto frame = rect(-50000, -50000, 50000, 50000);
    frame -= rect(-40000, -40000, 40000, 40000);
    auto diamond = polygon({kl::DPoint(-15000, 0), kl::DPoint(0, 5000),
                            kl::DPoint(15000, 0), kl::DPoint(0, -5000)});
    auto entry = width_entry(1500, 1500, 1500, 0);
    entry.checkNecks = false;
    auto tips = width_scan(merged({frame, diamond}), entry);
    ASSERT_EQ(tips.size(), 2u);
    for (auto &tip : tips) {
        EXPECT_EQ(tip.widthKind, WidthKind::Spike);
        EXPECT_FALSE(tip.line);
        EXPECT_DOUBLE_EQ(tip.value, 0);
        EXPECT_DOUBLE_EQ(std::abs(tip.a.point.x()), 15000);
        EXPECT_DOUBLE_EQ(tip.a.point.y(), 0);
    }
}
TEST(Dfm, MinimumWidthFacingHoleTipsUseConnectedFailureArea) {
    auto checkNeck = [](int width, double failure) {
        auto copper = rect(-20000, -20000, 20000, 20000);
        copper -= polygon({kl::DPoint(-8000, 0), kl::DPoint(-4000, 4000), kl::DPoint(0, 0), kl::DPoint(-4000, -4000)});
        copper -= polygon({kl::DPoint(width, 0), kl::DPoint(width + 4000, 4000), kl::DPoint(width + 8000, 0),
                           kl::DPoint(width + 4000, -4000)});
        auto entry = width_entry(1500, 1500, 1500, failure);
        entry.checkSpikes = false;
        return width_scan(copper, entry);
    };
    auto findings = checkNeck(1435, 50);
    ASSERT_EQ(findings.size(), 1u);
    EXPECT_DOUBLE_EQ(findings[0].value, 1435);
    EXPECT_EQ(findings[0].widthKind, WidthKind::Neck);
    EXPECT_GE(findings[0].areaDbu2, 1125000);
    EXPECT_TRUE(checkNeck(1467, 50).empty());
    EXPECT_FALSE(checkNeck(1467, 0).empty());
    EXPECT_TRUE(checkNeck(1500, 0).empty());
}
TEST(Dfm, MinimumWidthAreaBoundaryAndDisable) {
    auto pass = rect(0, -500, 4000, 500);
    auto fail = rect(0, -500, 1600, 500);
    auto equal = rect(0, -500, 2000, 500);
    auto entry = width_entry(2000, 3000, 4000, 50);
    EXPECT_EQ(width_scan(pass, entry).size(), 1u);
    EXPECT_TRUE(width_scan(fail, entry).empty());
    EXPECT_EQ(width_scan(equal, entry).size(), 1u);
    entry.failurePercent = 0;
    EXPECT_EQ(width_scan(fail, entry).size(), 1u);
    entry.failurePercent = 100;
    EXPECT_TRUE(width_scan(equal, entry).empty());
}
TEST(Dfm, MinimumWidthAreaGateDbuSquaredBoundary) {
    auto entry = width_entry(1000, 2000, 3000, 50);
    auto retained = width_scan(rect(0, 0, 1000, 500), entry);
    ASSERT_EQ(retained.size(), 1u);
    EXPECT_DOUBLE_EQ(retained[0].value, 500);
    EXPECT_DOUBLE_EQ(retained[0].limitDbu, 1000);
    EXPECT_DOUBLE_EQ(retained[0].areaDbu2, 500000);
    EXPECT_TRUE(width_scan(rect(0, 0, 999, 500), entry).empty());
}
TEST(Dfm, MinimumWidthStrictBandDoesNotReviveRejectedNeck) {
    auto copper = merged({rect(-10000, -600, -9500, 600), rect(9500, -600, 10000, 600)});
    EXPECT_TRUE(width_scan(copper, width_entry()).empty());
}
TEST(Dfm, MinimumWidthStrictBandBoundary) {
    auto copper = rect(-10000, -750, 10000, 750);
    auto findings = width_scan(copper, width_entry(1500, 2000, 2500));
    ASSERT_EQ(findings.size(), 1u);
    EXPECT_DOUBLE_EQ(findings[0].value, 1500);
    EXPECT_DOUBLE_EQ(findings[0].limitDbu, 2000);
}
TEST(Dfm, MinimumWidthNonParallelEdgesRetainFiniteEndpointWidth) {
    // The narrow opposite sides are not exactly parallel after DBU quantization.
    auto copper = polygon({kl::DPoint(-10000, -1200), kl::DPoint(10000, -1000), kl::DPoint(10000, 1000),
                           kl::DPoint(-10000, 1200)});
    auto findings = width_scan(copper, width_entry(1500, 2000, 2500, 0));
    auto narrow = std::find_if(findings.begin(), findings.end(), [](const Finding &finding) {
        return finding.widthKind == WidthKind::Neck && finding.limitDbu == 2500;
    });
    ASSERT_NE(narrow, findings.end());
    EXPECT_TRUE(std::isfinite(narrow->value));
    EXPECT_GE(narrow->value, 2000);
    EXPECT_LT(narrow->value, 2500);
    EXPECT_LE(point_to_edge_distance(narrow->a.point, narrow->a.edge), 2.0);
    EXPECT_LE(point_to_edge_distance(narrow->b.point, narrow->b.edge), 2.0);
    EXPECT_NEAR((narrow->b.point - narrow->a.point).double_length(), narrow->value, 1e-9);
    ASSERT_FALSE(narrow->region.empty());
    EXPECT_GT(narrow->areaDbu2, 0);
}
// The open contour and the closed hole have the same top clearance.
// CAM350 reports different widths only for the open end as the limit varies.
TEST(Dfm, MinimumWidthOpenArcDependsOnLimit) {
    Board board;
    auto layer = board.layer("top");
    Surface surface;
    surface.header.layer_id = layer;
    surface.header.definition_id = board.step;
    surface.header.layer = "top";
    surface.header.draw_order = board.order++;
    Point a(-17780, -13970), b(-17780, -11430), c(-3048, 0), d(3048, 0), e(-477, 3010);
    Point f(-985, 3855), g(17780, 3855), h(17780, -13970);
    SurfaceIsland island;
    island.outer = {Edge(a, b), Edge(b, c), Arc{c, d, Point(), false}, Arc{d, e, Point(), false},
                    Edge(e, f), Edge(f, g), Edge(g, h), Edge(h, a)};
    surface.outline = std::make_shared<OutlineBlock>(std::vector<SurfaceIsland>{island});
    board.b.add(EntityPayload{surface});
    auto doc = board.document();
    Job job;
    auto material = resolve(doc->read(), board.step, layer, job);
    ASSERT_EQ(material.objects.size(), 1u);
    for (auto [limit, mil] : {std::pair{1250, 3.4}, {1500, 3.7}, {1750, 4.0}}) {
        Stat stat;
        std::vector<Finding> results;
        scanSerialWidth(material.objects.front().shape, material, width_entry(limit, limit, limit), job, stat,
               [&](Finding result) { results.push_back(std::move(result)); });
        ASSERT_EQ(results.size(), 1u);
        auto &w = results.front();
        EXPECT_NEAR(w.value / 254, mil, .1);
        EXPECT_NEAR((w.b.point - w.a.point).double_length(), w.value, 1e-8);
        EXPECT_LE(point_to_edge_distance(w.a.point, w.a.edge), 1e-6);
        EXPECT_LE(point_to_edge_distance(w.b.point, w.b.edge), 1e-6);
    }
}
TEST(Dfm, MinimumWidthArcIntersectionRecoversChord) {
    Board board;
    auto layer = board.layer("top");
    for (int x : {-718, 718}) {
        Surface s;
        s.header.layer_id = layer;
        s.header.definition_id = board.step;
        s.header.layer = "top";
        s.header.draw_order = board.order++;
        int sign = x > 0 ? 1 : -1;
        Point start(x - sign * 180, -sign * 1000), end(x - sign * (x > 0 ? 180 : 186), sign * 1000);
        Point top(sign * 5000, sign * 3500), bottom(sign * 5000, -sign * 3500);
        SurfaceIsland island;
        island.outer = {Arc{start, end, Point(x, 0), true}, Edge(end, top), Edge(top, bottom), Edge(bottom, start)};
        s.outline = std::make_shared<OutlineBlock>(std::vector<SurfaceIsland>{island});
        board.b.add(EntityPayload{s});
    }
    auto doc = board.document();
    Job job;
    auto material = resolve(doc->read(), board.step, layer, job);
    ASSERT_EQ(material.objects.size(), 2u);
    auto copper = merged({material.objects[0].shape, material.objects[1].shape});
    Stat stat;
    std::vector<Finding> results;
    scanSerialWidth(copper, material, width_entry(1500, 1500, 1500, 0), job, stat,
           [&](Finding result) { results.push_back(std::move(result)); });
    ASSERT_FALSE(results.empty());
    EXPECT_NEAR(results.front().value, 2 * std::sqrt(180. * 180 + 1000. * 1000 - 718. * 718), 1e-6);
}
TEST(Dfm, MinimumWidthRoundPadsAndNegativeCutouts) {
    EXPECT_TRUE(width_scan(disk(1400), width_entry()).empty());
    auto cut = rect(-10000, -10000, 10000, 10000);
    cut -= rect(-500, -5000, 500, 5000);
    EXPECT_TRUE(width_scan(cut, width_entry()).empty());
}
TEST(Dfm, MinimumWidthRoundEndedTraceRemainsNeck) {
    auto copper = stadium(10000, 900);
    auto findings = width_scan(copper, width_entry());
    ASSERT_FALSE(findings.empty());
    EXPECT_TRUE(std::all_of(findings.begin(), findings.end(),
                            [](auto &finding) { return finding.widthKind == WidthKind::Neck; }));
}
TEST(Dfm, MinimumWidthOneFlatOneRoundEndRemainsNeck) {
    auto findings = width_scan(roundEndedTrace(10000, 900), width_entry());
    ASSERT_FALSE(findings.empty());
    EXPECT_TRUE(std::all_of(findings.begin(), findings.end(),
                            [](auto &finding) { return finding.widthKind == WidthKind::Neck; }));
}
TEST(Dfm, MinimumWidthQuantizedNearRightAngleIsNotSpike) {
    auto copper = polygon({kl::DPoint(0, 0), kl::DPoint(7071, 7071), kl::DPoint(1, 14143),
                           kl::DPoint(-7070, 7072)});
    auto findings = width_scan(copper, width_entry(1500, 2000, 2500, 0));
    EXPECT_EQ(std::find_if(findings.begin(), findings.end(),
                           [](auto &finding) { return finding.widthKind == WidthKind::Spike; }),
              findings.end());
}
TEST(Dfm, MinimumWidthIgnoresConcavityAndPointContact) {
    auto notch = polygon({kl::DPoint(-20000, -10000), kl::DPoint(20000, -10000),
                          kl::DPoint(20000, 10000), kl::DPoint(2000, 10000),
                          kl::DPoint(0, 1500), kl::DPoint(-2000, 10000),
                          kl::DPoint(-20000, 10000)});
    EXPECT_TRUE(width_scan(notch, width_entry()).empty());
    auto touching = merged({rect(-10000, -10000, 0, 0), rect(0, 0, 10000, 10000)});
    EXPECT_TRUE(width_scan(touching, width_entry()).empty());

    // These parallel vertical edges do not share a positive projection. Their
    // diagonal endpoint distance must not turn the broad blocks into a width hit.
    auto misaligned = merged({rect(-10000, 0, 10000, 10000), rect(11000, -10000, 31000, 0)});
    EXPECT_TRUE(width_scan(misaligned, width_entry()).empty());
}
TEST(Dfm, MinimumWidthConnectedNecksUseOneMinimumAndRejectClearance) {
    auto entry = width_entry(1500, 1500, 1500, 50);
    auto copper = merged({rect(0, 0, 12000, 1100), rect(12000, 1100, 24000, 2000),
                          rect(0, 2500, 24000, 3700)});
    auto findings = width_scan(copper, entry);
    ASSERT_EQ(findings.size(), 2u);
    std::vector<double> values;
    for (const auto &f : findings) {
        values.push_back(f.value);
        ASSERT_EQ(f.region.size(), 1u);
        auto mid = f.a.point + (f.b.point - f.a.point) * .5;
        EXPECT_GE(kl::inside_poly(f.region[0].begin_edge(), Point(mid)), 0);
    }
    std::sort(values.begin(), values.end());
    EXPECT_EQ(values, (std::vector<double>{900, 1200}));
}
TEST(Dfm, MinimumWidthRejectsInvalidRangesAndCancellation) {
    auto copper = rect(-10000, -600, 10000, 600);
    EXPECT_THROW(width_scan(copper, width_entry(2000, 1500, 2500)), std::range_error);
    EXPECT_THROW(width_scan(copper, width_entry(1500, 2000, 2500, -1)), std::range_error);
    auto material = width_material({copper});
    Job job;
    job.cancel = true;
    Stat stat;
    EXPECT_THROW(scanSerialWidth(copper, material, width_entry(), job, stat, [](Finding) {}), Cancelled);
}
TEST(Dfm, NotchUsesMergedIslandAndKeepsSameNet) {
    Board b;
    auto top = b.layer("top");
    // A shared base connects three fingers. A fourth, separate bar has only a spacing violation.
    b.add(top, box(0, 0, 17500, 5000), false, "GND");
    b.add(top, box(0, 4500, 5000, 18000), false, "GND");
    b.add(top, box(6000, 4500, 11000, 18000), false, "GND");
    b.add(top, box(12500, 4500, 17500, 18000), false, "GND");
    b.add(top, box(18300, 0, 23500, 18000), false, "VCC");
    auto doc = b.document();
    auto g = defaults(doc->read());
    auto notch = makeEntry(*lookup("R2D-003"), "notch");
    auto width = width_entry();
    notch.layer = width.layer = "top";
    g.entries.push_back(width);
    g.entries.push_back(notch);
    auto measure = [&](unsigned workers) {
        Job job{doc, std::make_shared<Group>(g), 1, doc->current_revision(), 1};
        job.gap = {GapMerge::Grouped, workers, true};
        return execute(job);
    };
    auto serial = measure(1);
    ASSERT_TRUE(serial.complete);
    ASSERT_EQ(serial.rules.size(), 3u);
    auto &spacing = serial.rules[0].layers.at(0);
    ASSERT_EQ(spacing.findings.size(), 1u);
    EXPECT_DOUBLE_EQ(spacing.findings.front().value, 800);
    EXPECT_TRUE(serial.rules[1].layers.at(0).findings.empty());
    auto &slots = serial.rules[2].layers.at(0);
    ASSERT_EQ(slots.findings.size(), 2u);
    EXPECT_DOUBLE_EQ(slots.findings[0].value, 1000);
    EXPECT_DOUBLE_EQ(slots.findings[1].value, 1500);
    EXPECT_EQ(slots.grades[0], 1u);
    EXPECT_EQ(slots.grades[1], 1u);
    EXPECT_EQ(slots.status, Status::Fail);
    EXPECT_EQ(serial.rules[2].parameterKey.find("minimum_notch@1/"), 0u);
    auto parallel = measure(4);
    ASSERT_TRUE(parallel.complete);
    auto &again = parallel.rules.at(2).layers.at(0);
    ASSERT_EQ(again.findings.size(), slots.findings.size());
    for (size_t i = 0; i < slots.findings.size(); ++i) {
        const auto &x = slots.findings[i], &y = again.findings[i];
        EXPECT_TRUE(x.a.ref.valid() && x.b.ref.valid());
        EXPECT_EQ(x.key, y.key);
        EXPECT_EQ(x.number, y.number);
    }
    EXPECT_EQ(std::count_if(parallel.stats.begin(), parallel.stats.end(), [](auto &s) {
        return s.op == "source_edges@1" && s.consumers.size() == 3;
    }), 1);
    g.entries.back().budget = 1;
    auto limited = measure(2);
    EXPECT_FALSE(limited.complete);
    EXPECT_TRUE(limited.rules.at(0).complete);
    EXPECT_TRUE(limited.rules.at(1).complete);
    EXPECT_EQ(limited.rules.at(2).layers.at(0).findings.size(), 1u);
}
TEST(Dfm, NotchCutoutAndStrictThreshold) {
    for (int width : {2000, 2500, 5000}) {
        Board b;
        auto top = b.layer("top");
        b.add(top, box(0, 0, 30000, 30000), false, "GND");
        b.add(top, box(5000, 5000, 5000 + width, 25000), true);
        auto doc = b.document();
        auto notch = makeEntry(*lookup("R2D-003"), "notch");
        notch.layer = "top";
        auto out = run(doc, Group{"slots", "slots", 1, {notch}});
        ASSERT_TRUE(out.passed);
        auto &l = out.rules.at(0).layers.at(0);
        EXPECT_EQ(l.findings.size(), width < 2500 ? 1u : 0u);
        if (width == 2000) {
            ASSERT_TRUE(l.minimum);
            EXPECT_EQ(l.minimum->grade, Grade::Green);
            EXPECT_DOUBLE_EQ(l.minimum->value, 2000);
        } else if (width == 5000)
            EXPECT_EQ(l.lower, 2500);
    }
}
TEST(Dfm, NotchIgnoresThinCopperAndSeparateIslands) {
    Board b;
    auto top = b.layer("top");
    b.add(top, box(0, 0, 600, 10000));
    b.add(top, box(1600, 0, 2200, 10000));
    auto doc = b.document();
    auto notch = makeEntry(*lookup("R2D-003"), "notch");
    notch.layer = "top";
    auto out = run(doc, Group{"slots", "slots", 1, {notch}});
    ASSERT_TRUE(out.passed);
    auto &l = out.rules.at(0).layers.at(0);
    EXPECT_TRUE(l.findings.empty());
    EXPECT_EQ(l.lower, notch.bands.green);
}
TEST(Dfm, CopperParallelOrderBudgetAndSharing) {
    Board b;
    auto top = b.layer("top");
    for (int y : {-40000, 0, 40000, 80000}) {
        b.add(top, box(0, y, 600, y + 10000), false, "GND");
        b.add(top, box(1600, y, 2200, y + 10000), false, "VCC");
    }
    auto doc = b.document();
    auto g = defaults(doc->read());
    auto smd = makeEntry(*lookup("R2D-011"), "smd");
    auto width = width_entry();
    smd.layer = width.layer = "top";
    g.entries.push_back(smd);
    g.entries.push_back(width);
    auto measure = [&](unsigned workers) {
        Job job{doc, std::make_shared<Group>(g), 1, doc->current_revision(), 1};
        job.gap = {GapMerge::Grouped, workers, true};
        return execute(job);
    };
    for (auto budget : {100u, 2u}) {
        g.entries[0].budget = budget;
        auto serial = measure(1);
        ASSERT_EQ(serial.rules.size(), 3u);
        ASSERT_EQ(serial.complete, budget == 100);
        ASSERT_EQ(serial.rules.front().layers.at(0).findings.size(), budget == 100 ? 4u : 2u);
        ASSERT_FALSE(serial.rules.back().layers.at(0).findings.empty());
        EXPECT_EQ(serial.rules.front().parameterKey.find("minimum_gap@1/"), 0u);
        for (auto workers : {2u, 4u}) {
            auto parallel = measure(workers);
            ASSERT_EQ(parallel.rules.size(), serial.rules.size());
            EXPECT_EQ(parallel.complete, serial.complete);
            EXPECT_TRUE(parallel.rules.back().complete);
            for (auto name : {"merge@1", "source_edges@1"}) {
                size_t count = 0;
                for (auto &stat : parallel.stats)
                    if (stat.op == name) {
                        ++count;
                        EXPECT_EQ(stat.consumers, (std::vector<std::string>{"1", "width"}));
                    }
                EXPECT_EQ(count, 1u);
            }
            for (size_t i : {0u, 2u}) {
                auto &a = serial.rules[i].layers.at(0);
                auto &b = parallel.rules[i].layers.at(0);
                EXPECT_EQ(a.grades, b.grades);
                EXPECT_EQ(a.units.count, b.units.count);
                ASSERT_EQ(a.findings.size(), b.findings.size());
                for (size_t j = 0; j < a.findings.size(); ++j) {
                    auto &x = a.findings[j], &y = b.findings[j];
                    EXPECT_EQ(x.key, y.key);
                    EXPECT_EQ(x.number, y.number);
                    EXPECT_EQ(x.value, y.value);
                    EXPECT_TRUE(x.a.edge == y.a.edge && x.b.edge == y.b.edge);
                }
            }
        }
    }
}
TEST(Dfm, WidthKeepsHolesAndDistantContourOutOfMeasurement) {
    // Exercise multiple levels of the contour tree and both hole orientations.
    // A distant sawtooth boundary cannot change a straight 1000 DBU neck.
    std::vector<Point> hull{{0, 0}, {0, 50000}};
    for (int x = 1000; x < 100000; x += 1000)
        hull.emplace_back(x, 50000 + (x / 1000 % 2) * 100);
    hull.emplace_back(100000, 50000);
    hull.emplace_back(100000, 0);
    Polygon outline;
    outline.assign_hull(hull.begin(), hull.end());
    auto holes = rect(5000, 8000, 49000, 40000) + rect(50000, 8000, 95000, 40000);
    auto copper = kl::Region(outline) - holes;
    auto entry = width_entry();
    entry.checkSpikes = false;
    auto findings = width_scan(copper, entry);
    ASSERT_EQ(findings.size(), 1u);
    auto &f = findings.front();
    EXPECT_EQ(f.widthKind, WidthKind::Neck);
    EXPECT_DOUBLE_EQ(f.value, 1000);
    EXPECT_DOUBLE_EQ(f.areaDbu2, 32000000);
    ASSERT_EQ(f.region.size(), 1u);
    EXPECT_TRUE((kl::Region(f.region.front()) ^ rect(49000, 8000, 50000, 40000)).empty());
}
TEST(Dfm, MissingJobInputsReturnDiagnostic) {
    Job job;
    auto result = execute(job);
    EXPECT_FALSE(result.complete);
    EXPECT_FALSE(result.passed);
    EXPECT_FALSE(result.diagnostics.empty());
    EXPECT_GE(result.ended, result.started);
}
TEST(Dfm, BoundedSchedulerRunsEachIndexOnceAndPropagatesErrors) {
    for (unsigned workers : {1u, 4u}) {
        Scheduler scheduler(workers);
        std::array<std::atomic_uint, 97> visits{};
        for (auto &v : visits)
            v = 0;
        std::atomic_uint active{0};
        scheduler.parallel(0, [](size_t) { ADD_FAILURE(); });
        scheduler.parallel(visits.size(), [&](size_t i) {
            EXPECT_LE(++active, std::min(2u, workers));
            ++visits.at(i);
            --active;
        }, 2);
        for (auto &v : visits)
            EXPECT_EQ(v.load(), 1u);
        EXPECT_THROW(scheduler.parallel(4, [&](size_t i) {
            if (i == 1)
                scheduler.parallel(16, [](size_t j) {
                    if (j == 3)
                        throw Cancelled{};
                });
        }), Cancelled);
        unsigned count = 0;
        scheduler.parallel(4, [&](size_t) { ++count; }, 1);
        EXPECT_EQ(count, 4u);
    }
}
TEST(Dfm, MixedLayersKeepIndependentMaterialAndShareWithinLayer) {
    Board board;
    Group group;
    auto smd = makeEntry(*lookup("R2D-011"), "smd");
    group.entries.push_back(smd); // wildcard, including the empty layer
    for (int w : {600, 1100, 0}) {
        auto name = std::to_string(w);
        auto id = board.layer(name);
        if (w)
            board.add(id, box(0, 0, 12000, w));
        auto width = width_entry(1500, 1500, 1500, 0);
        width.layer = width.key = name;
        group.entries.push_back(width);
    }
    auto result = run(board.document(), group);
    ASSERT_TRUE(result.complete);
    ASSERT_EQ(result.rules.size(), 4u);
    ASSERT_EQ(result.rules[0].layers.size(), 3u);
    for (size_t i = 1; i <= 2; ++i) {
        const auto &layer = result.rules[i].layers.at(0);
        ASSERT_EQ(layer.findings.size(), 1u);
        EXPECT_DOUBLE_EQ(layer.findings[0].value, i == 1 ? 600 : 1100);
    }
    EXPECT_EQ(result.rules[3].layers.at(0).status, Status::Empty);
    size_t resolved = 0;
    for (auto &stat : result.stats)
        if (stat.op == "resolve_material@1") {
            ++resolved;
            EXPECT_EQ(stat.consumers, (std::vector<std::string>{"smd", stat.layer}));
        }
    EXPECT_EQ(resolved, 3u);
}
TEST(Dfm, ParallelCopperLayersKeepPlanOrderAndSharedBudget) {
    Board board;
    for (auto name : {"first", "second", "third"}) {
        auto layer = board.layer(name);
        board.add(layer, box(0, 0, 10000, 1000));
        board.add(layer, box(0, 5000, 10000, 6100));
    }
    auto doc = board.document();
    Group g;
    for (auto name : {"third", "second", "first"}) {
        auto entry = width_entry(1500, 1500, 1500, 0);
        entry.layer = entry.key = name;
        g.entries.push_back(entry);
    }
    g.entries[1].budget = 1;
    Job job{doc, std::make_shared<Group>(g), 1, doc->current_revision(), 1};
    job.gap.workers = 4;
    job.maxLayers = 1;
    auto serial = execute(job);
    job.maxLayers = 3;
    size_t completed = 0;
    job.progress = [&](Progress p) {
        EXPECT_GE(p.done, completed);
        EXPECT_EQ(p.total, 3u);
        completed = p.done;
    };
    auto parallel = execute(job);
    ASSERT_EQ(serial.rules.size(), 3u);
    ASSERT_EQ(parallel.rules.size(), serial.rules.size());
    ASSERT_EQ(parallel.stats.size(), serial.stats.size());
    ASSERT_EQ(parallel.diagnostics.size(), 1u);
    EXPECT_EQ(parallel.diagnostics[0].entry, "second");
    for (size_t i = 0; i < serial.stats.size(); ++i) {
        EXPECT_EQ(parallel.stats[i].op, serial.stats[i].op);
        EXPECT_EQ(parallel.stats[i].consumers, serial.stats[i].consumers);
        EXPECT_EQ(parallel.stats[i].layer, serial.stats[i].layer);
    }
    for (size_t i = 0; i < serial.rules.size(); ++i) {
        auto &a = serial.rules[i].layers.at(0), &b = parallel.rules[i].layers.at(0);
        EXPECT_EQ(a.status, b.status);
        ASSERT_EQ(a.findings.size(), b.findings.size());
        for (size_t j = 0; j < a.findings.size(); ++j) {
            EXPECT_EQ(a.findings[j].key, b.findings[j].key);
            EXPECT_EQ(a.findings[j].number, b.findings[j].number);
        }
    }
    job.progress = [&](Progress) { job.cancel = true; };
    auto cancelled = execute(job);
    EXPECT_FALSE(cancelled.complete);
    EXPECT_NE(cancelled.state, serial.state);
}
TEST(Dfm, MinimumWidthSharesLayerWithSpacing) {
    Board b;
    auto layer = b.layer("top");
    b.add(layer, {0, 0, 600, 10000}, false, "GND");
    b.add(layer, {2600, 0, 3200, 10000}, false, "VCC");
    auto doc = b.document();
    auto width = makeEntry(*lookup("R2D-001"), "width");
    width.bands = {1500, 2000, 2500};
    width.failurePercent = 0;
    width.layer = "top";
    auto spacing = makeEntry(*lookup("R2D-002"), "spacing");
    spacing.bands = {500, 800, 1000};
    spacing.layer = "top";
    Group group;
    group.entries = {width, spacing};
    auto result = run(doc, group);
    ASSERT_EQ(result.rules.size(), 2u);
    auto &widthResult = result.rules.at(0);
    auto &spacingResult = result.rules.at(1);
    EXPECT_TRUE(widthResult.complete);
    EXPECT_TRUE(spacingResult.complete);
    ASSERT_EQ(widthResult.layers.size(), 1u);
    ASSERT_EQ(spacingResult.layers.size(), 1u);
    ASSERT_FALSE(widthResult.layers.at(0).findings.empty());
    EXPECT_EQ(widthResult.layers.at(0).findings.front().widthKind, WidthKind::Neck);
    EXPECT_TRUE(widthResult.layers.at(0).findings.front().a.ref.valid());
    EXPECT_TRUE(widthResult.layers.at(0).findings.front().b.ref.valid());
    EXPECT_TRUE(spacingResult.layers.at(0).findings.empty());
}
} // namespace

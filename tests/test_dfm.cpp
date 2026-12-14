#include "dfm/dfm.hpp"
#include "dfm/ops/geometry.hpp"
#include "db/builder.hpp"
#include "io/odb_importer.hpp"
#include <gtest/gtest.h>
#include <algorithm>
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
    // The 0.10 mm slot is a notch inside one merged copper pour. Copper
    // spacing only measures distinct copper regions, so only the 0.12 mm and
    // 0.18 mm region-to-region gaps remain.
    ASSERT_EQ(l.findings.size(), 2);
    EXPECT_EQ(l.grades[0], 1);
    EXPECT_EQ(l.grades[1], 1);
    EXPECT_NEAR(l.minimum->value, .12, 1e-8);
    EXPECT_NEAR(l.findings[0].value, .12, 1e-8);
    EXPECT_NEAR(l.findings[1].value, .18, 1e-8);
    EXPECT_TRUE(l.minimum->a.ref.valid());
    EXPECT_TRUE(l.minimum->b.ref.valid());
    auto &other = out.rules[1].layers.at(0);
    EXPECT_FALSE(other.minimum);
    EXPECT_EQ(other.lower, .25);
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
    EXPECT_NEAR(*l.lower, .25, 1e-8);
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
    EXPECT_NEAR(l.minimum->value, .20, 1e-8);
    EXPECT_EQ(l.minimum->grade, Grade::Green);
    ASSERT_EQ(l.findings.size(), 1u);
    EXPECT_NEAR(l.findings.front().value, .20, 1e-8);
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
    job.gap.workers = 2;
    std::vector<Polygon> polys;
    // Bridge the first two groups with a late, long polygon. The fourth
    // touches only at a corner and the last is an independent component.
    for (Box box : {Box(-420, -10, -390, 20), Box(390, 0, 420, 20), Box(-400, -4, 400, 2),
                    Box(420, 20, 450, 40), Box(1000, 0, 1030, 2)})
        polys.emplace_back(box);
    auto compare = [&](GapMerge mode, Coord width) {
        GapStats stats, baseline;
        kl::Region grouped, global;
        mergeGapMarkers(polys, width, job, mode, stats, grouped);
        mergeGapMarkers(polys, width, job, GapMerge::Global, baseline, global);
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
    EXPECT_DOUBLE_EQ(findings[0].value, kQ_MM);
    EXPECT_NEAR(findings[1].value, .12, 1e-8);
    EXPECT_NEAR(findings[2].value, .12, 1e-8);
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
    job.gap.workers = 4;
    GapStats stats, original;
    kl::Region grouped, global;
    mergeGapMarkers(polys, 100, job, GapMerge::Auto, stats, grouped);
    mergeGapMarkers(polys, 100, job, GapMerge::Global, original, global);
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
    EXPECT_EQ(classify(.150, {}), Grade::Yellow);
    EXPECT_EQ(classify(.151, {}), Grade::Yellow);
    EXPECT_EQ(classify(.200, {}), Grade::Green);
    EXPECT_EQ(classify(.250, {}), Grade::Clear);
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
        EXPECT_NEAR(l.minimum->value, .1, 1e-6);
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
} // namespace

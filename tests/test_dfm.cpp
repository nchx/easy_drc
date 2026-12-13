#include "dfm/dfm.hpp"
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

#include "io/gerber.hpp"
#include "io/excellon.hpp"
#include "board3d/board.hpp"
#include "io/odb_importer.hpp"
#include "odb_fixture.hpp"
#include <gtest/gtest.h>

namespace {
using namespace easydrc;
TEST(Gerber, DrillSpansSlotsAndConflicts) {
    namespace d = easydrc::db;
    d::Drill hole;
    hole.kind = d::DrillKind::Through;
    hole.location = {-1,500000};
    hole.plating = d::Plating::Plated;
    hole.diameter_mm = .3;
    hole.drill_diameter_mm = .35;
    hole.start_layer = "top";
    hole.end_layer = "bot";
    hole.span_confirmed = true;
    auto slot = hole;
    slot.kind = d::DrillKind::Slot;
    slot.location = {1000000,1000000};
    slot.slot_width_mm = .4;
    slot.slot_height_mm = 1.4;
    slot.plating = d::Plating::Unplated;
    auto blind = hole;
    blind.end_layer = "inner";
    blind.kind = d::DrillKind::Blind;
    std::vector<std::string> names{"TOP","Inner","BOT"};
    auto files = io::drillFiles({hole,slot,blind},names);
    ASSERT_EQ(files.size(),3);
    EXPECT_EQ(files[0].name,"PTH-L1-L2.drl");
    EXPECT_EQ(files[1].name,"PTH-L1-L3.drl");
    EXPECT_NE(files[1].contents.find("T01C0.300000"),std::string::npos);
    EXPECT_NE(files[1].contents.find("X-0.000002Y1.000000"),std::string::npos);
    EXPECT_EQ(files[2].name,"NPTH-L1-L3.drl");
    EXPECT_NE(files[2].contents.find("X2.000000Y1.500000G85X2.000000Y2.500000"),std::string::npos);
    EXPECT_THROW(io::drillFiles({hole,hole},names),std::runtime_error);
    hole.plating = d::Plating::Unknown;
    EXPECT_THROW(io::drillFiles({hole},names),std::runtime_error);
}
TEST(Gerber, RenderFixture) {
    auto path = fixture::make_f1("gerber-render");
    fixture::write_file(path / "steps/pcb/layers/top/features", fixture::f1_top_features() +
        "$3 r400\nP 8.000002 2 2 P 0 0;\nP 8.000002 2 1 N 0 0;\nP 8.000002 2 3 P 0 0;\n");
    easydrc::db::PcbDocument doc;
    auto result = io::import_odb_directory(doc, path);
    ASSERT_TRUE(result.ok) << result.error;
    auto v = doc.read();
    auto step = v.root_step();
    int count = 0;
    for (auto &layer : io::gerberLayers(v, step)) {
        if (layer.id.valid() && layer.name != "top") continue;
        std::ostringstream a,b;
        io::writeGerber(a,v,step,layer.id);
        io::writeGerber(b,v,step,layer.id);
        ASSERT_EQ(a.str(),b.str());
        if (layer.id.valid()) {
            EXPECT_NE(a.str().find("X8000002Y2000000D03*"),std::string::npos);
            EXPECT_NE(a.str().find("%LPC*%"),std::string::npos);
            EXPECT_NE(a.str().find("G02*"),std::string::npos);
        }
        fixture::write_file(path.parent_path() / (layer.name + ".gbr"), a.str());
        ++count;
    }
    EXPECT_EQ(count,2);
}
TEST(Gerber, NegativeOriginAndFullCircle) {
    auto path = fixture::make_f1("gerber-circle");
    fixture::write_file(path / "steps/pcb/layers/top/features",
        "UNITS=MM\n$1 r100\nA -1.000002 0 -1.000002 0 0 0 1 P 0 N;\n");
    easydrc::db::PcbDocument doc;
    ASSERT_TRUE(io::import_odb_directory(doc, path).ok);
    auto v = doc.read();
    for (auto &layer : io::gerberLayers(v, v.root_step())) {
        if (layer.name != "top") continue;
        std::ostringstream out;
        io::writeGerber(out, v, v.root_step(), layer.id);
        EXPECT_NE(out.str().find("G03*\nX1000002Y0I1000002J0D01*\nX-1000002Y0I-1000002J0D01*"), std::string::npos);
        return;
    }
    FAIL() << "Missing top";
}
TEST(Gerber, MissingAperture) {
    easydrc::db::PcbDocument doc;
    auto path = fixture::make_f1("gerber-invalid");
    fixture::write_file(path / "steps/pcb/layers/top/features", "UNITS=MM\nP 5 5 77 P 0 0;\n");
    auto result = io::import_odb_directory(doc, path);
    ASSERT_TRUE(result.ok) << result.error;
    auto v = doc.read();
    for (auto &layer : io::gerberLayers(v, v.root_step())) {
        if (layer.name != "top") continue;
        std::ostringstream out;
        EXPECT_THROW(io::writeGerber(out,v,v.root_step(),layer.id),std::runtime_error);
        return;
    }
    FAIL() << "missing layer";
}
TEST(Gerber, RealCopperAndProfiles) {
    for (auto name : {"rk3368_v1_0", "sailwind_nbiot-1"}) {
        const auto source = fixture::repo_root() / "data" / name;
        if (!std::filesystem::exists(source)) GTEST_SKIP() << name;
        SCOPED_TRACE(name);
        easydrc::db::PcbDocument doc;
        auto result = io::import_odb_directory(doc, source);
        ASSERT_TRUE(result.ok) << result.error;
        auto v = doc.read();
        auto step = v.root_step();
        auto input = board3d::capture_input(v, step);
        ASSERT_TRUE(input.capture_ok);
        EXPECT_NO_THROW(board3d::verify_profile_routing(input));
        for (auto &d : input.drills)
            ASSERT_NE(d.plating, easydrc::db::Plating::Unknown) << d.diameter_mm;
        auto path = fixture::make_temp_root(std::string("gerber-") + name);
        int copper = 0;
        for (auto &layer : io::gerberLayers(v, step)) {
            if (!layer.id.valid()) continue;
            auto l = v.find<easydrc::db::LayerDefinition>(layer.id);
            if (l->matrix_type != easydrc::db::LayerType::Signal) {
                std::ofstream extra(path / (std::to_string(l->row) + "-layer.gbr"));
                EXPECT_NO_THROW(io::writeGerber(extra, v, step, layer.id));
                continue;
            }
            SCOPED_TRACE(layer.name);
            std::ofstream out(path / (std::to_string(++copper) + ".gbr"));
            ASSERT_NO_THROW(io::writeGerber(out, v, step, layer.id));
        }
        EXPECT_GT(copper, 0);
        std::ofstream out(path / "Profile.gbr");
        ASSERT_NO_THROW(io::writeGerber(out, v, step, {}));
    }
}
} // namespace

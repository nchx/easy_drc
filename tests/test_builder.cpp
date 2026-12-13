#include "db/builder.hpp"
#include "db/document.hpp"
#include "io/odb_importer.hpp"
#include "odb_fixture.hpp"

#include <gtest/gtest.h>

using namespace easydrc;
namespace edb = easydrc::db;

namespace {

edb::StepDefinition step_with_profile(const std::string& name) {
    edb::StepDefinition step;
    step.name = name;
    step.units = edb::Units::Millimeters;
    std::vector<edb::Point> hull{
        edb::Point(0, 0), edb::Point(200000, 0),
        edb::Point(200000, 100000), edb::Point(0, 100000)};
    edb::Polygon profile;
    profile.assign_hull(hull.begin(), hull.end());
    step.profile_complete = true;
    return step;
}

} // namespace

// E04 格式无关构建：内存 builder 生成与夹具等价的最小文档。
TEST(Builder, E04_InMemoryDocument) {
    edb::DocumentBuilder builder;
    auto step = step_with_profile("mem");
    const auto step_id = builder.add(edb::EntityPayload{step});
    ASSERT_TRUE(step_id.valid());

    edb::LayerDefinition layer;
    layer.name = "top";
    layer.matrix_context = edb::LayerContext::Board;
    layer.matrix_type = edb::LayerType::Signal;
    layer.row = 1;
    layer.header.definition_id = step_id;
    const auto layer_id = builder.add(edb::EntityPayload{layer});
    ASSERT_TRUE(layer_id.valid());

    edb::Surface copper;
    copper.header.definition_id = step_id;
    copper.header.layer = "top";
    std::vector<edb::Point> copper_hull{
        edb::Point(130000, 30000), edb::Point(170000, 30000),
        edb::Point(170000, 70000), edb::Point(130000, 70000)};
    edb::Polygon copper_polygon;
    copper_polygon.assign_hull(copper_hull.begin(), copper_hull.end());
    copper.outline = edb::OutlineBlock::from_polygon(copper_polygon);
    const auto copper_id = builder.add(edb::EntityPayload{copper});
    ASSERT_TRUE(copper_id.valid());

    builder.manifest.units = edb::Units::Millimeters;
    builder.manifest.source_units = "MM";
    builder.manifest.product_model_name = "MEM";

    edb::PcbDocument doc;
    const auto result = doc.adopt(builder.finish(), std::make_shared<const edb::SourceRecordStore>(),
                                  builder.manifest);
    ASSERT_TRUE(result.ok) << result.error;

    auto view = doc.read();
    EXPECT_EQ(view.root_step(), step_id);
    ASSERT_NE(view.find<edb::Surface>(copper_id), nullptr);
    EXPECT_EQ(view.find<edb::Surface>(copper_id)->header.layer, "top");
    ASSERT_NE(view.by_layer("top"), nullptr);
    EXPECT_EQ(view.by_layer("top")->size(), 1u);
    const auto candidates = view.query_bbox(edb::Box(150000, 50000, 150001, 50001));
    bool found = false;
    for (const auto& ref : candidates)
        if (ref.type == edb::EntityType::Surface && ref.id == copper_id)
            found = true;
    EXPECT_TRUE(found);
    // 候选是保守集合：StepDefinition 的板框包络也在其中，由调用方精确过滤。
}

// I02 取消：中途取消不发布，文档保持原状。
TEST(Builder, I02_Cancellation) {
    const auto job = fixture::make_f1();
    edb::PcbDocument doc;
    int checks = 0;
    const auto result = io::import_odb_directory(doc, job, "importer", [&] {
        return ++checks > 0; // 第一次检查即取消
    });
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "cancelled");
    EXPECT_EQ(doc.current_revision(), 1u);
    EXPECT_EQ(doc.read().store().size(), 0u);
    EXPECT_TRUE(doc.read().sources().files().empty());
}

// I02 结构错误：递归 Step 引用与大小写歧义层目录都拒绝发布。
TEST(Builder, I02_StructuralErrors) {
    const auto cycle_job = fixture::make_f2("f2-cycle");
    fixture::write_file(cycle_job / "steps" / "pcb" / "stephdr",
                        "UNITS=MM\nSTEP-REPEAT {\nNAME=pcb\nX=0\nY=0\nNX=1\nNY=1\n}\n");
    fixture::write_file(cycle_job / "steps" / "panel" / "stephdr",
                        "UNITS=MM\nSTEP-REPEAT {\nNAME=pcb\nX=0\nY=0\nNX=1\nNY=1\n}\n");
    edb::PcbDocument cycle_doc;
    const auto cycle_result = io::import_odb_directory(cycle_doc, cycle_job);
    EXPECT_FALSE(cycle_result.ok);
    EXPECT_NE(cycle_result.error.find("recursive"), std::string::npos);
    EXPECT_EQ(cycle_doc.read().store().size(), 0u);

    // Windows 文件系统不区分大小写，无法创建仅大小写不同的两个目录；
    // 用 matrix 中大小写冲突的层名验证同一拒绝路径。
    const auto case_job = fixture::make_f1("f1-case");
    fixture::write_file(case_job / "matrix" / "matrix",
                        fixture::f1_matrix() +
                            "LAYER {\nNAME=TOP\nROW=4\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n");
    edb::PcbDocument case_doc;
    const auto case_result = io::import_odb_directory(case_doc, case_job);
    EXPECT_FALSE(case_result.ok);
    EXPECT_NE(case_result.error.find("ambiguous matrix layer"), std::string::npos);
    EXPECT_EQ(case_doc.read().store().size(), 0u);
}

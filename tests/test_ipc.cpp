#include "automation/service.hpp"
#include <gtest/gtest.h>

namespace {
namespace ipc = easydrc::ipc;
namespace edb = easydrc::db;

ipc::Response call(ipc::Service& service, const ipc::Request& request) {
    ipc::Response response;
    EXPECT_TRUE(response.ParseFromString(service.handle(request.SerializeAsString())));
    return response;
}

TEST(Ipc, DesktopRequiresHandshakeAndRejectsOfflineOperations) {
    ipc::Service service([](const auto*) { return std::vector<ipc::Target>{}; }, "secret");
    ipc::Request request;
    request.mutable_projects();
    EXPECT_EQ(call(service, request).error().code(), "ACCESS_DENIED");
    request.mutable_hello()->set_major(2);
    EXPECT_EQ(call(service, request).error().code(), "VERSION_MISMATCH");
    request.mutable_hello()->set_major(1);
    EXPECT_EQ(call(service, request).error().code(), "ACCESS_DENIED");
    request.mutable_hello()->set_token("secret");
    EXPECT_TRUE(call(service, request).welcome().desktop());
    request.mutable_open()->set_path("unknown");
    EXPECT_EQ(call(service, request).error().code(), "ACCESS_DENIED");
    request.mutable_check();
    EXPECT_EQ(call(service, request).error().code(), "ACCESS_DENIED");
    request.mutable_close();
    EXPECT_EQ(call(service, request).error().code(), "ACCESS_DENIED");
}

TEST(Ipc, FrozenSelectionAndRevisionGuard) {
    ipc::Target target;
    target.doc = std::make_shared<edb::PcbDocument>();
    target.active = true;
    edb::StepDefinition step;
    step.name = "pcb";
    ASSERT_TRUE(target.doc->insert(step).ok);
    target.step = target.doc->read().by_type(edb::EntityType::StepDefinition)->front();
    edb::LayerDefinition layer;
    layer.name = "top";
    layer.matrix_type = edb::LayerType::Signal;
    ASSERT_TRUE(target.doc->insert(layer).ok);
    edb::LineStroke line;
    line.header.layer_id = target.doc->read().by_type(edb::EntityType::LayerDefinition)->front();
    line.header.definition_id = target.step;
    line.header.layer = layer.name;
    line.width_mm = 0.1;
    for (int y : {0, 100000}) {
        line.seg = edb::Edge(edb::Point(0, y), edb::Point(500000, y));
        ASSERT_TRUE(target.doc->insert(line).ok);
    }
    {
        auto v = target.doc->read();
        for (auto id : *v.by_type(edb::EntityType::LineStroke))
            target.selection.push_back({edb::EntityType::LineStroke, id});
    }
    ipc::Service service([&](const auto*) { return std::vector<ipc::Target>{target}; });
    ipc::Request request;
    request.mutable_hello()->set_major(1);
    ASSERT_TRUE(call(service, request).has_welcome());
    request.mutable_bind()->set_capture_selection(true);
    auto binding = call(service, request);
    ASSERT_TRUE(binding.has_context());
    target.selection.clear();
    target.active = false;
    ipc::Request query;
    query.mutable_query()->set_kind(ipc::Query::SELECTION);
    query.mutable_query()->set_limit(20);
    query.mutable_query()->set_context_id(binding.context().id());
    auto page = call(service, query);
    ASSERT_EQ(page.page().objects_size(), 2);
    request.mutable_measure()->set_context_id(binding.context().id());
    request.mutable_measure()->set_a(page.page().objects(0).id());
    request.mutable_measure()->set_b(page.page().objects(1).id());
    EXPECT_NEAR(call(service, request).distance().value_mm(), 0.2, 1e-12);
    ipc::Request region;
    auto g = region.mutable_geometry();
    g->set_context_id(binding.context().id());
    g->set_layer(layer.name);
    g->set_op(ipc::Geometry::COPPER);
    g->add_object_ids(page.page().objects(0).id());
    auto first = call(service, region);
    ASSERT_TRUE(first.has_geometry()) << first.error().message();
    const auto& objectId = page.page().objects(0).id();
    // Filtered lookup and the material cache must enforce the same scoped identity.
    g->set_object_ids(0, "wrong/" + objectId.substr(objectId.find('/') + 1));
    EXPECT_EQ(call(service, region).error().code(), "OBJECT_NOT_FOUND");
    g->clear_object_ids();
    ASSERT_TRUE(call(service, region).has_geometry());
    g->add_object_ids(objectId + "x");
    EXPECT_EQ(call(service, region).error().code(), "OBJECT_NOT_FOUND");
    g->set_object_ids(0, objectId);
    g->add_object_ids(objectId);
    auto cached = call(service, region);
    ASSERT_TRUE(cached.has_geometry());
    EXPECT_DOUBLE_EQ(cached.geometry().area_mm2(), first.geometry().area_mm2());
    g->clear_object_ids();
    g->add_object_ids(page.page().objects(1).id());
    auto second = call(service, region);
    ASSERT_TRUE(second.has_geometry());
    g->set_op(ipc::Geometry::DISTANCE);
    g->set_a(first.geometry().handle());
    g->set_b(second.geometry().handle());
    EXPECT_NEAR(call(service, region).geometry().distance().value_mm(), 0.1, 1e-9);
    ASSERT_TRUE(target.doc->insert(line).ok);
    EXPECT_EQ(call(service, region).error().code(), "REVISION_CONFLICT");
    EXPECT_EQ(call(service, query).error().code(), "REVISION_CONFLICT");
    EXPECT_EQ(call(service, request).error().code(), "REVISION_CONFLICT");
    target.doc->close();
    EXPECT_EQ(call(service, query).error().code(), "DOCUMENT_CLOSED");
}
TEST(Ipc, NegativeExposureOnlyErasesEarlierCopper) {
    ipc::Target t;
    t.active = true;
    t.doc = std::make_shared<edb::PcbDocument>();
    edb::StepDefinition step;
    step.name = "pcb";
    ASSERT_TRUE(t.doc->insert(step).ok);
    t.step = t.doc->read().by_type(edb::EntityType::StepDefinition)->front();
    edb::LayerDefinition layer;
    layer.name = "L1";
    layer.matrix_type = edb::LayerType::Signal;
    ASSERT_TRUE(t.doc->insert(layer).ok);
    edb::LineStroke line;
    line.header.layer_id = t.doc->read().layer_id("L1");
    line.header.definition_id = t.step;
    line.header.layer = layer.name;
    line.seg = edb::Edge(edb::Point(0, 0), edb::Point(500000, 0));
    for (int i = 0; i < 3; ++i) {
        line.header.draw_order = i;
        line.header.polarity = i == 1 ? edb::Polarity::Negative : edb::Polarity::Positive;
        line.width_mm = i == 2 ? 0.1 : 0.3;
        ASSERT_TRUE(t.doc->insert(line).ok);
    }
    ipc::Service service([&](const auto*) { return std::vector<ipc::Target>{t}; });
    ipc::Request req;
    req.mutable_hello()->set_major(1);
    ASSERT_TRUE(call(service, req).has_welcome());
    req.mutable_bind();
    auto ctx = call(service, req).context();
    auto g = req.mutable_geometry();
    g->set_context_id(ctx.id());
    g->set_op(ipc::Geometry::COPPER);
    g->set_layer("L1");
    auto r = call(service, req);
    ASSERT_TRUE(r.has_geometry()) << r.error().message();
    EXPECT_NEAR(r.geometry().area_mm2(), .1 + .0025 * 3.14159265, .00002);
}
} // namespace

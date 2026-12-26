#include "db/content.hpp"
#include "db/geometry_types.hpp"
#include "db/transform.hpp"

#include <gtest/gtest.h>

using namespace easydrc;
namespace edb = easydrc::db;

// G01 单位与极限：半格舍入、溢出预检、圆弧包络与方向（KLayout db 类型）。
TEST(Geometry, G01_UnitsRoundingAndLimits) {
    EXPECT_EQ(edb::round_mm_to_coord(0.0), 0);
    EXPECT_EQ(edb::round_mm_to_coord(0.000001), 1);   // 半格向离零方向
    EXPECT_EQ(edb::round_mm_to_coord(-0.000001), -1);
    EXPECT_EQ(edb::round_mm_to_coord(1.0), 500000);
    EXPECT_DOUBLE_EQ(edb::coord_to_mm(500000), 1.0);
    EXPECT_TRUE(edb::coord_quantizable(4294.0));
    EXPECT_EQ(edb::round_mm_to_coord(66.543945), 33271973);
    EXPECT_EQ(edb::round_mm_to_coord(-66.543945), -33271973);
    EXPECT_EQ(edb::round_mm_to_coord(66.5439449999), 33271972);
    EXPECT_EQ(edb::round_mm_to_coord(4294.967294), edb::kCoordMax);
    EXPECT_EQ(edb::round_mm_to_coord(-4294.967296), edb::kCoordMin);
    EXPECT_THROW(edb::round_mm_to_coord(4294.967296), std::out_of_range);
    EXPECT_THROW(edb::round_mm_to_coord(-4294.967298), std::out_of_range);
    EXPECT_FALSE(edb::coord_quantizable(1.0e9));

    edb::Arc half;
    half.start = edb::Point(0, 0);
    half.end = edb::Point(10000, 0);
    half.center = edb::Point(5000, 5000);
    half.clockwise = true;
    const auto box = half.bbox();
    EXPECT_FALSE(box.empty());
    EXPECT_LE(box.p1().x(), 0);
    EXPECT_GE(box.p2().x(), 10000);
    EXPECT_GE(box.p2().y(), 5000);

    edb::Box a(0, 0, 10, 10);
    edb::Box b(5, 5, 20, 20);
    EXPECT_TRUE(a.overlaps(b));
    EXPECT_FALSE(a.contains(edb::Point(11, 5)));
    EXPECT_TRUE((a + b) == edb::Box(0, 0, 20, 20));

    edb::Polygon square;
    const std::vector<edb::Point> points{edb::Point(0, 0), edb::Point(100, 0),
                                         edb::Point(100, 100), edb::Point(0, 100)};
    square.assign_hull(points.begin(), points.end());
    EXPECT_EQ(square.hull().size(), 4u);
    EXPECT_EQ(square.box(), edb::Box(0, 0, 100, 100));
}

// 内容编码：同一语义载荷得到同一键；不同值得到不同键。
TEST(Geometry, ContentKeyStability) {
    edb::LineStroke line;
    line.header.type = edb::EntityType::LineStroke;
    line.header.id = edb::EntityId{1, 1};
    line.seg = edb::Edge(edb::Point(0, 0), edb::Point(100, 100));
    auto copy = line;
    EXPECT_EQ(edb::content_key(edb::EntityPayload{line}), edb::content_key(edb::EntityPayload{copy}));
    copy.width_mm = 0.5;
    EXPECT_NE(edb::content_key(edb::EntityPayload{line}), edb::content_key(edb::EntityPayload{copy}));
    EXPECT_EQ(edb::content_hash(edb::EntityPayload{line}), edb::content_hash(edb::EntityPayload{line}));
}
TEST(Geometry, OccurrenceIdentityAndTransformsIncludeTypeAndArrayCell) {
    edb::Store store;
    const auto pad = store.add(edb::Flash{});
    const auto line = store.add(edb::LineStroke{});
    ASSERT_EQ(pad, line);
    edb::StepInstance inner, outer;
    inner.nx = 2;
    inner.dx_mm = 2;
    inner.edits.push_back({pad, 1, 0, 10000, 0, 0, edb::EntityType::Flash});
    outer.angle_deg = 90;
    outer.mirror = true;
    const auto i = store.add(inner);
    outer.edits.push_back({pad, 0, 0, 0, 5000, 0, edb::EntityType::Flash, {{i, 1, 0}}});
    const auto o = store.add(outer);
    edb::OccurrenceRef occurrence{{1, 1}, {{o, 0, 0}, {i, 1, 0}}, {edb::EntityType::Flash, pad}};
    auto wire = occurrence;
    wire.local = {edb::EntityType::LineStroke, line};
    auto sibling = occurrence;
    sibling.path.back().ix = 0;
    EXPECT_FALSE(occurrence == wire);
    EXPECT_FALSE(occurrence == sibling);
    edb::Content first, second, third;
    first.put(occurrence);
    second.put(wire);
    third.put(sibling);
    EXPECT_NE(first.bytes, second.bytes);
    EXPECT_NE(first.bytes, third.bytes);
    EXPECT_EQ(edb::transform_to_root(store, occurrence.path, {}, occurrence.local), edb::Point(-5000,-1010000));
    EXPECT_EQ(edb::transform_to_root(store, wire.path, {}, wire.local), edb::Point(0,-1000000));
    EXPECT_EQ(edb::transform_to_root(store, occurrence.path, {}), edb::Point(0,-1000000));
    EXPECT_EQ(edb::transform_to_root(store, sibling.path, {}, sibling.local), edb::Point(0,0));
}

TEST(Geometry, SurfaceFullCircleRetainsArcAndRespectsTolerance) {
    const easydrc::db::Point center{0, 0};
    const easydrc::db::Point start{5000000, 0};
    const easydrc::db::Arc arc{start, start, center, false};
    const easydrc::db::OutlineBlock outline({{{arc}, {}}});
    EXPECT_TRUE(std::holds_alternative<easydrc::db::Arc>(outline.islands().front().outer.front()));
    EXPECT_EQ(outline.bbox(), easydrc::db::Box(-5000000, -5000000, 5000000, 5000000));
    const auto coarse = outline.polygons(0.2);
    const auto fine = outline.polygons(0.002);
    EXPECT_GT(fine.front().hull().size(), coarse.front().hull().size());
    EXPECT_EQ(easydrc::db::tessellate_arc(arc, 0.01).back(), start);
}

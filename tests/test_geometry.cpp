#include "db/content.hpp"
#include "db/geometry_types.hpp"

#include <gtest/gtest.h>

using namespace easydrc;
namespace edb = easydrc::db;

// G01 单位与极限：半格舍入、溢出预检、圆弧包络与方向（KLayout db 类型）。
TEST(Geometry, G01_UnitsRoundingAndLimits) {
    EXPECT_EQ(edb::round_mm_to_coord(0.0), 0);
    EXPECT_EQ(edb::round_mm_to_coord(0.00005), 1);   // 半格向离零方向
    EXPECT_EQ(edb::round_mm_to_coord(-0.00005), -1);
    EXPECT_EQ(edb::round_mm_to_coord(1.0), 10000);
    EXPECT_DOUBLE_EQ(edb::coord_to_mm(10000), 1.0);
    EXPECT_TRUE(edb::coord_quantizable(200000.0));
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

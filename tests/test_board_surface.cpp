#include "board3d/board.hpp"
#include "db/entities.hpp"
#include "view/board_surface.hpp"

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QSize>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace {

namespace edb = easydrc::db;
namespace b3 = easydrc::board3d;
namespace view = easydrc::view;

edb::Box box_mm(double left, double bottom, double right, double top) {
    return edb::Box(edb::round_mm_to_coord(left),
                    edb::round_mm_to_coord(bottom),
                    edb::round_mm_to_coord(right),
                    edb::round_mm_to_coord(top));
}

view::LayerInput make_layer_input() {
    view::LayerInput input;
    input.root = edb::EntityId(1, 1);
    return input;
}

void add_surface(view::LayerInput& input, const std::string& layer,
                 int64_t draw_order, const edb::Box& bounds) {
    static uint32_t next_slot = 100;
    const edb::EntityId id(next_slot++, 1);
    const edb::EntityRef ref{edb::EntityType::Surface, id};

    edb::Surface surface;
    surface.header.id = id;
    surface.header.definition_id = input.root;
    surface.header.layer = layer;
    surface.header.draw_order = draw_order;
    surface.header.polarity = edb::Polarity::Positive;
    surface.role = edb::SurfaceRole::Artwork;
    surface.outline =
        edb::OutlineBlock::from_polygon(edb::Polygon(bounds));

    input.objects.emplace(ref, edb::EntityPayload{std::move(surface)});
}

b3::BoardMeshPtr make_board_mesh() {
    auto mesh = std::make_shared<b3::BoardMesh>();
    mesh->origin_mm = {0.0f, 0.0f, 0.0f};
    mesh->bounds_mm.minimum = {-10.0f, -5.0f, -1.6f};
    mesh->bounds_mm.maximum = {10.0f, 5.0f, 0.0f};
    mesh->material_area_mm2 = 200.0;
    mesh->surface_area_mm2 = 496.0;
    mesh->volume_mm3 = 320.0;
    mesh->closed_manifold = true;

    const auto add_vertex = [&](float x, float y, float z, float nz,
                                float u, float v) {
        b3::MeshVertex vertex;
        vertex.px = x;
        vertex.py = y;
        vertex.pz = z;
        vertex.nz = nz;
        vertex.u = u;
        vertex.v = v;
        mesh->vertices.push_back(vertex);
    };
    add_vertex(-10.0f, -5.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    add_vertex(10.0f, -5.0f, 0.0f, 1.0f, 1.0f, 0.0f);
    add_vertex(10.0f, 5.0f, 0.0f, 1.0f, 1.0f, 1.0f);
    add_vertex(-10.0f, 5.0f, 0.0f, 1.0f, 0.0f, 1.0f);
    add_vertex(-10.0f, -5.0f, -1.6f, -1.0f, 0.0f, 0.0f);
    add_vertex(10.0f, -5.0f, -1.6f, -1.0f, 1.0f, 0.0f);
    add_vertex(10.0f, 5.0f, -1.6f, -1.0f, 1.0f, 1.0f);
    add_vertex(-10.0f, 5.0f, -1.6f, -1.0f, 0.0f, 1.0f);
    mesh->indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6};

    b3::MeshGroup top;
    top.kind = b3::MeshGroupKind::TopFace;
    top.id = "board-top";
    top.first_vertex = 0;
    top.vertex_count = 4;
    top.first_index = 0;
    top.index_count = 6;
    mesh->groups.push_back(top);

    b3::MeshGroup bottom;
    bottom.kind = b3::MeshGroupKind::BottomFace;
    bottom.id = "board-bottom";
    bottom.first_vertex = 4;
    bottom.vertex_count = 4;
    bottom.first_index = 6;
    bottom.index_count = 6;
    mesh->groups.push_back(bottom);
    return mesh;
}

b3::BoardMeshPtr make_asymmetric_face_mesh() {
    auto mesh = std::make_shared<b3::BoardMesh>();
    mesh->origin_mm = {0.0f, 0.0f, 0.0f};
    mesh->bounds_mm.minimum = {-10.0f, -5.0f, -1.6f};
    mesh->bounds_mm.maximum = {10.0f, 5.0f, 0.0f};
    mesh->material_area_mm2 = 184.0;
    mesh->surface_area_mm2 = 464.0;
    mesh->volume_mm3 = 294.4;
    mesh->closed_manifold = true;

    const auto add_quad = [&](double left, double bottom, double right,
                              double top, float z, float nz) {
        const uint32_t first = static_cast<uint32_t>(mesh->vertices.size());
        const auto add_vertex = [&](double x, double y) {
            b3::MeshVertex vertex;
            vertex.px = static_cast<float>(x);
            vertex.py = static_cast<float>(y);
            vertex.pz = z;
            vertex.nz = nz;
            mesh->vertices.push_back(vertex);
        };
        add_vertex(left, bottom);
        add_vertex(right, bottom);
        add_vertex(right, top);
        add_vertex(left, top);
        mesh->indices.insert(mesh->indices.end(),
                             {first, first + 1, first + 2,
                              first, first + 2, first + 3});
    };

    // The top face has a 4 x 4 mm opening, while the bottom face remains solid.
    add_quad(-10.0, -5.0, -2.0, 5.0, 0.0f, 1.0f);
    add_quad(2.0, -5.0, 10.0, 5.0, 0.0f, 1.0f);
    add_quad(-2.0, 2.0, 2.0, 5.0, 0.0f, 1.0f);
    add_quad(-2.0, -5.0, 2.0, -2.0, 0.0f, 1.0f);

    b3::MeshGroup top;
    top.kind = b3::MeshGroupKind::TopFace;
    top.id = "board-top";
    top.first_vertex = 0;
    top.vertex_count = mesh->vertices.size();
    top.first_index = 0;
    top.index_count = mesh->indices.size();
    mesh->groups.push_back(top);

    const size_t bottom_first_index = mesh->indices.size();
    const size_t bottom_first_vertex = mesh->vertices.size();
    add_quad(-10.0, -5.0, 10.0, 5.0, -1.6f, -1.0f);

    b3::MeshGroup bottom;
    bottom.kind = b3::MeshGroupKind::BottomFace;
    bottom.id = "board-bottom";
    bottom.first_vertex = bottom_first_vertex;
    bottom.vertex_count = mesh->vertices.size() - bottom_first_vertex;
    bottom.first_index = bottom_first_index;
    bottom.index_count = mesh->indices.size() - bottom_first_index;
    mesh->groups.push_back(bottom);
    return mesh;
}

void append_layer(view::BoardSurfaceInput& input,
                  view::BoardSurfaceLayerRole role,
                  view::LayerInput layer) {
    input.layers.push_back({role, std::move(layer)});
}

QPoint pixel_for_mm(const b3::BoardMesh& mesh, const QSize& size,
                    double x, double y) {
    const double width =
        double(mesh.bounds_mm.maximum.x) - double(mesh.bounds_mm.minimum.x);
    const double height =
        double(mesh.bounds_mm.maximum.y) - double(mesh.bounds_mm.minimum.y);
    const double sx = std::max(1, size.width() - 1) / width;
    const double sy = std::max(1, size.height() - 1) / height;
    return QPoint(
        int(std::lround((x - double(mesh.bounds_mm.minimum.x)) * sx)),
        int(std::lround((y - double(mesh.bounds_mm.minimum.y)) * sy)));
}

QColor pixel_at(const QImage& image, const b3::BoardMesh& mesh,
                double x, double y) {
    return image.pixelColor(pixel_for_mm(mesh, image.size(), x, y));
}

void expect_exposed_copper(const QColor& color) {
    EXPECT_GT(color.red(), 180);
    EXPECT_GT(color.green(), 150);
    EXPECT_GT(color.blue(), 80);
}

void expect_solder_mask(const QColor& color) {
    EXPECT_LT(color.red(), 80);
    EXPECT_GT(color.green(), 60);
    EXPECT_LT(color.blue(), 100);
}

void expect_silkscreen(const QColor& color) {
    EXPECT_GT(color.red(), 220);
    EXPECT_GT(color.green(), 210);
    EXPECT_GT(color.blue(), 180);
}

TEST(BoardSurface, PositiveLayersRespectAsymmetricFacesOpeningsAndSilk) {
    const auto mesh = make_board_mesh();
    view::BoardSurfaceInput input;
    input.mesh = mesh;

    auto top_copper = make_layer_input();
    add_surface(top_copper, "top", 10, box_mm(-9.5, -4.0, -0.5, 4.0));

    auto bottom_copper = make_layer_input();
    add_surface(bottom_copper, "bottom", 20, box_mm(0.5, -4.0, 9.5, 4.0));

    auto top_mask = make_layer_input();
    add_surface(top_mask, "top_mask", 10, box_mm(-6.0, -1.0, -2.0, 1.0));
    add_surface(top_mask, "top_mask", 11, box_mm(-1.0, -1.0, 1.0, 1.0));

    auto bottom_mask = make_layer_input();
    add_surface(bottom_mask, "bottom_mask", 20,
                box_mm(2.0, -1.0, 6.0, 1.0));

    auto top_silk = make_layer_input();
    add_surface(top_silk, "top_silk", 10, box_mm(-1.0, 3.0, 1.0, 4.5));

    auto bottom_silk = make_layer_input();
    add_surface(bottom_silk, "bottom_silk", 20,
                box_mm(-3.0, -4.5, -1.0, -3.0));

    append_layer(input, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(top_copper));
    append_layer(input, view::BoardSurfaceLayerRole::BottomCopper,
                 std::move(bottom_copper));
    append_layer(input, view::BoardSurfaceLayerRole::TopSolderMask,
                 std::move(top_mask));
    append_layer(input, view::BoardSurfaceLayerRole::BottomSolderMask,
                 std::move(bottom_mask));
    append_layer(input, view::BoardSurfaceLayerRole::TopSilkscreen,
                 std::move(top_silk));
    append_layer(input, view::BoardSurfaceLayerRole::BottomSilkscreen,
                 std::move(bottom_silk));

    view::BoardSurfaceOptions options;
    options.pixelsPerMm = 10.0;
    options.maxDimension = 512;
    options.maxPixels = 512 * 512;
    const auto images = view::render_board_surfaces(input, options);

    ASSERT_TRUE(images.topAvailable);
    ASSERT_TRUE(images.bottomAvailable);
    ASSERT_FALSE(images.top.isNull());
    ASSERT_FALSE(images.bottom.isNull());
    EXPECT_EQ(images.size, QSize(200, 100));
    EXPECT_DOUBLE_EQ(images.pixelsPerMm, 10.0);
    EXPECT_TRUE(images.diagnostics.isEmpty())
        << images.diagnostics.join(QLatin1Char('\n')).toStdString();

    expect_exposed_copper(pixel_at(images.top, *mesh, -4.0, 0.0));
    expect_solder_mask(pixel_at(images.top, *mesh, 4.0, 0.0));
    expect_solder_mask(pixel_at(images.bottom, *mesh, -4.0, 0.0));
    expect_exposed_copper(pixel_at(images.bottom, *mesh, 4.0, 0.0));

    const QColor bare_opening = pixel_at(images.top, *mesh, 0.0, 0.0);
    EXPECT_GT(bare_opening.red(), 25);
    EXPECT_LT(bare_opening.green(), 80);

    expect_silkscreen(pixel_at(images.top, *mesh, 0.0, 3.7));
    expect_silkscreen(pixel_at(images.bottom, *mesh, -2.0, -3.7));
}

TEST(BoardSurface, AsymmetricFacesUseIndependentBoardClipMasks) {
    const auto mesh = make_asymmetric_face_mesh();
    view::BoardSurfaceInput input;
    input.mesh = mesh;

    auto top_copper = make_layer_input();
    add_surface(top_copper, "top", 10, box_mm(-9.5, -4.5, 9.5, 4.5));
    auto bottom_copper = make_layer_input();
    add_surface(bottom_copper, "bottom", 20, box_mm(-3.0, -3.0, 3.0, 3.0));
    auto top_mask = make_layer_input();
    add_surface(top_mask, "top_mask", 10, box_mm(-9.0, -4.0, 9.0, 4.0));
    auto bottom_mask = make_layer_input();
    add_surface(bottom_mask, "bottom_mask", 20,
                box_mm(-3.0, -3.0, 3.0, 3.0));

    append_layer(input, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(top_copper));
    append_layer(input, view::BoardSurfaceLayerRole::BottomCopper,
                 std::move(bottom_copper));
    append_layer(input, view::BoardSurfaceLayerRole::TopSolderMask,
                 std::move(top_mask));
    append_layer(input, view::BoardSurfaceLayerRole::BottomSolderMask,
                 std::move(bottom_mask));

    view::BoardSurfaceOptions options;
    options.pixelsPerMm = 10.0;
    options.maxDimension = 512;
    options.maxPixels = 512 * 512;
    const auto images = view::render_board_surfaces(input, options);

    ASSERT_TRUE(images.topAvailable);
    ASSERT_TRUE(images.bottomAvailable);
    const QColor top_hole = pixel_at(images.top, *mesh, 0.0, 0.0);
    expect_solder_mask(top_hole);
    expect_exposed_copper(pixel_at(images.bottom, *mesh, 0.0, 0.0));
    expect_solder_mask(pixel_at(images.bottom, *mesh, -5.0, 0.0));
}

TEST(BoardSurface, DefaultDensityPreservesThinSilkscreenStrokes) {
    const auto mesh = make_board_mesh();
    view::BoardSurfaceInput input;
    input.mesh = mesh;

    auto copper = make_layer_input();
    add_surface(copper, "top", 10, box_mm(-9.5, -4.5, 9.5, 4.5));
    auto silkscreen = make_layer_input();
    add_surface(silkscreen, "top_silk", 10, box_mm(-2.00, -1.0, -1.84, 1.0));
    add_surface(silkscreen, "top_silk", 11, box_mm(-1.68, -1.0, -1.52, 1.0));
    append_layer(input, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(copper));
    append_layer(input, view::BoardSurfaceLayerRole::TopSilkscreen,
                 std::move(silkscreen));

    const auto images = view::render_board_surfaces(input);

    ASSERT_TRUE(images.topAvailable);
    ASSERT_FALSE(images.top.isNull());
    EXPECT_EQ(images.size, QSize(480, 240));
    EXPECT_DOUBLE_EQ(images.pixelsPerMm, view::kDefaultPixelsPerMm);
    expect_silkscreen(pixel_at(images.top, *mesh, -1.92, 0.0));
    expect_solder_mask(pixel_at(images.top, *mesh, -1.76, 0.0));
    expect_silkscreen(pixel_at(images.top, *mesh, -1.60, 0.0));

    const QPoint stroke_edge = pixel_for_mm(*mesh, images.size, -1.858, 0.0);
    const QColor edge_color = images.top.pixelColor(stroke_edge);
    const QColor silk = images.top.pixelColor(
        pixel_for_mm(*mesh, images.size, -1.96, 0.0));
    EXPECT_GT(edge_color.red(), 11);
    EXPECT_LT(edge_color.red(), silk.red());
}

TEST(BoardSurface, HighDensityTextureRespectsDimensionAndPixelCaps) {
    const auto mesh = make_board_mesh();
    view::BoardSurfaceInput input;
    input.mesh = mesh;
    auto copper = make_layer_input();
    add_surface(copper, "top", 10, box_mm(-9.5, -4.5, 9.5, 4.5));
    append_layer(input, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(copper));

    view::BoardSurfaceOptions dimension_limited;
    dimension_limited.maxDimension = 240;
    dimension_limited.maxPixels = 28800;
    const auto dimension_images =
        view::render_board_surfaces(input, dimension_limited);
    ASSERT_TRUE(dimension_images.topAvailable);
    EXPECT_EQ(dimension_images.size, QSize(240, 120));
    EXPECT_DOUBLE_EQ(dimension_images.pixelsPerMm, 12.0);

    view::BoardSurfaceOptions pixel_limited;
    pixel_limited.maxPixels = 20000;
    const auto pixel_images =
        view::render_board_surfaces(input, pixel_limited);
    ASSERT_TRUE(pixel_images.topAvailable);
    EXPECT_EQ(pixel_images.size, QSize(200, 100));
    EXPECT_DOUBLE_EQ(pixel_images.pixelsPerMm, 10.0);
    EXPECT_LE(qint64(pixel_images.size.width()) * pixel_images.size.height(),
              pixel_limited.maxPixels);
}

TEST(BoardSurface, CancellationStopsRasterizationAndDropsPartialImages) {
    const auto mesh = make_board_mesh();
    view::BoardSurfaceInput input;
    input.mesh = mesh;

    auto copper = make_layer_input();
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 32; ++column) {
            const double x = -9.5 + double(column) * 0.6;
            const double y = -4.5 + double(row) * 1.1;
            add_surface(copper, "top", 10,
                        box_mm(x, y, x + 0.35, y + 0.35));
        }
    }
    append_layer(input, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(copper));

    int checks = 0;
    b3::CancelCheck cancelled = [&] { return ++checks >= 12; };
    view::BoardSurfaceOptions options;
    options.pixelsPerMm = 12.0;
    options.maxDimension = 256;
    options.maxPixels = 256 * 256;
    const auto images =
        view::render_board_surfaces(input, options, std::move(cancelled));

    EXPECT_GE(checks, 12);
    EXPECT_FALSE(images.topAvailable);
    EXPECT_FALSE(images.bottomAvailable);
    EXPECT_TRUE(images.top.isNull());
    EXPECT_TRUE(images.bottom.isNull());
    EXPECT_EQ(images.size, QSize());
    EXPECT_TRUE(images.diagnostics.join(QLatin1Char('\n'))
                    .contains(QStringLiteral("外观生成已取消")));
}

TEST(BoardSurface, NegativeSolderMaskArtworkStillDefinesOpenings) {
    const auto mesh = make_board_mesh();
    view::BoardSurfaceInput input;
    input.mesh = mesh;

    auto copper = make_layer_input();
    add_surface(copper, "top", 10, box_mm(-9.5, -4.5, 9.5, 4.5));

    auto solder_mask = make_layer_input();
    solder_mask.negative = true;
    solder_mask.profileComplete = true;
    add_surface(solder_mask, "top_mask", 10,
                box_mm(-3.0, -2.0, 3.0, 2.0));
    edb::Surface profile;
    profile.header.definition_id = solder_mask.root;
    profile.header.polarity = edb::Polarity::Positive;
    profile.role = edb::SurfaceRole::BoardProfile;
    profile.outline = edb::OutlineBlock::from_polygon(
        edb::Polygon(box_mm(-10.0, -5.0, 10.0, 5.0)));
    solder_mask.profiles.push_back(std::move(profile));

    append_layer(input, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(copper));
    append_layer(input, view::BoardSurfaceLayerRole::TopSolderMask,
                 std::move(solder_mask));

    const auto images = view::render_board_surfaces(input);
    ASSERT_TRUE(images.topAvailable);
    ASSERT_FALSE(images.top.isNull());
    EXPECT_FALSE(images.bottomAvailable);
    expect_exposed_copper(pixel_at(images.top, *mesh, 0.0, 0.0));
    expect_solder_mask(pixel_at(images.top, *mesh, 6.0, 0.0));
}

TEST(BoardSurface, MissingTextureAndPerFaceFailureDegradeIndependently) {
    const auto unavailable = view::render_board_surfaces({});
    EXPECT_FALSE(unavailable.topAvailable);
    EXPECT_FALSE(unavailable.bottomAvailable);
    EXPECT_TRUE(unavailable.top.isNull());
    EXPECT_TRUE(unavailable.bottom.isNull());
    EXPECT_FALSE(unavailable.diagnostics.isEmpty());

    const auto mesh = make_board_mesh();
    view::BoardSurfaceInput top_only;
    top_only.mesh = mesh;
    auto top_copper = make_layer_input();
    add_surface(top_copper, "top", 10, box_mm(-9.5, -4.5, 9.5, 4.5));
    append_layer(top_only, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(top_copper));

    const auto single = view::render_board_surfaces(top_only);
    EXPECT_TRUE(single.topAvailable);
    EXPECT_FALSE(single.bottomAvailable);
    ASSERT_FALSE(single.top.isNull());
    EXPECT_TRUE(single.bottom.isNull());

    view::BoardSurfaceInput partial;
    partial.mesh = mesh;
    auto valid_top = make_layer_input();
    add_surface(valid_top, "top", 10, box_mm(-9.5, -4.5, 9.5, 4.5));
    append_layer(partial, view::BoardSurfaceLayerRole::TopCopper,
                 std::move(valid_top));

    auto invalid_bottom = make_layer_input();
    invalid_bottom.negative = true;
    invalid_bottom.profileComplete = false;
    add_surface(invalid_bottom, "bottom", 20,
                box_mm(-9.5, -4.5, 9.5, 4.5));
    append_layer(partial, view::BoardSurfaceLayerRole::BottomCopper,
                 std::move(invalid_bottom));

    const auto fallback = view::render_board_surfaces(partial);
    EXPECT_TRUE(fallback.topAvailable);
    EXPECT_FALSE(fallback.bottomAvailable);
    ASSERT_FALSE(fallback.top.isNull());
    EXPECT_TRUE(fallback.bottom.isNull());
    EXPECT_TRUE(fallback.diagnostics.join(QLatin1Char('\n'))
                    .contains(QStringLiteral("底层外观不可用")));
}

}

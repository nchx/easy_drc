#include "board3d/board.hpp"

#include "db/builder.hpp"
#include "io/odb_importer.hpp"
#include "odb_fixture.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepGProp.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Reader.hxx>
#include <TopAbs.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Shape.hxx>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace edb = easydrc::db;
namespace b3 = easydrc::board3d;

edb::Box box_mm(double left, double bottom, double right, double top) {
    return edb::Box(edb::round_mm_to_coord(left), edb::round_mm_to_coord(bottom),
                    edb::round_mm_to_coord(right), edb::round_mm_to_coord(top));
}

std::shared_ptr<const edb::OutlineBlock> outline_box(
    double left, double bottom, double right, double top) {
    return edb::OutlineBlock::from_polygon(
        edb::Polygon(box_mm(left, bottom, right, top)));
}

edb::Contour straight_contour(const std::vector<edb::Point>& points) {
    edb::Contour contour;
    for (size_t i = 0; i < points.size(); ++i)
        contour.emplace_back(edb::Edge(points[i], points[(i + 1) % points.size()]));
    return contour;
}

struct FixtureBuilder {
    edb::DocumentBuilder builder;
    edb::EntityId step;
    int draw_order = 0;

    FixtureBuilder() {
        edb::StepDefinition definition;
        definition.name = "pcb";
        definition.units = edb::Units::Millimeters;
        definition.profile_complete = true;
        step = builder.add(edb::EntityPayload{definition});
        builder.manifest.root_step = step;
    }

    void configure(double thickness, bool confirmed = true,
                   bool machining_complete = true) {
        const auto* stored = builder.store().find<edb::StepDefinition>(step);
        if (!stored)
            throw std::runtime_error("missing test StepDefinition");
        auto definition = *stored;
        definition.thickness_mm = thickness;
        definition.thickness_confirmed = confirmed;
        definition.thickness_source = confirmed ? "test stack" : "";
        definition.machining_complete = machining_complete;
        if (!builder.store().replace(
                step, edb::EntityPayload{std::move(definition)}))
            throw std::runtime_error("cannot update test StepDefinition");
    }

    edb::EntityId profile(const edb::Outline& outline,
                          edb::Polarity polarity = edb::Polarity::Positive) {
        edb::Surface surface;
        surface.header.definition_id = step;
        surface.header.draw_order = draw_order++;
        surface.header.polarity = polarity;
        surface.role = edb::SurfaceRole::BoardProfile;
        surface.outline = outline;
        return builder.add(edb::EntityPayload{std::move(surface)});
    }

    edb::EntityId copper(std::string name, int row) {
        edb::LayerDefinition layer;
        layer.header.definition_id = step;
        layer.name = std::move(name);
        layer.matrix_context = edb::LayerContext::Board;
        layer.matrix_type = edb::LayerType::Signal;
        layer.row = row;
        layer.valid = true;
        return builder.add(edb::EntityPayload{std::move(layer)});
    }

    edb::EntityId rout_layer(std::string name, int row) {
        edb::LayerDefinition layer;
        layer.header.definition_id = step;
        layer.name = std::move(name);
        layer.matrix_context = edb::LayerContext::Board;
        layer.matrix_type = edb::LayerType::Rout;
        layer.row = row;
        layer.valid = true;
        return builder.add(edb::EntityPayload{std::move(layer)});
    }

    edb::EntityId circle_symbol(std::string name, double diameter_mm) {
        edb::SymbolDefinition symbol;
        symbol.header.definition_id = step;
        symbol.name = std::move(name);
        symbol.units = edb::Units::Millimeters;
        symbol.shape = edb::SymbolDefinition::Shape::Circle;
        symbol.width_mm = diameter_mm;
        symbol.height_mm = diameter_mm;
        symbol.decode_ok = diameter_mm > 0.0;
        return builder.add(edb::EntityPayload{std::move(symbol)});
    }

    edb::EntityId rectangle_symbol(std::string name, double width_mm,
                                   double height_mm) {
        edb::SymbolDefinition symbol;
        symbol.header.definition_id = step;
        symbol.name = std::move(name);
        symbol.units = edb::Units::Millimeters;
        symbol.shape = edb::SymbolDefinition::Shape::Rectangle;
        symbol.width_mm = width_mm;
        symbol.height_mm = height_mm;
        symbol.decode_ok = width_mm > 0.0 && height_mm > 0.0;
        return builder.add(edb::EntityPayload{std::move(symbol)});
    }

    edb::EntityId rout_line(edb::EntityId layer_id, std::string layer_name,
                            edb::Point start, edb::Point end,
                            edb::EntityId symbol_id) {
        edb::LineStroke line;
        line.header.definition_id = step;
        line.header.layer_id = layer_id;
        line.header.layer = layer_name;
        line.header.draw_order = draw_order++;
        line.header.polarity = edb::Polarity::Positive;
        line.seg = edb::Edge(start, end);
        line.symbol_id = symbol_id;
        // Deliberately leave width_mm empty. The board module must resolve it
        // from the symbol definition.
        return builder.add(edb::EntityPayload{std::move(line)});
    }

    edb::EntityId rout_arc(edb::EntityId layer_id, std::string layer_name,
                           const edb::Arc& arc, edb::EntityId symbol_id) {
        edb::ArcStroke stroke;
        stroke.header.definition_id = step;
        stroke.header.layer_id = layer_id;
        stroke.header.layer = layer_name;
        stroke.header.draw_order = draw_order++;
        stroke.header.polarity = edb::Polarity::Positive;
        stroke.arc = arc;
        stroke.symbol_id = symbol_id;
        return builder.add(edb::EntityPayload{std::move(stroke)});
    }

    edb::EntityId rout_flash(edb::EntityId layer_id, std::string layer_name,
                             edb::Point location, edb::EntityId symbol_id,
                             double rotation_deg = 0.0) {
        edb::Flash flash;
        flash.header.definition_id = step;
        flash.header.layer_id = layer_id;
        flash.header.layer = layer_name;
        flash.header.draw_order = draw_order++;
        flash.header.polarity = edb::Polarity::Positive;
        flash.location = location;
        flash.symbol_id = symbol_id;
        flash.rotation_deg = rotation_deg;
        return builder.add(edb::EntityPayload{std::move(flash)});
    }

    edb::EntityId rout_surface(edb::EntityId layer_id,
                               std::string layer_name,
                               const edb::Outline& outline) {
        edb::Surface surface;
        surface.header.definition_id = step;
        surface.header.layer_id = layer_id;
        surface.header.layer = layer_name;
        surface.header.draw_order = draw_order++;
        surface.header.polarity = edb::Polarity::Positive;
        surface.role = edb::SurfaceRole::Artwork;
        surface.outline = outline;
        return builder.add(edb::EntityPayload{std::move(surface)});
    }

    edb::EntityId drill(const edb::Drill& input) {
        edb::Drill value = input;
        value.header.definition_id = step;
        return builder.add(edb::EntityPayload{std::move(value)});
    }

    std::shared_ptr<edb::PcbDocument> document() {
        auto document = std::make_shared<edb::PcbDocument>();
        const auto commit = document->adopt(
            builder.finish(),
            std::make_shared<const edb::SourceRecordStore>(),
            builder.manifest);
        if (!commit.ok)
            throw std::runtime_error(commit.error);
        return document;
    }
};

b3::BoardBuildInput capture_f1(edb::PcbDocument& document) {
    const auto input = b3::capture_input(document);
    EXPECT_TRUE(input.capture_ok);
    EXPECT_EQ(input.step_name, "pcb");
    return input;
}

bool hit_group_xy(const b3::BoardMesh& mesh, b3::MeshGroupKind kind,
                  double local_x, double local_y) {
    const auto group = std::find_if(mesh.groups.begin(), mesh.groups.end(),
        [&](const b3::MeshGroup& value) { return value.kind == kind; });
    if (group == mesh.groups.end())
        return false;
    auto cross = [](double ax, double ay, double bx, double by,
                    double px, double py) {
        return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    };
    for (size_t i = group->first_index;
         i < group->first_index + group->index_count; i += 3) {
        const auto& a = mesh.vertices[mesh.indices[i]];
        const auto& b = mesh.vertices[mesh.indices[i + 1]];
        const auto& c = mesh.vertices[mesh.indices[i + 2]];
        const double ab = cross(a.px, a.py, b.px, b.py, local_x, local_y);
        const double bc = cross(b.px, b.py, c.px, c.py, local_x, local_y);
        const double ca = cross(c.px, c.py, a.px, a.py, local_x, local_y);
        if ((ab >= -1e-6f && bc >= -1e-6f && ca >= -1e-6f) ||
            (ab <= 1e-6f && bc <= 1e-6f && ca <= 1e-6f))
            return true;
    }
    return false;
}

std::string diagnostic_messages(const b3::BoardBuildResult& result) {
    std::string output;
    for (const auto& item : result.diagnostics) {
        output += b3::diagnostic_code_name(item.code);
        output += ": ";
        output += item.message;
        if (item.entity_id) {
            output += " [entity=";
            output += item.entity_id->to_string();
            output += ']';
        }
        output += '\n';
    }
    return output;
}

bool has_diagnostic(const b3::BoardBuildResult& result,
                    b3::DiagnosticCode code) {
    return std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [&](const b3::Diagnostic& item) { return item.code == code; });
}

b3::BoardBuildResult build_with_tolerance(b3::BoardBuildInput input,
                                          double tolerance_mm) {
    // Analytic synthetic volumes should measure OCCT topology and boolean
    // behavior, not the default display-oriented arc chord approximation.
    b3::BoardBuildOptions options;
    options.outline_tolerance_mm = tolerance_mm;
    return b3::build_board(std::move(input), options);
}

double triangulated_surface_area(const b3::BoardMesh& mesh) {
    double area = 0.0;
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto& a = mesh.vertices[mesh.indices[i]];
        const auto& b = mesh.vertices[mesh.indices[i + 1]];
        const auto& c = mesh.vertices[mesh.indices[i + 2]];
        const double abx = double(b.px) - a.px;
        const double aby = double(b.py) - a.py;
        const double abz = double(b.pz) - a.pz;
        const double acx = double(c.px) - a.px;
        const double acy = double(c.py) - a.py;
        const double acz = double(c.pz) - a.pz;
        const double cross_x = aby * acz - abz * acy;
        const double cross_y = abz * acx - abx * acz;
        const double cross_z = abx * acy - aby * acx;
        area += 0.5 * std::sqrt(cross_x * cross_x +
                                cross_y * cross_y +
                                cross_z * cross_z);
    }
    return area;
}

double relative_tolerance(double expected, double fraction) {
    return std::max(1e-9, std::abs(expected) * fraction);
}

void expect_material_groups(const b3::BoardMesh& mesh, size_t expected_groups) {
    ASSERT_EQ(mesh.groups.size(), expected_groups);
    size_t next_vertex = 0;
    size_t next_index = 0;
    for (const auto& group : mesh.groups) {
        EXPECT_EQ(group.first_vertex, next_vertex);
        EXPECT_EQ(group.first_index, next_index);
        EXPECT_GT(group.vertex_count, 0u);
        EXPECT_GT(group.index_count, 0u);
        EXPECT_EQ(group.index_count % 3, 0u);
        next_vertex += group.vertex_count;
        next_index += group.index_count;
    }
    EXPECT_EQ(next_vertex, mesh.vertices.size());
    EXPECT_EQ(next_index, mesh.indices.size());
}

void expect_occt_brep(const b3::BoardBuildResult& result,
                      bool expect_full_depth_material = true) {
    ASSERT_TRUE(result.brep);
    EXPECT_TRUE(result.brep->present());
    EXPECT_TRUE(result.brep->valid());
    EXPECT_TRUE(result.brep->closed());
    EXPECT_GT(result.brep->volume_mm3(), 0.0);
    EXPECT_GT(result.brep->surface_area_mm2(), 0.0);
    EXPECT_GT(result.brep->solid_count(), 0u);
    EXPECT_GT(result.brep->face_count(), 0u);
    EXPECT_TRUE(result.stats.used_delabella_mesh);
    EXPECT_GT(result.stats.brep_wire_count, 0u);
    EXPECT_GT(result.stats.brep_shell_count, 0u);
    EXPECT_GE(result.stats.brep_shell_count, result.brep->solid_count());
    EXPECT_EQ(result.stats.brep_face_count, result.brep->face_count());
    EXPECT_GT(result.stats.brep_edge_count, 0u);
    EXPECT_EQ(result.stats.brep_bad_edge_count, 0u);
    EXPECT_GT(result.stats.source_material_area_mm2, 0.0);
    const double timed_stages =
        result.stats.build_ms + result.stats.validate_ms +
        result.stats.mesh_ms + result.stats.readback_ms +
        result.stats.manifold_ms;
    EXPECT_GT(result.stats.elapsed_ms, 0.0);
    EXPECT_GE(result.stats.elapsed_ms + 1e-9, timed_stages);
    ASSERT_TRUE(result.mesh);
    EXPECT_EQ(result.stats.vertices, result.mesh->vertices.size());
    EXPECT_EQ(result.stats.indices, result.mesh->indices.size());
    EXPECT_EQ(result.stats.indices % 3, 0u);
    EXPECT_GT(result.stats.wall_triangles, 0u);
    EXPECT_EQ(result.stats.top_triangles + result.stats.bottom_triangles +
                  result.stats.wall_triangles,
              result.stats.indices / 3);
    EXPECT_NEAR(result.brep->volume_mm3(), result.mesh->volume_mm3, 1e-9);
    EXPECT_NEAR(result.brep->surface_area_mm2(),
                result.mesh->surface_area_mm2, 1e-9);
    if (expect_full_depth_material) {
        const double reference_volume =
            result.stats.source_material_area_mm2 *
            result.thickness.value_mm;
        EXPECT_NEAR(result.brep->volume_mm3(), reference_volume,
                    relative_tolerance(reference_volume, 0.01));
    }
    const double triangulated_area = triangulated_surface_area(*result.mesh);
    EXPECT_GT(triangulated_area, 0.0);
    EXPECT_NEAR(result.brep->surface_area_mm2(), triangulated_area,
                relative_tolerance(result.brep->surface_area_mm2(), 0.01));
}

std::string uppercase_ascii(std::string value) {
    for (char& character : value) {
        character = static_cast<char>(
            std::toupper(static_cast<unsigned char>(character)));
    }
    return value;
}

std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
        return {};
    return std::string(std::istreambuf_iterator<char>(input),
                       std::istreambuf_iterator<char>());
}

TopoDS_Shape read_step_roundtrip(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    EXPECT_TRUE(input.is_open());
    if (!input.is_open())
        return {};

    STEPControl_Reader reader;
    const auto status = reader.ReadStream("embedded.step", input);
    EXPECT_EQ(status, IFSelect_RetDone);
    if (status != IFSelect_RetDone)
        return {};
    reader.SetSystemLengthUnit(1.0);
    EXPECT_GT(reader.NbRootsForTransfer(), 0);
    EXPECT_GT(reader.TransferRoots(), 0);
    return reader.OneShape();
}

size_t shape_count(const TopoDS_Shape& shape, TopAbs_ShapeEnum type) {
    if (shape.IsNull())
        return 0;
    TopTools_IndexedMapOfShape shapes;
    TopExp::MapShapes(shape, type, shapes);
    return static_cast<size_t>(shapes.Extent());
}

size_t circular_edge_count(const TopoDS_Shape& shape) {
    if (shape.IsNull())
        return 0;
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    size_t count = 0;
    for (int index = 1; index <= edges.Extent(); ++index) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(edges(index)));
        if (curve.GetType() == GeomAbs_Circle)
            ++count;
    }
    return count;
}

double shape_volume(const TopoDS_Shape& shape) {
    if (shape.IsNull())
        return 0.0;
    GProp_GProps properties;
    BRepGProp::VolumeProperties(shape, properties);
    return std::abs(properties.Mass());
}

double shape_surface_area(const TopoDS_Shape& shape) {
    if (shape.IsNull())
        return 0.0;
    GProp_GProps properties;
    BRepGProp::SurfaceProperties(shape, properties);
    return std::abs(properties.Mass());
}

size_t partial_export_count(const std::filesystem::path& directory) {
    size_t count = 0;
    std::error_code error;
    for (std::filesystem::directory_iterator iterator(directory, error), end;
         !error && iterator != end; iterator.increment(error)) {
        if (iterator->path().filename().string().rfind(
                ".easydrc-step-", 0) == 0) {
            ++count;
        }
    }
    return count;
}

TEST(Board3D, F1ClosedPreviewWithWindowAndThickness) {
    const auto root = fixture::make_f1("board3d-f1");
    fixture::write_file(
        root / "matrix" / "matrix",
        "LAYER {\nNAME=top\nROW=1\nCONTEXT=BOARD\nTYPE=SIGNAL\n"
        "POLARITY=POSITIVE\n}\n"
        "LAYER {\nNAME=dielectric_1\nROW=2\nCONTEXT=BOARD\n"
        "TYPE=DIELECTRIC\nPOLARITY=POSITIVE\n}\n"
        "LAYER {\nNAME=bot\nROW=3\nCONTEXT=BOARD\nTYPE=SIGNAL\n"
        "POLARITY=POSITIVE\n}\n"
        "LAYER {\nNAME=drill\nROW=4\nCONTEXT=BOARD\nTYPE=DRILL\n"
        "POLARITY=POSITIVE\nSTART_NAME=top\nEND_NAME=bot\n}\n");
    const std::string copper_attrlist =
        "UNITS=MM\n.layer_dielectric = 0\n.copper_weight = 35\n";
    const std::string dielectric_attrlist =
        "UNITS=MM\n.layer_dielectric = 1.53\n.copper_weight = 0\n";
    fixture::write_file(root / "steps" / "pcb" / "layers" / "top" /
                            "attrlist",
                        copper_attrlist);
    fixture::write_file(root / "steps" / "pcb" / "layers" /
                            "dielectric_1" / "features",
                        "UNITS=MM\n");
    fixture::write_file(root / "steps" / "pcb" / "layers" /
                            "dielectric_1" / "attrlist",
                        dielectric_attrlist);
    fixture::write_file(root / "steps" / "pcb" / "layers" / "bot" /
                            "attrlist",
                        copper_attrlist);

    edb::PcbDocument document;
    const auto imported = easydrc::io::import_odb_directory(
        document, root);
    ASSERT_TRUE(imported.ok) << imported.error;

    const auto input = capture_f1(document);
    EXPECT_TRUE(input.thickness_confirmed);
    EXPECT_NEAR(input.thickness_mm, 1.6, 1e-9);
    b3::BoardBuildOptions options;
    options.thickness.mode = b3::ThicknessMode::Override;
    options.thickness.value_mm = 1.6;
    const auto result = b3::build_board(input, options);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    ASSERT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    ASSERT_TRUE(result.mesh);
    const auto& mesh = *result.mesh;

    EXPECT_TRUE(mesh.closed_manifold);
    EXPECT_TRUE(mesh.valid());
    expect_occt_brep(result);
    EXPECT_EQ(result.brep->solid_count(), 1u);
    EXPECT_GE(result.brep->face_count(), 10u);
    EXPECT_EQ(mesh.degenerate_triangle_count, 0u);
    EXPECT_NEAR(mesh.material_area_mm2, 196.0, 1e-9);
    EXPECT_NEAR(mesh.volume_mm3, 313.6, 1e-9);
    EXPECT_NEAR(mesh.bounds_mm.minimum.z, -1.6, 1e-6);
    EXPECT_NEAR(mesh.bounds_mm.maximum.z, 0.0, 1e-6);
    EXPECT_EQ(result.thickness.confirmed, true);
    expect_material_groups(mesh, 4);

    const edb::Point material_xy = edb::Point(
        edb::round_mm_to_coord(2.0) - edb::round_mm_to_coord(10.0),
        edb::round_mm_to_coord(2.0) - edb::round_mm_to_coord(5.0));
    const edb::Point hole_xy = edb::Point(
        edb::round_mm_to_coord(10.0) - edb::round_mm_to_coord(10.0),
        edb::round_mm_to_coord(5.0) - edb::round_mm_to_coord(5.0));
    EXPECT_TRUE(hit_group_xy(mesh, b3::MeshGroupKind::TopFace,
                             edb::coord_to_mm(material_xy.x()),
                             edb::coord_to_mm(material_xy.y())));
    EXPECT_TRUE(hit_group_xy(mesh, b3::MeshGroupKind::BottomFace,
                             edb::coord_to_mm(material_xy.x()),
                             edb::coord_to_mm(material_xy.y())));
    EXPECT_FALSE(hit_group_xy(mesh, b3::MeshGroupKind::TopFace,
                              edb::coord_to_mm(hole_xy.x()),
                              edb::coord_to_mm(hole_xy.y())));

    for (const auto& vertex : mesh.vertices) {
        EXPECT_TRUE(std::isfinite(vertex.px));
        EXPECT_TRUE(std::isfinite(vertex.py));
        EXPECT_TRUE(std::isfinite(vertex.pz));
        EXPECT_GE(vertex.u, 0.0f);
        EXPECT_LE(vertex.u, 1.0f);
        EXPECT_GE(vertex.v, 0.0f);
        EXPECT_LE(vertex.v, 1.0f);
    }
}

TEST(Board3D, IsolatedRoundHolePreservesOcctCircularFace) {
    FixtureBuilder board;
    board.configure(1.6, true, true);
    board.profile(outline_box(0, 0, 20, 20));
    board.copper("TOP", 0);
    board.copper("BOTTOM", 1);

    edb::Drill drill;
    drill.kind = edb::DrillKind::Through;
    drill.location = edb::Point(edb::round_mm_to_coord(10),
                                edb::round_mm_to_coord(10));
    drill.diameter_mm = 2.0;
    drill.start_layer = "TOP";
    drill.end_layer = "BOTTOM";
    board.drill(drill);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.brep->solid_count(), 1u);
    // A rectangular prism has six faces. Replacing the tessellated round
    // hole boundary with one OCCT cylindrical face adds exactly one more.
    EXPECT_EQ(result.brep->face_count(), 7u);
    constexpr double circle_area = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(),
                (400.0 - circle_area) * 1.6, 1e-6);
    const double expected_surface_area =
        2.0 * (400.0 - circle_area) +
        (80.0 + 2.0 * circle_area) * 1.6;
    EXPECT_NEAR(result.brep->surface_area_mm2(), expected_surface_area, 1e-6);
    EXPECT_FALSE(result.stats.brep_analyzer_skipped);
    EXPECT_LE(result.stats.brep_wire_count, 128u);
    EXPECT_TRUE(result.mesh->closed_manifold);
    expect_material_groups(*result.mesh, 4);
}

TEST(Board3D, RoutProfileOffsetEvidenceDoesNotChangeBoard) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-2mm", 2.0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_line(layer, "rout", point(-1, -1), point(21, -1), cutter);
    board.rout_line(layer, "rout", point(21, -1), point(21, 21), cutter);
    board.rout_line(layer, "rout", point(21, 21), point(-1, 21), cutter);
    board.rout_line(layer, "rout", point(-1, 21), point(-1, -1), cutter);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.rout_layers, 1u);
    EXPECT_EQ(result.stats.resolved_rout_features, 4u);
    EXPECT_EQ(result.stats.unhandled_rout_features, 0u);
    EXPECT_EQ(result.stats.rout_profile_evidence_layers, 1u);
    EXPECT_FALSE(has_diagnostic(result, b3::DiagnosticCode::RoutUnhandled));
    EXPECT_NEAR(result.brep->volume_mm3(), 640.0, 1e-6);
    EXPECT_EQ(result.brep->face_count(), 6u);
}

TEST(Board3D, RoutClosedArcCutsInternalHole) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-1mm", 1.0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_arc(
        layer, "rout",
        edb::Arc{point(10.5, 10.0), point(10.5, 10.0),
                 point(10.0, 10.0), false},
        cutter);

    auto document = board.document();
    const auto result = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    EXPECT_EQ(result.stats.unhandled_rout_features, 0u);
    EXPECT_EQ(result.stats.rout_profile_evidence_layers, 0u);
    constexpr double pi = 3.14159265358979323846;
    const double expected =
        (400.0 - pi) * 1.6;
    EXPECT_NEAR(result.brep->volume_mm3(), expected, 2e-2);
}

TEST(Board3D, RoutBoundaryEvidenceDoesNotHideInternalCutInSameLayer) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto boundary_cutter =
        board.circle_symbol("rout-boundary-2mm", 2.0);
    const auto internal_cutter =
        board.circle_symbol("rout-internal-1mm", 1.0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_line(layer, "rout", point(-1, -1), point(21, -1),
                    boundary_cutter);
    board.rout_line(layer, "rout", point(21, -1), point(21, 21),
                    boundary_cutter);
    board.rout_line(layer, "rout", point(21, 21), point(-1, 21),
                    boundary_cutter);
    board.rout_line(layer, "rout", point(-1, 21), point(-1, -1),
                    boundary_cutter);
    board.rout_arc(
        layer, "rout",
        edb::Arc{point(10.5, 10.0), point(10.5, 10.0),
                 point(10.0, 10.0), false},
        internal_cutter);

    auto document = board.document();
    const auto result = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.resolved_rout_features, 5u);
    EXPECT_EQ(result.stats.rout_profile_evidence_layers, 1u);
    EXPECT_EQ(result.stats.unhandled_rout_features, 0u);
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(),
                (400.0 - pi) * 1.6, 5e-3);
}

TEST(Board3D, RoutCompletelyOutsideIsNotFalseEvidence) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-1mm", 1.0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_line(layer, "rout", point(-2, -10), point(22, -10),
                    cutter);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    EXPECT_EQ(result.stats.rout_profile_evidence_layers, 0u);
    EXPECT_EQ(result.stats.unhandled_rout_features, 0u);
    EXPECT_NEAR(result.brep->volume_mm3(), 640.0, 1e-6);
}

TEST(Board3D, RoutPartialArcCutsCurvedSlot) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-1mm", 1.0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_arc(
        layer, "rout",
        edb::Arc{point(13.0, 10.0), point(10.0, 13.0),
                 point(10.0, 10.0), false},
        cutter);

    auto document = board.document();
    const auto result = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    constexpr double pi = 3.14159265358979323846;
    const double removed_area = 3.0 * pi * 0.5 + pi * 0.25;
    EXPECT_NEAR(result.brep->volume_mm3(),
                (400.0 - removed_area) * 1.6, 2e-2);
}

TEST(Board3D, RoutRectangleFlashUsesSymbolDimensionsAndRotation) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.rectangle_symbol("rout-rectangle", 4.0, 1.0);
    const edb::Point location(edb::round_mm_to_coord(10),
                              edb::round_mm_to_coord(10));
    board.rout_flash(layer, "rout", location, cutter, 90.0);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    EXPECT_NEAR(result.brep->volume_mm3(), (400.0 - 4.0) * 1.6, 1e-6);
}

TEST(Board3D, RoutCircularFlashUsesSymbolDiameter) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-circle", 2.0);
    const edb::Point location(edb::round_mm_to_coord(10),
                              edb::round_mm_to_coord(10));
    board.rout_flash(layer, "rout", location, cutter);

    auto document = board.document();
    const auto result = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(),
                (400.0 - pi) * 1.6, 2e-2);
}

TEST(Board3D, RoutSurfaceUsesOutlineGeometry) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    board.rout_surface(layer, "rout", outline_box(9, 9, 11, 11));

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    EXPECT_NEAR(result.brep->volume_mm3(), (400.0 - 4.0) * 1.6, 1e-6);
}

TEST(Board3D, RoutOpenLineCutsBoardEdgeSlot) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-1mm", 1.0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_line(layer, "rout", point(-1, 10), point(5, 10), cutter);

    auto document = board.document();
    const auto result = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready);
    EXPECT_EQ(result.stats.resolved_rout_features, 1u);
    EXPECT_EQ(result.stats.unhandled_rout_features, 0u);
    EXPECT_EQ(result.stats.rout_profile_evidence_layers, 0u);
    constexpr double pi = 3.14159265358979323846;
    const double removed_area = 5.0 + pi * 0.25 * 0.5;
    EXPECT_NEAR(result.brep->volume_mm3(),
                (400.0 - removed_area) * 1.6, 2e-2);
}

TEST(Board3D, RoutMissingCutterIsDiagnosedAndNotClaimedResolved) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));
    const auto layer = board.rout_layer("rout", 0);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_line(layer, "rout", point(5, 10), point(15, 10), {});

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Preview);
    EXPECT_EQ(result.stats.resolved_rout_features, 0u);
    EXPECT_EQ(result.stats.unhandled_rout_features, 1u);
    EXPECT_EQ(result.stats.rout_profile_evidence_layers, 0u);
    EXPECT_TRUE(has_diagnostic(result, b3::DiagnosticCode::RoutUnhandled));
    EXPECT_NEAR(result.brep->volume_mm3(), 640.0, 1e-6);
}

TEST(Board3D, ExportsAp242MillimeterStepAndRoundTripsUnicodePath) {
    FixtureBuilder board;
    board.configure(1.6, true, true);
    board.profile(outline_box(0, 0, 20, 20));
    board.copper("TOP", 0);
    board.copper("BOTTOM", 1);

    edb::Drill drill;
    drill.kind = edb::DrillKind::Through;
    drill.location = edb::Point(edb::round_mm_to_coord(10),
                                edb::round_mm_to_coord(10));
    drill.diameter_mm = 2.0;
    drill.start_layer = "TOP";
    drill.end_layer = "BOTTOM";
    board.drill(drill);

    auto document = board.document();
    const auto build = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(build.success) << diagnostic_messages(build);
    ASSERT_TRUE(build.brep);

    const auto fixture_root = fixture::make_f1("board3d-step-export");
    const auto export_directory =
        fixture_root / std::filesystem::path(L"中文 导出 路径");
    ASSERT_TRUE(std::filesystem::create_directories(export_directory));
    const auto target =
        export_directory / std::filesystem::path(L"板体 模型.step");
    {
        std::ofstream existing(target, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(existing.is_open());
        existing << "old step contents";
    }

    const auto exported = b3::export_step(*build.brep, target);
    ASSERT_TRUE(exported.success) << exported.error;
    ASSERT_TRUE(std::filesystem::is_regular_file(target));
    EXPECT_EQ(std::filesystem::file_size(target), exported.byte_count);
    EXPECT_GT(exported.byte_count, 1024u);
    EXPECT_EQ(partial_export_count(export_directory), 0u);

    std::string text = uppercase_ascii(read_text_file(target));
    ASSERT_FALSE(text.empty());
    EXPECT_NE(text.find("ISO-10303-21"), std::string::npos);
    EXPECT_NE(text.find("AP242"), std::string::npos);
    EXPECT_NE(text.find("END-ISO-10303-21"), std::string::npos);
    text.erase(
        std::remove_if(text.begin(), text.end(), [](unsigned char character) {
            return std::isspace(character) != 0;
        }),
        text.end());
    EXPECT_NE(text.find("SI_UNIT(.MILLI.,.METRE.)"), std::string::npos);

    const auto roundtrip = read_step_roundtrip(target);
    ASSERT_FALSE(roundtrip.IsNull());
    EXPECT_EQ(shape_count(roundtrip, TopAbs_SOLID),
              build.brep->solid_count());
    EXPECT_EQ(shape_count(roundtrip, TopAbs_FACE),
              build.brep->face_count());
    EXPECT_EQ(shape_count(roundtrip, TopAbs_SHELL),
              build.stats.brep_shell_count);
    EXPECT_EQ(shape_count(roundtrip, TopAbs_EDGE),
              build.stats.brep_edge_count);
    EXPECT_GE(circular_edge_count(roundtrip), 2u);
    EXPECT_NEAR(shape_volume(roundtrip), build.brep->volume_mm3(),
                std::max(1e-5, build.brep->volume_mm3() * 1e-7));
    EXPECT_NEAR(shape_surface_area(roundtrip),
                build.brep->surface_area_mm2(),
                std::max(1e-4, build.brep->surface_area_mm2() * 1e-7));
}

TEST(Board3D, StepExportPreservesMultiIslandAndDepthFeatures) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 8, 20));
    board.profile(outline_box(12, 0, 20, 20));

    edb::Drill buried;
    buried.kind = edb::DrillKind::Buried;
    buried.location = edb::Point(edb::round_mm_to_coord(4),
                                 edb::round_mm_to_coord(10));
    buried.diameter_mm = 1.0;
    buried.span_confirmed = true;
    buried.z_min_mm = -1.1;
    buried.z_max_mm = -0.4;
    board.drill(buried);

    edb::Drill blind = buried;
    blind.kind = edb::DrillKind::Blind;
    blind.location = edb::Point(edb::round_mm_to_coord(4),
                                edb::round_mm_to_coord(13));
    blind.diameter_mm = 0.5;
    blind.z_min_mm = -0.8;
    blind.z_max_mm = 0.0;
    board.drill(blind);

    edb::Drill slot;
    slot.kind = edb::DrillKind::Slot;
    slot.location = edb::Point(edb::round_mm_to_coord(4),
                               edb::round_mm_to_coord(16));
    slot.slot_width_mm = 0.5;
    slot.slot_height_mm = 2.0;
    slot.rotation_deg = 0.0;
    slot.span_confirmed = true;
    slot.z_min_mm = -0.6;
    slot.z_max_mm = 0.0;
    board.drill(slot);

    edb::Drill through = buried;
    through.kind = edb::DrillKind::Through;
    through.location = edb::Point(edb::round_mm_to_coord(16),
                                  edb::round_mm_to_coord(10));
    through.diameter_mm = 1.0;
    through.span_confirmed = true;
    through.z_min_mm = -1.6;
    through.z_max_mm = 0.0;
    board.drill(through);

    const auto rout = board.rout_layer("rout", 0);
    const auto cutter = board.circle_symbol("rout-0_5mm", 0.5);
    const auto point = [](double x, double y) {
        return edb::Point(edb::round_mm_to_coord(x),
                          edb::round_mm_to_coord(y));
    };
    board.rout_line(rout, "rout", point(2, 3), point(6, 3), cutter);

    auto document = board.document();
    const auto build = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(build.success) << diagnostic_messages(build);
    ASSERT_TRUE(build.brep);
    expect_occt_brep(build, false);
    EXPECT_EQ(build.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(build);
    EXPECT_EQ(build.stats.resolved_buried_holes, 1u);
    EXPECT_EQ(build.stats.resolved_blind_holes, 1u);
    EXPECT_EQ(build.stats.resolved_finite_depth_slots, 1u);
    EXPECT_EQ(build.stats.resolved_rout_features, 1u);
    EXPECT_EQ(build.stats.rout_profile_evidence_layers, 0u);
    EXPECT_EQ(build.stats.skipped_drills, 0u);
    EXPECT_EQ(build.brep->solid_count(), 2u);
    EXPECT_EQ(build.stats.brep_shell_count, 3u);

    const auto root = fixture::make_f1("board3d-step-depth-features");
    const auto target =
        root / std::filesystem::path(L"多岛-盲埋-ROUT.step");
    const auto exported = b3::export_step(*build.brep, target);
    ASSERT_TRUE(exported.success) << exported.error;
    const auto roundtrip = read_step_roundtrip(target);
    ASSERT_FALSE(roundtrip.IsNull());
    EXPECT_EQ(shape_count(roundtrip, TopAbs_SOLID),
              build.brep->solid_count());
    EXPECT_EQ(shape_count(roundtrip, TopAbs_SHELL),
              build.stats.brep_shell_count);
    EXPECT_EQ(shape_count(roundtrip, TopAbs_FACE),
              build.brep->face_count());
    EXPECT_EQ(shape_count(roundtrip, TopAbs_EDGE),
              build.stats.brep_edge_count);
    EXPECT_NEAR(shape_volume(roundtrip), build.brep->volume_mm3(),
                std::max(1e-5, build.brep->volume_mm3() * 1e-7));
    EXPECT_NEAR(shape_surface_area(roundtrip),
                build.brep->surface_area_mm2(),
                std::max(1e-4, build.brep->surface_area_mm2() * 1e-7));
}

TEST(Board3D, StepExportCreatesNewFileAndRejectsDirectoryTarget) {
    FixtureBuilder board;
    board.configure(1.6, true, true);
    board.profile(outline_box(0, 0, 20, 20));
    board.copper("TOP", 0);
    board.copper("BOTTOM", 1);

    auto document = board.document();
    const auto build = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(build.success) << diagnostic_messages(build);
    ASSERT_TRUE(build.brep);

    const auto fixture_root = fixture::make_f1("board3d-step-new-target");
    const auto new_target =
        fixture_root / std::filesystem::path(L"新建 板体.step");
    ASSERT_FALSE(std::filesystem::exists(new_target));

    const auto created = b3::export_step(*build.brep, new_target);
    ASSERT_TRUE(created.success) << created.error;
    ASSERT_TRUE(std::filesystem::is_regular_file(new_target));
    EXPECT_EQ(std::filesystem::file_size(new_target), created.byte_count);
    EXPECT_GT(created.byte_count, 1024u);

    const auto directory_target =
        fixture_root / std::filesystem::path(L"不能作为文件.step");
    ASSERT_TRUE(std::filesystem::create_directory(directory_target));
    const auto rejected = b3::export_step(*build.brep, directory_target);
    EXPECT_FALSE(rejected.success);
    EXPECT_NE(rejected.error.find("目录"), std::string::npos);
    EXPECT_TRUE(std::filesystem::is_directory(directory_target));
    EXPECT_EQ(partial_export_count(fixture_root), 0u);
}

TEST(Board3D, StepExportFailureKeepsExistingTarget) {
    const auto fixture_root = fixture::make_f1("board3d-step-preserve");
    const auto target =
        fixture_root / std::filesystem::path(L"保留 原文件.step");
    {
        std::ofstream existing(target, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(existing.is_open());
        existing << "original-target";
    }

    const auto exported = b3::export_step(b3::BoardBRep{}, target);
    EXPECT_FALSE(exported.success);
    EXPECT_FALSE(exported.error.empty());
    EXPECT_EQ(read_text_file(target), "original-target");
    EXPECT_EQ(partial_export_count(fixture_root), 0u);
}

TEST(Board3D, DenseThroughHolesSlotsAndCautiousSpans) {
    FixtureBuilder board;
    board.configure(1.8, true, true);
    board.profile(outline_box(0, 0, 30, 20));
    board.profile(outline_box(8, 8, 10, 10), edb::Polarity::Negative);
    board.copper("TOP", 0);
    board.copper("INNER", 5);
    board.copper("BOTTOM", 10);

    auto through = [](double x, double y, double diameter) {
        edb::Drill drill;
        drill.kind = edb::DrillKind::Through;
        drill.location = edb::Point(edb::round_mm_to_coord(x),
                                    edb::round_mm_to_coord(y));
        drill.diameter_mm = diameter;
        drill.start_layer = "top";
        drill.end_layer = "bottom";
        return drill;
    };
    board.drill(through(5, 5, 2.0));
    board.drill(through(5.5, 5, 2.0));

    edb::Drill slot;
    slot.kind = edb::DrillKind::Slot;
    slot.location = edb::Point(edb::round_mm_to_coord(20),
                               edb::round_mm_to_coord(8));
    slot.slot_width_mm = 1.0;
    slot.slot_height_mm = 4.0;
    slot.rotation_deg = 35.0;
    slot.start_layer = "BOTTOM";
    slot.end_layer = "TOP";
    board.drill(slot);

    edb::Drill blind = through(25, 15, 1.0);
    blind.kind = edb::DrillKind::Blind;
    blind.end_layer = "INNER";
    board.drill(blind);
    edb::Drill unknown = through(27, 15, 0.8);
    unknown.start_layer.clear();
    unknown.end_layer.clear();
    board.drill(unknown);

    auto document = board.document();
    const auto input = b3::capture_input(*document);
    ASSERT_TRUE(input.capture_ok);
    const auto result = b3::build_board(input);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    ASSERT_TRUE(result.mesh);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Preview);
    EXPECT_EQ(result.stats.resolved_through_holes, 2u);
    EXPECT_EQ(result.stats.resolved_through_slots, 1u);
    EXPECT_EQ(result.stats.skipped_drills, 2u);
    EXPECT_TRUE(result.mesh->closed_manifold);
    expect_occt_brep(result);
    EXPECT_EQ(result.brep->solid_count(), 1u);
    EXPECT_LT(result.mesh->material_area_mm2, 596.0);
    EXPECT_NEAR(result.mesh->volume_mm3,
                result.mesh->material_area_mm2 * 1.8, 1e-7);
    expect_material_groups(*result.mesh, 4);

    const auto outer = std::find_if(result.mesh->groups.begin(),
        result.mesh->groups.end(), [](const b3::MeshGroup& group) {
            return group.kind == b3::MeshGroupKind::OuterWall;
        });
    ASSERT_NE(outer, result.mesh->groups.end());
    for (size_t i = outer->first_vertex;
         i < outer->first_vertex + outer->vertex_count; ++i)
        EXPECT_NEAR(result.mesh->vertices[i].nz, 0.0f, 1e-7);
}

TEST(Board3D, BlindRoundHoleKeepsOppositeFace) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));

    edb::Drill drill;
    drill.kind = edb::DrillKind::Blind;
    drill.location = edb::Point(edb::round_mm_to_coord(10),
                                edb::round_mm_to_coord(10));
    drill.diameter_mm = 2.0;
    drill.span_confirmed = true;
    drill.z_min_mm = -0.6;
    drill.z_max_mm = 0.0;
    board.drill(drill);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result, false);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.resolved_blind_holes, 1u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.skipped_drills, 0u)
        << diagnostic_messages(result);
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(), 640.0 - pi * 0.6, 1e-5)
        << diagnostic_messages(result);
    EXPECT_FALSE(hit_group_xy(*result.mesh, b3::MeshGroupKind::TopFace,
                              0.0, 0.0));
    EXPECT_TRUE(hit_group_xy(*result.mesh, b3::MeshGroupKind::BottomFace,
                             0.0, 0.0));
}

TEST(Board3D, BottomBlindRoundHoleKeepsTopFace) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));

    edb::Drill drill;
    drill.kind = edb::DrillKind::Blind;
    drill.location = edb::Point(edb::round_mm_to_coord(10),
                                edb::round_mm_to_coord(10));
    drill.diameter_mm = 2.0;
    drill.span_confirmed = true;
    drill.z_min_mm = -1.6;
    drill.z_max_mm = -1.0;
    board.drill(drill);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result, false);
    EXPECT_EQ(result.stats.resolved_blind_holes, 1u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.skipped_drills, 0u)
        << diagnostic_messages(result);
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(), 640.0 - pi * 0.6, 1e-5)
        << diagnostic_messages(result);
    EXPECT_TRUE(hit_group_xy(*result.mesh, b3::MeshGroupKind::TopFace,
                             0.0, 0.0));
    EXPECT_FALSE(hit_group_xy(*result.mesh, b3::MeshGroupKind::BottomFace,
                              0.0, 0.0));
}

TEST(Board3D, BuriedRoundHoleCreatesSecondClosedShell) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));

    edb::Drill drill;
    drill.kind = edb::DrillKind::Buried;
    drill.location = edb::Point(edb::round_mm_to_coord(10),
                                edb::round_mm_to_coord(10));
    drill.diameter_mm = 2.0;
    drill.span_confirmed = true;
    drill.z_min_mm = -1.1;
    drill.z_max_mm = -0.4;
    board.drill(drill);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result, false);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.resolved_buried_holes, 1u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.skipped_drills, 0u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.brep->solid_count(), 1u);
    EXPECT_EQ(result.stats.brep_shell_count, 2u);
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(),
                640.0 - pi * 0.7, 1e-5)
        << diagnostic_messages(result);
    EXPECT_TRUE(hit_group_xy(*result.mesh, b3::MeshGroupKind::TopFace,
                             0.0, 0.0));
    EXPECT_TRUE(hit_group_xy(*result.mesh, b3::MeshGroupKind::BottomFace,
                             0.0, 0.0));
    EXPECT_TRUE(result.mesh->closed_manifold);
}

TEST(Board3D, FiniteDepthSlotRemovesExpectedVolume) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));

    edb::Drill drill;
    drill.kind = edb::DrillKind::Slot;
    drill.location = edb::Point(edb::round_mm_to_coord(10),
                                edb::round_mm_to_coord(10));
    drill.slot_width_mm = 1.0;
    drill.slot_height_mm = 4.0;
    drill.rotation_deg = 0.0;
    drill.span_confirmed = true;
    drill.z_min_mm = -1.2;
    drill.z_max_mm = -0.4;
    board.drill(drill);

    auto document = board.document();
    const auto result = build_with_tolerance(
        b3::capture_input(*document), 1e-4);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result, false);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Ready)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.resolved_finite_depth_slots, 1u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.resolved_through_slots, 0u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.skipped_drills, 0u)
        << diagnostic_messages(result);
    constexpr double pi = 3.14159265358979323846;
    const double slot_area = 3.0 + pi * 0.25;
    EXPECT_NEAR(result.brep->volume_mm3(),
                640.0 - slot_area * 0.8, 2e-3)
        << diagnostic_messages(result);
    EXPECT_EQ(result.brep->solid_count(), 1u);
    EXPECT_EQ(result.stats.brep_shell_count, 2u);
}

TEST(Board3D, SameXyOppositeBlindHolesAreNotMerged) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));

    const edb::Point location(edb::round_mm_to_coord(10),
                              edb::round_mm_to_coord(10));
    edb::Drill top;
    top.kind = edb::DrillKind::Blind;
    top.location = location;
    top.diameter_mm = 2.0;
    top.span_confirmed = true;
    top.z_min_mm = -0.4;
    top.z_max_mm = 0.0;
    board.drill(top);

    edb::Drill bottom = top;
    bottom.z_min_mm = -1.6;
    bottom.z_max_mm = -1.2;
    board.drill(bottom);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result, false);
    EXPECT_EQ(result.stats.resolved_blind_holes, 2u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.skipped_drills, 0u)
        << diagnostic_messages(result);
    EXPECT_EQ(result.stats.duplicate_drills_merged, 0u)
        << diagnostic_messages(result);
    EXPECT_FALSE(has_diagnostic(
        result, b3::DiagnosticCode::DuplicateHoleMerged));
    constexpr double pi = 3.14159265358979323846;
    EXPECT_NEAR(result.brep->volume_mm3(),
                640.0 - 2.0 * pi * 0.4, 1e-5)
        << diagnostic_messages(result);
    EXPECT_FALSE(hit_group_xy(*result.mesh, b3::MeshGroupKind::TopFace,
                              0.0, 0.0));
    EXPECT_FALSE(hit_group_xy(*result.mesh, b3::MeshGroupKind::BottomFace,
                              0.0, 0.0));
}

TEST(Board3D, InvalidFiniteDepthSpansStayPreview) {
    FixtureBuilder board;
    board.configure(1.6);
    board.profile(outline_box(0, 0, 20, 20));

    edb::Drill missing;
    missing.kind = edb::DrillKind::Blind;
    missing.location = edb::Point(edb::round_mm_to_coord(8),
                                  edb::round_mm_to_coord(10));
    missing.diameter_mm = 1.0;
    board.drill(missing);

    edb::Drill outside = missing;
    outside.location = edb::Point(edb::round_mm_to_coord(10),
                                  edb::round_mm_to_coord(10));
    outside.span_confirmed = true;
    outside.z_min_mm = -0.5;
    outside.z_max_mm = 0.2;
    board.drill(outside);

    edb::Drill zero = missing;
    zero.kind = edb::DrillKind::Buried;
    zero.location = edb::Point(edb::round_mm_to_coord(12),
                               edb::round_mm_to_coord(10));
    zero.span_confirmed = true;
    zero.z_min_mm = -0.8;
    zero.z_max_mm = -0.8;
    board.drill(zero);

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    expect_occt_brep(result);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Preview);
    EXPECT_EQ(result.stats.skipped_drills, 3u);
    EXPECT_EQ(result.stats.resolved_blind_holes, 0u);
    EXPECT_EQ(result.stats.resolved_buried_holes, 0u);
    EXPECT_TRUE(has_diagnostic(
        result, b3::DiagnosticCode::HoleSpanUnknown));
    EXPECT_TRUE(has_diagnostic(
        result, b3::DiagnosticCode::HoleSpanMismatch));
    EXPECT_NEAR(result.brep->volume_mm3(), 640.0, 1e-6);
}

TEST(Board3D, MultiIslandArcOutlineAndPreviewThickness) {
    FixtureBuilder board;
    board.configure(0.0, false, true);

    const edb::Point center(edb::round_mm_to_coord(6),
                            edb::round_mm_to_coord(6));
    const edb::Coord radius = edb::round_mm_to_coord(4);
    const std::array<edb::Point, 4> cardinal{
        center + edb::Vector(radius, 0),
        center + edb::Vector(0, radius),
        center + edb::Vector(-radius, 0),
        center + edb::Vector(0, -radius)
    };
    edb::Contour circle;
    for (size_t i = 0; i < cardinal.size(); ++i)
        circle.emplace_back(edb::Arc{
            cardinal[i], cardinal[(i + 1) % cardinal.size()], center, false
        });
    const auto rectangle = straight_contour({
        edb::Point(edb::round_mm_to_coord(14), edb::round_mm_to_coord(2)),
        edb::Point(edb::round_mm_to_coord(20), edb::round_mm_to_coord(2)),
        edb::Point(edb::round_mm_to_coord(20), edb::round_mm_to_coord(7)),
        edb::Point(edb::round_mm_to_coord(14), edb::round_mm_to_coord(7))
    });
    auto outline = std::make_shared<const edb::OutlineBlock>(
        std::vector<edb::SurfaceIsland>{
            {circle, {}},
            {rectangle, {}}
        });
    board.profile(outline);
    board.profile(outline_box(16, 4, 18, 5), edb::Polarity::Negative);

    auto document = board.document();
    const auto input = b3::capture_input(*document);
    ASSERT_TRUE(input.capture_ok);
    const auto result = b3::build_board(input);
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    ASSERT_TRUE(result.mesh);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Preview);
    EXPECT_FALSE(result.thickness.confirmed);
    EXPECT_TRUE(result.thickness.preview);
    EXPECT_NEAR(result.thickness.value_mm, 1.6, 1e-12);
    EXPECT_TRUE(result.mesh->closed_manifold);
    expect_occt_brep(result);
    EXPECT_EQ(result.brep->solid_count(), 2u);

    const auto outer = std::find_if(result.mesh->groups.begin(),
        result.mesh->groups.end(), [](const b3::MeshGroup& group) {
            return group.kind == b3::MeshGroupKind::OuterWall;
        });
    ASSERT_NE(outer, result.mesh->groups.end());
    EXPECT_GT(outer->vertex_count, 16u);
    expect_material_groups(*result.mesh, 4);
}

TEST(Board3D, LargeSingleSolidUsesScaledValidationAndDisplayMesh) {
    FixtureBuilder board;
    board.configure(1.6, true, true);
    board.profile(outline_box(0, 0, 30, 20));
    board.copper("TOP", 0);
    board.copper("BOTTOM", 1);

    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 8; ++column) {
            edb::Drill drill;
            drill.kind = edb::DrillKind::Through;
            drill.location = edb::Point(
                edb::round_mm_to_coord(3.0 + column * 3.25),
                edb::round_mm_to_coord(3.0 + row * 2.75));
            drill.diameter_mm = 1.0;
            drill.start_layer = "TOP";
            drill.end_layer = "BOTTOM";
            board.drill(drill);
        }
    }

    auto document = board.document();
    const auto result = b3::build_board(b3::capture_input(*document));
    ASSERT_TRUE(result.success) << diagnostic_messages(result);
    ASSERT_TRUE(result.mesh);
    EXPECT_TRUE(result.stats.brep_analyzer_skipped);
    EXPECT_GT(result.stats.brep_wire_count, 128u);
    EXPECT_TRUE(result.stats.used_delabella_mesh);
    EXPECT_EQ(result.brep->solid_count(), 1u);
    EXPECT_EQ(result.stats.brep_shell_count, 1u);
    EXPECT_GT(result.stats.brep_face_count, 48u);
    EXPECT_GT(result.stats.brep_edge_count,
              result.stats.brep_face_count);
    EXPECT_EQ(result.stats.brep_bad_edge_count, 0u);
    EXPECT_TRUE(result.mesh->closed_manifold);
    expect_occt_brep(result);
    expect_material_groups(*result.mesh, 4);
}

TEST(Board3D, MissingProfileDoesNotCreateBoundingBoxBoard) {
    FixtureBuilder board;
    board.configure(1.6, true, true);
    const auto* stored =
        board.builder.store().find<edb::StepDefinition>(board.step);
    ASSERT_NE(stored, nullptr);
    auto definition = *stored;
    definition.profile_complete = false;
    ASSERT_TRUE(board.builder.store().replace(
        board.step, edb::EntityPayload{std::move(definition)}));
    auto document = board.document();
    const auto input = b3::capture_input(*document);
    const auto result = b3::build_board(input);
    EXPECT_FALSE(result.success);
    EXPECT_FALSE(result.mesh);
    EXPECT_EQ(result.status, b3::BoardBuildStatus::Failed);
    const bool has_profile_error = std::any_of(
        result.diagnostics.begin(), result.diagnostics.end(),
        [](const b3::Diagnostic& item) {
            return item.code == b3::DiagnosticCode::ProfileIncomplete ||
                   item.code == b3::DiagnosticCode::MissingProfile;
        });
    EXPECT_TRUE(has_profile_error);
}

TEST(Board3D, ThicknessPolicyValidation) {
    b3::BoardBuildInput input;
    input.capture_ok = true;
    input.thickness_mm = 0.0;
    input.thickness_confirmed = false;

    const auto preview = b3::resolve_thickness(input);
    EXPECT_TRUE(preview.usable);
    EXPECT_TRUE(preview.preview);
    EXPECT_FALSE(preview.confirmed);
    EXPECT_DOUBLE_EQ(preview.value_mm, 1.6);

    b3::ThicknessRequest override_request;
    override_request.mode = b3::ThicknessMode::Override;
    override_request.value_mm = 2.25;
    const auto override_plan = b3::resolve_thickness(input, override_request);
    EXPECT_TRUE(override_plan.usable);
    EXPECT_TRUE(override_plan.confirmed);
    EXPECT_FALSE(override_plan.preview);
    EXPECT_DOUBLE_EQ(override_plan.value_mm, 2.25);

    override_request.value_mm = 0.0;
    const auto invalid = b3::resolve_thickness(input, override_request);
    EXPECT_FALSE(invalid.usable);
    ASSERT_FALSE(invalid.diagnostics.empty());
    EXPECT_EQ(invalid.diagnostics.front().code,
              b3::DiagnosticCode::ThicknessInvalid);
}

TEST(Board3D, RealSamplesIfPresent) {
    const auto locate = [](const std::string& relative) {
        const auto candidate = (fixture::repo_root() / relative).lexically_normal();
        return std::filesystem::is_directory(candidate)
            ? candidate : std::filesystem::path{};
    };
    const std::array<std::pair<std::string, std::filesystem::path>, 2> samples{{
        {"rk3368_v1_0", locate("data/rk3368_v1_0")},
        {"sailwind_nbiot-1", locate("data/sailwind_nbiot-1")}
    }};
    if (samples[0].second.empty() && samples[1].second.empty())
        GTEST_SKIP() << "optional real ODB++ fixtures are not present";

    for (const auto& [name, path] : samples) {
        if (path.empty())
            continue;
        SCOPED_TRACE(name);
        edb::PcbDocument document;
        const auto fallback =
            fixture::fixtures_root() / "board3d-real-import";
        const auto imported = easydrc::io::import_odb_directory(
            document, path, "board3d-test", {}, fallback);
        ASSERT_TRUE(imported.ok) << name << ": " << imported.error;
        const auto input = b3::capture_input(document);
        ASSERT_TRUE(input.capture_ok) << name;
        const auto result = b3::build_board(input);
        ASSERT_TRUE(result.success) << name << '\n' << diagnostic_messages(result);
        ASSERT_TRUE(result.mesh) << name;

        const auto& mesh = *result.mesh;
        EXPECT_TRUE(mesh.valid()) << name;
        EXPECT_TRUE(mesh.closed_manifold) << name;
        expect_occt_brep(result);
        EXPECT_GT(result.brep->solid_count(), 0u) << name;
        EXPECT_GT(result.brep->face_count(), 0u) << name;
        EXPECT_GT(result.stats.resolved_through_holes +
                  result.stats.resolved_through_slots, 0u) << name;
        EXPECT_GT(result.stats.resolved_rout_features, 0u) << name;
        EXPECT_EQ(result.stats.unhandled_rout_features, 0u) << name;
        EXPECT_GT(result.stats.rout_profile_evidence_layers, 0u) << name;
        EXPECT_FALSE(has_diagnostic(
            result, b3::DiagnosticCode::RoutUnhandled)) << name;
        EXPECT_GT(result.stats.brep_wire_count, 128u) << name;
        EXPECT_TRUE(result.stats.brep_analyzer_skipped) << name;
        EXPECT_TRUE(result.stats.used_delabella_mesh) << name;
        EXPECT_GE(result.stats.brep_face_count, 128u) << name;
        EXPECT_GT(result.stats.brep_edge_count,
                  result.stats.brep_face_count) << name;
        EXPECT_EQ(result.stats.brep_bad_edge_count, 0u) << name;
        if (name == "rk3368_v1_0") {
            EXPECT_EQ(result.stats.brep_face_count, 2891u);
            EXPECT_EQ(result.stats.brep_edge_count, 8667u);
            EXPECT_NEAR(result.brep->volume_mm3(),
                        10663.72743653, 1e-3);
        }
        if (name == "sailwind_nbiot-1") {
            EXPECT_NEAR(result.brep->volume_mm3(),
                        12852.80807906, 1e-3);
        }
        const char* real_step_export =
            std::getenv("EASYDRC_RUN_REAL_STEP_EXPORT");
        if (real_step_export && *real_step_export &&
            std::string(real_step_export) != "0") {
            const auto export_target =
                fixture::make_f1("board3d-real-step-" + name) /
                "board.step";
            const auto exported =
                b3::export_step(*result.brep, export_target);
            ASSERT_TRUE(exported.success)
                << name << ": " << exported.error;
            const auto roundtrip = read_step_roundtrip(export_target);
            ASSERT_FALSE(roundtrip.IsNull()) << name;
            EXPECT_EQ(shape_count(roundtrip, TopAbs_SOLID),
                      result.brep->solid_count()) << name;
            EXPECT_EQ(shape_count(roundtrip, TopAbs_SHELL),
                      result.stats.brep_shell_count) << name;
            EXPECT_NEAR(shape_volume(roundtrip), result.brep->volume_mm3(),
                        std::max(1e-3,
                                 result.brep->volume_mm3() * 1e-7))
                << name;
            EXPECT_NEAR(shape_surface_area(roundtrip),
                        result.brep->surface_area_mm2(),
                        std::max(1e-2,
                                 result.brep->surface_area_mm2() * 1e-7))
                << name;
        }
        if (input.thickness_confirmed)
            EXPECT_NEAR(result.thickness.value_mm, input.thickness_mm, 1e-12)
                << name;
    }
}

} // namespace

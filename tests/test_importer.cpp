#include "db/content.hpp"
#include "db/feature_bounds.hpp"
#include "db/transform.hpp"
#include "io/odb_importer.hpp"
#include "io/odb_source.hpp"
#include "odb_fixture.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace easydrc;
namespace edb = easydrc::db;

namespace {

namespace fs = std::filesystem;

const edb::Surface* find_surface(const edb::ReadView& view, const std::string& layer) {
    const auto* refs = view.by_layer(layer);
    if (!refs)
        return nullptr;
    for (const auto& ref : *refs)
        if (ref.type == edb::EntityType::Surface)
            return view.find<edb::Surface>(ref.id);
    return nullptr;
}

double points_area(const std::vector<edb::Point>& points) {
    double area = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& a = points[i];
        const auto& b = points[(i + 1) % points.size()];
        area += double(a.x()) * double(b.y()) - double(b.x()) * double(a.y());
    }
    return std::abs(area) / 2.0 * edb::kQ_MM * edb::kQ_MM;
}

std::vector<edb::Point> hull_points(const edb::Polygon& polygon) {
    std::vector<edb::Point> points;
    for (auto it = polygon.begin_hull(); it != polygon.end_hull(); ++it)
        points.push_back(*it);
    return points;
}

std::vector<edb::Point> hole_points(const edb::Polygon& polygon, unsigned int hole) {
    std::vector<edb::Point> points;
    for (auto it = polygon.begin_hole(hole); it != polygon.end_hole(hole); ++it)
        points.push_back(*it);
    return points;
}

double polygon_area(const edb::Polygon& polygon) {
    double area = points_area(hull_points(polygon));
    for (unsigned int h = 0; h < polygon.holes(); ++h)
        area -= points_area(hole_points(polygon, h));
    return area;
}

double surface_area(const edb::Surface& surface) {
    double area = 0;
    for (const auto& contour : surface.outline->polygons())
        area += polygon_area(contour);
    return area;
}

bool point_in_points(const std::vector<edb::Point>& points, edb::Point point) {
    int crossings = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& current = points[i];
        const auto& next = points[(i + 1) % points.size()];
        const double x1 = current.x(), y1 = current.y(), x2 = next.x(), y2 = next.y();
        if ((y1 > point.y()) != (y2 > point.y())) {
            const double x = x1 + (double(point.y()) - y1) * (x2 - x1) / (y2 - y1);
            if (x > point.x())
                ++crossings;
        }
    }
    return crossings % 2 == 1;
}

bool material_at(const edb::Surface& surface, edb::Point point) {
    for (const auto& island : surface.outline->polygons()) {
        if (!point_in_points(hull_points(island), point))
            continue;
        bool in_hole = false;
        for (unsigned h = 0; h < island.holes(); ++h)
            in_hole |= point_in_points(hole_points(island, h), point);
        if (!in_hole)
            return true;
    }
    return false;
}

std::string stack_attrlist(double dielectric_mm, double copper_um) {
    std::ostringstream output;
    output << "UNITS=MM\n"
           << ".layer_dielectric = " << dielectric_mm << "\n"
           << ".copper_weight = " << copper_um << "\n";
    return output.str();
}

std::string compact_stack_attrlist(bool dielectric_layer, double thickness) {
    std::ostringstream output;
    output << "UNITS=MM\n";
    if (dielectric_layer)
        output << ".layer_dielectric = " << thickness << "\n";
    else
        output << ".copper_weight = " << thickness << "\n";
    return output.str();
}

std::string stack_matrix(const std::string& start, const std::string& end) {
    return "LAYER {\nNAME=top\nROW=1\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=dielectric_1\nROW=2\nCONTEXT=BOARD\nTYPE=DIELECTRIC\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=inner_1\nROW=3\nCONTEXT=BOARD\nTYPE=MIXED\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=dielectric_2\nROW=4\nCONTEXT=BOARD\nTYPE=DIELECTRIC\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=inner_2\nROW=5\nCONTEXT=BOARD\nTYPE=POWER_GROUND\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=dielectric_3\nROW=6\nCONTEXT=BOARD\nTYPE=DIELECTRIC\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=bottom\nROW=7\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n"
           "LAYER {\nNAME=drill\nROW=8\nCONTEXT=BOARD\nTYPE=DRILL\nPOLARITY=POSITIVE\n"
           "START_NAME=" + start + "\nEND_NAME=" + end + "\n}\n";
}

void write_stack_layer(const fs::path& job,
                       const std::string& name,
                       double dielectric_mm,
                       double copper_um,
                       bool missing_thickness = false) {
    if (name != "top")
        fixture::write_file(job / "steps" / "pcb" / "layers" / name / "features", "UNITS=MM\n");
    fixture::write_file(
        job / "steps" / "pcb" / "layers" / name / "attrlist",
        missing_thickness ? std::string("UNITS=MM\n")
                          : stack_attrlist(dielectric_mm, copper_um));
}

fs::path make_complete_stack(const std::string& name,
                             const std::string& start,
                             const std::string& end,
                             const std::string& missing_layer = {}) {
    const auto job = fixture::make_f1(name);
    fixture::write_file(job / "matrix" / "matrix", stack_matrix(start, end));
    const struct {
        const char* name;
        double dielectric;
        double copper;
    } layers[] = {
        {"top", 0.0, 35.0},
        {"dielectric_1", 0.1, 0.0},
        {"inner_1", 0.0, 35.0},
        {"dielectric_2", 0.2, 0.0},
        {"inner_2", 0.0, 35.0},
        {"dielectric_3", 0.3, 0.0},
        {"bottom", 0.0, 35.0},
    };
    for (const auto& layer : layers) {
        write_stack_layer(job, layer.name, layer.dielectric, layer.copper,
                          missing_layer == layer.name);
    }
    return job;
}

void make_two_layer_stack(const fs::path& job,
                          const std::string& start,
                          const std::string& end) {
    fixture::write_file(
        job / "matrix" / "matrix",
        "LAYER {\nNAME=top\nROW=1\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n"
        "LAYER {\nNAME=dielectric_1\nROW=2\nCONTEXT=BOARD\nTYPE=DIELECTRIC\nPOLARITY=POSITIVE\n}\n"
        "LAYER {\nNAME=bot\nROW=3\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n"
        "LAYER {\nNAME=drill\nROW=4\nCONTEXT=BOARD\nTYPE=DRILL\nPOLARITY=POSITIVE\n"
        "START_NAME=" + start + "\nEND_NAME=" + end + "\n}\n");
    fixture::write_file(job / "steps" / "pcb" / "layers" / "dielectric_1" / "features",
                        "UNITS=MM\n");
    fixture::write_file(job / "steps" / "pcb" / "layers" / "top" / "attrlist",
                        stack_attrlist(0.0, 35.0));
    fixture::write_file(job / "steps" / "pcb" / "layers" / "dielectric_1" / "attrlist",
                        stack_attrlist(0.1, 0.0));
    fixture::write_file(job / "steps" / "pcb" / "layers" / "bot" / "attrlist",
                        stack_attrlist(0.0, 35.0));
}

void write_drill_tools(const fs::path& job, const std::string& records) {
    fixture::write_file(job / "steps" / "pcb" / "layers" / "drill" / "tools",
                        "UNITS=MM\nTHICKNESS=740\n" + records);
}

void make_tgz(const fs::path& root, const fs::path& archive_path) {
    auto* archive = archive_write_new();
    ASSERT_NE(archive, nullptr);
    ASSERT_EQ(archive_write_set_format_pax_restricted(archive), ARCHIVE_OK);
    ASSERT_EQ(archive_write_add_filter_gzip(archive), ARCHIVE_OK);
    ASSERT_EQ(archive_write_open_filename(archive, archive_path.string().c_str()), ARCHIVE_OK);
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file())
            continue;
        const auto relative = entry.path().lexically_relative(root).generic_string();
        std::ifstream in(entry.path(), std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto* item = archive_entry_new();
        archive_entry_set_pathname(item, relative.c_str());
        archive_entry_set_size(item, static_cast<la_int64_t>(bytes.size()));
        archive_entry_set_filetype(item, AE_IFREG);
        archive_entry_set_perm(item, 0644);
        ASSERT_EQ(archive_write_header(archive, item), ARCHIVE_OK);
        if (!bytes.empty())
            ASSERT_EQ(archive_write_data(archive, bytes.data(), bytes.size()), la_ssize_t(bytes.size()));
        archive_entry_free(item);
    }
    ASSERT_EQ(archive_write_close(archive), ARCHIVE_OK);
    archive_write_free(archive);
}

} // namespace

TEST(Importer, ComponentPackageAssociationBoundsAndRevision) {
    auto job = fixture::make_f1("package_bounds");
    fixture::add_component_layer(job);
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    edb::FootprintDefinition package;
    edb::EntityId first;
    {
        const auto v = doc.read();
        const auto layer = v.layer_id("comp_+_top");
        const auto* ids = v.components_by_layer(v.root_step(), layer);
        ASSERT_TRUE(ids);
        ASSERT_EQ(ids->size(), 2u);
        EXPECT_FALSE(v.by_layer(v.root_step(), layer));
        first = ids->front();
        const auto* c = v.find<edb::Component>(first);
        ASSERT_TRUE(c);
        const auto* fp = v.footprint_for_component(*c);
        ASSERT_TRUE(fp);
        EXPECT_EQ(c->footprint_id, v.find<edb::Component>(ids->back())->footprint_id);
        EXPECT_TRUE(fp->geometry_complete);
        ASSERT_EQ(fp->pins.size(), 2u);
        EXPECT_EQ(fp->pins.front().name, "5");
        EXPECT_EQ(edb::entity_bounds(*c, v.store()), edb::Box(4500000,1500000,5500000,3500000));
        for (auto id : v.pins_for_component(first)) {
            const auto* pin = v.find<edb::Pin>(id);
            const auto* local = v.footprint_pin(*pin);
            ASSERT_TRUE(local);
            EXPECT_EQ(local->name, pin->name);
            EXPECT_EQ(edb::ComponentTransform(*c).map(local->center), pin->location);
        }
        package = *fp;
    }
    package.outlines.clear();
    package.declared_bounds = edb::Box(-1500000,-500000,1500000,500000);
    ASSERT_TRUE(doc.modify(package).ok);
    const auto hits = doc.read().query_bbox(edb::Box(5000000,3800000,5000000,3800000));
    EXPECT_NE(std::find(hits.begin(), hits.end(), edb::EntityRef{edb::EntityType::Component,first}), hits.end());
}

TEST(Importer, BottomPackagePlacementInInches) {
    auto job = fixture::make_f1("bottom_placement");
    fixture::write_file(job / "matrix/matrix", fixture::f1_matrix() +
        "LAYER {\nROW=4\nCONTEXT=BOARD\nTYPE=COMPONENT\nNAME=COMP_+_BOT\nPOLARITY=POSITIVE\n}\n");
    fixture::write_file(job / "steps/pcb/layers/comp_+_bot/features", "UNITS=MM\n");
    fixture::write_file(job / "steps/pcb/layers/comp_+_bot/components",
        "UNITS=INCH\nCMP 0 1 1 90 N U1 TEST\nTOP 0 0.8 0.9 90 N 0 0 A\n");
    fixture::write_file(job / "steps/pcb/eda/data",
        "HDR Pads PowerPCB file\nUNITS=INCH\nLYR top bot\nNET $NONE$ ;;ID=1\n"
        "PKG TEST 0 -0.3 -0.3 0.3 0.3\nRC -0.3 -0.3 0.6 0.6\nPIN A S 0.1 0.2 0 U U\nCR 0.1 0.2 0.05\n");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    const auto v = doc.read();
    const auto* ids = v.components_by_layer(v.root_step(), v.layer_id("COMP_+_BOT"));
    ASSERT_TRUE(ids);
    ASSERT_EQ(ids->size(), 1u);
    const auto* c = v.find<edb::Component>(ids->front());
    ASSERT_TRUE(c->mirror);
    EXPECT_EQ(c->mirror_text, "N");
    EXPECT_EQ(c->location, edb::Point(12700000,12700000));
    const auto& pins = v.pins_for_component(c->header.id);
    ASSERT_EQ(pins.size(), 1u);
    const auto* pin = v.find<edb::Pin>(pins.front());
    const auto* local = v.footprint_pin(*pin);
    ASSERT_TRUE(local);
    EXPECT_EQ(edb::ComponentTransform(*c).map(local->center), pin->location);
}

TEST(Importer, LdoComponentGeometry) {
    const fs::path job = "D:/data/ODB++/LDO";
    if (!fs::exists(job / "matrix/matrix")) GTEST_SKIP() << "Optional LDO sample";
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    const auto v = doc.read();
    const auto* ids = v.components_by_layer(v.root_step(), v.layer_id("comp_+_top"));
    ASSERT_TRUE(ids);
    ASSERT_EQ(ids->size(), 32u);
    const auto* packages = v.by_type(edb::EntityType::FootprintDefinition);
    ASSERT_TRUE(packages);
    ASSERT_EQ(packages->size(), 8u);
    size_t count = 0, definitions = 0;
    for (auto id : *packages) {
        const auto* fp = v.find<edb::FootprintDefinition>(id);
        EXPECT_TRUE(fp->geometry_complete) << fp->name;
        definitions += fp->pins.size();
    }
    EXPECT_EQ(definitions, 37u);
    for (auto id : *ids) {
        const auto* c = v.find<edb::Component>(id);
        ASSERT_TRUE(v.footprint_for_component(*c)) << c->refdes;
        for (auto pinId : v.pins_for_component(id)) {
            const auto* pin = v.find<edb::Pin>(pinId);
            const auto* local = v.footprint_pin(*pin);
            ASSERT_TRUE(local);
            EXPECT_EQ(local->name, pin->name);
            EXPECT_FALSE(local->outlines.empty());
            const auto q = edb::ComponentTransform(*c).map(local->center);
            EXPECT_NEAR(q.x(), pin->location.x(), 1);
            EXPECT_NEAR(q.y(), pin->location.y(), 1);
            ++count;
        }
    }
    EXPECT_EQ(count, 97u);
}

TEST(Exporter, TgzRoundTripPreservesOriginalFilesAndEmptyDirectories) {
    const auto job = fixture::make_f1("export-roundtrip");
    const auto target = job.parent_path() / "copy.tgz";
    fixture::write_file(job / "misc" / "extra.bin", std::string("a\0b", 3));
    fs::create_directories(job / "misc" / "empty");
    edb::PcbDocument original;
    ASSERT_TRUE(io::import_odb_directory(original, job).ok);
    fixture::write_file(job / "misc" / "extra.bin", "changed after import");
    const auto source = original.read().sources();
    std::ofstream out(target, std::ios::binary);
    io::write_odb_tgz(source, [&](const void* block, size_t size) {
        return bool(out.write(static_cast<const char*>(block), size));
    });
    out.close();
    ASSERT_TRUE(out);
    edb::PcbDocument copy;
    const auto result = io::import_odb_archive(copy, target);
    ASSERT_TRUE(result.ok) << result.error;
    const auto view = copy.read();
    EXPECT_EQ(view.sources().fingerprint(), source.fingerprint());
    const auto& dirs = view.sources().directories();
    EXPECT_NE(std::find(dirs.begin(), dirs.end(), "misc/empty"), dirs.end());
    EXPECT_NE(view.by_net("GND"), nullptr);
    EXPECT_THROW(io::write_odb_tgz(source, [](const void*, size_t) { return false; }),
                 std::runtime_error);
}

// I01 F1：目录导入，比对层序、特征、板框、净铜、钻孔、器件与网络。
TEST(Importer, I01_ImportF1Directory) {
    const auto job = fixture::make_f1();
    make_two_layer_stack(job, "top", "bot");
    write_drill_tools(
        job,
        "TOOLS {\nNUM=1\nTYPE=PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=1000\nDRILL_SIZE=900\n}\n");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.layers, 4u);
    EXPECT_EQ(result.drills, 1u);
    EXPECT_EQ(result.components, 1u);
    EXPECT_EQ(result.unknown_records, 0u);
    EXPECT_TRUE(result.all_parsed());

    auto view = doc.read();
    const auto* steps = view.by_type(edb::EntityType::StepDefinition);
    ASSERT_NE(steps, nullptr);
    ASSERT_EQ(steps->size(), 1u);
    const auto* step = view.find<edb::StepDefinition>(steps->front());
    ASSERT_NE(step, nullptr);
    EXPECT_EQ(step->name, "pcb");
    EXPECT_TRUE(step->profile_complete);
    ASSERT_EQ(step->layer_stack.size(), 3u);
    EXPECT_TRUE(step->thickness_confirmed);
    EXPECT_NEAR(step->thickness_mm, 0.17, 1e-12);
    EXPECT_DOUBLE_EQ(step->layer_stack.front().top_z_mm, 0.0);
    EXPECT_NEAR(step->layer_stack.back().bottom_z_mm, -step->thickness_mm, 1e-12);
    const auto* profiles = view.profiles_of(step->header.id);
    ASSERT_TRUE(profiles);
    ASSERT_EQ(profiles->size(), 1u);
    EXPECT_EQ(view.root_step(), steps->front());

    // 板框 20×10，含 2×2 开窗：净板面积 196 mm²。
    const auto board_area = surface_area(*view.find<edb::Surface>(profiles->front()));
    EXPECT_NEAR(board_area, 196.0, 1e-6);

    // 顶层净铜 4×4 − 2×2 + 1×1 = 13 mm²。
    const auto* top = find_surface(view, "top");
    ASSERT_NE(top, nullptr);
    EXPECT_NEAR(surface_area(*top), 13.0, 1e-6);
    EXPECT_EQ(top->outline->islands().front().holes.size(), 1u);
    EXPECT_EQ(top->outline->islands().size(), 2u);

    // G02 命中：孔内空白、铜岛、外边界两侧。
    EXPECT_FALSE(material_at(*top, edb::Point{7875000, 2500000}));  // (15.75, 5)
    EXPECT_TRUE(material_at(*top, edb::Point{7700000, 2500000}));   // (15.4, 5)
    EXPECT_TRUE(material_at(*top, edb::Point{7500000, 2500000}));   // (15, 5)
    EXPECT_FALSE(material_at(*top, edb::Point{6250000, 2500000}));  // (12.5, 5)
    EXPECT_FALSE(material_at(*top, edb::Point{9500000, 2500000}));  // (19, 5)
    const auto candidates = view.query_bbox(edb::Box{7000000, 2000000, 8000000, 3000000});
    bool found_surface = false;
    for (const auto& ref : candidates)
        if (ref.type == edb::EntityType::Surface && ref.id == top->header.id)
            found_surface = true;
    EXPECT_TRUE(found_surface);

    // 线、弧、flash。
    ASSERT_NE(view.by_layer("top"), nullptr);
    size_t lines = 0, arcs = 0, flashes = 0;
    for (const auto& ref : *view.by_layer("top")) {
        if (ref.type == edb::EntityType::LineStroke)
            ++lines;
        if (ref.type == edb::EntityType::ArcStroke) {
            ++arcs;
            EXPECT_TRUE(view.find<edb::ArcStroke>(ref.id)->arc.clockwise);
        }
        if (ref.type == edb::EntityType::Flash)
            ++flashes;
    }
    EXPECT_EQ(lines, 1u);
    EXPECT_EQ(arcs, 1u);
    EXPECT_EQ(flashes, 1u);

    // 钻孔：通孔、1 mm、跨度 top→bot。
    const auto* drills = view.by_type(edb::EntityType::Drill);
    ASSERT_NE(drills, nullptr);
    ASSERT_EQ(drills->size(), 1u);
    const auto* drill = view.find<edb::Drill>(drills->front());
    ASSERT_NE(drill, nullptr);
    EXPECT_EQ(drill->kind, edb::DrillKind::Through);
    EXPECT_DOUBLE_EQ(drill->diameter_mm, 1.0);
    EXPECT_EQ(drill->start_layer, "top");
    EXPECT_EQ(drill->end_layer, "bot");
    EXPECT_TRUE(drill->span_confirmed);
    EXPECT_DOUBLE_EQ(drill->z_max_mm, 0.0);
    EXPECT_NEAR(drill->z_min_mm, -step->thickness_mm, 1e-12);
    EXPECT_EQ(drill->plating, edb::Plating::Plated);
    EXPECT_NEAR(drill->drill_diameter_mm, 0.9, 1e-12);

    // 器件与 PRP。
    const auto* components = view.by_type(edb::EntityType::Component);
    ASSERT_NE(components, nullptr);
    ASSERT_EQ(components->size(), 1u);
    const auto* component = view.find<edb::Component>(components->front());
    ASSERT_NE(component, nullptr);
    EXPECT_EQ(component->refdes, "R1");
    EXPECT_EQ(component->part_name, "PART1");
    EXPECT_EQ(component->part_number, "PN-1");
    EXPECT_EQ(component->footprint_name, "SOT23");
    EXPECT_EQ(component->location, (edb::Point{5000000, 2500000}));

    // 网络意图（cadnet）。
    const auto* nets = view.by_type(edb::EntityType::NetIntent);
    ASSERT_NE(nets, nullptr);
    EXPECT_GE(nets->size(), 2u);
    EXPECT_NE(view.by_net("GND"), nullptr);
    EXPECT_NE(view.by_net("VCC"), nullptr);

    // 来源账本：指纹、origin、文件证据。
    EXPECT_FALSE(view.sources().fingerprint().empty());
    EXPECT_EQ(view.sources().failed_count(), 0u);
    EXPECT_FALSE(view.sources().files().empty());
    EXPECT_EQ(view.manifest().product_model_name, "F1");
}

TEST(Importer, RoutLayerPreservesSupportedFeaturesAndMetadata) {
    const auto job = fixture::make_f1("rout-layer");
    fixture::write_file(
        job / "matrix" / "matrix",
        fixture::f1_matrix() +
            "LAYER {\nNAME=rout\nROW=4\nCONTEXT=BOARD\nTYPE=ROUT\n"
            "POLARITY=NEGATIVE\n}\n");
    fixture::write_file(
        job / "steps" / "pcb" / "layers" / "rout" / "features",
        "UNITS=MM\n$1 r1000\n"
        "L 1 1 5 1 1 N 0;\n"
        "A 6 2 8 2 7 3 1 N 0 Y;\n"
        "P 10 3 1 N 0 2;\n"
        "S P 0;\n"
        "OB 12 2 I\nOS 16 2\nOS 16 6\nOS 12 6\nOS 12 2\nOE\nSE\n");

    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.unknown_records, 0u);
    EXPECT_TRUE(result.all_parsed());

    const auto view = doc.read();
    const auto* layers = view.by_type(edb::EntityType::LayerDefinition);
    ASSERT_NE(layers, nullptr);
    const edb::LayerDefinition* rout = nullptr;
    for (const auto id : *layers) {
        const auto* layer = view.find<edb::LayerDefinition>(id);
        if (layer && layer->name == "rout")
            rout = layer;
    }
    ASSERT_NE(rout, nullptr);
    EXPECT_TRUE(rout->header.id.valid());
    EXPECT_EQ(rout->matrix_type, edb::LayerType::Rout);
    EXPECT_EQ(rout->matrix_context, edb::LayerContext::Board);
    EXPECT_EQ(rout->polarity, edb::Polarity::Negative);
    EXPECT_EQ(rout->row, 4);

    const auto* refs = view.by_layer("rout");
    ASSERT_NE(refs, nullptr);
    ASSERT_EQ(refs->size(), 4u);
    size_t lines = 0, arcs = 0, flashes = 0, surfaces = 0;
    for (size_t index = 0; index < refs->size(); ++index) {
        const auto& ref = (*refs)[index];
        switch (ref.type) {
        case edb::EntityType::LineStroke: {
            ++lines;
            const auto* line = view.find<edb::LineStroke>(ref.id);
            ASSERT_NE(line, nullptr);
            EXPECT_EQ(line->header.layer, "rout");
            EXPECT_EQ(line->header.layer_id, rout->header.id);
            EXPECT_EQ(line->header.definition_id, view.root_step());
            EXPECT_EQ(line->header.draw_order, static_cast<edb::DrawOrder>(index));
            EXPECT_EQ(line->header.polarity, edb::Polarity::Negative);
            EXPECT_EQ(line->header.source.category, edb::RecordCategory::Features);
            EXPECT_EQ(line->header.source.file,
                      "steps/pcb/layers/rout/features");
            EXPECT_EQ(line->seg.p1(), (edb::Point{500000, 500000}));
            EXPECT_EQ(line->seg.p2(), (edb::Point{2500000, 500000}));
            const auto* symbol = view.find<edb::SymbolDefinition>(line->symbol_id);
            ASSERT_NE(symbol, nullptr);
            EXPECT_EQ(symbol->shape, edb::SymbolDefinition::Shape::Circle);
            EXPECT_NEAR(symbol->width_mm, 1.0, 1e-12);
            break;
        }
        case edb::EntityType::ArcStroke: {
            ++arcs;
            const auto* arc = view.find<edb::ArcStroke>(ref.id);
            ASSERT_NE(arc, nullptr);
            EXPECT_EQ(arc->header.layer, "rout");
            EXPECT_EQ(arc->header.layer_id, rout->header.id);
            EXPECT_EQ(arc->header.polarity, edb::Polarity::Negative);
            EXPECT_EQ(arc->arc.start, (edb::Point{3000000, 1000000}));
            EXPECT_EQ(arc->arc.end, (edb::Point{4000000, 1000000}));
            EXPECT_EQ(arc->arc.center, (edb::Point{3500000, 1500000}));
            EXPECT_TRUE(arc->arc.clockwise);
            EXPECT_TRUE(arc->symbol_id.valid());
            break;
        }
        case edb::EntityType::Flash: {
            ++flashes;
            const auto* flash = view.find<edb::Flash>(ref.id);
            ASSERT_NE(flash, nullptr);
            EXPECT_EQ(flash->header.layer, "rout");
            EXPECT_EQ(flash->header.layer_id, rout->header.id);
            EXPECT_EQ(flash->header.polarity, edb::Polarity::Negative);
            EXPECT_EQ(flash->location, (edb::Point{5000000, 1500000}));
            EXPECT_EQ(flash->symbol_name, "r1000");
            EXPECT_FALSE(flash->mirror);
            EXPECT_DOUBLE_EQ(flash->scale, 1.0);
            EXPECT_NEAR(flash->rotation_deg, 180.0, 1e-12);
            EXPECT_TRUE(flash->symbol_id.valid());
            break;
        }
        case edb::EntityType::Surface: {
            ++surfaces;
            const auto* surface = view.find<edb::Surface>(ref.id);
            ASSERT_NE(surface, nullptr);
            EXPECT_EQ(surface->header.layer, "rout");
            EXPECT_EQ(surface->header.layer_id, rout->header.id);
            EXPECT_EQ(surface->header.polarity, edb::Polarity::Positive);
            EXPECT_NEAR(surface_area(*surface), 16.0, 1e-6);
            break;
        }
        default:
            ADD_FAILURE() << "unexpected ROUT entity type";
            break;
        }
    }
    EXPECT_EQ(lines, 1u);
    EXPECT_EQ(arcs, 1u);
    EXPECT_EQ(flashes, 1u);
    EXPECT_EQ(surfaces, 1u);
}

TEST(Importer, DrillSpanUsesCompleteStackAndAcceptsReverseEndpoints) {
    struct Case {
        const char* name;
        const char* start;
        const char* end;
        edb::DrillKind kind;
        double z_min;
        double z_max;
    };
    const Case cases[] = {
        {"span-through", "top", "bottom", edb::DrillKind::Through, -0.74, 0.0},
        {"span-blind", "top", "inner_1", edb::DrillKind::Blind, -0.17, 0.0},
        {"span-buried", "inner_1", "inner_2", edb::DrillKind::Buried, -0.405, -0.135},
        {"span-reverse", "inner_2", "inner_1", edb::DrillKind::Buried, -0.405, -0.135},
        {"span-through-reverse", "bottom", "top", edb::DrillKind::Through, -0.74, 0.0},
    };
    for (const auto& test : cases) {
        SCOPED_TRACE(test.name);
        const auto job = make_complete_stack(test.name, test.start, test.end);
        edb::PcbDocument doc;
        const auto result = io::import_odb_directory(doc, job);
        ASSERT_TRUE(result.ok) << result.error;
        const auto view = doc.read();
        const auto* step = view.find<edb::StepDefinition>(view.root_step());
        ASSERT_NE(step, nullptr);
        EXPECT_TRUE(step->thickness_confirmed);
        EXPECT_TRUE(step->machining_complete);
        EXPECT_NEAR(step->thickness_mm, 0.74, 1e-12);
        ASSERT_EQ(step->layer_stack.size(), 7u);
        for (size_t i = 0; i < step->layer_stack.size(); ++i) {
            const auto& slice = step->layer_stack[i];
            EXPECT_TRUE(slice.thickness_confirmed) << slice.layer_name;
            if (i == 0)
                EXPECT_DOUBLE_EQ(slice.top_z_mm, 0.0);
            else
                EXPECT_NEAR(slice.top_z_mm, step->layer_stack[i - 1].bottom_z_mm, 1e-12);
            EXPECT_NEAR(slice.bottom_z_mm, slice.top_z_mm - slice.thickness_mm, 1e-12);
        }
        EXPECT_NEAR(step->layer_stack.back().bottom_z_mm, -0.74, 1e-12);

        const auto* drills = view.drills_of(step->header.id);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->kind, test.kind);
        EXPECT_EQ(drill->start_layer, test.start);
        EXPECT_EQ(drill->end_layer, test.end);
        EXPECT_TRUE(drill->span_confirmed);
        EXPECT_NEAR(drill->z_min_mm, test.z_min, 1e-12);
        EXPECT_NEAR(drill->z_max_mm, test.z_max, 1e-12);
    }
}

TEST(Importer, CompactLayerAttributesStillConfirmDrillSpans) {
    struct Layer {
        const char* name;
        bool dielectric;
        double thickness;
    };
    const Layer layers[] = {
        {"top", false, 35.0},
        {"dielectric_1", true, 0.1},
        {"inner_1", false, 35.0},
        {"dielectric_2", true, 0.2},
        {"inner_2", false, 35.0},
        {"dielectric_3", true, 0.3},
        {"bottom", false, 35.0},
    };
    struct Case {
        const char* name;
        const char* start;
        const char* end;
        edb::DrillKind kind;
        double z_min;
        double z_max;
    };
    const Case cases[] = {
        {"compact-span-blind", "top", "inner_1", edb::DrillKind::Blind,
         -0.17, 0.0},
        {"compact-span-buried", "inner_1", "inner_2",
         edb::DrillKind::Buried, -0.405, -0.135},
    };

    for (const auto& test : cases) {
        SCOPED_TRACE(test.name);
        const auto job = make_complete_stack(test.name, test.start, test.end);
        for (const auto& layer : layers) {
            fixture::write_file(
                job / "steps" / "pcb" / "layers" / layer.name / "attrlist",
                compact_stack_attrlist(layer.dielectric, layer.thickness));
        }

        edb::PcbDocument doc;
        const auto result = io::import_odb_directory(doc, job);
        ASSERT_TRUE(result.ok) << result.error;
        const auto view = doc.read();
        const auto* step = view.find<edb::StepDefinition>(view.root_step());
        ASSERT_NE(step, nullptr);
        EXPECT_TRUE(step->thickness_confirmed);
        EXPECT_TRUE(step->machining_complete);
        EXPECT_NEAR(step->thickness_mm, 0.74, 1e-12);
        ASSERT_EQ(step->layer_stack.size(), 7u);
        for (const auto& slice : step->layer_stack)
            EXPECT_TRUE(slice.thickness_confirmed) << slice.layer_name;

        const auto* drills = view.drills_of(step->header.id);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->kind, test.kind);
        EXPECT_TRUE(drill->span_confirmed);
        EXPECT_NEAR(drill->z_min_mm, test.z_min, 1e-12);
        EXPECT_NEAR(drill->z_max_mm, test.z_max, 1e-12);
    }
}

TEST(Importer, MissingRelevantLayerThicknessStillLeavesSpanUnknown) {
    struct Case {
        const char* name;
        const char* missing_layer;
        bool missing_dielectric;
        double irrelevant_thickness;
        const char* start;
        const char* end;
    };
    const Case cases[] = {
        {"compact-missing-copper-thickness", "top", true, 0.0, "top",
         "bottom"},
        {"compact-missing-dielectric-thickness", "dielectric_1", false, 0.0,
         "top", "inner_1"},
    };

    for (const auto& test : cases) {
        SCOPED_TRACE(test.name);
        const auto job = make_complete_stack(test.name, test.start, test.end);
        fixture::write_file(
            job / "steps" / "pcb" / "layers" / test.missing_layer / "attrlist",
            compact_stack_attrlist(test.missing_dielectric,
                                   test.irrelevant_thickness));

        edb::PcbDocument doc;
        const auto result = io::import_odb_directory(doc, job);
        ASSERT_TRUE(result.ok) << result.error;
        const auto view = doc.read();
        const auto* step = view.find<edb::StepDefinition>(view.root_step());
        ASSERT_NE(step, nullptr);
        EXPECT_FALSE(step->thickness_confirmed);
        EXPECT_FALSE(step->machining_complete);
        const auto* drills = view.drills_of(step->header.id);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->kind, edb::DrillKind::Unknown);
        EXPECT_FALSE(drill->span_confirmed);
        EXPECT_DOUBLE_EQ(drill->z_min_mm, 0.0);
        EXPECT_DOUBLE_EQ(drill->z_max_mm, 0.0);
    }
}

TEST(Importer, MissingStackThicknessDoesNotGuessDrillSpan) {
    const auto job =
        make_complete_stack("span-missing-thickness", "inner_1", "inner_2", "dielectric_2");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    const auto view = doc.read();
    const auto* step = view.find<edb::StepDefinition>(view.root_step());
    ASSERT_NE(step, nullptr);
    EXPECT_FALSE(step->thickness_confirmed);
    EXPECT_DOUBLE_EQ(step->thickness_mm, 0.0);
    ASSERT_EQ(step->layer_stack.size(), 7u);
    bool found_missing = false;
    for (const auto& slice : step->layer_stack) {
        if (slice.layer_name == "dielectric_2") {
            found_missing = true;
            EXPECT_FALSE(slice.thickness_confirmed);
            EXPECT_DOUBLE_EQ(slice.thickness_mm, 0.0);
        }
        EXPECT_DOUBLE_EQ(slice.top_z_mm, 0.0);
        EXPECT_DOUBLE_EQ(slice.bottom_z_mm, 0.0);
    }
    EXPECT_TRUE(found_missing);

    const auto* drills = view.drills_of(step->header.id);
    ASSERT_NE(drills, nullptr);
    ASSERT_EQ(drills->size(), 1u);
    const auto* drill = view.find<edb::Drill>(drills->front());
    ASSERT_NE(drill, nullptr);
    EXPECT_EQ(drill->kind, edb::DrillKind::Unknown);
    EXPECT_FALSE(drill->span_confirmed);
    EXPECT_DOUBLE_EQ(drill->z_min_mm, 0.0);
    EXPECT_DOUBLE_EQ(drill->z_max_mm, 0.0);
    EXPECT_FALSE(step->machining_complete);
    EXPECT_TRUE(
        std::find(step->incomplete_layers.begin(), step->incomplete_layers.end(), "drill") !=
        step->incomplete_layers.end());
}

TEST(Importer, InvalidDrillSymbolsMarkMachiningIncomplete) {
    struct Case {
        const char* name;
        const char* features;
    };
    const Case cases[] = {
        {"missing-pad-symbol",
         "UNITS=MM\n$1 r500\nP 2 2 9 P 0 0;\n"},
        {"missing-slot-symbol",
         "UNITS=MM\n$1 r500\nL 2 2 4 2 9 P 0 0;\n"},
    };
    for (const auto& test : cases) {
        SCOPED_TRACE(test.name);
        const auto job = make_complete_stack(test.name, "top", "bottom");
        fixture::write_file(
            job / "steps" / "pcb" / "layers" / "drill" / "features",
            test.features);

        edb::PcbDocument doc;
        const auto result = io::import_odb_directory(doc, job);
        ASSERT_TRUE(result.ok) << result.error;
        EXPECT_GE(result.unknown_records, 1u);
        const auto view = doc.read();
        const auto* step = view.find<edb::StepDefinition>(view.root_step());
        ASSERT_NE(step, nullptr);
        EXPECT_FALSE(step->machining_complete);
        EXPECT_NE(std::find(step->incomplete_layers.begin(),
                            step->incomplete_layers.end(), "drill"),
                  step->incomplete_layers.end());
        const auto* drills = view.drills_of(step->header.id);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->kind, edb::DrillKind::Unknown);
        EXPECT_DOUBLE_EQ(drill->diameter_mm, 0.0);
        EXPECT_DOUBLE_EQ(drill->slot_width_mm, 0.0);
    }
}

TEST(Importer, DrillSlotKeepsSlotKindWithConfirmedFiniteDepth) {
    const auto job = make_complete_stack("slot-finite-depth", "inner_1", "inner_2");
    fixture::write_file(job / "steps" / "pcb" / "layers" / "drill" / "features",
                        "UNITS=MM\n$1 r500\nL 2 2 4 2 1 P 0 0;\n");
    write_drill_tools(
        job,
        "TOOLS {\nNUM=1\nTYPE=PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=500\nDRILL_SIZE=500\n}\n");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    const auto view = doc.read();
    const auto* step = view.find<edb::StepDefinition>(view.root_step());
    ASSERT_NE(step, nullptr);
    ASSERT_NE(view.drills_of(step->header.id), nullptr);
    ASSERT_EQ(view.drills_of(step->header.id)->size(), 1u);
    const auto* drill = view.find<edb::Drill>(view.drills_of(step->header.id)->front());
    ASSERT_NE(drill, nullptr);
    EXPECT_EQ(drill->kind, edb::DrillKind::Slot);
    EXPECT_TRUE(drill->span_confirmed);
    EXPECT_NEAR(drill->z_min_mm, -0.405, 1e-12);
    EXPECT_NEAR(drill->z_max_mm, -0.135, 1e-12);
    EXPECT_NEAR(drill->slot_width_mm, 0.5, 1e-12);
    EXPECT_NEAR(drill->slot_height_mm, 2.5, 1e-12);
    EXPECT_EQ(drill->plating, edb::Plating::Plated);
    EXPECT_NEAR(drill->drill_diameter_mm, 0.5, 1e-12);
}

TEST(Importer, LayerThicknessSourceAndFingerprintStayStableAcrossArchive) {
    const auto job =
        make_complete_stack("stable-thickness-source", "inner_1", "inner_2");
    const auto archive = job.parent_path() / "stable-thickness-source.tgz";
    make_tgz(job, archive);

    edb::PcbDocument directory_document;
    ASSERT_TRUE(io::import_odb_directory(directory_document, job).ok);
    edb::PcbDocument archive_document;
    ASSERT_TRUE(io::import_odb_archive(archive_document, archive).ok);

    const auto directory_view = directory_document.read();
    const auto archive_view = archive_document.read();
    const auto* directory_step =
        directory_view.find<edb::StepDefinition>(directory_view.root_step());
    const auto* archive_step =
        archive_view.find<edb::StepDefinition>(archive_view.root_step());
    ASSERT_NE(directory_step, nullptr);
    ASSERT_NE(archive_step, nullptr);
    EXPECT_EQ(archive_step->thickness_source, directory_step->thickness_source);
    EXPECT_FALSE(directory_step->thickness_source.empty());
    EXPECT_EQ(directory_step->thickness_source.find(
                  job.filename().generic_string()),
              std::string::npos);
    EXPECT_EQ(directory_document.content_fingerprint(),
              archive_document.content_fingerprint());
}

TEST(Importer, DrillToolFallbackAndAmbiguityRemainConservative) {
    const auto import_job = [](const std::string& name, const std::string& tools) {
        const auto job = make_complete_stack(name, "top", "bottom");
        write_drill_tools(job, tools);
        auto document = std::make_unique<edb::PcbDocument>();
        const auto result = io::import_odb_directory(*document, job);
        return std::make_tuple(std::move(document), result);
    };

    const auto fallback = import_job(
        "tool-fallback",
        "TOOLS {\nNUM=1\nTYPE=PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=0\nDRILL_SIZE=1000\n}\n");
    ASSERT_TRUE(std::get<1>(fallback).ok) << std::get<1>(fallback).error;
    {
        const auto view = std::get<0>(fallback)->read();
        const auto* drills = view.by_type(edb::EntityType::Drill);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->plating, edb::Plating::Plated);
        EXPECT_NEAR(drill->drill_diameter_mm, 1.0, 1e-12);
    }
    bool tools_categorized = false;
    for (const auto& item : std::get<1>(fallback).items) {
        if (fs::path(item.file).filename() == "tools") {
            tools_categorized = true;
            EXPECT_EQ(item.category, edb::RecordCategory::Tools);
        }
    }
    EXPECT_TRUE(tools_categorized);

    const auto plating_conflict = import_job(
        "tool-plating-conflict",
        "TOOLS {\nNUM=1\nTYPE=PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=1000\nDRILL_SIZE=900\n}\n"
        "TOOLS {\nNUM=2\nTYPE=NON_PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=1000\nDRILL_SIZE=900\n}\n");
    ASSERT_TRUE(std::get<1>(plating_conflict).ok)
        << std::get<1>(plating_conflict).error;
    {
        const auto view = std::get<0>(plating_conflict)->read();
        const auto* drills = view.by_type(edb::EntityType::Drill);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->plating, edb::Plating::Unknown);
        EXPECT_NEAR(drill->drill_diameter_mm, 0.9, 1e-12);
    }

    const auto cutter_conflict = import_job(
        "tool-cutter-conflict",
        "TOOLS {\nNUM=1\nTYPE=PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=1000\nDRILL_SIZE=900\n}\n"
        "TOOLS {\nNUM=2\nTYPE=PLATED\nTYPE2=STANDARD\nMIN_TOL=0\nMAX_TOL=0\n"
        "BIT=\nFINISH_SIZE=1000\nDRILL_SIZE=1100\n}\n");
    ASSERT_TRUE(std::get<1>(cutter_conflict).ok)
        << std::get<1>(cutter_conflict).error;
    {
        const auto view = std::get<0>(cutter_conflict)->read();
        const auto* drills = view.by_type(edb::EntityType::Drill);
        ASSERT_NE(drills, nullptr);
        ASSERT_EQ(drills->size(), 1u);
        const auto* drill = view.find<edb::Drill>(drills->front());
        ASSERT_NE(drill, nullptr);
        EXPECT_EQ(drill->plating, edb::Plating::Plated);
        EXPECT_DOUBLE_EQ(drill->drill_diameter_mm, 0.0);
    }
}

TEST(Importer, LayerStackFieldsAffectStepContentHash) {
    const auto job = make_complete_stack("layer-stack-content", "top", "bottom");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    const auto view = doc.read();
    const auto* step = view.find<edb::StepDefinition>(view.root_step());
    ASSERT_NE(step, nullptr);
    ASSERT_FALSE(step->layer_stack.empty());
    const auto baseline = edb::content_hash(edb::EntityPayload{*step});

    auto changed = *step;
    changed.layer_stack.front().layer_name += "-changed";
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
    changed = *step;
    changed.layer_stack.front().layer_type = edb::LayerType::PowerGround;
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
    changed = *step;
    changed.layer_stack.front().row += 10;
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
    changed = *step;
    changed.layer_stack.front().thickness_mm += 0.001;
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
    changed = *step;
    changed.layer_stack.front().top_z_mm -= 0.001;
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
    changed = *step;
    changed.layer_stack.front().bottom_z_mm -= 0.001;
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
    changed = *step;
    changed.layer_stack.front().thickness_confirmed = false;
    EXPECT_NE(edb::content_hash(edb::EntityPayload{changed}), baseline);
}

// I01 F2：STEP-REPEAT 四单元；单实例 +1 mm 命中 x=3/34/63/93，撤销/重做跟随。
TEST(Importer, StandardSymbolsPreserveArcsAndRejectImpossibleDimensions) {
    const auto root = fixture::make_f1("standard_symbols");
    fixture::write_file(root / "steps" / "pcb" / "layers" / "top" / "features",
        "UNITS=MM\n$1 oval500x1500\n$2 rect2000x1000xr250x12\n$3 ths1600x800x0x4x200\n"
        "$4 rect1000x500xr400\n$5 ths1000x1200x0x4x100\n$6 r0\n"
        "$7 rect4000x3000xc500\n$8 r0.0001\n"
        "P 1 1 1 P 0 0;\nP 2 2 2 P 0 0;\nP 3 3 3 P 0 0;\n"
        "P 4 4 4 P 0 0;\nP 5 5 5 P 0 0;\nP 6 6 6 P 0 0;\n"
        "P 7 7 7 P 0 0;\nP 8 8 8 P 0 0;\n");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto view = doc.read();
    const auto* refs = view.by_layer("top");
    ASSERT_NE(refs, nullptr);
    ASSERT_EQ(refs->size(), 8u);
    for (const auto& ref : *refs) {
        const auto* flash = view.find<edb::Flash>(ref.id);
        ASSERT_NE(flash, nullptr);
        const auto* symbol = view.find<edb::SymbolDefinition>(flash->symbol_id);
        ASSERT_NE(symbol, nullptr);
        const auto ordinal = flash->header.draw_order;
        if (ordinal == 3 || ordinal == 4) {
            EXPECT_FALSE(symbol->decode_ok);
            EXPECT_FALSE(symbol->diagnostic.empty());
            continue;
        }
        ASSERT_TRUE(symbol->decode_ok) << symbol->name;
        if (ordinal == 5 || ordinal == 7) {
            EXPECT_TRUE(symbol->zero_aperture());
            continue;
        }
        ASSERT_EQ(symbol->exposures.size(), 1u);
        const auto& outline = symbol->exposures.front().outline;
        ASSERT_TRUE(outline);
        ASSERT_EQ(outline->islands().size(), ordinal == 2 ? 4u : 1u);
        if (ordinal == 0)
            EXPECT_EQ(outline->bbox(), edb::Box(-125000, -375000, 125000, 375000));
        if (ordinal == 6)
            EXPECT_EQ(outline->bbox(), edb::Box(-1000000, -750000, 1000000, 750000));
        const auto& ring = outline->islands().front().outer;
        const auto arcs = std::count_if(ring.begin(), ring.end(), [](const auto& part) {
            return std::holds_alternative<edb::Arc>(part);
        });
        if (ordinal == 6) {
            EXPECT_EQ(arcs, 0);
            EXPECT_EQ(ring.size(), 8u);
        } else {
            EXPECT_EQ(arcs, ordinal == 0 ? 4 : 2);
        }
    }
}

TEST(Importer, DegenerateDocumentSurfaceDoesNotAbortJob) {
    const auto root = fixture::make_f1("degenerate_surface");
    fixture::write_file(root / "steps" / "pcb" / "layers" / "top" / "features",
        "UNITS=MM\n"
        "S P 0;ID=1\nOB 10 10 I\nOS 10 10\nOE\nSE\n"
        "S P 0;ID=2\nOB 0 0 I\nOS 10 0\nOS 10 10\nOS 0 10\nOS 0 0\nOE\nSE\n");

    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto view = doc.read();
    const auto* refs = view.by_layer("top");
    ASSERT_NE(refs, nullptr);
    const auto surfaces = std::count_if(refs->begin(), refs->end(), [](const edb::EntityRef& ref) {
        return ref.type == edb::EntityType::Surface;
    });
    EXPECT_EQ(surfaces, 1);
}

TEST(Importer, PadArbitraryOrientationIsPreserved) {
    const auto root = fixture::make_f1("pad_arbitrary_orientation");
    fixture::write_file(root / "steps" / "pcb" / "layers" / "top" / "features",
        "UNITS=MM\n$1 rect400x200\n"
        "P 10 10 1 P 0 8 180;\n"
        "P 12 10 1 P 0 9 -90;\n");
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, root);
    ASSERT_TRUE(result.ok) << result.error;

    const auto view = doc.read();
    const auto* refs = view.by_layer("top");
    ASSERT_NE(refs, nullptr);
    const edb::Flash* rotated = nullptr;
    const edb::Flash* mirrored = nullptr;
    for (const auto& ref : *refs) {
        const auto* flash = view.find<edb::Flash>(ref.id);
        if (!flash)
            continue;
        if (flash->location == edb::Point(edb::round_mm_to_coord(10), edb::round_mm_to_coord(10)))
            rotated = flash;
        if (flash->location == edb::Point(edb::round_mm_to_coord(12), edb::round_mm_to_coord(10)))
            mirrored = flash;
    }
    ASSERT_NE(rotated, nullptr);
    ASSERT_NE(mirrored, nullptr);
    EXPECT_DOUBLE_EQ(rotated->rotation_deg, 180.0);
    EXPECT_FALSE(rotated->mirror);
    EXPECT_DOUBLE_EQ(mirrored->rotation_deg, -90.0);
    EXPECT_TRUE(mirrored->mirror);
}

TEST(Importer, CustomStrokeApertureAndDocumentLayer) {
    const auto root = fixture::make_f1("custom_stroke_aperture");
    auto matrix = fixture::f1_matrix();
    matrix += "LAYER {\nNAME=drill.doc\nROW=20\nCONTEXT=MISC\nTYPE=DOCUMENT\n"
              "POLARITY=POSITIVE\n}\n";
    fixture::write_file(root / "matrix" / "matrix", matrix);
    fixture::write_file(root / "symbols" / "drill_symbol1" / "features",
        "UNITS=MM\nF 2\n$0 r254\n"
        "L 0 -1.016 0 1.016 0 P 0;;ID=1\n"
        "L -1.016 0 1.016 0 0 P 0;;ID=2\n");
    fixture::write_file(root / "steps" / "pcb" / "layers" / "drill.doc" / "features",
        "UNITS=MM\n$1 drill_symbol1\n"
        "P 10 10 1 P 0 8 0;\n"
        "L 0 0 5 0 1 P 0;\n");

    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, root);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_TRUE(result.all_parsed());
    for (const auto& item : result.items)
        EXPECT_NE(item.status, edb::ParseStatus::OkWithUnknown)
            << item.file << ": " << item.diagnostic;

    const auto view = doc.read();
    const auto* refs = view.by_layer("drill.doc");
    ASSERT_NE(refs, nullptr);
    ASSERT_EQ(refs->size(), 2u);
    const edb::Flash* flash = nullptr;
    for (const auto& ref : *refs) {
        if (ref.type == edb::EntityType::Flash)
            flash = view.find<edb::Flash>(ref.id);
    }
    ASSERT_NE(flash, nullptr);
    const auto* symbol = view.find<edb::SymbolDefinition>(flash->symbol_id);
    ASSERT_NE(symbol, nullptr);
    EXPECT_TRUE(symbol->decode_ok) << symbol->diagnostic;
    EXPECT_EQ(symbol->shape, edb::SymbolDefinition::Shape::Outline);
    ASSERT_EQ(symbol->exposures.size(), 1u);
    ASSERT_TRUE(symbol->exposures.front().outline);
    const auto box = symbol->exposures.front().outline->bbox();
    EXPECT_NEAR(edb::coord_to_mm(box.left()), -1.143, 0.002);
    EXPECT_NEAR(edb::coord_to_mm(box.right()), 1.143, 0.002);
    EXPECT_NEAR(edb::coord_to_mm(box.bottom()), -1.143, 0.002);
    EXPECT_NEAR(edb::coord_to_mm(box.top()), 1.143, 0.002);

    const auto* layers = view.by_type(edb::EntityType::LayerDefinition);
    ASSERT_NE(layers, nullptr);
    const edb::LayerDefinition* document_layer = nullptr;
    for (const auto id : *layers) {
        const auto* layer = view.find<edb::LayerDefinition>(id);
        if (layer && layer->name == "drill.doc")
            document_layer = layer;
    }
    ASSERT_NE(document_layer, nullptr);
    EXPECT_EQ(document_layer->matrix_context, edb::LayerContext::Misc);
    EXPECT_EQ(document_layer->matrix_type, edb::LayerType::Document);
}

TEST(Importer, I01_ImportF2PanelAndInstanceEdit) {
    const auto job = fixture::make_f2();
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.instances, 4u);

    auto view = doc.read();
    const auto* steps = view.by_type(edb::EntityType::StepDefinition);
    ASSERT_NE(steps, nullptr);
    ASSERT_EQ(steps->size(), 2u);
    const auto* root = view.find<edb::StepDefinition>(view.root_step());
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->name, "panel");

    const auto* instances = view.instances_of(root->header.id);
    ASSERT_NE(instances, nullptr);
    ASSERT_EQ(instances->size(), 1u);
    const auto* array = view.find<edb::StepInstance>(instances->front());
    ASSERT_NE(array, nullptr);
    EXPECT_EQ(array->nx, 4u);
    EXPECT_EQ(array->ny, 1u);
    EXPECT_DOUBLE_EQ(array->dx_mm, 30.0);
    const auto* pcb = view.find<edb::StepDefinition>(array->step_definition_id);
    ASSERT_NE(pcb, nullptr);
    EXPECT_EQ(pcb->name, "pcb");

    // 焊盘 (3,2)：四个单元世界坐标 x = 3、33、63、93。
    edb::EntityId flash_id;
    for (const auto& ref : *view.by_layer("top"))
        if (ref.type == edb::EntityType::Flash)
            flash_id = ref.id;
    ASSERT_TRUE(flash_id.valid());

    const auto instance_id = instances->front();
    view = {};
    const auto world_x = [&] {
        auto current = doc.read();
        std::vector<edb::Coord> xs;
        const auto* instance = current.find<edb::StepInstance>(instance_id);
        const edb::Point local = current.find<edb::Flash>(flash_id)->location;
        for (int unit = 0; unit < static_cast<int>(instance->nx); ++unit)
            xs.push_back(edb::transform_to_root(current, {{instance->header.id, unit, 0}}, local,
                                                {edb::EntityType::Flash, flash_id}).x());
        return xs;
    };
    const std::vector<edb::Coord> base{1500000, 16500000, 31500000, 46500000};
    EXPECT_TRUE(world_x() == base);

    // 单实例移动第 2 个单元 +1 mm。
    auto instance = *doc.read().find<edb::StepInstance>(instance_id);
    instance.edits.push_back(
        edb::InstanceEdit{flash_id, 1, 0, edb::round_mm_to_coord(1), 0, 0.0, edb::EntityType::Flash});
    ASSERT_TRUE(doc.modify(instance).ok);
    EXPECT_TRUE(world_x() == (std::vector<edb::Coord>{1500000, 17000000, 31500000, 46500000}));

    ASSERT_TRUE(doc.undo().ok);
    EXPECT_TRUE(world_x() == base);
    ASSERT_TRUE(doc.redo().ok);
    EXPECT_TRUE(world_x() == (std::vector<edb::Coord>{1500000, 17000000, 31500000, 46500000}));

    // 其他三个中心不变，命中路径稳定。
    EXPECT_EQ(world_x()[0], 1500000);
    EXPECT_EQ(world_x()[2], 31500000);
    EXPECT_EQ(world_x()[3], 46500000);
}

// F2 嵌套：父级 90° + 镜像的矩阵逐级合成（期望由测试独立计算）。
TEST(Importer, I01_NestedStepTransform) {
    const auto job = fixture::make_f2_nested();
    edb::PcbDocument doc;
    const auto result = io::import_odb_directory(doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    // 展开单元：panel→pcb 四个 + nested→panel 一个。
    EXPECT_EQ(result.instances, 5u);

    auto view = doc.read();
    const auto* root = view.find<edb::StepDefinition>(view.root_step());
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->name, "nested");
    const auto* nested_instances = view.instances_of(root->header.id);
    ASSERT_NE(nested_instances, nullptr);
    ASSERT_EQ(nested_instances->size(), 1u);
    const auto* nested_instance = view.find<edb::StepInstance>((*nested_instances)[0]);
    ASSERT_NE(nested_instance, nullptr);
    EXPECT_DOUBLE_EQ(nested_instance->angle_deg, 90.0);
    EXPECT_TRUE(nested_instance->mirror);

    const auto* panel_instances = view.instances_of(nested_instance->step_definition_id);
    ASSERT_NE(panel_instances, nullptr);
    ASSERT_EQ(panel_instances->size(), 1u);
    const auto* panel_instance = view.find<edb::StepInstance>((*panel_instances)[0]);
    ASSERT_NE(panel_instance, nullptr);
    EXPECT_EQ(panel_instance->nx, 4u);

    edb::EntityId flash_id;
    for (const auto& ref : *view.by_layer("top"))
        if (ref.type == edb::EntityType::Flash)
            flash_id = ref.id;
    ASSERT_TRUE(flash_id.valid());
    const auto local = view.find<edb::Flash>(flash_id)->location;

    // 纸面推导：镜像 x'=-x，再旋转 90° → (-y, -x)。
    for (int unit = 0; unit < 4; ++unit) {
        const auto world = edb::transform_to_root(
            view,
            {{nested_instance->header.id, 0, 0}, {panel_instance->header.id, unit, 0}},
            local, {edb::EntityType::Flash, flash_id});
        EXPECT_EQ(world.x(), edb::round_mm_to_coord(-2));
        EXPECT_EQ(world.y(), edb::round_mm_to_coord(-(3 + 30 * unit)));
    }
}

// F5 真实样本（相邻旧工程 data/ 存在时启用）：目录 + 压缩 features/eda。
TEST(Importer, F5_RealSamplesIfPresent) {
    const auto locate = [](const std::string& relative) {
        std::vector<fs::path> bases{fixture::repo_root(), fs::current_path(),
                                    fs::current_path() / "..", fs::current_path() / "../.."};
        for (const auto& base : bases) {
            const auto candidate = (base / relative).lexically_normal();
            if (fs::is_directory(candidate))
                return candidate;
        }
        return fs::path{};
    };

    const auto sailwind = locate("data/sailwind_nbiot-1");
    const auto rk3368 = locate("data/rk3368_v1_0");
    if (sailwind.empty() && rk3368.empty())
        GTEST_SKIP() << "optional large fixtures are not present";

    size_t sailwind_entities = 0;
    const auto check = [&](const fs::path& job, size_t minimum_entities,
                           double expected_thickness, size_t* entity_count) {
        edb::PcbDocument doc;
        const auto result = io::import_odb_directory(doc, job);
        ASSERT_TRUE(result.ok) << result.error;
        EXPECT_TRUE(result.all_parsed());
        EXPECT_EQ(result.unknown_records, 0u);
        for (const auto& item : result.items)
            EXPECT_NE(item.status, edb::ParseStatus::Failed) << item.file << ": " << item.diagnostic;

        auto view = doc.read();
        EXPECT_EQ(view.sources().unknown_count(), 0u);
        if (entity_count)
            *entity_count = view.store().size();
        EXPECT_GT(view.store().size(), minimum_entities);
        const auto* step = view.find<edb::StepDefinition>(view.root_step());
        ASSERT_NE(step, nullptr);
        EXPECT_EQ(step->name, "pcb");
        EXPECT_GT(step->thickness_mm, 0.1);
        EXPECT_LT(step->thickness_mm, 20.0);
        EXPECT_NEAR(step->thickness_mm, expected_thickness, 1e-12);
        EXPECT_TRUE(step->thickness_confirmed);
        EXPECT_TRUE(step->machining_complete);
        EXPECT_TRUE(step->profile_complete);
        ASSERT_GE(step->layer_stack.size(), 3u);
        EXPECT_DOUBLE_EQ(step->layer_stack.front().top_z_mm, 0.0);
        for (size_t i = 0; i < step->layer_stack.size(); ++i) {
            const auto& slice = step->layer_stack[i];
            EXPECT_TRUE(slice.thickness_confirmed) << slice.layer_name;
            if (i == 0)
                EXPECT_DOUBLE_EQ(slice.top_z_mm, 0.0);
            else
                EXPECT_NEAR(slice.top_z_mm, step->layer_stack[i - 1].bottom_z_mm, 1e-12);
            EXPECT_NEAR(slice.bottom_z_mm, slice.top_z_mm - slice.thickness_mm, 1e-12);
        }
        EXPECT_NEAR(step->layer_stack.back().bottom_z_mm, -step->thickness_mm, 1e-12);
        const auto* step_drills = view.drills_of(step->header.id);
        ASSERT_NE(step_drills, nullptr);
        ASSERT_FALSE(step_drills->empty());
        for (const auto id : *step_drills) {
            const auto* drill = view.find<edb::Drill>(id);
            ASSERT_NE(drill, nullptr);
            EXPECT_TRUE(drill->span_confirmed);
            EXPECT_NEAR(drill->z_max_mm, 0.0, 1e-12);
            EXPECT_NEAR(drill->z_min_mm, -step->thickness_mm, 1e-12);
            if (drill->kind != edb::DrillKind::Slot)
                EXPECT_EQ(drill->kind, edb::DrillKind::Through);
        }
        EXPECT_FALSE(view.sources().fingerprint().empty());
        EXPECT_EQ(view.sources().fingerprint().size(), 64u);
        EXPECT_EQ(view.sources().failed_count(), 0u);
        EXPECT_FALSE(view.sources().files().empty());

        // 真实样本可能是 TOP/BOTTOM，也可能是 Gerber 派生的 _ARTxxx.PHO-；
        // 从 LayerDefinition 中动态选择有特征的铜层，避免依赖厂商命名。
        std::vector<std::string> copper_layers;
        if (const auto* layers = view.by_type(edb::EntityType::LayerDefinition)) {
            for (const auto& id : *layers) {
                const auto* layer = view.find<edb::LayerDefinition>(id);
                if (!layer)
                    continue;
                const bool copper = layer->matrix_type == edb::LayerType::Signal ||
                                    layer->matrix_type == edb::LayerType::Mixed ||
                                    layer->matrix_type == edb::LayerType::PowerGround;
                if (!copper)
                    continue;
                const auto* refs = view.by_layer(layer->name);
                if (refs && !refs->empty())
                    copper_layers.push_back(layer->name);
            }
        }
        ASSERT_GE(copper_layers.size(), 2u);
        for (size_t i = 0; i < 2; ++i) {
            const auto& layer = copper_layers[i];
            const auto* refs = view.by_layer(layer);
            ASSERT_NE(refs, nullptr) << layer;
            EXPECT_GT(refs->size(), 0u) << layer;
            for (const auto& ref : *refs)
                EXPECT_NE(view.store().payload(ref.id, ref.type), nullptr)
                    << layer << " " << ref.id.to_string() << " " << edb::to_string(ref.type);
        }

        // 器件、网络、钻孔、铜面等真实内容。
        const auto count_of = [&](edb::EntityType type) {
            const auto* ids = view.by_type(type);
            return ids ? ids->size() : size_t(0);
        };
        EXPECT_GT(count_of(edb::EntityType::Component), 20u);
        EXPECT_GT(count_of(edb::EntityType::NetIntent), 20u);
        EXPECT_GT(count_of(edb::EntityType::Drill), 20u);
        EXPECT_GT(count_of(edb::EntityType::Surface), 20u);
        EXPECT_GT(count_of(edb::EntityType::Flash), 100u);
        EXPECT_GT(count_of(edb::EntityType::LineStroke), 1000u);

        const auto* nets = view.by_type(edb::EntityType::NetIntent);
        ASSERT_NE(nets, nullptr);
        bool named_net = false;
        size_t net_members = 0;
        for (const auto& id : *nets) {
            const auto* net = view.find<edb::NetIntent>(id);
            if (!net)
                continue;
            if (!net->net_name.empty()) {
                EXPECT_NE(view.by_net(net->net_name), nullptr) << net->net_name;
                named_net = true;
            }
            for (const auto& member : net->members) {
                ++net_members;
                // EDA/网表成员必须携带类型并可唯一解析（同槽跨池）。
                EXPECT_NE(member.object_type, edb::EntityType::Unknown) << net->net_name;
                EXPECT_NE(view.store().payload(member.object_id, member.object_type), nullptr)
                    << net->net_name << " " << member.object_id.to_string();
            }
        }
        EXPECT_TRUE(named_net);
        EXPECT_GT(net_members, 0u);

        // 空间候选：任取一个 flash，其 bbox 查询必须返回该 EntityRef。
        const auto* flashes = view.by_type(edb::EntityType::Flash);
        ASSERT_NE(flashes, nullptr);
        ASSERT_FALSE(flashes->empty());
        const auto flash_id = flashes->front();
        const auto* flash = view.find<edb::Flash>(flash_id);
        ASSERT_NE(flash, nullptr);
        const auto query_box = edb::Box(flash->location, flash->location);
        const auto candidates = view.query_bbox(query_box);
        bool found = false;
        for (const auto& ref : candidates)
            if (ref.type == edb::EntityType::Flash && ref.id == flash_id)
                found = true;
        EXPECT_TRUE(found);

        // 真实数据上的编辑、撤销/重做与保存点。
        const auto old_x = flash->location.x();
        auto edited = *flash;
        edited.location = edb::Point(edited.location.x() + edb::round_mm_to_coord(1.0), edited.location.y());
        view = {};
        const auto commit = doc.modify(edited, "real-data-test");
        ASSERT_TRUE(commit.ok) << commit.error;
        ASSERT_NE(doc.read().find<edb::Flash>(flash_id), nullptr);
        EXPECT_EQ(doc.read().find<edb::Flash>(flash_id)->location.x(), old_x + edb::round_mm_to_coord(1.0));
        EXPECT_TRUE(doc.dirty());
        ASSERT_TRUE(doc.undo().ok);
        EXPECT_EQ(doc.read().find<edb::Flash>(flash_id)->location.x(), old_x);
        ASSERT_TRUE(doc.redo().ok);
        EXPECT_EQ(doc.read().find<edb::Flash>(flash_id)->location.x(), old_x + edb::round_mm_to_coord(1.0));
        doc.establish_baseline();
        EXPECT_FALSE(doc.dirty());
        EXPECT_EQ(doc.history_entries(), 0u);
    };

    if (!sailwind.empty())
        check(sailwind, 10000, 1.56362, &sailwind_entities);
    if (!rk3368.empty())
        check(rk3368, 10000, 0.89916, nullptr);

    // 同一真实样本经 .tgz 归档导入，实体/板厚/根 Step 与目录一致。
    if (!sailwind.empty()) {
        const auto archive_dir = fixture::fixtures_root();
        fs::create_directories(archive_dir);
        const auto archive = archive_dir / "real-sailwind.tgz";
        make_tgz(sailwind, archive);
        edb::PcbDocument archived;
        const auto archived_result = io::import_odb_archive(archived, archive);
        ASSERT_TRUE(archived_result.ok) << archived_result.error;
        auto archived_view = archived.read();
        EXPECT_EQ(archived_view.store().size(), sailwind_entities);
        const auto* step = archived_view.find<edb::StepDefinition>(archived_view.root_step());
        ASSERT_NE(step, nullptr);
        EXPECT_GT(step->thickness_mm, 0.1);
        EXPECT_NE(archived_view.sources().origin().find("real-sailwind.tgz"), std::string::npos);
    }
}

// I02 归档导入与失败/未知诊断。
TEST(Importer, I02_ArchiveFailureAndUnknown) {
    const auto job = fixture::make_f1();
    const auto archive_path = job.parent_path() / "f1.tgz";
    make_tgz(job, archive_path);

    edb::PcbDocument archived;
    const auto archived_result = io::import_odb_archive(archived, archive_path);
    ASSERT_TRUE(archived_result.ok) << archived_result.error;
    EXPECT_EQ(archived_result.layers, 3u);
    EXPECT_NE(archived.read().sources().origin().find("f1.tgz"), std::string::npos);

    // 缺少 matrix：拒绝发布，文档不变。
    const auto empty = fixture::make_temp_root("no-matrix");
    edb::PcbDocument failed;
    const auto failed_result = io::import_odb_directory(failed, empty);
    EXPECT_FALSE(failed_result.ok);
    EXPECT_EQ(failed.read().store().size(), 0u);
    EXPECT_EQ(failed.current_revision(), 1u);

    // 可定位的未知记录：保留来源并标记不完整。
    const auto unknown_job = fixture::make_f1("f1-unknown");
    fixture::write_file(unknown_job / "steps" / "pcb" / "layers" / "top" / "features",
                        fixture::f1_top_features() + "Z 1 2 3\n");
    // OdbDesign 对未知记录采取严格/抛错策略：要么解析成功（未知记录被其忽略），
    // 要么给出带文件/行号/令牌的诊断；两种结果都不得发布半成品。
    edb::PcbDocument unknown;
    const auto unknown_result = io::import_odb_directory(unknown, unknown_job);
    if (unknown_result.ok) {
        EXPECT_EQ(unknown_result.unknown_records, 0u);
        EXPECT_GT(unknown.read().store().size(), 0u);
    } else {
        EXPECT_FALSE(unknown_result.error.empty());
        EXPECT_EQ(unknown.read().store().size(), 0u);
        EXPECT_EQ(unknown.current_revision(), 1u);
    }
}

TEST(Importer, WrappedEasyEdaJobAndArchiveKeepOriginalEvidence) {
    const auto job = fixture::make_f1("easyeda-no-attributes");
    const auto wrapper = job.parent_path();
    const auto top = job / "steps/pcb/layers/top/features";
    const std::string features =
        "UNITS=MM\r\n$0 r254.0\r\nA 2 0 0 2 2 2 0 P 1 Y\r\nL 0 2 0 6 0 P 1\r\nP 4 4 0 P 2 0";
    fixture::write_file(top, features);
    fixture::write_file(job / "steps/pcb/layers/drill/tools",
        "UNITS=MM\nTOOLS {\n NUM=1\n SHAPE=HOLE\n TYPE= PLATED\n FINISH_SIZE=1000\n"
        " DRILL_SIZE=1000\n ORIG_SIZE=-1\n SLOT_LENGTH=0\n FREEZE=NO\n}\n");
    fixture::write_file(job / "steps/pcb/eda/data",
        "HDR Designed by EasyEDA Pro\nUNITS=MM\nLYR top bot drill\nNET CC1\nPKG PAD 0 -1 -1 1 1\n");
    fixture::write_file(job / "steps/pcb/layers/comp_+_top/components", "UNITS=MM\nCMP 0 1 1 0 N C1 CAP\n");
    const auto archive = wrapper.parent_path() / "easyeda-no-attributes.tgz";
    make_tgz(wrapper, archive);
    std::string fingerprint;
    for (const auto& source : {job, wrapper, archive}) {
        edb::PcbDocument doc;
        const auto result = source == archive ? io::import_odb_archive(doc, source)
                                              : io::import_odb_directory(doc, source);
        ASSERT_TRUE(result.ok) << result.error;
        auto view = doc.read();
        ASSERT_NE(view.by_layer("top"), nullptr);
        EXPECT_EQ(view.by_layer("top")->size(), 3u);
        EXPECT_EQ(result.components, 1u);
        EXPECT_EQ(*view.sources().files().at("steps/pcb/layers/top/features").bytes, features);
        if (fingerprint.empty()) fingerprint = view.sources().fingerprint();
        EXPECT_EQ(view.sources().fingerprint(), fingerprint);
    }
    fixture::write_file(top, "UNITS=MM\n$0 r254\nA 1 2 invalid\n");
    edb::PcbDocument failed;
    const auto result = io::import_odb_directory(failed, wrapper);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("steps/pcb/layers/top/features:3"), std::string::npos) << result.error;
    EXPECT_EQ(failed.current_revision(), 1u);
    fixture::write_file(wrapper / "other/matrix/matrix", fixture::f1_matrix());
    fixture::write_file(wrapper / "other/steps/pcb/stephdr", fixture::stephdr_plain());
    EXPECT_NE(io::import_odb_directory(failed, wrapper).error.find("Multiple"), std::string::npos);
}

TEST(Importer, CompressedFeaturesFromDirectoryAndArchive) {
    const auto job = fixture::make_f1("compressed-features");
    const auto top = job / "steps/pcb/layers/top/features";
    const auto compressed = fs::path(top.string() + ".Z");
    const auto text = fixture::f1_top_features();
    {
        std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
        ASSERT_EQ(archive_write_set_format_raw(writer.get()), ARCHIVE_OK);
        ASSERT_EQ(archive_write_add_filter_compress(writer.get()), ARCHIVE_OK);
        ASSERT_EQ(archive_write_open_filename(writer.get(), compressed.string().c_str()), ARCHIVE_OK);
        std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
        archive_entry_set_pathname(entry.get(), "features");
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_size(entry.get(), text.size());
        ASSERT_EQ(archive_write_header(writer.get(), entry.get()), ARCHIVE_OK);
        ASSERT_EQ(archive_write_data(writer.get(), text.data(), text.size()), text.size());
        ASSERT_EQ(archive_write_close(writer.get()), ARCHIVE_OK);
    }
    ASSERT_TRUE(fs::remove(top));
    const auto bundle = job.parent_path() / "compressed-features.tgz";
    make_tgz(job, bundle);

    for (const auto& source : {job, bundle}) {
        edb::PcbDocument document;
        const auto imported = source == job ? io::import_odb_directory(document, source)
                                            : io::import_odb_archive(document, source);
        ASSERT_TRUE(imported.ok) << imported.error;
        const auto view = document.read();
        const auto& files = view.sources().files();
        const std::string relative = "steps/pcb/layers/top/features.Z";
        ASSERT_EQ(files.count(relative), 1u);
        EXPECT_EQ(*files.at(relative).text, text);
        EXPECT_NE(*files.at(relative).bytes, text);
        ASSERT_NE(find_surface(view, "top"), nullptr);
        EXPECT_EQ(find_surface(view, "top")->header.source.file, relative);
        EXPECT_FALSE(fs::exists(top));
    }
}

#include "app/dfm/files.hpp"
#include "app/session/display_unit.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cmath>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace {
using namespace easydrc;
using namespace easydrc::app;
using namespace easydrc::db;
using namespace easydrc::dfm;

QByteArray read(const QString &path) {
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

Polygon polygonWithHole() {
    std::vector<Point> hull{{0, 0}, {2540, 0}, {2540, 2540}, {0, 2540}};
    std::vector<Point> hole{{508, 508}, {508, 2032}, {2032, 2032}, {2032, 508}};
    Polygon polygon;
    polygon.assign_hull(hull.begin(), hull.end());
    polygon.insert_hole(hole.begin(), hole.end());
    return polygon;
}

Record widthRecord(double failurePercent) {
    auto entry = makeEntry(*lookup("R2D-001"), "width");
    entry.layer = "top";
    entry.bands = {1000, 2000, 3000};
    entry.failurePercent = failurePercent;

    Finding finding;
    finding.number = 1;
    finding.key = "width/1";
    finding.value = 127;
    finding.grade = Grade::Red;
    finding.widthKind = WidthKind::Neck;
    finding.areaDbu2 = 64516;
    finding.limitDbu = 1000;
    finding.region.push_back(polygonWithHole());
    finding.a.point = ::db::DPoint(127, 254);
    finding.b.point = ::db::DPoint(127, 2794);

    LayerResult layer;
    layer.step = "pcb";
    layer.layer = "top";
    layer.status = Status::Pass;
    layer.complete = true;
    layer.search = 3000;
    layer.lower = 1000;
    layer.findings.push_back(finding);
    layer.minimum = finding;

    RuleResult rule;
    rule.entry = entry;
    rule.coverage = Coverage::Layer;
    rule.complete = true;
    rule.layers.push_back(layer);

    Record record;
    record.run = 7;
    record.session = 3;
    record.revision = 11;
    record.groupName = "unit";
    record.complete = true;
    record.rules.push_back(rule);
    return record;
}

Record holeRecord() {
    auto entry = makeEntry(*lookup("R2D-012"), "hole");
    Finding finding;
    finding.number = 1;
    finding.key = "hole/1";
    finding.value = 900;
    finding.grade = Grade::Red;
    finding.limitDbu = 1000;
    finding.a.point = ::db::DPoint(1500, 10000);
    finding.b.point = finding.a.point;

    LayerResult layer;
    layer.step = "pcb";
    layer.status = Status::Fail;
    layer.complete = true;
    layer.search = 3000;
    layer.findings.push_back(finding);
    layer.minimum = finding;

    RuleResult rule;
    rule.entry = entry;
    rule.coverage = Coverage::Hole;
    rule.complete = true;
    rule.layers.push_back(layer);

    Record record;
    record.run = 8;
    record.groupName = "holes";
    record.complete = true;
    record.rules.push_back(rule);
    return record;
}
} // namespace

TEST(AppUnits, DisplayFactorsAndRoundedInput) {
    const auto mm = DisplayUnit::fromName("mm");
    const auto mil = DisplayUnit::fromName("mil");
    const auto inch = DisplayUnit::fromName("inch");
    const auto dbu = DisplayUnit::tryFromName("dbu");
    ASSERT_TRUE(dbu.has_value());
    EXPECT_EQ(mm.dbuPerUnit, 10000.0);
    EXPECT_EQ(mil.dbuPerUnit, 254.0);
    EXPECT_EQ(inch.dbuPerUnit, 254000.0);
    EXPECT_EQ(dbu->dbuPerUnit, 1.0);
    ASSERT_TRUE(mm.inputToDbu("0.15").has_value());
    ASSERT_TRUE(mil.inputToDbu("6").has_value());
    ASSERT_TRUE(inch.inputToDbu("0.01").has_value());
    ASSERT_TRUE(dbu->inputToDbu("1500.49").has_value());
    EXPECT_EQ(*mm.inputToDbu("0.15"), 1500.0);
    EXPECT_EQ(*mil.inputToDbu("6"), 1524.0);
    EXPECT_EQ(*inch.inputToDbu("0.01"), 2540.0);
    EXPECT_EQ(*dbu->inputToDbu("1500.49"), 1500.0);
    EXPECT_NEAR(mm.area(1500.0 * 1500.0), 0.0225, 1e-12);
    EXPECT_NEAR(mil.area(64516.0), 1.0, 1e-12);
    EXPECT_NEAR(mm.fromMillimeters(0.0254), 0.0254, 1e-12);
    EXPECT_NEAR(mil.fromMillimeters(0.0254), 1.0, 1e-12);
    EXPECT_NEAR(inch.fromMillimeters(25.4), 1.0, 1e-12);
    EXPECT_DOUBLE_EQ(mm.scaleFromMillimeters(10), 10.0);
    EXPECT_NEAR(mil.scaleFromMillimeters(10), 0.254, 1e-12);
    EXPECT_NEAR(inch.scaleFromMillimeters(10), 254.0, 1e-12);

    const Bands source{1501, 2345, 9999};
    for (int cycle = 0; cycle < 3; ++cycle) {
        for (const auto &unit : {mm, mil, inch}) {
            const auto check = [&](double internalDbu) {
                const auto text =
                    QString::number(unit.length(internalDbu), 'g', QLocale::FloatingPointShortest);
                const auto converted = unit.inputToDbu(text);
                EXPECT_TRUE(converted.has_value()) << text.toStdString();
                return converted.value_or(-1);
            };
            EXPECT_EQ(check(source.red), source.red);
            EXPECT_EQ(check(source.yellow), source.yellow);
            EXPECT_EQ(check(source.green), source.green);
        }
    }
}

TEST(AppUnits, UneditedDisplayTextPreservesOriginalDbuAcrossUnits) {
    const double original = 1501;
    QString displayed;
    for (int cycle = 0; cycle < 3; ++cycle) {
        for (const auto &unit : {DisplayUnit::fromName("mm"), DisplayUnit::fromName("mil"),
                                 DisplayUnit::fromName("inch")}) {
            displayed = unit.lengthText(original);
            const auto saved = unit.editedDbu(displayed, displayed, original);
            ASSERT_TRUE(saved.has_value());
            EXPECT_EQ(*saved, original) << unit.name.toStdString();
        }
    }

    const auto mil = DisplayUnit::fromName("mil");
    displayed = mil.lengthText(original);
    const auto edited = mil.editedDbu("6", displayed, original);
    ASSERT_TRUE(edited.has_value());
    EXPECT_EQ(*edited, 1524);
}

TEST(AppUnits, CopperNotchRoundTrip) {
    auto notch = makeEntry(*lookup("R2D-003"), "notch");
    notch.layer = "top";
    notch.bands = {900, 1200, 1600};
    Group group{"g", "notch", 1, {notch}};
    QString notice;
    auto loaded = decode(QJsonDocument(encode(group)).toJson(), notice);
    ASSERT_EQ(loaded.entries.size(), 1u);
    const auto &e = loaded.entries.front();
    EXPECT_EQ(e.id, "R2D-003");
    EXPECT_EQ(e.layer, "top");
    EXPECT_EQ(e.bands.red, 900);
    EXPECT_EQ(e.bands.green, 1600);
    EXPECT_EQ(findingKindText(e, Finding{}), QStringLiteral("凹槽"));
    EXPECT_FALSE(filteredWidth(e));
}
TEST(AppUnits, ManufacturingRulesKeepLayerThresholdAndReportLabel) {
    for (auto [id, label] : std::vector<std::pair<std::string, QString>>{
             {"R2D-004", "铜到板边"}, {"R2D-005", "孔铜间距"}, {"R2D-006", "端层铜环"},
             {"R2D-014", "孔间距"}, {"R2D-015", "槽宽"}, {"R2D-020", "阻焊桥"},
             {"R2D-007", "酸陷阱"}, {"R2D-008", "铜碎片"}, {"R2D-016", "重复钻孔"},
             {"R2D-021", "阻焊漏开窗"}, {"R2D-022", "丝印压窗"}}) {
        SCOPED_TRACE(id);
        auto def = lookup(id);
        ASSERT_NE(def, nullptr);
        auto entry = makeEntry(*def, id);
        if (def->source != Role::None)
            entry.layer = def->source == Role::SolderMask ? "smt" : "top";
        if (def->coverage == Coverage::Feature)
            entry.target = "smt";
        if (id == "R2D-007")
            entry.maxAngleDeg = 43.5;
        if (id == "R2D-021")
            entry.includeNonSmd = true;
        entry.bands = {500, 800, 1300};
        QString notice;
        auto group = decode(QJsonDocument(encode({"g", "rules", 1, {entry}})).toJson(), notice);
        ASSERT_EQ(group.entries.size(), 1u);
        EXPECT_EQ(group.entries[0].id, id);
        EXPECT_EQ(group.entries[0].layer, entry.layer);
        EXPECT_EQ(group.entries[0].target, entry.target);
        EXPECT_EQ(group.entries[0].maxAngleDeg, entry.maxAngleDeg);
        EXPECT_EQ(group.entries[0].includeNonSmd, entry.includeNonSmd);
        EXPECT_EQ(group.entries[0].bands.green, 1300);
        auto record = holeRecord();
        record.rules.front().entry = group.entries[0];
        record.rules.front().coverage = def->coverage;
        if (id == "R2D-007")
            record.rules.front().layers.front().minimum->angleDeg = 31.25;
        auto rule = report(record)["rules"].toArray().first().toObject();
        if (def->coverage == Coverage::Feature)
            EXPECT_EQ(rule["coverage"].toString(), QStringLiteral("feature"));
        auto layer = rule["layers"].toArray().first().toObject();
        EXPECT_EQ(layer["minimum"].toObject()["type_label"].toString(), label);
        if (id == "R2D-007")
            EXPECT_DOUBLE_EQ(layer["minimum"].toObject()["angle_deg"].toDouble(), 31.25);
        EXPECT_EQ(layer["minimum"].toObject()["presence_violation"].toBool(), presenceCheck(entry));
    }
}
TEST(AppUnits, TrapAngleBoundsAreCheckedOnImport) {
    auto e = makeEntry(*lookup("R2D-007"), "angle");
    QString notice;
    for (double value : {-5., 0., 90.1}) {
        e.maxAngleDeg = value;
        const auto bytes = QJsonDocument(encode({"g", "traps", 1, {e}})).toJson();
        EXPECT_THROW(decode(bytes, notice), std::runtime_error);
    }
}
TEST(AppUnits, RuleGroupsPersistAndLoadDbu) {
    auto entry = makeEntry(*lookup("R2D-001"), "width");
    entry.layer = "top";
    entry.bands = {1500, 2000, 2500};
    entry.checkNecks = true;
    entry.checkSpikes = false;
    entry.failurePercent = 50;
    Group group{"group", "dbu", 1, {entry}};

    const auto json = encode(group);
    const auto root = json["entries"].toArray().first().toObject();
    const auto parameters = root["parameters"].toObject();
    EXPECT_EQ(json["schema"].toString(), "easydrc.rule-group/3.0");
    EXPECT_EQ(json["length_unit"].toString(), "dbu");
    EXPECT_DOUBLE_EQ(parameters["red_dbu"].toDouble(), 1500);
    EXPECT_FALSE(parameters.contains("red_mm"));

    QString notice;
    EXPECT_FALSE(root.contains("definition_fingerprint"));
    auto oldEntry = root;
    oldEntry["definition_fingerprint"] = "obsolete";
    auto oldFile = json;
    oldFile["entries"] = QJsonArray{oldEntry};
    EXPECT_EQ(decode(QJsonDocument(oldFile).toJson(), notice).entries.size(), 1u);
    const auto loaded = decode(QJsonDocument(json).toJson(), notice);
    ASSERT_EQ(loaded.entries.size(), 1u);
    EXPECT_DOUBLE_EQ(loaded.entries.front().bands.red, 1500);
    EXPECT_DOUBLE_EQ(loaded.entries.front().bands.yellow, 2000);
    EXPECT_DOUBLE_EQ(loaded.entries.front().bands.green, 2500);
    EXPECT_TRUE(loaded.entries.front().checkNecks);
    EXPECT_FALSE(loaded.entries.front().checkSpikes);
    EXPECT_DOUBLE_EQ(loaded.entries.front().failurePercent, 50);
}

TEST(AppUnits, LegacyMillimetersConvertOnce) {
    const QByteArray legacy = R"({
        "schema":"easydrc.rule-group/1.0",
        "name":"legacy",
        "entries":[{
            "id":"R2D-002",
            "version":"3.0.0",
            "step":"pcb",
            "layer":"top",
            "parameters":{"red_mm":0.11,"yellow_mm":0.19,"green_mm":0.25}
        }]
    })";
    QString notice;
    auto loaded = decode(legacy, notice);
    ASSERT_EQ(loaded.entries.size(), 1u);
    EXPECT_DOUBLE_EQ(loaded.entries.front().bands.red, 1100);
    EXPECT_DOUBLE_EQ(loaded.entries.front().bands.yellow, 1900);
    EXPECT_DOUBLE_EQ(loaded.entries.front().bands.green, 2500);
    EXPECT_TRUE(notice.contains("DBU"));

    const auto upgraded = encode(loaded);
    const auto parameters =
        upgraded["entries"].toArray().first().toObject()["parameters"].toObject();
    EXPECT_DOUBLE_EQ(parameters["red_dbu"].toDouble(), 1100);
    EXPECT_FALSE(parameters.contains("red_mm"));
    auto reloaded = decode(QJsonDocument(upgraded).toJson(), notice);
    EXPECT_DOUBLE_EQ(reloaded.entries.front().bands.red, 1100);
}

TEST(AppUnits, OldGapVersionMigrationIsLimitedToR2D002) {
    const QByteArray gap = R"({
        "schema":"easydrc.rule-group/2.0",
        "name":"gap",
        "entries":[{
            "id":"R2D-002",
            "version":"2.0.0",
            "step":"pcb",
            "layer":"top",
            "parameters":{"red_mm":0.11}
        }]
    })";
    QString notice;
    const auto migrated = decode(gap, notice);
    EXPECT_EQ(migrated.entries.front().version, "3.0.0");
    EXPECT_DOUBLE_EQ(migrated.entries.front().bands.red, 1100);
    EXPECT_TRUE(notice.contains("R2D-002"));

    const QByteArray width = R"({
        "schema":"easydrc.rule-group/2.0",
        "name":"width",
        "entries":[{
            "id":"R2D-001",
            "version":"0.0.0",
            "step":"pcb",
            "layer":"top",
            "parameters":{"red_mm":0.11}
        }]
    })";
    EXPECT_THROW(decode(width, notice), std::runtime_error);
}

TEST(AppUnits, DeclarativeLengthImportsAsDbu) {
    const auto declaration = [](double value, const QString &unit) {
        return QStringLiteral(R"({
            "id":"declarative",
            "coverage_unit":"step_layer",
            "output":"out",
            "nodes":[
                {"id":"out","kind":"Evidence","input":"pred"},
                {"id":"pred","kind":"Predicate","input":"op","relation":">=","parameter":"gap"},
                {"id":"op","kind":"Operator","name":"minimum_gap_2d","inputs":["geom"]},
                {"id":"geom","kind":"GeometryView","representation":"resolved_material_boundary","input":"sel"},
                {"id":"sel","kind":"Selector","binding":"layer","role":"copper"}
            ],
            "parameters":{"gap":{"type":"length","default":{"value":%1,"unit":"%2"}}}
        })")
            .arg(value)
            .arg(unit)
            .toUtf8();
    };
    const std::vector<std::tuple<double, QString, double>> cases{
        {6, QStringLiteral("mil"), 1524},
        {0.15, QStringLiteral("mm"), 1500},
        {0.01, QStringLiteral("inch"), 2540},
        {1500.49, QStringLiteral("dbu"), 1500},
    };
    for (const auto &[value, unit, expected] : cases) {
        QString notice;
        const auto group = decode(declaration(value, unit), notice);
        ASSERT_EQ(group.entries.size(), 1u);
        EXPECT_DOUBLE_EQ(group.entries.front().bands.red, expected);
        EXPECT_DOUBLE_EQ(group.entries.front().bands.yellow, expected);
        EXPECT_DOUBLE_EQ(group.entries.front().bands.green, expected);
    }
}

TEST(AppUnits, MachineReportHasExplicitDbuAndCompatibilityFields) {
    const auto json = report(widthRecord(50));
    EXPECT_EQ(json["length_unit"].toString(), "dbu");
    EXPECT_EQ(json["area_unit"].toString(), "dbu2");
    EXPECT_EQ(json["compatibility_unit"].toString(), "mm");

    const auto rule = json["rules"].toArray().first().toObject();
    const auto parameters = rule["parameters"].toObject();
    EXPECT_DOUBLE_EQ(parameters["red_dbu"].toDouble(), 1000);
    EXPECT_NEAR(parameters["red_mm"].toDouble(), 0.1, 1e-12);
    const auto layer = rule["layers"].toArray().first().toObject();
    EXPECT_DOUBLE_EQ(layer["search_dbu"].toDouble(), 3000);
    EXPECT_NEAR(layer["search"].toDouble(), 0.3, 1e-12);
    EXPECT_DOUBLE_EQ(layer["lower_dbu"].toDouble(), 1000);
    EXPECT_NEAR(layer["lower"].toDouble(), 0.1, 1e-12);

    EXPECT_FALSE(layer.contains("minimum"));
    ASSERT_TRUE(layer.contains("measured_minimum"));
    const auto finding = layer["measured_minimum"].toObject();
    EXPECT_DOUBLE_EQ(finding["value_dbu"].toDouble(), 127);
    EXPECT_NEAR(finding["value"].toDouble(), 0.0127, 1e-12);
    EXPECT_DOUBLE_EQ(finding["area_dbu2"].toDouble(), 64516);
    EXPECT_DOUBLE_EQ(finding["limit_dbu"].toDouble(), 1000);
    EXPECT_EQ(finding["a"].toObject()["point_dbu"].toArray().first().toInt(), 127);
    EXPECT_EQ(finding["hole_count"].toInt(), 1);
    ASSERT_EQ(finding["holes_dbu"].toArray().size(), 1);
    ASSERT_EQ(finding["region"].toArray().first().toObject()["holes"].toArray().size(), 1);
    EXPECT_EQ(finding["region"].toArray().first().toObject()["length_unit"].toString(), "dbu");
    EXPECT_EQ(finding["region"].toArray().first().toObject()["area_unit"].toString(), "dbu2");

    Record filtered = widthRecord(50);
    filtered.rules.front().layers.front().minimum.reset();
    filtered.rules.front().layers.front().findings.clear();
    const auto filteredLayer =
        report(filtered)["rules"].toArray().first().toObject()["layers"].toArray().first().toObject();
    EXPECT_TRUE(filteredLayer["area_filtered_without_retained_result"].toBool());
    EXPECT_TRUE(filteredLayer["does_not_imply_no_narrower_copper"].toBool());
}

TEST(AppUnits, FindingKindsFollowRuleSemanticsInReportAndCsv) {
    auto width = makeEntry(*lookup("R2D-001"), "width");
    auto spacing = makeEntry(*lookup("R2D-002"), "spacing");
    auto hole = makeEntry(*lookup("R2D-012"), "hole");
    Finding finding;
    finding.widthKind = WidthKind::Neck;
    EXPECT_EQ(findingKindText(width, finding), QStringLiteral("颈缩"));
    finding.widthKind = WidthKind::Spike;
    EXPECT_EQ(findingKindText(width, finding), QStringLiteral("尖刺"));
    finding.widthKind = WidthKind::None;
    EXPECT_EQ(findingKindText(width, finding), QStringLiteral("间距"));
    EXPECT_EQ(findingKindText(spacing, finding), QStringLiteral("间距"));
    EXPECT_EQ(findingKindText(hole, finding), QStringLiteral("孔径"));

    const auto reportJson = report(holeRecord());
    const auto minimum = reportJson["rules"].toArray()
                             .first()
                             .toObject()["layers"]
                             .toArray()
                             .first()
                             .toObject()["minimum"]
                             .toObject();
    EXPECT_EQ(minimum["type"].toString(), QStringLiteral("hole"));
    EXPECT_EQ(minimum["type_label"].toString(), QStringLiteral("孔径"));

    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    const auto path = temp.filePath(QStringLiteral("holes.csv"));
    exportReport(holeRecord(), path, DisplayUnit::fromName("mm"));
    const QFileInfo info(path);
    const auto findingsPath = info.dir().filePath(info.completeBaseName() + QStringLiteral("-findings.csv"));
    const auto findings = read(findingsPath);
    EXPECT_TRUE(findings.contains(QString::fromUtf8("孔径").toUtf8()));
    EXPECT_FALSE(findings.contains(QString::fromUtf8("间距").toUtf8()));
}

TEST(AppUnits, PartialSearchDoesNotExportAnExactMinimum) {
    auto record = holeRecord();
    auto &rule = record.rules.front();
    rule.entry = makeEntry(*lookup("R2D-014"), "spacing");
    auto &layer = rule.layers.front();
    layer.lower = 2500;
    layer.minimum->value = 3000;
    layer.minimum->grade = Grade::Clear;
    layer.findings.clear();
    auto summary = report(record)["rules"].toArray().first().toObject()["layers"].toArray().first().toObject();
    EXPECT_FALSE(summary.contains("minimum"));
    EXPECT_TRUE(summary.contains("measured_minimum"));
    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    for (auto name : {"report.csv", "report.html"}) {
        auto path = temp.filePath(name);
        exportReport(record, path, DisplayUnit::fromName("mm"));
        EXPECT_TRUE(read(path).contains(QStringLiteral("≥0.25").toUtf8()));
    }
}
TEST(AppUnits, DisplayExportPreservesHolesAndUsesSelectedUnit) {
    QTemporaryDir temp;
    ASSERT_TRUE(temp.isValid());
    const auto path = temp.filePath(QStringLiteral("report.CSV"));
    exportReport(widthRecord(50), path, DisplayUnit::fromName("mil"));

    const auto summary = read(path);
    EXPECT_FALSE(summary.contains("red_dbu"));
    EXPECT_TRUE(summary.contains(QString::fromUtf8("红线 mil").toUtf8()));
    EXPECT_TRUE(summary.contains(QString::fromUtf8("黄线 mil").toUtf8()));
    EXPECT_TRUE(summary.contains(QString::fromUtf8("绿线 mil").toUtf8()));

    QFileInfo info(path);
    const auto findingsPath = info.dir().filePath(info.completeBaseName() + QStringLiteral("-findings.csv"));
    const auto findings = read(findingsPath);
    EXPECT_TRUE(findings.contains(QString::fromUtf8("面积 mil²").toUtf8()));
    EXPECT_TRUE(findings.contains("Ax mil"));
    EXPECT_TRUE(findings.contains(QString::fromUtf8("颈缩").toUtf8()));
    EXPECT_TRUE(findings.contains("holes"));
    EXPECT_TRUE(findings.contains("length_unit"));
    EXPECT_TRUE(findings.contains("mil"));
    EXPECT_TRUE(findings.contains("[2,2]"));
}

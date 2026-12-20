#include "files.hpp"
#include <QJsonDocument>
#include <QJsonArray>
#include <QSaveFile>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
namespace easydrc::app {
using namespace dfm;
QString statusText(Status s) {
    static const QStringList labels{"通过", "违规", "不确定", "不适用", "错误", "取消", "未运行"};
    return labels.value(int(s));
}
QString gradeText(Grade g) {
    static const QStringList labels{"红 · 违规", "黄 · 警告", "绿 · 提示", "通过"};
    return labels.value(int(g));
}
namespace {
QJsonObject entry(const Entry &e) {
    QJsonObject parameters{{"unit", "dbu"},
                           {"red_dbu", e.bands.red},
                           {"yellow_dbu", e.bands.yellow},
                           {"green_dbu", e.bands.green},
                           {"report", e.redOnly ? "red" : e.redYellow ? "red_yellow" : "all"},
                           {"target_type", e.mask ? "mask" : "pads"}};
    if (e.id == "R2D-007")
        parameters["max_angle_deg"] = e.maxAngleDeg;
    if (e.id == "R2D-021")
        parameters["include_non_smd"] = e.includeNonSmd;
    if (e.id == "R2D-001") {
        parameters["check_necks"] = e.checkNecks;
        parameters["check_spikes"] = e.checkSpikes;
        parameters["failure_percent"] = e.failurePercent;
    }
    return {{"key", qs(e.key)},
            {"id", qs(e.id)},
            {"version", qs(e.version)},
            {"step", qs(e.step)},
            {"layer", qs(e.layer)},
            {"target_layer", qs(e.target)},
            {"enabled", e.enabled},
            {"required", e.required},
            {"allow_not_applicable", e.allowEmpty},
            {"budget", qint64(e.budget)},
            {"parameter_unit", "dbu"},
            {"parameters", parameters}};
}
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
double mmToDbu(double value, const char *message) {
    const auto converted = DisplayUnit::fromName(QStringLiteral("mm")).numericToDbu(value);
    require(converted && *converted > 0 && *converted < kCoordMax, message);
    return *converted;
}
double declarativeLength(const QJsonObject &parameter, const char *message) {
    require(parameter["type"] == "length", message);
    const auto value = parameter["default"].toObject();
    require(value["value"].isDouble(), message);
    const double amount = value["value"].toDouble();
    const auto unit = DisplayUnit::tryFromName(value["unit"].toString());
    require(unit && std::isfinite(amount) && amount > 0, message);
    const auto converted = unit->numericToDbu(amount);
    require(converted && *converted > 0 && *converted < kCoordMax, message);
    return *converted;
}
Group declaration(QJsonObject root) {
    QMap<QString, QJsonObject> nodes;
    for (auto v : root["nodes"].toArray()) {
        auto n = v.toObject();
        auto id = n["id"].toString();
        require(!id.isEmpty() && !nodes.contains(id), "节点 ID 重复或缺失");
        nodes.insert(id, n);
    }
    auto node = [&](QString id, QString kind) {
        auto n = nodes.value(id);
        require(n["kind"] == kind, "节点引用、端口类型或依赖顺序错误");
        return n;
    };
    auto output = node(root["output"].toString(), "Evidence");
    auto pred = node(output["input"].toString(), "Predicate");
    auto op = node(pred["input"].toString(), "Operator");
    require(op["name"] == "minimum_gap_2d", "不支持的声明式算子");
    auto inputs = op["inputs"].toArray();
    require(inputs.size() == 1 && root["coverage_unit"] == "step_layer" && pred["relation"] == ">=",
            "覆盖单位、端口或判定关系无效");
    auto geom = node(inputs[0].toString(), "GeometryView");
    require(geom["representation"] == "resolved_material_boundary", "几何视图不支持");
    auto sel = node(geom["input"].toString(), "Selector");
    require(sel["binding"] == "layer" && sel["role"] == "copper", "铜对象对请迁移到最小铜间距");
    auto e = makeEntry(*lookup("R2D-002"), "1");
    auto length = [&](QString field, double fallback) {
        auto key = pred[field].toString();
        if (key.isEmpty())
            return fallback;
        auto p = root["parameters"].toObject()[key].toObject();
        return declarativeLength(p, "缺少可转换至 DBU 的长度参数");
    };
    e.bands.red = length("parameter", 0);
    e.bands.yellow = length("yellow_parameter", e.bands.red);
    e.bands.green = length("green_parameter", e.bands.yellow);
    require(e.bands.red > 0 && e.bands.red <= e.bands.yellow && e.bands.yellow <= e.bands.green &&
                e.bands.green < kCoordMax / 4.0,
            "声明式规则阈值超出 DBU 范围或顺序无效");
    return {"", root["id"].toString().toStdString(), 1, {e}};
}
QJsonArray strings(const std::vector<std::string> &v) {
    QJsonArray a;
    for (auto &x : v)
        a.append(qs(x));
    return a;
}
template <class Iterator, class Convert>
QJsonArray ring(Iterator point, Iterator end, Convert convert) {
    QJsonArray points;
    for (; point != end; ++point)
        points.append(QJsonArray{convert(double((*point).x())), convert(double((*point).y()))});
    return points;
}
template <class Convert>
QJsonArray holeRings(const Polygon &polygon, Convert convert) {
    QJsonArray result;
    for (unsigned index = 0; index < polygon.holes(); ++index) {
        result.append(ring(polygon.begin_hole(index), polygon.end_hole(index), convert));
    }
    return result;
}
template <class Convert, class Area>
QJsonObject regionPolygon(const Polygon &polygon, Convert convert, Area area) {
    return {{"outline", ring(polygon.begin_hull(), polygon.end_hull(), convert)},
            {"holes", holeRings(polygon, convert)},
            {"area", area(std::abs(double(polygon.area())))}};
}
template <class Convert, class Area>
QJsonArray regions(const Finding &findingValue, Convert convert, Area area, const QString &lengthUnit,
                   const QString &areaUnit) {
    QJsonArray regions;
    for (auto &polygon : findingValue.region) {
        auto value = regionPolygon(polygon, convert, area);
        value["length_unit"] = lengthUnit;
        value["area_unit"] = areaUnit;
        regions.append(value);
    }
    return regions;
}
template <class Convert>
QJsonArray findingHoles(const Finding &findingValue, Convert convert) {
    QJsonArray result;
    for (auto &polygon : findingValue.region)
        for (auto hole : holeRings(polygon, convert))
            result.append(hole);
    return result;
}
QJsonObject reportEntry(const Entry &e) {
    auto value = entry(e);
    auto parameters = value["parameters"].toObject();
    parameters["red_mm"] = e.bands.red * kQ_MM;
    parameters["yellow_mm"] = e.bands.yellow * kQ_MM;
    parameters["green_mm"] = e.bands.green * kQ_MM;
    value["parameters"] = parameters;
    return value;
}
QJsonObject evidence(const Evidence &e) {
    if (!e.ref.valid() && e.edge.p1() == e.edge.p2() && e.point == ::db::DPoint())
        return {};
    auto mm = [](auto pt) { return QJsonArray{pt.x() * kQ_MM, pt.y() * kQ_MM}; };
    auto dbu = [](auto pt) { return QJsonArray{pt.x(), pt.y()}; };
    const auto pointMm = mm(e.point);
    const auto pointDbu = dbu(e.point);
    const auto edgeMm = QJsonArray{mm(e.edge.p1()), mm(e.edge.p2())};
    const auto edgeDbu = QJsonArray{dbu(e.edge.p1()), dbu(e.edge.p2())};
    return {{"type", to_string(e.ref.type)}, {"id", qs(e.ref.id.to_string())},
            {"file", qs(e.source.file)},     {"record", qint64(e.source.ordinal)},
            {"point", pointMm},              {"edge", edgeMm},
            {"point_mm", pointMm},           {"edge_mm", edgeMm},
            {"point_dbu", pointDbu},         {"edge_dbu", edgeDbu}};
}
QString coverageCode(Coverage coverage) {
    switch (coverage) {
    case Coverage::Layer: return QStringLiteral("step_layer");
    case Coverage::Pair: return QStringLiteral("pair");
    case Coverage::Hole: return QStringLiteral("hole");
    case Coverage::Feature: return QStringLiteral("feature");
    }
    throw std::logic_error("未知的规则覆盖类型");
}

// Keep the stable report codes and the UI labels together. Several distance
// checks share the legacy "gap" code but have a more specific display label.
struct FindingKind {
    QString code;
    QString label;
};
FindingKind findingKind(const Entry &entry, const Finding &finding) {
    if (entry.id == "R2D-001") {
        if (finding.widthKind == WidthKind::Neck)
            return {QStringLiteral("neck"), QStringLiteral("颈缩")};
        if (finding.widthKind == WidthKind::Spike)
            return {QStringLiteral("spike"), QStringLiteral("尖刺")};
    }
    static const std::map<std::string, FindingKind> kinds{
        {"R2D-003", {"gap", "凹槽"}},
        {"R2D-004", {"gap", "铜到板边"}},
        {"R2D-005", {"gap", "孔铜间距"}},
        {"R2D-006", {"annular_ring", "端层铜环"}},
        {"R2D-007", {"acid_trap", "酸陷阱"}},
        {"R2D-008", {"copper_sliver", "铜碎片"}},
        {"R2D-012", {"hole", "孔径"}},
        {"R2D-014", {"gap", "孔间距"}},
        {"R2D-015", {"slot_width", "槽宽"}},
        {"R2D-016", {"duplicate_drill", "重复钻孔"}},
        {"R2D-020", {"mask_web", "阻焊桥"}},
        {"R2D-021", {"missing_mask", "阻焊漏开窗"}},
        {"R2D-022", {"silk_mask", "丝印压窗"}},
    };
    auto it = kinds.find(entry.id);
    return it != kinds.end() ? it->second : FindingKind{QStringLiteral("gap"), QStringLiteral("间距")};
}
QJsonObject finding(const Entry &e, const Finding &f) {
    const auto kind = findingKind(e, f);
    QJsonObject out{{"id", qint64(f.number)},
                    {"key", qs(f.key)},
                    {"value", f.value * kQ_MM},
                    {"value_mm", f.value * kQ_MM},
                    {"value_dbu", f.value},
                    {"grade", gradeText(f.grade)},
                    {"line", f.line},
                    {"type", kind.code},
                    {"type_label", kind.label},
                    {"a", evidence(f.a)},
                    {"b", f.line ? evidence(f.b) : QJsonObject{}}};
    if (presenceCheck(e))
        out["presence_violation"] = true;
    if (f.angleDeg > 0)
        out["angle_deg"] = f.angleDeg;
    if (f.widthKind != WidthKind::None || !f.region.empty()) {
        auto region = regions(f, [](double value) { return value; }, [](double value) { return value; },
                              QStringLiteral("dbu"), QStringLiteral("dbu2"));
        auto regionMm = regions(f, [](double value) { return value * kQ_MM; },
                                [](double value) { return value * kQ_MM * kQ_MM; }, QStringLiteral("mm"),
                                QStringLiteral("mm2"));
        auto areaDbu2 = f.areaDbu2;
        auto limitDbu = f.limitDbu;
        auto holesDbu = findingHoles(f, [](double value) { return value; });
        auto holesMm = findingHoles(f, [](double value) { return value * kQ_MM; });
        unsigned holeCount = 0;
        for (auto &polygon : f.region)
            holeCount += polygon.holes();
        if (f.widthKind != WidthKind::None)
            out["width_kind"] = kind.code;
        out["area_dbu2"] = areaDbu2;
        out["area_mm2"] = areaDbu2 * kQ_MM * kQ_MM;
        out["limit_dbu"] = limitDbu;
        out["limit_mm"] = limitDbu * kQ_MM;
        out["hole_count"] = qint64(holeCount);
        out["holes"] = holesDbu;
        out["holes_dbu"] = holesDbu;
        out["holes_mm"] = holesMm;
        out["region"] = region;
        out["region_dbu"] = region;
        out["region_mm"] = regionMm;
    }
    return out;
}
QJsonObject counts(const Counts &u) {
    QJsonObject o{{"planned", u.known ? QJsonValue(qint64(u.planned)) : QJsonValue::Null}};
    for (size_t i = 0; i < u.count.size(); ++i)
        o[statusText(Status(i))] = qint64(u.count[i]);
    return o;
}
} // namespace
QString findingKindText(const Entry &e, const Finding &f) {
    return findingKind(e, f).label;
}
double findingLimit(const Entry &entry, const Finding &finding) {
    if (presenceCheck(entry))
        return 0;
    if (std::isfinite(finding.limitDbu) && finding.limitDbu > 0)
        return finding.limitDbu;
    return entry.bands.red;
}
bool filteredWidth(const Entry &entry) {
    return entry.id == "R2D-001" && std::isfinite(entry.failurePercent) && entry.failurePercent > 0;
}
QJsonObject encode(const Group &g) {
    QJsonArray entries;
    for (auto &e : g.entries)
        entries.append(entry(e));
    return {{"schema", "easydrc.rule-group/3.0"},
            {"length_unit", "dbu"},
            {"name", qs(g.name)},
            {"entries", entries}};
}
Group decode(const QByteArray &bytes, QString &notice) {
    auto root = QJsonDocument::fromJson(bytes).object();
    if (root.contains("nodes"))
        return declaration(root);
    const auto schema = root["schema"].toString();
    const bool legacy = schema == "easydrc.rule-group/1.0";
    const bool millimeters = legacy || schema == "easydrc.rule-group/2.0";
    const bool current = schema == "easydrc.rule-group/3.0";
    require((millimeters || current) && root["entries"].isArray(), "无法识别规则组格式");
    if (current)
        require(root["length_unit"] == "dbu", "规则组长度单位必须明确为 DBU");
    Group g;
    g.name = root["name"].toString().toStdString();
    bool convertedLegacy = false, migratedGap = false;
    for (auto v : root["entries"].toArray()) {
        auto o = v.toObject();
        auto d = lookup(o["id"].toString().toStdString());
        require(d, "规则未发布");
        auto e = makeEntry(*d, o["key"].toString(QString::number(g.entries.size() + 1)).toStdString());
        auto ver = o["version"].toString();
        if (d->id == "R2D-002" && d->coverage == Coverage::Layer && (ver == "2.0.0" || ver == "2.1.0")) {
            migratedGap = true;
        } else {
            require(ver == qs(d->version), "版本未发布");
        }
        e.step = o["step"].toString().toStdString();
        if (e.step.empty())
            e.step = "*";
        e.layer = o["layer"].toString().toStdString();
        e.target = o["target_layer"].toString().toStdString();
        e.enabled = o["enabled"].toBool(true);
        e.required = o["required"].toBool(true);
        e.allowEmpty = o["allow_not_applicable"].toBool();
        auto p = o["parameters"].toObject();
        auto number = [&](QString key, double fallback) {
            if (!p.contains(key))
                return fallback;
            require(p[key].isDouble() && std::isfinite(p[key].toDouble()), "规则参数应为有限数值");
            return p[key].toDouble();
        };
        if (current) {
            require(o["parameter_unit"] == "dbu" && p["unit"] == "dbu", "规则参数单位必须明确为 DBU");
            e.bands = {number("red_dbu", e.bands.red), number("yellow_dbu", e.bands.yellow),
                       number("green_dbu", e.bands.green)};
        } else {
            auto legacyLength = [&](QString key, double fallbackDbu) {
                if (!p.contains(key))
                    return fallbackDbu;
                require(p[key].isDouble(), "旧规则阈值应为 mm 数值");
                convertedLegacy = true;
                return mmToDbu(p[key].toDouble(), "旧规则阈值无法转换为 DBU");
            };
            e.bands = {legacyLength("red_mm", e.bands.red), legacyLength("yellow_mm", e.bands.yellow),
                       legacyLength("green_mm", e.bands.green)};
        }
        require(validBands(e.bands), "规则阈值顺序无效或超出 DBU 范围");
        require(!p.contains("target_type") || p["target_type"] == "mask" || p["target_type"] == "pads", "目标类型无效");
        require(!p.contains("report") || p["report"] == "red" || p["report"] == "all" || p["report"] == "red_yellow",
                "报告方式无效");
        e.mask = d->coverage == Coverage::Feature || p["target_type"] == "mask";
        e.redOnly = p["report"] == "red";
        e.redYellow = p["report"] == "red_yellow";
        if (e.id == "R2D-007") {
            e.maxAngleDeg = number("max_angle_deg", e.maxAngleDeg);
            require(validTrapAngle(e.maxAngleDeg), "酸陷阱角度须大于 0° 且不超过 90°");
        }
        if (e.id == "R2D-021" && p.contains("include_non_smd")) {
            require(p["include_non_smd"].isBool(), "焊盘范围必须为布尔值");
            e.includeNonSmd = p["include_non_smd"].toBool();
        }
        if (e.id == "R2D-001") {
            require(!p.contains("check_necks") || p["check_necks"].isBool(), "颈缩开关应为布尔值");
            require(!p.contains("check_spikes") || p["check_spikes"].isBool(), "尖刺开关应为布尔值");
            e.checkNecks = p["check_necks"].toBool(e.checkNecks);
            e.checkSpikes = p["check_spikes"].toBool(e.checkSpikes);
            e.failurePercent = number("failure_percent", e.failurePercent);
            require(validFailurePercent(e.failurePercent),
                    "过滤百分比须为 0 到 100 之间的有限数值");
            require(e.checkNecks || e.checkSpikes, "最小铜宽至少选择颈缩或尖刺中的一种");
        }
        if (o.contains("budget")) {
            auto budget = o["budget"].toInteger(-1);
            require(budget >= 0, "测量预算必须是非负整数");
            e.budget = budget;
        }
        g.entries.push_back(e);
    }
    QStringList messages;
    if (convertedLegacy)
        messages << "旧规则阈值已从 mm 转换为 DBU。";
    if (migratedGap)
        messages << "R2D-002 已迁移至 3.0.0，按不同铜区之间的间距检查。";
    notice = messages.join('\n');
    return g;
}
QJsonObject report(const Record &r) {
    QJsonArray rules, stats, diags;
    for (auto &s : r.stats)
        stats.append(QJsonObject{{"operator", qs(s.op)},
                                 {"step", qs(s.step)},
                                 {"layer", qs(s.layer)},
                                 {"input", qint64(s.input)},
                                 {"output", qint64(s.output)},
                                 {"ms", s.ms},
                                 {"consumers", strings(s.consumers)},
                                 {"error", qs(s.error)}});
    for (auto &d : r.diagnostics)
        diags.append(QJsonObject{{"entry", qs(d.entry)},
                                 {"step", qs(d.step)},
                                 {"layer", qs(d.layer)},
                                 {"field", qs(d.field)},
                                 {"code", qs(d.code)},
                                 {"message", qs(d.message)},
                                 {"source", evidence(d.source)}});
    for (auto &rule : r.rules) {
        auto o = reportEntry(rule.entry);
        o["units"] = counts(rule.units);
        o["complete"] = rule.complete;
        o["parameter_key"] = qs(rule.parameterKey);
        o["coverage"] = coverageCode(rule.coverage);
        QJsonArray layers;
        for (auto &l : rule.layers) {
            QJsonArray details, grades;
            for (auto &f : l.findings)
                details.append(finding(rule.entry, f));
            for (auto n : l.grades)
                grades.append(qint64(n));
            QJsonObject row{{"step", qs(l.step)},
                            {"step_id", qs(l.stepId.to_string())},
                            {"layer", qs(l.layer)},
                            {"layer_id", qs(l.layerId.to_string())},
                            {"target", qs(l.target)},
                            {"target_id", qs(l.targetId.to_string())},
                            {"status", statusText(l.status)},
                            {"complete", l.complete},
                            {"units", counts(l.units)},
                            {"search", l.search * kQ_MM},
                            {"search_mm", l.search * kQ_MM},
                            {"search_dbu", l.search},
                            {"grades", grades},
                            {"findings", details}};
            if (l.lower) {
                row["lower"] = *l.lower * kQ_MM;
                row["lower_mm"] = *l.lower * kQ_MM;
                row["lower_dbu"] = *l.lower;
            }
            if (l.minimum) {
                const bool exact = l.complete && !filteredWidth(rule.entry) && hasMinimumPoint(l);
                row[exact ? "minimum" : "measured_minimum"] = finding(rule.entry, *l.minimum);
            } else if (filteredWidth(rule.entry) && l.status != Status::Empty) {
                row["area_filtered_without_retained_result"] = true;
                row["does_not_imply_no_narrower_copper"] = true;
            }
            layers.append(row);
        }
        o["layers"] = layers;
        rules.append(o);
    }
    return {{"schema", "easydrc.dfm-report/2.0"},
            {"run", qint64(r.run)},
            {"session", qint64(r.session)},
            {"revision", qint64(r.revision)},
            {"content", QString::number(r.content)},
            {"group", qs(r.groupName)},
            {"group_id", qs(r.groupId)},
            {"group_revision", qint64(r.groupRevision)},
            {"started", qint64(r.started)},
            {"ended", qint64(r.ended)},
            {"lock_ms", r.lockMs},
            {"state", qs(r.state)},
            {"complete", r.complete},
            {"passed", r.passed},
            {"unmet", strings(r.unmet)},
            {"scope", "Step 定义，不展开拼板"},
            {"unit", "dbu"},
            {"length_unit", "dbu"},
            {"area_unit", "dbu2"},
            {"compatibility_unit", "mm"},
            {"compatibility_area_unit", "mm2"},
            {"filter", "all"},
            {"rules", rules},
            {"operators", stats},
            {"diagnostics", diags}};
}
void writeFile(QString path, const QByteArray &data) {
    QSaveFile f(path);
    require(f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit(), "无法写入文件");
}
void exportReport(const Record &r, QString path, const DisplayUnit &unit) {
    auto ext = QFileInfo(path).suffix().toLower();
    if (ext == "json") {
        writeFile(path, QJsonDocument(report(r)).toJson());
        return;
    }
    require(ext == "html" || ext == "csv", "文件名需要 .json、.html 或 .csv 后缀");
    bool hasWidthResult = false, hasFilteredWidthLayer = false;
    for (auto &rule : r.rules)
        if (rule.entry.id == "R2D-001")
            for (auto &layer : rule.layers) {
                if (layer.status == Status::Empty)
                    continue;
                if (layer.minimum)
                    hasWidthResult = true;
                if (filteredWidth(rule.entry))
                    hasFilteredWidthLayer = true;
            }
    const bool onlyFilteredWidth = r.complete && hasFilteredWidthLayer && !hasWidthResult;
    QString resultState = r.passed ? QStringLiteral("全部通过") : QStringLiteral("未通过");
    if (onlyFilteredWidth)
        resultState += QStringLiteral(" · 铜宽面积过滤后无保留结果（不据此宣称无更窄铜）");
    QString html = QStringLiteral("<meta charset=utf-8><style>body{font:15px sans-serif;margin:3em}"
                                  "td{padding:6px;border-bottom:1px solid #ccc}</style><h1>DFM #") +
                   QString::number(r.run) + QStringLiteral(" ") + qs(r.groupName).toHtmlEscaped() +
                   QStringLiteral("</h1>") + qs(r.state) +
                   (r.complete ? QStringLiteral(" · 完整") : QStringLiteral(" · 部分结果")) +
                   QStringLiteral(" · ") + resultState + QStringLiteral(" · Step 定义，不展开拼板 · ") +
                   unit.name + QStringLiteral(" · 全量");
    QString csv[2], table[2] = {QStringLiteral("<h2>分层汇总</h2><table>"),
                                QStringLiteral("<h2>位置明细</h2><table>")};
    auto row = [&](int i, QStringList cells) {
        if (ext == "html") {
            table[i] += QStringLiteral("<tr>");
            for (const auto &cell : cells)
                table[i] += QStringLiteral("<td>") + cell.toHtmlEscaped() + QStringLiteral("</td>");
            table[i] += QStringLiteral("</tr>");
        } else {
            for (auto &cell : cells) {
                cell.replace(QStringLiteral("\""), QStringLiteral("\"\""));
                cell = QStringLiteral("\"") + cell + QStringLiteral("\"");
            }
            csv[i] += cells.join(',') + QStringLiteral("\r\n");
        }
    };
    QStringList head = {QStringLiteral("运行"),
                        QStringLiteral("条目"),
                        QStringLiteral("规则"),
                        QStringLiteral("Step"),
                        QStringLiteral("层"),
                        QStringLiteral("目标"),
                        QStringLiteral("红线 ") + unit.name,
                        QStringLiteral("黄线 ") + unit.name,
                        QStringLiteral("绿线 ") + unit.name,
                        QStringLiteral("搜索范围 ") + unit.name};
    row(0, head + QStringList{QStringLiteral("结论"), QStringLiteral("最小 ") + unit.name,
                              QStringLiteral("lower ") + unit.name, QStringLiteral("红结果"),
                              QStringLiteral("黄结果"), QStringLiteral("绿结果"), QStringLiteral("完整")});
    row(1, head + QStringList{QStringLiteral("类型"), QStringLiteral("判定"), QStringLiteral("实测 ") + unit.name,
                              QStringLiteral("面积 ") + unit.areaName(), QStringLiteral("阈值 ") + unit.name,
                              QStringLiteral("区域与孔 ") + unit.name + QStringLiteral(" JSON"),
                              QStringLiteral("Ax ") + unit.name, QStringLiteral("Ay ") + unit.name,
                              QStringLiteral("Bx ") + unit.name, QStringLiteral("By ") + unit.name,
                              QStringLiteral("凹角 °")});
    auto num = [](double x) { return QString::number(x, 'g', 16); };
    for (auto &rule : r.rules)
        for (auto &l : rule.layers) {
            const bool binary = presenceCheck(rule.entry);
            auto length = [&](double value) { return binary ? QString() : num(unit.length(value)); };
            const auto &bands = rule.entry.bands;
            QStringList prefix{QString::number(r.run), qs(rule.entry.key), qs(rule.entry.id), qs(l.step),
                               qs(l.layer), qs(l.target), length(bands.red), length(bands.yellow),
                               length(bands.green), length(l.search)};
            QString minimumText;
            if (binary || !l.complete)
                minimumText = QStringLiteral("—");
            else if (hasMinimumPoint(l) || (filteredWidth(rule.entry) && l.minimum))
                minimumText = (filteredWidth(rule.entry) ? QStringLiteral("过滤后 ")
                                                          : QStringLiteral("")) +
                              num(unit.length(l.minimum->value));
            else if (filteredWidth(rule.entry) && l.status != Status::Empty)
                minimumText = QStringLiteral("面积过滤后无保留结果（不据此宣称无更窄铜）");
            else if (l.lower)
                minimumText = QStringLiteral("≥") + num(unit.length(*l.lower));
            else
                minimumText = QStringLiteral("—");
            row(0, prefix + QStringList{statusText(l.status), minimumText,
                                        l.lower ? num(unit.length(*l.lower)) : QString(), num(l.grades[0]),
                                        num(l.grades[1]), num(l.grades[2]),
                                        l.complete ? QStringLiteral("是") : QStringLiteral("否")});
            for (auto &f : l.findings) {
                auto geometry = f.widthKind == WidthKind::None && f.region.empty()
                                    ? QString()
                                    : QString::fromUtf8(
                                          QJsonDocument(regions(f,
                                                                [&](double value) { return unit.length(value); },
                                                                [&](double value) { return unit.area(value); },
                                                                unit.name, unit.areaName()))
                                              .toJson(QJsonDocument::Compact));
                row(1, prefix + QStringList{findingKindText(rule.entry, f), gradeText(f.grade),
                                            length(f.value),
                                            f.widthKind == WidthKind::None && f.region.empty() ? QString() : num(unit.area(f.areaDbu2)),
                                            length(findingLimit(rule.entry, f)), geometry,
                                            num(unit.length(f.a.point.x())), num(unit.length(f.a.point.y())),
                                            f.line ? num(unit.length(f.b.point.x())) : QString(),
                                            f.line ? num(unit.length(f.b.point.y())) : QString(),
                                            f.angleDeg > 0 ? num(f.angleDeg) : QString()});
            }
        }
    for (auto &d : r.diagnostics)
        html += QStringLiteral("<p>") +
                qs(d.entry + " " + d.field + " " + d.message).toHtmlEscaped() + QStringLiteral("</p>");
    if (ext == "html")
        writeFile(path,
                  (html + table[0] + QStringLiteral("</table>") + table[1] + QStringLiteral("</table>")).toUtf8());
    else {
        const QByteArray bom("\xef\xbb\xbf", 3);
        writeFile(path, bom + csv[0].toUtf8());
        const auto base = path.left(path.size() - ext.size() - 1);
        writeFile(base + QStringLiteral("-findings.csv"), bom + csv[1].toUtf8());
    }
}
} // namespace easydrc::app

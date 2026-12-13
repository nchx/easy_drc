#include "files.hpp"
#include <QJsonDocument>
#include <QJsonArray>
#include <QSaveFile>
#include <QFileInfo>
#include <QSet>
namespace easydrc::app {
using namespace dfm;
QString statusText(Status s) {
    return QStringList{"通过", "违规", "不确定", "不适用", "错误", "取消", "未运行"}.at(int(s));
}
QString gradeText(Grade g) {
    return QStringList{"红 · 违规", "黄 · 警告", "绿 · 提示", "通过"}.at(int(g));
}
namespace {
QJsonObject entry(const Entry &e) {
    return {{"key", qs(e.key)},
            {"id", qs(e.id)},
            {"version", qs(e.version)},
            {"definition_fingerprint", qs(e.fingerprint)},
            {"step", qs(e.step)},
            {"layer", qs(e.layer)},
            {"target_layer", qs(e.target)},
            {"enabled", e.enabled},
            {"required", e.required},
            {"allow_not_applicable", e.allowEmpty},
            {"budget", qint64(e.budget)},
            {"parameters", QJsonObject{{"red_mm", e.bands.red},
                                       {"yellow_mm", e.bands.yellow},
                                       {"green_mm", e.bands.green},
                                       {"report", e.redOnly     ? "red"
                                                  : e.redYellow ? "red_yellow"
                                                                : "all"},
                                       {"target_type", e.mask ? "mask" : "pads"}}}};
}
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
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
        auto val = p["default"].toObject();
        double x = val["value"].toVariant().toDouble();
        auto u = val["unit"].toString();
        require(p["type"] == "length" && x > 0 && (u == "mm" || u == "mil" || u == "inch"), "缺少可转换的长度参数");
        return x * (u == "mil" ? .0254 : u == "inch" ? 25.4 : 1.);
    };
    e.bands.red = length("parameter", 0);
    e.bands.yellow = length("yellow_parameter", e.bands.red);
    e.bands.green = length("green_parameter", e.bands.yellow);
    return {"", root["id"].toString().toStdString(), 1, {e}};
}
QJsonArray strings(const std::vector<std::string> &v) {
    QJsonArray a;
    for (auto &x : v)
        a.append(qs(x));
    return a;
}
QJsonObject evidence(const Evidence &e) {
    if (!e.ref.valid() && e.edge.p1() == e.edge.p2() && e.point == ::db::DPoint())
        return {};
    auto p = [](auto pt) { return QJsonArray{pt.x() * kQ_MM, pt.y() * kQ_MM}; };
    return {{"type", to_string(e.ref.type)}, {"id", qs(e.ref.id.to_string())},
            {"file", qs(e.source.file)},     {"record", qint64(e.source.ordinal)},
            {"point", p(e.point)},           {"edge", QJsonArray{p(e.edge.p1()), p(e.edge.p2())}}};
}
QJsonObject finding(const Finding &f) {
    return {{"id", qint64(f.number)}, {"key", qs(f.key)}, {"value", f.value},
            {"grade", gradeText(f.grade)}, {"line", f.line}, {"a", evidence(f.a)},
            {"b", f.line ? evidence(f.b) : QJsonObject{}}};
}
QJsonObject counts(const Counts &u) {
    QJsonObject o{{"planned", u.known ? QJsonValue(qint64(u.planned)) : QJsonValue::Null}};
    for (size_t i = 0; i < u.count.size(); ++i)
        o[statusText(Status(i))] = qint64(u.count[i]);
    return o;
}
} // namespace
QJsonObject encode(const Group &g) {
    QJsonArray entries;
    for (auto &e : g.entries)
        entries.append(entry(e));
    return {{"schema", "easydrc.rule-group/2.0"}, {"name", qs(g.name)}, {"entries", entries}};
}
Group decode(const QByteArray &bytes, QString &notice) {
    auto root = QJsonDocument::fromJson(bytes).object();
    if (root.contains("nodes"))
        return declaration(root);
    bool legacy = root["schema"] == "easydrc.rule-group/1.0";
    require((legacy || root["schema"] == "easydrc.rule-group/2.0") && root["entries"].isArray(), "无法识别规则组格式");
    Group g;
    g.name = root["name"].toString().toStdString();
    for (auto v : root["entries"].toArray()) {
        auto o = v.toObject();
        auto d = lookup(o["id"].toString().toStdString());
        require(d, "规则未发布");
        auto e = makeEntry(*d, o["key"].toString(QString::number(g.entries.size() + 1)).toStdString());
        auto ver = o["version"].toString();
        if (d->coverage == Coverage::Layer && (ver == "2.0.0" || ver == "2.1.0"))
            notice = "已迁移至 3.0.0，按不同铜区之间的间距检查。";
        else {
            require(ver == qs(d->version), "版本未发布");
            if (!legacy)
                require(o["definition_fingerprint"] == qs(d->fingerprint()), "定义指纹不匹配");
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
        auto read = [&](QString key, double fallback) {
            if (!p.contains(key))
                return fallback;
            require(p[key].isDouble(), "阈值应为 mm 数值");
            return p[key].toDouble();
        };
        e.bands = {read("red_mm", e.bands.red), read("yellow_mm", e.bands.yellow), read("green_mm", e.bands.green)};
        require(!p.contains("target_type") || p["target_type"] == "mask" || p["target_type"] == "pads", "目标类型无效");
        require(!p.contains("report") || p["report"] == "red" || p["report"] == "all" || p["report"] == "red_yellow",
                "报告方式无效");
        e.mask = p["target_type"] == "mask";
        e.redOnly = p["report"] == "red";
        e.redYellow = p["report"] == "red_yellow";
        if (o.contains("budget")) {
            auto budget = o["budget"].toInteger(-1);
            require(budget >= 0, "测量预算必须是非负整数");
            e.budget = budget;
        }
        g.entries.push_back(e);
    }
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
        auto o = entry(rule.entry);
        o["units"] = counts(rule.units);
        o["complete"] = rule.complete;
        o["parameter_key"] = qs(rule.parameterKey);
        o["coverage"] = QStringList{"step_layer", "pair", "hole"}[int(rule.coverage)];
        QJsonArray layers;
        for (auto &l : rule.layers) {
            QJsonArray details, grades;
            for (auto &f : l.findings)
                details.append(finding(f));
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
                            {"search", l.search},
                            {"grades", grades},
                            {"findings", details}};
            if (l.lower)
                row["lower"] = *l.lower;
            if (l.minimum)
                row[l.complete && (!l.lower || l.minimum->value <= *l.lower) ? "minimum" : "measured_minimum"] =
                    finding(*l.minimum);
            layers.append(row);
        }
        o["layers"] = layers;
        rules.append(o);
    }
    return {{"run", qint64(r.run)},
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
            {"unit", "mm"},
            {"filter", "all"},
            {"rules", rules},
            {"operators", stats},
            {"diagnostics", diags}};
}
void writeFile(QString path, const QByteArray &data) {
    QSaveFile f(path);
    require(f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit(), "无法写入文件");
}
void exportReport(const Record &r, QString path) {
    auto ext = QFileInfo(path).suffix().toLower();
    if (ext == "json") {
        writeFile(path, QJsonDocument(report(r)).toJson());
        return;
    }
    require(ext == "html" || ext == "csv", "文件名需要 .json、.html 或 .csv 后缀");
    QString html = "<meta charset=utf-8><style>body{font:15px sans-serif;margin:3em}td{padding:6px;border-bottom:1px "
                   "solid #ccc}</style><h1>DFM #" +
                   QString::number(r.run) + " " + qs(r.groupName).toHtmlEscaped() + "</h1>" + qs(r.state) +
                   (r.complete ? " · 完整" : " · 部分结果") + (r.passed ? " · 全部通过" : " · 未通过") +
                   " · Step 定义，不展开拼板 · mm · 全量";
    QString csv[2], table[2] = {"<h2>分层汇总</h2><table>", "<h2>位置明细</h2><table>"};
    auto row = [&](int i, QStringList cells) {
        table[i] += "<tr>";
        for (auto &c : cells) {
            table[i] += "<td>" + c.toHtmlEscaped() + "</td>";
            c = "\"" + c.replace("\"", "\"\"") + "\"";
        }
        table[i] += "</tr>";
        csv[i] += cells.join(",") + "\r\n";
    };
    QStringList head = {"运行", "条目", "规则", "Step", "层", "目标", "红线 mm"};
    row(0, head + QStringList{"结论", "最小 mm", "红", "黄", "绿", "完整"});
    row(1, head + QStringList{"位置", "判定", "实测 mm", "Ax", "Ay", "Bx", "By"});
    auto num = [](double x) { return QString::number(x, 'g', 16); };
    for (auto &rule : r.rules)
        for (auto &l : rule.layers) {
            QStringList prefix = {
                QString::number(r.run), qs(rule.entry.key),       qs(rule.entry.id), qs(l.step), qs(l.layer),
                qs(l.target),           num(rule.entry.bands.red)};
            row(0, prefix + QStringList{statusText(l.status),
                                        !l.complete ? "—"
                                        : l.minimum ? num(l.minimum->value)
                                        : l.lower   ? "≥" + num(*l.lower)
                                                    : "—",
                                        num(l.grades[0]), num(l.grades[1]), num(l.grades[2]),
                                        l.complete ? "是" : "否"});
            for (auto &f : l.findings)
                row(1, prefix + QStringList{num(f.number), gradeText(f.grade), num(f.value),
                                            num(f.a.point.x() * kQ_MM), num(f.a.point.y() * kQ_MM),
                                            f.line ? num(f.b.point.x() * kQ_MM) : "",
                                            f.line ? num(f.b.point.y() * kQ_MM) : ""});
        }
    for (auto &d : r.diagnostics)
        html += "<p>" + qs(d.entry + " " + d.field + " " + d.message).toHtmlEscaped() + "</p>";
    if (ext == "html")
        writeFile(path, (html + table[0] + "</table>" + table[1] + "</table>").toUtf8());
    else {
        writeFile(path, "\xef\xbb\xbf" + csv[0].toUtf8());
        writeFile(path.chopped(4) + "-findings.csv", "\xef\xbb\xbf" + csv[1].toUtf8());
    }
}
} // namespace easydrc::app

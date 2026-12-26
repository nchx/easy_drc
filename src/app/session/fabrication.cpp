#include "fabrication.hpp"
#include "board3d/board.hpp"
#include "io/excellon.hpp"
#include "io/gerber.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

namespace easydrc::app {
namespace {
using namespace easydrc::db;
using LT = LayerType;
void check(bool ok, const QString &reason) {
    if (!ok) throw std::runtime_error(reason.toStdString());
}
QString text(const std::string &s) { return QString::fromStdString(s); }
bool isCopper(LT type) { return type == LT::Signal || type == LT::PowerGround || type == LT::Mixed; }
void save(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    check(f.open(QIODevice::WriteOnly | QIODevice::NewOnly) && f.write(bytes) == bytes.size() && f.flush(),
          "写入失败 " + path);
}
QByteArray digest(const QString &path) {
    QFile f(path);
    QCryptographicHash h(QCryptographicHash::Sha256);
    check(f.open(QIODevice::ReadOnly) && h.addData(&f), "文件校验失败 " + path);
    return h.result().toHex();
}

// Stage all data under the destination and check every decompressed member
// against its original digest before publishing a single, non-overwriting file.
void zipAndVerify(const QDir &dir, const QString &zip, QMap<QString,QByteArray> expected) {
    std::unique_ptr<archive, decltype(&archive_write_free)> writer(archive_write_new(), archive_write_free);
    auto w = writer.get();
    check(w && archive_write_set_format_zip(w) == ARCHIVE_OK &&
          archive_write_open_filename_w(w, zip.toStdWString().c_str()) == ARCHIVE_OK, "无法创建生产包");
    QByteArray buffer(128*1024, Qt::Uninitialized);
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        QFile f(dir.filePath(it.key()));
        check(f.open(QIODevice::ReadOnly), "无法读取 " + it.key());
        std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), archive_entry_free);
        check(bool(entry), "ZIP 条目分配失败");
        archive_entry_set_pathname(entry.get(), it.key().toLatin1().constData());
        archive_entry_set_filetype(entry.get(), AE_IFREG);
        archive_entry_set_perm(entry.get(), 0644);
        archive_entry_set_size(entry.get(), f.size());
        check(archive_write_header(w,entry.get()) == ARCHIVE_OK, "ZIP 文件头写入失败");
        while (!f.atEnd()) {
            const auto n = f.read(buffer.data(), buffer.size());
            check(n > 0 && archive_write_data(w, buffer.constData(), n) == n, "ZIP 数据写入失败");
        }
        check(archive_write_finish_entry(w) == ARCHIVE_OK, "ZIP 条目写入失败");
    }
    check(archive_write_close(w) == ARCHIVE_OK, "ZIP 关闭失败");
    writer.reset();
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto r = reader.get();
    check(r && archive_read_support_format_zip(r) == ARCHIVE_OK &&
          archive_read_open_filename_w(r, zip.toStdWString().c_str(), 65536) == ARCHIVE_OK, "无法回读 ZIP");
    archive_entry *entry = nullptr;
    int rc;
    while ((rc = archive_read_next_header(r,&entry)) == ARCHIVE_OK) {
        QString name = QString::fromLatin1(archive_entry_pathname(entry));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (;;) {
            auto n = archive_read_data(r,buffer.data(),buffer.size());
            check(n >= 0, "ZIP 解压失败 " + name);
            if (!n) break;
            hash.addData(QByteArrayView(buffer.constData(), n));
        }
        check(expected.take(name) == hash.result().toHex(), "ZIP 摘要不一致 " + name);
    }
    check(rc == ARCHIVE_EOF && expected.empty() && archive_read_close(r) == ARCHIVE_OK, "ZIP 文件清单不完整");
}
} // namespace

QString exportFabrication(const db::ReadView &v, db::EntityId step, const QString &parent) {
    auto def = v.find<db::StepDefinition>(step);
    check(def && !v.instances_of(step), "请选择无子板实例的单板 Step");
    check(v.sources().failed_count() == 0, "源文件解析失败");
    check(def->profile_complete && v.profiles_of(step), "缺少完整板框");
    check(def->thickness_confirmed, "铜层顺序或叠层厚度未确认，不能验证钻孔跨度");
    QStringList incomplete;
    for (const auto &layer : def->incomplete_layers) incomplete.append(text(layer));
    check(def->machining_complete, "钻铣记录或孔跨层不完整，请核对 " + incomplete.join(", "));
    const auto input = board3d::capture_input(v, step);
    check(input.capture_ok && input.copper_layers.size() >= 2, "铜层叠层不完整");
    board3d::verify_profile_routing(input);
    const auto &cu = input.copper_layers;
    std::vector<std::string> names;
    std::map<db::EntityId,int> numbers;
    for (const auto &c : cu) {
        check(c.row > 0 && (names.empty() || c.row > cu[names.size()-1].row), "铜层顺序不明确");
        names.push_back(c.name);
        numbers[c.layer_id] = int(names.size());
    }
    std::map<db::SourceLocator,db::Edge> sourceSlots;
    std::map<db::SourceLocator,const db::Drill*> bySource;
    for (auto &d : input.drills)
        check(bySource.emplace(d.header.source,&d).second,"孔槽来源重复，无法核对加工记录");
    QJsonArray stack, images, files, nc, omitted;
    for (const auto &s : def->layer_stack)
        stack.append(QJsonObject{{"layer",text(s.layer_name)}, {"row",s.row}, {"thickness_mm",s.thickness_mm},
                                 {"type",QString::fromLatin1(db::layer_type_name(s.layer_type))}});
    struct Artwork { db::EntityId id; QString file, function, source; };
    std::vector<Artwork> plan;
    std::set<QString> functions;
    auto ids = v.by_type(db::EntityType::LayerDefinition);
    check(ids != nullptr, "工程无制造层");
    size_t drillRecords = 0;
    for (auto id : *ids) {
        auto &l = *v.find<db::LayerDefinition>(id);
        auto refs = v.by_layer(step,id);
        auto type = l.matrix_type;
        auto name = text(l.name);
        bool present = refs && !refs->empty();
        auto &missing = def->incomplete_layers;
        if (l.matrix_context != db::LayerContext::Board || type == LT::Component || type == LT::Document ||
            type == LT::Assembly || type == LT::Dielectric || type == LT::ComponentShape || type == LT::ComponentMark) {
            if (present) omitted.append(name);
            continue;
        }
        check(l.valid && std::find(missing.begin(), missing.end(), l.name) == missing.end(), name + " 图层不完整");
        if (type == LT::Drill) {
            check(l.polarity == db::Polarity::Positive, name + " 负片钻孔层");
            if (present) for (auto r : *refs) {
                ++drillRecords;
                const auto *line = r.type == db::EntityType::LineStroke ? v.find<db::LineStroke>(r.id) : nullptr;
                const auto *pad = r.type == db::EntityType::Flash ? v.find<db::Flash>(r.id) : nullptr;
                check(line || pad, name + " 包含无法还原的钻铣加工");
                auto &header = line ? line->header : pad->header;
                auto it = bySource.find(header.source);
                check(header.polarity == db::Polarity::Positive && it != bySource.end(), name + " 孔槽来源不一致");
                auto &d = *it->second;
                auto *s = v.find<db::SymbolDefinition>(line ? line->symbol_id : pad->symbol_id);
                check(s && s->decode_ok && s->shape == db::SymbolDefinition::Shape::Circle &&
                      s->width_mm == (line ? d.slot_width_mm : d.diameter_mm), name + " 孔槽尺寸冲突");
                if (line) sourceSlots.emplace(header.source, line->seg);
                else check(pad->location == d.location && pad->scale == 1, name + " 钻孔位置或比例冲突");
                bySource.erase(it);
            }
            continue;
        }
        if (type == LT::Rout) continue; // independently checked against profile above
        if (!present && !isCopper(type)) { omitted.append(name); continue; }
        check(present, name + " 缺少铜层图形");
        QString function, file;
        if (isCopper(type)) {
            check(numbers.count(id) > 0, name + " 不在叠层中");
            const int n = numbers.at(id);
            QString side = n == 1 ? "Top" : n == int(cu.size()) ? "Bot" : "Inr";
            function = QString("Copper,L%1,%2").arg(n).arg(side);
            file = QString("L%1-Copper-%2.gbr").arg(n,2,10,QChar('0')).arg(side);
        } else {
            check(type == LT::SolderMask || type == LT::SolderPaste || type == LT::SilkScreen,
                  name + " 无法确认制造用途，需人工核对");
            check(l.row > 0 && (l.row < cu.front().row || l.row > cu.back().row), name + " 表面层面别不明");
            QString side = l.row < cu.front().row ? "Top" : "Bot";
            QString role = type == LT::SolderMask ? "Soldermask" : type == LT::SolderPaste ? "Paste" : "Legend";
            function = role + "," + side;
            file = role + "-" + side + ".gbr";
        }
        check(functions.insert(function).second, name + " 同一制造用途存在多个图层");
        plan.push_back({id,file,function,name});
    }
    check(bySource.empty() && drillRecords == input.drills.size(), "钻孔源记录与加工实体数不一致");
    auto drills = io::drillFiles(input.drills, names, sourceSlots);
    plan.push_back({{},"Profile.gbr","Profile,NP","Profile"});
    QTemporaryDir temp(QDir(parent).filePath(".fab-XXXXXX"));
    check(temp.isValid(), "无法创建生产包临时目录");
    QDir dir(temp.path());
    QMap<QString,QByteArray> hashes;
    auto record = [&](const QString &name) {
        auto hash = digest(dir.filePath(name));
        hashes.insert(name,hash);
        files.append(QJsonObject{{"file",name},{"sha256",QString::fromLatin1(hash)}});
    };
    QJsonArray mapping;
    for (auto &a : plan) {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(std::filesystem::path(dir.filePath(a.file).toStdWString()), std::ios::binary);
        try { io::writeGerber(out, v, step, a.id, a.function.toStdString()); }
        catch (const std::exception &e) { throw std::runtime_error(a.source.toStdString()+" "+e.what()); }
        out.close();
        record(a.file);
        images.append(QJsonObject{{"Path",a.file},{"FileFunction",a.function},
            {"FilePolarity",a.function.startsWith("Soldermask,") ? "Negative" : "Positive"}});
        mapping.append(QJsonObject{{"source",a.source},{"file",a.file}});
    }
    for (const auto &f : drills) {
        auto file = text(f.name);
        save(dir.filePath(file), QByteArray::fromStdString(f.contents));
        record(file);
        nc.append(QJsonObject{{"file",file},{"plated",f.plating == db::Plating::Plated},
            {"from",f.from},{"to",f.to},{"holes",qint64(f.holes)},{"slots",qint64(f.slots)}});
    }
    QJsonObject job{{"Header",QJsonObject{{"GenerationSoftware",QJsonObject{{"Vendor","EasyDRC"},{"Application","EasyDRC"}}}}},
        {"GeneralSpecs",QJsonObject{{"LayerNumber",int(cu.size())}}},{"FilesAttributes",images}};
    save(dir.filePath("board.gbrjob"),QJsonDocument(job).toJson());
    record("board.gbrjob");
    QJsonObject report{{"step",text(def->name)}, {"revision",qint64(v.revision())}, {"source_sha256",text(v.sources().fingerprint())},
        {"dbu_nm",2},{"layer_stack",stack},{"image_map",mapping},{"not_exported",omitted},{"drill_files",nc},
        {"profile_width_mm",0.05},{"drill_format","Excellon metric absolute, finished diameters, G85 slots"},
        {"review","Verify stackup, finish, soldermask openings, profile and DFM with fabricator before release."},
        {"files",files}};
    save(dir.filePath("fabrication.json"),QJsonDocument(report).toJson());
    hashes.insert("fabrication.json",digest(dir.filePath("fabrication.json")));
    const auto archivePath = dir.filePath("board.zip");
    zipAndVerify(dir, archivePath, hashes);
    auto dest = QDir(parent).filePath("PCB-" + dir.dirName().right(6) + ".zip");
    check(QFile::rename(archivePath,dest), "无法发布 ZIP，请检查目录权限");
    return dest;
}
} // namespace easydrc::app

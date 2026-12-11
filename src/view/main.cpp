#include "canvas.hpp"
#include "layer_cache.hpp"
#include "io/odb_importer.hpp"
#include <QGuiApplication>
#include <QQuickView>
#include <QCommandLineParser>

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addPositionalArgument("job", "ODB++ directory or archive");
    parser.addOption({"step","Step name (defaults to the root step)", "name"});
    parser.addOption({"layer","Matrix layer name (defaults to the first populated signal layer)", "name"});
    parser.process(app);
    if (parser.positionalArguments().size() != 1) parser.showHelp(1);
    namespace edb = easydrc::db;
    using easydrc::view::Canvas;
    auto doc = std::make_shared<edb::PcbDocument>();
    auto path = std::filesystem::u8path(parser.positionalArguments().front().toUtf8().constData());
    auto result = std::filesystem::is_directory(path) ? easydrc::io::import_odb_directory(*doc,path)
                                                     : easydrc::io::import_odb_archive(*doc,path);
    if (!result.ok) { qCritical("%s",result.error.c_str()); return 1; }
    for (const auto& item : result.items)
        if (item.category == edb::RecordCategory::Symbol && !item.diagnostic.empty())
            qWarning("%s",item.diagnostic.c_str());
    auto view = doc->read();
    auto step = view.root_step();
    if (parser.isSet("step")) {
        step = {};
        if (auto ids = view.by_type(edb::EntityType::StepDefinition))
            for (auto id : *ids)
                if (view.find<edb::StepDefinition>(id)->name == parser.value("step").toStdString()) step = id;
    }
    auto* def = view.find<edb::StepDefinition>(step);
    if (!def) { qCritical("Unknown step"); return 1; }
    std::string layer;
    if (auto ids = view.by_type(edb::EntityType::LayerDefinition)) {
        for (auto id : *ids) {
            auto* ld = view.find<edb::LayerDefinition>(id);
            if (parser.isSet("layer")) {
                if (ld->name == parser.value("layer").toStdString()) { layer = ld->name; break; }
            } else if (view.by_layer(ld->name)) {
                if (layer.empty()) layer = ld->name;
                if (ld->matrix_type == "SIGNAL") { layer = ld->name; break; }
            }
        }
    }
    if (layer.empty()) { qCritical("No matching layer"); return 1; }
    qmlRegisterType<Canvas>("EasyDRC",1,0,"BoardLayer");
    QQuickView window;
    window.setColor(QColor("#182024"));
    window.setResizeMode(QQuickView::SizeRootObjectToView);
    window.setSource(QUrl("qrc:/pcb/Canvas.qml"));
    auto* canvas = qobject_cast<Canvas*>(window.rootObject());
    if (!canvas) return 1;
    canvas->bind(doc, step, layer);
    auto box = def->profile_bbox;
    if (box.empty()) {
        easydrc::view::LayerCache cache;
        cache.reset(view,step,layer);
        box = cache.bounds;
    }
    if (!box.empty()) {
        double w = (double(box.right())-box.left())*edb::kQ_MM;
        double h = (double(box.top())-box.bottom())*edb::kQ_MM;
        canvas->camera({edb::coord_to_mm(box.left())+w/2, edb::coord_to_mm(box.bottom())+h/2},
                       0.92*std::min(canvas->width()/std::max(0.01,w),canvas->height()/std::max(0.01,h)));
    }
    window.setTitle(QString::fromStdString(def->name+" / "+layer));
    window.show();
    return app.exec();
}

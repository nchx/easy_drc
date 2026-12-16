#include "view/canvas.hpp"
#include "view/layer_cache.hpp"
#include "io/odb_importer.hpp"
#include "odb_fixture.hpp"
#include "session/project_workspace.hpp"
#include "dfm/files.hpp"
#include "dfm/results_model.hpp"
#include "dfm/rule_editor.hpp"
#include "qml_types.hpp"
#include <QAbstractItemModel>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QQuickStyle>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <rhi/qrhi.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace edb = easydrc::db;
using easydrc::view::Canvas;

namespace {

class OffscreenBoard {
public:
    bool initialize() {
        window.setGeometry(QRect(QPoint(), size));
        window.setColor(Qt::black);
        if (!control.initialize())
            return false;
        rhi = control.rhi();
        if (!rhi)
            return false;
        color.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
            QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        depth.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size));
        if (!color->create() || !depth->create())
            return false;
        QRhiTextureRenderTargetDescription desc{QRhiColorAttachment(color.get())};
        desc.setDepthStencilBuffer(depth.get());
        target.reset(rhi->newTextureRenderTarget(desc));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        if (!target->create())
            return false;
        window.setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(target.get()));
        return true;
    }

    ~OffscreenBoard() {
        control.invalidate();
        window.setRenderTarget({});
    }

    QImage frame() {
        QCoreApplication::processEvents();
        control.polishItems();
        control.beginFrame();
        control.sync();
        control.render();
        QRhiReadbackResult pixels;
        auto* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(color.get()), &pixels);
        control.commandBuffer()->resourceUpdate(batch);
        control.endFrame();
        rhi->finish();
        const QImage image(reinterpret_cast<const uchar*>(pixels.data.constData()),
                           size.width(), size.height(), QImage::Format_RGBA8888);
        return rhi->isYUpInFramebuffer() ? image.flipped(Qt::Vertical) : image.copy();
    }

    const QSize size{400, 200};
    QQuickRenderControl control;
    QQuickWindow window{&control};

private:
    QRhi* rhi = nullptr;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiRenderBuffer> depth;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    std::unique_ptr<QRhiTextureRenderTarget> target;
};

int roleFor(const QAbstractItemModel* model, const QByteArray& name) {
    const auto roles = model->roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it)
        if (it.value() == name)
            return it.key();
    return -1;
}

QString modelText(const QAbstractItemModel* model, int row, const QByteArray& role) {
    if (!model || row < 0 || row >= model->rowCount())
        return {};
    const int key = roleFor(model, role);
    return model->index(row, 0).data(key >= 0 ? key : int(Qt::DisplayRole)).toString();
}

QString cellText(const QAbstractItemModel* model, int row, int column) {
    if (!model || row < 0 || row >= model->rowCount() || column < 0 || column >= model->columnCount())
        return {};
    return model->index(row, column).data(Qt::DisplayRole).toString();
}

QStringList catalogNames(easydrc::app::DfmRuleEditorModel* editor) {
    QStringList names;
    auto* model = editor->catalog();
    for (int row = 0; row < model->rowCount(); ++row)
        names << modelText(model, row, QByteArrayLiteral("name"));
    return names;
}

int ruleIndexFor(easydrc::app::DfmRuleEditorModel* editor, const QString& name) {
    auto* model = editor->catalog();
    for (int row = 0; row < model->rowCount(); ++row)
        if (modelText(model, row, QByteArrayLiteral("name")) == name)
            return row;
    return -1;
}

int layerIndexFor(easydrc::app::DfmRuleEditorModel* editor, const QString& name) {
    auto* model = editor->layers();
    for (int row = 0; row < model->rowCount(); ++row)
        if (modelText(model, row, QByteArrayLiteral("name")) == name)
            return row;
    return -1;
}

QString layerNameAt(easydrc::app::DfmRuleEditorModel* editor, int row) {
    return modelText(editor->layers(), row, QByteArrayLiteral("name"));
}

QStringList selectedLayerNames(easydrc::app::DfmRuleEditorModel* editor) {
    QStringList names;
    auto* model = editor->layers();
    const int role = roleFor(model, QByteArrayLiteral("selected"));
    if (role < 0)
        return names;
    for (int row = 0; row < model->rowCount(); ++row)
        if (model->index(row, 0).data(role).toBool())
            names << modelText(model, row, QByteArrayLiteral("name"));
    return names;
}

int columnContaining(const QAbstractTableModel* model, const QString& text) {
    for (int column = 0; column < model->columnCount(); ++column)
        if (model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString().contains(text))
            return column;
    return -1;
}

int scopeIndexOf(easydrc::app::DfmResultsModel* results, const QStringList& parts) {
    const auto scopes = results->scopes();
    for (int index = 0; index < scopes.size(); ++index) {
        const auto label = scopes.at(index).toMap().value(QStringLiteral("label")).toString();
        bool matches = true;
        for (const auto& part : parts)
            matches = matches && label.contains(part);
        if (matches)
            return index;
    }
    return -1;
}

QString pathString(const std::filesystem::path& path) {
    return QString::fromStdWString(path.wstring());
}

QQuickItem* visualItem(QQuickItem* root, const QString& name) {
    if (!root)
        return nullptr;
    if (root->objectName() == name)
        return root;
    for (auto* child : root->childItems())
        if (auto* found = visualItem(child, name))
            return found;
    return nullptr;
}

QByteArray readBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return QByteArray::fromStdString(contents);
}

} // namespace

TEST(Render, RealBoardLayersAccountForEveryFeature) {
    bool found = false;
    for (const auto* name : {"sailwind_nbiot-1", "rk3368_v1_0"}) {
        const auto root = fixture::repo_root() / "data" / name;
        if (!std::filesystem::is_directory(root)) continue;
        found = true;
        edb::PcbDocument doc;
        const auto result = easydrc::io::import_odb_directory(doc, root);
        ASSERT_TRUE(result.ok) << result.error;
        const auto view = doc.read();
        const auto* layers = view.by_type(edb::EntityType::LayerDefinition);
        ASSERT_NE(layers, nullptr);
        size_t features = 0, zero = 0, drawn = 0;
        for (auto id : *layers) {
            const auto* layer = view.find<edb::LayerDefinition>(id);
            if (!layer->valid || layer->matrix_type == edb::LayerType::Dielectric ||
                layer->matrix_context == edb::LayerContext::Misc) continue;
            const auto* refs = view.by_layer(view.root_step(), id);
            if (!refs) continue;
            SCOPED_TRACE(layer->name);
            const auto input = easydrc::view::readLayer(view, view.root_step(), layer->name);
            ASSERT_EQ(input.objects.size(), refs->size());
            size_t markers = 0;
            for (const auto& [ref, payload] : input.objects) {
                std::visit([&](const auto& item) {
                    using T = std::decay_t<decltype(item)>;
                    if constexpr (std::is_same_v<T, edb::Flash> || std::is_same_v<T, edb::LineStroke> ||
                                  std::is_same_v<T, edb::ArcStroke>) {
                        const auto& symbol = input.symbols.at(item.symbol_id);
                        if (symbol.name == "r0") ++markers;
                    }
                }, payload);
            }
            easydrc::view::LayerCache cache;
            cache.reset(input);
            EXPECT_TRUE(cache.diagnostics.empty());
            size_t instances = 0;
            for (const auto& draw : cache.draws()) {
                if (draw.exposure == easydrc::view::Exposure::Profile) continue;
                if (draw.page.mesh.valid()) EXPECT_FALSE(cache.meshes.at(draw.page.mesh).empty());
                instances += draw.count;
            }
            EXPECT_EQ(instances + markers, refs->size());
            features += refs->size();
            drawn += instances;
            zero += markers;
        }
        EXPECT_GT(drawn, 0u);
        std::cout << name << " features=" << features << " r0=" << zero << " drawn=" << drawn << '\n';
    }
    if (!found) GTEST_SKIP() << "optional board samples missing";
}

TEST(Render, StandardAperturesHaveVisibleMaterialAndClearGaps) {
    const auto root = fixture::make_f1("render_apertures");
    fixture::write_file(root/"steps"/"pcb"/"layers"/"top"/"features",
        "UNITS=MM\n$1 oval4000x2000\n$2 rect4000x4000xr1000\n$3 ths4000x2000x45x4x500\n$4 r0\n"
        "P 3 5 1 P 0 0;\nP 10 5 2 P 0 0;\nP 17 5 3 P 0 0;\nL 0 5 20 5 4 P 0;\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto result = easydrc::io::import_odb_directory(*doc, root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = doc->current_root_step();
    easydrc::view::LayerCache cache;
    cache.reset(easydrc::view::readLayer(doc->read(), step, "top"));
    EXPECT_TRUE(cache.diagnostics.empty());
    EXPECT_EQ(cache.meshes.size(), 3u);
    OffscreenBoard surface;
    ASSERT_TRUE(surface.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_NE(canvas, nullptr);
    canvas->setParentItem(surface.window.contentItem());
    canvas->setSize(surface.size);
    canvas->bind(doc, step, "top");
    canvas->camera(QPointF(10, 5), 20);
    surface.frame();
    const auto image = surface.frame();
    ASSERT_FALSE(image.isNull());
    EXPECT_GT(image.pixelColor(95, 100).red(), 150); // oval cap
    EXPECT_LT(image.pixelColor(97, 83).red(), 20);
    EXPECT_GT(image.pixelColor(230, 70).red(), 150);
    EXPECT_LT(image.pixelColor(238, 62).red(), 20); // rounded corner
    EXPECT_LT(image.pixelColor(340, 100).red(), 20); // thermal bore
    EXPECT_GT(image.pixelColor(370, 100).red(), 150); // annulus
    EXPECT_LT(image.pixelColor(361, 79).red(), 20); // 45 degree gap
}

TEST(Render, LayerPixelsAndInstanceUploads) {
    auto root = fixture::make_f1("render_f1");
    fixture::write_file(root/"symbols"/"ring"/"features",
        "UNITS=MM\nS P 0;\nOB -2 -2 I\nOS 2 -2\nOS 2 2\nOS -2 2\nOE\n"
        "OB -1 -1 H\nOS -1 1\nOS 1 1\nOS 1 -1\nOE\nSE\n");
    fixture::write_file(root/"steps"/"pcb"/"layers"/"top"/"features",
        "UNITS=MM\n$1 r1000\n$2 r3000\n$3 ring\n"
        "L 1 2 4 2 1 P 0;\nP 10 5 2 P 0 0;\nP 10 5 1 N 0 0;\n"
        "P 15 5 3 P 0 0;\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    auto result = easydrc::io::import_odb_directory(*doc,root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = doc->current_root_step();
    OffscreenBoard surface;
    ASSERT_TRUE(surface.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_NE(canvas, nullptr) << component.errorString().toStdString();
    canvas->setParentItem(surface.window.contentItem());
    canvas->setSize(surface.size);
    canvas->bind(doc, step, "top");
    canvas->camera(QPointF(10, 5), 20);
    const auto frame = [&surface] { return surface.frame(); };
    frame();
    auto image = frame();
    EXPECT_LT(image.pixelColor(200,100).red(),20); // clear after dark
    EXPECT_GT(image.pixelColor(222,100).red(),150);
    EXPECT_LT(image.pixelColor(300,100).red(),20); // custom aperture hole
    EXPECT_GT(image.pixelColor(331,100).red(),150);
    EXPECT_LT(image.pixelColor(120,160).red(),20);

    edb::Flash late;
    {
        const auto view = doc->read();
        for (auto ref : *view.by_layer("top")) {
            if (ref.type != edb::EntityType::Flash) continue;
            const auto* flash = view.find<edb::Flash>(ref.id);
            if (flash->header.polarity == edb::Polarity::Negative)
                late = *flash;
        }
    }
    ASSERT_TRUE(late.symbol_id.valid());
    late.header.polarity = edb::Polarity::Positive;
    late.header.draw_order = -1;
    late.header.source = {};
    ASSERT_TRUE(doc->insert(late).ok);
    EXPECT_GT(frame().pixelColor(200,100).red(),150); // Add after Clear
    ASSERT_TRUE(doc->undo().ok);
    EXPECT_LT(frame().pixelColor(200,100).red(),20);

    auto before = canvas->uploadedBytes();
    ASSERT_GT(before,0u);
    {
        auto aperture = *doc->read().find<edb::SymbolDefinition>(late.symbol_id);
        aperture.width_mm = aperture.height_mm = 2.0;
        ASSERT_TRUE(doc->modify(aperture).ok);
        EXPECT_LT(frame().pixelColor(216,100).red(),20);
        ASSERT_TRUE(doc->undo().ok);
        EXPECT_GT(frame().pixelColor(216,100).red(),150);
    }
    before = canvas->uploadedBytes();
    edb::LineStroke line;
    {
        const auto view = doc->read();
        const auto* ids = view.by_type(edb::EntityType::LineStroke);
        ASSERT_TRUE(ids && !ids->empty());
        line = *view.find<edb::LineStroke>(ids->front());
    }
    line.header.attributes = std::make_shared<const std::vector<edb::FeatureAttribute>>(
        std::vector<edb::FeatureAttribute>{{"reviewed", true}});
    ASSERT_TRUE(doc->modify(line).ok);
    frame();
    EXPECT_EQ(canvas->uploadedBytes(), before);
    line.seg = edb::Edge(line.seg.p1(),edb::Point(70000,20000));
    ASSERT_TRUE(doc->modify(line).ok);
    image = frame();
    EXPECT_GT(image.pixelColor(120,160).red(),150);
    EXPECT_EQ(canvas->uploadedBytes()-before,32u);
    before = canvas->uploadedBytes();
    canvas->pan(8,4);
    canvas->zoomAt(200,100,1.1);
    frame();
    EXPECT_EQ(canvas->uploadedBytes(),before);
    canvas->camera(QPointF(10,5),20);
    ASSERT_TRUE(doc->remove(line.header.id, edb::EntityType::LineStroke).ok);
    image = frame();
    EXPECT_LT(image.pixelColor(120,160).red(),20);
    EXPECT_EQ(canvas->uploadedBytes(),before);
    line.header.id = {};
    line.seg = edb::Edge(edb::Point(10000,80000),edb::Point(70000,80000));
    ASSERT_TRUE(doc->insert(line).ok);
    image = frame();
    EXPECT_GT(image.pixelColor(120,40).red(),150);
    EXPECT_LT(image.pixelColor(120,160).red(),20);
    EXPECT_EQ(canvas->uploadedBytes()-before,32u);
    edb::LayerDefinition top;
    {
        const auto view = doc->read();
        for (auto id : *view.by_type(edb::EntityType::LayerDefinition)) {
            const auto* layer = view.find<edb::LayerDefinition>(id);
            if (layer->name == "top") top = *layer;
        }
    }
    ASSERT_TRUE(top.header.id.valid());
    top.polarity = edb::Polarity::Negative;
    ASSERT_TRUE(doc->modify(top).ok);
    image = frame();
    EXPECT_GT(image.pixelColor(50,90).red(),150); // within profile, clear artwork
    EXPECT_LT(image.pixelColor(200,100).red(),20); // profile cutout
    EXPECT_LT(image.pixelColor(331,100).red(),20); // positive artwork is clear on negative film
}

TEST(Render, PanelRepeatsFlashWithTypedOccurrenceOverride) {
    const auto root = fixture::make_f2();
    edb::PcbDocument doc;
    ASSERT_TRUE(easydrc::io::import_odb_directory(doc, root).ok);
    const auto panel = doc.current_root_step();
    const auto capture = [&] {
        const auto view = doc.read();
        return easydrc::view::readLayer(view, panel, "top");
    };
    const auto flashPositions = [](easydrc::view::LayerCache& cache) {
        std::vector<double> positions;
        for (const auto& draw : cache.draws()) {
            const auto& page = cache.pages.at(draw.page);
            for (auto i = draw.first; i < draw.first + draw.count; ++i) {
                const auto& instance = page.instances[i];
                if (instance.kind == easydrc::view::Kind::Circle)
                    positions.push_back(draw.page.tileX * easydrc::view::LayerCache::tileMm + instance.ax);
            }
        }
        std::sort(positions.begin(), positions.end());
        return positions;
    };
    easydrc::view::LayerCache cache;
    auto input = capture();
    cache.reset(input);
    EXPECT_EQ(flashPositions(cache), (std::vector<double>{3, 33, 63, 93}));
    edb::StepInstance repeat;
    edb::EntityId flash;
    {
        const auto view = doc.read();
        repeat = *view.find<edb::StepInstance>(view.instances_of(panel)->front());
        for (auto ref : *view.by_layer("top"))
            if (ref.type == edb::EntityType::Flash)
                flash = ref.id;
    }
    ASSERT_TRUE(flash.valid());
    repeat.edits.push_back({flash, 1, 0, 10000, 0, 0, edb::EntityType::Flash});
    ASSERT_TRUE(doc.modify(repeat).ok);
    input = capture();
    cache.reset(input);
    EXPECT_EQ(flashPositions(cache), (std::vector<double>{3, 34, 63, 93}));
}


TEST(Render, LayerPanelVisibilityComposesIndependentFilms) {
    const auto root = fixture::make_f1("render_multilayer");
    // Keep a mixed-case matrix name so the renderer must use the model's source key.
    auto matrix = fixture::f1_matrix();
    matrix.replace(matrix.find("NAME=bot"), 8, "NAME=BOT");
    fixture::write_file(root / "matrix" / "matrix", matrix);
    const auto layers = root / "steps" / "pcb" / "layers";
    fixture::write_file(layers / "top" / "features",
        "UNITS=MM\n$1 r1000\n$2 r3000\n"
        "P 4 5 2 P 0 0;\nP 4 5 1 N 0 0;\nP 12 5 2 P 0 0;\n");
    fixture::write_file(layers / "bot" / "features",
        "UNITS=MM\n$1 r1000\nP 4 5 1 P 0 0;\nP 16 5 1 P 0 0;\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*doc, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    const auto revision = doc->current_revision();
    auto* model = session.layers();
    const int top = model->rowOf("top"), bottom = model->rowOf("BOT");
    ASSERT_GE(top, 0);
    ASSERT_GE(bottom, 0);
    const auto checked = [model](int row) {
        return model->data(model->index(row), easydrc::app::LayerListModel::VisibleRole).toBool();
    };

    OffscreenBoard surface;
    ASSERT_TRUE(surface.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/app/qml/panels/CanvasView.qml"));
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {"session", QVariant::fromValue(&session)}
    }));
    auto* viewport = qobject_cast<QQuickItem*>(object.get());
    ASSERT_NE(viewport, nullptr) << component.errorString().toStdString();
    viewport->setParentItem(surface.window.contentItem());
    viewport->setSize(surface.size);
    auto* camera = qobject_cast<Canvas*>(viewport->property("board").value<QObject*>());
    ASSERT_NE(camera, nullptr);
    session.attachCanvas(camera);
    camera->camera(QPointF(10, 5), 20);
    const auto pixel = [](const QImage& image, int x) { return image.pixelColor(x, 100); };
    const auto topColor = model->data(model->index(top), easydrc::app::LayerListModel::ColorRole).value<QColor>();
    const auto bottomColor = model->data(model->index(bottom), easydrc::app::LayerListModel::ColorRole).value<QColor>();

    surface.frame();
    auto image = surface.frame();
    ASSERT_FALSE(image.isNull());
    EXPECT_TRUE(checked(top));
    EXPECT_FALSE(checked(bottom));
    EXPECT_EQ(pixel(image, 240), topColor);
    EXPECT_EQ(pixel(image, 320), QColor(Qt::black));

    session.setLayerVisible(bottom, true);
    image = surface.frame();
    EXPECT_EQ(pixel(image, 240), topColor);
    EXPECT_EQ(pixel(image, 320), bottomColor);
    EXPECT_EQ(pixel(image, 80), bottomColor); // A clear on top reveals bottom artwork.
    session.activateLayer(bottom);
    EXPECT_EQ(session.activeLayer(), "BOT");
    EXPECT_EQ(pixel(surface.frame(), 240), topColor);

    session.setLayerVisible(top, false);
    image = surface.frame();
    EXPECT_EQ(pixel(image, 240), QColor(Qt::black));
    EXPECT_EQ(pixel(image, 320), bottomColor);
    session.invertLayers();
    image = surface.frame();
    EXPECT_EQ(pixel(image, 240), topColor);
    EXPECT_EQ(pixel(image, 320), QColor(Qt::black));

    session.showAllLayers();
    image = surface.frame();
    EXPECT_EQ(pixel(image, 240), topColor);
    EXPECT_EQ(pixel(image, 320), bottomColor);
    session.hideAllLayers();
    image = surface.frame();
    EXPECT_EQ(pixel(image, 240), QColor(Qt::black));
    EXPECT_EQ(pixel(image, 320), QColor(Qt::black));
    EXPECT_EQ(camera->center(), QPointF(10, 5));
    EXPECT_DOUBLE_EQ(camera->zoom(), 20);
    EXPECT_EQ(doc->current_revision(), revision);
}

TEST(Render, MiscDocumentLayerRemainsInPanel) {
    const auto root = fixture::make_f1("render_document_layer");
    auto matrix = fixture::f1_matrix();
    matrix += "LAYER {\nNAME=drill.doc\nROW=20\nCONTEXT=MISC\nTYPE=DOCUMENT\n"
              "POLARITY=POSITIVE\n}\n";
    fixture::write_file(root / "matrix" / "matrix", matrix);
    fixture::write_file(root / "steps" / "pcb" / "layers" / "drill.doc" / "features",
        "UNITS=MM\n$1 r1000\nP 10 5 1 P 0 8 0;\n");

    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, root).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    auto* model = session.layers();
    const int document = model->rowOf("drill.doc");
    ASSERT_GE(document, 0);
    EXPECT_EQ(model->data(model->index(document), easydrc::app::LayerListModel::TypeRole).toString(),
              "DOCUMENT");
    EXPECT_EQ(model->data(model->index(document), easydrc::app::LayerListModel::CountRole).toInt(), 1);
}


TEST(Dfm, RuleEditorModelEditsAndSavesRules) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-rule-editor");
    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);
    auto* editor = session->ruleEditor();
    ASSERT_NE(editor, nullptr);

    editor->beginEdit();
    const auto names = catalogNames(editor);
    ASSERT_EQ(names.size(), int(easydrc::dfm::library().size()));
    for (size_t index = 0; index < easydrc::dfm::library().size(); ++index)
        EXPECT_EQ(names.at(int(index)), QString::fromStdString(easydrc::dfm::library()[index].name));

    EXPECT_TRUE(editor->selectRuleByName(QStringLiteral("最小铜宽")));
    EXPECT_EQ(editor->currentRule(), ruleIndexFor(editor, QStringLiteral("最小铜宽")));
    EXPECT_TRUE(editor->selectRuleByName(QStringLiteral("R2D-002")));
    EXPECT_EQ(editor->currentRule(), ruleIndexFor(editor, QStringLiteral("最小铜间距")));
    EXPECT_FALSE(editor->selectRuleByName(QStringLiteral("不存在的规则")));

    editor->newGroup();
    const int copper = ruleIndexFor(editor, QStringLiteral("最小铜间距"));
    ASSERT_GE(copper, 0);
    const int enabledRole = roleFor(editor->catalog(), QByteArrayLiteral("enabled"));
    ASSERT_GE(enabledRole, 0);
    EXPECT_FALSE(editor->catalog()->index(copper, 0).data(enabledRole).toBool());
    editor->setRuleEnabled(copper, true);
    EXPECT_TRUE(editor->catalog()->index(copper, 0)
                    .data(roleFor(editor->catalog(), QByteArrayLiteral("enabled")))
                    .toBool());
    editor->setGroupName(QStringLiteral("顶层间距"));
    editor->clearLayers();

    EXPECT_FALSE(editor->save());
    EXPECT_TRUE(editor->error());
    EXPECT_EQ(editor->focusField(), QStringLiteral("layers"));

    const int top = layerIndexFor(editor, QStringLiteral("top"));
    ASSERT_GE(top, 0);
    editor->setLayerChecked(top, true);
    editor->setRed(QStringLiteral("0.14"));
    ASSERT_TRUE(editor->save()) << editor->message().toStdString();

    auto& controller = session->dfmController();
    const auto& group = controller.group();
    EXPECT_EQ(QString::fromStdString(group.name), QStringLiteral("顶层间距"));
    ASSERT_EQ(group.entries.size(), 1u);
    const auto& entry = group.entries.front();
    EXPECT_EQ(entry.id, std::string("R2D-002"));
    EXPECT_EQ(entry.layer, std::string("top"));
    EXPECT_EQ(entry.step, std::string("pcb"));
    EXPECT_TRUE(entry.enabled);
    EXPECT_FALSE(entry.key.empty());
    EXPECT_DOUBLE_EQ(entry.bands.red, 1400.0);
    EXPECT_EQ(group.revision, 1u);
    EXPECT_FALSE(editor->error());
}

TEST(Dfm, RuleEditorModelImportsExportsAndConfirms) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-rule-transfer");
    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* editor = workspace.currentSession()->ruleEditor();
    ASSERT_NE(editor, nullptr);

    editor->newGroup();
    editor->setGroupName(QStringLiteral("导出规则"));
    const int copper = ruleIndexFor(editor, QStringLiteral("最小铜间距"));
    ASSERT_GE(copper, 0);
    editor->setRuleEnabled(copper, true);
    editor->clearLayers();
    const int top = layerIndexFor(editor, QStringLiteral("top"));
    ASSERT_GE(top, 0);
    editor->setLayerChecked(top, true);
    editor->setRed(QStringLiteral("0.13"));

    const auto exportedPath = path / "exported-rules.json";
    editor->exportToUrl(QUrl::fromLocalFile(pathString(exportedPath)));
    ASSERT_FALSE(editor->error()) << editor->message().toStdString();
    ASSERT_TRUE(std::filesystem::is_regular_file(exportedPath));
    ASSERT_GT(std::filesystem::file_size(exportedPath), 0u);

    QString notice;
    const auto exported = decode(readBytes(exportedPath), notice);
    EXPECT_EQ(QString::fromStdString(exported.name), QStringLiteral("导出规则"));
    ASSERT_EQ(exported.entries.size(), 1u);
    EXPECT_EQ(exported.entries.front().id, std::string("R2D-002"));
    EXPECT_EQ(exported.entries.front().layer, std::string("top"));
    EXPECT_DOUBLE_EQ(exported.entries.front().bands.red, 1300.0);

    editor->newGroup();
    editor->importFromUrl(QUrl::fromLocalFile(pathString(exportedPath)));
    ASSERT_FALSE(editor->error()) << editor->message().toStdString();
    EXPECT_TRUE(editor->importNeedsConfirmation());

    bool confirmationRequested = false;
    bool saved = false;
    QObject::connect(editor, &DfmRuleEditorModel::confirmationRequired, editor,
                     [&] { confirmationRequested = true; });
    QObject::connect(editor, &DfmRuleEditorModel::saved, editor, [&] { saved = true; });
    EXPECT_FALSE(editor->save());
    EXPECT_TRUE(confirmationRequested);
    EXPECT_FALSE(saved);
    ASSERT_TRUE(editor->confirmSave()) << editor->message().toStdString();
    EXPECT_TRUE(saved);
    EXPECT_FALSE(editor->importNeedsConfirmation());
    ASSERT_EQ(workspace.currentSession()->dfmController().group().entries.size(), 1u);

    auto legacy = decode(
        QByteArray(R"({"schema":"easydrc.rule-group/1.0","name":"legacy","entries":[{"id":"R2D-002","version":"2.0.0","layer":"top","step":"pcb","enabled":true,"parameters":{"red_mm":0.11}}]})"),
        notice);
    EXPECT_FALSE(notice.isEmpty());
    EXPECT_EQ(legacy.entries.at(0).version, std::string("3.0.0"));
    EXPECT_DOUBLE_EQ(legacy.entries.at(0).bands.red, 1100.0);
    EXPECT_THROW(decode(QByteArray(R"({"nodes":[]})"), notice), std::runtime_error);
}

TEST(Dfm, RuleEditorModelSupportsMultiLayerAndPairScopes) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-scopes");
    fixture::write_file(path / "steps/pcb/layers/bot/features",
                        "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\n");
    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* session = workspace.currentSession();
    auto* editor = session->ruleEditor();
    ASSERT_NE(editor, nullptr);

    editor->newGroup();
    const int copper = ruleIndexFor(editor, QStringLiteral("最小铜间距"));
    ASSERT_GE(copper, 0);
    editor->setRuleEnabled(copper, true);
    editor->clearLayers();
    const int top = layerIndexFor(editor, QStringLiteral("top"));
    ASSERT_GE(top, 0);
    editor->setLayerChecked(top, true);
    editor->setRed(QStringLiteral("0.14"));

    editor->addScope();
    ASSERT_EQ(editor->scopes().size(), 2);
    EXPECT_EQ(selectedLayerNames(editor), QStringList{QStringLiteral("bot")});
    editor->setRed(QStringLiteral("0.12"));
    editor->selectScope(0);
    EXPECT_EQ(editor->red(), QStringLiteral("0.14"));
    EXPECT_EQ(selectedLayerNames(editor), QStringList{QStringLiteral("top")});
    editor->selectScope(1);
    EXPECT_EQ(editor->red(), QStringLiteral("0.12"));
    EXPECT_EQ(selectedLayerNames(editor), QStringList{QStringLiteral("bot")});

    const int smd = ruleIndexFor(editor, QStringLiteral("SMD 间距"));
    ASSERT_GE(smd, 0);
    editor->setRuleEnabled(smd, true);
    editor->clearLayers();
    editor->selectAllLayers();
    editor->setAllowEmpty(true);
    EXPECT_GE(selectedLayerNames(editor).size(), 2);
    editor->setGroupName(QStringLiteral("双层板检查"));
    ASSERT_TRUE(editor->save()) << editor->message().toStdString();

    auto& controller = session->dfmController();
    const auto& entries = controller.group().entries;
    ASSERT_EQ(entries.size(), 3u);
    const easydrc::dfm::Entry* topEntry = nullptr;
    const easydrc::dfm::Entry* botEntry = nullptr;
    const easydrc::dfm::Entry* pairEntry = nullptr;
    for (const auto& entry : entries) {
        if (entry.id == "R2D-002" && entry.layer == "top")
            topEntry = &entry;
        else if (entry.id == "R2D-002" && entry.layer == "bot")
            botEntry = &entry;
        else if (entry.id == "R2D-011")
            pairEntry = &entry;
    }
    ASSERT_NE(topEntry, nullptr);
    ASSERT_NE(botEntry, nullptr);
    ASSERT_NE(pairEntry, nullptr);
    EXPECT_NE(topEntry->key, botEntry->key);
    EXPECT_DOUBLE_EQ(topEntry->bands.red, 1400.0);
    EXPECT_DOUBLE_EQ(botEntry->bands.red, 1200.0);
    EXPECT_TRUE(pairEntry->layer.empty());
    EXPECT_TRUE(pairEntry->enabled);

    controller.start();
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }, 30000));
    ASSERT_FALSE(controller.history().empty());
    const auto record = controller.history().back();
    ASSERT_TRUE(record->complete);
    const auto pairRule = std::find_if(record->rules.begin(), record->rules.end(),
                                       [](const easydrc::dfm::RuleResult& rule) {
                                           return rule.entry.id == "R2D-011";
                                       });
    ASSERT_NE(pairRule, record->rules.end());
    ASSERT_EQ(pairRule->layers.size(), 2u);
    EXPECT_TRUE(std::any_of(pairRule->layers.begin(), pairRule->layers.end(),
                            [](const easydrc::dfm::LayerResult& layer) { return layer.layer == "top"; }));
    EXPECT_TRUE(std::any_of(pairRule->layers.begin(), pairRule->layers.end(),
                            [](const easydrc::dfm::LayerResult& layer) { return layer.layer == "bot"; }));
}

TEST(Dfm, RuleEditorModelSelectsManyLayers) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-many-layers");
    auto matrix = fixture::f1_matrix();
    for (int index = 1; index <= 10; ++index) {
        const auto name = "internal_copper_layer_" + std::to_string(index);
        matrix += "LAYER {\nNAME=" + name + "\nROW=" + std::to_string(index + 3) +
                  "\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n";
        fixture::write_file(path / "steps/pcb/layers" / name / "features", fixture::f1_top_features());
    }
    fixture::write_file(path / "matrix/matrix", matrix);

    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* editor = workspace.currentSession()->ruleEditor();
    ASSERT_NE(editor, nullptr);
    editor->newGroup();
    const int copper = ruleIndexFor(editor, QStringLiteral("最小铜间距"));
    ASSERT_GE(copper, 0);
    editor->setRuleEnabled(copper, true);
    ASSERT_EQ(editor->layers()->rowCount(), 12);
    editor->selectAllLayers();
    EXPECT_EQ(selectedLayerNames(editor).size(), 12);

    const int last = editor->layers()->rowCount() - 1;
    const auto deselected = layerNameAt(editor, last);
    ASSERT_FALSE(deselected.isEmpty());
    editor->setLayerChecked(last, false);
    EXPECT_EQ(selectedLayerNames(editor).size(), 11);
    EXPECT_TRUE(editor->layerCountText().contains(QStringLiteral("11 / 12")));
    editor->setGroupName(QStringLiteral("多铜层检查"));
    ASSERT_TRUE(editor->save()) << editor->message().toStdString();

    const auto& entries = workspace.currentSession()->dfmController().group().entries;
    ASSERT_EQ(entries.size(), 11u);
    EXPECT_TRUE(std::none_of(entries.begin(), entries.end(),
                             [&](const easydrc::dfm::Entry& entry) {
                                 return entry.layer == deselected.toStdString();
                             }));
    EXPECT_TRUE(std::any_of(entries.begin(), entries.end(),
                            [](const easydrc::dfm::Entry& entry) {
                                return entry.layer.find("internal_copper_layer_") == 0;
                            }));
}

TEST(Dfm, ResultsModelFiltersSortsLocatesAndExports) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-results");
    fixture::write_file(path / "steps/pcb/layers/top/features",
                        "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\nP 6.1 5 1 P 0 0;\n");
    fixture::write_file(path / "steps/pcb/layers/bot/features",
                        "UNITS=MM\n$1 r1000\n@0 .smd\n"
                        "P 5 5 1 P 0 0;0;ID=1\nP 6.18 5 1 P 0 0;0;ID=2\n");

    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* session = workspace.currentSession();
    auto* editor = session->ruleEditor();
    ASSERT_NE(editor, nullptr);
    editor->newGroup();
    const int copper = ruleIndexFor(editor, QStringLiteral("最小铜间距"));
    const int smd = ruleIndexFor(editor, QStringLiteral("SMD 间距"));
    ASSERT_GE(copper, 0);
    ASSERT_GE(smd, 0);
    editor->setRuleEnabled(copper, true);
    editor->clearLayers();
    const int top = layerIndexFor(editor, QStringLiteral("top"));
    ASSERT_GE(top, 0);
    editor->setLayerChecked(top, true);
    editor->setRed(QStringLiteral("0.14"));
    editor->setRuleEnabled(smd, true);
    editor->selectAllLayers();
    editor->setGroupName(QStringLiteral("结果模型检查"));
    ASSERT_TRUE(editor->save()) << editor->message().toStdString();

    auto& controller = session->dfmController();
    controller.start();
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }, 30000));
    ASSERT_EQ(controller.history().size(), 1u);
    auto* results = session->results();
    ASSERT_NE(results, nullptr);
    results->refresh();
    ASSERT_EQ(results->histories().size(), 1);
    EXPECT_EQ(results->historyIndex(), 0);
    EXPECT_GE(scopeIndexOf(results, {QStringLiteral("最小铜间距"), QStringLiteral("top")}), 0);
    EXPECT_GE(scopeIndexOf(results, {QStringLiteral("SMD 间距"), QStringLiteral("bot")}), 0);

    auto* findings = results->findings();
    ASSERT_NE(findings, nullptr);
    results->setFilterIndex(1);
    ASSERT_GE(findings->rowCount(), 2);
    results->setFilterIndex(3);
    EXPECT_EQ(findings->rowCount(), 1);
    results->setFilterIndex(1);
    ASSERT_GE(findings->rowCount(), 2);

    const int measured = columnContaining(findings, QStringLiteral("实测"));
    ASSERT_GE(measured, 0);
    const auto measuredValues = [&] {
        std::vector<double> values;
        for (int row = 0; row < findings->rowCount(); ++row) {
            bool ok = false;
            const double value = cellText(findings, row, measured).toDouble(&ok);
            EXPECT_TRUE(ok);
            if (ok)
                values.push_back(value);
        }
        return values;
    };
    results->sortFindings(measured, true);
    auto values = measuredValues();
    ASSERT_EQ(values.size(), size_t(findings->rowCount()));
    EXPECT_TRUE(std::is_sorted(values.begin(), values.end()));
    results->sortFindings(measured, false);
    values = measuredValues();
    EXPECT_TRUE(std::is_sorted(values.rbegin(), values.rend()));
    results->sortFindings(measured, true);

    const int layerColumn = columnContaining(findings, QStringLiteral("图层"));
    ASSERT_GE(layerColumn, 0);
    const auto firstLayer = cellText(findings, 0, layerColumn);
    ASSERT_FALSE(firstLayer.isEmpty());
    session->clearMarker();
    results->locateRow(0);
    EXPECT_FALSE(session->marker().isEmpty());
    EXPECT_EQ(session->activeLayer(), firstLayer);
    EXPECT_EQ(session->marker().value(QStringLiteral("kind")).toString(), QStringLiteral("间距"));

    const int topScope = scopeIndexOf(results, {QStringLiteral("最小铜间距"), QStringLiteral("top")});
    ASSERT_GT(topScope, 0);
    results->setScopeIndex(topScope);
    EXPECT_TRUE(results->minimumVisible());
    EXPECT_TRUE(results->minimumEnabled());
    session->clearMarker();
    results->locateMinimum();
    EXPECT_FALSE(session->marker().isEmpty());

    const auto exportPath = path / "dfm-results.json";
    results->exportToUrl(QUrl::fromLocalFile(pathString(exportPath)));
    ASSERT_TRUE(results->lastError().isEmpty()) << results->lastError().toStdString();
    ASSERT_TRUE(std::filesystem::is_regular_file(exportPath));
    const auto report = QJsonDocument::fromJson(readBytes(exportPath)).object();
    EXPECT_EQ(report.value(QStringLiteral("schema")).toString(), QStringLiteral("easydrc.dfm-report/2.0"));
    EXPECT_EQ(report.value(QStringLiteral("run")).toInt(), 1);
    EXPECT_EQ(report.value(QStringLiteral("rules")).toArray().size(), 2);

    editor->beginEdit();
    ASSERT_TRUE(editor->save()) << editor->message().toStdString();
    controller.start();
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }, 30000));
    results->refresh();
    EXPECT_EQ(results->histories().size(), 2);
    EXPECT_EQ(results->historyIndex(), 0);
}

TEST(Workspace, KeepsProjectsTabsAndPanelStateInSync) {
    using easydrc::app::ProjectWorkspace;
    const auto pathA = fixture::make_f1("workspace_state_a");
    const auto pathB = fixture::make_f1("workspace_state_b");
    const auto sourceA = pathString(pathA);
    const auto sourceB = pathString(pathB);

    ProjectWorkspace workspace;
    EXPECT_EQ(workspace.activePanel(), QStringLiteral("工程"));
    EXPECT_TRUE(workspace.leftDockVisible());
    EXPECT_FALSE(workspace.outputVisible());
    EXPECT_EQ(workspace.outputTab(), ProjectWorkspace::LogTab);
    workspace.setActivePanel(QStringLiteral("无效"));
    EXPECT_EQ(workspace.activePanel(), QStringLiteral("工程"));
    workspace.setActivePanel(QStringLiteral("图层"));
    EXPECT_EQ(workspace.activePanel(), QStringLiteral("图层"));
    workspace.setActivePanel(QStringLiteral("工程"));

    ASSERT_TRUE(workspace.openProject(sourceA).isEmpty());
    auto* first = workspace.currentSession();
    ASSERT_NE(first, nullptr);
    ASSERT_TRUE(workspace.openProject(sourceB).isEmpty());
    auto* second = workspace.currentSession();
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);
    EXPECT_EQ(workspace.projectCount(), 2);
    EXPECT_EQ(workspace.activeIndex(), 1);
    ASSERT_EQ(workspace.projects().size(), 2);
    EXPECT_FALSE(workspace.projects().at(0).toMap().value(QStringLiteral("path")).toString().isEmpty());
    EXPECT_EQ(workspace.sessionAt(0), first);
    EXPECT_EQ(workspace.sessionAt(1), second);
    auto* projectsTree = workspace.projectsTree();
    ASSERT_NE(projectsTree, nullptr);
    ASSERT_GE(projectsTree->rowCount(), 2);
    EXPECT_EQ(modelText(projectsTree, 0, QByteArrayLiteral("label")), first->jobName());
    EXPECT_FALSE(projectsTree->index(0).data(easydrc::app::WorkspaceTreeModel::ProjectActiveRole).toBool());
    EXPECT_EQ(modelText(projectsTree, 1, QByteArrayLiteral("label")), second->jobName());
    EXPECT_TRUE(projectsTree->index(1).data(easydrc::app::WorkspaceTreeModel::ProjectActiveRole).toBool());
    projectsTree->toggle(0);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_EQ(workspace.currentSession(), first);
    workspace.activateProject(1);

    ASSERT_TRUE(workspace.openProject(sourceA + QStringLiteral("/.")).isEmpty());
    EXPECT_EQ(workspace.projectCount(), 2);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_EQ(workspace.currentSession(), first);

    workspace.activateProject(1);
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_EQ(workspace.currentSession(), second);
    workspace.closeProject(0);
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_EQ(workspace.currentSession(), second);

    ASSERT_TRUE(workspace.openProject(sourceA).isEmpty());
    EXPECT_EQ(workspace.projectCount(), 2);
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_NE(workspace.currentSession(), nullptr);
    workspace.showOutput(ProjectWorkspace::ResultsTab);
    EXPECT_TRUE(workspace.outputVisible());
    EXPECT_EQ(workspace.outputTab(), ProjectWorkspace::ResultsTab);
    workspace.showOutput(ProjectWorkspace::LogTab);
    EXPECT_TRUE(workspace.outputVisible());
    EXPECT_EQ(workspace.outputTab(), ProjectWorkspace::LogTab);
    workspace.setLeftDockVisible(false);
    EXPECT_FALSE(workspace.leftDockVisible());

    workspace.closeProject(1);
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_EQ(workspace.currentSession(), second);
    EXPECT_TRUE(workspace.outputVisible());
    EXPECT_EQ(workspace.outputTab(), ProjectWorkspace::LogTab);
    workspace.closeProject(0);
    EXPECT_EQ(workspace.projectCount(), 0);
    EXPECT_EQ(workspace.activeIndex(), -1);
    EXPECT_FALSE(workspace.currentSession()->hasProject());
    EXPECT_FALSE(workspace.outputVisible());
}

TEST(Workspace, ClosingBusyProjectDoesNotEmitAfterDestruction) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("workspace_busy_close");

    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

    int ruleSignals = 0;
    QObject::connect(session, &easydrc::app::ProjectSession::ruleChanged,
                     &workspace, [&] { ++ruleSignals; });
    session->dfmController().start();
    ASSERT_TRUE(session->dfmController().busy());

    workspace.closeProject(0);
    const int signalsAfterClose = ruleSignals;
    QTest::qWait(400);
    EXPECT_EQ(ruleSignals, signalsAfterClose);
    EXPECT_EQ(workspace.projectCount(), 0);
}

TEST(Dfm, ModelOperationsEmitChangedOnce) {
    using easydrc::app::DfmResultsModel;
    using easydrc::app::DfmRuleEditorModel;

    DfmResultsModel results(nullptr);
    QSignalSpy resultsChanged(&results, &DfmResultsModel::changed);
    results.setFilterIndex(1);
    EXPECT_EQ(resultsChanged.count(), 1);
    results.setFilterIndex(1);
    EXPECT_EQ(resultsChanged.count(), 1);

    DfmRuleEditorModel editor(nullptr);
    QSignalSpy editorChanged(&editor, &DfmRuleEditorModel::changed);
    editor.setGroupName(QStringLiteral("通知测试"));
    EXPECT_EQ(editorChanged.count(), 1);
    editor.setGroupName(QStringLiteral("通知测试"));
    EXPECT_EQ(editorChanged.count(), 1);
}

TEST(Shell, OpensOdbDirectoryWhenSystemTempIsUnavailable) {
    const auto job = fixture::make_f1("workspace_temp_fallback");
    const auto features = job / "steps/pcb/layers/top/features";
    const std::string original = "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0\n";
    fixture::write_file(features, original);
    const auto invalidTemp = job / "matrix/matrix";
    const auto tempPath = QString::fromStdWString(invalidTemp.wstring()).toLocal8Bit();
    const char* const tempVariables[] = {"TMPDIR", "TEMP", "TMP"};
    const QByteArray previous[] = {qgetenv("TMPDIR"), qgetenv("TEMP"), qgetenv("TMP")};
    const bool oldTestMode = QStandardPaths::isTestModeEnabled();
    const auto restore = qScopeGuard([&] {
        for (size_t index = 0; index < std::size(tempVariables); ++index) {
            if (previous[index].isNull())
                qunsetenv(tempVariables[index]);
            else
                qputenv(tempVariables[index], previous[index]);
        }
        QStandardPaths::setTestModeEnabled(oldTestMode);
    });
    for (const char* variable : tempVariables)
        ASSERT_TRUE(qputenv(variable, tempPath));
    QStandardPaths::setTestModeEnabled(true);
    std::error_code tempError;
    static_cast<void>(std::filesystem::temp_directory_path(tempError));
    ASSERT_TRUE(tempError);

    easydrc::app::ProjectWorkspace workspace;
    const auto error = workspace.openProject(pathString(job));
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(readBytes(features).toStdString(), original);
}

TEST(Shell, QmlShellLoadsPureQmlStructure) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("pure-qml-shell");
    const auto secondPath = fixture::make_f1("pure-qml-shell-second");
    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    ASSERT_TRUE(workspace.openProject(pathString(secondPath)).isEmpty());

    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/app/qml/Shell.qml")));
    if (component.isLoading())
        ASSERT_TRUE(QTest::qWaitFor([&] { return !component.isLoading(); }, 30000));
    ASSERT_FALSE(component.isError()) << component.errorString().toStdString();
    std::unique_ptr<QObject> object(component.createWithInitialProperties(
        {{QStringLiteral("workspace"), QVariant::fromValue(&workspace)}}));
    ASSERT_NE(object, nullptr) << component.errorString().toStdString();
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    ASSERT_NE(window, nullptr);
    QCoreApplication::processEvents();

    EXPECT_EQ(window->objectName(), QStringLiteral("easyDrcWindow"));
    EXPECT_TRUE(window->property("workspace").isValid());
    const char* const objectNames[] = {
        "projectDock",      "outputDock",       "documentArea",     "documentTabs",
        "dfmManager",       "dfmResults",       "displayUnit",      "closeProject",
        "fileMenu",         "viewMenu",         "helpMenu",         "openDirectory",
        "projectDockAction", "outputDockAction", "outputTabs",       "dfmFindings",
        "documentViews",    "layerPanel",
    };
    for (const char* name : objectNames)
        EXPECT_NE(window->findChild<QObject*>(name), nullptr) << name;
    auto* viewRepeater = window->findChild<QObject*>(QStringLiteral("documentViewRepeater"));
    ASSERT_NE(viewRepeater, nullptr);
    EXPECT_EQ(viewRepeater->property("count").toInt(), 2);
    auto* documentViews = window->findChild<QObject*>(QStringLiteral("documentViews"));
    ASSERT_NE(documentViews, nullptr);
    EXPECT_EQ(documentViews->property("columns").toInt(), 2);

    auto* documentTabs = window->findChild<QObject*>(QStringLiteral("documentTabs"));
    ASSERT_NE(documentTabs, nullptr);
    EXPECT_EQ(documentTabs->property("count").toInt(), 2);
    EXPECT_EQ(documentTabs->property("currentIndex").toInt(), 1);

    auto* firstSession = workspace.sessionAt(0);
    auto* secondSession = workspace.sessionAt(1);
    ASSERT_NE(firstSession, nullptr);
    ASSERT_NE(secondSession, nullptr);
    auto* documentViewLayout = qobject_cast<QQuickItem*>(documentViews);
    ASSERT_NE(documentViewLayout, nullptr);
    QQuickItem* firstView = nullptr;
    QQuickItem* secondView = nullptr;
    Canvas* firstBoard = nullptr;
    Canvas* secondBoard = nullptr;
    for (auto* host : documentViewLayout->childItems()) {
        auto* view = visualItem(host, QStringLiteral("documentView_0"));
        if (!view)
            view = visualItem(host, QStringLiteral("documentView_1"));
        if (!view)
            continue;
        auto* session = view->property("session").value<easydrc::app::ProjectSession*>();
        auto* board = qobject_cast<Canvas*>(visualItem(view, QStringLiteral("boardCamera")));
        ASSERT_NE(board, nullptr);
        if (session == firstSession) {
            firstView = view;
            firstBoard = board;
        } else if (session == secondSession) {
            secondView = view;
            secondBoard = board;
        }
    }
    ASSERT_NE(firstView, nullptr);
    ASSERT_NE(secondView, nullptr);
    EXPECT_TRUE(firstSession->canvasAttached());
    EXPECT_TRUE(secondSession->canvasAttached());

    ASSERT_NE(firstBoard, nullptr);
    ASSERT_NE(secondBoard, nullptr);
    firstBoard->camera(QPointF(5, 5), 20);
    secondBoard->camera(QPointF(15, 5), 10);
    firstBoard->setMirrored(true);
    EXPECT_DOUBLE_EQ(firstBoard->zoom(), 20);
    EXPECT_DOUBLE_EQ(secondBoard->zoom(), 10);
    EXPECT_TRUE(firstBoard->mirrored());
    EXPECT_FALSE(secondBoard->mirrored());

    const int firstTop = firstSession->layers()->rowOf("top");
    const int secondTop = secondSession->layers()->rowOf("top");
    ASSERT_GE(firstTop, 0);
    ASSERT_GE(secondTop, 0);
    firstSession->setLayerVisible(firstTop, false);
    EXPECT_FALSE(firstSession->layers()->data(firstSession->layers()->index(firstTop),
                                               easydrc::app::LayerListModel::VisibleRole).toBool());
    EXPECT_TRUE(secondSession->layers()->data(secondSession->layers()->index(secondTop),
                                              easydrc::app::LayerListModel::VisibleRole).toBool());
    firstSession->setLayerVisible(firstTop, true);

    workspace.activateProject(0);
    QCoreApplication::processEvents();
    EXPECT_EQ(documentTabs->property("currentIndex").toInt(), 0);
    EXPECT_TRUE(firstView->property("viewActive").toBool());
    EXPECT_FALSE(secondView->property("viewActive").toBool());
    auto* layerPanel = window->findChild<QObject*>(QStringLiteral("layerPanel"));
    ASSERT_NE(layerPanel, nullptr);
    EXPECT_EQ(layerPanel->property("session").value<easydrc::app::ProjectSession*>(), firstSession);

    firstSession->setUnit(QStringLiteral("mil"));
    secondSession->setUnit(QStringLiteral("inch"));
    auto* displayUnit = window->findChild<QObject*>(QStringLiteral("displayUnit"));
    ASSERT_NE(displayUnit, nullptr);
    workspace.activateProject(1);
    QCoreApplication::processEvents();
    EXPECT_EQ(displayUnit->property("currentIndex").toInt(), 2);
    workspace.activateProject(0);
    QCoreApplication::processEvents();
    EXPECT_EQ(displayUnit->property("currentIndex").toInt(), 1);

    auto* outputDock = window->findChild<QObject*>(QStringLiteral("outputDock"));
    ASSERT_NE(outputDock, nullptr);
    EXPECT_FALSE(outputDock->property("visible").toBool());
    workspace.showOutput(ProjectWorkspace::LogTab);
    QCoreApplication::processEvents();
    EXPECT_TRUE(outputDock->property("visible").toBool());
    auto* outputTabs = window->findChild<QObject*>(QStringLiteral("outputTabs"));
    ASSERT_NE(outputTabs, nullptr);
    EXPECT_EQ(outputTabs->property("currentIndex").toInt(), ProjectWorkspace::LogTab);
    workspace.showOutput(ProjectWorkspace::ResultsTab);
    QCoreApplication::processEvents();
    EXPECT_TRUE(outputDock->property("visible").toBool());
    EXPECT_EQ(outputTabs->property("currentIndex").toInt(), ProjectWorkspace::ResultsTab);
    workspace.showOutput(ProjectWorkspace::LogTab);
    QCoreApplication::processEvents();
    EXPECT_EQ(outputTabs->property("currentIndex").toInt(), ProjectWorkspace::LogTab);
    workspace.setOutputVisible(false);
    QCoreApplication::processEvents();
    EXPECT_FALSE(outputDock->property("visible").toBool());

    auto* projectAction = window->findChild<QObject*>(QStringLiteral("projectDockAction"));
    ASSERT_NE(projectAction, nullptr);
    EXPECT_TRUE(projectAction->property("checked").toBool());
    workspace.setLeftDockVisible(false);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !projectAction->property("checked").toBool(); }));
    workspace.setLeftDockVisible(true);
    ASSERT_TRUE(QTest::qWaitFor([&] { return projectAction->property("checked").toBool(); }));

    auto* outputAction = window->findChild<QObject*>(QStringLiteral("outputDockAction"));
    ASSERT_NE(outputAction, nullptr);
    EXPECT_FALSE(outputAction->property("checked").toBool());
    workspace.setOutputVisible(true);
    ASSERT_TRUE(QTest::qWaitFor([&] { return outputAction->property("checked").toBool(); }));
    workspace.setOutputVisible(false);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !outputAction->property("checked").toBool(); }));
}

int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QQuickStyle::setStyle("Basic");
    easydrc::app::registerQmlTypes();
    testing::InitGoogleTest(&argc,argv);
    return RUN_ALL_TESTS();
}

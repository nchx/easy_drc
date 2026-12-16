#include "view/canvas.hpp"
#include "view/layer_cache.hpp"
#include "io/odb_importer.hpp"
#include "odb_fixture.hpp"
#include "session/project_workspace.hpp"
#include "main_window.hpp"
#include "dfm/files.hpp"
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QTableView>
#include <QTreeWidget>
#include <QJsonDocument>
#include <QJsonArray>
#include <QToolButton>
#include "session/project_tree_model.hpp"
#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenuBar>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTest>
#include <QQuickStyle>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickGraphicsConfiguration>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <rhi/qrhi.h>
#include <gtest/gtest.h>
#include <fstream>
#include <iterator>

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


TEST(Render, SwitchingProjectsRestoresTheActiveCanvas) {
    using easydrc::app::ProjectWorkspace;
    const auto rootA = fixture::make_f1("workspace_a");
    const auto rootB = fixture::make_f1("workspace_b");
    fixture::write_file(rootA / "steps/pcb/layers/top/features", "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\n");
    fixture::write_file(rootB / "steps/pcb/layers/top/features", "UNITS=MM\n$1 r1000\nP 15 5 1 P 0 0;\n");
    const QString pathA = QString::fromStdWString(rootA.wstring());
    const QString pathB = QString::fromStdWString(rootB.wstring());

    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathA).isEmpty());
    EXPECT_TRUE(workspace.logText().contains(pathA));
    auto* first = workspace.currentSession();

    OffscreenBoard surface;
    ASSERT_TRUE(surface.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import EasyDRC 1.0
        import "qrc:/app/qml/panels"
        CanvasView {
            required property ProjectWorkspace workspace
            session: workspace.currentSession
        }
    )", QUrl());
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {"workspace", QVariant::fromValue(&workspace)}
    }));
    auto* viewport = qobject_cast<QQuickItem*>(object.get());
    ASSERT_NE(viewport, nullptr) << component.errorString().toStdString();
    viewport->setParentItem(surface.window.contentItem());
    viewport->setSize(surface.size);
    auto* camera = qobject_cast<Canvas*>(object->property("board").value<QObject*>());
    ASSERT_NE(camera, nullptr);
    camera->camera(QPointF(10, 5), 20);
    const int firstTop = first->layers()->rowOf("top");
    ASSERT_GE(firstTop, 0);
    first->setLayerVisible(firstTop, false);
    EXPECT_EQ(surface.frame().pixelColor(100, 100), QColor(Qt::black));

    ASSERT_TRUE(workspace.openProject(pathB).isEmpty());
    auto* second = workspace.currentSession();
    ASSERT_NE(first, second);
    EXPECT_EQ(workspace.projects().size(), 2);
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_FALSE(first->canvasAttached());
    EXPECT_TRUE(second->canvasAttached());
    camera->camera(QPointF(10, 5), 16);
    surface.frame();
    auto image = surface.frame();
    EXPECT_EQ(image.pixelColor(120, 100), QColor(Qt::black));
    EXPECT_NE(image.pixelColor(280, 100), QColor(Qt::black));

    EXPECT_FALSE(workspace.openProject(pathA + "/missing").isEmpty());
    EXPECT_TRUE(workspace.logText().contains(pathA + "/missing"));
    EXPECT_EQ(workspace.currentSession(), second);
    workspace.activateProject(0);
    EXPECT_EQ(workspace.currentSession(), first);
    EXPECT_DOUBLE_EQ(camera->zoom(), 20);
    EXPECT_EQ(surface.frame().pixelColor(100, 100), QColor(Qt::black));
    first->setLayerVisible(firstTop, true);
    surface.frame();
    image = surface.frame();
    EXPECT_NE(image.pixelColor(100, 100), QColor(Qt::black));
    EXPECT_EQ(image.pixelColor(300, 100), QColor(Qt::black));

    ASSERT_TRUE(workspace.openProject(pathB + "/.").isEmpty());
    EXPECT_EQ(workspace.projects().size(), 2);
    EXPECT_EQ(workspace.currentSession(), second);
    EXPECT_DOUBLE_EQ(camera->zoom(), 16);
    workspace.closeProject(1);
    EXPECT_EQ(workspace.currentSession(), first);
    EXPECT_EQ(workspace.activeIndex(), 0);
    workspace.closeProject(0);
    EXPECT_EQ(workspace.activeIndex(), -1);
    EXPECT_FALSE(workspace.currentSession()->hasProject());
    EXPECT_EQ(surface.frame().pixelColor(100, 100), QColor(Qt::black));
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
        for (size_t i = 0; i < std::size(tempVariables); ++i) {
            if (previous[i].isNull())
                qunsetenv(tempVariables[i]);
            else
                qputenv(tempVariables[i], previous[i]);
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
    const auto error = workspace.openProject(QString::fromStdWString(job.wstring()));
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();
    EXPECT_EQ(workspace.projectCount(), 1);
    std::ifstream input(features, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    EXPECT_EQ(contents, original);
}

TEST(Shell, DfmHistoryAndReopen) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-session");
    fixture::write_file(path / "steps/pcb/layers/top/features",
                        "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\nP 6.1 5 1 P 0 0;\n");
    ProjectWorkspace workspace;
    QQmlEngine engine;
    MainWindow window(workspace, engine);
    window.resize(1200, 700);
    window.show();
    const auto open = [&] { return workspace.openProject(QString::fromStdWString(path.wstring())); };
    ASSERT_TRUE(open().isEmpty());
    auto *s = workspace.currentSession();
    auto &c = s->dfmController();
    auto *button = window.findChild<QToolButton *>("executeDfm");
    ASSERT_TRUE(button);
    button->click();
    EXPECT_TRUE(c.busy());
    auto copy = c.group();
    copy.id.clear();
    c.save(copy);
    EXPECT_EQ(c.groups().size(), 1);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !c.busy(); }));
    ASSERT_EQ(c.history().size(), 1);
    auto record = c.history().front();
    ASSERT_TRUE(record->complete);
    auto &layer = record->rules.at(0).layers.at(0);
    ASSERT_EQ(layer.findings.size(), 1);
    const auto kind = findingKindText(record->rules.front().entry, layer.findings.front());
    EXPECT_EQ(kind, QStringLiteral("间距"));
    s->locate(*record, layer, &layer.findings.front(), 1500, kind);
    EXPECT_FALSE(s->marker().isEmpty());
    EXPECT_EQ(s->marker().value(QStringLiteral("kind")).toString(), kind);
    QApplication::processEvents();
    s->clearMarker();
    EXPECT_TRUE(s->marker().isEmpty());
    QString notice;
    auto group = decode(QJsonDocument(encode(c.group())).toJson(), notice);
    EXPECT_EQ(group.entries.at(0).layer, "top");
    auto json = report(*record);
    EXPECT_EQ(json["rules"].toArray()[0].toObject()["layers"].toArray()[0].toObject()["findings"].toArray().size(), 1);
    c.save(copy);
    EXPECT_FALSE(c.current(*record));
    c.start();
    workspace.closeProject(0);
    ASSERT_TRUE(open().isEmpty());
    QTest::qWait(250);
    EXPECT_TRUE(workspace.currentSession()->dfmController().history().empty());
    EXPECT_FALSE(workspace.currentSession()->dfmController().current(*record));
}

TEST(Shell, DfmManagerAndCombinedResults) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-manager");
    fixture::write_file(path / "steps/pcb/layers/top/features",
                        "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\nP 6.1 5 1 P 0 0;\n");
    fixture::write_file(path / "steps/pcb/layers/bot/features",
                        "UNITS=MM\n$1 r1000\n@0 .smd\nP 5 5 1 P 0 0;0;ID=1\nP 6.18 5 1 P 0 0;0;ID=2\n");
    ProjectWorkspace workspace;
    QQmlEngine engine;
    MainWindow window(workspace, engine);
    window.resize(1260, 700);
    window.show();
    ASSERT_TRUE(workspace.openProject(QString::fromStdWString(path.wstring())).isEmpty());
    auto *session = workspace.currentSession();
    auto &controller = session->dfmController();
    auto *manage = window.findChild<QToolButton *>("manageDfm");
    ASSERT_TRUE(manage);
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = window.findChild<QDialog *>("dfmManager");
        ASSERT_TRUE(dialog);
        const auto closeDialog = qScopeGuard([&] {
            if (dialog->isVisible())
                dialog->reject();
        });
        auto *rules = dialog->findChild<QTreeWidget *>("ruleList");
        auto *red = dialog->findChild<QLineEdit *>("redLimit");
        auto *save = dialog->findChild<QPushButton *>("saveGroup");
        auto *source = dialog->findChild<QScrollArea *>("ruleSource");
        ASSERT_TRUE(rules && red && save && source);
        ASSERT_EQ(rules->topLevelItemCount(), 2);
        EXPECT_TRUE(rules->findItems("丝印间距", Qt::MatchRecursive).empty());
        for (auto &definition : easydrc::dfm::library())
            ASSERT_EQ(rules->findItems(qs(definition.name), Qt::MatchRecursive).size(), 1);
        auto *copper = rules->findItems("最小铜间距", Qt::MatchRecursive).first();
        auto *smd = rules->findItems("SMD 间距", Qt::MatchRecursive).first();
        auto *holes = rules->findItems("最小成品圆孔径", Qt::MatchRecursive).first();
        EXPECT_EQ(copper->checkState(0), Qt::Checked);
        EXPECT_EQ(smd->checkState(0), Qt::Unchecked);
        auto selected = [&] {
            QStringList layers;
            for (auto box : source->findChildren<QCheckBox *>())
                if (box->isChecked())
                    layers << box->accessibleName();
            return layers;
        };
        red->setText("0.3");
        save->click();
        EXPECT_TRUE(dialog->isVisible());
        EXPECT_EQ(controller.group().revision, 1);
        red->setText("0.14");
        dialog->findChild<QPushButton *>("addScope")->click();
        EXPECT_EQ(selected(), QStringList{"bot"});
        red->setText("0.12");
        dialog->findChild<QComboBox *>("ruleReport")->setCurrentText("仅红");
        rules->setCurrentItem(holes);
        EXPECT_EQ(holes->checkState(0), Qt::Unchecked);
        EXPECT_TRUE(source->isHidden());
        EXPECT_TRUE(dialog->findChild<QLabel *>("ruleDescription")->text().contains("成品直径"));
        holes->setCheckState(0, Qt::Checked);
        holes->setCheckState(0, Qt::Unchecked);
        smd->setCheckState(0, Qt::Checked);
        EXPECT_EQ(selected().size(), 2);
        for (auto box : source->findChildren<QCheckBox *>())
            if (box->accessibleName() == "top")
                box->click();
        EXPECT_EQ(selected(), QStringList{"bot"});
        dialog->findChild<QLineEdit *>("yellowLimit")->setText("0.16");
        rules->setCurrentItem(copper);
        dialog->findChild<QComboBox *>("ruleScope")->setCurrentIndex(0);
        EXPECT_EQ(red->text(), "0.14");
        EXPECT_EQ(selected(), QStringList{"top"});
        save->click();
        EXPECT_FALSE(dialog->isVisible());
    });
    manage->click();
    ASSERT_EQ(controller.group().entries.size(), 5);
    EXPECT_EQ(controller.group().entries[1].layer, "bot");
    EXPECT_EQ(controller.group().entries[3].id, "R2D-011");
    EXPECT_FALSE(controller.group().entries[4].enabled);
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = window.findChild<QDialog *>("dfmManager");
        ASSERT_TRUE(dialog);
        dialog->findChild<QLineEdit *>("redLimit")->setText("0.01");
        dialog->reject();
    });
    manage->click();
    EXPECT_DOUBLE_EQ(controller.group().entries[0].bands.red, 1400);
    EXPECT_EQ(controller.group().revision, 2);
    window.findChild<QToolButton *>("executeDfm")->click();
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }));
    auto *dock = window.findChild<QDockWidget *>("dfmResults");
    ASSERT_TRUE(dock);
    EXPECT_EQ(dock->findChildren<QTableView *>().size(), 1);
    auto *table = dock->findChild<QTableView *>("dfmFindings");
    auto *scope = dock->findChild<QComboBox *>("dfmScope");
    auto *filter = dock->findChild<QComboBox *>("dfmFilter");
    ASSERT_TRUE(table && scope && filter);
    auto *model = table->model();
    EXPECT_EQ(scope->count(), 5);
    EXPECT_EQ(model->rowCount(), 2);
    filter->setCurrentText("全部");
    ASSERT_EQ(model->rowCount(), 3);
    auto cell = [&](int i, int j) { return model->index(i, j).data().toString(); };
    EXPECT_EQ(cell(0, 2), "最小铜间距");
    EXPECT_EQ(cell(0, 3), "pcb");
    EXPECT_EQ(cell(0, 4), "top");
    EXPECT_EQ(cell(0, 6), "0.1400");
    EXPECT_EQ(cell(0, 9), "间距");
    EXPECT_EQ(cell(1, 6), "0.2000");
    EXPECT_EQ(cell(2, 2), "SMD 间距");
    EXPECT_EQ(cell(2, 6), "0.2540");
    table->sortByColumn(6, Qt::AscendingOrder);
    EXPECT_EQ(cell(0, 4), "top");
    table->clicked(model->index(0, 1));
    EXPECT_EQ(session->activeLayer(), "top");
    EXPECT_NEAR(session->marker().value("limit").toDouble(), .14, 1e-12);
    EXPECT_EQ(session->marker().value("kind").toString(), QStringLiteral("间距"));
    filter->setCurrentText("仅红");
    ASSERT_EQ(model->rowCount(), 1);
    EXPECT_EQ(cell(0, 4), "top");
    scope->setCurrentIndex(2);
    EXPECT_EQ(model->rowCount(), 0);
    filter->setCurrentText("全部");
    ASSERT_EQ(model->rowCount(), 1);
    EXPECT_EQ(cell(0, 4), "bot");
    workspace.setUnit("mil");
    EXPECT_EQ(scope->currentIndex(), 2);
    EXPECT_NEAR(cell(0, 6).toDouble(), .2 / .0254, .0001);
}

TEST(Shell, DfmMultiLayerScopeRoundTrip) {
    using namespace easydrc::app;
    ProjectWorkspace workspace;
    QQmlEngine engine;
    MainWindow window(workspace, engine);
    auto path = fixture::make_f1("dfm-multilayer");
    ASSERT_TRUE(workspace.openProject(QString::fromStdWString(path.wstring())).isEmpty());
    auto &controller = workspace.currentSession()->dfmController();
    auto *manage = window.findChild<QToolButton *>("manageDfm");
    ASSERT_TRUE(manage);
    for (int pass = 0; pass < 2; ++pass) {
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = window.findChild<QDialog *>("dfmManager");
            ASSERT_TRUE(dialog);
            const auto cleanup = qScopeGuard([&] {
                if (dialog->isVisible())
                    dialog->reject();
            });
            auto *rules = dialog->findChild<QTreeWidget *>("ruleList");
            auto *save = dialog->findChild<QPushButton *>("saveGroup");
            auto *source = dialog->findChild<QScrollArea *>("ruleSource");
            auto *scopes = dialog->findChild<QComboBox *>("ruleScope");
            ASSERT_TRUE(rules && source && scopes && save);
            if (!pass) {
                dialog->findChild<QPushButton *>("clearLayers")->click();
                save->click();
                ASSERT_TRUE(dialog->isVisible());
                EXPECT_TRUE(dialog->findChild<QLabel *>("ruleHint")->text().contains("铜层"));
                dialog->findChild<QPushButton *>("selectAllLayers")->click();
                auto *copper = rules->currentItem();
                auto *smd = rules->findItems("SMD 间距", Qt::MatchRecursive).first();
                smd->setCheckState(0, Qt::Checked);
                rules->setCurrentItem(copper);
                dialog->findChild<QLineEdit *>("groupName")->setText("双层板检查");
            }
            EXPECT_EQ(scopes->count(), 1);
            auto boxes = source->findChildren<QCheckBox *>();
            ASSERT_EQ(boxes.size(), 2);
            for (auto box : boxes)
                EXPECT_TRUE(box->isChecked());
            save->click();
            EXPECT_FALSE(dialog->isVisible());
        });
        manage->click();
        auto &entries = controller.group().entries;
        ASSERT_EQ(entries.size(), 4);
        EXPECT_NE(entries[0].key, entries[1].key);
        EXPECT_NE(entries[0].layer, entries[1].layer);
        EXPECT_EQ(entries[2].id, "R2D-001");
        EXPECT_EQ(entries[2].layer, "top");
        EXPECT_EQ(entries[3].id, "R2D-011");
        EXPECT_TRUE(entries[3].layer.empty());
    }
    controller.start();
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }));
    auto &rules = controller.history().back()->rules;
    ASSERT_EQ(rules.size(), 4);
    EXPECT_EQ(rules[0].layers.size(), 1);
    EXPECT_EQ(rules[1].layers.size(), 1);
    EXPECT_EQ(rules[2].entry.id, "R2D-001");
    EXPECT_EQ(rules[2].layers.size(), 1);
    EXPECT_EQ(rules[3].entry.id, "R2D-011");
    EXPECT_EQ(rules[3].layers.size(), 2);
}

TEST(Shell, DfmScrollableLayerSelection) {
    using namespace easydrc::app;
    auto path = fixture::make_f1("dfm-many-layers");
    auto matrix = fixture::f1_matrix();
    for (int i = 1; i <= 10; ++i) {
        auto name = "internal_copper_layer_" + std::to_string(i);
        matrix += "LAYER {\nNAME=" + name + "\nROW=" + std::to_string(i + 3) +
                  "\nCONTEXT=BOARD\nTYPE=SIGNAL\nPOLARITY=POSITIVE\n}\n";
        fixture::write_file(path / "steps/pcb/layers" / name / "features", fixture::f1_top_features());
    }
    fixture::write_file(path / "matrix/matrix", matrix);
    ProjectWorkspace workspace;
    QQmlEngine engine;
    MainWindow window(workspace, engine);
    ASSERT_TRUE(workspace.openProject(QString::fromStdWString(path.wstring())).isEmpty());
    std::string deselected;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = window.findChild<QDialog *>("dfmManager");
        ASSERT_TRUE(dialog);
        const auto cleanup = qScopeGuard([&] {
            if (dialog->isVisible())
                dialog->reject();
        });
        auto *source = dialog->findChild<QScrollArea *>("ruleSource");
        auto boxes = source->findChildren<QCheckBox *>();
        ASSERT_EQ(boxes.size(), 12);
        dialog->findChild<QPushButton *>("selectAllLayers")->click();
        QApplication::processEvents();
        auto last = boxes.last();
        deselected = last->accessibleName().toStdString();
        source->ensureWidgetVisible(last);
        EXPECT_GT(source->verticalScrollBar()->value(), 0);
        EXPECT_TRUE(last->isChecked());
        QTest::mouseClick(last, Qt::LeftButton, Qt::NoModifier, QPoint(last->width() - 4, last->height() / 2));
        EXPECT_FALSE(last->isChecked());
        dialog->findChild<QPushButton *>("saveGroup")->click();
    });
    window.findChild<QToolButton *>("manageDfm")->click();
    const auto &entries = workspace.currentSession()->dfmController().group().entries;
    ASSERT_EQ(entries.size(), 12);
    EXPECT_TRUE(std::none_of(entries.begin(), entries.end(), [&](auto &e) { return e.layer == deselected; }));
    EXPECT_TRUE(std::any_of(entries.begin(), entries.end(),
                            [](auto &e) { return e.layer.find("internal_copper_layer_") == 0; }));
}

TEST(Shell, DfmLegacyGroups) {
    using namespace easydrc::app;
    QString message;
    auto group = decode(
        R"({"schema":"easydrc.rule-group/1.0","name":"legacy","entries":[{"id":"R2D-002","version":"2.0.0","layer":"top","step":"pcb","enabled":true,"parameters":{"red_mm":0.11}}]})",
        message);
    EXPECT_FALSE(message.isEmpty());
    EXPECT_EQ(group.entries.at(0).version, "3.0.0");
    EXPECT_EQ(group.entries.at(0).bands.red, 1100);
    EXPECT_THROW(decode(R"({"nodes":[]})", message), std::runtime_error);
}

TEST(Shell, NativeWindowAndMovableDocksStayInSync) {
    easydrc::app::ProjectWorkspace workspace;
    QQmlEngine engine;
    easydrc::app::MainWindow window(workspace, engine);
    EXPECT_FALSE(window.windowFlags().testFlag(Qt::FramelessWindowHint));
    window.showMaximized();
    ASSERT_TRUE(QTest::qWaitFor([&] { return window.ready(); }));
    EXPECT_TRUE(window.isMaximized());
    window.showNormal();
    window.resize(820, 530);
    auto* sidebar = window.findChild<QDockWidget*>("projectDock");
    auto* log = window.findChild<QDockWidget*>("logDock");
    ASSERT_NE(sidebar, nullptr);
    ASSERT_NE(log, nullptr);
    EXPECT_TRUE(sidebar->isVisible());
    EXPECT_FALSE(log->isVisible());
    workspace.setLogVisible(true);
    EXPECT_LT(window.menuBar()->geometry().bottom(), sidebar->geometry().top());
    EXPECT_GT(window.statusBar()->geometry().top(), log->geometry().bottom());
    EXPECT_TRUE(window.menuBar()->isAncestorOf(window.findChild<QComboBox*>("displayUnit")));
    for (auto* dock : {sidebar, log}) {
        EXPECT_TRUE(dock->isVisible());
        EXPECT_TRUE(dock->features().testFlag(QDockWidget::DockWidgetMovable));
        dock->setFloating(true);
        QApplication::processEvents();
        EXPECT_TRUE(dock->isFloating());
        dock->setFloating(false);
        window.addDockWidget(Qt::RightDockWidgetArea, dock);
        EXPECT_EQ(window.dockWidgetArea(dock), Qt::RightDockWidgetArea);
        EXPECT_TRUE(dock->close());
    }
    EXPECT_FALSE(workspace.leftDockVisible());
    EXPECT_FALSE(workspace.logVisible());
    workspace.setLeftDockVisible(true);
    EXPECT_TRUE(sidebar->isVisible());
    EXPECT_TRUE(window.close());
}

TEST(Shell, DocumentViewsRenderTogetherAndSupportViewTools) {
    const auto firstPath = fixture::make_f1("mdi_first");
    const auto secondPath = fixture::make_f1("mdi_second");
    fixture::write_file(firstPath / "steps/pcb/layers/top/features",
                        "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\n");
    fixture::write_file(secondPath / "steps/pcb/layers/top/features",
                        "UNITS=MM\n$1 r1000\nP 15 5 1 P 0 0;\n");
    easydrc::app::ProjectWorkspace workspace;
    QQmlEngine engine;
    easydrc::app::MainWindow window(workspace, engine);
    window.resize(1200, 660);
    window.show();
    ASSERT_TRUE(workspace.openProject(QString::fromStdWString(firstPath.wstring())).isEmpty());
    ASSERT_TRUE(workspace.openProject(QString::fromStdWString(secondPath.wstring())).isEmpty());
    ASSERT_TRUE(QTest::qWaitFor([&] { return window.ready(); }));
    auto* area = window.findChild<QMdiArea*>("documentArea");
    auto* tabs = window.findChild<QTabBar*>("documentTabs");
    ASSERT_NE(area, nullptr);
    ASSERT_NE(tabs, nullptr);
    ASSERT_EQ(tabs->count(), 2);
    EXPECT_TRUE(tabs->isVisible());
    EXPECT_EQ(tabs->tabText(0), workspace.sessionAt(0)->documentTitle());
    EXPECT_EQ(tabs->tabText(1), workspace.sessionAt(1)->documentTitle());
    EXPECT_LT(tabs->geometry().bottom(), area->geometry().top());
    EXPECT_EQ(area->frameShape(), QFrame::NoFrame);
    const auto views = area->subWindowList();
    ASSERT_EQ(views.size(), 2);
    EXPECT_TRUE(views[0]->isVisible());
    EXPECT_TRUE(views[1]->isVisible());
    EXPECT_FALSE(views[0]->geometry().intersects(views[1]->geometry()));
    for (auto* view : views) {
        EXPECT_TRUE(view->windowFlags().testFlag(Qt::FramelessWindowHint));
        EXPECT_EQ(view->widget()->geometry(), view->rect());
    }
    EXPECT_TRUE(workspace.sessionAt(0)->canvasAttached());
    EXPECT_TRUE(workspace.sessionAt(1)->canvasAttached());
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_EQ(tabs->currentIndex(), 1);
    QTest::mouseClick(tabs, Qt::LeftButton, Qt::NoModifier, tabs->tabRect(0).center());
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_EQ(area->activeSubWindow(), views[0]);
    area->setActiveSubWindow(views[1]);
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_EQ(tabs->currentIndex(), 1);
    area->setActiveSubWindow(views[0]);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_NE(window.statusBar()->findChild<QLabel*>("documentZoom"), nullptr);

    auto* first = qobject_cast<QQuickWidget*>(views[0]->widget());
    auto* second = qobject_cast<QQuickWidget*>(views[1]->widget());
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    auto* firstCamera = first->rootObject()->findChild<Canvas*>("boardCamera");
    auto* secondCamera = second->rootObject()->findChild<Canvas*>("boardCamera");
    ASSERT_NE(firstCamera, nullptr);
    ASSERT_NE(secondCamera, nullptr);
    const auto fitsBoard = [](Canvas* camera, const QRectF& bounds) {
        const QRectF viewport(0, 0, camera->width(), camera->height());
        return !bounds.isEmpty() && viewport.contains(camera->screenAt(bounds.topLeft())) &&
               viewport.contains(camera->screenAt(bounds.bottomRight()));
    };
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return fitsBoard(firstCamera, workspace.sessionAt(0)->boardBoundsMm()) &&
               fitsBoard(secondCamera, workspace.sessionAt(1)->boardBoundsMm());
    }));
    firstCamera->camera(QPointF(10, 5), 10);
    secondCamera->camera(QPointF(10, 5), 10);
    const auto sample = [](QQuickWidget* widget, Canvas* camera, QPointF point) {
        const auto image = widget->grabFramebuffer();
        const double scale = image.width() / camera->width();
        const auto pixel = (camera->screenAt(point) * scale).toPoint();
        return image.valid(pixel) ? image.pixelColor(pixel) : QColor();
    };
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return sample(first, firstCamera, {5, 5}) != sample(first, firstCamera, {15, 5}) &&
               sample(second, secondCamera, {5, 5}) != sample(second, secondCamera, {15, 5});
    }));
    const auto firstCopper = sample(first, firstCamera, {5, 5});
    const auto firstBackground = sample(first, firstCamera, {15, 5});
    const auto clickTool = [first](const char* name) {
        auto* button = first->rootObject()->findChild<QQuickItem*>(name);
        ASSERT_NE(button, nullptr);
        const auto pos = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
        QTest::mouseClick(first, Qt::LeftButton, Qt::NoModifier, pos.toPoint());
    };
    clickTool("orientationButton");
    EXPECT_TRUE(firstCamera->mirrored());
    EXPECT_FALSE(secondCamera->mirrored());
    EXPECT_GT(firstCamera->screenAt({5, 5}).x(), firstCamera->width() / 2);
    EXPECT_EQ(firstCamera->worldAt(firstCamera->screenAt({5, 5})), QPointF(5, 5));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return sample(first, firstCamera, {5, 5}) == firstCopper &&
               sample(first, firstCamera, {15, 5}) == firstBackground;
    }));

    clickTool("boardFrameButton");
    auto* frame = first->rootObject()->findChild<QQuickItem*>("boardFrame");
    ASSERT_NE(frame, nullptr);
    EXPECT_TRUE(frame->isVisible());
    clickTool("measureButton");
    QTest::mouseClick(first, Qt::LeftButton, Qt::NoModifier, firstCamera->screenAt({5, 5}).toPoint());
    QTest::mouseClick(first, Qt::LeftButton, Qt::NoModifier, firstCamera->screenAt({15, 5}).toPoint());
    auto* distance = first->rootObject()->findChild<QQuickItem*>("measurementDistance");
    ASSERT_NE(distance, nullptr);
    EXPECT_TRUE(distance->isVisible());
    EXPECT_EQ(distance->property("text").toString(), QStringLiteral("10.000 mm"));
    auto* unit = window.findChild<QComboBox*>("displayUnit");
    ASSERT_NE(unit, nullptr);
    unit->setCurrentText("mil");
    EXPECT_EQ(distance->property("text").toString(), QStringLiteral("393.701 mil"));
    EXPECT_EQ(workspace.sessionAt(1)->unit(), QStringLiteral("mil"));

    auto* session = workspace.currentSession();
    auto* tree = session->tree();
    QString componentKey;
    for (int row = 0; row < tree->rowCount(); ++row) {
        if (tree->index(row).data(easydrc::app::ProjectTreeModel::KeyRole).toString() == "components")
            tree->toggle(row);
        const auto key = tree->index(row).data(easydrc::app::ProjectTreeModel::KeyRole).toString();
        if (key.startsWith("component:")) componentKey = key;
    }
    ASSERT_FALSE(componentKey.isEmpty());
    clickTool("linkButton");
    EXPECT_FALSE(session->linked());
    firstCamera->camera(QPointF(13, 7), 20);
    session->selectTreeObject(componentKey);
    EXPECT_EQ(firstCamera->center(), QPointF(13, 7));
    clickTool("linkButton");
    EXPECT_TRUE(session->linked());
    EXPECT_EQ(firstCamera->center(), QPointF(10, 5));
    QString netKey;
    for (int row = 0; row < tree->rowCount(); ++row) {
        const auto node = tree->index(row);
        const auto key = node.data(easydrc::app::ProjectTreeModel::KeyRole).toString();
        if (key == "nets") tree->toggle(row);
        if (key.startsWith("net:") && node.data(easydrc::app::ProjectTreeModel::LabelRole).toString() == "VCC")
            netKey = key;
    }
    ASSERT_FALSE(netKey.isEmpty());
    session->selectTreeObject(netKey);
    EXPECT_TRUE(session->selectionPoints().contains(QPointF(5, 5)));
    firstCamera->camera(QPointF(13, 7), 20);
    clickTool("fitButton");
    EXPECT_EQ(firstCamera->center(), session->boardBoundsMm().center());
    EXPECT_EQ(secondCamera->center(), QPointF(10, 5));

    auto* closeProject = window.findChild<QAction*>("closeProject");
    ASSERT_NE(closeProject, nullptr);
    closeProject->trigger();
    ASSERT_TRUE(QTest::qWaitFor([&] { return area->subWindowList().size() == 1; }));
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(workspace.currentSession(), workspace.sessionAt(0));
    EXPECT_TRUE(views[1]->isVisible());
    ASSERT_EQ(tabs->count(), 1);
    EXPECT_TRUE(tabs->isVisible());
    EXPECT_EQ(tabs->tabText(0), workspace.currentSession()->documentTitle());
    EXPECT_EQ(tabs->currentIndex(), 0);
    closeProject->trigger();
    EXPECT_EQ(workspace.projectCount(), 0);
    EXPECT_TRUE(area->subWindowList().isEmpty());
    EXPECT_FALSE(tabs->isVisible());
}

int main(int argc,char** argv) {
    QApplication app(argc,argv);
    QQuickStyle::setStyle("Basic");
    qmlRegisterType<Canvas>("EasyDRC", 1, 0, "BoardLayer");
    qmlRegisterUncreatableType<easydrc::app::ProjectSession>("EasyDRC", 1, 0, "ProjectSession", "test session");
    qmlRegisterUncreatableType<easydrc::app::ProjectWorkspace>("EasyDRC", 1, 0, "ProjectWorkspace", "test workspace");
    qmlRegisterUncreatableType<easydrc::app::LayerListModel>("EasyDRC", 1, 0, "LayerListModel", "test model");
    qmlRegisterUncreatableType<easydrc::app::ProjectTreeModel>("EasyDRC", 1, 0, "ProjectTreeModel", "test model");
    qmlRegisterSingletonType(QUrl("qrc:/app/qml/Theme.qml"), "EasyDRC", 1, 0, "Theme");
    testing::InitGoogleTest(&argc,argv);
    return RUN_ALL_TESTS();
}

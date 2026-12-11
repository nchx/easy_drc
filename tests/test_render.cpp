#include "view/canvas.hpp"
#include "io/odb_importer.hpp"
#include "odb_fixture.hpp"
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickGraphicsConfiguration>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <rhi/qrhi.h>
#include <gtest/gtest.h>

namespace edb = easydrc::db;
using easydrc::view::Canvas;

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
    const auto snapshot = doc->read();
    QQuickRenderControl control;
    QQuickWindow window(&control);
    const QSize size(400,200);
    window.setGeometry(QRect(QPoint(),size));
    window.setColor(Qt::black);
    ASSERT_TRUE(control.initialize());
    auto* rhi = control.rhi();
    ASSERT_NE(rhi,nullptr);
    std::unique_ptr<QRhiTexture> color(rhi->newTexture(QRhiTexture::RGBA8,size,1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    std::unique_ptr<QRhiRenderBuffer> depth(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil,size));
    ASSERT_TRUE(color->create() && depth->create());
    QRhiTextureRenderTargetDescription desc{QRhiColorAttachment(color.get())};
    desc.setDepthStencilBuffer(depth.get());
    std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget(desc));
    std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
    target->setRenderPassDescriptor(pass.get());
    ASSERT_TRUE(target->create());
    window.setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(target.get()));
    QQmlEngine engine;
    QQmlComponent component(&engine,QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_NE(canvas,nullptr) << component.errorString().toStdString();
    canvas->setParentItem(window.contentItem());
    canvas->setSize(size);
    canvas->bind(doc,snapshot.root_step(),"top");
    canvas->camera(QPointF(10,5),20);
    auto frame = [&]() {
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
        QImage image(reinterpret_cast<const uchar*>(pixels.data.constData()),size.width(),size.height(),QImage::Format_RGBA8888);
        return rhi->isYUpInFramebuffer() ? image.flipped(Qt::Vertical) : image.copy();
    };
    frame();
    auto image = frame();
    EXPECT_LT(image.pixelColor(200,100).red(),20); // clear after dark
    EXPECT_GT(image.pixelColor(222,100).red(),150);
    EXPECT_LT(image.pixelColor(300,100).red(),20); // custom aperture hole
    EXPECT_GT(image.pixelColor(331,100).red(),150);
    EXPECT_LT(image.pixelColor(120,160).red(),20);
    auto before = canvas->uploadedBytes();
    ASSERT_GT(before,0u);
    const auto* ids = snapshot.by_type(edb::EntityType::LineStroke);
    ASSERT_TRUE(ids && !ids->empty());
    auto line = *snapshot.find<edb::LineStroke>(ids->front());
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
    auto layerIds = snapshot.by_type(edb::EntityType::LayerDefinition);
    for (auto id : *layerIds) {
        auto layer = *snapshot.find<edb::LayerDefinition>(id);
        if (layer.name != "top") continue;
        layer.polarity = edb::Polarity::Negative;
        ASSERT_TRUE(doc->modify(layer).ok);
    }
    image = frame();
    EXPECT_GT(image.pixelColor(50,90).red(),150); // within profile, clear artwork
    EXPECT_LT(image.pixelColor(200,100).red(),20); // profile cutout
    EXPECT_LT(image.pixelColor(331,100).red(),20); // positive artwork is clear on negative film
    object.reset();
    control.invalidate();
    window.setRenderTarget({});
}

int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    qmlRegisterType<Canvas>("EasyDRC",1,0,"BoardLayer");
    testing::InitGoogleTest(&argc,argv);
    return RUN_ALL_TESTS();
}

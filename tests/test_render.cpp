#include "view/canvas.hpp"
#include "view/layer_cache.hpp"
#include "view/surface_compiler.hpp"
#include "view/mesh_blocks.hpp"
#include "db/feature_bounds.hpp"
#include <QTextStream>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <psapi.h>
#endif
#include <cstring>
#include "board3d/board_model_controller.hpp"
#include "board3d/board_model_manifest.hpp"
#include "board3d/board_model_presentation.hpp"
#include "io/odb_importer.hpp"
#include "io/gerber.hpp"
#include "odb_fixture.hpp"
#include "session/project_workspace.hpp"
#include "session/fabrication.hpp"
#include <QDirIterator>
#include "dfm/files.hpp"
#include "dfm/results_model.hpp"
#include "dfm/rule_editor.hpp"
#include "qml_types.hpp"
#include <QAbstractItemModel>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QFont>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QColor>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <QVector3D>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QQuickStyle>
#include <QQmlComponent>
#include <QQmlExpression>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <rhi/qrhi.h>
#include <IFSelect_ReturnStatus.hxx>
#include <STEPControl_Reader.hxx>
#include <TopoDS_Shape.hxx>
#include <gtest/gtest.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace edb = easydrc::db;
using easydrc::view::Canvas;

namespace {

class OffscreenBoard {
public:
    explicit OffscreenBoard(QSize extent = {400, 200}) : size(extent) {}
    struct FrameTiming { double events=0, sync=0, render=0, finish=0; } last;
    void drawAndWait() {
        QElapsedTimer timer;
        timer.start();
        QCoreApplication::processEvents();
        control.polishItems();
        last.events=timer.nsecsElapsed()/1e6;
        control.beginFrame();
        control.sync();
        last.sync=timer.nsecsElapsed()/1e6-last.events;
        control.render();
        last.render=timer.nsecsElapsed()/1e6-last.events-last.sync;
        control.endFrame();
        rhi->finish();
        last.finish=timer.nsecsElapsed()/1e6-last.events-last.sync-last.render;
    }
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

    const QSize size;
    QQuickRenderControl control;
    QQuickWindow window{&control};

private:
    QRhi* rhi = nullptr;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiRenderBuffer> depth;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;
    std::unique_ptr<QRhiTextureRenderTarget> target;
};

TEST(Render, CurveExposureAndStrokePixels) {
    const auto root = fixture::make_f1("analytic_curves");
    fixture::write_file(root/"steps"/"pcb"/"layers"/"top"/"features",
        "UNITS=MM\n$1 r400\n$2 r600\nP 5 5 2 P 0 0;\n"
        "S P 0;\nOB 9 5 I\nOC 9 5 5 5 N\nOE\nOB 7 5 H\nOC 7 5 5 5 N\nOE\nSE\n"
        "S N 0;\nOB 8.5 5 I\nOC 8.5 5 8 5 Y\nOE\nSE\n"
        "A 18 5 15 8 15 5 1 P 0 N;\nA 17 5 15 7 15 5 1 P 0 Y;\n"
        "A 16 5 16 5 15 5 1 P 0 Y;\nA 19 5 18.84 6.12 15 5 1 P 0 N;\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto result = easydrc::io::import_odb_directory(*doc,root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = doc->current_root_step();
    OffscreenBoard target;
    ASSERT_TRUE(target.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_TRUE(canvas);
    canvas->setParentItem(target.window.contentItem());
    canvas->setSize(target.size);
    canvas->bind(doc,step,"top");
    canvas->camera({10,5},20);
    target.frame();
    const auto bytes = canvas->uploadedBytes();
    for (bool mirror : {false,true}) {
        canvas->setMirrored(mirror);
        auto image = target.frame();
        int errors = 0;
        for (int y=0; y<200; ++y) for (int x=0; x<400; ++x) {
            const auto p = canvas->worldAt({x+.5,y+.5});
            const double dx = p.x()-15, dy = p.y()-5;
            const double radius = std::hypot(dx,dy);
            const double d = std::hypot(p.x()-5,dy);
            const double ring = std::max(std::abs(d-3)-1,0.5-std::hypot(p.x()-8,dy));
            const bool first = dx>=0 && dy>=0;
            const auto arc = [&](double r, bool onArc, double ex, double ey) {
                return (onArc ? std::abs(radius-r) : std::min(std::hypot(dx-r,dy),std::hypot(dx-ex,dy-ey)))-0.2;
            };
            const double distance = std::min({d-0.3,ring,arc(3,first,0,3),arc(2,!first,0,2),
                std::abs(radius-1)-0.2,arc(4,first && dy*3.84<=dx*1.12,3.84,1.12)});
            if (std::abs(distance)>0.055 && (distance<0)!=(image.pixelColor(x,y).red()>115)) ++errors;
        }
        EXPECT_EQ(errors,0);
    }
    canvas->setMirrored(false);
    canvas->camera({5+std::sqrt(8.0),5+std::sqrt(8.0)},2000);
    const auto image = target.frame();
    EXPECT_EQ(canvas->uploadedBytes(),bytes);
    int errors = 0;
    for (int y=0; y<200; ++y) for (int x=0; x<400; ++x) {
        const auto p = canvas->worldAt({x+.5,y+.5});
        const auto dist = 2000*(std::hypot(p.x()-5,p.y()-5)-4);
        if (std::abs(dist)>0.25 && (dist<0)!=(image.pixelColor(x,y).red()>115)) ++errors;
    }
    EXPECT_EQ(errors,0);
}

TEST(Render, NarrowAnnulusFallbackAndSweep) {
    using namespace easydrc::view;
    auto circle = [](int radius) {
        return edb::Arc{{radius,0},{radius,0},{0,0},false};
    };
    edb::SurfaceIsland island{{circle(100000)},{{circle(99999)}}};
    edb::OutlineBlock outline({island});
    const auto coarse = compileSurface(outline,0.005);
    const auto fine = compileSurface(outline,0.00001);
    EXPECT_FALSE(coarse.indices.empty());
    EXPECT_TRUE(coarse.adaptive);
    EXPECT_GT(fine.indices.size(),coarse.indices.size());
    std::vector<edb::Polygon> brush{edb::Polygon(edb::Box(-200,-500,200,500))};
    auto arc = circle(100000);
    arc.end = {0,100000};
    const auto broad = sweepArc(arc,brush,0.005);
    const auto precise = sweepArc(arc,brush,0.0001);
    EXPECT_GT(precise.indices.size(),broad.indices.size());
}

TEST(Render, SpatialRangesAndTransforms) {
    using namespace easydrc::view;
    Mesh mesh;
    for (int i=0; i<1024; ++i) {
        float x = float((i*113)%1024);
        for (Vertex v : {Vertex{x,0},Vertex{x+1,0},Vertex{x,1}}) {
            mesh.indices.push_back(uint32_t(mesh.vertices.size()));
            mesh.vertices.push_back(v);
            mesh.curves.push_back({v,1,0,0,1});
        }
    }
    partitionMesh(mesh);
    Instance inst;
    inst.ax=5; inst.ay=8; inst.angle=float(edb::kPi/2); inst.bx=2; inst.mirror=1;
    auto view = localView(inst,4,8-2*512,2,2);
    for (const auto* blocks : {&mesh.interiorBlocks,&mesh.curveBlocks}) {
        ASSERT_FALSE(blocks->empty());
        auto selected = selectBlocks(*blocks,3072,view);
        size_t count = 0;
        std::set<int> ids;
        for (size_t i=0; i<selected.size; ++i) {
            const auto range = selected.ranges[i];
            count += range.count;
            for (auto j=range.first; j<range.first+range.count; j+=3) {
                auto v = blocks==&mesh.interiorBlocks ? mesh.vertices[mesh.indices[j]] : mesh.curves[j].position;
                EXPECT_TRUE(ids.insert(int(v[0])).second);
            }
        }
        EXPECT_LT(count,512u);
        for (int j=510; j<=513; ++j) EXPECT_TRUE(ids.count(j));
        EXPECT_EQ(selectBlocks(*blocks,3072,{-3,-3,-1,-1}).size,0u);
        auto all = selectBlocks(*blocks,3072,{-1,-1,1025,2});
        ASSERT_EQ(all.size,1u);
        EXPECT_EQ(all.ranges[0].count,3072u);
    }
}

TEST(Render, AdaptiveRangeBudget) {
    using namespace easydrc::view;
    BlockRanges selected;
    selected.append(0,24);
    selected.append(30,30);
    selected.append(360,12);
    selected.append(375,9);
    selected.optimize(0.1,true);
    ASSERT_EQ(selected.size,2u);
    EXPECT_EQ(selected.ranges[0].first,0u);
    EXPECT_EQ(selected.ranges[0].count,60u);
    EXPECT_EQ(selected.ranges[1].first,360u);
    EXPECT_EQ(selected.ranges[1].count,24u);
    selected.optimize(0.1,false);
    ASSERT_EQ(selected.size,1u);
    EXPECT_EQ(selected.ranges[0].count,384u);
}

TEST(Render, PackedLayerReuseAndEdit) {
    const auto root=fixture::make_f1("reuse_packed");
    std::string features="UNITS=MM\n$1 r1000\nP 10 5 1 P 0 0;\n";
    for (int i=0;i<150;++i)
        features+="S P 0;\nOB 4 5 I\nOC 4 5 3 5 N\nOE\nSE\n";
    fixture::write_file(root/"steps"/"pcb"/"layers"/"top"/"features",features);
    auto doc=std::make_shared<edb::PcbDocument>();
    auto result=easydrc::io::import_odb_directory(*doc,root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step=doc->current_root_step();
    edb::Flash flash;
    {
        auto view=doc->read();
        for (auto ref : *view.by_layer("top"))
            if (ref.type==edb::EntityType::Flash) flash=*view.find<edb::Flash>(ref.id);
    }
    ASSERT_TRUE(flash.symbol_id.valid());
    OffscreenBoard target;
    ASSERT_TRUE(target.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine,QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas=qobject_cast<Canvas*>(object.get());
    ASSERT_TRUE(canvas);
    canvas->setParentItem(target.window.contentItem());
    canvas->setSize(target.size);
    canvas->camera({10,5},20);
    const auto& metrics=canvas->renderMetrics();
    auto settle=[&] { return QTest::qWaitFor([&]{target.drawAndWait();return !metrics.busy();},5000); };
    canvas->bind(doc,step,"top");
    ASSERT_TRUE(settle());
    const auto original=target.frame();
    ASSERT_GT(original.pixelColor(60,100).red(),150);
    canvas->bind(doc,step,"missing");
    ASSERT_TRUE(settle());
    for (int i=0;i<4;++i) target.drawAndWait();
    EXPECT_LT(target.frame().pixelColor(60,100).red(),20);
    canvas->bind(doc,step,"top");
    ASSERT_TRUE(settle());
    EXPECT_EQ(metrics.cacheHits.load(),1u);
    EXPECT_GT(metrics.poolHits.load(),0u);
    EXPECT_EQ(target.frame(),original);
    flash.location={6500000,2500000};
    ASSERT_TRUE(doc->modify(flash).ok);
    ASSERT_TRUE(settle());
    const auto edited=target.frame();
    EXPECT_LT(edited.pixelColor(200,100).red(),20);
    EXPECT_GT(edited.pixelColor(260,100).red(),150);
    EXPECT_GT(edited.pixelColor(60,100).red(),150);
    canvas->bind(doc,step,"top");
    ASSERT_TRUE(settle());
    EXPECT_EQ(metrics.cacheHits.load(),0u);
    EXPECT_EQ(target.frame(),edited);
    canvas->bind(doc,step,"missing");
    ASSERT_TRUE(settle());
    flash.location={5000000,2500000};
    ASSERT_TRUE(doc->modify(flash).ok);
    canvas->bind(doc,step,"top");
    ASSERT_TRUE(settle());
    EXPECT_EQ(metrics.cacheHits.load(),0u);
    EXPECT_EQ(target.frame(),original);
}

TEST(Render, AsyncInitialEditAndRebind) {
    const auto root=fixture::make_f1("async_initial");
    std::string features="UNITS=MM\n$1 r1000\n";
    for (int i=0; i<600; ++i) features+="P 3 5 1 P 0 0;\n";
    features+="P 10 5 1 P 0 0;\n";
    fixture::write_file(root/"steps"/"pcb"/"layers"/"top"/"features",features);
    auto doc=std::make_shared<edb::PcbDocument>();
    auto result=easydrc::io::import_odb_directory(*doc,root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step=doc->current_root_step();
    edb::Flash flash;
    {
        auto view=doc->read();
        for (auto ref : *view.by_layer("top")) {
            if (ref.type!=edb::EntityType::Flash) continue;
            const auto* candidate=view.find<edb::Flash>(ref.id);
            if (candidate->location.x()==5000000) flash=*candidate;
        }
    }
    ASSERT_TRUE(flash.symbol_id.valid());
    OffscreenBoard target;
    ASSERT_TRUE(target.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine,QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas=qobject_cast<Canvas*>(object.get());
    ASSERT_TRUE(canvas);
    canvas->setParentItem(target.window.contentItem());
    canvas->setSize(target.size);
    canvas->bind(doc,step,"top");
    canvas->camera({10,5},20);
    target.drawAndWait();
    EXPECT_TRUE(canvas->renderMetrics().collecting || canvas->renderMetrics().initialJobs.load());
    // A pending fused capture must never overwrite a more recent edit.
    flash.location={6500000,2500000};
    ASSERT_TRUE(doc->modify(flash).ok);
    ASSERT_TRUE(QTest::qWaitFor([&]{target.drawAndWait();return !canvas->renderMetrics().busy();},5000));
    auto frame=target.frame();
    EXPECT_LT(frame.pixelColor(200,100).red(),20);
    EXPECT_GT(frame.pixelColor(260,100).red(),150);
    canvas->bind(doc,step,"top");
    target.drawAndWait();
    canvas->bind(doc,step,"no-such-layer");
    target.drawAndWait();
    EXPECT_FALSE(canvas->renderMetrics().compiling.load());
    EXPECT_LT(target.frame().pixelColor(260,100).red(),20);
}

TEST(Render, AsyncRefinementAndRebind) {
    const auto root = fixture::make_f1("async_refinement");
    fixture::write_file(root/"steps"/"pcb"/"layers"/"top"/"features",
        "UNITS=MM\nS P 0;\nOB 9 5 I\nOC 9 5 5 5 N\nOE\nOB 8.9999 5 H\nOC 8.9999 5 5 5 N\nOE\nSE\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    auto result=easydrc::io::import_odb_directory(*doc,root);
    ASSERT_TRUE(result.ok) << result.error;
    OffscreenBoard target;
    ASSERT_TRUE(target.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_TRUE(canvas);
    canvas->setParentItem(target.window.contentItem());
    canvas->setSize(target.size);
    const auto step=doc->current_root_step();
    canvas->bind(doc,step,"top");
    canvas->camera({9,5},20000);
    target.drawAndWait();
    EXPECT_GT(canvas->renderMetrics().pending.load(),0u);
    const auto bytes=canvas->uploadedBytes();
    ASSERT_TRUE(QTest::qWaitFor([&]{
        target.drawAndWait();
        return canvas->renderMetrics().refinements.load()>0 && !canvas->renderMetrics().pending.load();
    },5000));
    EXPECT_GT(canvas->uploadedBytes(),bytes);
    const auto fine=target.frame();
    EXPECT_GT(fine.pixelColor(199,100).red(),115);
    canvas->camera({9,5},80000);
    target.drawAndWait();
    canvas->bind(doc,step,"top");
    canvas->camera({5,5},16);
    target.drawAndWait();
    EXPECT_EQ(canvas->renderMetrics().pending.load(),0u);
    EXPECT_EQ(canvas->renderMetrics().refinements.load(),1u);
}

TEST(Render, AllCopperSpatialViews) {
    const QString output = qEnvironmentVariable("EASYDRC_SPATIAL_REPORT");
    if (output.isEmpty()) GTEST_SKIP() << "Set EASYDRC_SPATIAL_REPORT to record copper layer views";
    ASSERT_TRUE(QDir().mkpath(output));
    QFile report(output+"/frames.csv");
    ASSERT_TRUE(report.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QTextStream csv(&report);
    csv << "board,layer,view,scale,x,y,first_ms,p50_ms,p95_ms,triangles,calls,upload_delta,refinements,filled,ready_ms,stall_ms,bind_ms,initial_jobs\n";
    OffscreenBoard target({1280,720});
    ASSERT_TRUE(target.initialize());
    auto* rhi = target.control.rhi();
    printf("%s %s\n", rhi->backendName(),rhi->driverInfo().deviceName.constData());
    QQmlEngine engine;
    QQmlComponent component(&engine,QUrl("qrc:/pcb/Canvas.qml"));
    for (auto board : {"rk3368_v1_0","sailwind_nbiot-1"}) {
        auto doc = std::make_shared<edb::PcbDocument>();
        auto result = easydrc::io::import_odb_directory(*doc,std::filesystem::path(__FILE__).parent_path().parent_path()/"data"/board);
        ASSERT_TRUE(result.ok) << result.error;
        const auto step=doc->current_root_step();
        std::map<int,std::string> layers;
        edb::Box boardBox;
        {
            const auto snapshot=doc->read();
            boardBox=snapshot.profile_bounds(step);
            const auto* ids=snapshot.by_type(edb::EntityType::LayerDefinition);
            ASSERT_NE(ids,nullptr);
            for (const auto id : *ids) {
                auto* layer=snapshot.find<edb::LayerDefinition>(id);
                if (layer && layer->valid && layer->matrix_context==edb::LayerContext::Board &&
                    (layer->matrix_type==edb::LayerType::Signal || layer->matrix_type==edb::LayerType::PowerGround ||
                     layer->matrix_type==edb::LayerType::Mixed)) layers[layer->row]=layer->name;
            }
        }
        ASSERT_EQ(layers.size(),4u);
        for (const auto& [row,layer] : layers) {
            SCOPED_TRACE(layer);
            const auto input=easydrc::view::readLayer(doc->read(),step,layer);
            edb::Box box=boardBox;
            QPointF focus;
            double best=0;
            for (const auto& [ref,obj] : input.objects) {
                const auto* surface=std::get_if<edb::Surface>(&obj);
                if (!surface || !surface->outline) continue;
                if (boardBox.empty()) box+=surface->bbox();
                for (const auto& island : surface->outline->islands()) {
                    auto scan=[&](const edb::Contour& ring) {
                        for (const auto& edge : ring) if (const auto* arc=std::get_if<edb::Arc>(&edge)) {
                            auto [a,t]=arc->angles();
                            double r=arc->radius()*edb::kQ_MM;
                            if (std::abs(t)<=.60 || r<=best) continue;
                            best=r;
                            focus={edb::coord_to_mm(arc->center.x())+r*std::cos(a+.47*t),
                                   edb::coord_to_mm(arc->center.y())+r*std::sin(a+.47*t)};
                        }
                    };
                    // On the negative plane the exterior arc is clipped away by the
                    // board profile. The inner contour is the visible copper edge.
                    if (!input.negative) scan(island.outer);
                    for (const auto& hole : island.holes) scan(hole);
                }
            }
            ASSERT_GT(best,0);
            const QPointF center(edb::coord_to_mm(box.center().x()),edb::coord_to_mm(box.center().y()));
            const double fit=std::min(1200./edb::coord_to_mm(box.width()),680./edb::coord_to_mm(box.height()));
            std::unique_ptr<QObject> object(component.create());
            auto* canvas=qobject_cast<Canvas*>(object.get());
            ASSERT_TRUE(canvas);
            canvas->setParentItem(target.window.contentItem());
            canvas->setSize(target.size);
            QElapsedTimer bindClock;
            bindClock.start();
            canvas->bind(doc,step,layer);
            const double bindMs=bindClock.nsecsElapsed()/1e6;
            const auto& metrics=canvas->renderMetrics();
            for (int view=0; view<3; ++view) {
                const auto pos=view ? focus : center;
                const double scale=view==0 ? fit : view==1 ? 1500. : 200.;
                const char* label=view==0 ? "full" : view==1 ? "arc" : "mirror";
                QElapsedTimer clock;
                clock.start();
                canvas->setMirrored(view==2);
                canvas->camera(pos,scale);
                target.drawAndWait();
                const double first=clock.nsecsElapsed()/1e6;
                double stall=first;
                while (metrics.busy() && clock.elapsed()<30000) {
                    QThread::msleep(1);
                    const auto start=clock.nsecsElapsed();
                    target.drawAndWait();
                    stall=std::max(stall,(clock.nsecsElapsed()-start)/1e6);
                }
                const double ready=clock.nsecsElapsed()/1e6;
                ASSERT_FALSE(metrics.compiling.load());
                ASSERT_EQ(metrics.pending.load(),0u);
                EXPECT_EQ(metrics.initialJobs.load(),1u);
                ASSERT_FALSE(metrics.busy());
                EXPECT_LE(metrics.peakBytes.load(),2097152u);
                auto image=target.frame();
                auto name=QString("%1-%2-%3").arg(board,QString::fromStdString(layer),label);
                ASSERT_TRUE(image.save(output+"/"+name+".png"));
                int filled=0;
                for (int y=0; y<image.height(); ++y) {
                    const auto* pixels=image.constScanLine(y);
                    for (int x=0; x<image.width(); ++x) filled+=pixels[4*x]>115;
                }
                EXPECT_GT(filled,0) << name.toStdString();
                EXPECT_LT(filled,image.width()*image.height()) << name.toStdString();
                const auto bytes=canvas->uploadedBytes();
                uint64_t triangles=0,calls=0;
                std::vector<double> times;
                for (int i=-12; i<120; ++i) {
                    clock.restart();
                    canvas->camera(pos+QPointF(90*std::sin(.22*i),55*std::cos(.19*i))/scale,
                                   scale*(1+.12*std::sin(.15*i)));
                    target.drawAndWait();
                    if (i<0) continue;
                    times.push_back(clock.nsecsElapsed()/1e6);
                    triangles+=metrics.triangles.load();
                    calls+=metrics.calls.load();
                }
                std::sort(times.begin(),times.end());
                csv<<board<<','<<QString::fromStdString(layer)<<','<<label<<','<<scale<<','<<pos.x()<<','<<pos.y()
                   <<','<<first<<','<<times[59]<<','<<times[113]<<','<<triangles/120.<<','<<calls/120.<<','
                   <<canvas->uploadedBytes()-bytes<<','<<metrics.refinements.load()<<','<<filled
                   <<','<<ready<<','<<stall<<','<<bindMs<<','<<metrics.initialJobs.load()<<Qt::endl;
            }
        }
    }
}

struct MemorySample {
    uint64_t working=0, committed=0, peakWorking=0, peakCommit=0;
    void sample() {
#ifdef Q_OS_WIN
        PROCESS_MEMORY_COUNTERS_EX info{};
        info.cb=sizeof(info);
        if (GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info),sizeof(info))) {
            peakWorking=info.PeakWorkingSetSize;
            peakCommit=info.PeakPagefileUsage;
            working=std::max<uint64_t>(working,info.WorkingSetSize);
            committed=std::max<uint64_t>(committed,info.PrivateUsage);
        }
#endif
    }
};

// Logical allocation sizes complement the process counters. Do not sum these
// estimates into RSS: the allocator and GPU driver also retain committed pages.
void writeResidency(const QString& output,const edb::ReadView& view,const MemorySample& before,
                    const MemorySample& imported,const MemorySample& loaded,const MemorySample& hidden) {
    QFile file(output+"/residency.csv");
    ASSERT_TRUE(file.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QTextStream out(&file);
    out<<"name,bytes\n";
    auto sample=[&](QString name,const MemorySample& s) {
        out<<name<<"_ws,"<<s.working<<"\n"<<name<<"_private,"<<s.committed<<"\n";
    };
    sample("before",before); sample("imported",imported); sample("loaded",loaded); sample("hidden",hidden);
    // Pool rows include inline headers but exclude separately allocated strings.
    out<<"store,"<<view.store().memory_bytes()<<"\n";
    for (auto type : edb::kPayloadTypes)
        out<<"pool_"<<edb::to_string(type)<<','<<view.store().pool(type).memory_bytes()<<"\n";
    uint64_t source=0,locators=0,netData=0,contours=0,relations=0;
    std::set<const std::string*> files;
    for (const auto& entry : view.sources().files())
        for (auto& bytes : {entry.second.bytes,entry.second.text})
            if (bytes && files.insert(bytes.get()).second) source+=bytes->capacity();
    auto countLocator=[&](const edb::SourceLocator& loc) {
        for (auto* s : {&loc.file,&loc.fingerprint})
            if (s->capacity()>15) locators+=s->capacity()+1; // MSVC string heap
    };
    std::set<const edb::OutlineBlock*> outlines;
    view.for_each([&](edb::EntityPayloadRef payload) {
        std::visit([&](auto ref) { countLocator(ref.get().header.source); },payload);
        if (auto n=std::get_if<std::reference_wrapper<const edb::NetIntent>>(&payload)) {
            const auto& net=n->get();
            netData+=net.members.capacity()*sizeof(edb::NetMember)+net.points.capacity()*sizeof(edb::NetPoint);
            for (const auto& member : net.members) countLocator(member.source);
        }
        if (auto s=std::get_if<std::reference_wrapper<const edb::Surface>>(&payload)) {
            auto* o=s->get().outline.get();
            if (!o || !outlines.insert(o).second) return;
            contours+=o->islands().capacity()*sizeof(edb::SurfaceIsland);
            for (auto& island : o->islands()) {
                contours+=island.outer.capacity()*sizeof(edb::CurveSegment)+island.holes.capacity()*sizeof(edb::Contour);
                for (auto& h : island.holes) contours+=h.capacity()*sizeof(edb::CurveSegment);
            }
        }
    });
    for (auto& entry : view.indexes().net_objects) relations+=entry.second.capacity()*sizeof(edb::EntityRef);
    for (auto& entry : view.indexes().object_nets) relations+=entry.second.capacity()*sizeof(edb::EntityRef);
    out<<"source_files,"<<source<<"\nlocator_strings,"<<locators<<"\nnet_arrays,"<<netData
       <<"\nsurface_contours,"<<contours<<"\nnet_index_arrays,"<<relations<<"\n";
}

TEST(Render, ExternalCopperLoad) {
    const auto root=qEnvironmentVariable("EASYDRC_ODB_SAMPLES");
    const auto output=qEnvironmentVariable("EASYDRC_SPATIAL_REPORT");
    if (root.isEmpty() || output.isEmpty()) GTEST_SKIP() << "Optional external ODB samples";
    ASSERT_TRUE(QDir().mkpath(output));
    QFile report(output+"/external.csv");
    ASSERT_TRUE(report.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QTextStream csv(&report);
    csv<<"board,layer,bind_ms,first_ms,ready_ms,stall_ms,initial_jobs,filled,mirror_calls,mirror_p95_ms,refinements,capture_ms,compile_ms,upload_ms,upload_frames,peak_bytes,total_bytes,full_calls,draw_ms,events_ms,sync_ms,render_ms,finish_ms,mirror_triangles,mirror_p50_ms,working_peak,private_peak,working_ready,private_ready,gpu_bytes,cpu_mesh_bytes,row,full_ms,import_ws_peak,import_commit_peak,process_ws_peak,process_commit_peak,pool_bytes,pool_hits,cached_mesh_bytes,cache_hits,import_ws,import_private,pid,poll_ms,frames_to_full\n";
    const auto only=qEnvironmentVariable("EASYDRC_SINGLE_BOARD");
    if (only.isEmpty()) GTEST_SKIP() << "Use tools/bench_layer_switch.py for isolated processes";
    OffscreenBoard target({1280,720});
    ASSERT_TRUE(target.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine,QUrl("qrc:/pcb/Canvas.qml"));
    const bool profile=qEnvironmentVariableIsSet("EASYDRC_FPGA_PROFILE");
    for (auto board : {"fpga_logic_pi","demo2","hqv6s_gf_vup_gcv02_05141330","odb++_pcb_2026-12-18.tgz","rk3368_v1_0","sailwind_nbiot-1"}) {
        if (profile && std::string(board)!="fpga_logic_pi") continue;
        if (only!=QString::fromLatin1(board)) continue;
        auto doc=std::make_shared<edb::PcbDocument>();
        auto path=std::filesystem::path(root.toStdWString())/board;
        if (std::string(board)=="rk3368_v1_0" || std::string(board)=="sailwind_nbiot-1")
            path=std::filesystem::path(__FILE__).parent_path().parent_path()/"data"/board;
        MemorySample before;
        before.sample();
        auto result=path.extension()==".tgz" ? easydrc::io::import_odb_archive(*doc,path)
                                             : easydrc::io::import_odb_directory(*doc,path);
        ASSERT_TRUE(result.ok) << board << result.error;
        MemorySample imported;
        imported.sample();
        auto step=doc->current_root_step();
        std::map<int,std::string> layers;
        edb::Box box;
        {
            const auto snapshot=doc->read();
            box=edb::board_feature_bounds(snapshot,step);
            auto ids=snapshot.by_type(edb::EntityType::LayerDefinition);
            ASSERT_TRUE(ids);
            for (auto id : *ids) {
                auto* l=snapshot.find<edb::LayerDefinition>(id);
                if (l && l->valid && l->matrix_context==edb::LayerContext::Board &&
                    (l->matrix_type==edb::LayerType::Signal || l->matrix_type==edb::LayerType::Mixed ||
                     l->matrix_type==edb::LayerType::PowerGround)) layers.emplace(l->row,l->name);
            }
        }
        ASSERT_FALSE(box.empty());
        ASSERT_FALSE(layers.empty());
        printf("external %s features %zu layers %zu\n",board,result.features,layers.size());
        const QPointF center(edb::coord_to_mm(box.center().x()),edb::coord_to_mm(box.center().y()));
        const auto fit=std::min(1200./edb::coord_to_mm(box.width()),680./edb::coord_to_mm(box.height()));
        std::unique_ptr<QObject> owner;
        if (profile) {
            layers.clear();
            for (int i=0;i<8;++i) {
                layers.emplace(2*i,"inner_layer1");
                layers.emplace(2*i+1,"top_layer");
            }
        }
        for (const auto& [row,layer] : layers) {
            SCOPED_TRACE(layer);
            QPointF focus=center;
            QElapsedTimer timer;
            timer.start();
            // Recreate the layer as CanvasView's Loader does.
            owner.reset();
            owner.reset(component.create());
            auto* canvas=qobject_cast<Canvas*>(owner.get());
            ASSERT_TRUE(canvas);
            canvas->setSize(target.size);
            canvas->setParentItem(target.window.contentItem());
            canvas->setMirrored(false);
            const auto& metrics=canvas->renderMetrics();
            const auto priorBytes=canvas->uploadedBytes(), priorJobs=metrics.initialJobs.load();
            MemorySample peakMemory,readyMemory;
            peakMemory.sample();
            canvas->bind(doc,step,layer);
            const double bind=timer.nsecsElapsed()/1e6;
            timer.restart();
            canvas->camera(center,fit);
            target.drawAndWait();
            const double first=timer.nsecsElapsed()/1e6;
            double stall=first+bind;
            auto worst=target.last;
            peakMemory.sample();
            qint64 pollNs=0;
            unsigned framesToFull=1;
            while (metrics.busy() && timer.elapsed()<60000) {
                const auto prior=timer.nsecsElapsed();
                QThread::msleep(1);
                const auto start=timer.nsecsElapsed();
                pollNs+=start-prior;
                ++framesToFull;
                target.drawAndWait();
                const double frameMs=(timer.nsecsElapsed()-start)/1e6;
                if (frameMs>stall) { stall=frameMs; worst=target.last; }
                peakMemory.sample();
            }
            const double ready=timer.nsecsElapsed()/1e6;
            readyMemory.sample();
            const auto gpuBytes=metrics.gpuBytes.load(),cpuBytes=metrics.cpuMeshBytes.load();
            ASSERT_FALSE(metrics.busy());
            EXPECT_LE(metrics.peakBytes.load(),2097152u);
            const auto fullCalls=metrics.calls.load(), drawNs=metrics.drawNs.load();
            const auto totalBytes=canvas->uploadedBytes()-priorBytes;
            const auto peak=metrics.peakBytes.load(), frames=metrics.uploadFrames.load(), upload=metrics.uploadNs.load();
            ASSERT_FALSE(metrics.compiling.load());
            ASSERT_EQ(metrics.pending.load(),0u);
            ASSERT_GT(metrics.completedFrames.load(),0u);
            auto frame=target.frame();
            int filled=0, best=INT_MAX;
            for (int y=0; y<frame.height(); ++y) {
                auto a=frame.constScanLine(y);
                for (int x=0; x<frame.width(); ++x) {
                    filled+=a[4*x]>115;
                    if (x>0 && (a[4*x]>115)!=(a[4*x-4]>115)) {
                        int distance=std::abs(x-640)+std::abs(y-360);
                        if (distance<best) { best=distance; focus=canvas->worldAt({double(x),y+.5}); }
                    }
                }
            }
            ASSERT_GT(filled,0);
            if (!profile) ASSERT_TRUE(frame.save(output+QString("/%1-%2-full.png").arg(board).arg(row)));
            canvas->setMirrored(true);
            canvas->camera(focus,200);
            ASSERT_TRUE(QTest::qWaitFor([&]{target.drawAndWait();return !metrics.busy();},60000));
            auto local=target.frame();
            if (!profile) ASSERT_TRUE(local.save(output+QString("/%1-%2-mirror.png").arg(board).arg(row)));
            ASSERT_FALSE(local.isNull());
            std::vector<double> times;
            uint64_t calls=0, triangles=0;
            for (int i=-8; i<60; ++i) {
                timer.restart();
                canvas->camera(focus+QPointF(.45*std::sin(i*.22),.275*std::cos(i*.19)),200*(1+.12*std::sin(.15*i)));
                target.drawAndWait();
                if (i>=0) { times.push_back(timer.nsecsElapsed()/1e6); calls+=metrics.calls.load(); triangles+=metrics.triangles.load(); }
            }
            std::sort(times.begin(),times.end());
            MemorySample process;
            process.sample();
            csv<<board<<','<<QString::fromStdString(layer)<<','<<bind<<','<<first<<','<<ready<<','<<stall<<','<<metrics.initialJobs.load()-priorJobs<<','<<filled
               <<','<<calls/60.<<','<<times[56]<<','<<metrics.refinements.load()
               <<','<<metrics.captureNs.load()/1e6<<','<<metrics.compileNs.load()/1e6<<','<<upload/1e6<<','<<frames
               <<','<<peak<<','<<totalBytes<<','<<fullCalls<<','<<drawNs/1e6<<','<<worst.events<<','<<worst.sync
               <<','<<worst.render<<','<<worst.finish<<','<<triangles/60.<<','<<times[29]
               <<','<<peakMemory.working<<','<<peakMemory.committed<<','<<readyMemory.working
               <<','<<readyMemory.committed<<','<<gpuBytes<<','<<cpuBytes<<','<<row<<','<<bind+ready<<','<<imported.peakWorking<<','<<imported.peakCommit
               <<','<<process.peakWorking<<','<<process.peakCommit<<','<<metrics.poolBytes.load()<<','<<metrics.poolHits.load()
               <<','<<metrics.cachedMeshBytes.load()<<','<<metrics.cacheHits.load()<<','<<imported.working<<','<<imported.committed
               <<','<<QCoreApplication::applicationPid()<<','<<pollNs/1e6<<','<<framesToFull<<Qt::endl;
        }
        MemorySample loaded,hidden;
        loaded.sample();
        owner.reset();
        target.drawAndWait();
        ASSERT_TRUE(QThreadPool::globalInstance()->waitForDone(30000));
        QTest::qWait(200);
        target.drawAndWait();
        hidden.sample();
        writeResidency(output,doc->read(),before,imported,loaded,hidden);
        doc.reset();
        QTest::qWait(200);
        MemorySample closed;
        closed.sample();
        QFile tail(output+"/residency.csv");
        ASSERT_TRUE(tail.open(QIODevice::Append));
        QTextStream(&tail)<<"closed_ws,"<<closed.working<<"\nclosed_private,"<<closed.committed<<"\n";
    }
}

TEST(Render, CopperBoards) {
    const QString output = qEnvironmentVariable("EASYDRC_CURVE_REPORT");
    if (output.isEmpty()) GTEST_SKIP() << "Set EASYDRC_CURVE_REPORT to record PCB frames";
    ASSERT_TRUE(QDir().mkpath(output));
    const auto data = std::filesystem::path(__FILE__).parent_path().parent_path()/"data";
    OffscreenBoard target({1280, 720});
    ASSERT_TRUE(target.initialize());
    auto* rhi = target.control.rhi();
    printf("%s %s\n", rhi->backendName(), rhi->driverInfo().deviceName.constData());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    for (auto board : {"rk3368_v1_0", "sailwind_nbiot-1"}) {
        const bool rk = board[0] == 'r';
        auto doc = std::make_shared<edb::PcbDocument>();
        const auto result = easydrc::io::import_odb_directory(*doc, data/board);
        ASSERT_TRUE(result.ok) << result.error;
        const auto step = doc->current_root_step();
        const auto layer = rk ? "GND1" : "_ART003.PHO-";
        auto input = easydrc::view::readLayer(doc->read(), step, layer);
        ASSERT_FALSE(input.objects.empty());
        edb::Box bounds;
        QPointF focus, circleCenter;
        double best = 0;
        for (const auto& [ref, obj] : input.objects) {
            const auto* s = std::get_if<edb::Surface>(&obj);
            if (!s || !s->outline) continue;
            bounds += s->bbox();
            for (const auto& island : s->outline->islands()) {
                auto scan = [&](const edb::Contour& ring) {
                    for (const auto& edge : ring) if (auto arc = std::get_if<edb::Arc>(&edge)) {
                        const auto [a,t] = arc->angles();
                        const double radius = arc->radius()*edb::kQ_MM;
                        if (radius > best && std::abs(t) > 0.6) {
                            best = radius;
                            circleCenter = {edb::coord_to_mm(arc->center.x()),edb::coord_to_mm(arc->center.y())};
                            focus = QPointF(edb::coord_to_mm(arc->center.x()) + radius*std::cos(a+0.47*t),
                                            edb::coord_to_mm(arc->center.y()) + radius*std::sin(a+0.47*t));
                        }
                    }
                };
                scan(island.outer);
                for (const auto& hole : island.holes) scan(hole);
            }
        }
        ASSERT_GT(best, 0);
        const double fit = std::min(1200.0/edb::coord_to_mm(bounds.width()), 680.0/edb::coord_to_mm(bounds.height()));
        QPointF center(edb::coord_to_mm(bounds.center().x()), edb::coord_to_mm(bounds.center().y()));
        std::unique_ptr<QObject> object(component.create());
        auto* canvas = qobject_cast<Canvas*>(object.get());
        ASSERT_TRUE(canvas);
        canvas->setParentItem(target.window.contentItem());
        canvas->setSize(target.size);
        canvas->bind(doc, step, layer);
        for (bool zoom : {false, true}) {
            const auto pos = zoom ? focus : center;
            const auto scale = zoom ? 1500.0 : fit;
            QElapsedTimer clock;
            clock.start();
            canvas->camera(pos, scale);
            target.drawAndWait();
            const double first = clock.nsecsElapsed()/1e6;
            ASSERT_TRUE(QTest::qWaitFor([&]{
                target.drawAndWait();
                return !canvas->renderMetrics().busy();
            },10000));
            target.drawAndWait();
            const auto frame = target.frame();
            const auto name = QString::fromLatin1(board) + (zoom ? "-arc" : "-full");
            ASSERT_TRUE(frame.save(output + "/" + name + ".png"));
            int filled = 0;
            for (int y=0; y<frame.height(); ++y)
                for (int x=0; x<frame.width(); ++x) filled += frame.pixelColor(x,y).red()>115;
            EXPECT_GT(filled, 100);
            EXPECT_LT(filled, frame.width()*frame.height()-100);
            if (zoom) {
                // The selected edge is isolated in the central band on these two fixtures.
                int wrong = 0, checked = 0;
                for (int y=91; y<630; ++y) for (int x=291; x<990; ++x) {
                    const auto delta = canvas->worldAt({x+.5,y+.5})-circleCenter;
                    const double dist = scale*(std::hypot(delta.x(),delta.y())-best);
                    if (std::abs(dist)>=12 || std::abs(dist)<=.25) continue;
                    ++checked;
                    if ((frame.pixelColor(x,y).red()>115) != (rk ? dist<0 : dist>0)) ++wrong;
                }
                EXPECT_GT(checked,10000);
                EXPECT_EQ(wrong,0);
                printf("%s sampled %d mismatches %d\n",board,checked,wrong);
            }
            const auto bytes = canvas->uploadedBytes();
            std::vector<double> times;
            for (int i=-8; i<60; ++i) {
                clock.restart();
                canvas->camera(pos+QPointF(35*std::sin(.22*i),25*std::cos(.19*i))/scale,
                               scale*(1+.12*std::sin(.15*i)));
                target.drawAndWait();
                if (i>=0) times.push_back(clock.nsecsElapsed()/1e6);
            }
            std::sort(times.begin(),times.end());
            printf("%s center %.7f %.7f scale %.2f pixels %d first_ms %.3f p50_ms %.3f p95_ms %.3f bytes %llu delta %llu\n",
                   qPrintable(name), pos.x(), pos.y(), scale, filled, first, times[29], times[56],
                   bytes, canvas->uploadedBytes()-bytes);
        }
        easydrc::view::LayerCache cache;
        cache.prepare2D(input);
        size_t patches=0, adaptive=0;
        for (const auto& [ref,mesh] : cache.meshes) {
            patches += mesh.curves.size()/3;
            adaptive += mesh.adaptive;
        }
        EXPECT_GT(patches,0u);
        printf("%s patches %zu adaptive_meshes %zu\n", board, patches, adaptive);
    }
}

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

int rowForKey(const QAbstractItemModel* model, const QString& key) {
    if (!model)
        return -1;
    const int role = roleFor(model, QByteArrayLiteral("key"));
    if (role < 0)
        return -1;
    for (int row = 0; row < model->rowCount(); ++row) {
        if (model->index(row, 0).data(role).toString() == key)
            return row;
    }
    return -1;
}

QString documentViewKey(const easydrc::app::ProjectWorkspace& workspace,
                        const QString& kind,
                        const QString& modelKey = {},
                        int projectIndex = -1) {
    for (const auto& value : workspace.documentViews()) {
        const auto view = value.toMap();
        if (view.value(QStringLiteral("kind")).toString() == kind &&
            (projectIndex < 0 ||
             view.value(QStringLiteral("projectIndex")).toInt() ==
                 projectIndex) &&
            (kind != QStringLiteral("3d") ||
             view.value(QStringLiteral("modelKey")).toString() == modelKey)) {
            return view.value(QStringLiteral("viewKey")).toString();
        }
    }
    return {};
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

std::filesystem::path filesystemPath(const QString& path) {
#ifdef Q_OS_WIN
    return std::filesystem::path(path.toStdWString());
#else
    const auto encoded = path.toLocal8Bit();
    return std::filesystem::path(encoded.constData());
#endif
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

bool canReadStepGeometry(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open())
        return false;
    STEPControl_Reader reader;
    if (reader.ReadStream("easydrc-step-export.step", input) != IFSelect_RetDone)
        return false;
    reader.SetSystemLengthUnit(1.0);
    return reader.NbRootsForTransfer() > 0 && reader.TransferRoots() > 0 &&
           !reader.OneShape().IsNull();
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

TEST(Render, GerberSourcePixels) {
    auto root = fixture::make_f1("gerber-canvas");
    auto doc = std::make_shared<edb::PcbDocument>();
    auto result = easydrc::io::import_odb_directory(*doc, root);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = doc->current_root_step();
    OffscreenBoard surface({2200, 1600});
    ASSERT_TRUE(surface.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_NE(canvas, nullptr);
    canvas->setParentItem(surface.window.contentItem());
    canvas->setSize(surface.size);
    canvas->bind(doc, step, "top");
    canvas->camera({7, 5}, 100);
    surface.frame();
    auto image = surface.frame();
    ASSERT_TRUE(image.save(pathString(root.parent_path() / "canvas.png")));
    auto v = doc->read();
    for (auto &layer : easydrc::io::gerberLayers(v,step)) {
        if (layer.name != "top") continue;
        std::ofstream out(root.parent_path() / "canvas.gbr");
        easydrc::io::writeGerber(out, v, step, layer.id);
        return;
    }
    FAIL() << "Top copper missing";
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
    line.seg = edb::Edge(line.seg.p1(),edb::Point(3500000,1000000));
    ASSERT_TRUE(doc->modify(line).ok);
    image = frame();
    EXPECT_GT(image.pixelColor(120,160).red(),150);
    EXPECT_EQ(canvas->uploadedBytes()-before,32u);
    before = canvas->uploadedBytes();
    canvas->pan(8,4);
    const QPointF boardCenter = canvas->boardCenter();
    const double zoomBeforeCenteredWheel = canvas->zoom();
    EXPECT_NE(canvas->center(), boardCenter);
    canvas->zoomCentered(1.1);
    EXPECT_EQ(canvas->center(), boardCenter);
    EXPECT_NEAR(canvas->zoom(), zoomBeforeCenteredWheel * 1.1, 0.0001);
    frame();
    EXPECT_EQ(canvas->uploadedBytes(),before);
    canvas->camera(QPointF(10,5),20);
    ASSERT_TRUE(doc->remove(line.header.id, edb::EntityType::LineStroke).ok);
    image = frame();
    EXPECT_LT(image.pixelColor(120,160).red(),20);
    EXPECT_EQ(canvas->uploadedBytes(),before);
    line.header.id = {};
    line.seg = edb::Edge(edb::Point(500000,4000000),edb::Point(3500000,4000000));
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

TEST(Render, CenteredZoomUsesSharedFeatureBoundsWithoutProfile) {
    const auto root = fixture::make_f1("render_feature_center_fallback");
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, root).ok);
    const auto step = doc->current_root_step();

    std::vector<edb::EntityId> profiles;
    {
        const auto view = doc->read();
        const auto* surfaces = view.by_type(edb::EntityType::Surface);
        ASSERT_NE(surfaces, nullptr);
        for (auto id : *surfaces) {
            const auto* surface = view.find<edb::Surface>(id);
            if (surface && surface->role == edb::SurfaceRole::BoardProfile)
                profiles.push_back(id);
        }
    }
    ASSERT_FALSE(profiles.empty());
    for (auto id : profiles)
        ASSERT_TRUE(doc->remove(id, edb::EntityType::Surface).ok);
    EXPECT_TRUE(doc->read().profile_bounds(step).empty());

    easydrc::app::ProjectSession session(
        doc, step, QStringLiteral("fallback"),
        pathString(root), QStringLiteral("top"));
    session.setBoardModelPersistenceEnabled(false);
    const QPointF expectedCenter = session.boardBoundsMm().center();
    ASSERT_FALSE(session.boardBoundsMm().isEmpty());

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
    canvas->camera(expectedCenter + QPointF(7.0, -3.0), 12.0);
    EXPECT_NE(canvas->center(), expectedCenter);
    EXPECT_EQ(canvas->boardCenter(), expectedCenter);

    canvas->zoomCentered(1.25);
    EXPECT_EQ(canvas->center(), expectedCenter);
    EXPECT_NEAR(canvas->zoom(), 15.0, 0.0001);
}

TEST(Render, Detached2DViewFitsNewStepAfterStepSwitch) {
    const auto root = fixture::make_f1("render_detached_step_switch");
    fixture::fs::copy(root / "steps" / "pcb", root / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);
    easydrc::app::ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(root), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

    Canvas canvas;
    canvas.setSize(QSizeF(400.0, 300.0));
    session->attachCanvas(&canvas);
    session->fitView();
    canvas.camera(QPointF(100.0, 100.0), 17.0);
    session->attachCanvas(nullptr);

    session->activateStep(QStringLiteral("second"));
    ASSERT_EQ(session->stepName(), QStringLiteral("second"));
    ASSERT_FALSE(session->boardBoundsMm().isEmpty());
    session->attachCanvas(&canvas);
    session->restoreView();

    EXPECT_EQ(canvas.center(), session->boardBoundsMm().center());
    const double expectedZoom =
        std::min(400.0 * 0.9 / session->boardBoundsMm().width(),
                 300.0 * 0.9 / session->boardBoundsMm().height());
    EXPECT_NEAR(canvas.zoom(), expectedZoom, 1e-9);
    EXPECT_NE(canvas.zoom(), 17.0);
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
    repeat.edits.push_back({flash, 1, 0, edb::round_mm_to_coord(1), 0, 0, edb::EntityType::Flash});
    ASSERT_TRUE(doc.modify(repeat).ok);
    input = capture();
    cache.reset(input);
    EXPECT_EQ(flashPositions(cache), (std::vector<double>{3, 34, 63, 93}));
}


TEST(Render, ComponentLayerAndSelectionRespectPlacements) {
    const auto job = fixture::make_f2("component_panel");
    fixture::add_component_layer(job);
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto result = easydrc::io::import_odb_directory(*doc, job);
    ASSERT_TRUE(result.ok) << result.error;
    const auto root = doc->current_root_step();
    const auto layer = easydrc::view::readLayer(doc->read(), root, "comp_+_top");
    ASSERT_EQ(layer.components.size(), 8u);
    EXPECT_TRUE(layer.objects.empty());
    EXPECT_EQ(layer.components.front().shape, layer.components.back().shape);
    EXPECT_EQ(layer.components.front().placement.map(*layer.components.front().shape->marker), QPointF(10,4));
    easydrc::app::ProjectSession session(doc, root, "test", "", "comp_+_top");
    session.pickObject({40,6.5}, 100, false);
    ASSERT_EQ(session.pickedCount(), 1);
    auto property = [&](QString name) {
        for (const auto& row : session.objectProperties())
            if (row.toMap().value("key") == name) return row.toMap().value("value").toString();
        return QString();
    };
    EXPECT_EQ(property("位号"), "U1");
    EXPECT_EQ(property("引脚数"), "2");
    EXPECT_TRUE(property("位置").startsWith("40"));
    EXPECT_TRUE(session.camSelection().contains("error"));
    session.setPickMask(15);
    EXPECT_FALSE(session.hasPickedObject());
    session.setPickMask(32);
    session.camPick({46,5}, 100, true, 0);
    EXPECT_EQ(property("位号"), "U2");
    session.pickObject({43,5}, 100, false);
    EXPECT_FALSE(session.hasPickedObject());
    session.pickObject({40,5}, 100, true);
    ASSERT_TRUE(session.hasPickedObject());

    OffscreenBoard target;
    ASSERT_TRUE(target.initialize());
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/pcb/Canvas.qml"));
    std::unique_ptr<QObject> object(component.create());
    auto* canvas = qobject_cast<Canvas*>(object.get());
    ASSERT_TRUE(canvas);
    canvas->setParentItem(target.window.contentItem());
    canvas->setSize(target.size);
    canvas->camera({25,5}, 10);
    session.updateHighlight(canvas);
    target.frame();
    for (bool mirrored : {false, true}) {
        canvas->setMirrored(mirrored);
        const auto image = target.frame();
        auto lit = [&](double x) {
            const auto p = canvas->screenAt({x,5}).toPoint();
            return image.pixelColor(p).red() > 100;
        };
        EXPECT_TRUE(lit(39)); // clicked occurrence's rotated edge
        EXPECT_FALSE(lit(9)); // same definition on first board
    }
    session.setLayerVisible(session.layers()->rowOf("comp_+_top"), false);
    EXPECT_FALSE(session.hasPickedObject());
    session.pickObject({40,5}, 100, false);
    EXPECT_FALSE(session.hasPickedObject());
}

TEST(Render, ObjectPickingFiltersGeometryAndIsolatesPanelOccurrences) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f2("pick_panel")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    const auto revision = doc->current_revision();
    auto pick = [&](int mask, QPointF point) {
        session.setPickMask(mask);
        session.pickObject(point, 100, false);
        return !session.objectProperties().isEmpty();
    };
    EXPECT_TRUE(pick(1, {5, 5}));
    EXPECT_FALSE(pick(2, {5, 5}));
    EXPECT_TRUE(pick(2, {0, 0}));
    EXPECT_TRUE(pick(8, {13.5, 5}));
    EXPECT_FALSE(pick(8, {14.25, 5})); // hole
    EXPECT_TRUE(pick(8, {15, 5})); // island
    EXPECT_FALSE(pick(4, {33.45, 2.45})); // bbox corner outside round flash
    ASSERT_TRUE(pick(4, {33, 2}));
    EXPECT_TRUE(session.camSelection().contains("error"));
    EXPECT_FALSE(session.camEdit("delete", session.camSelection()).isEmpty());
    const auto mm = session.objectProperties();
    session.setUnit("mil");
    EXPECT_NE(mm, session.objectProperties());
    session.setPickMask(3);
    EXPECT_TRUE(session.objectProperties().isEmpty());
    ASSERT_TRUE(pick(15, {33, 2}));
    session.setLayerVisible(session.layers()->rowOf("top"), false);
    EXPECT_TRUE(session.objectProperties().isEmpty());
    EXPECT_FALSE(pick(15, {33, 2}));
    EXPECT_EQ(revision, doc->current_revision());
}

TEST(Cam, EditGeometryHistoryAndGerber) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f1("cam_geometry")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    const auto before = session.visibleObjectCount();
    auto count = [&] {
        auto* layers = session.layers();
        return layers->data(layers->index(layers->rowOf("top")), easydrc::app::LayerListModel::CountRole).toInt();
    };
    auto gerber = [&] {
        auto snapshot = doc->read();
        std::ostringstream out;
        easydrc::io::writeGerber(out, snapshot, snapshot.root_step(), snapshot.layer_id("top"));
        return out.str();
    };
    const auto initial = count();
    const auto fingerprint = doc->content_fingerprint();
    QVariantMap line{{"kind", "line"}, {"x", 11}, {"y", 2}, {"x2", 13}, {"y2", 2}, {"width", 0.3}};
    ASSERT_EQ(session.camEdit("add", line), QString());
    EXPECT_TRUE(session.dirty());
    EXPECT_TRUE(session.odbExportSnapshot().files().empty());
    EXPECT_EQ(count(), initial + 1);
    EXPECT_EQ(session.visibleObjectCount(), before + 1);
    session.setPickMask(1);
    session.pickObject({12, 2}, 100, true);
    auto edit = session.camSelection();
    ASSERT_EQ(edit.value("kind"), "line");
    edit["width"] = 0.42;
    edit["negative"] = true;
    edit["y"] = edit["y2"] = 1;
    ASSERT_EQ(session.camEdit("modify", edit), QString());
    EXPECT_FALSE(session.hasPickedObject());
    session.pickObject({12, 2}, 100, false);
    EXPECT_FALSE(session.hasPickedObject());
    session.pickObject({12, 1}, 100, false);
    EXPECT_TRUE(session.camSelection().value("negative").toBool());
    EXPECT_FALSE(session.camEdit("delete", edit).isEmpty()); // stale selection
    const auto output = gerber();
    EXPECT_NE(output.find("C,0.420000"), std::string::npos);
    EXPECT_NE(output.find("%LPC*%"), std::string::npos);
    EXPECT_NE(output.find("X11000000Y1000000D02"), std::string::npos);
    ASSERT_EQ(session.camEdit("delete", session.camSelection()), QString());
    EXPECT_EQ(count(), initial);
    EXPECT_EQ(gerber().find("C,0.420000"), std::string::npos);
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_EQ(gerber(), output);
    EXPECT_TRUE(session.canRedo());
    ASSERT_EQ(session.camEdit("redo", {}), QString());
    for (int i = 0; i < 3; ++i) ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_FALSE(session.canUndo());
    EXPECT_FALSE(session.dirty());
    EXPECT_EQ(doc->content_fingerprint(), fingerprint);
    session.setUnit("mil");
    QVariantMap pad{{"kind", "pad"}, {"x", 400}, {"y", 100}, {"rotation", 0}, {"width", 40}, {"height", 20}};
    ASSERT_EQ(session.camEdit("add", pad), QString());
    EXPECT_FALSE(session.canRedo());
    EXPECT_NE(gerber().find("R,1.016000X0.508000"), std::string::npos);
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_EQ(doc->content_fingerprint(), fingerprint); // includes the new aperture
}

TEST(Cam, ArcApertureSurfaceAndInvalidInput) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f1("cam_shapes")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    const auto revision = doc->current_revision();
    QVariantMap arc{{"kind", "arc"}, {"x", 8}, {"y", 3}, {"start", 0}, {"sweep", 0}, {"radius", 1}, {"width", 0.3}};
    EXPECT_FALSE(session.camEdit("add", arc).isEmpty());
    arc["sweep"] = -90;
    session.hideAllLayers();
    EXPECT_FALSE(session.camEdit("add", arc).isEmpty());
    session.showAllLayers();
    EXPECT_EQ(doc->current_revision(), revision);
    ASSERT_EQ(session.camEdit("add", arc), QString());
    session.setPickMask(2);
    session.pickObject({9, 3}, 100, false);
    auto edit = session.camSelection();
    EXPECT_DOUBLE_EQ(edit.value("sweep").toDouble(), -90);
    edit["sweep"] = 360;
    ASSERT_EQ(session.camEdit("modify", edit), QString());
    session.setPickMask(4);
    session.pickObject({3, 2}, 100, false);
    edit = session.camSelection();
    ASSERT_EQ(edit.value("kind"), "circle");
    edit["width"] = 1.8;
    ASSERT_EQ(session.camEdit("modify", edit), QString());
    session.setPickMask(1);
    session.pickObject({5, 5}, 100, false);
    EXPECT_DOUBLE_EQ(session.camSelection().value("width").toDouble(), 1.0);
    session.setPickMask(8);
    session.pickObject({13.5, 5}, 100, false);
    edit = session.camSelection();
    ASSERT_EQ(edit.value("kind"), "surface");
    edit["dx"] = -2;
    ASSERT_EQ(session.camEdit("modify", edit), QString());
    session.pickObject({12.25, 5}, 100, false);
    EXPECT_FALSE(session.hasPickedObject()); // translated hole
    session.pickObject({13, 5}, 100, false);
    EXPECT_TRUE(session.hasPickedObject()); // translated island
    QVariantMap rect{{"kind", "rect"}, {"x", 19}, {"y", 2}, {"x2", 17}, {"y2", 1}};
    ASSERT_EQ(session.camEdit("add", rect), QString());
    session.pickObject({18, 1.5}, 100, false);
    edit = session.camSelection();
    ASSERT_EQ(edit.value("kind"), "rect");
    edit["x"] = "nan";
    EXPECT_FALSE(session.camEdit("modify", edit).isEmpty());
    edit["x"] = 9000;
    EXPECT_FALSE(session.camEdit("modify", edit).isEmpty());
    edit["x"] = 16;
    EXPECT_EQ(session.camEdit("modify", edit), QString());
}

TEST(Cam, ParticipatingLayersCrossingSelectionAndBatchHistory) {
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto root = fixture::make_f1("cam_multiple");
    fixture::write_file(root / "steps/pcb/layers/bot/features", R"(UNITS=MM
$2 r2000
P 5 5 2 P 0 0;
)");
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, root).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    auto* model = session.layers();
    const int bot = model->rowOf("bot");
    session.setPickMask(4);
    session.setLayerVisible(bot, true);
    session.camPick({5, 5}, 200, false, 0);
    EXPECT_EQ(session.pickedCount(), 0);
    session.affectLayer(bot, true);
    session.camPick({5, 5}, 200, false, 0);
    EXPECT_EQ(session.pickedCount(), 1);
    session.camPick({3, 2}, 200, false, 2);
    session.camPick({3, 2}, 200, false, 2);
    EXPECT_EQ(session.pickedCount(), 2);
    session.camPick({5, 5}, 200, true, 1);
    EXPECT_EQ(session.pickedCount(), 1);
    session.camBox({1, 1}, {7, 7}, 0);
    ASSERT_EQ(session.pickedCount(), 2);
    const auto before = doc->content_fingerprint();
    auto fields = session.camSelection();
    fields["dx"] = 1.25;
    fields["negative"] = true;
    ASSERT_EQ(session.applyCamFields(fields), QString());
    EXPECT_EQ(session.pickedCount(), 2);
    ASSERT_EQ(session.camEdit("delete", session.camSelection()), QString());
    session.camSelectAll();
    EXPECT_EQ(session.pickedCount(), 0);
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    session.camPick({4.25, 2}, 200, true, 0);
    EXPECT_TRUE(session.camSelection().value("negative").toBool());
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_EQ(doc->content_fingerprint(), before);
    session.isolateLayer(model->rowOf("top"));
    EXPECT_FALSE(model->editable(bot));
    session.camSelectAll();
    EXPECT_EQ(session.pickedCount(), 1);
    session.camBox({3.1, 2.1}, {2.9, 1.9}, 0);
    EXPECT_EQ(session.pickedCount(), 0);
    session.camBox({3.1, 2.1}, {2.9, 1.9}, 0, true);
    EXPECT_EQ(session.pickedCount(), 1);
    session.setPickMask(8);
    session.camBox({14.4, 5.1}, {14.1, 4.9}, 0, true);
    EXPECT_EQ(session.pickedCount(), 0); // window entirely inside a cutout
    session.camBox({14.4, 5.1}, {13.9, 4.9}, 0, true);
    EXPECT_EQ(session.pickedCount(), 1);
    session.activateLayer(bot);
    EXPECT_TRUE(model->editable(bot));
    EXPECT_EQ(session.pickedCount(), 0);
}

TEST(Cam, TrueArcsContourUnitsAndSnaps) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f1("cam_arcs")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    EXPECT_EQ(session.camPoint({0.000003, -0.000003}), QPointF(0.000004, -0.000004));
    EXPECT_EQ(session.camSnap({3.02, 2}, 200, 3, 0, {}, 0).value("point").toPointF(), QPointF(3, 2));
    EXPECT_EQ(session.camSnap({10.01, 5}, 200, 1, 0, {}, 0).value("point").toPointF(), QPointF(10, 5));
    EXPECT_EQ(session.camSnap({2.13, -2.13}, 100, 4, 0.1, {}, 0).value("point").toPointF(), QPointF(2.1, -2.1));
    EXPECT_EQ(session.camSnap({2, 0.4}, 100, 0, 0, {}, 90).value("point").toPointF(), QPointF(2, 0));
    const auto major = session.camArc({1,0}, {-1,0}, {0,1});
    EXPECT_NEAR(major.value("sweep").toDouble(), -1.5 * edb::kPi, 1e-9);
    EXPECT_TRUE(session.camArc({0,0}, {1,1}, {2,2}).contains("error"));
    const QVariantMap center{{"kind", "centerArc"}, {"first", QPointF(22,3)}, {"via", QPointF(23,3)},
                             {"end", QPointF(22,5)}, {"width", 0.2}, {"clockwise", false}};
    ASSERT_EQ(session.camEdit("add", center), QString());
    session.camPick({23,3}, 100, false, 0);
    auto fields = session.camSelection();
    EXPECT_NEAR(fields.value("sweep").toDouble(), 90., 1e-9);
    auto endpoints = fields;
    endpoints["x2"] = 21.;
    endpoints["y2"] = 3.;
    ASSERT_EQ(session.applyCamFields(endpoints), QString());
    fields = session.camSelection();
    EXPECT_NEAR(fields.value("sweep").toDouble(), 180., 1e-9);
    endpoints = fields;
    endpoints["x2"] = 20.;
    EXPECT_FALSE(session.applyCamFields(endpoints).isEmpty());
    const auto fingerprint = doc->content_fingerprint();
    session.setUnit("inch");
    EXPECT_NEAR(session.camSelection().value("radius").toDouble(), 1./25.4, 1e-12);
    EXPECT_FALSE(session.applyCamFields(fields).isEmpty());
    session.setUnit("mil");
    EXPECT_EQ(session.applyCamFields(session.camSelection()), QString());
    EXPECT_EQ(doc->content_fingerprint(), fingerprint);
    const QVariantList parts{QVariantMap{{"end", QPointF(26,1)}},
                             QVariantMap{{"via", QPointF(27,2)}, {"end", QPointF(26,3)}}};
    ASSERT_EQ(session.camEdit("add", {{"kind", "contour"}, {"first", QPointF(24,1)}, {"segments", parts}}), QString());
    {
        auto v = doc->read();
        bool found = false;
        for (auto ref : *v.by_layer(v.root_step(), "top")) {
            if (ref.type != edb::EntityType::Surface) continue;
            auto* s = v.find<edb::Surface>(ref.id);
            if (s->bbox().left() != edb::round_mm_to_coord(24)) continue;
            auto& ring = s->outline->islands().front().outer;
            ASSERT_EQ(ring.size(), 3u);
            EXPECT_TRUE(std::holds_alternative<edb::Arc>(ring[1]));
            found = true;
        }
        EXPECT_TRUE(found);
        std::ostringstream out;
        easydrc::io::writeGerber(out, v, v.root_step(), v.layer_id("top"));
        EXPECT_NE(out.str().find("G03*"), std::string::npos);
    }
    const QVariantList crossing{QVariantMap{{"end", QPointF(2,2)}}, QVariantMap{{"end", QPointF(2,0)}},
                                QVariantMap{{"end", QPointF(0,2)}}};
    EXPECT_FALSE(session.camEdit("add", {{"kind", "contour"}, {"first", QPointF(0,0)}, {"segments", crossing}}).isEmpty());
}

TEST(Cam, PresetUnitsAndBrushCapabilities) {
    const auto root = fixture::make_f1("cam_brush");
    fixture::write_file(root / "steps/pcb/layers/top/features", R"(UNITS=MM
$1 r1000
$2 rect1200x600
L 0 5 10 5 1 P 0;
L 0 3 10 3 2 P 0;
)");
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, root).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    EXPECT_EQ(session.camLengthDecimals(), 6);
    EXPECT_DOUBLE_EQ(session.camPresetMm(edb::kQ_MM), edb::kQ_MM);
    EXPECT_EQ(session.camPresetMm(edb::kQ_MM / 2), 0);
    EXPECT_EQ(session.camPresetMm(5000), 0);
    session.setUnit("mil");
    EXPECT_EQ(session.camLengthDecimals(), 5);
    EXPECT_DOUBLE_EQ(session.camPresetMm(39.37008), 1.);
    session.setUnit("inch");
    EXPECT_EQ(session.camLengthDecimals(), 8);
    EXPECT_DOUBLE_EQ(session.camPresetMm(0.03937008), 1.);
    session.setPickMask(1);
    session.camSelectAll();
    ASSERT_EQ(session.pickedCount(), 2);
    auto fields = session.camSelection();
    EXPECT_FALSE(fields.contains("width"));
    fields["negative"] = true;
    ASSERT_EQ(session.applyCamFields(fields), QString());
    EXPECT_EQ(session.pickedPolarity(), 1);
    EXPECT_EQ(session.pickedCount(), 2);
}

TEST(Cam, CenterEditPreservesRoundedArcAndSelection) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f1("cam_center_edit")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    ASSERT_EQ(session.camEdit("add", {{"kind", "arc"}, {"x", 22}, {"y", 3}, {"radius", 1},
                                     {"start", 0}, {"sweep", 180}, {"width", 0.2}}), QString());
    session.camPick({23, 3}, 100, false, 0);
    auto fields = session.camSelection();
    ASSERT_EQ(fields.value("kind"), "arc");
    // Rounded endpoints may differ by a DBU in radius. A translation must preserve that difference.
    fields["x2"] = 21 - edb::kQ_MM;
    ASSERT_EQ(session.applyCamFields(fields), QString());
    const auto before = doc->content_fingerprint();
    QSignalSpy selection(&session, &easydrc::app::ProjectSession::pickedChanged);
    fields = session.camSelection();
    fields["x"] = 23;
    session.previewCamFields(fields);
    EXPECT_TRUE(selection.isEmpty());
    EXPECT_EQ(doc->content_fingerprint(), before);
    ASSERT_EQ(session.applyCamFields(fields), QString());
    EXPECT_EQ(selection.size(), 1);
    EXPECT_EQ(session.pickedCount(), 1);
    EXPECT_DOUBLE_EQ(session.camSelection().value("x2").toDouble(), 22 - edb::kQ_MM);
    const auto moved = doc->content_fingerprint();
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_EQ(doc->content_fingerprint(), before);
    session.camPick({23, 3}, 100, false, 0);
    selection.clear();
    ASSERT_EQ(session.camTransform("move", {}, {1, 0}, 0), QString());
    EXPECT_EQ(selection.size(), 1);
    EXPECT_EQ(doc->content_fingerprint(), moved);
}

TEST(Cam, BatchTranslationMatchesDragAndRejectsMixedWidth) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f1("cam_batch_move")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    session.camSelectAll();
    ASSERT_EQ(session.pickedCount(), 4);
    const auto before = doc->content_fingerprint();
    auto fields = session.camSelection();
    ASSERT_FALSE(fields.contains("width"));
    fields["width"] = 0.2;
    EXPECT_FALSE(session.applyCamFields(fields).isEmpty());
    EXPECT_EQ(doc->content_fingerprint(), before);
    fields.remove("width");
    fields["dx"] = 1.25;
    fields["dy"] = -edb::kQ_MM;
    ASSERT_EQ(session.applyCamFields(fields), QString());
    EXPECT_EQ(session.pickedCount(), 4);
    const auto moved = doc->content_fingerprint();
    EXPECT_NE(moved, before);
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    session.camSelectAll();
    ASSERT_EQ(session.camTransform("move", {}, {1.25, -edb::kQ_MM}, 0), QString());
    EXPECT_EQ(doc->content_fingerprint(), moved);
    session.closeDocument();
    session.camSelectAll();
    session.camBox({0, 0}, {10, 10}, 0);
    EXPECT_FALSE(session.hasPickedObject());
    EXPECT_EQ(session.camSnap({3.02, 2}, 200, 3, 0, {}, 0).value("kind").toInt(), 0);
    EXPECT_FALSE(session.applyCamFields(fields).isEmpty());
}

TEST(Cam, TransformBatchKeepsSourceAndIsAtomic) {
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, fixture::make_f1("cam_transform")).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    const auto before = doc->content_fingerprint();
    auto count = session.visibleObjectCount();
    session.camSelectAll();
    ASSERT_EQ(session.pickedCount(), 4);
    ASSERT_EQ(session.camTransform("copy", {0,0}, {30,0}, 0), QString());
    EXPECT_EQ(session.visibleObjectCount(), count + 4);
    EXPECT_EQ(session.pickedCount(), 4);
    ASSERT_EQ(session.camTransform("move", {0,0}, {1,0}, 0), QString());
    ASSERT_EQ(session.camTransform("mirrorX", {}, {}, 0), QString());
    ASSERT_EQ(session.camTransform("rotate", {}, {}, 90), QString());
    const auto moved = doc->content_fingerprint();
    EXPECT_FALSE(session.camTransform("move", {}, {0,4290}, 0).isEmpty());
    EXPECT_EQ(doc->content_fingerprint(), moved);
    session.setPickMask(4);
    session.camPick({2,34}, 200, false, 0);
    EXPECT_EQ(session.pickedCount(), 1);
    session.camPick({3,2}, 200, false, 2);
    EXPECT_EQ(session.pickedCount(), 2);
    for (int i = 0; i < 4; ++i) ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_EQ(doc->content_fingerprint(), before);
}

TEST(Render, LdoSelectComponentInWindow) {
    const auto job = qEnvironmentVariable("EASYDRC_LDO_DIR", QStringLiteral("D:/data/ODB++/LDO"));
    if (!QFileInfo::exists(job + "/matrix/matrix")) GTEST_SKIP() << "Optional LDO sample";
    easydrc::app::ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(job, "pcb", "comp_+_top").isEmpty());
    auto* session = workspace.currentSession();
    workspace.setActivePanel(QStringLiteral("图层"));
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/app/qml/Shell.qml"));
    ASSERT_TRUE(QTest::qWaitFor([&] { return !component.isLoading(); }, 30000));
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{"workspace", QVariant::fromValue(&workspace)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    ASSERT_TRUE(window) << component.errorString().toStdString();
    window->resize(1350,800);
    window->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window, 5000));
    auto* camera = qobject_cast<Canvas*>(visualItem(window->contentItem(), "boardCamera"));
    ASSERT_TRUE(camera);
    session->fitView();
    auto click = [&](QPointF world) {
        const auto p = camera->mapToScene(camera->screenAt(world)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, p);
    };
    click({26.15336908,15.87754254});
    ASSERT_EQ(session->pickedCount(), 1);
    EXPECT_TRUE(session->camSelection().value("error").toString().contains("器件只读"));
    ASSERT_TRUE(QTest::qWaitFor([&] { return visualItem(window->contentItem(), "selectionHighlight"); }, 2000));
    EXPECT_EQ(session->objectProperties().at(1).toMap().value("value").toString(), "U1");
    QTest::qWait(120);
    const auto shot = window->grabWindow();
    ASSERT_FALSE(shot.isNull());
    if (qEnvironmentVariableIsSet("EASYDRC_COMPONENT_SCREENSHOT"))
        EXPECT_TRUE(shot.save(qEnvironmentVariable("EASYDRC_COMPONENT_SCREENSHOT")));
    // The selected body's white edge must align with the logical camera even at high DPI.
    const QPointF edge = camera->mapToScene(camera->screenAt({22.45321138,15.87754254}));
    const auto pixel = (edge * shot.devicePixelRatio()).toPoint();
    EXPECT_GT(shot.pixelColor(pixel).blue(), 120);
    click({26, 20});
    EXPECT_FALSE(session->hasPickedObject());
}

TEST(Cam, CanvasToolsApplyAndUndo) {
    easydrc::app::ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(fixture::make_f1("cam_canvas"))).isEmpty());
    auto* session = workspace.currentSession();
    const auto initial = session->visibleObjectCount();
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl("qrc:/app/qml/Shell.qml"));
    ASSERT_TRUE(QTest::qWaitFor([&] { return !component.isLoading(); }, 30000));
    std::unique_ptr<QObject> object(component.createWithInitialProperties({{"workspace", QVariant::fromValue(&workspace)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    ASSERT_NE(window, nullptr) << component.errorString().toStdString();
    window->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window, 5000));
    auto click = [&](const QString& name) {
        QQuickItem* item = nullptr;
        if (!QTest::qWaitFor([&] {
                item = visualItem(window->contentItem(), name);
                return item && item->isVisible() && item->isEnabled() && item->width() > 0;
            }, 3000)) return false;
        // Visibility changes precede Flow layout. Click the rendered position, not the old slot.
        item->parentItem()->ensurePolished();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, item->mapToScene(item->boundingRect().center()).toPoint());
        QCoreApplication::processEvents();
        return true;
    };
    auto* toolbar = visualItem(window->contentItem(), "camToolbar");
    ASSERT_TRUE(toolbar);
    EXPECT_EQ(toolbar->property("tool").toString(), "select");
    EXPECT_FALSE(window->findChild<QObject*>("camDialog"));
    ASSERT_TRUE(click("camTool_circle"));
    auto* diameter = visualItem(window->contentItem(), "camPreset_diameterMm");
    ASSERT_NE(diameter, nullptr);
    session->setUnit("mil");
    QCoreApplication::processEvents();
    EXPECT_EQ(diameter->property("text").toString(), "39.37008");
    EXPECT_LE(diameter->property("contentWidth").toDouble() + diameter->property("leftPadding").toDouble()
              + diameter->property("rightPadding").toDouble(), diameter->width());
    if (qEnvironmentVariableIsSet("EASYDRC_CAM_SCREENSHOT")) {
        QTest::qWait(150);
        ASSERT_TRUE(window->grabWindow().save(qEnvironmentVariable("EASYDRC_CAM_SCREENSHOT") + ".mil.png"));
    }
    session->setUnit("inch");
    EXPECT_EQ(diameter->property("text").toString(), "0.03937008");
    session->setUnit("mm");
    EXPECT_EQ(diameter->property("text").toString(), "1");
    EXPECT_DOUBLE_EQ(toolbar->property("diameterMm").toDouble(), 1.0);
    auto* camera = visualItem(window->contentItem(), "boardCamera");
    ASSERT_TRUE(camera);
    const auto center = camera->mapToScene(camera->boundingRect().center()).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    ASSERT_EQ(session->visibleObjectCount(), initial + 1);
    ASSERT_TRUE(click("camTool_select"));
    session->setPickMask(4);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    ASSERT_TRUE(QTest::qWaitFor([&]{ return visualItem(window->contentItem(), "camField_width") != nullptr; }, 2000));
    auto* width = visualItem(window->contentItem(), "camField_width");
    ASSERT_TRUE(width);
    EXPECT_FALSE(visualItem(window->contentItem(), "camApply"));
    const auto history = session->exportDocument()->history_size();
    QSignalSpy previews(session, &easydrc::app::ProjectSession::camPreviewChanged);
    width->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_2);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !previews.empty(); }, 2000));
    EXPECT_EQ(session->exportDocument()->history_size(), history);
    EXPECT_DOUBLE_EQ(session->camSelection().value("width").toDouble(), 1.0);
    QTest::keyClick(window, Qt::Key_Escape);
    EXPECT_EQ(width->property("text").toString(), "1");
    EXPECT_EQ(session->exportDocument()->history_size(), history);
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    for (auto key : {Qt::Key_1, Qt::Key_Period, Qt::Key_2, Qt::Key_5}) QTest::keyClick(window, key);
    ASSERT_TRUE(click("camField_x"));
    EXPECT_DOUBLE_EQ(session->camSelection().value("width").toDouble(), 1.25);
    EXPECT_EQ(session->exportDocument()->history_size(), history + 1);
    // Changing polarity must update the inspector and the film under the selection
    // without an extra canvas click, even while a numeric editor has focus.
    auto pixelAtPad = [&] {
        auto frame = window->grabWindow();
        return frame.pixelColor(qRound(center.x() * frame.devicePixelRatio()),
                                qRound(center.y() * frame.devicePixelRatio()));
    };
    QTest::qWait(100);
    const auto positivePixel = pixelAtPad();
    ASSERT_TRUE(click("camNegative"));
    EXPECT_TRUE(session->camSelection().value("negative").toBool());
    EXPECT_TRUE(visualItem(window->contentItem(), "documentView_2d_0")->hasActiveFocus());
    EXPECT_TRUE(visualItem(window->contentItem(), "camNegative")->property("checked").toBool());
    EXPECT_FALSE(visualItem(window->contentItem(), "camPositive")->property("checked").toBool());
    QTest::qWait(100);
    EXPECT_NE(pixelAtPad(), positivePixel);
    if (qEnvironmentVariableIsSet("EASYDRC_CAM_SCREENSHOT"))
        ASSERT_TRUE(window->grabWindow().save(qEnvironmentVariable("EASYDRC_CAM_SCREENSHOT") + ".negative.png"));
    ASSERT_TRUE(click("camPositive"));
    EXPECT_FALSE(session->camSelection().value("negative").toBool());
    QTest::qWait(100);
    EXPECT_EQ(pixelAtPad(), positivePixel);
    if (qEnvironmentVariableIsSet("EASYDRC_CAM_SCREENSHOT")) {
        workspace.setActivePanel(QStringLiteral("图层"));
        QTest::qWait(180);
        ASSERT_TRUE(window->grabWindow().save(qEnvironmentVariable("EASYDRC_CAM_SCREENSHOT") + ".properties.png"));
    }
    ASSERT_TRUE(click("cam_delete"));
    EXPECT_EQ(session->visibleObjectCount(), initial);
    ASSERT_TRUE(click("cam_undo"));
    EXPECT_EQ(session->visibleObjectCount(), initial + 1);
    QTest::keyClick(window, Qt::Key_Y, Qt::ControlModifier);
    EXPECT_EQ(session->visibleObjectCount(), initial);
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(session->visibleObjectCount(), initial + 1);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    ASSERT_EQ(session->pickedCount(), 1);
    const auto beforeMove = session->exportDocument()->content_fingerprint();
    const auto moveHistory = session->exportDocument()->history_size();
    const auto destination = center + QPoint(100, 30);
    // The same gesture from the selected pad is a containment box in Select.
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, center);
    QTest::mouseMove(window, destination, 10);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, destination);
    EXPECT_EQ(session->pickedCount(), 0);
    EXPECT_EQ(session->exportDocument()->content_fingerprint(), beforeMove);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    ASSERT_TRUE(click("camTool_move"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, destination);
    const auto outside = camera->mapToScene(QPointF(-10, -10)).toPoint();
    for (const auto& end : {destination + QPoint(2, 1), outside}) {
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, destination);
        QTest::mouseMove(window, end, 10);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
        EXPECT_EQ(toolbar->property("tool").toString(), "move");
        EXPECT_EQ(session->pickedCount(), 1);
    }
    EXPECT_EQ(session->exportDocument()->history_size(), moveHistory);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, center);
    QTest::mouseMove(window, destination, 10);
    EXPECT_TRUE(toolbar->property("coordinates").toString().contains("ΔX"));
    EXPECT_EQ(session->exportDocument()->content_fingerprint(), beforeMove);
    if (qEnvironmentVariableIsSet("EASYDRC_CAM_SCREENSHOT")) {
        QTest::qWait(150);
        ASSERT_TRUE(window->grabWindow().save(qEnvironmentVariable("EASYDRC_CAM_SCREENSHOT") + ".move.png"));
    }
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseMove(window, destination + QPoint(20, 20), 10);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, destination + QPoint(20, 20));
    EXPECT_EQ(toolbar->property("tool").toString(), "select");
    ASSERT_EQ(session->pickedCount(), 1);
    EXPECT_EQ(session->exportDocument()->content_fingerprint(), beforeMove);
    QTest::keyClick(window, Qt::Key_M);
    ASSERT_EQ(toolbar->property("tool").toString(), "move");
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, center);
    QTest::mouseMove(window, destination, 10);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, destination);
    ASSERT_EQ(session->pickedCount(), 1);
    EXPECT_GT(session->camSelection().value("x").toDouble(), 10.);
    EXPECT_EQ(session->exportDocument()->history_size(), moveHistory + 1);
    ASSERT_EQ(toolbar->property("tool").toString(), "move");
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, destination);
    QTest::mouseMove(window, center, 10);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, center);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, center);
    EXPECT_EQ(toolbar->property("tool").toString(), "select");
    EXPECT_EQ(session->exportDocument()->history_size(), moveHistory + 1);
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(session->exportDocument()->content_fingerprint(), beforeMove);
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    const auto padCount = session->pickedCount();
    ASSERT_GT(padCount, 1);
    ASSERT_TRUE(click("camTool_move"));
    // A drag starting off the selection still moves the group in Move mode.
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, destination);
    QTest::mouseMove(window, center, 10);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, center);
    EXPECT_EQ(session->pickedCount(), padCount);
    EXPECT_NE(session->exportDocument()->content_fingerprint(), beforeMove);
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(session->exportDocument()->content_fingerprint(), beforeMove);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    ASSERT_TRUE(click("camTool_copy"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
    EXPECT_EQ(session->visibleObjectCount(), initial + 1);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, destination);
    EXPECT_EQ(session->visibleObjectCount(), initial + 2);
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(session->exportDocument()->content_fingerprint(), beforeMove);
    session->setPickMask(8);
    session->camPick({13.5, 5}, 200, false, 0);
    ASSERT_EQ(session->camSelection().value("kind"), "surface");
    ASSERT_TRUE(QTest::qWaitFor([&] { return visualItem(window->contentItem(), "camField_dx") != nullptr; }, 2000));
    QTest::qWait(50);
    ASSERT_TRUE(click("camField_dx"));
    ASSERT_TRUE(visualItem(window->contentItem(), "camField_dx")->hasActiveFocus());
    const auto beforeOffset = session->exportDocument()->history_size();
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_2);
    EXPECT_EQ(visualItem(window->contentItem(), "camField_dx")->property("text").toString(), "2");
    if (qEnvironmentVariableIsSet("EASYDRC_CAM_SCREENSHOT")) {
        QTest::qWait(230);
        ASSERT_TRUE(window->grabWindow().save(qEnvironmentVariable("EASYDRC_CAM_SCREENSHOT") + ".offset.png"));
    }
    QTest::keyClick(window, Qt::Key_Tab);
    EXPECT_EQ(session->exportDocument()->history_size(), beforeOffset + 1);
    auto* dy = visualItem(window->contentItem(), "camField_dy");
    ASSERT_TRUE(dy);
    EXPECT_TRUE(dy->hasActiveFocus()) << (window->activeFocusItem() ? window->activeFocusItem()->objectName().toStdString() : "none");
    EXPECT_EQ(visualItem(window->contentItem(), "camField_dx")->property("text").toString(), "0");
    QTest::keyClick(window, Qt::Key_Return);
    EXPECT_EQ(session->exportDocument()->history_size(), beforeOffset + 1);
    session->camPick({13.5, 5}, 200, false, 0);
    EXPECT_FALSE(session->hasPickedObject());
    ASSERT_TRUE(click("cam_undo"));
    ASSERT_TRUE(click("camTool_line"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center - QPoint(60, 50));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(60, 50));
    EXPECT_EQ(session->visibleObjectCount(), initial + 2);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(100, 0));
    EXPECT_EQ(session->visibleObjectCount(), initial + 3);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, center);
    EXPECT_EQ(toolbar->property("tool").toString(), "select");
    ASSERT_TRUE(click("camTool_contour"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(-100, 40));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(-50, 40));
    QTest::keyClick(window, Qt::Key_A);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(-20, 10));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(-50, -20));
    if (qEnvironmentVariableIsSet("EASYDRC_CAM_SCREENSHOT")) {
        QTest::qWait(150);
        ASSERT_TRUE(window->grabWindow().save(qEnvironmentVariable("EASYDRC_CAM_SCREENSHOT")));
    }
    QTest::keyClick(window, Qt::Key_Return);
    EXPECT_EQ(session->visibleObjectCount(), initial + 4) << toolbar->property("message").toString().toStdString();
    ASSERT_TRUE(click("camTool_arc"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(20, -100));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(70, -120));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(100, -80));
    EXPECT_EQ(session->visibleObjectCount(), initial + 5);
    ASSERT_TRUE(click("camTool_centerArc"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(50, 110));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(20, 110));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(50, 80));
    EXPECT_EQ(session->visibleObjectCount(), initial + 6);
    QTest::keyClick(window, Qt::Key_Escape);
    ASSERT_EQ(toolbar->property("tool").toString(), "select");
    session->setPickMask(15);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, center - QPoint(170, 170));
    QTest::mouseMove(window, center + QPoint(170, 170), 10);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, center + QPoint(170, 170));
    EXPECT_EQ(session->pickedCount(), 6);
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    EXPECT_EQ(session->pickedCount(), 10);
    QTest::keyClick(window, Qt::Key_Escape);
    EXPECT_FALSE(session->hasPickedObject());
    session->setPickMask(3);
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    ASSERT_EQ(session->pickedCount(), 6);
    ASSERT_TRUE(QTest::qWaitFor([&] { return visualItem(window->contentItem(), "camField_width") != nullptr; }, 2000));
    ASSERT_TRUE(click("camNegative"));
    EXPECT_TRUE(visualItem(window->contentItem(), "camNegative")->property("checked").toBool());
    ASSERT_TRUE(click("camPositive"));
    EXPECT_TRUE(visualItem(window->contentItem(), "camPositive")->property("checked").toBool());
    auto* batchWidth = visualItem(window->contentItem(), "camField_width");
    batchWidth->forceActiveFocus();
    batchWidth->setProperty("text", "0.35");
    QTest::keyClick(window, Qt::Key_Return);
    ASSERT_EQ(session->pickedCount(), 6);
    {
        auto v = session->exportDocument()->read();
        for (auto ref : *v.by_layer(v.root_step(), "top")) {
            if (ref.type == edb::EntityType::LineStroke)
                EXPECT_NEAR(v.find<edb::LineStroke>(ref.id)->width_mm, 0.35, 1e-12);
            if (ref.type == edb::EntityType::ArcStroke)
                EXPECT_NEAR(v.find<edb::ArcStroke>(ref.id)->width_mm, 0.35, 1e-12);
        }
    }
    session->setPickMask(8);
    ASSERT_EQ(session->camEdit("add", {{"kind", "rect"}, {"x", 15}, {"y", 4}, {"x2", 18}, {"y2", 6},
                                       {"negative", true}}), QString());
    session->camBox({12.5, 2.5}, {18.5, 7.5}, 0);
    ASSERT_EQ(session->pickedCount(), 2);
    EXPECT_EQ(session->pickedPolarity(), -1);
    EXPECT_FALSE(session->camSelection().contains("negative"));
    EXPECT_FALSE(window->close());
    auto* warning = window->findChild<QObject*>("discardCamChanges");
    ASSERT_NE(warning, nullptr);
    EXPECT_TRUE(warning->property("visible").toBool());
    EXPECT_TRUE(QMetaObject::invokeMethod(warning, "reject"));
    EXPECT_TRUE(window->isVisible());
    ASSERT_TRUE(session->hasPickedObject());
    auto* closeProject = window->findChild<QObject*>("closeProject");
    ASSERT_NE(closeProject, nullptr);
    ASSERT_TRUE(QMetaObject::invokeMethod(closeProject, "trigger"));
    ASSERT_TRUE(warning->property("visible").toBool());
    EXPECT_EQ(workspace.projectCount(), 1);
    ASSERT_TRUE(QMetaObject::invokeMethod(warning, "accept"));
    EXPECT_EQ(workspace.projectCount(), 0);
    EXPECT_FALSE(toolbar->isVisible());
}

TEST(Cam, DeleteAndUndoRestoreNetMembers) {
    const auto root = fixture::make_f1("cam_net");
    fixture::write_file(root / "steps/pcb/eda/data", R"(HDR cam
UNITS=MM
LYR top bot drill
NET GND ;0=3,1;ID=42
SNT TRC
FID C 0 0
FID C 0 2
)");
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, root).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    session.setPickMask(16);
    session.pickObject({3, 2}, 100, false);
    ASSERT_TRUE(session.hasPickedObject());
    ASSERT_TRUE(session.camSelection().contains("error"));
    session.setPickMask(4);
    session.pickObject({3, 2}, 100, false);
    edb::EntityRef pad;
    edb::EntityId net;
    {
        auto v = doc->read();
        for (auto ref : *v.by_layer(v.root_step(), "top"))
            if (ref.type == edb::EntityType::Flash) pad = ref;
        ASSERT_EQ(v.nets_for_object(pad).size(), 1u);
        net = v.nets_for_object(pad).front().id;
    }
    const auto initial = doc->read().objects_for_net(net).size();
    ASSERT_EQ(session.camEdit("delete", session.camSelection()), QString());
    EXPECT_TRUE(doc->read().nets_for_object(pad).empty());
    EXPECT_EQ(doc->read().objects_for_net(net).size(), initial - 1);
    ASSERT_EQ(session.camEdit("undo", {}), QString());
    EXPECT_EQ(doc->read().objects_for_net(net).size(), initial);
    EXPECT_EQ(doc->read().nets_for_object(pad).size(), 1u);
    EXPECT_FALSE(doc->dirty());
}

TEST(Render, NetworkFilterLdoCc1TraceAndPads) {
    const auto path = filesystemPath(qEnvironmentVariable("EASYDRC_LDO_ARCHIVE",
                                                        QStringLiteral("D:/data/ODB++/odb++_pcb_LDO.tgz")));
    if (!std::filesystem::exists(path)) GTEST_SKIP() << "LDO archive unavailable";
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto result = easydrc::io::import_odb_archive(*doc, path);
    ASSERT_TRUE(result.ok) << result.error;
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top_layer");
    session.setPickMask(16);
    // FIDs 1310, 1311 and 1312: vertical, horizontal and diagonal trace interiors.
    for (auto p : {QPointF(3.921, 20), QPointF(5.8, 16.8689), QPointF(4.3211, 17.2689)}) {
        session.pickObject(p, 200, false);
        const auto rows = session.objectProperties();
        ASSERT_GE(rows.size(), 4);
        EXPECT_EQ(rows[1].toMap()["value"].toString(), QStringLiteral("CC1"));
        EXPECT_EQ(rows[3].toMap()["value"].toString(), QStringLiteral("5"));
    }
}

TEST(Render, NetworkFilterPicksStrokeInteriorsAcrossVisiblePours) {
    const auto root = fixture::make_f1("pick_stroke_net");
    fixture::write_file(root / "steps/pcb/layers/top/features",
        "UNITS=MM\nS P 0;\nOB 0 0 I\nOS 12 0\nOS 12 10\nOS 0 10\nOS 0 0\nOE\nSE\n");
    fixture::write_file(root / "steps/pcb/layers/bot/features",
        "UNITS=MM\n$1 r203.2\n$2 r800\nL 1 2 8 2 1 P 0;\nA 8 2 10 4 8 4 1 P 0 N;\nP 1 2 2 P 0 0;\n");
    fixture::write_file(root / "steps/pcb/eda/data",
        "HDR pick\nUNITS=MM\nLYR top bot\nNET GND\nSNT TRC\nFID C 0 0\n"
        "NET SIG\nSNT TRC\nFID C 1 0\nSNT TRC\nFID C 1 1\nSNT TOP T 0 0\nFID C 1 2\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*doc, root).ok);
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    session.setLayerVisible(session.layers()->rowOf("bot"), true);
    for (int mask : {16, 16 | 4, 16 | 1, 16 | 2}) {
        session.setPickMask(mask);
        for (bool mirrored : {false, true}) {
            for (auto p : {QPointF(4, 2), QPointF(9.414214, 2.585786), QPointF(1, 2)}) {
                session.pickObject(p, 100, mirrored);
                const auto rows = session.objectProperties();
                ASSERT_GE(rows.size(), 4);
                EXPECT_EQ(rows[0].toMap()["value"].toString(), QStringLiteral("网络"));
                EXPECT_EQ(rows[1].toMap()["value"].toString(), QStringLiteral("SIG"));
                EXPECT_EQ(rows[3].toMap()["value"].toString(), QStringLiteral("3"));
            }
        }
    }
    session.setPickMask(16);
    session.setLayerVisible(session.layers()->rowOf("bot"), false);
    session.pickObject({4, 2}, 100, false);
    ASSERT_TRUE(session.hasPickedObject());
    EXPECT_EQ(session.objectProperties().at(1).toMap()["value"].toString(), QStringLiteral("GND"));
}

TEST(Render, NetPickingUsesExplicitMembersAndTracksVisibleLayers) {
    const auto root = fixture::make_f1("pick_net");
    fixture::write_file(root / "steps/pcb/layers/bot/features",
        "UNITS=MM\n$1 r1000\nP 5 5 1 P 0 0;\n");
    fixture::write_file(root / "steps/pcb/eda/data",
        "HDR pick\nUNITS=MM\nLYR top bot drill\n"
        "NET GND ;0=3,1;ID=42\nSNT TRC\nFID C 0 0\nFID C 1 0\n"
        "SNT TOP T 0 0\nFID C 0 2\n"
        "NET $NONE$ ;;ID=43\nSNT TRC\nFID C 0 1\n");
    auto doc = std::make_shared<edb::PcbDocument>();
    const auto result = easydrc::io::import_odb_directory(*doc, root);
    ASSERT_TRUE(result.ok) << result.error;
    easydrc::app::ProjectSession session(doc, doc->current_root_step(), "test", "", "top");
    auto property = [&](QString name) -> QString {
        for (const auto& item : session.objectProperties()) {
            const auto row = item.toMap();
            if (row.value("key").toString() == name) return row.value("value").toString();
        }
        return {};
    };
    session.pickObject({3, 2}, 100, false);
    EXPECT_EQ(property("类型"), QStringLiteral("焊盘"));
    EXPECT_EQ(property("网络"), QStringLiteral("GND"));
    session.setPickMask(16);
    session.pickObject({7, 5}, 100, false); // midpoint, away from both pads
    EXPECT_EQ(property("类型"), QStringLiteral("网络"));
    EXPECT_EQ(property("网络"), QStringLiteral("GND"));
    session.pickObject({3, 2}, 100, false);
    ASSERT_EQ(property("类型"), QStringLiteral("网络"));
    EXPECT_EQ(property("网络"), QStringLiteral("GND"));
    EXPECT_EQ(property("ID"), QStringLiteral("42"));
    EXPECT_EQ(property("0"), QStringLiteral("3"));
    EXPECT_EQ(property("高亮图元"), QStringLiteral("2"));
    session.setLayerVisible(session.layers()->rowOf("bot"), true);
    EXPECT_EQ(property("高亮图元"), QStringLiteral("3"));
    session.setLayerVisible(session.layers()->rowOf("top"), false);
    EXPECT_EQ(property("高亮图元"), QStringLiteral("1"));
    session.setLayerVisible(session.layers()->rowOf("bot"), false);
    EXPECT_FALSE(session.hasPickedObject());
    session.setLayerVisible(session.layers()->rowOf("top"), true);
    session.pickObject({0, 0}, 100, false);
    EXPECT_FALSE(session.hasPickedObject());
    session.setPickMask(31);
    session.pickObject({0, 0}, 100, false);
    EXPECT_EQ(property("类型"), QStringLiteral("圆弧"));
    session.pickObject({5, 5}, 100, false);
    EXPECT_EQ(property("类型"), QStringLiteral("直线"));
    EXPECT_EQ(property("网络"), QStringLiteral("GND"));
    // The smaller bottom pad beats the top trace in either orientation.
    session.setLayerVisible(session.layers()->rowOf("bot"), true);
    for (bool mirrored : {false, true}) {
        session.pickObject({5, 5}, 100, mirrored);
        EXPECT_EQ(property("类型"), QStringLiteral("焊盘"));
        EXPECT_EQ(property("图层"), QStringLiteral("bot"));
        EXPECT_EQ(property("网络"), QStringLiteral("GND"));
    }
    session.pickObject({5.52, 5}, 100, false);
    EXPECT_EQ(property("类型"), QStringLiteral("直线"));
    session.setPickMask(16);
    session.pickObject({5, 5}, 100, false);
    EXPECT_EQ(property("类型"), QStringLiteral("网络"));
    EXPECT_EQ(property("高亮图元"), QStringLiteral("3"));
    session.setPickMask(15);
    EXPECT_FALSE(session.hasPickedObject());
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

    session.pickObject({12, 5}, camera->zoom(), false);
    surface.frame();
    EXPECT_EQ(pixel(surface.frame(), 240), QColor(Qt::white));
    session.pickObject({10, 5}, camera->zoom(), false);
    EXPECT_EQ(pixel(surface.frame(), 240), topColor);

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


TEST(Dfm, RuleEditorManufacturingOptions) {
    using namespace easydrc::app;
    const auto path = fixture::make_f1("dfm-editor-manufacturing");
    fixture::write_file(path / "matrix/matrix", fixture::f1_matrix() +
                        "LAYER {\nNAME=mask\nROW=4\nCONTEXT=BOARD\nTYPE=SOLDER_MASK\nPOLARITY=POSITIVE\n}\n");
    fixture::write_file(path / "steps/pcb/layers/mask/features", "UNITS=MM\n");
    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);
    auto* editor = session->ruleEditor();
    editor->newGroup();
    editor->setGroupName(QStringLiteral("制造检查"));
    ASSERT_TRUE(editor->selectRuleByName(QStringLiteral("酸陷阱")));
    editor->setRuleEnabled(editor->currentRule(), true);
    EXPECT_TRUE(editor->angleVisible());
    editor->setMaxAngle(QStringLiteral("95"));
    EXPECT_FALSE(editor->save());
    EXPECT_EQ(editor->focusField(), QStringLiteral("maxAngle"));
    editor->setMaxAngle(QStringLiteral("45"));
    ASSERT_TRUE(editor->selectRuleByName(QStringLiteral("阻焊漏开窗")));
    editor->setRuleEnabled(editor->currentRule(), true);
    ASSERT_TRUE(editor->maskOptionsVisible());
    EXPECT_TRUE(editor->presenceOnly());
    EXPECT_TRUE(editor->padOptionsVisible());
    editor->clearLayers();
    editor->setLayerChecked(layerIndexFor(editor, QStringLiteral("bot")), true);
    ASSERT_EQ(editor->maskLayers().size(), 2);
    editor->selectMask(1);
    editor->setIncludeNonSmd(true);
    ASSERT_TRUE(editor->save()) << editor->message().toStdString();
    const auto& entries = session->dfmController().group().entries;
    ASSERT_EQ(entries.size(), 2u);
    EXPECT_EQ(entries[0].maxAngleDeg, 45);
    EXPECT_TRUE(entries[1].includeNonSmd);
    EXPECT_EQ(entries[1].target, "mask");
    editor->beginEdit();
    ASSERT_TRUE(editor->selectRuleByName(QStringLiteral("R2D-021")));
    EXPECT_EQ(editor->maskIndex(), 1);
    EXPECT_TRUE(editor->includeNonSmd());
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

    EXPECT_TRUE(editor->selectRuleByName(QStringLiteral("最小线宽")));
    EXPECT_EQ(editor->currentRule(), ruleIndexFor(editor, QStringLiteral("最小线宽")));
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
    EXPECT_DOUBLE_EQ(entry.bands.red, 70000.0);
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
    EXPECT_DOUBLE_EQ(exported.entries.front().bands.red, 65000.0);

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
    EXPECT_DOUBLE_EQ(legacy.entries.at(0).bands.red, 55000.0);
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
    EXPECT_DOUBLE_EQ(topEntry->bands.red, 70000.0);
    EXPECT_DOUBLE_EQ(botEntry->bands.red, 60000.0);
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

TEST(Workspace, GerberExportPublishesSelectedLayers) {
    using easydrc::app::ProjectWorkspace;
    ProjectWorkspace workspace;
    const auto source = fixture::make_f1("gerber-workspace");
    ASSERT_TRUE(workspace.openProject(pathString(source)).isEmpty());
    auto session = workspace.currentSession();
    QStringList names;
    for (const auto &row : workspace.gerberLayers())
        names << row.toMap()["name"].toString();
    ASSERT_TRUE(names.contains("top"));
    QTemporaryDir output;
    ASSERT_TRUE(output.isValid());
    workspace.exportGerber(session, session->stepName(), session->revisionLabel(),
                           QUrl::fromLocalFile(output.path()), {int(names.indexOf("top")), int(names.size()-1)});
    ASSERT_TRUE(QTest::qWaitFor([&]{ return !workspace.odbExportBusy(); }, 10000));
    QDir dir(output.path());
    auto folders = dir.entryList({"Gerber-*"}, QDir::Dirs);
    ASSERT_EQ(folders.size(), 1);
    ASSERT_TRUE(dir.cd(folders.front()));
    EXPECT_EQ(dir.entryList({"*.gbr"}, QDir::Files).size(), 2);
    EXPECT_TRUE(dir.exists("export-report.json"));
}

TEST(Workspace, FabricationBlocksIncompleteStack) {
    easydrc::app::ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(fixture::make_f1("fab-block"))).isEmpty());
    auto s = workspace.currentSession();
    QTemporaryDir output;
    ASSERT_TRUE(output.isValid());
    workspace.exportGerber(s,s->stepName(),s->revisionLabel(),QUrl::fromLocalFile(output.path()),{},true);
    ASSERT_TRUE(QTest::qWaitFor([&]{ return !workspace.odbExportBusy(); },10000));
    EXPECT_TRUE(QDir(output.path()).isEmpty());
    EXPECT_TRUE(workspace.logText().contains("生产资料包未生成"));
}

TEST(Workspace, FabricationSamples) {
    QString base = qEnvironmentVariable("EASYDRC_FAB_INPUT");
    const bool external = !base.isEmpty();
    if (!external) base = pathString(fixture::repo_root() / "data");
    QStringList sources;
    if (external) {
        QDirIterator scan(base, QDir::Files, QDirIterator::Subdirectories);
        while (scan.hasNext()) {
            auto f = scan.next();
            if (f.endsWith("/matrix/matrix", Qt::CaseInsensitive)) sources << QFileInfo(f).dir().absoluteFilePath("..");
            else if (f.endsWith(".tgz",Qt::CaseInsensitive)) sources << f;
        }
    } else {
        for (auto board : {"rk3368_v1_0", "sailwind_nbiot-1"})
            if (QDir(base + "/" + board).exists()) sources << base + "/" + board;
        if (sources.empty()) GTEST_SKIP() << "No local samples";
    }
    ASSERT_FALSE(sources.empty());
    sources.sort();
    QDir output(pathString(fixture::repo_root() / "build" / (external ? "fab-external" : "fab-local")));
    ASSERT_TRUE(QDir().mkpath(output.path()));
    QJsonArray report;
    for (auto path : sources) {
        path = QDir::cleanPath(path);
        SCOPED_TRACE(path.toStdString());
        std::cout << "FAB " << path.toStdString() << std::endl;
        edb::PcbDocument doc;
        auto result = QFileInfo(path).isDir() ? easydrc::io::import_odb_directory(doc,filesystemPath(path))
                                             : easydrc::io::import_odb_archive(doc,filesystemPath(path));
        QJsonObject row{{"source",path},{"features",qint64(result.features)},{"drills",qint64(result.drills)}};
        try {
            if (!result.ok) throw std::runtime_error(result.error);
            auto view = doc.read();
            auto zip = easydrc::app::exportFabrication(view, view.root_step(), output.path());
            row["package"] = zip;
            EXPECT_GT(QFileInfo(zip).size(), 0);
        } catch (const std::exception &e) {
            row["blocked"] = QString::fromUtf8(e.what());
            if (!external) ADD_FAILURE() << e.what();
        }
        report.append(row);
        QFile f(output.filePath("results.json"));
        ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        auto bytes = QJsonDocument(report).toJson();
        ASSERT_EQ(f.write(bytes), bytes.size());
    }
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
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:0:2d"));
    EXPECT_EQ(workspace.activeDocumentViewKind(), QStringLiteral("2d"));
    ASSERT_EQ(workspace.documentViews().size(), 1);
    EXPECT_EQ(workspace.documentViews().at(0).toMap()
                  .value(QStringLiteral("viewKey")).toString(),
              QStringLiteral("p:0:2d"));
    EXPECT_TRUE(workspace.documentViews().at(0).toMap()
                    .value(QStringLiteral("closeable")).toBool());
    ASSERT_TRUE(workspace.openProject(sourceB).isEmpty());
    auto* second = workspace.currentSession();
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);
    EXPECT_EQ(workspace.projectCount(), 2);
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:1:2d"));
    ASSERT_EQ(workspace.documentViews().size(), 2);
    EXPECT_EQ(workspace.documentViews().at(0).toMap()
                  .value(QStringLiteral("viewKey")).toString(),
              QStringLiteral("p:0:2d"));
    EXPECT_EQ(workspace.documentViews().at(1).toMap()
                  .value(QStringLiteral("viewKey")).toString(),
              QStringLiteral("p:1:2d"));
    EXPECT_TRUE(workspace.documentViews().at(0).toMap()
                    .value(QStringLiteral("closeable")).toBool());
    EXPECT_TRUE(workspace.documentViews().at(1).toMap()
                    .value(QStringLiteral("closeable")).toBool());
    ASSERT_NE(workspace.sessionAt(0), nullptr);
    EXPECT_FALSE(workspace.sessionAt(0)->sourcePath().isEmpty());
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
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:0:2d"));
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
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:1:2d"));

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
    EXPECT_TRUE(workspace.activeDocumentViewKey().isEmpty());
    EXPECT_FALSE(workspace.currentSession()->hasProject());
    EXPECT_FALSE(workspace.outputVisible());
}

TEST(Workspace, Closed2DViewDoesNotReopenAcrossProjects) {
    using easydrc::app::ProjectWorkspace;
    const auto firstPath = fixture::make_f1("workspace_closed_2d_first");
    const auto secondPath = fixture::make_f1("workspace_closed_2d_second");

    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(firstPath)).isEmpty());
    ASSERT_TRUE(workspace.openProject(pathString(secondPath)).isEmpty());
    ASSERT_EQ(workspace.projectCount(), 2);

    const QString first2D = documentViewKey(workspace, QStringLiteral("2d"));
    ASSERT_EQ(first2D, QStringLiteral("p:0:2d"));
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:1:2d"));
    ASSERT_TRUE(workspace.closeDocumentView(first2D));
    EXPECT_TRUE(documentViewKey(workspace, QStringLiteral("2d"), {}, 0)
                    .isEmpty());
    EXPECT_EQ(documentViewKey(workspace, QStringLiteral("2d"), {}, 1),
              QStringLiteral("p:1:2d"));

    workspace.activateProject(1);
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:1:2d"));
    workspace.activateProject(0);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_TRUE(workspace.activeDocumentViewKey().isEmpty());
    EXPECT_EQ(workspace.documentViews().size(), 1);
    EXPECT_TRUE(documentViewKey(workspace, QStringLiteral("2d"), {}, 0)
                    .isEmpty());

    ASSERT_TRUE(workspace.openProject(pathString(firstPath)).isEmpty());
    EXPECT_EQ(workspace.projectCount(), 2);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_TRUE(workspace.activeDocumentViewKey().isEmpty());
    EXPECT_EQ(workspace.documentViews().size(), 1);

    ASSERT_TRUE(workspace.openDocument2DView(0));
    EXPECT_EQ(workspace.activeDocumentViewKey(), first2D);
    EXPECT_EQ(workspace.documentViews().size(), 2);
}

TEST(Workspace, UnifiedDocumentViewsKeep2DAnd3DVisibleTogether) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("workspace_unified_views");
    fixture::fs::copy(path / "steps" / "pcb", path / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);
    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);
    QSignalSpy viewsSpy(&workspace, &ProjectWorkspace::documentViewsChanged);
    ASSERT_EQ(workspace.documentViews().size(), 1);
    EXPECT_EQ(workspace.documentViews().at(0).toMap()
                  .value(QStringLiteral("kind")).toString(),
              QStringLiteral("2d"));

    session->create3DModel();
    if (session->board3DThicknessRequired())
        session->submit3DThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));
    const auto modelKey = session->activeBoardModelKey();
    ASSERT_FALSE(modelKey.isEmpty());
    const auto modelViewKey =
        documentViewKey(workspace, QStringLiteral("3d"), modelKey);
    ASSERT_FALSE(modelViewKey.isEmpty());
    EXPECT_EQ(workspace.activeDocumentViewKey(), modelViewKey);

    const auto assertUnified = [&] {
        const auto views = workspace.documentViews();
        ASSERT_EQ(views.size(), 2);
        EXPECT_EQ(views.at(0).toMap().value(QStringLiteral("kind")).toString(),
                  QStringLiteral("2d"));
        EXPECT_EQ(views.at(1).toMap().value(QStringLiteral("kind")).toString(),
                  QStringLiteral("3d"));
        EXPECT_EQ(views.at(0).toMap().value(QStringLiteral("viewKey")).toString(),
                  QStringLiteral("p:0:2d"));
        EXPECT_EQ(views.at(1).toMap().value(QStringLiteral("viewKey")).toString(),
                  modelViewKey);
        for (int index = 0; index < views.size(); ++index) {
            const auto view = views.at(index).toMap();
            EXPECT_EQ(view.value(QStringLiteral("session"))
                          .value<easydrc::app::ProjectSession*>(),
                      session);
            EXPECT_TRUE(view.value(QStringLiteral("closeable")).toBool());
        }
    };
    assertUnified();
    EXPECT_GT(viewsSpy.count(), 0);
    EXPECT_EQ(workspace.activeDocumentViewKind(), QStringLiteral("3d"));
    const auto info = session->board3DInfo();
    EXPECT_GE(info.value(QStringLiteral("texturePixelsPerMm")).toDouble(),
              easydrc::view::kDefaultPixelsPerMm);

    QSignalSpy activeViewSpy(&workspace,
                             &ProjectWorkspace::activeDocumentViewChanged);
    ASSERT_TRUE(workspace.activateDocumentView(QStringLiteral("p:0:2d")));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              QStringLiteral("p:0:2d"), 1000);
    EXPECT_EQ(activeViewSpy.count(), 1);
    EXPECT_EQ(workspace.activeDocumentViewKind(), QStringLiteral("2d"));
    const int viewsAfterFocus = viewsSpy.count();
    assertUnified();

    ASSERT_TRUE(workspace.activateDocumentView(modelViewKey));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              modelViewKey, 1000);
    EXPECT_EQ(activeViewSpy.count(), 2);
    EXPECT_EQ(viewsSpy.count(), viewsAfterFocus);
    assertUnified();
    EXPECT_FALSE(workspace.activateDocumentView(QStringLiteral("missing")));
    EXPECT_EQ(workspace.activeDocumentViewKey(), modelViewKey);

    session->activateStep(QStringLiteral("second"));
    EXPECT_EQ(session->activeBoardModelKey(), QString());
    EXPECT_EQ(workspace.documentViews().size(), 2);
    EXPECT_TRUE(workspace.activateDocumentView(QStringLiteral("p:0:2d")));
    ASSERT_TRUE(session->boardModels()->snapshot(modelKey).meshReady);

    session->openBoardModel(modelKey);
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              modelViewKey, 30000);
    EXPECT_EQ(session->stepName(), QStringLiteral("pcb"));
    assertUnified();

    ASSERT_TRUE(workspace.closeDocumentView(modelViewKey));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              QStringLiteral("p:0:2d"), 1000);
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(workspace.documentViews().size(), 1);
    EXPECT_EQ(session->activeBoardModelKey(), modelKey);
    ASSERT_TRUE(session->boardModels()->snapshot(modelKey).meshReady);
    EXPECT_NE(rowForKey(session->tree(), modelKey), -1);

    session->openBoardModel(modelKey);
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              modelViewKey, 30000);
    assertUnified();

    ASSERT_TRUE(workspace.closeDocumentView(QStringLiteral("p:0:2d")));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              modelViewKey, 1000);
    EXPECT_EQ(workspace.documentViews().size(), 1);
    ASSERT_TRUE(workspace.openDocument2DView(0));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              QStringLiteral("p:0:2d"), 1000);
    assertUnified();

    session->deleteBoardModel(modelKey);
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              QStringLiteral("p:0:2d"), 1000);
    EXPECT_EQ(workspace.documentViews().size(), 1);
    EXPECT_TRUE(session->activeBoardModelKey().isEmpty());
}

TEST(Workspace, ClosingViewKeepsModelAndCreateCommandForcesRebuild) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("workspace_view_lifecycle");
    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

    std::atomic_int buildCalls{0};
    std::atomic_int surfaceCalls{0};
    session->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            buildCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });
    session->boardModels()->setSurfaceFunctionForTests(
        [&](const easydrc::view::BoardSurfaceInput&,
            easydrc::board3d::CancelCheck) {
            surfaceCalls.fetch_add(1, std::memory_order_relaxed);
            easydrc::view::BoardSurfaceImages result;
            result.top = QImage(8, 8, QImage::Format_RGBA8888);
            result.bottom = QImage(8, 8, QImage::Format_RGBA8888);
            result.top.fill(Qt::darkGreen);
            result.bottom.fill(Qt::darkBlue);
            result.size = QSize(8, 8);
            result.pixelsPerMm = 1.0;
            result.topAvailable = true;
            result.bottomAvailable = true;
            return result;
        });

    auto* tree = session->tree();
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("job"), false));
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("job"), true));
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("models"), true));
    session->activateStep(QStringLiteral("pcb"));
    const auto assertStepSelectionAndExpansion = [&] {
        const int stepRow = rowForKey(tree, QStringLiteral("step:pcb"));
        ASSERT_GE(stepRow, 0);
        EXPECT_TRUE(tree->index(stepRow).data(
            easydrc::app::ProjectTreeModel::SelectedRole).toBool());
        const int jobRow = rowForKey(tree, QStringLiteral("job"));
        ASSERT_GE(jobRow, 0);
        EXPECT_TRUE(tree->index(jobRow).data(
            easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
        const int modelsRow = rowForKey(tree, QStringLiteral("models"));
        ASSERT_GE(modelsRow, 0);
        EXPECT_TRUE(tree->index(modelsRow).data(
            easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
    };

    session->create3DModel();
    if (session->board3DThicknessRequired())
        session->submit3DThickness(easydrc::board3d::kDefaultThicknessMm,
                                   false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return buildCalls.load(std::memory_order_relaxed) == 1 &&
                   !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));
    const QString modelKey = session->activeBoardModelKey();
    ASSERT_FALSE(modelKey.isEmpty());
    const QString modelViewKey =
        documentViewKey(workspace, QStringLiteral("3d"), modelKey);
    ASSERT_FALSE(modelViewKey.isEmpty());
    EXPECT_EQ(workspace.activeDocumentViewKey(), modelViewKey);
    const auto firstMesh = session->boardModels()->activeMesh();
    ASSERT_NE(firstMesh, nullptr);
    assertStepSelectionAndExpansion();

    ASSERT_TRUE(workspace.closeDocumentView(modelViewKey));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return workspace.activeDocumentViewKey() ==
                   QStringLiteral("p:0:2d");
        },
        1000));
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(buildCalls.load(std::memory_order_relaxed), 1);
    EXPECT_EQ(surfaceCalls.load(std::memory_order_relaxed), 1);
    EXPECT_EQ(session->activeBoardModelKey(), modelKey);
    EXPECT_EQ(session->boardModels()->activeMesh(), firstMesh);
    ASSERT_TRUE(session->boardModels()->snapshot(modelKey).meshReady);
    EXPECT_NE(rowForKey(tree, modelKey), -1);
    assertStepSelectionAndExpansion();

    session->openBoardModel(modelKey);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return workspace.activeDocumentViewKey() == modelViewKey;
        },
        30000));
    EXPECT_EQ(buildCalls.load(std::memory_order_relaxed), 1);
    EXPECT_EQ(surfaceCalls.load(std::memory_order_relaxed), 1);
    EXPECT_FALSE(session->board3DBusy());
    EXPECT_EQ(session->boardModels()->activeMesh(), firstMesh);
    EXPECT_EQ(workspace.documentViews().size(), 2);

    ASSERT_TRUE(workspace.closeDocumentView(modelViewKey));
    session->activateStep(QStringLiteral("pcb"));
    assertStepSelectionAndExpansion();
    session->create3DModel();
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return buildCalls.load(std::memory_order_relaxed) == 2 &&
                   !session->board3DBusy() && session->board3DReady() &&
                   workspace.activeDocumentViewKey() == modelViewKey;
        },
        30000));
    const auto rebuiltMesh = session->boardModels()->activeMesh();
    ASSERT_NE(rebuiltMesh, nullptr);
    EXPECT_NE(rebuiltMesh, firstMesh);
    EXPECT_EQ(workspace.documentViews().size(), 2);
    assertStepSelectionAndExpansion();

    session->create3DModel();
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return buildCalls.load(std::memory_order_relaxed) == 3 &&
                   !session->board3DBusy() && session->board3DReady();
        },
        30000));
    EXPECT_EQ(workspace.documentViews().size(), 2);
    assertStepSelectionAndExpansion();
}

TEST(Workspace, MultipleBoardModelsOwnIndependentViewsAndResources) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("workspace_multiple_board_views");
    fixture::fs::copy(path / "steps" / "pcb", path / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);

    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

    session->create3DModel();
    if (session->board3DThicknessRequired()) {
        session->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    }
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));
    const QString firstKey = session->activeBoardModelKey();
    ASSERT_FALSE(firstKey.isEmpty());
    const QString firstView =
        documentViewKey(workspace, QStringLiteral("3d"), firstKey);
    ASSERT_FALSE(firstView.isEmpty());
    const auto firstMesh = session->boardModels()->meshFor(firstKey);
    ASSERT_NE(firstMesh, nullptr);
    auto* firstPresentation = session->board3DPresentation(firstKey);
    ASSERT_NE(firstPresentation, nullptr);
    auto* firstGeometry = firstPresentation->geometry();
    ASSERT_NE(firstGeometry, nullptr);
    const auto firstSurfaces = session->boardModels()->surfacesFor(firstKey);
    ASSERT_TRUE(firstSurfaces.topAvailable);
    ASSERT_TRUE(firstSurfaces.bottomAvailable);

    session->activateStep(QStringLiteral("second"));
    ASSERT_EQ(session->stepName(), QStringLiteral("second"));
    session->create3DModel();
    if (session->board3DThicknessRequired()) {
        session->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    }
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));
    const QString secondKey = session->activeBoardModelKey();
    ASSERT_FALSE(secondKey.isEmpty());
    EXPECT_NE(firstKey, secondKey);
    const QString secondView =
        documentViewKey(workspace, QStringLiteral("3d"), secondKey);
    ASSERT_FALSE(secondView.isEmpty());
    EXPECT_NE(firstView, secondView);
    EXPECT_EQ(workspace.activeDocumentViewKey(), secondView);
    EXPECT_EQ(workspace.documentViews().size(), 3);

    const auto secondMesh = session->boardModels()->meshFor(secondKey);
    ASSERT_NE(secondMesh, nullptr);
    EXPECT_NE(firstMesh, secondMesh);
    auto* secondPresentation = session->board3DPresentation(secondKey);
    ASSERT_NE(secondPresentation, nullptr);
    auto* secondGeometry = secondPresentation->geometry();
    ASSERT_NE(secondGeometry, nullptr);
    EXPECT_NE(firstGeometry, secondGeometry);
    EXPECT_NE(firstGeometry->boardMesh(), secondGeometry->boardMesh());
    ASSERT_NE(firstPresentation->topTextureData(), nullptr);
    ASSERT_NE(secondPresentation->topTextureData(), nullptr);
    EXPECT_NE(firstPresentation->topTextureData(),
              secondPresentation->topTextureData());
    const auto secondSurfaces = session->boardModels()->surfacesFor(secondKey);
    ASSERT_TRUE(secondSurfaces.topAvailable);
    ASSERT_TRUE(secondSurfaces.bottomAvailable);
    EXPECT_NE(firstSurfaces.top.cacheKey(), secondSurfaces.top.cacheKey());
    EXPECT_EQ(firstPresentation->stepName(), QStringLiteral("pcb"));
    EXPECT_EQ(secondPresentation->stepName(), QStringLiteral("second"));

    EXPECT_TRUE(session->boardModels()->surfacesFor(firstKey).topAvailable);
    EXPECT_TRUE(session->boardModels()->surfacesFor(secondKey).topAvailable);
    EXPECT_NE(firstPresentation->topTextureData(), nullptr);
    EXPECT_NE(secondPresentation->topTextureData(), nullptr);

    auto* tree = session->tree();
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("job"), true));
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("models"), true));
    const auto assertTreeStable = [&] {
        const int jobRow = rowForKey(tree, QStringLiteral("job"));
        const int modelsRow = rowForKey(tree, QStringLiteral("models"));
        const int stepRow =
            rowForKey(tree, QStringLiteral("step:second"));
        const int firstRow = rowForKey(tree, firstKey);
        const int secondRow = rowForKey(tree, secondKey);
        ASSERT_GE(jobRow, 0);
        ASSERT_GE(modelsRow, 0);
        ASSERT_GE(stepRow, 0);
        ASSERT_GE(firstRow, 0);
        ASSERT_GE(secondRow, 0);
        EXPECT_TRUE(tree->index(jobRow).data(
            easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
        EXPECT_TRUE(tree->index(modelsRow).data(
            easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
        EXPECT_TRUE(tree->index(stepRow).data(
            easydrc::app::ProjectTreeModel::SelectedRole).toBool());
        EXPECT_FALSE(tree->index(firstRow).data(
            easydrc::app::ProjectTreeModel::SelectedRole).toBool());
        EXPECT_FALSE(tree->index(secondRow).data(
            easydrc::app::ProjectTreeModel::SelectedRole).toBool());
    };
    assertTreeStable();

    const auto firstInfoBeforeViewClose =
        session->boardModels()->properties(firstKey);
    std::atomic_int buildCalls{0};
    std::atomic_int surfaceCalls{0};
    session->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            buildCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });
    session->boardModels()->setSurfaceFunctionForTests(
        [&](const easydrc::view::BoardSurfaceInput&,
            easydrc::board3d::CancelCheck) {
            surfaceCalls.fetch_add(1, std::memory_order_relaxed);
            easydrc::view::BoardSurfaceImages result;
            result.top = QImage(8, 8, QImage::Format_RGBA8888);
            result.bottom = QImage(8, 8, QImage::Format_RGBA8888);
            result.top.fill(Qt::darkGreen);
            result.bottom.fill(Qt::darkBlue);
            result.size = QSize(8, 8);
            result.pixelsPerMm = 1.0;
            result.topAvailable = true;
            result.bottomAvailable = true;
            return result;
        });

    ASSERT_TRUE(workspace.closeDocumentView(firstView));
    EXPECT_EQ(workspace.activeDocumentViewKey(), secondView);
    EXPECT_EQ(workspace.documentViews().size(), 2);
    EXPECT_TRUE(documentViewKey(workspace, QStringLiteral("3d"), firstKey)
                    .isEmpty());
    EXPECT_EQ(documentViewKey(workspace, QStringLiteral("3d"), secondKey),
              secondView);
    EXPECT_EQ(session->boardModels()->meshFor(firstKey), firstMesh);
    EXPECT_EQ(session->boardModels()->meshFor(secondKey), secondMesh);
    EXPECT_TRUE(session->boardModels()->snapshot(firstKey).meshReady);
    EXPECT_TRUE(session->boardModels()->snapshot(secondKey).meshReady);
    EXPECT_TRUE(session->boardModels()->surfacesFor(firstKey).topAvailable);
    EXPECT_TRUE(session->boardModels()->surfacesFor(firstKey).bottomAvailable);
    EXPECT_NE(firstPresentation->geometry(), nullptr);
    EXPECT_EQ(firstPresentation->geometry()->boardMesh(), firstMesh);
    EXPECT_NE(firstPresentation->topTextureData(), nullptr);
    EXPECT_NE(firstPresentation->bottomTextureData(), nullptr);
    EXPECT_EQ(secondPresentation->geometry(), secondGeometry);
    EXPECT_EQ(secondPresentation->geometry()->boardMesh(), secondMesh);
    EXPECT_NE(secondPresentation->topTextureData(), nullptr);
    EXPECT_NE(secondPresentation->topTextureData(),
              firstPresentation->topTextureData());
    assertTreeStable();

    session->boardModels()->documentChanged(1);
    EXPECT_TRUE(session->boardModels()->snapshot(firstKey).stale);
    session->openBoardModel(firstKey);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() &&
                   workspace.activeDocumentViewKey() == firstView &&
                   session->boardModels()->surfacesFor(firstKey).topAvailable &&
                   session->boardModels()->surfacesFor(firstKey).bottomAvailable;
        },
        30000));
    EXPECT_EQ(buildCalls.load(std::memory_order_relaxed), 0);
    EXPECT_EQ(surfaceCalls.load(std::memory_order_relaxed), 0);
    EXPECT_FALSE(session->board3DBusy());
    EXPECT_EQ(session->boardModels()->meshFor(firstKey), firstMesh);
    EXPECT_TRUE(session->boardModels()->snapshot(firstKey).brepReady);
    const auto firstInfoAfterViewReopen =
        session->boardModels()->properties(firstKey);
    EXPECT_EQ(firstInfoAfterViewReopen
                  .value(QStringLiteral("brepFaceCount"))
                  .toULongLong(),
              firstInfoBeforeViewClose
                  .value(QStringLiteral("brepFaceCount"))
                  .toULongLong());
    EXPECT_DOUBLE_EQ(
        firstInfoAfterViewReopen
            .value(QStringLiteral("brepVolumeMm3"))
            .toDouble(),
        firstInfoBeforeViewClose
            .value(QStringLiteral("brepVolumeMm3"))
            .toDouble());

    session->create3DModel();
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return buildCalls.load(std::memory_order_relaxed) == 1 &&
                   !session->board3DBusy() && session->board3DReady();
        },
        30000));
    EXPECT_NE(session->boardModels()->meshFor(firstKey), firstMesh);
    EXPECT_EQ(session->boardModels()->meshFor(secondKey), secondMesh);
}

TEST(Workspace, Switching3DViewSynchronizesCreateTarget) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("workspace_switch_model_target");
    fixture::fs::copy(path / "steps" / "pcb", path / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);

    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

    const auto buildStep = [&](const QString& stepName) {
        session->activateStep(stepName);
        session->create3DModel();
        if (session->board3DThicknessRequired()) {
            session->submit3DThickness(
                easydrc::board3d::kDefaultThicknessMm, false);
        }
        EXPECT_TRUE(QTest::qWaitFor(
            [&] {
                return !session->board3DBusy() && session->board3DReady() &&
                       !documentViewKey(
                            workspace, QStringLiteral("3d"),
                            session->activeBoardModelKey())
                            .isEmpty();
            },
            30000));
        return session->activeBoardModelKey();
    };

    const QString firstKey = buildStep(QStringLiteral("pcb"));
    ASSERT_FALSE(firstKey.isEmpty());
    const QString firstView =
        documentViewKey(workspace, QStringLiteral("3d"), firstKey);
    ASSERT_FALSE(firstView.isEmpty());
    const QString secondKey = buildStep(QStringLiteral("second"));
    ASSERT_FALSE(secondKey.isEmpty());
    ASSERT_NE(firstKey, secondKey);
    const QString secondView =
        documentViewKey(workspace, QStringLiteral("3d"), secondKey);
    ASSERT_FALSE(secondView.isEmpty());
    ASSERT_EQ(workspace.activeDocumentViewKey(), secondView);

    ASSERT_TRUE(workspace.activateDocumentView(firstView));
    EXPECT_EQ(session->stepName(), QStringLiteral("pcb"));
    EXPECT_EQ(session->activeBoardModelKey(), firstKey);
    EXPECT_EQ(workspace.activeDocumentViewKey(), firstView);

    // Selecting an existing preferred 3D View must restore both its model and
    // Step without changing the project-tree selection path.
    session->activateStep(QStringLiteral("second"));
    ASSERT_EQ(session->stepName(), QStringLiteral("second"));
    workspace.activateProject(0);
    EXPECT_EQ(session->stepName(), QStringLiteral("pcb"));
    EXPECT_EQ(session->activeBoardModelKey(), firstKey);
    EXPECT_EQ(workspace.activeDocumentViewKey(), firstView);

    auto* tree = session->tree();
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("job"), true));
    ASSERT_TRUE(tree->setExpanded(QStringLiteral("models"), true));
    const int firstRow = rowForKey(tree, firstKey);
    const int secondRow = rowForKey(tree, secondKey);
    ASSERT_GE(firstRow, 0);
    ASSERT_GE(secondRow, 0);
    EXPECT_FALSE(tree->index(firstRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());
    EXPECT_FALSE(tree->index(secondRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());

    const auto firstMesh = session->boardModels()->meshFor(firstKey);
    const auto secondMesh = session->boardModels()->meshFor(secondKey);
    ASSERT_NE(firstMesh, nullptr);
    ASSERT_NE(secondMesh, nullptr);
    std::atomic_int buildCalls{0};
    session->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            buildCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });

    session->create3DModel();
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return buildCalls.load(std::memory_order_relaxed) == 1 &&
                   !session->board3DBusy() && session->board3DReady();
        },
        30000));
    EXPECT_EQ(session->stepName(), QStringLiteral("pcb"));
    EXPECT_EQ(session->activeBoardModelKey(), firstKey);
    EXPECT_EQ(workspace.activeDocumentViewKey(), firstView);
    EXPECT_NE(session->boardModels()->meshFor(firstKey), firstMesh);
    EXPECT_EQ(session->boardModels()->meshFor(secondKey), secondMesh);
    EXPECT_FALSE(tree->index(firstRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());
    EXPECT_FALSE(tree->index(secondRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());
}

TEST(Workspace, BackgroundModelCompletionAfterProjectRoundTripDoesNotStealFocus) {
    using easydrc::app::ProjectWorkspace;
    const auto firstPath = fixture::make_f1("workspace_background_first");
    const auto secondPath = fixture::make_f1("workspace_background_second");

    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(firstPath)).isEmpty());
    ASSERT_TRUE(workspace.openProject(pathString(secondPath)).isEmpty());
    ASSERT_EQ(workspace.projectCount(), 2);
    auto* firstSession = workspace.sessionAt(0);
    auto* secondSession = workspace.sessionAt(1);
    ASSERT_NE(firstSession, nullptr);
    ASSERT_NE(secondSession, nullptr);

    std::mutex gateMutex;
    std::condition_variable gate;
    bool buildEntered = false;
    bool releaseBuild = false;
    const auto release = qScopeGuard([&] {
        {
            const std::lock_guard lock(gateMutex);
            releaseBuild = true;
        }
        gate.notify_all();
    });
    firstSession->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            {
                std::unique_lock lock(gateMutex);
                buildEntered = true;
                gate.notify_all();
                gate.wait(lock, [&] {
                    return releaseBuild || (cancelled && cancelled());
                });
            }
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });
    firstSession->boardModels()->setSurfaceFunctionForTests(
        [](const easydrc::view::BoardSurfaceInput&,
           easydrc::board3d::CancelCheck) {
            easydrc::view::BoardSurfaceImages result;
            result.top = QImage(4, 4, QImage::Format_RGBA8888);
            result.bottom = QImage(4, 4, QImage::Format_RGBA8888);
            result.top.fill(Qt::darkGreen);
            result.bottom.fill(Qt::darkBlue);
            result.size = QSize(4, 4);
            result.pixelsPerMm = 1.0;
            result.topAvailable = true;
            result.bottomAvailable = true;
            return result;
        });
    workspace.activateProject(0);
    const QString second2D =
        documentViewKey(workspace, QStringLiteral("2d"), {}, 1);
    ASSERT_EQ(second2D, QStringLiteral("p:1:2d"));
    firstSession->create3DModel();
    if (firstSession->board3DThicknessRequired()) {
        firstSession->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    }
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            const std::lock_guard lock(gateMutex);
            return buildEntered;
        },
        5000));

    workspace.activateProject(1);
    EXPECT_EQ(workspace.currentSession(), secondSession);
    EXPECT_EQ(workspace.activeDocumentViewKey(), second2D);
    workspace.activateProject(0);
    EXPECT_EQ(workspace.currentSession(), firstSession);
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:0:2d"));
    {
        const std::lock_guard lock(gateMutex);
        releaseBuild = true;
    }
    gate.notify_all();

    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            if (firstSession->board3DBusy() ||
                !firstSession->board3DReady()) {
                return false;
            }
            for (const auto& model :
                 firstSession->boardModels()->snapshots()) {
                if (model.meshReady &&
                    !documentViewKey(workspace, QStringLiteral("3d"),
                                     model.key)
                         .isEmpty()) {
                    return true;
                }
            }
            return false;
        },
        30000));
    const auto firstModels = firstSession->boardModels()->snapshots();
    ASSERT_EQ(firstModels.size(), 1);
    const QString firstModelKey = firstModels.front().key;
    const QString firstView =
        documentViewKey(workspace, QStringLiteral("3d"), firstModelKey);
    ASSERT_FALSE(firstView.isEmpty());
    EXPECT_TRUE(firstSession->boardModels()
                    ->properties(firstModelKey)
                    .value(QStringLiteral("textureCached"))
                    .toBool());
    EXPECT_TRUE(firstSession->boardModels()
                    ->surfacesFor(firstModelKey)
                    .topAvailable);
    auto* firstPresentation =
        firstSession->board3DPresentation(firstModelKey);
    ASSERT_NE(firstPresentation, nullptr);
    EXPECT_NE(firstPresentation->topTextureData(), nullptr);
    EXPECT_NE(firstPresentation->bottomTextureData(), nullptr);
    EXPECT_EQ(workspace.activeIndex(), 0);
    EXPECT_EQ(workspace.currentSession(), firstSession);
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:0:2d"));
    EXPECT_TRUE(firstSession->activeBoardModelKey().isEmpty());
    EXPECT_NE(rowForKey(firstSession->tree(), firstModelKey), -1);
    const int firstModelRow =
        rowForKey(firstSession->tree(), firstModelKey);
    ASSERT_GE(firstModelRow, 0);
    EXPECT_FALSE(firstSession->tree()
                     ->index(firstModelRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());

    const int firstStepRow =
        rowForKey(firstSession->tree(), QStringLiteral("step:pcb"));
    ASSERT_GE(firstStepRow, 0);
    EXPECT_TRUE(firstSession->tree()
                    ->index(firstStepRow)
                    .data(easydrc::app::ProjectTreeModel::SelectedRole)
                    .toBool());
}

TEST(Workspace, BackgroundModelCompletionAfterOpeningProjectDoesNotStealFocus) {
    using easydrc::app::ProjectWorkspace;
    const auto firstPath = fixture::make_f1("workspace_background_open_first");
    const auto secondPath = fixture::make_f1("workspace_background_open_second");

    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(firstPath)).isEmpty());
    auto* firstSession = workspace.currentSession();
    ASSERT_NE(firstSession, nullptr);

    std::mutex gateMutex;
    std::condition_variable gate;
    bool buildEntered = false;
    bool releaseBuild = false;
    const auto release = qScopeGuard([&] {
        {
            const std::lock_guard lock(gateMutex);
            releaseBuild = true;
        }
        gate.notify_all();
    });
    firstSession->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            {
                std::unique_lock lock(gateMutex);
                buildEntered = true;
                gate.notify_all();
                gate.wait(lock, [&] {
                    return releaseBuild || (cancelled && cancelled());
                });
            }
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });

    firstSession->create3DModel();
    if (firstSession->board3DThicknessRequired()) {
        firstSession->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    }
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            const std::lock_guard lock(gateMutex);
            return buildEntered;
        },
        5000));

    ASSERT_TRUE(workspace.openProject(pathString(secondPath)).isEmpty());
    auto* secondSession = workspace.currentSession();
    ASSERT_NE(secondSession, nullptr);
    const QString second2D =
        documentViewKey(workspace, QStringLiteral("2d"), {}, 1);
    ASSERT_EQ(second2D, QStringLiteral("p:1:2d"));

    {
        const std::lock_guard lock(gateMutex);
        releaseBuild = true;
    }
    gate.notify_all();

    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            if (firstSession->board3DBusy() ||
                !firstSession->board3DReady()) {
                return false;
            }
            for (const auto& model :
                 firstSession->boardModels()->snapshots()) {
                if (model.meshReady &&
                    !documentViewKey(workspace, QStringLiteral("3d"),
                                     model.key)
                         .isEmpty()) {
                    return true;
                }
            }
            return false;
        },
        30000));
    const auto models = firstSession->boardModels()->snapshots();
    ASSERT_EQ(models.size(), 1);
    const QString modelKey = models.front().key;
    ASSERT_FALSE(documentViewKey(workspace, QStringLiteral("3d"), modelKey)
                     .isEmpty());
    EXPECT_EQ(workspace.activeIndex(), 1);
    EXPECT_EQ(workspace.currentSession(), secondSession);
    EXPECT_EQ(workspace.activeDocumentViewKey(), second2D);
    EXPECT_TRUE(firstSession->activeBoardModelKey().isEmpty());
    const int modelRow = rowForKey(firstSession->tree(), modelKey);
    ASSERT_GE(modelRow, 0);
    EXPECT_FALSE(firstSession->tree()
                     ->index(modelRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());
}

TEST(Workspace, BackgroundModelCompletionAfterStepRoundTripDoesNotStealFocus) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("workspace_background_step_round_trip");
    fixture::fs::copy(path / "steps" / "pcb", path / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);

    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

    std::mutex gateMutex;
    std::condition_variable gate;
    bool buildEntered = false;
    bool releaseBuild = false;
    const auto release = qScopeGuard([&] {
        {
            const std::lock_guard lock(gateMutex);
            releaseBuild = true;
        }
        gate.notify_all();
    });
    session->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            {
                std::unique_lock lock(gateMutex);
                buildEntered = true;
                gate.notify_all();
                gate.wait(lock, [&] {
                    return releaseBuild || (cancelled && cancelled());
                });
            }
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });

    session->create3DModel();
    if (session->board3DThicknessRequired()) {
        session->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    }
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            const std::lock_guard lock(gateMutex);
            return buildEntered;
        },
        5000));

    session->activateStep(QStringLiteral("second"));
    session->activateStep(QStringLiteral("pcb"));
    ASSERT_EQ(session->stepName(), QStringLiteral("pcb"));

    {
        const std::lock_guard lock(gateMutex);
        releaseBuild = true;
    }
    gate.notify_all();

    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            if (session->board3DBusy() || !session->board3DReady())
                return false;
            const auto models = session->boardModels()->snapshots();
            return models.size() == 1 &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    models.front().key)
                        .isEmpty();
        },
        30000));
    const auto models = session->boardModels()->snapshots();
    ASSERT_EQ(models.size(), 1);
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:0:2d"));
    EXPECT_TRUE(session->activeBoardModelKey().isEmpty());
    EXPECT_EQ(session->stepName(), QStringLiteral("pcb"));
    const int modelRow = rowForKey(session->tree(), models.front().key);
    ASSERT_GE(modelRow, 0);
    EXPECT_FALSE(session->tree()
                     ->index(modelRow)
                     .data(easydrc::app::ProjectTreeModel::SelectedRole)
                     .toBool());
    const int stepRow =
        rowForKey(session->tree(), QStringLiteral("step:pcb"));
    ASSERT_GE(stepRow, 0);
    EXPECT_TRUE(session->tree()
                    ->index(stepRow)
                    .data(easydrc::app::ProjectTreeModel::SelectedRole)
                    .toBool());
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

TEST(Shell, DfmManagerSingleClickAndLayerSelection) {
    easydrc::app::ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(fixture::make_f1("dfm-manager-click"))).isEmpty());
    auto* editor = workspace.currentSession()->ruleEditor();
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/app/qml/Shell.qml")));
    ASSERT_TRUE(QTest::qWaitFor([&] { return !component.isLoading(); }, 30000));
    std::unique_ptr<QObject> object(component.createWithInitialProperties(
        {{QStringLiteral("workspace"), QVariant::fromValue(&workspace)}}));
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    ASSERT_NE(window, nullptr) << component.errorString().toStdString();
    window->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window, 5000));
    ASSERT_TRUE(QMetaObject::invokeMethod(window, "openDfmManager"));
    // Catalog and layer delegates can be recreated after every model change.
    auto click = [&](const QString& name, int offset = 0) {
        QQuickItem* item = nullptr;
        if (!QTest::qWaitFor([&] {
                item = visualItem(window->contentItem(), name);
                return item && item->isVisible() && item->width() > 0 && item->height() > 0;
            }, 3000))
            return false;
        const QPointF point = item->mapToScene(item->boundingRect().center() + QPointF(offset, 0));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point.toPoint());
        QCoreApplication::processEvents();
        return true;
    };
    ASSERT_TRUE(click(QStringLiteral("newGroup")));
    const int width = ruleIndexFor(editor, QStringLiteral("最小线宽"));
    ASSERT_GE(width, 0);
    const QString check = QStringLiteral("ruleCheck_%1").arg(width);
    ASSERT_TRUE(click(check, 55)); // Name selects the rule without enabling it.
    ASSERT_EQ(editor->currentRule(), width);
    EXPECT_FALSE(editor->scopeEnabled());
    ASSERT_TRUE(click(check));
    EXPECT_TRUE(editor->scopeEnabled());
    ASSERT_TRUE(click(QStringLiteral("clearLayers")));
    const int top = layerIndexFor(editor, QStringLiteral("top"));
    ASSERT_GE(top, 0);
    ASSERT_TRUE(click(QStringLiteral("layerCheck_%1").arg(top)));
    EXPECT_TRUE(editor->layers()->index(top, 0).data(roleFor(editor->layers(), "selected")).toBool());
    ASSERT_TRUE(click(QStringLiteral("addScope")));
    editor->setScopeEnabled(false);
    QCoreApplication::processEvents();
    ASSERT_TRUE(click(check)); // Partial -> checked in a single click.
    EXPECT_TRUE(editor->scopeEnabled());
    ASSERT_TRUE(click(check));
    EXPECT_FALSE(editor->scopeEnabled());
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
        "documentTabsBar",  "inspectorDock",    "inspectorDockAction", "objectProperties",
        "dfmManager",       "dfmResults",       "displayUnit",      "closeProject",
        "fileMenu",         "viewMenu",         "helpMenu",         "openDirectory",
        "projectDockAction", "outputDockAction", "outputTabs",       "dfmFindings",
        "documentViews",    "layerPanel",       "tileLayoutMenu",   "tileLayoutAuto",
        "tileLayoutHorizontal", "tileLayoutVertical", "board3DContextMenu",
        "toolsMenu", "exportCurrent3DModelStep", "board3DStepExportDialog",
        "exportBoard3DStep", "projectPanel",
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
    auto* boardContextMenu =
        window->findChild<QObject*>(QStringLiteral("board3DContextMenu"));
    ASSERT_NE(boardContextMenu, nullptr);
    for (auto* child : boardContextMenu->findChildren<QObject*>()) {
        EXPECT_NE(child->property("text").toString(),
                  QStringLiteral("重新生成"));
    }

    auto* firstSession = workspace.sessionAt(0);
    auto* secondSession = workspace.sessionAt(1);
    ASSERT_NE(firstSession, nullptr);
    ASSERT_NE(secondSession, nullptr);
    auto* documentTabsBar =
        window->findChild<QObject*>(QStringLiteral("documentTabsBar"));
    ASSERT_NE(documentTabsBar, nullptr);
    QVariantMap modelTab;
    modelTab.insert(QStringLiteral("kind"), QStringLiteral("3d"));
    modelTab.insert(QStringLiteral("stepName"), QStringLiteral("saved-step"));
    modelTab.insert(QStringLiteral("session"),
                    QVariant::fromValue(firstSession));
    QVariant modelTitle;
    ASSERT_TRUE(QMetaObject::invokeMethod(
        documentTabsBar, "viewTitle", Qt::DirectConnection,
        Q_RETURN_ARG(QVariant, modelTitle),
        Q_ARG(QVariant, QVariant::fromValue(modelTab))));
    EXPECT_EQ(modelTitle.toString(),
              firstSession->jobName() +
                  QStringLiteral(" · 3D · saved-step"));
    window->show();
    ASSERT_TRUE(QTest::qWaitForWindowExposed(window, 5000));
    auto* activeTree = secondSession->tree();
    const int selectedStepRow = rowForKey(activeTree, QStringLiteral("step:pcb"));
    ASSERT_GE(selectedStepRow, 0);
    EXPECT_TRUE(activeTree->index(selectedStepRow).data(
        easydrc::app::ProjectTreeModel::SelectedRole).toBool());
    QQuickItem* componentsRow = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        componentsRow = visualItem(window->contentItem(),
                                   QStringLiteral("projectTreeRow_components"));
        return componentsRow != nullptr;
    }, 5000));
    ASSERT_TRUE(componentsRow != nullptr);
    const QPointF componentsArrow =
        componentsRow->mapToScene(QPointF(36, componentsRow->height() / 2.0));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      componentsArrow.toPoint());
    ASSERT_TRUE(QTest::qWaitFor([&] {
        const int row = rowForKey(activeTree, QStringLiteral("components"));
        return row >= 0 &&
               activeTree->index(row).data(
                   easydrc::app::ProjectTreeModel::ExpandedRole).toBool();
    }, 2000));
    QTest::qWait(80);
    const int expandedComponents =
        rowForKey(activeTree, QStringLiteral("components"));
    ASSERT_GE(expandedComponents, 0);
    EXPECT_TRUE(activeTree->index(expandedComponents).data(
        easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
    const int selectedStepAfterExpand =
        rowForKey(activeTree, QStringLiteral("step:pcb"));
    ASSERT_GE(selectedStepAfterExpand, 0);
    EXPECT_TRUE(activeTree->index(selectedStepAfterExpand).data(
        easydrc::app::ProjectTreeModel::SelectedRole).toBool());
    workspace.activateProject(0);
    workspace.activateProject(1);
    QCoreApplication::processEvents();
    const int componentsAfterSwitch =
        rowForKey(activeTree, QStringLiteral("components"));
    ASSERT_GE(componentsAfterSwitch, 0);
    EXPECT_TRUE(activeTree->index(componentsAfterSwitch).data(
        easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
    const int stepAfterSwitch =
        rowForKey(activeTree, QStringLiteral("step:pcb"));
    ASSERT_GE(stepAfterSwitch, 0);
    EXPECT_TRUE(activeTree->index(stepAfterSwitch).data(
        easydrc::app::ProjectTreeModel::SelectedRole).toBool());

    auto* documentViewLayout = qobject_cast<QQuickItem*>(documentViews);
    ASSERT_NE(documentViewLayout, nullptr);
    QQuickItem* firstView = nullptr;
    QQuickItem* secondView = nullptr;
    Canvas* firstBoard = nullptr;
    Canvas* secondBoard = nullptr;
    for (auto* host : documentViewLayout->childItems()) {
        auto* view = visualItem(host, QStringLiteral("documentView_2d_0"));
        if (!view)
            view = visualItem(host, QStringLiteral("documentView_2d_1"));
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
    QQuickItem* secondTab = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        secondTab = visualItem(window->contentItem(), QStringLiteral("documentTab_1"));
        return secondTab != nullptr;
    }, 5000));
    ASSERT_TRUE(QMetaObject::invokeMethod(secondTab, "clicked", Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor([&] { return workspace.activeIndex() == 1; }));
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

    EXPECT_EQ(window->findChild<QObject*>(QStringLiteral("focus2DView")),
              nullptr);
    EXPECT_EQ(window->findChild<QObject*>(QStringLiteral("focus3DView")),
              nullptr);
    auto* autoTileAction =
        window->findChild<QObject*>(QStringLiteral("tileLayoutAuto"));
    auto* horizontalTileAction =
        window->findChild<QObject*>(QStringLiteral("tileLayoutHorizontal"));
    auto* verticalTileAction =
        window->findChild<QObject*>(QStringLiteral("tileLayoutVertical"));
    ASSERT_NE(autoTileAction, nullptr);
    ASSERT_NE(horizontalTileAction, nullptr);
    ASSERT_NE(verticalTileAction, nullptr);
    EXPECT_TRUE(autoTileAction->property("checked").toBool());
    ASSERT_TRUE(QMetaObject::invokeMethod(horizontalTileAction, "trigger",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return workspace.tileLayout() == QStringLiteral("horizontal") &&
               documentViews->property("rows").toInt() == 1 &&
               documentViews->property("columns").toInt() == 2;
    }, 2000));
    EXPECT_TRUE(horizontalTileAction->property("checked").toBool());
    EXPECT_FALSE(autoTileAction->property("checked").toBool());
    for (int repeat = 0; repeat < 3; ++repeat) {
        ASSERT_TRUE(QMetaObject::invokeMethod(
            horizontalTileAction, "trigger", Qt::DirectConnection));
    }
    ASSERT_TRUE(QTest::qWaitFor([&] {
        const QObject* actions[] = {
            autoTileAction, horizontalTileAction, verticalTileAction};
        int checked = 0;
        for (const auto* action : actions)
            checked += action->property("checked").toBool() ? 1 : 0;
        return checked == 1 &&
               horizontalTileAction->property("checked").toBool() &&
               workspace.tileLayout() == QStringLiteral("horizontal");
    }, 2000));
    ASSERT_TRUE(QMetaObject::invokeMethod(verticalTileAction, "trigger",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return workspace.tileLayout() == QStringLiteral("vertical") &&
               documentViews->property("rows").toInt() == 2 &&
               documentViews->property("columns").toInt() == 1;
    }, 2000));
    EXPECT_TRUE(verticalTileAction->property("checked").toBool());
    ASSERT_TRUE(QMetaObject::invokeMethod(verticalTileAction, "trigger",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QMetaObject::invokeMethod(verticalTileAction, "trigger",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return verticalTileAction->property("checked").toBool() &&
               !horizontalTileAction->property("checked").toBool() &&
               !autoTileAction->property("checked").toBool() &&
               workspace.tileLayout() == QStringLiteral("vertical");
    }, 2000));
    ASSERT_TRUE(QMetaObject::invokeMethod(autoTileAction, "trigger",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return workspace.tileLayout() == QStringLiteral("auto") &&
               documentViews->property("columns").toInt() == 2;
    }, 2000));

    QQuickItem* closeSecondTab = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        closeSecondTab = visualItem(window->contentItem(),
                                    QStringLiteral("documentTabClose_1"));
        return closeSecondTab != nullptr;
    }, 5000));
    EXPECT_TRUE(closeSecondTab->isVisible());
    ASSERT_TRUE(QMetaObject::invokeMethod(closeSecondTab, "clicked",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return workspace.projectCount() == 2 &&
               workspace.documentViews().size() == 1;
    }, 5000));
    EXPECT_EQ(workspace.currentSession(), firstSession);
    EXPECT_NE(workspace.sessionAt(1), nullptr);
    EXPECT_EQ(documentTabs->property("count").toInt(), 1);
    EXPECT_EQ(documentViews->property("columns").toInt(), 1);

    ASSERT_TRUE(workspace.openDocument2DView(1));
    ASSERT_TRUE(QTest::qWaitFor([&] {
        return workspace.activeIndex() == 1 &&
               documentTabs->property("count").toInt() == 2;
    }, 2000));
    EXPECT_EQ(workspace.currentSession(), secondSession);
}

int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QQuickStyle::setStyle("Basic");
    easydrc::app::registerQmlTypes();
    testing::InitGoogleTest(&argc,argv);
    return RUN_ALL_TESTS();
}

TEST(Board3DTree, CreatedModelStaysExpandedSelectedAcrossReopenRebuildAndDelete) {
    const auto root = fixture::make_f1("board3d_tree_management");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    easydrc::app::ProjectSession session(
        document, step, QStringLiteral("tree"), pathString(root), QStringLiteral("top"));
    session.setBoardModelPersistenceEnabled(false);
    session.create3DModel();
    if (session.board3DThicknessRequired())
        session.submit3DThickness(easydrc::board3d::kDefaultThicknessMm, true);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !session.board3DBusy() && session.board3DReady(); }, 30000));

    auto* tree = session.tree();
    const QString modelKey = session.activeBoardModelKey();
    ASSERT_FALSE(modelKey.isEmpty());
    const int activeStepRow = rowForKey(tree, QStringLiteral("step:pcb"));
    ASSERT_GE(activeStepRow, 0);
    EXPECT_TRUE(tree->index(activeStepRow).data(
        easydrc::app::ProjectTreeModel::SelectedRole).toBool());
    const int jobRow = rowForKey(tree, QStringLiteral("job"));
    ASSERT_GE(jobRow, 0);
    EXPECT_TRUE(tree->index(jobRow).data(
        easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
    const int modelsRow = rowForKey(tree, QStringLiteral("models"));
    ASSERT_GE(modelsRow, 0);
    EXPECT_TRUE(tree->index(modelsRow).data(
        easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
    session.openBoardModel(modelKey);
    auto* presentation = session.board3DPresentation(modelKey);
    ASSERT_NE(presentation, nullptr);
    ASSERT_NE(presentation->topTextureData(), nullptr);
    ASSERT_NE(presentation->bottomTextureData(), nullptr);
    QSignalSpy textureSpy(
        presentation,
        &easydrc::app::Board3DModelPresentation::textureChanged);
    QSignalSpy geometrySpy(
        presentation,
        &easydrc::app::Board3DModelPresentation::geometryChanged);
    EXPECT_EQ(session.board3DPresentation(modelKey), presentation);
    EXPECT_EQ(textureSpy.count(), 0);
    EXPECT_EQ(geometrySpy.count(), 0);
    const auto initialInfo = session.board3DInfo();
    EXPECT_TRUE(initialInfo.value(QStringLiteral("textureAttempted")).toBool());
    EXPECT_EQ(presentation->topTextureAvailable() &&
                  presentation->bottomTextureAvailable(),
              initialInfo.value(QStringLiteral("textureAvailable")).toBool());
    EXPECT_TRUE(initialInfo.value(QStringLiteral("brepPresent")).toBool());
    EXPECT_TRUE(initialInfo.value(QStringLiteral("brepValid")).toBool());
    EXPECT_TRUE(initialInfo.value(QStringLiteral("brepClosed")).toBool());
    EXPECT_TRUE(initialInfo.value(QStringLiteral("brepReady")).toBool());
    EXPECT_GT(initialInfo.value(QStringLiteral("brepSolidCount")).toULongLong(), 0u);
    EXPECT_GT(initialInfo.value(QStringLiteral("brepFaceCount")).toULongLong(), 0u);
    EXPECT_GT(initialInfo.value(QStringLiteral("brepVolumeMm3")).toDouble(), 0.0);
    EXPECT_GT(initialInfo.value(QStringLiteral("brepSurfaceAreaMm2")).toDouble(), 0.0);
    const auto assertVisibleSelection = [&] {
        const int jobRow = rowForKey(tree, QStringLiteral("job"));
        ASSERT_GE(jobRow, 0);
        EXPECT_TRUE(tree->index(jobRow).data(
            easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
        const int groupRow = rowForKey(tree, QStringLiteral("models"));
        ASSERT_GE(groupRow, 0);
        EXPECT_TRUE(tree->index(groupRow).data(
            easydrc::app::ProjectTreeModel::ExpandedRole).toBool());
        const int modelRow = rowForKey(tree, modelKey);
        ASSERT_GE(modelRow, 0);
        EXPECT_TRUE(tree->index(modelRow).data(
            easydrc::app::ProjectTreeModel::BadgeRole).toString().isEmpty());
        EXPECT_TRUE(tree->index(modelRow).data(
            easydrc::app::ProjectTreeModel::SelectedRole).toBool());
    };
    assertVisibleSelection();

    for (int attempt = 0; attempt < 2; ++attempt) {
        SCOPED_TRACE(attempt);
        session.openBoardModel(modelKey);
        EXPECT_EQ(session.activeBoardModelKey(), modelKey);
        assertVisibleSelection();

        session.create3DModel();
        ASSERT_TRUE(QTest::qWaitFor(
            [&] { return !session.board3DBusy() && session.board3DReady(); }, 30000));
        EXPECT_EQ(session.activeBoardModelKey(), modelKey);
        EXPECT_TRUE(
            session.board3DInfo().value(QStringLiteral("textureAttempted")).toBool());
        EXPECT_TRUE(
            session.board3DInfo().value(QStringLiteral("brepReady")).toBool());
        assertVisibleSelection();
    }

    session.deleteBoardModel(modelKey);
    EXPECT_TRUE(session.activeBoardModelKey().isEmpty());
    EXPECT_EQ(rowForKey(tree, modelKey), -1);
    EXPECT_FALSE(session.board3DReady());
}

TEST(Shell, Create3DShows2DAnd3DAsParallelDocumentViews) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("board3d_real_action");
    const auto secondPath = fixture::make_f1("board3d_real_action_second");
    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path)).isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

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

    QQuickItem* preexisting2D = nullptr;
    Canvas* preexistingBoard = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        preexisting2D = visualItem(window->contentItem(),
                                   QStringLiteral("documentView_2d_0"));
        preexistingBoard = preexisting2D
            ? qobject_cast<Canvas*>(
                  visualItem(preexisting2D, QStringLiteral("boardCamera")))
            : nullptr;
        return preexisting2D && preexistingBoard;
    }, 5000));
    preexistingBoard->camera(QPointF(7, 9), 18);
    preexistingBoard->setMirrored(true);
    ASSERT_TRUE(session->canvasAttached());

    auto* action = window->findChild<QObject*>(QStringLiteral("create3DModel"));
    ASSERT_NE(action, nullptr);
    ASSERT_TRUE(action->property("enabled").toBool());
    ASSERT_TRUE(QMetaObject::invokeMethod(
        object.get(), "create3DModel", Qt::DirectConnection));
    EXPECT_TRUE(session->board3DBusy() || session->board3DThicknessRequired());
    if (session->board3DThicknessRequired())
        session->submit3DThickness(easydrc::board3d::kDefaultThicknessMm, true);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));
    const QString modelKey = session->activeBoardModelKey();
    ASSERT_FALSE(modelKey.isEmpty());
    const QString modelViewKey =
        documentViewKey(workspace, QStringLiteral("3d"), modelKey);
    ASSERT_FALSE(modelViewKey.isEmpty());
    EXPECT_EQ(workspace.activeDocumentViewKey(), modelViewKey);

    const auto modelProperties = session->board3DProperties(modelKey);
    for (const QString& field : {
             QStringLiteral("resolvedBlindHoles"),
             QStringLiteral("resolvedBuriedHoles"),
             QStringLiteral("resolvedFiniteDepthSlots"),
             QStringLiteral("resolvedRoutFeatures"),
             QStringLiteral("unhandledRoutFeatures"),
             QStringLiteral("brepShellCount"),
             QStringLiteral("brepEdgeCount"),
             QStringLiteral("brepBadEdgeCount"),
         }) {
        EXPECT_TRUE(modelProperties.contains(field)) << field.toStdString();
    }
    EXPECT_EQ(modelProperties.value(QStringLiteral("resolvedBlindHoles"))
                  .toULongLong(),
              0u);
    EXPECT_EQ(modelProperties.value(QStringLiteral("resolvedBuriedHoles"))
                  .toULongLong(),
              0u);
    EXPECT_EQ(modelProperties.value(QStringLiteral("resolvedFiniteDepthSlots"))
                  .toULongLong(),
              0u);

    auto* projectPanel =
        window->findChild<QObject*>(QStringLiteral("projectPanel"));
    ASSERT_NE(projectPanel, nullptr);
    QQmlExpression boardInfoExpression(
        engine.rootContext(), projectPanel,
        QStringLiteral(
            "boardInfoLines(workspace.currentSession, "
            "workspace.currentSession.activeBoardModelKey)"));
    bool boardInfoUndefined = false;
    const QString boardInfo =
        boardInfoExpression.evaluate(&boardInfoUndefined).toString();
    ASSERT_FALSE(boardInfoExpression.hasError())
        << boardInfoExpression.error().toString().toStdString();
    EXPECT_FALSE(boardInfoUndefined);
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("盲孔  0")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("埋孔  0")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("有限深度槽  0")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("已解释 ROUT")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("未解释 ROUT")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("实体壳数")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("实体边数")))
        << boardInfo.toStdString();
    EXPECT_TRUE(boardInfo.contains(QStringLiteral("异常边数")))
        << boardInfo.toStdString();

    auto* tabs = window->findChild<QObject*>(QStringLiteral("documentTabs"));
    ASSERT_NE(tabs, nullptr);
    ASSERT_TRUE(QTest::qWaitFor([&] { return tabs->property("count").toInt() == 2; }));
    EXPECT_EQ(tabs->property("currentIndex").toInt(), 1);

    std::atomic_int forcedRebuilds{0};
    session->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            forcedRebuilds.fetch_add(1, std::memory_order_relaxed);
            return easydrc::board3d::build_board(input, options,
                                                 std::move(cancelled));
        });
    ASSERT_TRUE(QMetaObject::invokeMethod(
        object.get(), "create3DModel", Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return forcedRebuilds.load(std::memory_order_relaxed) == 1 &&
                   !session->board3DBusy() && session->board3DReady() &&
                   tabs->property("count").toInt() == 2 &&
                   tabs->property("currentIndex").toInt() == 1;
        },
        30000));

    auto* viewRepeater =
        window->findChild<QObject*>(QStringLiteral("documentViewRepeater"));
    ASSERT_NE(viewRepeater, nullptr);
    EXPECT_EQ(viewRepeater->property("count").toInt(), 2);
    auto* documentViews =
        window->findChild<QObject*>(QStringLiteral("documentViews"));
    ASSERT_NE(documentViews, nullptr);
    EXPECT_EQ(documentViews->property("columns").toInt(), 2);

    const auto documentViewsModel = workspace.documentViews();
    ASSERT_EQ(documentViewsModel.size(), 2);
    EXPECT_EQ(documentViewsModel.at(0).toMap()
                  .value(QStringLiteral("kind")).toString(),
              QStringLiteral("2d"));
    EXPECT_EQ(documentViewsModel.at(1).toMap()
                  .value(QStringLiteral("kind")).toString(),
              QStringLiteral("3d"));
    EXPECT_EQ(documentViewsModel.at(1).toMap()
                  .value(QStringLiteral("modelKey")).toString(),
              session->activeBoardModelKey());
    EXPECT_EQ(workspace.activeDocumentViewKey(),
              documentViewsModel.at(1).toMap()
                  .value(QStringLiteral("viewKey")).toString());
    EXPECT_TRUE(documentViewsModel.at(0).toMap()
                    .value(QStringLiteral("closeable")).toBool());
    EXPECT_TRUE(documentViewsModel.at(1).toMap()
                    .value(QStringLiteral("closeable")).toBool());

    QQuickItem* loader2D = nullptr;
    QQuickItem* loader3D = nullptr;
    QQuickItem* view2D = nullptr;
    QQuickItem* view3D = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        loader2D = visualItem(window->contentItem(),
                              QStringLiteral("documentViewLoader_p:0:2d"));
        loader3D = visualItem(window->contentItem(),
                              QStringLiteral("documentViewLoader_") + modelViewKey);
        view2D = visualItem(window->contentItem(),
                            QStringLiteral("documentView_2d_0"));
        view3D = visualItem(window->contentItem(),
                            QStringLiteral("documentView_3d_") + modelViewKey);
        return loader2D && loader3D && view2D && view3D;
    }, 5000));
    EXPECT_TRUE(loader2D->property("active").toBool());
    EXPECT_TRUE(loader2D->property("visible").toBool());
    EXPECT_TRUE(loader3D->property("active").toBool());
    EXPECT_TRUE(loader3D->property("visible").toBool());
    EXPECT_TRUE(view2D->property("visible").toBool());
    EXPECT_TRUE(view3D->property("visible").toBool());
    EXPECT_EQ(view2D, preexisting2D);
    EXPECT_FALSE(view2D->property("viewActive").toBool());
    EXPECT_TRUE(view3D->property("viewActive").toBool());
    EXPECT_NE(visualItem(view3D, QStringLiteral("board3DViewport")), nullptr);
    auto* captionPanel =
        visualItem(view3D, QStringLiteral("board3DCaptionPanel"));
    auto* captionText =
        visualItem(view3D, QStringLiteral("board3DCaptionText"));
    auto* hintPanel =
        visualItem(view3D, QStringLiteral("board3DHintPanel"));
    auto* hintText =
        visualItem(view3D, QStringLiteral("board3DHintText"));
    ASSERT_NE(captionPanel, nullptr);
    ASSERT_NE(captionText, nullptr);
    ASSERT_NE(hintPanel, nullptr);
    ASSERT_NE(hintText, nullptr);
    EXPECT_TRUE(captionPanel->isVisible());
    EXPECT_TRUE(captionText->isVisible());
    EXPECT_TRUE(hintPanel->isVisible());
    EXPECT_TRUE(hintText->isVisible());
    EXPECT_GT(captionPanel->property("color").value<QColor>().alpha(), 0);
    EXPECT_GT(hintPanel->property("color").value<QColor>().alpha(), 0);
    EXPECT_EQ(captionText->property("renderType").toInt(), 1);
    EXPECT_EQ(hintText->property("renderType").toInt(), 1);
    EXPECT_EQ(captionText->property("font").value<QFont>().hintingPreference(),
              QFont::PreferFullHinting);
    EXPECT_EQ(hintText->property("font").value<QFont>().hintingPreference(),
              QFont::PreferFullHinting);
    EXPECT_TRUE(captionText->property("text").toString().contains(
        session->jobName() + QStringLiteral(" · 3D · ") + session->stepName()));
    EXPECT_FALSE(hintText->property("text").toString().isEmpty());
    EXPECT_EQ(visualItem(window->contentItem(), QStringLiteral("returnTo2D")),
              nullptr);
    QVariant presetApplied;
    ASSERT_TRUE(QMetaObject::invokeMethod(
        object.get(), "set3DView", Qt::DirectConnection,
        Q_RETURN_ARG(QVariant, presetApplied),
        Q_ARG(QVariant, QVariant(QStringLiteral("top")))));
    ASSERT_TRUE(presetApplied.toBool());
    QTRY_COMPARE_WITH_TIMEOUT(view3D->property("yaw").toDouble(), 0.0, 1000);
    EXPECT_NEAR(view3D->property("pitch").toDouble(), 89.0, 0.01);
    QTRY_VERIFY_WITH_TIMEOUT(
        view3D->property("followingFit").toBool(), 1000);
    const double distanceBeforeCenteredZoom =
        view3D->property("cameraDistance").toDouble();
    ASSERT_TRUE(QMetaObject::invokeMethod(
        view3D, "panBy", Qt::DirectConnection,
        Q_ARG(QVariant, 12.0), Q_ARG(QVariant, -7.0)));
    QVariant meshCenterValue;
    ASSERT_TRUE(QMetaObject::invokeMethod(
        view3D, "meshCenter", Qt::DirectConnection,
        Q_RETURN_ARG(QVariant, meshCenterValue)));
    const QVector3D meshCenter = meshCenterValue.value<QVector3D>();
    EXPECT_NE(view3D->property("cameraTarget").value<QVector3D>(), meshCenter);
    ASSERT_TRUE(QMetaObject::invokeMethod(
        view3D, "zoomBy", Qt::DirectConnection,
        Q_ARG(QVariant, 0.5)));
    EXPECT_EQ(view3D->property("cameraTarget").value<QVector3D>(),
              meshCenter);
    EXPECT_NEAR(view3D->property("cameraDistance").toDouble(),
                distanceBeforeCenteredZoom * 0.5, 0.001);

    auto* board = qobject_cast<Canvas*>(
        visualItem(view2D, QStringLiteral("boardCamera")));
    ASSERT_NE(board, nullptr);
    EXPECT_EQ(board, preexistingBoard);
    ASSERT_TRUE(session->canvasAttached());
    EXPECT_DOUBLE_EQ(board->zoom(), 18);
    EXPECT_TRUE(board->mirrored());
    const QQuickItem* originalView2D = view2D;
    const QQuickItem* originalView3D = view3D;

    QQuickItem* twoDTab = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        twoDTab = visualItem(window->contentItem(), QStringLiteral("documentTab_0"));
        return twoDTab != nullptr;
    }, 5000));
    ASSERT_TRUE(QMetaObject::invokeMethod(twoDTab, "clicked", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              QStringLiteral("p:0:2d"), 1000);
    EXPECT_NE(rowForKey(session->tree(), session->activeBoardModelKey()), -1);
    EXPECT_EQ(tabs->property("count").toInt(), 2);
    EXPECT_EQ(tabs->property("currentIndex").toInt(), 0);
    EXPECT_TRUE(loader2D->property("active").toBool());
    EXPECT_TRUE(loader2D->property("visible").toBool());
    EXPECT_TRUE(loader3D->property("active").toBool());
    EXPECT_TRUE(loader3D->property("visible").toBool());
    EXPECT_TRUE(view2D->property("viewActive").toBool());
    EXPECT_FALSE(view3D->property("viewActive").toBool());
    EXPECT_EQ(visualItem(window->contentItem(),
                         QStringLiteral("documentView_2d_0")),
              originalView2D);
    EXPECT_EQ(visualItem(window->contentItem(),
                         QStringLiteral("documentView_3d_") + modelViewKey),
              originalView3D);
    EXPECT_DOUBLE_EQ(board->zoom(), 18);
    EXPECT_TRUE(board->mirrored());
    EXPECT_TRUE(session->canvasAttached());

    QQuickItem* modelTab = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        modelTab = visualItem(window->contentItem(), QStringLiteral("documentTab_1"));
        return modelTab != nullptr;
    }, 5000));
    ASSERT_TRUE(QMetaObject::invokeMethod(modelTab, "clicked", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              modelViewKey, 1000);
    EXPECT_TRUE(loader2D->property("visible").toBool());
    EXPECT_TRUE(loader3D->property("visible").toBool());

    ASSERT_TRUE(QMetaObject::invokeMethod(view2D, "activated",
                                          Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              QStringLiteral("p:0:2d"), 1000);
    EXPECT_TRUE(view3D->property("visible").toBool());

    ASSERT_TRUE(QMetaObject::invokeMethod(view3D, "activated",
                                          Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(workspace.activeDocumentViewKey(),
                              modelViewKey, 1000);
    EXPECT_TRUE(view2D->property("visible").toBool());

    QQuickItem* close2DTab = nullptr;
    QQuickItem* close3DTab = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        close2DTab = visualItem(window->contentItem(),
                                QStringLiteral("documentTabClose_0"));
        close3DTab = visualItem(window->contentItem(),
                                QStringLiteral("documentTabClose_1"));
        return close2DTab && close3DTab;
    }, 5000));
    EXPECT_TRUE(close2DTab->isVisible());
    EXPECT_TRUE(close3DTab->isVisible());

    ASSERT_TRUE(QMetaObject::invokeMethod(
        view3D, "rotateBy", Qt::DirectConnection,
        Q_ARG(QVariant, 11.0), Q_ARG(QVariant, 7.0)));
    const double yawBeforeOtherProject = view3D->property("yaw").toDouble();
    const double pitchBeforeOtherProject = view3D->property("pitch").toDouble();
    const auto savedCamera =
        session->board3DPresentation(modelKey)->cameraState();
    ASSERT_FALSE(savedCamera.isEmpty());
    EXPECT_DOUBLE_EQ(savedCamera.value(QStringLiteral("yaw")).toDouble(),
                     yawBeforeOtherProject);
    EXPECT_DOUBLE_EQ(savedCamera.value(QStringLiteral("pitch")).toDouble(),
                     pitchBeforeOtherProject);
    ASSERT_TRUE(workspace.openProject(pathString(secondPath)).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(viewRepeater->property("count").toInt(), 3, 2000);
    EXPECT_EQ(visualItem(window->contentItem(),
                         QStringLiteral("documentView_2d_0")),
              originalView2D);
    EXPECT_EQ(visualItem(window->contentItem(),
                         QStringLiteral("documentView_3d_") + modelViewKey),
              originalView3D);
    EXPECT_TRUE(view2D->property("visible").toBool());
    EXPECT_TRUE(view3D->property("visible").toBool());
    EXPECT_DOUBLE_EQ(view3D->property("yaw").toDouble(),
                     yawBeforeOtherProject);
    EXPECT_DOUBLE_EQ(view3D->property("pitch").toDouble(),
                     pitchBeforeOtherProject);
    EXPECT_DOUBLE_EQ(board->zoom(), 18);
    EXPECT_TRUE(board->mirrored());

    workspace.closeProject(1);
    QTRY_COMPARE_WITH_TIMEOUT(viewRepeater->property("count").toInt(), 2, 2000);
    EXPECT_EQ(visualItem(window->contentItem(),
                         QStringLiteral("documentView_2d_0")),
              originalView2D);
    EXPECT_EQ(visualItem(window->contentItem(),
                         QStringLiteral("documentView_3d_") + modelViewKey),
              originalView3D);
    EXPECT_DOUBLE_EQ(view3D->property("yaw").toDouble(),
                     yawBeforeOtherProject);
    EXPECT_DOUBLE_EQ(view3D->property("pitch").toDouble(),
                     pitchBeforeOtherProject);
    const auto modelMesh = session->boardModels()->activeMesh();
    ASSERT_NE(modelMesh, nullptr);
    QQuickItem* currentClose3DTab = nullptr;
    ASSERT_TRUE(QTest::qWaitFor([&] {
        currentClose3DTab = visualItem(
            window->contentItem(), QStringLiteral("documentTabClose_1"));
        return currentClose3DTab != nullptr;
    }, 5000));
    ASSERT_TRUE(QMetaObject::invokeMethod(currentClose3DTab, "clicked",
                                          Qt::DirectConnection));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return tabs->property("count").toInt() == 1 &&
                   tabs->property("currentIndex").toInt() == 0 &&
                   viewRepeater->property("count").toInt() == 1;
        },
        5000));
    EXPECT_EQ(workspace.projectCount(), 1);
    EXPECT_EQ(workspace.activeDocumentViewKey(), QStringLiteral("p:0:2d"));
    EXPECT_EQ(session->activeBoardModelKey(), modelKey);
    EXPECT_EQ(session->boardModels()->activeMesh(), modelMesh);
    ASSERT_TRUE(session->boardModels()->snapshot(modelKey).meshReady);
    EXPECT_NE(rowForKey(session->tree(), modelKey), -1);

    session->openBoardModel(modelKey);
    QQuickItem* reopened3D = nullptr;
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            reopened3D = visualItem(
                window->contentItem(),
                QStringLiteral("documentView_3d_") + modelViewKey);
            return reopened3D != nullptr &&
                   workspace.activeDocumentViewKey() == modelViewKey &&
                   viewRepeater->property("count").toInt() == 2;
        },
        5000));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return reopened3D &&
                   std::abs(reopened3D->property("yaw").toDouble() -
                            yawBeforeOtherProject) < 0.001 &&
                   std::abs(reopened3D->property("pitch").toDouble() -
                            pitchBeforeOtherProject) < 0.001;
        },
        1000));
    EXPECT_DOUBLE_EQ(reopened3D->property("yaw").toDouble(),
                     yawBeforeOtherProject);
    EXPECT_DOUBLE_EQ(reopened3D->property("pitch").toDouble(),
                     pitchBeforeOtherProject);
    EXPECT_EQ(session->activeBoardModelKey(), modelKey);
    EXPECT_EQ(session->boardModels()->activeMesh(), modelMesh);
}

TEST(Shell, WindowTitleUsesActiveModelStep) {
    using easydrc::app::ProjectWorkspace;
    const auto path = fixture::make_f1("shell_active_model_title");
    fixture::fs::copy(path / "steps" / "pcb", path / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);

    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(path), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);
    session->create3DModel();
    if (session->board3DThicknessRequired()) {
        session->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    }
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));

    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/app/qml/Shell.qml")));
    if (component.isLoading()) {
        ASSERT_TRUE(QTest::qWaitFor(
            [&] { return !component.isLoading(); }, 30000));
    }
    ASSERT_FALSE(component.isError()) << component.errorString().toStdString();
    std::unique_ptr<QObject> object(component.createWithInitialProperties(
        {{QStringLiteral("workspace"), QVariant::fromValue(&workspace)}}));
    ASSERT_NE(object, nullptr) << component.errorString().toStdString();
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    ASSERT_NE(window, nullptr);
    QCoreApplication::processEvents();
    auto* statusText =
        window->findChild<QObject*>(QStringLiteral("documentStatus"));
    ASSERT_NE(statusText, nullptr);
    EXPECT_EQ(workspace.activeDocumentViewKind(), QStringLiteral("3d"));
    EXPECT_TRUE(window->title().contains(
        QStringLiteral("/ 3D · pcb - EasyDRC")))
        << window->title().toStdString();

    session->activateStep(QStringLiteral("second"));
    QTRY_VERIFY_WITH_TIMEOUT(
        workspace.activeDocumentViewKind() == QStringLiteral("3d"), 1000);
    EXPECT_TRUE(window->title().contains(
        QStringLiteral("/ 3D · pcb - EasyDRC")))
        << window->title().toStdString();
    EXPECT_FALSE(window->title().contains(QStringLiteral("second")));
    QTRY_VERIFY_WITH_TIMEOUT(
        statusText->property("text").toString().startsWith(
            QStringLiteral("pcb  ·  3D")),
        1000);
}

TEST(Shell, Board3DThicknessDialogFollowsActiveProject) {
    using easydrc::app::ProjectWorkspace;
    const auto firstPath = fixture::make_f1("board3d_thickness_dialog_first");
    const auto secondPath = fixture::make_f1("board3d_thickness_dialog_second");
    ProjectWorkspace workspace;
    ASSERT_TRUE(workspace.openProject(pathString(firstPath)).isEmpty());
    ASSERT_TRUE(workspace.openProject(pathString(secondPath)).isEmpty());
    auto* askingSession = workspace.currentSession();
    ASSERT_NE(askingSession, nullptr);
    auto* quietSession = workspace.sessionAt(0);
    ASSERT_NE(quietSession, nullptr);
    askingSession->setBoardModelPersistenceEnabled(false);
    quietSession->setBoardModelPersistenceEnabled(false);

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
    auto* dialog =
        window->findChild<QObject*>(QStringLiteral("board3DThicknessDialog"));
    ASSERT_NE(dialog, nullptr);

    ASSERT_TRUE(QMetaObject::invokeMethod(
        object.get(), "create3DModel", Qt::DirectConnection));
    ASSERT_TRUE(askingSession->board3DThicknessRequired());
    ASSERT_TRUE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }));

    workspace.activateProject(0);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !dialog->property("opened").toBool(); }));
    EXPECT_TRUE(askingSession->board3DThicknessRequired());
    EXPECT_FALSE(quietSession->board3DThicknessRequired());

    workspace.activateProject(1);
    ASSERT_TRUE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }));
    EXPECT_TRUE(askingSession->board3DThicknessRequired());
    EXPECT_FALSE(quietSession->board3DThicknessRequired());
}

TEST(Board3DController, AsyncStepExportSurvivesClosingViewAndProtectsLastSuccess) {
    using easydrc::app::ProjectWorkspace;
    const auto root = fixture::make_f1("board3d_step_export_controller");
    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(root), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);
    QStringList exportLogs;
    QObject::connect(session, &easydrc::app::ProjectSession::board3DLog,
                     session, [&](const QString&, const QString& message) {
                         exportLogs.push_back(message);
                     });

    std::atomic_int buildCalls{0};
    session->boardModels()->setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            buildCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::board3d::build_board(
                input, options, std::move(cancelled));
        });
    session->create3DModel();
    if (session->board3DThicknessRequired())
        session->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   !documentViewKey(workspace, QStringLiteral("3d"),
                                    session->activeBoardModelKey())
                        .isEmpty();
        },
        30000));

    const auto modelKey = session->activeBoardModelKey();
    const auto modelViewKey =
        documentViewKey(workspace, QStringLiteral("3d"), modelKey);
    ASSERT_FALSE(modelKey.isEmpty());
    ASSERT_FALSE(modelViewKey.isEmpty());
    ASSERT_TRUE(session->board3DCanExportStep());

    QTemporaryDir exportDirectory;
    ASSERT_TRUE(exportDirectory.isValid());
    const auto exportedPath =
        filesystemPath(exportDirectory.filePath(QStringLiteral("中文 板体.step")));
    QSignalSpy exportFinished(
        session, &easydrc::app::ProjectSession::board3DStepExportFinished);
    ASSERT_TRUE(session->exportBoardModelStep(
        modelKey, QUrl::fromLocalFile(pathString(exportedPath))));
    EXPECT_TRUE(session->board3DStepExportBusy() ||
                exportFinished.count() > 0);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DStepExportBusy() &&
                   exportFinished.count() == 1;
        },
        30000));
    const auto exportedArgs = exportFinished.takeFirst();
    ASSERT_TRUE(exportedArgs.at(2).toBool())
        << "STEP export message: "
        << exportedArgs.at(3).toString().toStdString();
    ASSERT_TRUE(std::filesystem::is_regular_file(exportedPath));
    EXPECT_EQ(std::filesystem::file_size(exportedPath),
              static_cast<uintmax_t>(
                  session->lastBoard3DStepExportBytes()));
    EXPECT_GT(session->lastBoard3DStepExportBytes(), 0);
    EXPECT_EQ(QFileInfo(session->lastBoard3DStepExportPath()).absoluteFilePath(),
              QFileInfo(pathString(exportedPath)).absoluteFilePath());
    EXPECT_TRUE(session->lastBoard3DStepExportMessage().contains(
        QStringLiteral("导出完成")));
    EXPECT_TRUE(canReadStepGeometry(exportedPath));

    session->boardModels()->documentChanged(0);
    EXPECT_TRUE(session->board3DInfo().value(QStringLiteral("stale")).toBool());
    EXPECT_TRUE(session->board3DCanExportStep());
    const auto stalePath =
        filesystemPath(exportDirectory.filePath(QStringLiteral("上次构建.step")));
    QSignalSpy staleFinished(
        session, &easydrc::app::ProjectSession::board3DStepExportFinished);
    ASSERT_TRUE(session->exportBoardModelStep(
        modelKey, QUrl::fromLocalFile(pathString(stalePath))));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DStepExportBusy() &&
                   staleFinished.count() == 1;
        },
        30000));
    const auto staleArgs = staleFinished.takeFirst();
    ASSERT_TRUE(staleArgs.at(2).toBool())
        << staleArgs.at(3).toString().toStdString();
    EXPECT_TRUE(session->lastBoard3DStepExportMessage().contains(
        QStringLiteral("上次构建模型")));
    EXPECT_TRUE(std::any_of(
        exportLogs.cbegin(), exportLogs.cend(), [](const QString& message) {
            return message.contains(QStringLiteral("3D 模型已过期")) &&
                   message.contains(QStringLiteral("保留上次成功构建的几何"));
        }));
    EXPECT_TRUE(std::filesystem::is_regular_file(stalePath));
    EXPECT_TRUE(canReadStepGeometry(stalePath));

    ASSERT_TRUE(workspace.closeDocumentView(modelViewKey));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return workspace.activeDocumentViewKey() ==
                   QStringLiteral("p:0:2d");
        },
        1000));
    EXPECT_EQ(buildCalls.load(std::memory_order_relaxed), 1);
    EXPECT_TRUE(session->board3DCanExportStep());
    EXPECT_NE(rowForKey(session->tree(), modelKey), -1);

    const auto lastSuccessPath = session->lastBoard3DStepExportPath();
    const auto lastSuccessBytes = session->lastBoard3DStepExportBytes();
    EXPECT_FALSE(session->exportBoardModelStep(
        modelKey, QUrl::fromLocalFile(exportDirectory.path())));
    EXPECT_EQ(session->lastBoard3DStepExportPath(), lastSuccessPath);
    EXPECT_TRUE(session->lastBoard3DStepExportMessage().contains(
        QStringLiteral("目录")));

    const auto failedTarget =
        filesystemPath(exportDirectory.filePath(QStringLiteral("保留 原文件.step")));
    fixture::write_file(failedTarget, "existing-step-target");
    session->boardModels()->setStepExportFunctionForTests(
        [](const easydrc::board3d::BoardBRep&,
           const std::filesystem::path&) {
            easydrc::board3d::StepExportResult result;
            result.success = false;
            result.error = "模拟 STEP 写入失败";
            return result;
        });
    QSignalSpy failureFinished(
        session, &easydrc::app::ProjectSession::board3DStepExportFinished);
    ASSERT_TRUE(session->exportBoardModelStep(
        modelKey, QUrl::fromLocalFile(pathString(failedTarget))));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DStepExportBusy() &&
                   failureFinished.count() == 1;
        },
        30000));
    const auto failureArgs = failureFinished.takeFirst();
    EXPECT_FALSE(failureArgs.at(2).toBool());
    EXPECT_EQ(session->lastBoard3DStepExportPath(), lastSuccessPath);
    EXPECT_EQ(session->lastBoard3DStepExportBytes(), lastSuccessBytes);
    EXPECT_TRUE(session->lastBoard3DStepExportMessage().contains(
        QStringLiteral("模拟 STEP 写入失败")));
    EXPECT_TRUE(std::any_of(
        exportLogs.cbegin(), exportLogs.cend(), [](const QString& message) {
            return message.contains(QStringLiteral("模拟 STEP 写入失败"));
        }));
    EXPECT_EQ(readBytes(failedTarget), QByteArray("existing-step-target"));
    EXPECT_TRUE(std::filesystem::is_regular_file(exportedPath));

    session->deleteBoardModel(modelKey);
    EXPECT_FALSE(session->board3DCanExportStep());
    EXPECT_TRUE(session->activeBoardModelKey().isEmpty());
}

TEST(Board3DController, StepExportCannotOverwriteSourceArchive) {
    const auto root = fixture::make_f1("board3d_step_export_source_guard");
    QTemporaryDir sourceDirectory;
    ASSERT_TRUE(sourceDirectory.isValid());
    const auto sourcePath = filesystemPath(
        sourceDirectory.filePath(QStringLiteral("原始工程.tgz")));
    fixture::write_file(sourcePath, "protected-odb-archive");

    auto document = std::make_shared<edb::PcbDocument>();
    ASSERT_TRUE(easydrc::io::import_odb_directory(*document, root).ok);
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());
    easydrc::app::ProjectSession session(
        document, step, QStringLiteral("protected-source"),
        pathString(sourcePath), QStringLiteral("top"));
    session.setBoardModelPersistenceEnabled(false);

    std::atomic_int exportCalls{0};
    session.boardModels()->setStepExportFunctionForTests(
        [&](const easydrc::board3d::BoardBRep&,
            const std::filesystem::path&) {
            exportCalls.fetch_add(1, std::memory_order_relaxed);
            easydrc::board3d::StepExportResult result;
            result.error = "不应执行";
            return result;
        });
    session.create3DModel();
    if (session.board3DThicknessRequired())
        session.submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !session.board3DBusy() && session.board3DReady(); },
        30000));
    const auto modelKey = session.activeBoardModelKey();
    ASSERT_FALSE(modelKey.isEmpty());
    ASSERT_TRUE(session.board3DCanExportStep());

    EXPECT_FALSE(session.exportBoardModelStep(
        modelKey, QUrl::fromLocalFile(pathString(sourcePath))));
    EXPECT_EQ(exportCalls.load(std::memory_order_relaxed), 0);
    EXPECT_TRUE(session.lastBoard3DStepExportMessage().contains(
        QStringLiteral("不能覆盖当前工程的 ODB++ 源路径")));
    EXPECT_EQ(readBytes(sourcePath), QByteArray("protected-odb-archive"));
}

TEST(Shell, StepExportEntriesReflectModelAvailability) {
    using easydrc::app::ProjectWorkspace;
    const auto root = fixture::make_f1("shell_step_export_entries");
    ProjectWorkspace workspace;
    workspace.setBoardModelPersistenceEnabled(false);
    ASSERT_TRUE(workspace.openProject(pathString(root), QStringLiteral("pcb"))
                    .isEmpty());
    auto* session = workspace.currentSession();
    ASSERT_NE(session, nullptr);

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

    auto* exportAction =
        window->findChild<QObject*>(QStringLiteral("exportCurrent3DModelStep"));
    auto* exportDialog =
        window->findChild<QObject*>(QStringLiteral("board3DStepExportDialog"));
    auto* contextMenu =
        window->findChild<QObject*>(QStringLiteral("board3DContextMenu"));
    auto* treeExport =
        window->findChild<QObject*>(QStringLiteral("exportBoard3DStep"));
    auto* projectPanel =
        window->findChild<QObject*>(QStringLiteral("projectPanel"));
    ASSERT_NE(exportAction, nullptr);
    ASSERT_NE(exportDialog, nullptr);
    ASSERT_NE(contextMenu, nullptr);
    ASSERT_NE(treeExport, nullptr);
    ASSERT_NE(projectPanel, nullptr);
    EXPECT_EQ(exportDialog->property("fileMode").toInt(),
              static_cast<int>(2)); // FileDialog.SaveFile
    EXPECT_EQ(exportDialog->property("defaultSuffix").toString(),
              QStringLiteral("step"));
    EXPECT_TRUE(exportDialog->property("nameFilters").toStringList().join(
        QLatin1Char(' ')).contains(QStringLiteral("*.step")));

    QQmlExpression generatedNameExpression(
        engine.rootContext(), object.get(),
        QStringLiteral(
            "makeStepExportFileName('project:漂亮<>', 'pcb?')"));
    bool generatedNameUndefined = false;
    const QVariant generatedName =
        generatedNameExpression.evaluate(&generatedNameUndefined);
    ASSERT_FALSE(generatedNameExpression.hasError())
        << generatedNameExpression.error().toString().toStdString();
    EXPECT_FALSE(generatedNameUndefined);
    EXPECT_EQ(generatedName.toString(),
              QStringLiteral("project-漂亮-pcb-.step"));

    ASSERT_TRUE(QMetaObject::invokeMethod(
        object.get(), "create3DModel", Qt::DirectConnection));
    if (session->board3DThicknessRequired())
        session->submit3DThickness(
            easydrc::board3d::kDefaultThicknessMm, true);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DBusy() && session->board3DReady() &&
                   workspace.activeDocumentViewKind() == QStringLiteral("3d");
        },
        30000));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return exportAction->property("enabled").toBool(); }, 5000));

    EXPECT_FALSE(workspace.outputVisible());
    QTemporaryDir failureDirectory;
    ASSERT_TRUE(failureDirectory.isValid());
    session->boardModels()->setStepExportFunctionForTests(
        [](const easydrc::board3d::BoardBRep&,
           const std::filesystem::path&) {
            easydrc::board3d::StepExportResult result;
            result.success = false;
            result.error = "UI 日志可见性测试";
            return result;
        });
    QSignalSpy failedExport(
        session, &easydrc::app::ProjectSession::board3DStepExportFinished);
    ASSERT_TRUE(session->exportBoardModelStep(
        session->activeBoardModelKey(),
        QUrl::fromLocalFile(failureDirectory.filePath(
            QStringLiteral("failed.step")))));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session->board3DStepExportBusy() &&
                   failedExport.count() == 1;
        },
        30000));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return workspace.outputVisible(); }, 1000));

    contextMenu->setProperty("canExport", true);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return treeExport->property("enabled").toBool(); }, 1000));

    const auto modelKey = session->activeBoardModelKey();
    const auto modelViewKey =
        documentViewKey(workspace, QStringLiteral("3d"), modelKey);
    ASSERT_FALSE(modelViewKey.isEmpty());
    ASSERT_TRUE(workspace.closeDocumentView(modelViewKey));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return workspace.activeDocumentViewKey() ==
                   QStringLiteral("p:0:2d");
        },
        1000));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !exportAction->property("enabled").toBool(); }, 1000));
    EXPECT_TRUE(session->board3DCanExportStep());
    contextMenu->setProperty("canExport", true);
    EXPECT_TRUE(treeExport->property("enabled").toBool());

    session->deleteBoardModel(modelKey);
    EXPECT_FALSE(session->board3DCanExportStep());
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !exportAction->property("enabled").toBool(); }, 1000));
    EXPECT_FALSE(session->canExportBoardModelStep(modelKey));
    contextMenu->setProperty("canExport",
                             session->canExportBoardModelStep(modelKey));
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !treeExport->property("enabled").toBool(); }, 1000));
}

#include <QElapsedTimer>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

TEST(Board3DController, DropsRunningBuildWhenSessionIsDestroyed) {
    const auto root = fixture::make_f1("board3d_controller_lifecycle");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    std::mutex gateMutex;
    std::condition_variable gate;
    bool release = false;
    std::atomic_bool entered{false};
    std::atomic_bool workerDone{false};

    easydrc::app::BoardModelController::BuildFunction blockedBuild =
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions&,
            easydrc::board3d::CancelCheck) {
            entered.store(true, std::memory_order_release);
            std::unique_lock lock(gateMutex);
            static_cast<void>(gate.wait_for(
                lock, std::chrono::seconds(10), [&] { return release; }));
            easydrc::board3d::BoardBuildResult result;
            result.status = easydrc::board3d::BoardBuildStatus::Failed;
            result.input = std::make_shared<const easydrc::board3d::BoardBuildInput>(input);
            workerDone.store(true, std::memory_order_release);
            return result;
        };

    int logCount = 0;
    auto controller = std::make_unique<easydrc::app::BoardModelController>(
        document, pathString(root));
    controller->setPersistenceEnabled(false);
    controller->setActiveProvider([] { return true; });
    controller->setCurrentStepProvider([step] { return step; });
    controller->setBuildFunctionForTests(blockedBuild);
    QObject::connect(controller.get(), &easydrc::app::BoardModelController::logMessage,
                     &*controller, [&](const QString&, const QString&) { ++logCount; });

    controller->requestCreate(step);
    if (controller->thicknessRequired())
        controller->submitThickness(easydrc::board3d::kDefaultThicknessMm, true);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return entered.load(std::memory_order_acquire); }, 5000));

    const int logsBeforeDestruction = logCount;
    std::thread failSafeRelease([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::lock_guard lock(gateMutex);
        release = true;
        gate.notify_all();
    });
    QElapsedTimer elapsed;
    elapsed.start();
    controller.reset();
    EXPECT_LT(elapsed.elapsed(), 250);
    failSafeRelease.join();
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return workerDone.load(std::memory_order_acquire); }, 5000));
    QTest::qWait(50);
    EXPECT_EQ(logCount, logsBeforeDestruction);
}

TEST(Board3DController, PreviewStatusIdentifiesRoutAndLogsDiagnostics) {
    const auto root = fixture::make_f1("board3d_preview_diagnostics");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    easydrc::app::BoardModelController::BuildFunction previewBuild =
        [](const easydrc::board3d::BoardBuildInput& input,
           const easydrc::board3d::BoardBuildOptions& options,
           easydrc::board3d::CancelCheck cancelled) {
            auto result = easydrc::board3d::build_board(input, options, cancelled);
            if (!result.success || !result.input)
                return result;

            auto snapshot = *result.input;
            snapshot.thickness_confirmed = true;
            snapshot.thickness_mm = result.thickness.value_mm;
            snapshot.unhandled_rout_features = 1;
            result.input =
                std::make_shared<const easydrc::board3d::BoardBuildInput>(
                    std::move(snapshot));
            result.stats.resolved_rout_features = 3;
            result.stats.unhandled_rout_features = 1;
            result.stats.rout_profile_evidence_layers = 1;
            result.status = easydrc::board3d::BoardBuildStatus::Preview;
            result.thickness.confirmed = true;
            result.thickness.preview = false;
            result.diagnostics.push_back({
                easydrc::board3d::DiagnosticSeverity::Warning,
                easydrc::board3d::DiagnosticCode::RoutUnhandled,
                "test ROUT path is not interpreted",
                std::nullopt,
            });
            return result;
        };

    QStringList logs;
    easydrc::app::BoardModelController controller(document, pathString(root));
    controller.setPersistenceEnabled(false);
    controller.setActiveProvider([] { return true; });
    controller.setCurrentStepProvider([step] { return step; });
    controller.setBuildFunctionForTests(previewBuild);
    QObject::connect(&controller, &easydrc::app::BoardModelController::logMessage,
                     &controller, [&](const QString&, const QString& message) {
                         logs.push_back(message);
                     });

    controller.requestCreate(step);
    if (controller.thicknessRequired())
        controller.submitThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }, 30000));

    const auto model = controller.snapshotForStep(step);
    ASSERT_TRUE(model.meshReady);
    EXPECT_TRUE(controller.canExportStep(model.key));
    EXPECT_TRUE(model.preview);
    EXPECT_EQ(model.status, QStringLiteral("预览 · ROUT 刀路未解释"));

    const auto properties = controller.properties(model.key);
    EXPECT_TRUE(properties.value(QStringLiteral("thicknessConfirmed")).toBool());
    EXPECT_TRUE(properties.value(QStringLiteral("brepPresent")).toBool());
    EXPECT_TRUE(properties.value(QStringLiteral("brepReady")).toBool());
    EXPECT_TRUE(properties.value(QStringLiteral("brepClosed")).toBool());
    EXPECT_EQ(properties.value(QStringLiteral("resolvedRoutFeatures")).toULongLong(),
              3u);
    EXPECT_EQ(properties.value(QStringLiteral("unhandledRoutFeatures")).toULongLong(),
              1u);
    EXPECT_EQ(properties.value(QStringLiteral("routProfileEvidenceLayers"))
                  .toULongLong(),
              1u);
    for (const QString& field : {
             QStringLiteral("resolvedBlindHoles"),
             QStringLiteral("resolvedBuriedHoles"),
             QStringLiteral("resolvedFiniteDepthSlots"),
             QStringLiteral("brepWireCount"),
             QStringLiteral("brepShellCount"),
             QStringLiteral("brepEdgeCount"),
             QStringLiteral("brepBadEdgeCount"),
         }) {
        EXPECT_TRUE(properties.contains(field)) << field.toStdString();
    }
    EXPECT_GT(properties.value(QStringLiteral("brepShellCount")).toULongLong(),
              0u);
    EXPECT_GT(properties.value(QStringLiteral("brepEdgeCount")).toULongLong(),
              0u);
    const auto diagnostics =
        properties.value(QStringLiteral("diagnostics")).toString();
    EXPECT_TRUE(diagnostics.contains(QStringLiteral("rout_unhandled")));
    EXPECT_TRUE(diagnostics.contains(QStringLiteral("test ROUT path")));
    EXPECT_TRUE(std::any_of(logs.cbegin(), logs.cend(), [&](const QString& line) {
        return line.contains(QStringLiteral("ROUT 刀路未解释")) &&
               line.contains(QStringLiteral("rout_unhandled"));
    }));
}

TEST(Board3DController, RejectsSuccessfulMeshWithoutOcctBrep) {
    const auto root = fixture::make_f1("board3d_missing_brep");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    easydrc::app::BoardModelController::BuildFunction missingBrep =
        [](const easydrc::board3d::BoardBuildInput& input,
           const easydrc::board3d::BoardBuildOptions& options,
           easydrc::board3d::CancelCheck cancelled) {
            auto result = easydrc::board3d::build_board(input, options, cancelled);
            if (result.success)
                result.brep.reset();
            return result;
        };

    QStringList logs;
    std::atomic_int textureCalls{0};
    easydrc::app::BoardModelController controller(document, pathString(root));
    controller.setPersistenceEnabled(false);
    controller.setActiveProvider([] { return true; });
    controller.setCurrentStepProvider([step] { return step; });
    controller.setBuildFunctionForTests(missingBrep);
    controller.setSurfaceFunctionForTests(
        [&](const easydrc::view::BoardSurfaceInput&,
            easydrc::board3d::CancelCheck) {
            textureCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::view::BoardSurfaceImages{};
        });
    QObject::connect(&controller, &easydrc::app::BoardModelController::logMessage,
                     &controller, [&](const QString&, const QString& message) {
                         logs.push_back(message);
                     });

    controller.requestCreate(step);
    if (controller.thicknessRequired())
        controller.submitThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }, 30000));

    const auto model = controller.snapshotForStep(step);
    EXPECT_FALSE(model.meshReady);
    EXPECT_FALSE(model.brepReady);
    EXPECT_EQ(model.state, QStringLiteral("error"));
    EXPECT_FALSE(controller.canExportStep(model.key));
    EXPECT_TRUE(std::any_of(logs.cbegin(), logs.cend(), [](const QString& line) {
        return line.contains(QStringLiteral("OCCT B-Rep"));
    }));
    EXPECT_EQ(textureCalls.load(std::memory_order_relaxed), 0);
}

TEST(Board3DManifest, PreservesEntryAlgorithmVersionDuringUnrelatedSave) {
    const auto root = fixture::make_f1("board3d_manifest_version");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    QString stepName;
    {
        const auto view = document->read();
        const auto* definition = view.find<edb::StepDefinition>(step);
        ASSERT_NE(definition, nullptr);
        stepName = QString::fromStdString(definition->name);
    }

    const auto manifestRoot = root / "manifests";
    easydrc::app::BoardModelManifestStore store(pathString(manifestRoot));
    easydrc::app::BoardModelManifest manifest;
    manifest.sourcePath = pathString(root);
    {
        const auto view = document->read();
        manifest.sourceFingerprint =
            QString::fromStdString(view.manifest().source_fingerprint);
    }

    easydrc::app::BoardModelManifestEntry legacy;
    legacy.stepName = stepName;
    legacy.algorithmVersion = QStringLiteral("legacy-board-v0");
    legacy.createdAt = QStringLiteral("2026-01-01T00:00:00.000Z");
    legacy.updatedAt = legacy.createdAt;
    manifest.models.push_back(legacy);

    easydrc::app::BoardModelManifestEntry removable;
    removable.stepName = QStringLiteral("removed-step");
    removable.algorithmVersion = easydrc::app::board3d_algorithm_version();
    removable.createdAt = legacy.createdAt;
    removable.updatedAt = legacy.createdAt;
    manifest.models.push_back(removable);

    QString saveError;
    ASSERT_TRUE(store.save(manifest, &saveError)) << saveError.toStdString();

    easydrc::app::BoardModelController controller(
        document, pathString(root), pathString(manifestRoot));
    controller.reloadManifest();

    const auto legacySnapshot = controller.snapshotForStep(step);
    ASSERT_FALSE(legacySnapshot.key.isEmpty());
    EXPECT_EQ(legacySnapshot.state, QStringLiteral("stale"));
    EXPECT_EQ(controller.properties(legacySnapshot.key)
                  .value(QStringLiteral("algorithmVersion"))
                  .toString(),
              QStringLiteral("legacy-board-v0"));

    std::atomic_int buildCalls{0};
    std::atomic_int surfaceCalls{0};
    QStringList logs;
    controller.setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck cancelled) {
            buildCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::board3d::build_board(
                input, options, std::move(cancelled));
        });
    controller.setSurfaceFunctionForTests(
        [&](const easydrc::view::BoardSurfaceInput&,
            easydrc::board3d::CancelCheck) {
            surfaceCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::view::BoardSurfaceImages{};
        });
    QObject::connect(
        &controller, &easydrc::app::BoardModelController::logMessage,
        &controller,
        [&](const QString&, const QString& message) {
            logs.push_back(message);
        });
    EXPECT_FALSE(controller.openModel(legacySnapshot.key));
    EXPECT_FALSE(controller.busy());
    EXPECT_EQ(buildCalls.load(std::memory_order_relaxed), 0);
    EXPECT_EQ(surfaceCalls.load(std::memory_order_relaxed), 0);
    EXPECT_TRUE(std::any_of(
        logs.cbegin(), logs.cend(), [](const QString& message) {
            return message.contains(QStringLiteral("工具 → 创建3D模型"));
        }));

    QString removableKey;
    for (const auto& model : controller.snapshots()) {
        if (model.stepName == QStringLiteral("removed-step")) {
            removableKey = model.key;
            break;
        }
    }
    ASSERT_FALSE(removableKey.isEmpty());
    ASSERT_TRUE(controller.deleteModel(removableKey));

    QFile file(store.manifestPath(pathString(root)));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto saved = QJsonDocument::fromJson(file.readAll()).object();
    QString savedAlgorithm;
    for (const auto& value : saved.value(QStringLiteral("models")).toArray()) {
        const auto object = value.toObject();
        if (object.value(QStringLiteral("step")).toString() == stepName)
            savedAlgorithm =
                object.value(QStringLiteral("algorithm")).toString();
    }
    EXPECT_EQ(savedAlgorithm, QStringLiteral("legacy-board-v0"));
}

TEST(Board3DController, FailedRebuildKeepsOldModelAndParametersAndReportsError) {
    const auto root = fixture::make_f1("board3d_failed_rebuild_transaction");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    edb::StepDefinition definition;
    {
        const auto view = document->read();
        const auto* stored = view.find<edb::StepDefinition>(step);
        ASSERT_NE(stored, nullptr);
        definition = *stored;
    }
    definition.thickness_mm = 1.6;
    definition.thickness_confirmed = true;
    ASSERT_TRUE(document->modify(definition).ok);

    easydrc::app::ProjectSession session(
        document, step, QStringLiteral("failure"), pathString(root),
        QStringLiteral("top"));
    session.setBoardModelPersistenceEnabled(false);
    session.create3DModel();
    if (session.board3DThicknessRequired())
        session.submit3DThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !session.board3DBusy() && session.board3DReady(); }, 30000));

    const auto modelKey = session.activeBoardModelKey();
    ASSERT_FALSE(modelKey.isEmpty());
    const auto oldMesh = session.boardModels()->activeMesh();
    ASSERT_NE(oldMesh, nullptr);
    const auto oldSurfaces = session.boardModels()->activeSurfaces();
    const auto oldTopCacheKey = oldSurfaces.top.cacheKey();
    const auto oldBottomCacheKey = oldSurfaces.bottom.cacheKey();

    {
        const auto view = document->read();
        const auto* stored = view.find<edb::StepDefinition>(step);
        ASSERT_NE(stored, nullptr);
        definition = *stored;
    }
    definition.thickness_mm = 0.0;
    definition.thickness_confirmed = false;
    const auto changed = document->modify(definition);
    ASSERT_TRUE(changed.ok) << changed.error;
    session.boardModels()->documentChanged(changed.revision);

    session.boardModels()->setBuildFunctionForTests(
        [](const easydrc::board3d::BoardBuildInput& input,
           const easydrc::board3d::BoardBuildOptions& options,
           easydrc::board3d::CancelCheck cancelled) {
            auto result = easydrc::board3d::build_board(
                input, options, std::move(cancelled));
            result.brep.reset();
            return result;
        });

    session.create3DModel();
    ASSERT_TRUE(session.board3DThicknessRequired());
    session.submit3DThickness(2.0, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !session.board3DBusy() &&
                   session.board3DState() == QStringLiteral("error");
        },
        30000));

    EXPECT_EQ(session.activeBoardModelKey(), modelKey);
    EXPECT_EQ(session.boardModels()->activeMesh(), oldMesh);
    EXPECT_EQ(session.boardModels()->activeSurfaces().top.cacheKey(),
              oldTopCacheKey);
    EXPECT_EQ(session.boardModels()->activeSurfaces().bottom.cacheKey(),
              oldBottomCacheKey);
    EXPECT_TRUE(session.board3DInfo().value(QStringLiteral("brepReady")).toBool());
    EXPECT_FALSE(session.board3DReady());

    session.openBoardModel(modelKey);
    EXPECT_FALSE(session.board3DThicknessRequired());
    EXPECT_FALSE(session.board3DBusy());
    EXPECT_EQ(session.activeBoardModelKey(), modelKey);
    EXPECT_EQ(session.boardModels()->activeMesh(), oldMesh);
    EXPECT_EQ(session.board3DState(), QStringLiteral("error"));
}

TEST(Board3DController, FailedManifestWriteRollsBackDelete) {
    const auto root = fixture::make_f1("board3d_delete_rollback");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    edb::StepDefinition definition;
    {
        const auto view = document->read();
        const auto* stored = view.find<edb::StepDefinition>(step);
        ASSERT_NE(stored, nullptr);
        definition = *stored;
    }
    definition.thickness_mm = 1.6;
    definition.thickness_confirmed = true;
    ASSERT_TRUE(document->modify(definition).ok);

    easydrc::app::BoardModelController controller(document, pathString(root));
    controller.setPersistenceEnabled(false);
    controller.setActiveProvider([] { return true; });
    controller.setCurrentStepProvider([step] { return step; });
    controller.requestCreate(step);
    if (controller.thicknessRequired())
        controller.submitThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !controller.busy() && !controller.activeKey().isEmpty(); },
        30000));

    const auto model = controller.snapshotForStep(step);
    ASSERT_TRUE(model.meshReady);
    ASSERT_EQ(controller.activeKey(), model.key);
    const auto oldMesh = controller.activeMesh();
    ASSERT_NE(oldMesh, nullptr);
    const auto oldSurfaces = controller.activeSurfaces();
    const auto oldTopCacheKey = oldSurfaces.top.cacheKey();
    const auto oldBottomCacheKey = oldSurfaces.bottom.cacheKey();
    const auto modelCount = controller.snapshots().size();

    const auto blocker = root / "manifest-root-is-a-file";
    fixture::write_file(blocker, "not a directory");
    controller.setManifestRoot(pathString(blocker));
    controller.setPersistenceEnabled(true);

    QStringList rollbackLogs;
    QObject::connect(&controller, &easydrc::app::BoardModelController::logMessage,
                     &controller, [&](const QString&, const QString& message) {
                         rollbackLogs.push_back(message);
                     });
    EXPECT_FALSE(controller.deleteModel(model.key));
    EXPECT_TRUE(std::any_of(
        rollbackLogs.cbegin(), rollbackLogs.cend(), [](const QString& message) {
            return message.contains(QStringLiteral("删除已回滚"));
        }));
    EXPECT_EQ(controller.activeKey(), model.key);
    EXPECT_EQ(controller.activeMesh(), oldMesh);
    EXPECT_EQ(controller.activeSurfaces().top.cacheKey(), oldTopCacheKey);
    EXPECT_EQ(controller.activeSurfaces().bottom.cacheKey(), oldBottomCacheKey);
    EXPECT_EQ(controller.snapshots().size(), modelCount);
    const auto restored = controller.snapshotForStep(step);
    EXPECT_EQ(restored.key, model.key);
    EXPECT_TRUE(restored.meshReady);
    EXPECT_TRUE(restored.brepReady);
    EXPECT_EQ(restored.state, model.state);
    EXPECT_EQ(restored.status, model.status);
}

TEST(Board3DController, CancelledBuildSkipsTextureRasterization) {
    const auto root = fixture::make_f1("board3d_cancel_before_texture");
    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;
    const auto step = document->current_root_step();
    ASSERT_TRUE(step.valid());

    edb::StepDefinition definition;
    {
        const auto view = document->read();
        const auto* stored = view.find<edb::StepDefinition>(step);
        ASSERT_NE(stored, nullptr);
        definition = *stored;
    }
    definition.thickness_mm = 1.6;
    definition.thickness_confirmed = true;
    ASSERT_TRUE(document->modify(definition).ok);

    std::mutex gateMutex;
    std::condition_variable gate;
    bool release = false;
    std::atomic_bool entered{false};
    std::atomic_int textureCalls{0};

    easydrc::app::BoardModelController controller(document, pathString(root));
    controller.setPersistenceEnabled(false);
    controller.setBuildFunctionForTests(
        [&](const easydrc::board3d::BoardBuildInput& input,
            const easydrc::board3d::BoardBuildOptions& options,
            easydrc::board3d::CancelCheck) {
            entered.store(true, std::memory_order_release);
            std::unique_lock lock(gateMutex);
            gate.wait_for(lock, std::chrono::seconds(10), [&] { return release; });
            return easydrc::board3d::build_board(input, options);
        });
    controller.setSurfaceFunctionForTests(
        [&](const easydrc::view::BoardSurfaceInput&,
            easydrc::board3d::CancelCheck) {
            textureCalls.fetch_add(1, std::memory_order_relaxed);
            return easydrc::view::BoardSurfaceImages{};
        });

    controller.requestCreate(step);
    if (controller.thicknessRequired())
        controller.submitThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return entered.load(std::memory_order_acquire); }, 5000));

    const auto model = controller.snapshotForStep(step);
    ASSERT_FALSE(model.key.isEmpty());
    ASSERT_TRUE(controller.deleteModel(model.key));

    {
        std::lock_guard lock(gateMutex);
        release = true;
    }
    gate.notify_all();

    ASSERT_TRUE(QTest::qWaitFor([&] { return !controller.busy(); }, 30000));
    EXPECT_EQ(textureCalls.load(std::memory_order_relaxed), 0);
}

TEST(Board3DController, KeepsInactiveTexturesUntilModelDeletion) {
    const auto root = fixture::make_f1("board3d_texture_cache");
    fixture::fs::copy(root / "steps" / "pcb", root / "steps" / "second",
                      fixture::fs::copy_options::recursive |
                          fixture::fs::copy_options::overwrite_existing);

    auto document = std::make_shared<edb::PcbDocument>();
    const auto imported = easydrc::io::import_odb_directory(*document, root);
    ASSERT_TRUE(imported.ok) << imported.error;

    edb::EntityId firstStep;
    edb::EntityId secondStep;
    {
        const auto view = document->read();
        if (const auto steps = view.by_type(edb::EntityType::StepDefinition)) {
            for (const auto id : *steps) {
                const auto* definition = view.find<edb::StepDefinition>(id);
                if (!definition)
                    continue;
                if (definition->name == "pcb")
                    firstStep = id;
                else if (definition->name == "second")
                    secondStep = id;
            }
        }
    }
    ASSERT_TRUE(firstStep.valid());
    ASSERT_TRUE(secondStep.valid());

    auto currentStep = firstStep;
    easydrc::app::BoardModelController controller(document, pathString(root));
    controller.setPersistenceEnabled(false);
    controller.setActiveProvider([] { return true; });
    controller.setCurrentStepProvider([&] { return currentStep; });
    std::atomic_int surfaceCalls{0};
    controller.setSurfaceFunctionForTests(
        [&](const easydrc::view::BoardSurfaceInput&,
            easydrc::board3d::CancelCheck) {
            surfaceCalls.fetch_add(1, std::memory_order_relaxed);
            easydrc::view::BoardSurfaceImages result;
            result.top = QImage(4, 4, QImage::Format_RGBA8888);
            result.bottom = QImage(4, 4, QImage::Format_RGBA8888);
            result.top.fill(Qt::darkGreen);
            result.bottom.fill(Qt::darkBlue);
            result.size = QSize(4, 4);
            result.pixelsPerMm = 1.0;
            result.topAvailable = true;
            result.bottomAvailable = true;
            return result;
        });

    controller.requestCreate(firstStep);
    if (controller.thicknessRequired())
        controller.submitThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] { return !controller.busy() && !controller.activeKey().isEmpty(); },
        30000));
    const auto firstKey = controller.activeKey();

    currentStep = secondStep;
    controller.requestCreate(secondStep);
    if (controller.thicknessRequired())
        controller.submitThickness(easydrc::board3d::kDefaultThicknessMm, false);
    ASSERT_TRUE(QTest::qWaitFor(
        [&] {
            return !controller.busy() &&
                   !controller.activeKey().isEmpty() &&
                   controller.activeKey() != firstKey;
        },
        30000));

    const auto secondKey = controller.activeKey();
    EXPECT_TRUE(controller.properties(secondKey)
                    .value(QStringLiteral("textureCached"))
                    .toBool());
    EXPECT_GT(controller.properties(secondKey)
                  .value(QStringLiteral("textureCacheBytes"))
                  .toLongLong(),
              0);
    EXPECT_TRUE(controller.activeSurfaces().topAvailable);
    EXPECT_TRUE(controller.activeSurfaces().bottomAvailable);
    EXPECT_TRUE(controller.properties(firstKey)
                    .value(QStringLiteral("textureCached"))
                    .toBool());
    EXPECT_GT(controller.properties(firstKey)
                  .value(QStringLiteral("textureCacheBytes"))
                  .toLongLong(),
              0);
    EXPECT_TRUE(controller.snapshotForStep(firstStep).topTextureAvailable);
    EXPECT_TRUE(controller.snapshotForStep(firstStep).bottomTextureAvailable);
    const auto firstMesh = controller.meshFor(firstKey);
    const auto secondMesh = controller.meshFor(secondKey);
    ASSERT_NE(firstMesh, nullptr);
    ASSERT_NE(secondMesh, nullptr);
    EXPECT_EQ(surfaceCalls.load(std::memory_order_relaxed), 2);

    EXPECT_TRUE(controller.openModel(firstKey));
    EXPECT_FALSE(controller.busy());
    EXPECT_EQ(surfaceCalls.load(std::memory_order_relaxed), 2);
    EXPECT_EQ(controller.meshFor(firstKey), firstMesh);
    EXPECT_EQ(controller.meshFor(secondKey), secondMesh);
}

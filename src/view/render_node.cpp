#include "render_node.hpp"
#include <QFile>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QCoreApplication>
#include "mesh_blocks.hpp"
#include "db/feature_bounds.hpp"
#include <limits>

namespace easydrc::view {
namespace {
QShader shader(const QString& name) {
    QFile file(":/pcb/shaders/" + name + ".qsb");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QShader::fromSerialized(file.readAll());
}
using Buffer = std::unique_ptr<QRhiBuffer>;
Buffer buffer(QRhi* rhi, QRhiBuffer::Type type, QRhiBuffer::UsageFlags usage, quint32 bytes) {
    Buffer result(rhi->newBuffer(type, usage, bytes));
    if (!result->create()) result.reset();
    return result;
}
}

// One pool per scene graph on its render thread. Loader destroys the whole
// FilmLayer on a switch, so the window, rather than the item, owns idle buffers.
struct RenderNode::Pool {
    static constexpr uint64_t limit = 4 * 1024 * 1024;
    static constexpr size_t maxEntries = 256;
    QRhi* device = nullptr;
    uint64_t frame = 0, delay = 1, bytes = 0;
    struct Idle {
        uint64_t retired, bytes;
        Buffer geometry;
        GpuPage page;
    };
    std::vector<Idle> idle;
    Identity key{};
    std::unique_ptr<LayerCache> hot;
    uint64_t hotFrame = 0;
    QMetaObject::Connection tick;

    void dropHot() {
        if (hot) QThreadPool::globalInstance()->start([old=std::shared_ptr<LayerCache>(std::move(hot))] {});
    }
    void advance() {
        ++frame;
        if (hot && (key.document.expired() || frame-hotFrame>300)) dropHot();
        // Bound eviction work on interactive frames.
        int budget=8;
        for (auto it=idle.begin(); it!=idle.end() && budget;) {
            if (frame-it->retired <= 180) { ++it; continue; }
            bytes-=it->bytes;
            it=idle.erase(it);
            --budget;
        }
    }
    void retire(Idle item) {
        if (idle.size()>=maxEntries || bytes+item.bytes>limit) {
            // QRhi owns the destruction fence for overflow, including partial uploads.
            if (item.geometry) item.geometry.release()->deleteLater();
            if (item.page.bindings) item.page.bindings.release()->deleteLater();
            if (item.page.uniform) item.page.uniform.release()->deleteLater();
            if (item.page.instances) item.page.instances.release()->deleteLater();
            return;
        }
        bytes+=item.bytes;
        idle.push_back(std::move(item));
    }
    void retire(GpuPage& page) {
        if (!page.instances || !page.bindings) return;
        const uint64_t size=page.instances->size()+page.uniform->size();
        retire({frame,size,{},std::move(page)});
    }
    void retire(GpuMesh& mesh) {
        for (auto* b : {&mesh.vertices,&mesh.indices,&mesh.curves})
            if (*b) retire({frame,(*b)->size(),std::move(*b),{}});
    }
    Idle take(uint64_t size, QRhiBuffer::UsageFlags usage, RenderMetrics& metrics) {
        auto best=idle.end();
        for (auto it=idle.begin(); it!=idle.end(); ++it) {
            if (frame-it->retired<delay || it->bytes<size || it->bytes>size+size/2) continue;
            if (it->geometry ? it->geometry->usage()!=usage : bool(usage)) continue;
            if (best==idle.end() || it->bytes<best->bytes) best=it;
            if (it->bytes==size) break;
        }
        if (best==idle.end()) return {};
        ++metrics.poolHits;
        bytes-=best->bytes;
        auto result=std::move(*best);
        if (best!=idle.end()-1) *best=std::move(idle.back());
        idle.pop_back();
        return result;
    }
};

void RenderNode::enableReuse(Identity key) {
    auto* rhi=window_->rhi();
    if (!rhi) return;
    static thread_local std::map<QQuickWindow*,std::weak_ptr<Pool>> windows;
    identity_=std::move(key);
    pool_=windows[window_].lock();
    if (pool_ && pool_->device==rhi) return;
    pool_=std::make_shared<Pool>();
    pool_->device=rhi;
    pool_->delay=std::max(1,rhi->resourceLimit(QRhi::FramesInFlight));
    windows[window_]=pool_;
    pool_->tick=QObject::connect(window_,&QQuickWindow::afterFrameEnd,window_,
        [pool=pool_] { pool->advance(); },Qt::DirectConnection);
    QObject::connect(window_,&QQuickWindow::sceneGraphInvalidated,window_,
        [window=window_,weak=std::weak_ptr<Pool>(pool_)] {
            if (auto pool=weak.lock()) {
                QObject::disconnect(pool->tick);
                pool->device=nullptr;
                pool->idle.clear();
                pool->bytes=0;
                pool->dropHot();
                windows.erase(window);
            }
        },Qt::ConnectionType(Qt::DirectConnection | Qt::SingleShotConnection));
}

RenderNode::~RenderNode() {
    if (pool_ && pool_->device) {
        for (auto& it : gpu_) pool_->retire(it.second);
        for (auto& it : meshes_) pool_->retire(it.second);
        for (auto& it : staging_) pool_->retire(it.second.gpu);
        if (cacheable_ && ready_ && pending_.empty() && cache.packedCount()>=128 &&
            cache.meshBytes()<=1024*1024 && !identity_.document.expired()) {
            pool_->dropHot();
            pool_->key=std::move(identity_);
            pool_->hot=std::make_unique<LayerCache>(std::move(cache));
            pool_->hotFrame=pool_->frame;
        }
    }
    if (metrics) metrics->uploading = false;
    if (!reference && (cache.pages.size()>64 || (pool_ && cache.placementCount()>128))) {
        auto retired=std::make_shared<LayerCache>(std::move(cache));
        QThreadPool::globalInstance()->start([retired] {});
    }
    if (cancelInitial_) cancelInitial_->store(true);
    if (metrics) metrics->compiling = false;
    cancelJobs();
}

void RenderNode::cancelJobs() {
    for (auto& entry : jobs_) entry.second.cancelled->store(true);
    jobs_.clear();
    failed_.clear();
    if (metrics) metrics->pending = 0;
}

void RenderNode::refineVisible(const std::set<db::EntityRef>& visible, double density) {
    // Futures from packaged_task never join the worker when a layer is replaced.
    for (auto it=jobs_.begin(); it!=jobs_.end();) {
        if (it->second.result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        try {
            cache.install(it->first,it->second.result.get());
            ++metrics->refinements;
        } catch (...) {
            failed_.insert(it->first);
            qWarning("PCB refinement failed, retaining previous geometry");
        }
        it = jobs_.erase(it);
    }
    for (const auto& ref : visible) {
        if (jobs_.size() >= 2) break;
        if (jobs_.count(ref) || failed_.count(ref)) continue;
        auto compile = cache.refinement(ref,density);
        if (!compile) continue;
        auto work = std::make_shared<std::packaged_task<Mesh()>>(std::move(compile));
        auto cancel = std::make_shared<std::atomic_bool>(false);
        jobs_.emplace(ref,Job{work->get_future(),cancel});
        QThreadPool::globalInstance()->start([work,cancel,item=owner] {
            if (cancel->load()) return;
            (*work)();
            // Only the GUI thread dereferences the guarded item. Marking it dirty
            // also refreshes the cached offscreen FilmLayer when the mouse stops.
            if (!cancel->load()) QMetaObject::invokeMethod(QCoreApplication::instance(),[cancel,item] {
                if (!cancel->load() && item) item->update();
            },Qt::QueuedConnection);
        });
    }
    metrics->pending = jobs_.size();
}

void RenderNode::releaseResources() {
    ready_ = false;
    for (auto& pipeline : pipelines_) pipeline.reset();
    layout_.reset();
    gpu_.clear();
    meshes_.clear();
    staging_.clear();
    indices_.reset();
    corners_.reset();
    for (const auto& item : cache.meshes) cache.dirtyMeshes.insert(item.first);
}

bool RenderNode::makePipelines() {
    auto* rhi = window_->rhi();
    if (!rhi->isFeatureSupported(QRhi::Instancing)) return false;
    const auto vert = shader("primitive.vert"), frag = shader("primitive.frag");
    const auto curveVert = shader("curve.vert"), curveFrag = shader("curve.frag");
    if (!vert.isValid() || !frag.isValid() || !curveVert.isValid() || !curveFrag.isValid()) return false;
    layout_.reset(rhi->newShaderResourceBindings());
    layout_->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, nullptr)});
    if (!layout_->create()) return false;
    QRhiVertexInputLayout input;
    input.setBindings({{sizeof(Vertex)}, {sizeof(Instance), QRhiVertexInputBinding::PerInstance}});
    using A = QRhiVertexInputAttribute;
    input.setAttributes({{0,0,A::Float2,0}, {1,1,A::Float2,0}, {1,2,A::Float2,8},
                         {1,3,A::Float2,16}, {1,4,A::UInt2,24}});
    using P = QRhiGraphicsPipeline;
    QRhiVertexInputLayout curveInput;
    curveInput.setBindings({{sizeof(CurveVertex)}, {sizeof(Instance), QRhiVertexInputBinding::PerInstance}});
    curveInput.setAttributes({{0,0,A::Float2,0}, {1,1,A::Float2,0}, {1,2,A::Float2,8},
                              {1,3,A::Float2,16}, {1,4,A::UInt2,24}, {0,5,A::Float4,8}});
    for (size_t index=0; index<pipelines_.size(); ++index) {
        const bool curve = index>=3;
        const auto exposure = Exposure(index%3);
        auto& pipeline = pipelines_[index];
        pipeline.reset(rhi->newGraphicsPipeline());
        P::TargetBlend blend;
        blend.enable = true;
        blend.colorWrite = exposure == Exposure::Profile ? P::ColorMask(P::G | P::A) : P::ColorMask(P::R | P::A);
        blend.srcColor = blend.srcAlpha = exposure == Exposure::Clear ? P::Zero : P::One;
        blend.dstColor = blend.dstAlpha = P::OneMinusSrcAlpha;
        pipeline->setTargetBlends({blend});
        pipeline->setSampleCount(renderTarget()->sampleCount());
        pipeline->setShaderStages({{QRhiShaderStage::Vertex,curve ? curveVert : vert},
                                   {QRhiShaderStage::Fragment,curve ? curveFrag : frag}});
        pipeline->setVertexInputLayout(curve ? curveInput : input);
        pipeline->setShaderResourceBindings(layout_.get());
        pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        if (!pipeline->create()) return false;
    }
    format_ = renderTarget()->renderPassDescriptor()->serializedFormat();
    samples_ = renderTarget()->sampleCount();
    return true;
}

namespace {
bool heavyLayer(const LayerInput& input) {
    if (input.objects.size() >= 128 || !input.children.empty()) return true;
    size_t edges = 0;
    auto heavy = [&](const db::Outline& outline) {
        if (!outline) return false;
        for (const auto& island : outline->islands()) {
            edges += island.outer.size();
            for (const auto& hole : island.holes) edges += hole.size();
            if (edges >= 128) return true;
        }
        return false;
    };
    for (const auto& entry : input.objects) {
        if (auto surface = std::get_if<db::Surface>(&entry.second)) {
            if (heavy(surface->outline)) return true;
        } else if (auto arc = std::get_if<db::ArcStroke>(&entry.second)) {
            auto symbol = input.symbols.find(arc->symbol_id);
            if (symbol != input.symbols.end() && symbol->second.shape != db::SymbolDefinition::Shape::Circle)
                return true;
        }
    }
    for (const auto& entry : input.symbols)
        for (const auto& exposure : entry.second.exposures)
            if (heavy(exposure.outline)) return true;
    for (const auto& profile : input.profiles) if (heavy(profile.outline)) return true;
    return false;
}
}

void RenderNode::replaceLayer(std::shared_ptr<const LayerInput> source) {
    // Canvas creates a fresh node per binding. Its lifetime is the generation
    // token. Deltas arriving during compilation are replayed before publication.
    if (pool_) {
        cacheable_=source->objects.size()<=8192 && source->children.empty();
        auto& key=pool_->key;
        if (pool_->hot && (key.document.expired() || key.document.lock()!=identity_.document.lock() ||
                          key.revision!=identity_.revision)) pool_->dropHot();
        if (pool_->hot && key.step==identity_.step && key.layer==identity_.layer) {
            cache=std::move(*pool_->hot);
            pool_->hot.reset();
            for (const auto& it : cache.meshes) cache.dirtyMeshes.insert(it.first);
            ++metrics->cacheHits;
            return;
        }
    }
    initialSource_ = std::move(source);
    if (!heavyLayer(*initialSource_)) return;
    metrics->compiling = true;
    ++metrics->initialJobs;
    cancelInitial_ = std::make_shared<std::atomic_bool>(false);
    auto work = std::make_shared<std::packaged_task<LayerCache()>>([snapshot=initialSource_,cancel=cancelInitial_,stats=metrics,pack=!reference,compact=bool(pool_)] {
        QElapsedTimer timer;
        timer.start();
        LayerCache result;
        if (!cancel->load()) {
            result.reset(*snapshot,true,true,compact);
            if (!cancel->load()) {
                result.draws();
                if (pack) result.batchSmallSurfaces();
                for (auto& page : result.pages) result.pageBounds(page.second);
            }
        }
        if (!cancel->load()) stats->compileNs = timer.nsecsElapsed();
        return result;
    });
    initial_ = work->get_future();
    QThreadPool::globalInstance()->start([work,cancel=cancelInitial_,item=owner] {
        if (cancel->load()) return;
        (*work)();
        if (!cancel->load()) QMetaObject::invokeMethod(QCoreApplication::instance(),[cancel,item] {
            if (!cancel->load() && item) item->update();
        },Qt::QueuedConnection);
    });
}

bool RenderNode::acceptInitial() {
    if (!initialSource_) return true;
    if (initial_.valid()) {
        if (initial_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        try {
            cache = initial_.get();
        } catch (...) {
            qWarning("PCB background compilation failed, retrying on render thread");
            cache.reset(*initialSource_,true,true,bool(pool_));
        }
    } else {
        cache.reset(*initialSource_,true,true,bool(pool_));
    }
    initialSource_.reset();
    return true;
}

void RenderNode::updateLayer(LayerInput delta, std::set<db::EntityRef> changed) {
    cacheable_=false;
    pending_.push_back({std::move(delta), std::move(changed)});
}

void RenderNode::prepare() {
    ready_ = false;
    if (!acceptInitial()) return;
    if (!pending_.empty()) {
        cancelJobs();
        if (pool_) for (auto& it : staging_) pool_->retire(it.second.gpu);
        staging_.clear();
        for (auto& item : gpu_) if (item.second.copying) item.second.copied=0;
    }
    for (const auto& update : pending_) cache.update(update.input,update.changed);
    if (!pending_.empty() && !reference) cache.batchSmallSurfaces();
    pending_.clear();
    auto* rhi = window_->rhi();
    if (!rhi) return;
    if (!pipelines_.back() || format_ != renderTarget()->renderPassDescriptor()->serializedFormat() ||
        samples_ != renderTarget()->sampleCount()) {
        if (!makePipelines()) { qWarning("Cannot create PCB graphics pipeline"); return; }
    }
    auto* batch = rhi->nextResourceUpdateBatch();
    quint64 uploaded = 0;
    // A failed allocation can be retried using the CPU pages on the next frame.
    auto fail = [&] { batch->release(); releaseResources(); qWarning("Cannot allocate PCB buffers"); };
    if (!corners_) {
        constexpr float corners[] = {-1,-1, 1,-1, -1,1, 1,1};
        constexpr quint16 indices[] = {0,1,2, 2,1,3};
        corners_ = buffer(rhi,QRhiBuffer::Immutable,QRhiBuffer::VertexBuffer,sizeof(corners));
        indices_ = buffer(rhi,QRhiBuffer::Immutable,QRhiBuffer::IndexBuffer,sizeof(indices));
        if (!corners_ || !indices_) { fail(); return; }
        batch->uploadStaticBuffer(corners_.get(),corners);
        batch->uploadStaticBuffer(indices_.get(),indices);
    }
    visible_.clear();
    std::set<db::EntityRef> visibleMeshes;
    const auto halfWidth = (itemSize.width() / 2 + 2) / scale;
    const auto halfHeight = (itemSize.height() / 2 + 2) / scale;
    halfWidth_ = halfWidth;
    halfHeight_ = halfHeight;
    const auto minX = db::bounded_coord(std::floor((center.x() - halfWidth) * db::kUnitsPerMm));
    const auto minY = db::bounded_coord(std::floor((center.y() - halfHeight) * db::kUnitsPerMm));
    const auto maxX = db::bounded_coord(std::ceil((center.x() + halfWidth) * db::kUnitsPerMm));
    const auto maxY = db::bounded_coord(std::ceil((center.y() + halfHeight) * db::kUnitsPerMm));
    const db::Box viewport(minX, minY, maxX, maxY);
    for (auto& [key, page] : cache.pages)
        if (cache.pageBounds(page).touches(viewport)) {
            visible_.insert(key);
            if (key.mesh.valid()) visibleMeshes.insert(key.mesh);
        }

    const auto transform = *projectionMatrix() * *matrix();
    const auto pixels = renderTarget()->pixelSize();
    const auto density = scale*0.5*std::max(
        std::hypot(transform(0,0)*pixels.width(),transform(1,0)*pixels.height()),
        std::hypot(transform(0,1)*pixels.width(),transform(1,1)*pixels.height()));
    if (staging_.empty()) refineVisible(visibleMeshes,density);
    QElapsedTimer uploadClock;
    uploadClock.start();
    constexpr quint64 budget = 2*1024*1024;
    auto remaining = [&]() -> quint64 {
        if (reference) return std::numeric_limits<quint32>::max();
        if (uploaded>=budget || (uploaded && uploadClock.nsecsElapsed()>=3000000)) return 0;
        return budget-uploaded;
    };
    auto finishBatch = [&](bool more) {
        commandBuffer()->resourceUpdate(batch);
        counter->fetch_add(uploaded);
        if (uploaded) {
            ++metrics->uploadFrames;
            metrics->uploadNs += uploadClock.nsecsElapsed();
            metrics->peakBytes = std::max<uint64_t>(metrics->peakBytes.load(),uploaded);
        }
        metrics->uploading = more;
        if (more && owner) QMetaObject::invokeMethod(owner.data(),"update",Qt::QueuedConnection);
    };
    // A camera jump can leave a partial mesh off screen. Discard its staging
    // buffers and leave it dirty until it becomes visible again.
    for (auto it=staging_.begin();it!=staging_.end();)
        if (!visibleMeshes.count(it->first)) {
            if (pool_) pool_->retire(it->second.gpu);
            it=staging_.erase(it);
        } else ++it;
    for (auto it = cache.dirtyMeshes.begin(); it != cache.dirtyMeshes.end();) {
        const auto ref = *it;
        const auto mesh = cache.meshes.find(ref);
        if (mesh == cache.meshes.end() || mesh->second.empty()) {
            if (pool_ && meshes_.count(ref)) pool_->retire(meshes_.at(ref));
            meshes_.erase(ref);
        } else if (visibleMeshes.count(ref)) {
            const auto& data = mesh->second;
            const auto vertexBytes = data.vertices.size() * sizeof(Vertex);
            const auto indexBytes = data.indices.size() * sizeof(uint32_t);
            const auto curveBytes = data.curves.size()*sizeof(CurveVertex);
            if (std::max({vertexBytes,indexBytes,curveBytes}) > size_t(std::numeric_limits<int>::max())) { fail(); return; }
            if (!remaining()) { finishBatch(true); return; }
            auto& partial = staging_[ref];
            auto& gpu = partial.gpu;
            gpu.indexCount = uint32_t(data.indices.size());
            gpu.curveCount = uint32_t(data.curves.size());
            size_t base = 0;
            bool allocationFailed = false;
            auto copy = [&](Buffer& target, QRhiBuffer::UsageFlags usage, const void* source, size_t bytes) {
                const auto offset = partial.copied-base;
                base += bytes;
                if (offset>=bytes) return true;
                const auto chunk = quint32(std::min<quint64>(remaining(),bytes-offset));
                if (!chunk) return false;
                if (!target && pool_) target=pool_->take(bytes,usage,*metrics).geometry;
                if (!target) target=buffer(rhi,!pool_ && chunk==bytes ? QRhiBuffer::Immutable : QRhiBuffer::Static,usage,quint32(bytes));
                if (!target) { allocationFailed=true; return false; }
                batch->uploadStaticBuffer(target.get(),quint32(offset),chunk,static_cast<const char*>(source)+offset);
                partial.copied+=chunk;
                uploaded+=chunk;
                return offset+chunk==bytes;
            };
            if (!copy(gpu.vertices,QRhiBuffer::VertexBuffer,data.vertices.data(),vertexBytes) ||
                !copy(gpu.indices,QRhiBuffer::IndexBuffer,data.indices.data(),indexBytes) ||
                !copy(gpu.curves,QRhiBuffer::VertexBuffer,data.curves.data(),curveBytes)) {
                if (allocationFailed) fail(); else finishBatch(true);
                return;
            }
            if (pool_ && meshes_.count(ref)) pool_->retire(meshes_.at(ref));
            meshes_.insert_or_assign(ref,std::move(gpu));
            staging_.erase(ref);
        } else {
            ++it;
            continue;
        }
        it = cache.dirtyMeshes.erase(it);
    }
    for (auto it = gpu_.begin(); it != gpu_.end();) {
        if (!cache.pages.count(it->first)) {
            if (pool_) pool_->retire(it->second);
            it = gpu_.erase(it);
        } else
            ++it;
    }
    for (const auto& key : visible_) {
        auto& page = cache.pages.at(key);
        auto& gpu = gpu_[key];
        if ((!gpu.instances || gpu.copying || !page.dirty.empty()) && !remaining()) { finishBatch(true); return; }
        if (pool_ && !gpu.uniform) {
            const auto capacity=std::max<size_t>(page.instances.size(),key.mesh.valid() ? 1 : 64);
            gpu=pool_->take(capacity*sizeof(Instance)+80,{},*metrics).page;
            gpu.copied=0;
            gpu.copying=bool(gpu.instances);
        }
        if (!gpu.uniform) {
            gpu.uniform = buffer(rhi,QRhiBuffer::Dynamic,QRhiBuffer::UniformBuffer,80);
            if (!gpu.uniform) { fail(); return; }
            gpu.bindings.reset(rhi->newShaderResourceBindings());
            gpu.bindings->setBindings({QRhiShaderResourceBinding::uniformBuffer(0,QRhiShaderResourceBinding::VertexStage,gpu.uniform.get())});
            if (!gpu.bindings->create()) { fail(); return; }
        }
        if (!gpu.instances || page.instances.size() > gpu.capacity) {
            constexpr auto maxInstances = uint32_t(std::numeric_limits<int>::max() / sizeof(Instance));
            if (page.instances.size() > maxInstances) { fail(); return; }
            const uint32_t minimum = !reference && key.mesh.valid() ? 1u : 64u;
            gpu.capacity = std::max(uint32_t(page.instances.size()),
                                    std::min(maxInstances, std::max(minimum, gpu.capacity*2)));
            gpu.instances = buffer(rhi,QRhiBuffer::Dynamic,QRhiBuffer::VertexBuffer,gpu.capacity*sizeof(Instance));
            if (!gpu.instances) { fail(); return; }
            gpu.copied=0;
            gpu.copying=true;
        }
        if (gpu.copying) {
            const auto bytes=quint32(page.instances.size()*sizeof(Instance));
            const auto chunk=quint32(std::min<quint64>(bytes-gpu.copied,remaining()));
            if (chunk) batch->updateDynamicBuffer(gpu.instances.get(),gpu.copied,chunk,
                reinterpret_cast<const char*>(page.instances.data())+gpu.copied);
            uploaded+=chunk;
            gpu.copied+=chunk;
            if (gpu.copied<bytes) { finishBatch(true); return; }
            gpu.copying=false;
        } else {
            for (auto it = page.dirty.begin(); it != page.dirty.end();) {
                const auto first = *it++;
                auto end = first+1;
                const auto limit=remaining()/sizeof(Instance);
                if (!limit) { finishBatch(true); return; }
                while (it != page.dirty.end() && *it == end && end-first<limit) { ++it; ++end; }
                const auto bytes = (end-first)*sizeof(Instance);
                batch->updateDynamicBuffer(gpu.instances.get(),first*sizeof(Instance),quint32(bytes),page.instances.data()+first);
                uploaded += bytes;
                page.dirty.erase(page.dirty.begin(),it);
            }
        }
        page.dirty.clear();
        QMatrix4x4 camera;
        const auto horizontalScale = mirrored ? -scale : scale;
        camera.translate(float(itemSize.width()/2 + (key.tileX*double(LayerCache::tileMm)-center.x())*horizontalScale),
                         float(itemSize.height()/2 - (key.tileY*double(LayerCache::tileMm)-center.y())*scale));
        camera.scale(float(horizontalScale),float(-scale));
        const auto mvp = *projectionMatrix() * *matrix() * camera;
        const auto size = renderTarget()->pixelSize();
        const double sx = std::hypot(mvp(0,0)*size.width(),mvp(1,0)*size.height())/2;
        const double sy = std::hypot(mvp(0,1)*size.width(),mvp(1,1)*size.height())/2;
        const float pad = float(1.5/std::max(1e-9,std::min(sx,sy)));
        batch->updateDynamicBuffer(gpu.uniform.get(),0,64,mvp.constData());
        batch->updateDynamicBuffer(gpu.uniform.get(),64,4,&pad);
    }
    if (uploaded || metrics->uploading || metrics->compiling) {
        uint64_t bytes = corners_->size()+indices_->size();
        for (const auto& [key,page] : gpu_) {
            if (page.uniform) bytes+=page.uniform->size();
            if (page.instances) bytes+=page.instances->size();
        }
        for (const auto& [ref,m] : meshes_) {
            if (m.vertices) bytes+=m.vertices->size();
            if (m.indices) bytes+=m.indices->size();
            if (m.curves) bytes+=m.curves->size();
        }
        metrics->gpuBytes=bytes;
        metrics->poolBytes=pool_ ? pool_->bytes : 0;
        metrics->cachedMeshBytes=pool_ && pool_->hot ? pool_->hot->meshBytes() : 0;
        metrics->cpuMeshBytes=cache.meshBytes();
    }
    finishBatch(false);
    ready_ = true;
    metrics->compiling = false;
}

void RenderNode::render(const RenderState*) {
    if (!ready_) return;
    QElapsedTimer drawClock;
    drawClock.start();
    auto* cb = commandBuffer();
    const auto size = renderTarget()->pixelSize();
    cb->setViewport({0,0,float(size.width()),float(size.height())});
    uint64_t triangles = 0, calls = 0;
    for (const auto& draw : cache.draws()) {
        if (!visible_.count(draw.page)) continue;
        auto& page = gpu_.at(draw.page);
        const auto mesh = meshes_.find(draw.page.mesh);
        if (draw.page.mesh.valid() && mesh == meshes_.end()) continue;
        const bool quad = mesh == meshes_.end();
        QRhiCommandBuffer::VertexInput bindings[] = {
            {quad ? corners_.get() : mesh->second.vertices.get(),0}, {page.instances.get(),quint32(draw.first*sizeof(Instance))}};
        BlockRanges interior, curves;
        if (!quad) {
            const auto& cpu = cache.meshes.at(draw.page.mesh);
            if ((!cpu.interiorBlocks.empty() || !cpu.curveBlocks.empty()) && draw.count==1) {
                const auto& instance = cache.pages.at(draw.page).instances[draw.first];
                const auto v = localView(instance,center.x()-draw.page.tileX*double(LayerCache::tileMm),
                    center.y()-draw.page.tileY*double(LayerCache::tileMm),halfWidth_,halfHeight_);
                interior = selectBlocks(cpu.interiorBlocks,mesh->second.indexCount,v);
                curves = selectBlocks(cpu.curveBlocks,mesh->second.curveCount,v);
                if (!reference) {
                    interior.optimize(halfWidth_,false);
                    curves.optimize(halfWidth_,true);
                } else {
                    // A wider viewport intersects more fragmented leaves. Keep
                    // tight cuts for high zoom and for the heavier curve vertices.
                    const uint32_t budget = uint32_t(std::clamp(halfWidth_*768.,256.,4096.));
                    interior.coalesce(budget);
                    curves.coalesce(budget/2);
                }
            } else {
                interior.append(0,mesh->second.indexCount);
                curves.append(0,mesh->second.curveCount);
            }
        } else {
            interior.append(0,6);
        }
        if (interior.size) {
            cb->setGraphicsPipeline(pipelines_[size_t(draw.exposure)].get());
            cb->setShaderResources(page.bindings.get());
            cb->setVertexInput(0, 2, bindings, quad ? indices_.get() : mesh->second.indices.get(), 0,
                               quad ? QRhiCommandBuffer::IndexUInt16 : QRhiCommandBuffer::IndexUInt32);
            for (size_t i=0; i<interior.size; ++i) {
                const auto& range = interior.ranges[i];
                cb->drawIndexed(range.count,draw.count,range.first);
                triangles += uint64_t(range.count/3)*draw.count;
                ++calls;
            }
        }
        if (curves.size) {
            cb->setGraphicsPipeline(pipelines_[3+size_t(draw.exposure)].get());
            cb->setShaderResources(page.bindings.get());
            bindings[0] = {mesh->second.curves.get(),0};
            cb->setVertexInput(0,2,bindings);
            for (size_t i=0; i<curves.size; ++i) {
                const auto& range = curves.ranges[i];
                cb->draw(range.count,draw.count,range.first);
                triangles += uint64_t(range.count/3)*draw.count;
                ++calls;
            }
        }
    }
    metrics->drawNs = drawClock.nsecsElapsed();
    metrics->triangles = triangles;
    metrics->calls = calls;
    ++metrics->completedFrames;
}

} // namespace easydrc::view

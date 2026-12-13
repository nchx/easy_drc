#include "render_node.hpp"
#include <QFile>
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

void RenderNode::releaseResources() {
    ready_ = false;
    for (auto& pipeline : pipelines_) pipeline.reset();
    layout_.reset();
    gpu_.clear();
    meshes_.clear();
    indices_.reset();
    corners_.reset();
    for (const auto& item : cache.meshes) cache.dirtyMeshes.insert(item.first);
}

bool RenderNode::makePipelines() {
    auto* rhi = window_->rhi();
    if (!rhi->isFeatureSupported(QRhi::Instancing)) return false;
    const auto vert = shader("primitive.vert"), frag = shader("primitive.frag");
    if (!vert.isValid() || !frag.isValid()) return false;
    layout_.reset(rhi->newShaderResourceBindings());
    layout_->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, nullptr)});
    if (!layout_->create()) return false;
    QRhiVertexInputLayout input;
    input.setBindings({{sizeof(Vertex)}, {sizeof(Instance), QRhiVertexInputBinding::PerInstance}});
    using A = QRhiVertexInputAttribute;
    input.setAttributes({{0,0,A::Float2,0}, {1,1,A::Float2,0}, {1,2,A::Float2,8},
                         {1,3,A::Float2,16}, {1,4,A::UInt2,24}});
    using P = QRhiGraphicsPipeline;
    for (auto exposure : {Exposure::Add, Exposure::Clear, Exposure::Profile}) {
        auto& pipeline = pipelines_[size_t(exposure)];
        pipeline.reset(rhi->newGraphicsPipeline());
        P::TargetBlend blend;
        blend.enable = true;
        blend.colorWrite = exposure == Exposure::Profile ? P::ColorMask(P::G | P::A) : P::ColorMask(P::R | P::A);
        blend.srcColor = blend.srcAlpha = exposure == Exposure::Clear ? P::Zero : P::One;
        blend.dstColor = blend.dstAlpha = P::OneMinusSrcAlpha;
        pipeline->setTargetBlends({blend});
        pipeline->setSampleCount(renderTarget()->sampleCount());
        pipeline->setShaderStages({{QRhiShaderStage::Vertex,vert}, {QRhiShaderStage::Fragment,frag}});
        pipeline->setVertexInputLayout(input);
        pipeline->setShaderResourceBindings(layout_.get());
        pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        if (!pipeline->create()) return false;
    }
    format_ = renderTarget()->renderPassDescriptor()->serializedFormat();
    samples_ = renderTarget()->sampleCount();
    return true;
}

void RenderNode::replaceLayer(const LayerInput& source) {
    pending_.clear();
    pending_.push_back({source, {}, true});
}

void RenderNode::updateLayer(LayerInput delta, std::set<db::EntityRef> changed) {
    pending_.push_back({std::move(delta), std::move(changed), false});
}

void RenderNode::prepare() {
    ready_ = false;
    for (const auto& update : pending_) {
        if (update.replace)
            cache.reset(update.input);
        else
            cache.update(update.input, update.changed);
    }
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

    for (auto it = cache.dirtyMeshes.begin(); it != cache.dirtyMeshes.end();) {
        const auto ref = *it;
        const auto mesh = cache.meshes.find(ref);
        if (mesh == cache.meshes.end() || mesh->second.empty()) {
            meshes_.erase(ref);
        } else if (visibleMeshes.count(ref)) {
            const auto& data = mesh->second;
            const auto vertexBytes = data.vertices.size() * sizeof(Vertex);
            const auto indexBytes = data.indices.size() * sizeof(uint32_t);
            if (std::max(vertexBytes, indexBytes) > size_t(std::numeric_limits<int>::max())) { fail(); return; }
            GpuMesh gpu{
                buffer(rhi, QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(vertexBytes)),
                buffer(rhi, QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, quint32(indexBytes)),
                uint32_t(data.indices.size())};
            if (!gpu.vertices || !gpu.indices) { fail(); return; }
            batch->uploadStaticBuffer(gpu.vertices.get(), data.vertices.data());
            batch->uploadStaticBuffer(gpu.indices.get(), data.indices.data());
            meshes_.insert_or_assign(ref, std::move(gpu));
        } else {
            ++it;
            continue;
        }
        it = cache.dirtyMeshes.erase(it);
    }
    for (auto it = gpu_.begin(); it != gpu_.end();) {
        if (!cache.pages.count(it->first))
            it = gpu_.erase(it);
        else
            ++it;
    }
    for (const auto& key : visible_) {
        auto& page = cache.pages.at(key);
        auto& gpu = gpu_[key];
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
            gpu.capacity = std::max(uint32_t(page.instances.size()),
                                    std::min(maxInstances, std::max(64u, gpu.capacity*2)));
            gpu.instances = buffer(rhi,QRhiBuffer::Dynamic,QRhiBuffer::VertexBuffer,gpu.capacity*sizeof(Instance));
            if (!gpu.instances) { fail(); return; }
            const auto bytes = quint32(page.instances.size()*sizeof(Instance));
            batch->updateDynamicBuffer(gpu.instances.get(),0,bytes,page.instances.data());
            uploaded += bytes;
        } else {
            for (auto it = page.dirty.begin(); it != page.dirty.end();) {
                const auto first = *it++;
                auto end = first+1;
                while (it != page.dirty.end() && *it == end) { ++it; ++end; }
                const auto bytes = (end-first)*sizeof(Instance);
                batch->updateDynamicBuffer(gpu.instances.get(),first*sizeof(Instance),quint32(bytes),page.instances.data()+first);
                uploaded += bytes;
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
    commandBuffer()->resourceUpdate(batch);
    counter->fetch_add(uploaded);
    ready_ = true;
}

void RenderNode::render(const RenderState*) {
    if (!ready_) return;
    auto* cb = commandBuffer();
    const auto size = renderTarget()->pixelSize();
    cb->setViewport({0,0,float(size.width()),float(size.height())});
    for (const auto& draw : cache.draws()) {
        if (!visible_.count(draw.page)) continue;
        auto& page = gpu_.at(draw.page);
        const auto mesh = meshes_.find(draw.page.mesh);
        if (draw.page.mesh.valid() && mesh == meshes_.end()) continue;
        const bool quad = mesh == meshes_.end();
        cb->setGraphicsPipeline(pipelines_[size_t(draw.exposure)].get());
        cb->setShaderResources(page.bindings.get());
        const QRhiCommandBuffer::VertexInput bindings[] = {
            {quad ? corners_.get() : mesh->second.vertices.get(),0}, {page.instances.get(),quint32(draw.first*sizeof(Instance))}};
        cb->setVertexInput(0, 2, bindings, quad ? indices_.get() : mesh->second.indices.get(), 0,
                           quad ? QRhiCommandBuffer::IndexUInt16 : QRhiCommandBuffer::IndexUInt32);
        cb->drawIndexed(quad ? 6 : mesh->second.indexCount, draw.count);
    }
}

} // namespace easydrc::view

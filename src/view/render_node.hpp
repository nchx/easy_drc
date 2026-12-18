#pragma once

#include "layer_cache.hpp"
#include <QQuickWindow>
#include <QPointer>
#include <QQuickItem>
#include <future>
#include <QSGRenderNode>
#include <rhi/qrhi.h>

namespace easydrc::view {

class RenderNode final : public QSGRenderNode {
public:
    explicit RenderNode(QQuickWindow* window) : window_(window) {}
    void adoptPrepared(LayerCache&& data, bool cacheable) {
        cacheable_=cacheable;
        cache=std::move(data);
        metrics->compiling=true;
    }
    void replaceLayer(std::shared_ptr<const LayerInput> source);
    void updateLayer(LayerInput delta, std::set<db::EntityRef> changed);
    QPointF center;
    QSizeF itemSize;
    double scale = 1;
    bool mirrored = false;
    void prepare() override;
    void render(const RenderState*) override;
    void releaseResources() override;
    RenderingFlags flags() const override { return NoExternalRendering; }
    StateFlags changedStates() const override { return ViewportState | BlendState; }
    std::shared_ptr<std::atomic<quint64>> counter;
    std::shared_ptr<RenderMetrics> metrics;
    bool reference = false;
    struct Identity {
        std::weak_ptr<db::PcbDocument> document;
        db::RevisionId revision;
        db::EntityId step;
        std::string layer;
    };
    void enableReuse(Identity key);
    QPointer<QQuickItem> owner;
    ~RenderNode() override;
private:
    void refineVisible(const std::set<db::EntityRef>&, double density);
    void cancelJobs();
    struct Job {
        std::future<Mesh> result;
        std::shared_ptr<std::atomic_bool> cancelled;
    };
    std::map<db::EntityRef, Job> jobs_;
    std::set<db::EntityRef> failed_;
    double halfWidth_ = 0, halfHeight_ = 0;
    std::future<LayerCache> initial_;
    std::shared_ptr<std::atomic_bool> cancelInitial_;
    std::shared_ptr<const LayerInput> initialSource_;
    bool acceptInitial();
    struct LayerUpdate {
        LayerInput input;
        std::set<db::EntityRef> changed;
    };
    LayerCache cache;
    std::vector<LayerUpdate> pending_;
    struct GpuPage {
        std::unique_ptr<QRhiBuffer> instances, uniform;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        uint32_t capacity = 0, copied = 0;
        bool copying = false;
    };
    bool makePipelines();
    QQuickWindow* window_;
    std::map<PageKey, GpuPage> gpu_;
    struct GpuMesh {
        std::unique_ptr<QRhiBuffer> vertices, indices;
        uint32_t indexCount = 0;
        std::unique_ptr<QRhiBuffer> curves;
        uint32_t curveCount = 0;
    };
    std::map<db::EntityRef, GpuMesh> meshes_;
    struct PartialMesh {
        GpuMesh gpu;
        size_t copied = 0;
    };
    std::map<db::EntityRef, PartialMesh> staging_;
    std::set<PageKey> visible_;
    std::unique_ptr<QRhiBuffer> corners_, indices_;
    std::unique_ptr<QRhiShaderResourceBindings> layout_;
    std::array<std::unique_ptr<QRhiGraphicsPipeline>,6> pipelines_;
    QVector<quint32> format_;
    int samples_ = 0;
    bool ready_ = false;
    struct Pool;
    std::shared_ptr<Pool> pool_;
    Identity identity_{};
    bool cacheable_ = false;
};
} // namespace easydrc::view

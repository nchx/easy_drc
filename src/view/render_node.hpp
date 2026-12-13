#pragma once

#include "layer_cache.hpp"
#include <QQuickWindow>
#include <QSGRenderNode>
#include <rhi/qrhi.h>

namespace easydrc::view {

class RenderNode final : public QSGRenderNode {
public:
    explicit RenderNode(QQuickWindow* window) : window_(window) {}
    void replaceLayer(const LayerInput& source);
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
private:
    struct LayerUpdate {
        LayerInput input;
        std::set<db::EntityRef> changed;
        bool replace = false;
    };
    LayerCache cache;
    std::vector<LayerUpdate> pending_;
    struct GpuPage {
        std::unique_ptr<QRhiBuffer> instances, uniform;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        uint32_t capacity = 0;
    };
    bool makePipelines();
    QQuickWindow* window_;
    std::map<PageKey, GpuPage> gpu_;
    struct GpuMesh {
        std::unique_ptr<QRhiBuffer> vertices, indices;
        uint32_t indexCount;
    };
    std::map<db::EntityRef, GpuMesh> meshes_;
    std::set<PageKey> visible_;
    std::unique_ptr<QRhiBuffer> corners_, indices_;
    std::unique_ptr<QRhiShaderResourceBindings> layout_;
    std::array<std::unique_ptr<QRhiGraphicsPipeline>,3> pipelines_;
    QVector<quint32> format_;
    int samples_ = 0;
    bool ready_ = false;
};
} // namespace easydrc::view

#pragma once

#include "layer_cache.hpp"
#include <QQuickWindow>
#include <QSGRenderNode>
#include <rhi/qrhi.h>

namespace easydrc::view {

class RenderNode final : public QSGRenderNode {
public:
    explicit RenderNode(QQuickWindow* window) : window_(window) {}
    LayerCache cache;
    QPointF center;
    QSizeF itemSize;
    double scale = 1;
    void prepare() override;
    void render(const RenderState*) override;
    void releaseResources() override;
    RenderingFlags flags() const override { return NoExternalRendering; }
    StateFlags changedStates() const override { return ViewportState | BlendState; }
    std::shared_ptr<std::atomic<quint64>> counter;
private:
    struct GpuPage {
        std::unique_ptr<QRhiBuffer> instances, uniform;
        std::unique_ptr<QRhiShaderResourceBindings> bindings;
        uint32_t capacity = 0;
    };
    bool makePipelines();
    QQuickWindow* window_;
    std::map<PageKey, GpuPage> gpu_;
    std::map<db::EntityRef, std::unique_ptr<QRhiBuffer>> meshes_;
    std::unique_ptr<QRhiBuffer> corners_, indices_;
    std::unique_ptr<QRhiShaderResourceBindings> layout_;
    std::array<std::unique_ptr<QRhiGraphicsPipeline>,3> pipelines_;
    QVector<quint32> format_;
    int samples_ = 0;
    bool ready_ = false;
};
} // namespace easydrc::view

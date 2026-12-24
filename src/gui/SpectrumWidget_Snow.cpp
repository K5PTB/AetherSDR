#include "SpectrumWidget.h"
#include "ChristmasGreeting.h"
#include "core/AppSettings.h"

#include <QFile>
#include <QTimer>
#include <algorithm>
#include <memory>

// Christmas edition: snow on the panadapter. The drawing is all in
// resources/shaders/snow.frag; this file owns the clock and GPU resources.

namespace AetherSDR {

namespace {

constexpr int kSnowFrameMs = 33;
constexpr float kSnowMaxDepthPx = 12.0f;     // settled on the trace
constexpr double kGreetingCentre = 0.36;     // fraction of the plot height, from the top
constexpr float kSnowSettleSeconds = 60.0f;  // time to reach that depth
constexpr qint64 kSnowClockWrapMs = 6LL * 60 * 60 * 1000;  // keeps float precision

} // namespace

bool SpectrumWidget::snowEnabledSetting()
{
    return AppSettings::instance()
        .value("ChristmasSnowEnabled", "True").toString() == "True";
}

void SpectrumWidget::setSnowEnabled(bool on)
{
    if (!m_snowTimer) {
        m_snowTimer = new QTimer(this);
        m_snowTimer->setInterval(kSnowFrameMs);
        connect(m_snowTimer, &QTimer::timeout, this, [this]() {
            if (!isVisible() || window()->isMinimized()) {
                return;
            }
            // A running FFT already presents often enough to carry the snow.
            if (m_fftFps >= 20 && deferPresentToFft()) {
                return;
            }
            coalescedUpdate();
        });
    }
    if (on == m_snowTimer->isActive()) {
        return;
    }
    if (on) {
        m_snowClock.restart();
        m_snowTimer->start();
    } else {
        m_snowTimer->stop();
    }
    update();
}

#ifdef AETHER_GPU_SPECTRUM
void SpectrumWidget::releaseSnowGpu()
{
    delete m_snowPipeline;
    m_snowPipeline = nullptr;
    delete m_snowSrb;
    m_snowSrb = nullptr;
    delete m_snowUbo;
    m_snowUbo = nullptr;
    delete m_snowCardTex;
    m_snowCardTex = nullptr;
    m_snowCardPlot = {};
    m_snowCardDpr = 0.0f;
    m_snowCardSize = {};
    m_snowColTexW = 0;
    m_snowInitAttempted = false;
    m_snowFrameReady = false;
}

bool SpectrumWidget::initSnowGpu()
{
    if (m_snowPipeline) {
        return true;
    }
    if (m_snowInitAttempted || !m_fftColTex || !m_fftColSampler) {
        return false;
    }
    m_snowInitAttempted = true;

    const auto shader = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly)
            ? QShader::fromSerialized(file.readAll()) : QShader();
    };
    const QShader vs = shader(":/shaders/resources/shaders/overlay.vert.qsb");
    const QShader fs = shader(":/shaders/resources/shaders/snow.frag.qsb");
    if (!vs.isValid() || !fs.isValid()) {
        qWarning() << "SpectrumWidget: snow shader load failed";
        return false;
    }

    QRhi* r = rhi();
    std::unique_ptr<QRhiBuffer> ubo(r->newBuffer(
        QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 12 * sizeof(float)));
    if (!ubo->create()) {
        return false;
    }
    std::unique_ptr<QRhiTexture> card(r->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    if (!card->create()) {
        return false;
    }
    std::unique_ptr<QRhiShaderResourceBindings> srb(r->newShaderResourceBindings());
    srb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::FragmentStage, ubo.get()),
        QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::FragmentStage, m_fftColTex, m_fftColSampler),
        QRhiShaderResourceBinding::sampledTexture(
            2, QRhiShaderResourceBinding::FragmentStage, card.get(), m_fftColSampler),
    });
    if (!srb->create()) {
        return false;
    }

    // Same quad and premultiplied blend as the overlay pipeline.
    QRhiVertexInputLayout layout;
    layout.setBindings({{4 * sizeof(float)}});
    layout.setAttributes({
        {0, 0, QRhiVertexInputAttribute::Float2, 0},
        {0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)},
    });
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;

    std::unique_ptr<QRhiGraphicsPipeline> pipeline(r->newGraphicsPipeline());
    pipeline->setShaderStages({
        {QRhiShaderStage::Vertex, vs},
        {QRhiShaderStage::Fragment, fs},
    });
    pipeline->setVertexInputLayout(layout);
    pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
    pipeline->setShaderResourceBindings(srb.get());
    pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    pipeline->setTargetBlends({blend});
    if (!pipeline->create()) {
        qWarning() << "SpectrumWidget: snow pipeline creation failed";
        return false;
    }
    m_snowUbo = ubo.release();
    m_snowCardTex = card.release();
    m_snowSrb = srb.release();
    m_snowPipeline = pipeline.release();
    m_snowColTexW = m_fftColTexW;
    return true;
}

void SpectrumWidget::prepareSnowGpu(QRhiResourceUpdateBatch* batch,
                                    const QSize& plotSize, float dpr, bool hasTrace)
{
    m_snowFrameReady = false;
    if (!m_snowTimer || !m_snowTimer->isActive() || plotSize.isEmpty()
        || !initSnowGpu()) {
        return;
    }
    // The column texture is recreated in place when the pan width changes.
    if (m_snowColTexW != m_fftColTexW) {
        if (!m_snowSrb->create()) {
            return;
        }
        m_snowColTexW = m_fftColTexW;
    }
    // The greeting is drawn once per plot size, not per frame.
    if (m_snowCardPlot != plotSize || m_snowCardDpr != dpr) {
        m_snowCardPlot = plotSize;
        m_snowCardDpr = dpr;
        m_snowCardSize = {};
        const QImage card = renderChristmasGreeting(plotSize, dpr);
        if (!card.isNull()) {
            m_snowCardTex->setPixelSize(card.size());
            if (!m_snowCardTex->create() || !m_snowSrb->create()) {
                releaseSnowGpu();
                m_snowInitAttempted = true;  // do not retry every frame
                return;
            }
            batch->uploadTexture(m_snowCardTex, card);
            m_snowCardSize = QSizeF(card.size()) / dpr;
        }
    }
    const qint64 ms = m_snowClock.elapsed();
    const float settled = std::min(1.0f, ms / 1000.0f / kSnowSettleSeconds);
    const float ubo[12] = {
        static_cast<float>(plotSize.width()),
        static_cast<float>(plotSize.height()),
        static_cast<float>(ms % kSnowClockWrapMs) / 1000.0f,
        dpr,
        static_cast<float>(std::max(1, m_fftColTexW)),
        hasTrace ? 1.0f : 0.0f,
        kSnowMaxDepthPx * settled,
        settled,
        static_cast<float>((plotSize.width() - m_snowCardSize.width()) / 2),
        static_cast<float>(std::max(0.0,
            plotSize.height() * kGreetingCentre - m_snowCardSize.height() / 2)),
        static_cast<float>(std::max(0.0, m_snowCardSize.width())),
        static_cast<float>(std::max(0.0, m_snowCardSize.height())),
    };
    batch->updateDynamicBuffer(m_snowUbo, 0, sizeof(ubo), ubo);
    m_snowFrameReady = true;
}

void SpectrumWidget::drawSnowGpu(QRhiCommandBuffer* cb, const QRhiViewport& viewport)
{
    if (!m_snowFrameReady || !m_ovVbo) {
        return;
    }
    cb->setGraphicsPipeline(m_snowPipeline);
    cb->setShaderResources(m_snowSrb);
    cb->setViewport(viewport);
    const QRhiCommandBuffer::VertexInput vbuf(m_ovVbo, 0);
    cb->setVertexInput(0, 1, &vbuf);
    cb->draw(4);
}
#endif

} // namespace AetherSDR

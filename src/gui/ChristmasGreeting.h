#pragma once

#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QString>
#include <QtMath>
#include <algorithm>
#include <vector>

namespace AetherSDR {

// Christmas edition greeting, as data for snow.frag rather than as a picture:
//   R = letter coverage, G = 1 on the second line,
//   B = snow field: 1 where snow first lands on a letter, falling to 0 at the
//       full depth above it. The shader raises the snow by lowering a threshold.
inline QImage renderChristmasGreeting(const QSize& plotSize, qreal dpr)
{
    const qreal headPx = std::min({plotSize.width() * 0.085, plotSize.height() * 0.20, 72.0});
    if (headPx < 12.0) {
        return {};
    }
    const QString head = QStringLiteral("Happy Holidays!");
    const QString sub = QStringLiteral("from the AetherSDR team");

    QFont headFont(QStringLiteral("Georgia"));
    headFont.setBold(true);
    headFont.setPixelSize(qRound(headPx));
    QFont subFont = headFont;
    subFont.setPixelSize(std::max(9, qRound(headPx * 0.55)));
    const QFontMetricsF headMetrics(headFont);
    const QFontMetricsF subMetrics(subFont);

    const qreal pad = headPx * 0.25;  // room for the snow
    const qreal width = std::max(headMetrics.horizontalAdvance(head),
                                 subMetrics.horizontalAdvance(sub)) + 2 * pad;
    const qreal headBottom = pad + headMetrics.height();
    const qreal height = headBottom + subMetrics.height() + pad;
    const int w = qCeil(width * dpr);
    const int h = qCeil(height * dpr);

    QImage letters(w, h, QImage::Format_ARGB32_Premultiplied);
    letters.setDevicePixelRatio(dpr);
    letters.fill(Qt::transparent);
    {
        QPainter p(&letters);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setPen(Qt::white);
        p.setFont(headFont);
        p.drawText(QPointF((width - headMetrics.horizontalAdvance(head)) / 2,
                           pad + headMetrics.ascent()), head);
        p.setFont(subFont);
        p.drawText(QPointF((width - subMetrics.horizontalAdvance(sub)) / 2,
                           headBottom + subMetrics.ascent()), sub);
    }

    const auto covered = [&](int x, int y) {
        return y >= 0 && y < h
            && qAlpha(reinterpret_cast<const QRgb*>(letters.constScanLine(y))[x]) >= 128;
    };
    const int splitY = qRound(headBottom * dpr);
    // Snow lies only on the tops of letters: the first edge met from above in
    // each line, and not on feet or tails, which would bury the colours.
    const int headLimit = qRound((pad + headMetrics.ascent() - 0.3 * headPx) * dpr);
    const int subLimit = qRound(
        (headBottom + subMetrics.ascent() - 0.3 * 0.55 * headPx) * dpr);
    std::vector<float> field(static_cast<size_t>(w) * h, 0.0f);
    for (int x = 0; x < w; ++x) {
        bool headDone = false;
        bool subDone = false;
        for (int y = 1; y < h; ++y) {
            if (!covered(x, y) || covered(x, y - 1)) {
                continue;
            }
            bool& done = y < splitY ? headDone : subDone;
            if (done || y > (y < splitY ? headLimit : subLimit)) {
                continue;
            }
            done = true;
            // (x, y) is an upward-facing edge: pile snow above it, and let it
            // lap a little way down over the letter.
            const qreal linePx = (y < splitY ? headPx : headPx * 0.55) * dpr;
            const int depth = std::max(2, qRound(linePx * 0.11));
            const int lap = std::max(1, qRound(linePx * 0.04));
            for (int k = 1; k <= depth && y - k >= 0 && !covered(x, y - k); ++k) {
                float& f = field[static_cast<size_t>(y - k) * w + x];
                f = std::max(f, 1.0f - static_cast<float>(k) / (depth + 1));
            }
            for (int k = 0; k < lap && covered(x, y + k); ++k) {
                field[static_cast<size_t>(y + k) * w + x] = 1.0f;
            }
        }
    }

    QImage out(w, h, QImage::Format_RGBA8888);
    const int blur = std::max(1, qRound(headPx * dpr * 0.025));  // rounds the ends
    for (int y = 0; y < h; ++y) {
        const QRgb* src = reinterpret_cast<const QRgb*>(letters.constScanLine(y));
        uchar* dst = out.scanLine(y);
        for (int x = 0; x < w; ++x) {
            float sum = 0.0f;
            for (int dx = -blur; dx <= blur; ++dx) {
                sum += field[static_cast<size_t>(y) * w + std::clamp(x + dx, 0, w - 1)];
            }
            dst[4 * x] = static_cast<uchar>(qAlpha(src[x]));
            dst[4 * x + 1] = y < splitY ? 0 : 255;
            dst[4 * x + 2] = static_cast<uchar>(qRound(255.0f * sum / (2 * blur + 1)));
            dst[4 * x + 3] = 255;
        }
    }
    return out;
}

} // namespace AetherSDR

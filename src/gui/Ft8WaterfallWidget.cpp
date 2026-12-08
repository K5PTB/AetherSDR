#include "Ft8WaterfallWidget.h"

#include "core/ThemeManager.h"

#include <QDateTime>
#include <QFontDatabase>
#include <QHelpEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QTimeZone>
#include <QToolTip>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace AetherSDR {

namespace {

constexpr qint64 kSlotMs = 15000;
constexpr int kAxisH = 18;
// An FT8 signal: tones from 0.5 s to 13.1 s into the slot, 50 Hz wide.
constexpr qint64 kSignalEndMs = 13100;
constexpr int kSignalHz = 50;

QColor token(const char* name)
{
    return ThemeManager::instance().color(QString::fromLatin1(name));
}

} // namespace

Ft8WaterfallWidget::Ft8WaterfallWidget(QWidget* parent)
    : QWidget(parent)
    , m_image(kColumns, kRows, QImage::Format_RGB32)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(320, 160);
    rebuildLut();
    m_image.fill(m_lut[0]);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        rebuildLut();
        update();
    });
}

void Ft8WaterfallWidget::rebuildLut()
{
    ThemeGradient g = ThemeManager::instance().gradient(this, QStringLiteral("color.waterfall.colormap.glacier"));
    if (g.stops.size() < 2)
        g.stops = {{0.0, QColor(0x05, 0x18, 0x3c)}, {0.55, QColor(0x3c, 0xa0, 0xff)}, {1.0, Qt::white}};
    std::sort(g.stops.begin(), g.stops.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    for (int i = 0; i < 256; ++i) {
        const qreal x = i / 255.0;
        int s = 0;
        while (s + 2 < g.stops.size() && x > g.stops[s + 1].at) ++s;
        const auto& a = g.stops[s];
        const auto& b = g.stops[s + 1];
        const qreal f = b.at > a.at ? std::clamp((x - a.at) / (b.at - a.at), 0.0, 1.0) : 0.0;
        m_lut[size_t(i)] = qRgb(int(a.color.red() + f * (b.color.red() - a.color.red())),
                                int(a.color.green() + f * (b.color.green() - a.color.green())),
                                int(a.color.blue() + f * (b.color.blue() - a.color.blue())));
    }
}

void Ft8WaterfallWidget::clear()
{
    m_image.fill(m_lut[0]);
    m_labels.clear();
    m_newestMs = 0;
    m_haveFloor = false;
    update();
}

void Ft8WaterfallWidget::addLine(qint64 utcMs, const QVector<float>& db, double binHz)
{
    if (m_newestMs != 0) {
        if (utcMs < m_newestMs - kSlotMs) {
            clear();   // the clock went backwards: start over
        } else {
            // Audio stopped for a while (a gap, a slice change): blank rows keep
            // row time and wall time in step, so the slot lines stay true.
            const qint64 missing = (utcMs - m_newestMs) / kRowMs - 1;
            if (missing >= kRows) m_image.fill(m_lut[0]);   // the whole view is gap
            else
                for (qint64 i = 0; i < missing; ++i) pushRow(nullptr, binHz);
        }
    }
    pushRow(&db, binHz);
    m_newestMs = utcMs;
    update();
}

void Ft8WaterfallWidget::pushRow(const QVector<float>* db, double binHz)
{
    const qsizetype bpl = m_image.bytesPerLine();
    std::memmove(m_image.scanLine(1), m_image.scanLine(0), size_t(bpl) * (kRows - 1));
    auto* row = reinterpret_cast<QRgb*>(m_image.scanLine(0));
    if (!db || db->isEmpty() || binHz <= 0) {
        std::fill(row, row + kColumns, m_lut[0]);
        return;
    }
    std::vector<float> v(kColumns);
    const double colHz = double(kHighHz - kLowHz) / kColumns;
    for (int c = 0; c < kColumns; ++c) {
        const int bin = std::clamp(int(std::lround((kLowHz + (c + 0.5) * colHz) / binHz)), 0, int(db->size()) - 1);
        v[size_t(c)] = (*db)[bin];
    }
    // Noise floor: the line's 25th percentile, smoothed, so a band full of
    // signals does not drag the floor up and a quiet one does not wash out.
    std::vector<float> sorted = v;
    std::nth_element(sorted.begin(), sorted.begin() + kColumns / 4, sorted.end());
    const double p25 = sorted[size_t(kColumns / 4)];
    m_floorDb = m_haveFloor ? 0.95 * m_floorDb + 0.05 * p25 : p25;
    m_haveFloor = true;
    for (int c = 0; c < kColumns; ++c) {
        const double x = (v[size_t(c)] - m_floorDb + 3.0) / 30.0;   // floor - 3 dB .. floor + 27 dB
        row[c] = m_lut[size_t(std::clamp(int(x * 255.0), 0, 255))];
    }
}

void Ft8WaterfallWidget::addLabel(qint64 slotStartMs, int hz, int snr, const QString& call, LabelKind kind)
{
    if (call.isEmpty()) return;
    for (Label& l : m_labels) {
        if (l.slotStartMs == slotStartMs && l.call == call) {
            if (kind != LabelKind::Other) l.kind = kind;
            return;
        }
    }
    m_labels.push_back({slotStartMs, hz, snr, call, kind});
    const qint64 oldest = m_newestMs - qint64(kRows) * kRowMs - kSlotMs;
    while (!m_labels.empty() && m_labels.front().slotStartMs < oldest) m_labels.pop_front();
    update();
}

QRect Ft8WaterfallWidget::plotRect() const
{
    return rect().adjusted(0, kAxisH, 0, 0);
}

double Ft8WaterfallWidget::xForHz(double hz) const
{
    const QRect p = plotRect();
    return p.left() + (hz - kLowHz) / double(kHighHz - kLowHz) * p.width();
}

double Ft8WaterfallWidget::yForMs(qint64 utcMs) const
{
    const QRect p = plotRect();
    return p.top() + double(m_newestMs - utcMs) / double(kRowMs) * (double(p.height()) / kRows);
}

void Ft8WaterfallWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    update();
}

void Ft8WaterfallWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    const QRect plot = plotRect();
    const QColor ink = token("color.canon.inkSoft");
    const QColor muted = token("color.canon.muted");
    const QColor line = token("color.canon.lineHi");

    // Frequency axis.
    p.fillRect(QRect(0, 0, width(), kAxisH), token("color.canon.raised"));
    QFont small = font();
    small.setPixelSize(10);
    p.setFont(small);
    for (int hz = 500; hz < kHighHz; hz += 500) {
        const int x = int(std::lround(xForHz(hz)));
        p.setPen(muted);
        p.drawLine(x, kAxisH - 4, x, kAxisH - 1);
        p.setPen(ink);
        p.drawText(QRect(x - 30, 0, 60, kAxisH - 4), Qt::AlignCenter, QString::number(hz));
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(plot, m_image);
    if (m_newestMs == 0) {
        p.setPen(muted);
        p.drawText(plot, Qt::AlignCenter, tr("No audio yet. Press Start."));
        return;
    }

    // Slot boundaries: a dashed line, the slot's start time just above it.
    p.setClipRect(plot);
    QPen dash(line, 1, Qt::DashLine);
    for (qint64 t = (m_newestMs / kSlotMs) * kSlotMs; t > m_newestMs - qint64(kRows) * kRowMs; t -= kSlotMs) {
        const int y = int(std::lround(yForMs(t)));
        p.setPen(dash);
        p.drawLine(plot.left(), y, plot.right(), y);
        const QString hhmmss = QDateTime::fromMSecsSinceEpoch(t, QTimeZone::UTC).toString(QStringLiteral("hh:mm:ss"));
        p.setPen(ink);
        p.drawText(QRect(plot.right() - 70, y - 15, 64, 14), Qt::AlignRight | Qt::AlignVCenter, hhmmss);
    }

    // Callsigns on their signals. Each slot's labels stack in rows down its
    // traces, from the newest edge (13.1 s) towards the start (0.5 s): the
    // most important first, each in the first row where it fits centred on
    // its signal or slid to either side (still over its own trace).
    QFont callFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    callFont.setPixelSize(11);
    callFont.setBold(true);
    p.setFont(callFont);
    const QFontMetrics fm(callFont);
    const int rowH = fm.height() + 1;
    const QColor back = [] { QColor c = token("color.canon.ground"); c.setAlpha(190); return c; }();
    const auto colorFor = [](LabelKind k) {
        return k == LabelKind::ToMe ? token("color.accent.danger")
               : k == LabelKind::Cq ? token("color.accent.success")
                                    : token("color.canon.cyan");
    };

    std::map<qint64, std::vector<const Label*>> bySlot;
    for (const Label& l : m_labels) bySlot[l.slotStartMs].push_back(&l);
    for (auto& [start, slot] : bySlot) {
        const double yTop = yForMs(start + kSignalEndMs);
        const double yBottom = yForMs(start + 500);
        if (yTop > plot.bottom() || yBottom < plot.top()) continue;
        const int rows = std::max(1, int((yBottom - yTop) / rowH));
        std::sort(slot.begin(), slot.end(), [](const Label* a, const Label* b) {
            if (a->kind != b->kind)   // ToMe, then Cq, then Other
                return (a->kind == LabelKind::ToMe) || (a->kind == LabelKind::Cq && b->kind == LabelKind::Other);
            return a->snr > b->snr;
        });
        std::vector<std::vector<std::pair<int, int>>> taken(static_cast<size_t>(rows));   // x ranges per row
        for (const Label* l : slot) {
            const int w = fm.horizontalAdvance(l->call) + 6;
            const int x0 = int(std::lround(xForHz(l->hz)));
            const int x1 = int(std::lround(xForHz(l->hz + kSignalHz)));
            const int centred = (x0 + x1) / 2 - w / 2;
            const int candidates[] = {centred, x0 - w + (x1 - x0) / 2 + 2, x1 - (x1 - x0) / 2 - 2};
            int row = -1, x = 0;
            for (int r = 0; r < rows && row < 0; ++r) {
                for (int c : candidates) {
                    const bool clear = std::none_of(taken[size_t(r)].begin(), taken[size_t(r)].end(),
                        [&](const auto& t) { return c < t.second + 2 && t.first < c + w + 2; });
                    if (clear) { row = r; x = c; break; }
                }
            }
            if (row < 0) {
                // No room: a tick at the top of its trace; the hover still names it.
                p.fillRect(QRect(x0, int(std::lround(yTop)) + 1, std::max(2, x1 - x0), 3), colorFor(l->kind));
                continue;
            }
            taken[size_t(row)].push_back({x, x + w});
            const QRect box(x, int(std::lround(yTop)) + 1 + row * rowH, w, fm.height());
            p.fillRect(box, back);
            p.setPen(colorFor(l->kind));
            p.drawText(box, Qt::AlignCenter, l->call);
        }
    }
}

bool Ft8WaterfallWidget::event(QEvent* event)
{
    if (event->type() != QEvent::ToolTip || m_newestMs == 0) return QWidget::event(event);
    // Every call decoded on the signal under the pointer, labelled or not.
    const auto* help = static_cast<QHelpEvent*>(event);
    const QRect plot = plotRect();
    if (!plot.contains(help->pos())) {
        QToolTip::hideText();
        return true;
    }
    const double hz = kLowHz + double(help->pos().x() - plot.left()) / plot.width() * (kHighHz - kLowHz);
    const qint64 t = m_newestMs - qint64((help->pos().y() - plot.top()) * (double(kRows) / plot.height()) * kRowMs);
    const qint64 slotStart = t - ((t % kSlotMs) + kSlotMs) % kSlotMs;
    QStringList lines;
    for (const Label& l : m_labels)
        if (l.slotStartMs == slotStart && hz >= l.hz - 4 && hz <= l.hz + kSignalHz + 4)
            lines << QStringLiteral("%1  %2 dB  %3 Hz").arg(l.call).arg(l.snr).arg(l.hz);
    if (lines.isEmpty()) QToolTip::hideText();
    else QToolTip::showText(help->globalPos(), lines.join(QLatin1Char('\n')), this);
    return true;
}

} // namespace AetherSDR

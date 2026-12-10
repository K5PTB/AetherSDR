#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 window's audio waterfall.
// The configured range (default 100-3100 Hz) across, time running down (newest at the top), a dashed line and
// the UTC time at each 15 s slot boundary, and each decoded sender's callsign
// drawn on its signal once jt9 has decoded it. A busy slot has more calls than
// fit side by side, so labels stack in rows down the slot's traces (calls to
// me first, then CQs, then the strongest); a signal left without room gets a
// tick, and hovering over any signal lists the calls on it. A bracket at the
// top of the plot marks the Rx audio offset, and a plain left click sets it
// (WSJT-X's plotter: a click sets the Rx offset).

#include "models/Ft8Mode.h"
#include "models/Ft8PocConfig.h"

#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>
#include <QWidget>

#include <array>
#include <deque>

namespace AetherSDR {

class Ft8WaterfallWidget : public QWidget {
    Q_OBJECT
public:
    explicit Ft8WaterfallWidget(QWidget* parent = nullptr);

    enum class LabelKind { Other, Cq, ToMe };

    // One spectrum line from Ft8Jt9PocModel::spectrumLine (bins at binHz).
    void addLine(qint64 utcMs, const QVector<float>& db, double binHz);
    // A decoded sender, drawn on its signal: the slot it was sent in and its
    // audio offset (the lowest tone; an FT8 signal is 50 Hz wide). `kind` only
    // decides which labels the filter keeps and their order; the label is drawn
    // in `color` (the highlight classifier's), or in the plain colour if invalid.
    void addLabel(qint64 slotStartMs, int hz, int snr, const QString& call, LabelKind kind,
                  const QColor& color = QColor());
    void clear();
    void clearLabels();   // the callsign labels only, the image stays
    // Range, time span, palette, levels and label options. A change of range
    // or span clears the image (the labels stay). A palette recolours the whole
    // history at once (the image holds colormap indices); a levels change
    // applies to new rows only, as in WSJT-X.
    void setConfig(const Ft8PocConfig::Waterfall& config);

    // FT8 (15 s slots, a 50 Hz signal) or FT4 (7.5 s slots, 83 Hz): the slot lines, the labels'
    // band in the slot and the Rx bracket's width follow it. A new mode drops the labels.
    void setMode(Ft8Mode mode);
    Ft8Mode mode() const { return m_mode; }

    // The Rx offset marker: a bracket one signal wide (50 Hz FT8, 83 Hz FT4) from `hz`.
    void setRxOffset(int hz);
    int rxOffset() const { return m_rxHz; }
    // When off, a click does nothing (WSJT-X's "Disable clicks on waterfall");
    // Alt+click still sets the offset, as in WSJT-X.
    void setClicksEnabled(bool enabled);

    QSize sizeHint() const override { return {620, 320}; }

signals:
    // A plain left click on the plot: the audio offset under the pointer, rounded
    // to a whole Hz and kept inside the range.
    // TODO(transmit): WSJT-X's shift-click and right-click set the Tx offset and
    // Ctrl-click both (plotter.cpp mouseReleaseEvent). There is no transmit yet,
    // so those clicks do nothing.
    void rxOffsetClicked(int hz);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QRect plotRect() const;
    double xForHz(double hz) const;
    double yForMs(qint64 utcMs) const;
    void pushRow(const QVector<float>* db, double binHz);
    void rebuildLut();

    bool labelShown(LabelKind kind) const;

    static constexpr double kColumnHz = 3.125;
    static constexpr qint64 kRowMs = 160;

    Ft8PocConfig::Waterfall m_cfg;
    int m_lowHz = 100;
    int m_highHz = 3100;
    int m_rxHz = 1500;
    bool m_clicksEnabled = true;
    Ft8Mode m_mode = Ft8Mode::Ft8;
    int m_columns = 960;                      // kColumnHz each
    int m_rows = 750;                         // kRowMs each: 120 s, eight slots
    double m_floorAlpha = 0.05;               // per row

    QImage m_image;                           // Indexed8 colormap indices, row 0 = newest
    qint64 m_newestMs = 0;                    // time of row 0
    double m_floorDb = -100.0;                // running noise floor
    bool m_haveFloor = false;
    std::array<QRgb, 256> m_lut{};

    struct Label {
        qint64 slotStartMs;
        int hz;
        int snr;
        QString call;
        LabelKind kind;
        QColor color;
    };
    std::deque<Label> m_labels;
};

} // namespace AetherSDR

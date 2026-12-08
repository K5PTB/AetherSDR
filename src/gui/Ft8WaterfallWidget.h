#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 window's audio waterfall.
// 100-3100 Hz across, time running down (newest at the top), a dashed line and
// the UTC time at each 15 s slot boundary, and each decoded sender's callsign
// drawn on its signal once jt9 has decoded it. A busy slot has more calls than
// fit side by side, so labels stack in rows down the slot's traces (calls to
// me first, then CQs, then the strongest); a signal left without room gets a
// tick, and hovering over any signal lists the calls on it.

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
    // audio offset (the lowest tone; an FT8 signal is 50 Hz wide).
    void addLabel(qint64 slotStartMs, int hz, int snr, const QString& call, LabelKind kind);
    void clear();

    QSize sizeHint() const override { return {620, 320}; }

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    QRect plotRect() const;
    double xForHz(double hz) const;
    double yForMs(qint64 utcMs) const;
    void pushRow(const QVector<float>* db, double binHz);
    void rebuildLut();

    static constexpr int kLowHz = 100;
    static constexpr int kHighHz = 3100;
    static constexpr int kColumns = 960;      // 3.125 Hz each
    static constexpr int kRows = 750;         // 0.16 s each: 120 s, eight slots
    static constexpr qint64 kRowMs = 160;

    QImage m_image;                           // row 0 = newest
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
    };
    std::deque<Label> m_labels;
};

} // namespace AetherSDR

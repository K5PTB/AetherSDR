#include "gui/Ft8WaterfallWidget.h"

#include "core/ThemeManager.h"
#include "models/Ft8Mode.h"
#include "models/Ft8ToolConfig.h"

#include <QApplication>
#include <QImage>
#include <QSignalSpy>
#include <QTest>

#include <cstdlib>

// The FT8 waterfall's offset clicks (CPlotter::mouseReleaseEvent): a plain left click emits the Rx
// audio offset under the pointer; Shift-click or a right click the Tx offset only; Ctrl-click both;
// a disabled waterfall ignores them (Alt+click still works).

using AetherSDR::Ft8WaterfallWidget;

class Ft8WaterfallClickTest : public QObject {
    Q_OBJECT
private slots:
    void init()
    {
        m_w = std::make_unique<Ft8WaterfallWidget>();
        m_w->resize(1000, 400);   // plot: x 0..999 over 100..3100 Hz (default range)
        m_w->show();
        m_spy = std::make_unique<QSignalSpy>(m_w.get(), &Ft8WaterfallWidget::rxOffsetClicked);
    }

    void plainClickEmitsHz()
    {
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count(), 1);
        // 100 + 500/1000 * 3000 = 1600
        QCOMPARE(m_spy->at(0).at(0).toInt(), 1600);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(0, 200));
        QCOMPARE(m_spy->at(1).at(0).toInt(), 100);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(999, 200));
        QCOMPARE(m_spy->at(2).at(0).toInt(), 3097);   // 100 + 999 * 3 = 3097
    }

    // In the app the waterfall sits in a frameless window that takes ignored presses (to drag),
    // and Qt sends the release to whoever took the press: the waterfall must accept the press
    // itself or it never sees the release. QTest::mouseClick sends the
    // release straight to the widget, so check the press's acceptance directly.
    void pressInsidePlotIsAccepted()
    {
        const QPointF at(500, 200);
        QMouseEvent press(QEvent::MouseButtonPress, at, m_w->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier);
        press.ignore();
        QApplication::sendEvent(m_w.get(), &press);
        QVERIFY2(press.isAccepted(), "a left press in the plot must be accepted so the release comes back");
        const QPointF axis(500, 5);
        QMouseEvent axisPress(QEvent::MouseButtonPress, axis, m_w->mapToGlobal(axis), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
        axisPress.ignore();
        QApplication::sendEvent(m_w.get(), &axisPress);
        QVERIFY2(axisPress.isAccepted(), "a press on the scale strip is a click, as on the plot");
        QMouseEvent middle(QEvent::MouseButtonPress, at, m_w->mapToGlobal(at), Qt::MiddleButton, Qt::MiddleButton,
                           Qt::NoModifier);
        middle.ignore();
        QApplication::sendEvent(m_w.get(), &middle);
        QVERIFY2(!middle.isAccepted(), "other buttons are left to the window");
    }

    // A label no rule matched is drawn in the decode tables' text color, not cyan: cyan read as the New Call
    // color for a station already worked, white in Band activity.
    void unmatchedLabelUsesTheTableTextColor()
    {
        const QColor ink = AetherSDR::ThemeManager::instance().color(QStringLiteral("color.canon.ink"));
        QVERIFY(ink.isValid());
        QCOMPARE(AetherSDR::Ft8WaterfallWidget::labelColor(QColor()), ink);
        QVERIFY(AetherSDR::Ft8WaterfallWidget::labelColor(QColor())
                != AetherSDR::ThemeManager::instance().color(QStringLiteral("color.canon.cyan")));
        // A rule's color still wins (made readable on the label's box).
        QVERIFY(AetherSDR::Ft8WaterfallWidget::labelColor(QColor(QStringLiteral("#66ff66"))) != ink);
    }

    // The scale strip carries the Rx bracket, so a click there sets the offset like the plot does.
    void axisClickActsLikeThePlot()
    {
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(500, 5));   // the scale strip
        QCOMPARE(m_spy->count(), 1);
        QCOMPARE(m_spy->at(0).at(0).toInt(), 1600);
        QTest::mouseClick(m_w.get(), Qt::MiddleButton, Qt::NoModifier, QPoint(500, 200));
        QTest::mouseClick(m_w.get(), Qt::RightButton, Qt::NoModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count(), 1);   // the other buttons do nothing
    }

    // The bracket is drawn on the scale strip (rows 0..21) in the theme's success accent, and nowhere on the image.
    void bracketIsDrawnOnTheScaleStrip()
    {
        const QColor green = AetherSDR::ThemeManager::instance().color(QStringLiteral("color.accent.success"));
        m_w->setRxOffset(1000);
        const QImage shot = m_w->grab().toImage();
        const auto count = [&](const QColor& c, int y0, int y1) {
            int n = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = 0; x < shot.width(); ++x) {
                    const QColor px = shot.pixelColor(x, y);
                    if (std::abs(px.red() - c.red()) < 6 && std::abs(px.green() - c.green()) < 6
                        && std::abs(px.blue() - c.blue()) < 6) ++n;
                }
            return n;
        };
        constexpr int kStrip = 22;
        QVERIFY2(count(green, 0, kStrip) > 20, "the Rx bracket is green on the scale strip");
        QCOMPARE(count(green, kStrip, kStrip + 40), 0);
        QVERIFY(count(green, 0, kStrip / 2) > 0);
    }

    void disabledIgnoresPlainClick()
    {
        m_w->setClicksEnabled(false);
        QCOMPARE(m_w->cursor().shape(), Qt::ArrowCursor);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count(), 0);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::AltModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count(), 1);
        m_w->setClicksEnabled(true);
        QCOMPARE(m_w->cursor().shape(), Qt::PointingHandCursor);
    }

    // A green line between slots, as WSJT-X's period boundary row (plotter.cpp:198), and each
    // slot's band just above its time.
    void slotBoundaryIsGreenWithItsBand()
    {
        const QColor green = AetherSDR::ThemeManager::instance().color(QStringLiteral("color.accent.success"));
        m_w->setMode(AetherSDR::Ft8Mode::Ft8);
        const QVector<float> line(400, -120.0f);
        const qint64 boundary = 1765400000000LL - 1765400000000LL % 15000 + 15000;   // a slot start
        m_w->setBand(QStringLiteral("20m"));
        for (qint64 t = boundary - 15000 + 100; t < boundary; t += 160) m_w->addLine(t, line, 6.25);
        m_w->setBand(QStringLiteral("40m"));   // the next slot starts on 40m
        for (qint64 t = boundary; t < boundary + 3000; t += 160) m_w->addLine(t, line, 6.25);
        QCOMPARE(m_w->slotBand(boundary - 15000), QStringLiteral("20m"));
        QCOMPARE(m_w->slotBand(boundary), QStringLiteral("40m"));
        const QImage img = m_w->grab().toImage();
        bool found = false;
        for (int y = 30; y < img.height() && !found; ++y) found = img.pixelColor(10, y) == green;
        QVERIFY2(found, "a slot boundary row is drawn in the green token");
    }

    // The waterfall pauses while we transmit (what comes back is our own signal), as WSJT-X's does
    // when no audio reaches it. The transmitted time is left out of the time scale: a transmit slot's lines come
    // close together (only its received seconds), receive slots keep their 15 s, and the rows are not blank-filled.
    void pausesWhileTransmitting()
    {
        m_w->setMode(AetherSDR::Ft8Mode::Ft8);
        const QVector<float> line(400, -120.0f);
        const qint64 a = 1765400000000LL - 1765400000000LL % 15000;   // slot A: received
        const qint64 b = a + 15000, c = b + 15000, d = c + 15000;     // B: we transmit 0.5-13.1 s; C, D: received
        for (qint64 t = a; t < b + 500; t += 160) m_w->addLine(t, line, 6.25);
        qint64 t = b + 500;
        for (; t < b + 13100; t += 160) m_w->pauseForTransmit();      // the window leaves these lines out
        for (; t < d + 1000; t += 160) m_w->addLine(t, line, 6.25);
        const qint64 aToB = m_w->shownMs(a) - m_w->shownMs(b);
        const qint64 bToC = m_w->shownMs(b) - m_w->shownMs(c);
        const qint64 cToD = m_w->shownMs(c) - m_w->shownMs(d);
        qDebug() << "slot spacing (ms of time scale): A-B" << aToB << "B-C" << bToC << "C-D" << cToD;
        QVERIFY2(std::abs(aToB - 15000) <= 160 && std::abs(cToD - 15000) <= 160, "receive slots keep their 15 s");
        QVERIFY2(bToC >= 2000 && bToC <= 3000, "the transmit slot shows only its received seconds (about 2.4 s)");
        // A time inside the pause is drawn at its edge, and the time scale reads back to the same times.
        QVERIFY(std::abs(m_w->shownMs(b + 6000) - m_w->shownMs(b + 13000)) <= 160);
        QCOMPARE(m_w->shownMs(a + 3000) - m_w->shownMs(a + 6000), qint64(3000));
        // ...and back: every received time reads back to itself (the hover and the label pruning use it).
        for (qint64 at : {a + 1000, b + 200, b + 13500, c + 7000, d + 500})
            QCOMPARE(m_w->msForShown(m_w->shownMs(at)), at);
    }

private:
    std::unique_ptr<Ft8WaterfallWidget> m_w;
    std::unique_ptr<QSignalSpy> m_spy;
};

QTEST_MAIN(Ft8WaterfallClickTest)
#include "ft8_waterfall_click_test.moc"

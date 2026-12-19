#include "gui/Ft8WaterfallWidget.h"

#include "core/ThemeManager.h"
#include "models/Ft8Mode.h"
#include "models/Ft8PocConfig.h"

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
        m_txSpy = std::make_unique<QSignalSpy>(m_w.get(), &Ft8WaterfallWidget::txOffsetClicked);
        m_bothSpy = std::make_unique<QSignalSpy>(m_w.get(), &Ft8WaterfallWidget::rxTxOffsetClicked);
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
    // itself or it never sees the release (Paul: clicks did nothing). QTest::mouseClick sends the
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
        // The right button is a Tx offset click: its press must be accepted for its release to come back.
        QMouseEvent right(QEvent::MouseButtonPress, at, m_w->mapToGlobal(at), Qt::RightButton, Qt::RightButton,
                          Qt::NoModifier);
        right.ignore();
        QApplication::sendEvent(m_w.get(), &right);
        QVERIFY2(right.isAccepted(), "a right press in the plot must be accepted so the release comes back");
        QMouseEvent middle(QEvent::MouseButtonPress, at, m_w->mapToGlobal(at), Qt::MiddleButton, Qt::MiddleButton,
                           Qt::NoModifier);
        middle.ignore();
        QApplication::sendEvent(m_w.get(), &middle);
        QVERIFY2(!middle.isAccepted(), "other buttons are left to the window");
    }

    // A label no rule matched is drawn in the decode tables' text colour, not cyan: cyan read as the New Call
    // colour for a station already worked, white in Band activity (Paul, 2026-12-19).
    void unmatchedLabelUsesTheTableTextColour()
    {
        const QColor ink = AetherSDR::ThemeManager::instance().color(QStringLiteral("color.canon.ink"));
        QVERIFY(ink.isValid());
        QCOMPARE(AetherSDR::Ft8WaterfallWidget::labelColor(QColor()), ink);
        QVERIFY(AetherSDR::Ft8WaterfallWidget::labelColor(QColor())
                != AetherSDR::ThemeManager::instance().color(QStringLiteral("color.canon.cyan")));
        // A rule's colour still wins (made readable on the label's box).
        QVERIFY(AetherSDR::Ft8WaterfallWidget::labelColor(QColor(QStringLiteral("#66ff66"))) != ink);
    }

    // The scale strip carries the Rx/Tx brackets, so a click there sets the offsets like the plot does.
    void axisClickActsLikeThePlot()
    {
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(500, 5));   // the scale strip
        QCOMPARE(m_spy->count(), 1);
        QCOMPARE(m_spy->at(0).at(0).toInt(), 1600);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ShiftModifier, QPoint(250, 5));
        QCOMPARE(m_txSpy->count(), 1);
        QCOMPARE(m_txSpy->at(0).at(0).toInt(), 850);
        QTest::mouseClick(m_w.get(), Qt::RightButton, Qt::NoModifier, QPoint(250, 5));
        QCOMPARE(m_txSpy->count(), 2);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ControlModifier, QPoint(750, 5));
        QCOMPARE(m_bothSpy->count(), 1);
        QCOMPARE(m_bothSpy->at(0).at(0).toInt(), 2350);
        QTest::mouseClick(m_w.get(), Qt::MiddleButton, Qt::NoModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count() + m_txSpy->count() + m_bothSpy->count(), 4);   // the middle button does nothing
    }

    // The brackets are drawn on the scale strip (rows 0..21) and nowhere on the image: green
    // (the theme's success accent) shows in the strip at the Rx offset, red at the Tx offset, and the
    // image's top rows hold neither. Checked by a grab of the widget.
    void bracketsAreDrawnOnTheScaleStrip()
    {
        const QColor green = AetherSDR::ThemeManager::instance().color(QStringLiteral("color.accent.success"));
        const QColor red = AetherSDR::ThemeManager::instance().color(QStringLiteral("color.accent.danger"));
        m_w->setRxOffset(1000);
        m_w->setTxOffset(1000);   // coincident: both must still show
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
        QVERIFY2(count(red, 0, kStrip) > 20, "the Tx bracket is red on the scale strip");
        QCOMPARE(count(green, kStrip, kStrip + 40), 0);
        QCOMPARE(count(red, kStrip, kStrip + 40), 0);
        // Rx rides the upper half and Tx the lower, so a coincident pair does not overdraw.
        QVERIFY(count(green, 0, kStrip / 2) > 0);
        QVERIFY(count(red, kStrip / 2, kStrip) > 0);
    }

    // plotter.cpp:887-916: Shift-click and a right click set Tx only, Ctrl-click sets both (and wins
    // over Shift), a plain click sets Rx only.
    void modifiersPickTheOffset()
    {
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ShiftModifier, QPoint(500, 200));
        QCOMPARE(m_txSpy->count(), 1);
        QCOMPARE(m_txSpy->at(0).at(0).toInt(), 1600);
        QCOMPARE(m_spy->count() + m_bothSpy->count(), 0);

        QTest::mouseClick(m_w.get(), Qt::RightButton, Qt::NoModifier, QPoint(250, 200));
        QCOMPARE(m_txSpy->count(), 2);
        QCOMPARE(m_txSpy->at(1).at(0).toInt(), 850);
        QCOMPARE(m_spy->count() + m_bothSpy->count(), 0);

        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ControlModifier, QPoint(750, 200));
        QCOMPARE(m_bothSpy->count(), 1);
        QCOMPARE(m_bothSpy->at(0).at(0).toInt(), 2350);
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ControlModifier | Qt::ShiftModifier, QPoint(750, 200));
        QCOMPARE(m_bothSpy->count(), 2);
        QCOMPARE(m_txSpy->count(), 2);
        QCOMPARE(m_spy->count(), 0);

        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count(), 1);
        QCOMPARE(m_txSpy->count() + m_bothSpy->count(), 4);
    }

    void txOffsetClicksFollowTheDisableSwitch()
    {
        m_w->setClicksEnabled(false);
        QTest::mouseClick(m_w.get(), Qt::RightButton, Qt::NoModifier, QPoint(500, 200));
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ControlModifier, QPoint(500, 200));
        QCOMPARE(m_txSpy->count() + m_bothSpy->count(), 0);
        QTest::mouseClick(m_w.get(), Qt::RightButton, Qt::AltModifier, QPoint(500, 200));
        QCOMPARE(m_txSpy->count(), 1);
    }

    void txOffsetIsKept()
    {
        QCOMPARE(m_w->txOffset(), 1500);
        m_w->setTxOffset(2000);
        QCOMPARE(m_w->txOffset(), 2000);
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

    // Paul (2026-12-11): a green line between slots, as WSJT-X's period boundary row (plotter.cpp:198), and each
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

    // Paul (2026-12-11): a double-click on a callsign works that decode; the very label under the pointer, so three
    // stacked on one signal are told apart. A Settings option, default off; a mouse double-click only.
    void labelDoubleClickPicksTheLabelUnderThePointer()
    {
        QSignalSpy labels(m_w.get(), &Ft8WaterfallWidget::labelDoubleClicked);
        m_w->resize(1000, 900);   // a slot tall enough for three rows of labels
        m_w->setMode(AetherSDR::Ft8Mode::Ft8);
        AetherSDR::Ft8PocConfig::Waterfall cfg;
        cfg.showLabels = true;
        m_w->setConfig(cfg);
        const QVector<float> line(400, -120.0f);
        const qint64 slot = 1765400000000LL - 1765400000000LL % 15000;
        for (qint64 t = slot + 100; t < slot + 14000; t += 160) m_w->addLine(t, line, 6.25);
        // Three calls on one signal: they stack in rows down the slot.
        const QStringList calls{QStringLiteral("K1ABC"), QStringLiteral("N0XYZ"), QStringLiteral("W9WWW")};
        for (int i = 0; i < 3; ++i)
            m_w->addLabel(slot, 1500 + i * 4, -5 - i, calls[i], Ft8WaterfallWidget::LabelKind::Cq, QColor());
        m_w->grab();   // a paint: the label boxes
        QList<QRect> boxes;
        for (const QString& c : calls) boxes << m_w->labelRect(slot, c);
        qDebug() << "label boxes" << boxes;
        for (const QRect& b : boxes) QVERIFY2(!b.isEmpty(), "every call has a label box");
        QVERIFY2(!boxes[0].intersects(boxes[1]) && !boxes[1].intersects(boxes[2]) && !boxes[0].intersects(boxes[2]),
                 "the three labels do not overlap");

        // Default off: a double-click on a label is two Rx clicks, as before.
        QTest::mouseDClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, boxes[1].center());
        QCOMPARE(labels.count(), 0);

        m_w->setLabelDoubleClickEnabled(true);
        m_spy->clear();
        // A real double-click: a click (its release moves Rx), then the double-click and its release.
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, boxes[1].center());
        QTest::mouseDClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, boxes[1].center());
        {   // QTest's double-click sends no release after it; the window system does
            const QPointF at = boxes[1].center();
            QMouseEvent release(QEvent::MouseButtonRelease, at, m_w->mapToGlobal(at), Qt::LeftButton, Qt::NoButton,
                                Qt::NoModifier);
            QApplication::sendEvent(m_w.get(), &release);
        }
        QCOMPARE(labels.count(), 1);
        QCOMPARE(labels.at(0).at(0).toLongLong(), slot);
        QCOMPARE(labels.at(0).at(1).toString(), QStringLiteral("N0XYZ"));
        QCOMPARE(labels.at(0).at(2).toInt(), 1504);
        QCOMPARE(m_spy->count(), 1);   // the first click's Rx move only: the release ending the double-click is not one
        QTest::mouseDClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, boxes[2].center());
        QCOMPARE(labels.count(), 2);
        QCOMPARE(labels.at(1).at(1).toString(), QStringLiteral("W9WWW"));
        QTest::mouseDClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, boxes[0].center());
        QCOMPARE(labels.at(2).at(1).toString(), QStringLiteral("K1ABC"));

        // Off any label: still two clicks, no label.
        QTest::mouseDClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(50, 880));
        QCOMPARE(labels.count(), 3);

        // The automation bridge's double-click is synthetic (not spontaneous): never a label double-click.
        const QPointF at = boxes[1].center();
        QMouseEvent dbl(QEvent::MouseButtonDblClick, at, m_w->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton,
                        Qt::NoModifier);
        QApplication::sendEvent(m_w.get(), &dbl);
        QCOMPARE(labels.count(), 3);

        // With waterfall clicks disabled, nothing.
        m_w->setClicksEnabled(false);
        QTest::mouseDClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, boxes[1].center());
        QCOMPARE(labels.count(), 3);
    }

    // Paul (2026-12-11): the waterfall pauses while we transmit (what comes back is our own signal), as WSJT-X's does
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
    std::unique_ptr<QSignalSpy> m_txSpy;
    std::unique_ptr<QSignalSpy> m_bothSpy;
};

QTEST_MAIN(Ft8WaterfallClickTest)
#include "ft8_waterfall_click_test.moc"

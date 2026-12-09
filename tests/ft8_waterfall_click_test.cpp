#include "gui/Ft8WaterfallWidget.h"

#include <QApplication>
#include <QSignalSpy>
#include <QTest>

// The FT8 waterfall's Rx-offset click: a plain left click emits the audio
// offset under the pointer; shift, Ctrl and right clicks do nothing yet; a
// disabled waterfall ignores a plain click (Alt+click still works).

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
        QVERIFY2(!axisPress.isAccepted(), "a press on the axis strip is left to the window");
    }

    void axisAndTx_clicksDoNothing()
    {
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::NoModifier, QPoint(500, 5));   // the axis strip
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ShiftModifier, QPoint(500, 200));
        QTest::mouseClick(m_w.get(), Qt::LeftButton, Qt::ControlModifier, QPoint(500, 200));
        QTest::mouseClick(m_w.get(), Qt::RightButton, Qt::NoModifier, QPoint(500, 200));
        QCOMPARE(m_spy->count(), 0);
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

private:
    std::unique_ptr<Ft8WaterfallWidget> m_w;
    std::unique_ptr<QSignalSpy> m_spy;
};

QTEST_MAIN(Ft8WaterfallClickTest)
#include "ft8_waterfall_click_test.moc"

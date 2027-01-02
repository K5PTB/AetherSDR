// The line at the bottom of the VFO flag of a radio without a spectrum: it offers a second
// receiver for the panadapter, names the chosen one or says why it shows nothing, and ends it. It must
// stay away from every radio that has its own spectrum, and come back after a collapse.
#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "core/backends/IRadioBackend.h"
#include "gui/VfoWidget.h"
#include "models/RadioModel.h"
#include "models/SliceModel.h"

#include <QApplication>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

using namespace AetherSDR;

namespace {

const QString kKind = QStringLiteral("RTL-SDR");

class PanSourceBackend final : public IRadioBackend {
public:
    std::optional<PanSpectrumSource> source;

    RadioCapabilities capabilities() const override
    {
        RadioCapabilities caps;
        caps.panSpectrumSource = source;
        return caps;
    }
    bool isConnected() const override { return true; }
    void connectRadio(const RadioConnectRequest&) override {}
    void disconnectRadio() override {}
    void setSliceFrequency(int, double) override {}
    void setSliceMode(int, const QString&) override {}
    void setSliceFilter(int, int, int) override {}
    void setSliceAgc(int, const QString&, int) override {}
    void setPanCenter(const QString&, double, PanCenterIntent) override {}
    void setKeying(bool, const TxCoordinator::Operation&, const TxCoordinator::Completion&) override {}
    void invokeExtension(const QString&, const QString&, quint64, const QVariant&) override {}
};

}  // namespace

class VfoSpectrumSourceRowTest : public QObject {
    Q_OBJECT

private slots:
    void offersNamesAndEndsTheReceiver()
    {
        RadioModel radio;
        auto owned = std::make_unique<PanSourceBackend>();
        PanSourceBackend* backend = owned.get();
        radio.setBackendForTest(std::move(owned), QStringLiteral("test"));
        SliceModel slice(0);
        VfoWidget vfo;
        vfo.setSlice(&slice);
        vfo.setRadioModel(&radio);
        vfo.show();
        auto* row = vfo.findChild<QWidget*>(QStringLiteral("spectrumSourceRow"));
        auto* name = vfo.findChild<QPushButton*>(QStringLiteral("spectrumSourceButton"));
        auto* stop = vfo.findChild<QPushButton*>(QStringLiteral("spectrumSourceStopButton"));
        QVERIFY(row && name && stop);
        const auto report = [&](std::optional<PanSpectrumSource> source) {
            backend->source = std::move(source);
            // An injected backend's own signal does not pass through the model.
            emit radio.capabilitiesChanged(true, backend->capabilities());
            QCoreApplication::processEvents();
            const QString shots = qEnvironmentVariable("AETHER_TEST_SHOTS");
            if (!shots.isEmpty()) { vfo.grab().save(QStringLiteral("%1/%2.png").arg(shots).arg(++m_shot)); }
        };

        report(std::nullopt);                                            // has its own spectrum
        QVERIFY(row->isHidden());
        const int height = vfo.height();

        report(PanSpectrumSource{kKind, {}, false, {}, {}});
        QVERIFY(row->isVisible());
        QVERIFY(stop->isHidden());
        QVERIFY(vfo.height() > height);
        QCOMPARE(name->accessibleName(), QStringLiteral("Add RTL-SDR for panadapter"));
        QCOMPARE(name->text(), name->accessibleName());                  // whole, and across the flag
        QVERIFY(name->fontMetrics().horizontalAdvance(name->text()) > vfo.width() * 4 / 5);
        QSignalSpy menu(&vfo, &VfoWidget::spectrumSourceRequested);
        name->click();
        QCOMPARE(menu.count(), 1);

        report(PanSpectrumSource{kKind, QStringLiteral("Keller, TX"), false, QStringLiteral("connecting..."), {}});
        QCOMPARE(name->accessibleName(), QStringLiteral("RTL-SDR: connecting..."));
        QVERIFY(stop->isVisible());

        report(PanSpectrumSource{kKind, QStringLiteral("Keller, TX"), true, {}, {}});
        QCOMPARE(name->text(), QStringLiteral("RTL-SDR: Keller, TX"));
        QVERIFY(row->geometry().bottom() < vfo.height());
        QSignalSpy ended(&vfo, &VfoWidget::spectrumSourceStopRequested);
        stop->click();
        QCOMPARE(ended.count(), 1);

        // A long name is shortened, and the X stays on the flag.
        const QString longName(200, QLatin1Char('W'));
        report(PanSpectrumSource{kKind, longName, true, {}, {}});
        QVERIFY(name->text().size() < longName.size());
        QVERIFY(stop->mapTo(&vfo, stop->rect().topRight()).x() < vfo.width());
        QCOMPARE(name->accessibleName(), QStringLiteral("RTL-SDR: ") + longName);

        // What changes while the flag is collapsed shows once it opens, and not before.
        vfo.setCollapsed(true);
        report(PanSpectrumSource{kKind, QStringLiteral("Near"), true, {}, {}});
        QVERIFY(row->isHidden());
        vfo.setCollapsed(false);
        QVERIFY(row->isVisible());
        QCOMPARE(name->text(), QStringLiteral("RTL-SDR: Near"));

        report(std::nullopt);
        QVERIFY(row->isHidden());
        QCOMPARE(vfo.height(), height);
    }

private:
    int m_shot = 0;
};

int main(int argc, char** argv)
{
    TestSettingsProfile profile(QStringLiteral("vfo-spectrum-source-row"));
    if (!profile.isValid()) { return 1; }
    QApplication app(argc, argv);
    AppSettings::instance().load();
    VfoSpectrumSourceRowTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "vfo_spectrum_source_row_test.moc"

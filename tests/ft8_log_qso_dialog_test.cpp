// FT8 PoC logging (item 12f): the Log QSO dialog (Ft8LogQsoDialog). The fields start as Ft8Log::initialQso
// made them, OK emits the edited QSO and the Retain state, Cancel emits nothing, and the satellite fields
// follow the propagation mode. No modal loop: the buttons are clicked programmatically.

#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "gui/Ft8LogQsoDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTimeZone>

#include <cstdio>

using namespace AetherSDR;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

template <class T>
T* find(QWidget& w, const char* name)
{
    return w.findChild<T*>(QLatin1String(name));
}

Ft8LogQso sample()
{
    Ft8LogQso q;
    q.call = QStringLiteral("K1ABC");
    q.grid = QStringLiteral("FN42");
    q.mode = QStringLiteral("FT8");
    q.rptSent = QStringLiteral("-05");
    q.rptRcvd = QStringLiteral("-10");
    q.on = QDateTime(QDate(2026, 12, 10), QTime(15, 23, 45), QTimeZone::UTC);
    q.off = QDateTime(QDate(2026, 12, 10), QTime(15, 24, 30), QTimeZone::UTC);
    q.band = QStringLiteral("20m");
    q.dialHz = 14075500;
    q.myCall = QStringLiteral("K5PTB");
    q.myGrid = QStringLiteral("EM13");
    q.comments = QStringLiteral("FT8  Sent: -05  Rcvd: -10");
    q.operatorCall = QStringLiteral("K5ABC");
    return q;
}

void fieldsAndOk()
{
    Ft8LogQsoDialog* d = new Ft8LogQsoDialog(sample(), {}, QStringLiteral("/tmp/x/wsjtx_log.adi"));
    check(find<QLineEdit>(*d, "ft8LogCall")->text() == QLatin1String("K1ABC") && find<QLineEdit>(*d, "ft8LogGrid")->text() == QLatin1String("FN42")
              && find<QLineEdit>(*d, "ft8LogMode")->text() == QLatin1String("FT8") && find<QLineEdit>(*d, "ft8LogSent")->text() == QLatin1String("-05")
              && find<QLineEdit>(*d, "ft8LogRcvd")->text() == QLatin1String("-10") && find<QLineEdit>(*d, "ft8LogBand")->text() == QLatin1String("20m")
              && find<QLineEdit>(*d, "ft8LogComments")->text() == QLatin1String("FT8  Sent: -05  Rcvd: -10")
              && find<QLineEdit>(*d, "ft8LogOperator")->text() == QLatin1String("K5ABC"),
          "the fields start as the QSO says");
    check(find<QDateTimeEdit>(*d, "ft8LogStart")->dateTime().toUTC() == sample().on
              && find<QDateTimeEdit>(*d, "ft8LogEnd")->dateTime().toUTC() == sample().off,
          "the start and end times are UTC");
    check(find<QPushButton>(*d, "ft8LogOk")->toolTip().contains(QLatin1String("/tmp/x/wsjtx_log.adi")),
          "the OK button's tooltip says where the log is");
    check(!find<QLineEdit>(*d, "ft8LogSatellite")->isEnabled() && !find<QComboBox>(*d, "ft8LogSatMode")->isEnabled(),
          "the satellite fields wait for the SAT propagation mode (propModeChanged)");

    QSignalSpy accepted(d, &Ft8LogQsoDialog::qsoAccepted);
    find<QLineEdit>(*d, "ft8LogName")->setText(QStringLiteral("Bob"));
    find<QLineEdit>(*d, "ft8LogTxPower")->setText(QStringLiteral("50"));
    find<QCheckBox>(*d, "ft8LogSaveTxPower")->setChecked(true);
    find<QLineEdit>(*d, "ft8LogComments")->setText(QStringLiteral("good op"));
    find<QCheckBox>(*d, "ft8LogSaveComments")->setChecked(true);
    auto* prop = find<QComboBox>(*d, "ft8LogPropMode");
    prop->setCurrentIndex(prop->findData(QStringLiteral("SAT")));
    check(find<QLineEdit>(*d, "ft8LogSatellite")->isEnabled(), "SAT enables the satellite fields");
    find<QLineEdit>(*d, "ft8LogSatellite")->setText(QStringLiteral("AO-91"));
    auto* satMode = find<QComboBox>(*d, "ft8LogSatMode");
    satMode->setCurrentIndex(satMode->findData(QStringLiteral("B")));
    find<QLineEdit>(*d, "ft8LogFreqRx")->setText(QStringLiteral("14.0741"));
    find<QPushButton>(*d, "ft8LogOk")->click();
    check(accepted.size() == 1, "OK emits the QSO once");
    if (accepted.size() == 1) {
        const Ft8LogQso q = accepted.first().at(0).value<Ft8LogQso>();
        const auto r = accepted.first().at(1).value<Ft8PocConfig::Logging::Remember>();
        check(q.name == QLatin1String("Bob") && q.txPower == QLatin1String("50") && q.comments == QLatin1String("good op")
                  && q.propMode == QLatin1String("SAT") && q.satellite == QLatin1String("AO-91") && q.satMode == QLatin1String("B")
                  && q.freqRx == QLatin1String("14.0741") && q.call == QLatin1String("K1ABC") && q.dialHz == 14075500
                  && q.myCall == QLatin1String("K5PTB") && q.on == sample().on,
              "...with the edited fields and the parts the dialog does not show");
        check(r.saveTxPower && r.saveComments && !r.savePropMode && r.txPower == QLatin1String("50")
                  && r.comments == QLatin1String("good op") && r.satellite == QLatin1String("AO-91"),
              "...and the Retain state to store (comments only when Retain is on)");
    }
}

void cancelAndSatellite()
{
    Ft8LogQsoDialog* d = new Ft8LogQsoDialog(sample(), {}, QStringLiteral("/tmp/x"));
    QSignalSpy accepted(d, &Ft8LogQsoDialog::qsoAccepted);
    find<QPushButton>(*d, "ft8LogCancel")->click();
    check(accepted.isEmpty(), "Cancel logs nothing");

    Ft8LogQso q = sample();
    q.propMode = QStringLiteral("SAT");
    q.satellite = QStringLiteral("AO-91");
    q.satMode = QStringLiteral("B");
    Ft8LogQsoDialog* e = new Ft8LogQsoDialog(q, {}, QStringLiteral("/tmp/x"));
    check(find<QLineEdit>(*e, "ft8LogSatellite")->text() == QLatin1String("AO-91") && find<QLineEdit>(*e, "ft8LogSatellite")->isEnabled(),
          "a retained SAT QSO shows its satellite");
    auto* prop = find<QComboBox>(*e, "ft8LogPropMode");
    prop->setCurrentIndex(0);
    check(find<QLineEdit>(*e, "ft8LogSatellite")->text().isEmpty() && !find<QLineEdit>(*e, "ft8LogSatellite")->isEnabled()
              && e->qso().satellite.isEmpty() && e->qso().satMode.isEmpty(),
          "leaving SAT clears and disables the satellite fields");
    e->close();
}

} // namespace

// Queue (Paul, 2026-12-12): the fields were so tall that the window had to be made too large to show their text.
// At the default size (620 x 640) every field is at least its natural height, and none is as tall as before.
void fieldsFitAtDefaultSize()
{
    Ft8LogQsoDialog* d = new Ft8LogQsoDialog(sample(), {}, QStringLiteral("/tmp/x/wsjtx_log.adi"));
    d->resize(620, 640);
    d->show();
    QApplication::processEvents();
    QStringList squeezed, tall;
    int fields = 0;
    for (QWidget* w : d->findChildren<QWidget*>()) {
        if (!qobject_cast<QLineEdit*>(w) && !qobject_cast<QComboBox*>(w) && !qobject_cast<QDateTimeEdit*>(w)) continue;
        if (qobject_cast<QLineEdit*>(w) && qobject_cast<QAbstractSpinBox*>(w->parentWidget())) continue;   // an editor inside
        if (qobject_cast<QLineEdit*>(w) && qobject_cast<QComboBox*>(w->parentWidget())) continue;
        ++fields;
        if (w->height() < w->sizeHint().height()) squeezed << QStringLiteral("%1 %2<%3").arg(w->objectName()).arg(w->height()).arg(w->sizeHint().height());
        // The Dialog scale's fields were 39 px (41 for a combo); compact ones are about 21-23, a date-time spin box up to
        // 32 under some platforms' metrics (the offscreen one ctest uses).
        if (w->height() > 34) tall << QStringLiteral("%1 %2").arg(w->objectName()).arg(w->height());
    }
    std::printf("      %d fields; squeezed: %s; too tall: %s; window %dx%d\n", fields, qPrintable(squeezed.join(QLatin1String(", "))),
                qPrintable(tall.join(QLatin1String(", "))), d->width(), d->height());
    check(fields >= 17 && squeezed.isEmpty(), "at 620 x 640 no field is squeezed below its natural height");
    check(tall.isEmpty(), "no field is as tall as the Dialog scale made them (at most 34 px)");
    d->close();
    QApplication::processEvents();
}

int main(int argc, char** argv)
{
    TestSettingsProfile profile("ft8-log-qso-dialog");
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    AppSettings::instance().load();
    qRegisterMetaType<Ft8LogQso>();
    qRegisterMetaType<Ft8PocConfig::Logging::Remember>();
    fieldsAndOk();
    cancelAndSatellite();
    fieldsFitAtDefaultSize();
    return g_failures ? 1 : 0;
}

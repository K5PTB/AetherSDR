// FT8 PoC transmit (item 12g): the Pwr slider's mapping to the generator's level (models/Ft8TxLevel.h) and
// "Remember power settings by band" (models/Ft8PowerMemory), each rule of WSJT-X v3.0.2 in its own check.
// Pure: no radio, no widgets.
#include "gui/PskBeaconLevelPolicy.h"
#include "models/Ft8PowerMemory.h"
#include "models/Ft8TxLevel.h"

#include <cstdio>

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

void mapping()
{
    using namespace Ft8TxLevel;
    check(levelDbFs(0, true) == float(psk::kBeaconLevelHostModulatedDbFs), "Pwr 0, host-modulated: the beacon's level");
    check(levelDbFs(0, false) == float(psk::kBeaconLevelRadioModulatedDbFs), "Pwr 0, radio-modulated: the beacon's level");
    check(levelDbFs(100, true) == -13.0f && levelDbFs(100, false) == -30.0f, "100 tenths is 10 dB below it");
    check(levelDbFs(5, true) == -3.5f, "the slider steps are tenths of a dB");
    check(levelDbFs(450, true) == -48.0f, "the host path at full attenuation");
    check(levelDbFs(450, false) == kFloorDbFs, "the radio path bottoms out at the generator's floor (-60 dBFS)");
    bool never = true;
    for (int a = -1000; a <= 1000; ++a) {
        never = never && levelDbFs(a, true) <= -3.0f && levelDbFs(a, false) <= -20.0f
                && levelDbFs(a, true) >= kFloorDbFs && levelDbFs(a, false) >= kFloorDbFs;
    }
    check(never, "no slider value, in range or not, exceeds the policy's level or goes under the floor");
    check(levelDbFs(-50, false) == -20.0f && levelDbFs(5000, true) == -48.0f, "out-of-range values are clamped first");
    check(clampAttenuation(-1) == 0 && clampAttenuation(451) == 450, "the slider's range is 0..450");
    check(tooltip(0, false) == QLatin1String("Transmit digital gain 0dB"), "tooltip at 0 (mainwindow.cpp:12883-12891)");
    check(tooltip(123, false) == QLatin1String("Transmit digital gain -12.3dB"), "tooltip in tenths");
    check(tooltip(40, true) == QLatin1String("Tune digital gain -4.0dB"), "tooltip while tuning with the Tune memory on");
}

Ft8PowerMemory make(bool tx, bool tune, int value = 0, const QString& band = QStringLiteral("20m"))
{
    Ft8PowerMemory m;
    m.setFlags(tx, tune);
    m.load(value, band);
    return m;
}

void rules()
{
    {   // off by default: the slider is the slider
        Ft8PowerMemory m;
        m.load(70, QStringLiteral("20m"));
        m.setValue(80);
        m.bandChanged(QStringLiteral("40m"));
        m.tuneEntered();
        m.tuneLeft();
        check(m.value() == 80 && m.txTable().isEmpty() && m.tuneTable().isEmpty(), "with both options off nothing is remembered or restored");
    }
    {   // slider moves are remembered under the current band (:12893-12898)
        Ft8PowerMemory m = make(true, false);
        m.setValue(60);
        check(m.txTable().value("20m") == 60, "a Tx slider move is remembered for the band");
        check(m.tuneTable().isEmpty(), "and not in the Tune table");
    }
    {   // a band change restores the Tx value (:12078-12086)
        Ft8PowerMemory m = make(true, false);
        m.setValue(60);
        m.bandChanged(QStringLiteral("40m"));
        check(m.value() == 60 && m.txTable().value("40m") == 60, "a band with no memory keeps the value and remembers it");
        m.setValue(150);
        m.bandChanged(QStringLiteral("20m"));
        check(m.value() == 60, "back on 20m the value is 20m's");
        m.bandChanged(QStringLiteral("40m"));
        check(m.value() == 150, "and 40m's again");
    }
    {   // the Tx memory option off: a band change leaves the value alone
        Ft8PowerMemory m = make(false, true);
        m.setTables({{"40m", 200}}, {});
        m.bandChanged(QStringLiteral("40m"));
        check(m.value() == 0, "no Tx memory: no restore");
    }
    {   // entering Tune saves Tx and loads the Tune value; leaving saves Tune and restores Tx (:12237-12269)
        Ft8PowerMemory m = make(true, true);
        m.setTables({{"20m", 60}}, {{"20m", 300}});
        m.load(60, QStringLiteral("20m"));
        m.tuneEntered();
        check(m.value() == 300 && m.tuning(), "Tune loads the band's Tune value");
        check(m.txTable().value("20m") == 60, "and saved the Tx value");
        m.setValue(310);
        check(m.tuneTable().value("20m") == 310 && m.txTable().value("20m") == 60, "a move during Tune is remembered as Tune's");
        m.tuneLeft();
        check(m.value() == 60 && !m.tuning(), "leaving Tune restores the Tx value");
        check(m.tuneTable().value("20m") == 310, "and keeps the Tune value");
    }
    {   // m_PwrBandSetOK: the loads themselves are not remembered
        Ft8PowerMemory m = make(true, true, 60);
        m.setTables({{"20m", 60}}, {{"20m", 300}});
        m.tuneEntered();
        check(m.tuneTable().value("20m") == 300, "loading the Tune value did not overwrite the Tune table");
        m.tuneLeft();
        check(m.txTable().value("20m") == 60, "restoring the Tx value did not overwrite the Tx table");
    }
    {   // no Tune value yet: the slider stays where it is for the first Tune
        Ft8PowerMemory m = make(true, true, 80);
        m.tuneEntered();
        check(m.value() == 80, "no Tune value for the band: Tune starts at the current value");
        m.setValue(120);
        m.tuneLeft();
        check(m.value() == 80 && m.tuneTable().value("20m") == 120, "and leaving gives Tx back and keeps 120 for Tune");
    }
    {   // Tune memory off: Tune does not touch the slider; leaving still restores a remembered Tx value (:12265)
        Ft8PowerMemory m = make(true, false, 80);
        m.setValue(80);
        m.tuneEntered();
        check(m.value() == 80, "Tune memory off: entering Tune leaves the value");
        m.tuneLeft();
        check(m.value() == 80, "leaving gives the Tx value back");
    }
    {   // a band change during Tune does not restore (the !m_tune condition)
        Ft8PowerMemory m = make(true, true, 60);
        m.setTables({{"20m", 60}, {"40m", 10}}, {});
        m.tuneEntered();
        m.bandChanged(QStringLiteral("40m"));
        check(m.value() == 60 && m.band() == "40m", "a band change while tuning does not load the Tx value");
    }
    {   // WSJT-X's quirk, kept: a missing Tx entry reads as 0 on leaving Tune (toInt of a null variant)
        Ft8PowerMemory m = make(false, true, 90);
        m.tuneEntered();           // Tx memory off, Tune memory on: the Tx value is saved here
        m.setTables({}, {});       // (a table lost behind its back)
        m.tuneLeft();
        check(m.value() == 0, "a missing Tx entry restores 0, as WSJT-X's toInt does (the policy's own level)");
    }
    {   // tables from the config are clamped, a blank band name dropped
        Ft8PowerMemory m;
        m.setTables({{"20m", 9000}, {"", 5}}, {{"40m", -3}});
        check(m.txTable().size() == 1 && m.txTable().value("20m") == 450 && m.tuneTable().value("40m") == 0,
              "stored tables are clamped to 0..450 and a blank band is dropped");
    }
    {   // tuneEntered twice is one entry (m_tune == false guard)
        Ft8PowerMemory m = make(true, true, 60);
        m.setTables({{"20m", 60}}, {{"20m", 300}});
        m.tuneEntered();
        m.setValue(200);
        m.tuneEntered();
        check(m.value() == 200 && m.tuneTable().value("20m") == 200, "a second Tune on while tuning changes nothing");
    }
}

} // namespace

int main()
{
    mapping();
    rules();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

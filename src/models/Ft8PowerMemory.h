// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit (item 12g): "Remember power settings by band" for the Pwr
// slider. A port of WSJT-X v3.0.2's rules, quirks included, as a pure class (no widgets, no radio):
//   - a band change restores the Tx value (band_changed, mainwindow.cpp:12078-12086);
//   - entering Tune saves the Tx value and loads the Tune value (on_tuneButton_clicked, :12237-12243);
//   - leaving Tune saves the Tune value and restores the Tx value (end_tuning, :12265-12269);
//   - slider moves are remembered, guarded by m_PwrBandSetOK (on_outAttenuation_valueChanged, :12893-12898).
// The two options are Configuration::pwrBandTxMemory / pwrBandTuneMemory (both off by default,
// Configuration.cpp:2678-2679). Values are tenths of a dB of attenuation, 0..450 (Ft8TxLevel.h).

#include <QMap>
#include <QString>

namespace AetherSDR {

class Ft8PowerMemory {
public:
    using Table = QMap<QString, int>;   // band name -> attenuation

    void setFlags(bool txMemory, bool tuneMemory) { m_txMemory = txMemory; m_tuneMemory = tuneMemory; }
    bool txMemory() const { return m_txMemory; }
    bool tuneMemory() const { return m_tuneMemory; }
    // Loaded from the config (m_pwrBandTxMemory / m_pwrBandTuneMemory, Configuration settings 1994-1995).
    void setTables(const Table& tx, const Table& tune);
    const Table& txTable() const { return m_tx; }
    const Table& tuneTable() const { return m_tune; }

    int value() const { return m_value; }
    const QString& band() const { return m_band; }
    bool tuning() const { return m_tuning; }

    // The slider's value as the config holds it, and the band the window starts on: nothing is remembered
    // or restored (WSJT-X reads OutAttenuation, mainwindow.cpp:1975, before any band change).
    void load(int outAttenuation, const QString& band);
    // The operator moved the slider (on_outAttenuation_valueChanged). Remembered under the current band
    // unless the change came from the memory itself.
    void setValue(int outAttenuation);
    // The dial moved into `band` (band_changed).
    void bandChanged(const QString& band);
    // Tune went on / came off (on_tuneButton_clicked, end_tuning). Each changes value(); the caller reads it.
    void tuneEntered();
    void tuneLeft();

private:
    // ui->outAttenuation->setValue(): the value changes and the slider's handler runs.
    void assign(int outAttenuation);

    bool m_txMemory = false;
    bool m_tuneMemory = false;
    Table m_tx;
    Table m_tune;
    int m_value = 0;
    QString m_band;
    bool m_tuning = false;       // m_tune
    bool m_setOk = true;         // m_PwrBandSetOK
};

} // namespace AetherSDR

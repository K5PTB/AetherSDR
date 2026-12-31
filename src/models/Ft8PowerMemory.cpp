// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8PowerMemory.h"

#include "Ft8TxLevel.h"

namespace AetherSDR {

namespace {
Ft8PowerMemory::Table clamped(const Ft8PowerMemory::Table& in)
{
    Ft8PowerMemory::Table out;
    for (auto it = in.cbegin(); it != in.cend(); ++it) {
        if (!it.key().isEmpty()) out.insert(it.key(), Ft8TxLevel::clampAttenuation(it.value()));
    }
    return out;
}
} // namespace

void Ft8PowerMemory::setTables(const Table& tx, const Table& tune)
{
    m_tx = clamped(tx);
    m_tune = clamped(tune);
}

void Ft8PowerMemory::load(int outAttenuation, const QString& band)
{
    m_value = Ft8TxLevel::clampAttenuation(outAttenuation);
    m_band = band;
    m_tuning = false;
    m_setOk = true;
}

// on_outAttenuation_valueChanged: the guard m_PwrBandSetOK, then Tx or Tune by m_tune and its option.
void Ft8PowerMemory::assign(int outAttenuation)
{
    m_value = Ft8TxLevel::clampAttenuation(outAttenuation);
    if (m_setOk && !m_tuning && m_txMemory) m_tx[m_band] = m_value;
    if (m_setOk && m_tuning && m_tuneMemory) m_tune[m_band] = m_value;
}

void Ft8PowerMemory::setValue(int outAttenuation)
{
    assign(outAttenuation);
}

void Ft8PowerMemory::bandChanged(const QString& band)
{
    m_band = band;
    if (m_txMemory && !m_tuning) {
        if (m_tx.contains(band)) assign(m_tx.value(band));
        else m_tx[band] = m_value;
    }
}

void Ft8PowerMemory::tuneEntered()
{
    if (!m_tuning && m_tuneMemory) {
        m_tx[m_band] = m_value;                       // remember our Tx pwr
        m_setOk = false;
        if (m_tune.contains(m_band)) assign(m_tune.value(m_band));   // set to Tune pwr
        m_setOk = true;
    }
    m_tuning = true;
}

// WSJT-X reads a missing Tx entry as 0 (QVariant::toInt of a null variant): kept, and it is the policy's
// own level, never above it.
void Ft8PowerMemory::tuneLeft()
{
    m_tuning = false;
    if (m_tuneMemory || m_txMemory) {
        m_tune[m_band] = m_value;                     // remember our Tune pwr
        m_setOk = false;
        assign(m_tx.value(m_band, 0));                // set to Tx pwr
        m_setOk = true;
    }
}

} // namespace AetherSDR

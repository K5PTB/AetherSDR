#include "Ft8QsoSequencer.h"

#include <QRegularExpression>

#include <cmath>

namespace AetherSDR {

namespace {

using P = Ft8QsoProgress;

// DecodedText's tokens_re (Decoder/decodedtext.cpp:8-40). Capture order is what
// messageWords() relies on: 1 dual, 2 word1 (addressed call), 3 word2 (sender),
// 4 word3 (report / grid / RR73 / 73), 5 word4 (grid), 6 word5.
const QRegularExpression& tokensRe()
{
    static const QRegularExpression re(QStringLiteral(R"(
^
  (?:(?<dual>[A-Z0-9/]+)\sRR73;\s)?
  (?:
    (?<word1>
      (?:CQ|DE|QRZ)
      (?:\s?DX|\s
        (?:[A-Z]{1,4}|\d{3})
      )
      | [A-Z0-9/]+
      |\.{3}
    )\s
  )
  (?:
    (?<word2>[A-Z0-9/]+)
    (?:\s
      (?<word3>[-+A-Z0-9]+)
      (?:\s
        (?<word4>
          (?:
            OOO
            | (?!RR73)[A-R]{2}[0-9]{2}
            | 5[0-9]{5}
          )
        )
        (?:\s
          (?<word5>[A-R]{2}[0-9]{2}[A-X]{2})
        )?
      )?
    )?
  )?
)"),
                                       QRegularExpression::ExtendedPatternSyntaxOption);
    return re;
}

// mainwindow.cpp:307: a grid, 4 or 6 characters, never RR73.
bool isGrid(const QString& s)
{
    static const QRegularExpression re(
        QStringLiteral(R"(\A(?![Rr]{2}73)[A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2}){0,1}\z)"));
    return re.match(s).hasMatch();
}

QString stripBrackets(QString s)
{
    s.remove(QLatin1Char('<'));
    s.remove(QLatin1Char('>'));
    return s;
}

bool inReportRange(int n)
{
    return n >= -50 && n < 50;
}

// DecodedText::report(myBase, dxBase, report&), decodedtext.cpp:124-165.
void extractReport(const QString& message, const QString& myBase, const QString& dxBase,
                   QString& report)
{
    if (message.isEmpty()) return;
    const QStringList w = message.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    int offset = 0;
    if (w.size() > 2) {
        if (w[1] == QLatin1String("RR73;") && w.size() > 3) offset = 2;
        const bool mine = w[offset] == myBase || w[offset].endsWith(QLatin1Char('/') + myBase)
            || w[offset].startsWith(myBase + QLatin1Char('/'));
        const bool his = w.size() > offset + 1 && !dxBase.isEmpty()
            && (w[offset + 1] == dxBase || w[offset + 1].endsWith(QLatin1Char('/') + dxBase)
                || w[offset + 1].startsWith(dxBase + QLatin1Char('/')));
        if (mine || his) {
            const QString tt = w[offset + 2];
            bool ok = false;
            int i1 = tt.toInt(&ok);
            if (ok && inReportRange(i1)) {
                report = tt;
            } else if (tt.left(1) == QLatin1String("R")) {
                i1 = tt.mid(1).toInt(&ok);
                if (ok && inReportRange(i1)) report = tt.mid(1);
            }
        }
    }
}

} // namespace

struct Ft8QsoSequencer::Parsed {
    QString msg;            // trimmed, <> removed (DecodedText::message_)
    QString raw;            // trimmed, with <> (message0_)
    QStringList words;      // messageWords()
    bool standard = false;
    bool is73 = false;
    QString call;           // word1
    QString deCall;         // word2
    QString grid;           // word3, or word4 after "R"
};

Ft8QsoSequencer::Ft8QsoSequencer() = default;

bool Ft8QsoSequencer::guessStandard(const QString& message)
{
    // An approximation of stdmsg_ (pack, unpack, compare): the whole message
    // is "call call [grid | report | R report | RRR | RR73 | 73]".
    const QString m = stripBrackets(message.trimmed());
    const auto match = tokensRe().match(m);
    if (!match.hasMatch() || match.capturedLength() != m.size()) return false;
    if (match.captured(QStringLiteral("word2")).isEmpty()) return false;
    const QString w3 = match.captured(QStringLiteral("word3"));
    if (!match.captured(QStringLiteral("word4")).isEmpty()) return false;
    if (w3.isEmpty()) return true;
    static const QRegularExpression ok(
        QStringLiteral(R"(^(RRR|RR73|73|R?[-+][0-9]{2}|(?!RR73)[A-R]{2}[0-9]{2})$)"));
    return ok.match(w3).hasMatch();
}

QString Ft8QsoSequencer::baseCallsign(const QString& call)
{
    QString c = call;
    const int slash = c.indexOf(QLatin1Char('/'));
    if (slash >= 0) {
        const int rightSize = c.size() - slash - 1;
        c = rightSize >= slash ? c.mid(slash + 1) : c.left(slash);
    }
    return c.toUpper();
}

bool Ft8QsoSequencer::isCallsign(const QString& call)
{
    static const QRegularExpression re(QStringLiteral(R"(\d[[:alpha:]]|[[:alpha:]]\d)"));
    return re.match(call).hasMatch();
}

bool Ft8QsoSequencer::is73Message(const QString& message)
{
    const QStringList w = message.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return w.contains(QStringLiteral("73")) || w.contains(QStringLiteral("RR73"));
}

Ft8QsoSequencer::Parsed Ft8QsoSequencer::parse(const Ft8SeqDecode& d) const
{
    Parsed p;
    p.raw = d.message.trimmed();
    p.msg = stripBrackets(p.raw).left(37);
    p.standard = d.standard.value_or(guessStandard(p.raw));
    if (p.standard) {
        QString t = p.msg;
        if (t.left(4) == QLatin1String("TU; ")) t = t.mid(4);
        p.words = tokensRe().match(t).capturedTexts();
    } else {
        p.words = p.msg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        p.words.prepend(QString());
        p.words.prepend(p.msg);
    }
    for (const QString& w : p.words) {
        if (w == QLatin1String("73") || w == QLatin1String("RR73")) p.is73 = true;
    }
    const auto m = tokensRe().match(p.msg);
    p.call = m.captured(QStringLiteral("word1"));
    // deCallAndGrid (decodedtext.cpp:171-183)
    QString msg = p.msg;
    const int semi = msg.indexOf(QStringLiteral("; "));
    if (semi >= 0) msg = msg.mid(semi + 2);
    const auto m2 = tokensRe().match(msg);
    p.deCall = m2.captured(QStringLiteral("word2"));
    p.grid = m2.captured(QStringLiteral("word3"));
    if (p.grid == QLatin1String("R")) p.grid = m2.captured(QStringLiteral("word4"));
    return p;
}

// ---------------------------------------------------------------- settings / state

void Ft8QsoSequencer::setSettings(const Ft8SeqSettings& settings)
{
    m_s = settings;
}

void Ft8QsoSequencer::setDxCall(const QString& call)
{
    m_dxCall = call.trimmed().toUpper();
}

void Ft8QsoSequencer::setTxText(int n, const QString& text)
{
    if (n >= 1 && n <= 6) m_tx.tx[n - 1] = text;
}

void Ft8QsoSequencer::setTxEnabled(bool on)
{
    m_txEnabled = on;
}

QString Ft8QsoSequencer::txMessage() const
{
    if (m_ntx < 1 || m_ntx > 6) return {};
    return m_tx.tx[m_ntx - 1];
}

Ft8SeqUpdate Ft8QsoSequencer::snapshot(Ft8SeqUpdate u) const
{
    u.progress = m_progress;
    u.ntx = m_ntx;
    u.txMessage = txMessage();
    u.dxCall = m_dxCall;
    u.dxGrid = m_dxGrid;
    u.report = m_report;
    u.rptRcvd = m_rptRcvd;
    u.txEnabled = m_txEnabled;
    return u;
}

Ft8SeqUpdate Ft8QsoSequencer::regenerate(bool unconditional)
{
    Ft8SeqUpdate u;
    if (m_generator) {
        Ft8QsoGenInput in;
        in.dxCall = m_dxCall;
        in.dxGrid = m_dxGrid;
        in.report = m_report;
        in.sendRR73 = m_s.sendRR73 || m_s.ft4;      // 8717, 8793
        in.unconditional = unconditional;
        const QString oldTx5 = m_tx.tx[4];
        m_tx = m_generator(in);
        if (m_tx.keepTx5) m_tx.tx[4] = oldTx5;
        u.messagesChanged = true;
    }
    return snapshot(u);
}

// set_ntx plus txrb1..6 toggled (8648-8721): the radio button's side effects run
// only when the selection changes.
void Ft8QsoSequencer::setNtx(int n)
{
    const bool changed = n != m_ntx;
    m_ntx = n;
    if (!changed) return;
    switch (n) {
    case 1:
        if (m_tx.tx1Enabled) setDateTimeQso(-1);
        else setNtx(2);                                  // 8660: Tx1 elided, go to Tx2
        break;
    case 2: setDateTimeQso(2); break;
    case 3: setDateTimeQso(3); break;
    case 6: {
        const QString t = m_tx.tx[5];
        if (t.startsWith(QStringLiteral("CQ ")) || t.startsWith(QStringLiteral("QRZ ")))
            setDateTimeQso(-1);
        break;
    }
    default: break;
    }
}

// 8627-8647.
void Ft8QsoSequencer::setDateTimeQso(int n)
{
    if (n == -1) {
        m_qsoOn = QDateTime();
        return;
    }
    if (m_qsoOn.isValid()) return;
    const QDateTime t = now();
    const int tr = int(trPeriod());
    m_qsoOn = t.addSecs(-(n - 2) * tr - int(std::fmod(double(t.time().second()), trPeriod())));
}

// auto_tx_mode(state) / on_autoButton_clicked, 3827-3830 and 3775-3812.
void Ft8QsoSequencer::setTxEnabledInternal(bool on, Ft8SeqUpdate& u)
{
    if (on) {
        if (!m_txEnabled) u.enableTx = true;
        m_txEnabled = true;
        if (m_s.call1st && m_progress == P::Calling) {
            m_autoReply = false;        // ready for next
            m_callingCq = true;         // allows tail-enders to be picked up
        }
    } else {
        if (m_txEnabled) u.disableTx = true;
        m_txEnabled = false;
        m_callingCq = false;
    }
}

// on_stopTxButton_clicked, 12290-12299.
void Ft8QsoSequencer::halt(Ft8SeqUpdate& u)
{
    u.haltTx = true;
    if (m_txEnabled) u.disableTx = true;
    m_txEnabled = false;
    m_callingCq = false;
    m_autoReply = false;
}

// clearDX, 9807-9830.
void Ft8QsoSequencer::clearDx()
{
    setDateTimeQso(-1);
    m_dxCall.clear();
    if (m_s.clearDxGrid) m_dxGrid.clear();
    m_rptSent.clear();
    m_rptRcvd.clear();
    m_qsoLogged = false;
    regenerate();
}

void Ft8QsoSequencer::setTxFreqOut(int hz, Ft8SeqUpdate& u)
{
    m_txFreq = hz;
    u.txFreq = hz;
}

void Ft8QsoSequencer::setRxFreqOut(int hz, Ft8SeqUpdate& u)
{
    m_rxFreq = hz;
    u.rxFreq = hz;
}

// on_logQSOButton_clicked's data, 10545-10590, captured now (see the header).
void Ft8QsoSequencer::emitQsoComplete(Ft8SeqUpdate& u)
{
    if (m_qsoLogged) return;
    m_qsoLogged = true;
    u.qsoComplete = currentQso();
}

Ft8QsoComplete Ft8QsoSequencer::currentQso() const
{
    const QDateTime off = now();
    Ft8QsoComplete c;
    c.dxCall = m_dxCall;
    c.dxGrid = m_dxGrid;
    c.rptSent = m_rptSent;
    c.rptRcvd = m_rptRcvd;
    c.on = m_qsoOn.isValid()
        ? m_qsoOn
        : off.addSecs(-(m_ntx - 2) * int(trPeriod()) - int(std::fmod(double(off.time().second()), trPeriod())));
    c.off = off < c.on ? c.on : off;
    c.txFreq = m_txFreq;
    return c;
}

// ---------------------------------------------------------------- processMessage

bool Ft8QsoSequencer::processMessage(const Ft8SeqDecode& d, Ft8SeqModifiers mod,
                                     bool doubleClicked, Ft8SeqUpdate& u)
{
    const bool shift = mod.shift;
    const bool ctrl = mod.ctrl;
    const Parsed p = parse(d);
    if (p.msg.isEmpty() || m_s.myCall.isEmpty()) return false;     // 8924-8926; no call, no QSO
    const QString base = baseCall();
    const int frequency = d.hz;

    if (d.isTx) {                                                  // 8935-8944
        if (!shift) setRxFreqOut(frequency, u);
        if ((ctrl || shift) && !m_s.holdTxFreq) setTxFreqOut(frequency, u);
        return false;
    }

    // Tx even/1st from the decode's slot (8960-8964)
    const int nmod = int(std::fmod(double(d.slotSeconds), 2.0 * trPeriod()));
    m_txFirst = nmod != 0;
    u.txFirst = m_txFirst;

    if (p.words.size() < 3) return false;                         // 8967

    QString hiscall = p.deCall;
    const QString hisgrid = p.grid;

    if (doubleClicked && hiscall == base) return false;            // 8977

    const QString padded = QLatin1Char(' ') + p.msg + QLatin1Char(' ');
    // don't call CQ when double-clicking on the final 73 of our own QSO (8980-8981)
    if (doubleClicked && padded.contains(QLatin1Char(' ') + base + QLatin1Char(' '))
        && padded.contains(QLatin1Char(' ') + hiscall + QLatin1Char(' '))
        && (QLatin1Char(' ') + p.msg).contains(QStringLiteral(" 73")))
        return false;

    if (!hiscall.isEmpty()) {                                      // 8983-8990
        if (p.msg.contains(hiscall + QStringLiteral("/R"))) {
            hiscall += QStringLiteral("/R");
            m_dxCall = hiscall;
        }
        if (p.msg.contains(hiscall + QStringLiteral("/P"))) {
            hiscall += QStringLiteral("/P");
            m_dxCall = hiscall;
        }
    }

    const QStringList w = p.msg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const bool is73 = p.is73;
    if (!is73 && !p.standard && !p.raw.contains(QLatin1Char('<'))) return false;   // 9004

    QString firstcall = p.call;                                    // 9021
    if (firstcall.length() >= 4 && firstcall.left(3) == QLatin1String("CQ ")) firstcall = QStringLiteral("CQ");
    // The Tx offset follows the station unless it is calling us (9022-9037)
    if ((isCallsign(firstcall) && firstcall != m_s.myCall && firstcall != base
         && firstcall != QLatin1String("DE"))
        || firstcall == QLatin1String("CQ") || firstcall == QLatin1String("QRZ") || ctrl || shift) {
        if (!m_s.holdTxFreq || shift || ctrl) setTxFreqOut(frequency, u);
    }

    const QString partnerBase = baseCallsign(m_dxCall);            // 9040
    const QString baseHis = baseCallsign(hiscall);

    const QString dtext = padded;                                  // 9043-9051
    const auto sp = [](const QString& s) { return QLatin1Char(' ') + s + QLatin1Char(' '); };
    const bool forMe = dtext.contains(sp(base)) || dtext.contains(QLatin1Char('/') + base + QLatin1Char(' '))
        || dtext.contains(QLatin1Char(' ') + base + QLatin1Char('/')) || firstcall == QLatin1String("DE");

    if (forMe) {
        const QStringList& mw = p.words;
        if (mw.size() > 4                                          // 9094
            && (mw.at(2).contains(base) || mw.at(2) == QLatin1String("DE"))
            && (mw.at(3).contains(partnerBase) || doubleClicked || m_progress == P::Calling)) {
            if (isGrid(mw.at(4))) {                                // 9098
                setNtx(2);
                setProgress(P::Report);
            } else {                                               // 9164: no grid on the end
                const QString word3 = mw.at(4);
                const int word3AsNumber = word3.toInt();
                if (word3 == QLatin1String("RRR")
                    || (word3AsNumber == 73 && m_progress == P::Rogers)
                    || word3 == QLatin1String("RR73")
                    || (word3 == QLatin1String("R") && m_progress != P::Report)) {
                    static const QRegularExpression rNotRR(QStringLiteral("^R(?!R73|RR)"));
                    static const QRegularExpression rrr(QStringLiteral("^RR(?:R|73)$"));
                    if (word3.contains(rNotRR) && m_progress != P::RogerReport) {
                        setNtx(4);                                 // 9207
                    } else if ((m_progress > P::Calling && m_progress < P::Rogers)
                               || word3.contains(rrr)) {
                        setNtx(5);                                 // 9212
                    } else if (m_progress == P::Rogers) {          // 9218: their 73 to our RR73 / RRR
                        emitQsoComplete(u);
                        if (m_s.autoSeq) setTxEnabledInternal(false, u);   // cease_auto_Tx_after_QSO
                        setNtx(6);
                    } else {                                       // 9229: just work them (again)
                        if (m_tx.tx1Enabled) {
                            setNtx(1);
                            setProgress(P::Replying);
                        } else {
                            setNtx(2);
                            setProgress(P::Report);
                        }
                    }
                    if (m_progress >= P::RogerReport) setProgress(P::Signoff);   // 9246
                } else if ((m_progress >= P::Report || m_progress >= P::Replying)   // FT8 / FT4: 9250
                           && word3.startsWith(QLatin1Char('R'))) {
                    setNtx(4);
                    setProgress(P::Rogers);
                } else {                                           // 9262: m_QSOProgress >= CALLING is always true
                    if ((word3AsNumber >= -50 && word3AsNumber <= 49)
                        || (word3AsNumber >= 529 && word3AsNumber <= 599)) {
                        if (word3.startsWith(QStringLiteral("R-")) || word3.startsWith(QStringLiteral("R+"))) {
                            setNtx(4);
                            setProgress(P::Rogers);
                        } else {
                            setNtx(3);
                            setProgress(P::RogerReport);
                        }
                    }
                }
            }
        } else if (m_progress >= P::Rogers && mw.size() > 3 && mw.at(2).contains(base)
                   && mw.at(3) == QLatin1String("73")) {           // 9306: 73 back to a compound call
            setNtx(5);
            setProgress(P::Signoff);
        } else if (!(m_autoReply && m_progress > P::Calling)) {    // 9315
            if (!is73) {
                setNtx(2);
                setProgress(P::Report);
            } else {
                return false;                                      // don't respond to sign off messages
            }
        } else {
            return false;                                          // nothing we need to respond to
        }
    } else if (is73 && !p.standard) {                              // 9358
        setNtx(5);
        setProgress(P::Signoff);
    } else if (!(m_txEnabled && m_ntx == 3 && (p.msg + QLatin1Char(' ')).contains(QStringLiteral("73 ")))) {
        // just work them (9362); don't interrupt Tx3 transmissions
        if (m_tx.tx1Enabled) {
            setNtx(1);
            setProgress(P::Replying);
        } else {
            setNtx(2);
            setProgress(P::Report);
        }
    }

    // if we get here then we are reacting to the message (9375)
    if (m_autoReply) m_callingCq = m_progress == P::Calling;
    if (!shift) setRxFreqOut(frequency, u);

    if (isCallsign(hiscall) && (baseHis != partnerBase || baseHis != hiscall)) {   // 9400
        if (partnerBase != baseHis) m_dxGrid.clear();
        m_dxCall = hiscall;
    }
    if (isGrid(hisgrid)) {                                         // 9412
        if (m_dxGrid.left(4) != hisgrid) m_dxGrid = hisgrid;
    }

    if (doubleClicked) extractReport(p.msg, base, baseCallsign(m_dxCall), m_rptRcvd);   // 9421

    // FT8 / FT4 always take the report from this decode (9426-9441)
    m_report = qBound(-50, d.snr, 49);

    u.messagesChanged = regenerate().messagesChanged;              // 9443
    if (m_transmitting) u.restartTx = true;                        // 9446
    if (m_s.quickCall && doubleClicked) setTxEnabledInternal(true, u);   // 9450

    u.processed = true;
    return true;
}

// ---------------------------------------------------------------- auto_sequence

void Ft8QsoSequencer::autoSequence(const Ft8SeqDecode& d, int startTol, int stopTol, Ft8SeqUpdate& u)
{
    const Parsed p = parse(d);
    const QStringList& mw = p.words;
    const QString base = baseCall();
    const bool is73 = p.is73;
    if (!(mw.size() > 3 && (p.standard || is73))) return;           // 7500-7503

    const int df = d.hz;
    const bool withinTolerance = qAbs(m_rxFreq - df) <= startTol || qAbs(m_txFreq - df) <= startTol;
    const bool acceptable73 = is73 && m_progress >= P::RogerReport
        && ((p.standard
             && (mw.contains(base) || mw.contains(m_s.myCall) || mw.contains(m_dxCall)
                 || mw.contains(baseCallsign(m_dxCall)) || mw.contains(QStringLiteral("DE"))))
            || !p.standard);

    const QStringList w = p.msg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QString w2 = w.size() > 2 ? w.at(2) : QString();

    static const QRegularExpression cq(QStringLiteral("^(CQ|QRZ)"));
    // auto stop to avoid accidental QRM (7532-7540)
    if (m_txEnabled
        && (m_progress == P::Replying || (!m_tx.tx1Enabled && m_progress == P::Report))
        && qAbs(m_txFreq - df) <= stopTol
        && mw.at(2) != QLatin1String("DE")
        && !(mw.at(2).contains(cq) || mw.at(2).contains(base))
        && mw.at(3).contains(baseCallsign(m_dxCall))) {
        halt(u);
        return;
    }
    const bool sentFirst73 = m_sentFirst73 && m_txEnabled;         // 8181
    if (m_txEnabled && m_s.autoSeq
        && ((!m_callingCq && !sentFirst73
             && ((mw.at(2).contains(base) && mw.at(3).contains(baseCallsign(m_dxCall)))
                 || mw.at(1) == base
                 || (withinTolerance
                     && (acceptable73
                         || (QStringLiteral("DE") == mw.at(2) && w2.contains(baseCallsign(m_dxCall)))))))
            || (m_callingCq && m_autoReply
                && ((withinTolerance && QStringLiteral("DE") == mw.at(2)) || mw.at(2).contains(base))))) {
        Ft8SeqUpdate pu;
        processMessage(d, {}, false, pu);
        // merge: the caller sees everything the processing asked for
        u.processed = u.processed || pu.processed;
        u.enableTx = u.enableTx || pu.enableTx;
        u.disableTx = u.disableTx || pu.disableTx;
        u.restartTx = u.restartTx || pu.restartTx;
        u.messagesChanged = u.messagesChanged || pu.messagesChanged;
        if (pu.txFirst) u.txFirst = pu.txFirst;
        if (pu.txFreq) u.txFreq = pu.txFreq;
        if (pu.rxFreq) u.rxFreq = pu.rxFreq;
        if (pu.qsoComplete) u.qsoComplete = pu.qsoComplete;
    }
}

// 7436-7453: a report addressed to us, from the station we are working.
void Ft8QsoSequencer::captureReport(const Parsed& p)
{
    QString rpt;
    if (p.standard) extractReport(p.msg, baseCall(), baseCallsign(m_dxCall), rpt);
    const QString t = baseCallsign(m_dxCall);
    if (rpt.size()
        && (baseCall() == baseCallsign(p.call) || p.call == QLatin1String("DE"))
        && (t == p.deCall || m_dxCall == p.deCall || t.isEmpty()))
        m_rptRcvd = rpt;
}

// ---------------------------------------------------------------- inputs

Ft8SeqUpdate Ft8QsoSequencer::onDoubleClick(const Ft8SeqDecode& decode, Ft8SeqModifiers mod)
{
    Ft8SeqUpdate u;
    // 8898-8909
    processMessage(decode, mod, true, u);
    if (mod.alt) {                          // Alt: only the call goes in DX Call, Tx stops
        if (m_txEnabled) setTxEnabledInternal(false, u);
    }
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onUdpReply(const Ft8SeqDecode& decode, Ft8SeqModifiers mod)
{
    Ft8SeqUpdate u;
    static const QRegularExpression cq(QStringLiteral(R"(^(CQ |CQDX |QRZ ))"));
    const QString text = decode.message.trimmed();
    const bool accept = text.contains(cq) || (text + QLatin1Char(' ')).contains(QStringLiteral("73 "))
        || m_s.holdTxFreq;                                         // 13330
    processMessage(decode, mod, accept, u);
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onDecode(const Ft8SeqDecode& decode)
{
    Ft8SeqUpdate u;
    if (m_s.myCall.isEmpty()) return snapshot(u);
    const Parsed p = parse(decode);

    // "CQ: First": reply to the first caller (7018-7031)
    const QString text = QLatin1Char(' ') + p.msg + QLatin1Char(' ');
    if (m_txEnabled && m_callingCq && text.contains(QLatin1Char(' ') + m_s.myCall + QLatin1Char(' '))
        && m_s.call1st && decode.eligible && m_selectedSlot != decode.slotSeconds) {
        m_selectedSlot = decode.slotSeconds;
        if (processMessage(decode, {}, true, u)) {
            const QDateTime t = now();
            m_qsoOn = t.addSecs(-(m_ntx - 1) * int(trPeriod())
                                - int(std::fmod(double(t.time().second()), trPeriod())));   // 7026
        }
    }

    autoSequence(decode, 25, 50, u);                               // 7434
    captureReport(p);                                              // 7436
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onSelectTx(int n, bool now_)
{
    Ft8SeqUpdate u;
    if (n < 1 || n > 6) return snapshot(u);
    if (!now_) {                                                   // txrbN
        setNtx(n);
        return snapshot(u);
    }
    if (n == 1 && !m_tx.tx1Enabled) n = 2;                         // 8741
    switch (n) {                                                   // txbN, 8745-8812
    case 1: setNtx(1); setProgress(P::Replying); break;
    case 2: setNtx(2); setProgress(P::Report); break;
    case 3: setNtx(3); setProgress(P::RogerReport); break;
    case 4: setNtx(4); setProgress(P::Rogers); break;
    case 5: setNtx(5); setProgress(P::Signoff); break;
    case 6:
        m_ntx = 6;
        setProgress(P::Calling);
        setDateTimeQso(-1);
        break;
    }
    if (m_transmitting) u.restartTx = true;
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onEnableTx(bool on)
{
    Ft8SeqUpdate u;
    setTxEnabledInternal(on, u);
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onTxStarted()
{
    Ft8SeqUpdate u;
    // "Calling CQ forces Call 1st" (8542-8546)
    if ((m_ntx == 6 || m_ntx == 7) && m_s.forceCall1st && !m_s.call1st) {
        m_s.autoSeq = true;
        m_s.call1st = true;
        u.autoSeqForcedOn = true;
    }
    m_transmitting = true;
    const QString cur = txMessage();
    static const QRegularExpression cq(QStringLiteral(R"(^(CQ|QRZ) )"));
    m_callingCq = m_ntx == 6 || cur.contains(cq);                  // 8079

    m_lastMessage = m_currentMessage;                              // 7909-7914
    m_currentMessage = cur;
    const bool is73 = is73Message(cur);                            // 8105
    m_sentFirst73 = is73 && !is73Message(m_lastMessage);           // 8106

    // our report, from the message just sent (8154-8178)
    const QStringList parts = cur.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (m_ntx < 6 && parts.size() >= 3
        && (stripBrackets(parts[1]) == m_s.myCall || stripBrackets(parts[1]) == baseCall())) {
        bool ok = false;
        const int i1 = parts[2].toInt(&ok);
        if (ok && i1 >= -50 && i1 < 50) {
            m_rptSent = parts[2];
        } else if (parts[2].left(1) == QLatin1String("R")) {
            const int i2 = parts[2].mid(1).toInt(&ok);
            if (ok && i2 >= -50 && i2 < 50) m_rptSent = parts[2].mid(1);
        }
    }

    if (m_sentFirst73 || (is73 && m_progress == P::Calling)) {     // 8108
        if (m_progress != P::Calling) emitQsoComplete(u);          // 8112: the caller prompts / logs
        if (m_s.autoSeq) setTxEnabledInternal(false, u);           // cease_auto_Tx_after_QSO
    }
    if (is73 && (m_s.disableTxOn73 || m_s.autoSeq)) {              // 8125-8143
        setTxEnabledInternal(false, u);
        if (m_s.autoSeq) {
            setNtx(6);
            setProgress(P::Calling);
        }
    }
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onTxFinished()
{
    m_transmitting = false;
    return snapshot({});
}

Ft8SeqUpdate Ft8QsoSequencer::onHalt()
{
    Ft8SeqUpdate u;
    halt(u);
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onGenerateStdMsgs()
{
    Ft8SeqUpdate u = regenerate();
    if (!m_dxCall.isEmpty()) setNtx(m_tx.tx1Enabled ? 1 : 2);      // 10506-10511
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onClearDx()
{
    Ft8SeqUpdate u;
    if (m_progress != P::Calling) setTxEnabledInternal(false, u);  // 9810
    clearDx();
    u.messagesChanged = true;
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onAbortQso()
{
    Ft8SeqUpdate u;
    halt(u);                                                       // Esc: stopTx first (3994)
    clearDx();
    setNtx(6);                                                     // 9538
    u.messagesChanged = true;
    return snapshot(u);
}

} // namespace AetherSDR

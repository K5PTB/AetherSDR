// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8QsoSequencer.h"

#include "core/MaidenheadLocator.h"

#include <QRandomGenerator>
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
    // is "call call [grid | report | R report | RRR | RR73 | 73]", or one of the contest exchanges
    // ("call call [R] 6A WI", "call call [R] 579 NJ", "call call R grid"), optionally behind "TU; ".
    QString m = stripBrackets(message.trimmed());
    if (m.left(4) == QLatin1String("TU; ")) m = m.mid(4);
    const auto match = tokensRe().match(m);
    if (match.hasMatch() && match.capturedLength() == m.size() && !match.captured(QStringLiteral("word2")).isEmpty()
        && match.captured(QStringLiteral("word4")).isEmpty()) {
        const QString w3 = match.captured(QStringLiteral("word3"));
        static const QRegularExpression ok(
            QStringLiteral(R"(^(RRR|RR73|73|R?[-+][0-9]{2}|(?!RR73)[A-R]{2}[0-9]{2})$)"));
        if (w3.isEmpty() || ok.match(w3).hasMatch()) return true;
    }
    // The activities' exchanges: Field Day "6A SNJ", FT Roundup "579 NJ" / "579 0001", the grid after R, and
    // EU VHF "570001 JO65AB" (its calls are in brackets in WSJT-X's text).
    static const QRegularExpression contest(QStringLiteral(
        R"(^(?:(?:CQ|DE|QRZ)(?: ?DX| [A-Z]{1,4}| \d{3})|[A-Z0-9/]+) [A-Z0-9/]+ )"
        R"((?:R )?(?:\d{1,2}[A-F] [A-Z]{2,3}|5[2-9]9 (?:[A-Z]{2,3}|\d{4})|(?!RR73)[A-R]{2}[0-9]{2}|)"
        R"(5[0-9]{5} [A-R]{2}[0-9]{2}[A-X]{2})$)"));
    return contest.match(m).hasMatch();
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
    // A change of mode, My Call or activity, or Wait features turned off, clears the Reply arm (condition 2).
    if (settings.ft4 != m_s.ft4 || settings.myCall.trimmed().toUpper() != m_s.myCall.trimmed().toUpper()
        || settings.specOp != m_s.specOp || !settings.waitFeatures) {
        disarmReply();
    }
    m_s = settings;
    // "Call 1st" and the respond combo are one setting.
    if (m_s.respond == Ft8Respond::None && m_s.call1st) m_s.respond = Ft8Respond::First;
    m_s.call1st = m_s.respond == Ft8Respond::First;
    if (!m_s.ft4) m_bestSpArmed = false;                // the button is FT4's (1319, 10790)
}

void Ft8QsoSequencer::setDxCall(const QString& call)
{
    const QString c = call.trimmed().toUpper();
    if (c != m_dxCall) disarmReply();                      // the arm was for the station that was there
    m_dxCall = c;
}

void Ft8QsoSequencer::setTxText(int n, const QString& text)
{
    if (n >= 1 && n <= 6) m_tx.tx[n - 1] = text;
}

void Ft8QsoSequencer::setTxEnabled(bool on)
{
    m_txEnabled = on;
}

// "Hound transmits only Tx1 or Tx3" (7888-7892).
int Ft8QsoSequencer::effectiveNtx() const
{
    if (m_s.specOp == Ft8SpecOp::Hound && m_ntx != 3) return 1;
    return m_ntx;
}

QString Ft8QsoSequencer::txMessage() const
{
    const int n = effectiveNtx();
    if (n < 1 || n > 6) return {};
    return m_tx.tx[n - 1];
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
    u.pounce = pounceActive();
    u.waitCall = m_waitCall;
    u.bestSp = m_bestSpArmed;
    u.reply = m_replyArmed;
    u.replyArmable = replyArmable();
    return u;
}

// `pounce` goes false 3 s after a pick armed Enable Tx (3789) and 2 s after the Log QSO dialog opened (10608).
bool Ft8QsoSequencer::pounceActive() const
{
    return m_pounce && !(m_pounceEnds.isValid() && now() >= m_pounceEnds);
}

// The "reset points" blocks (3794-3804 and eleven more).
void Ft8QsoSequencer::resetPoints()
{
    m_maxDist = 0;
    m_maxDb = -28;
    m_minDb = 99;
}

// stopWRTimer.stop(); stopWCTimer.stop().
void Ft8QsoSequencer::stopWaitTimers()
{
    m_replyEnds = QDateTime();
    m_callEnds = QDateTime();
}

// m_dateTimeQSOOn after a pick (7026, 7060, ...).
void Ft8QsoSequencer::markQsoStart()
{
    const QDateTime t = now();
    m_qsoOn = t.addSecs(-(m_ntx - 1) * int(trPeriod()) - int(std::fmod(double(t.time().second()), trPeriod())));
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
        // 9658-9666: FT4 FT Roundup, a double-click within 15 s of our last over and 3 s of an RR73.
        if (m_doubleClicking && m_s.ft4 && m_s.specOp == Ft8SpecOp::Rtty && m_sentTx3.isValid() && m_rcvdRr73.isValid())
            in.tuMessage = m_sentTx3.secsTo(now()) < 15 && m_rcvdRr73.secsTo(now()) < 3;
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
    if (on != m_txEnabled) disarmReply();               // the arm is used up, or the session it waited after ended
    m_replyEnds = QDateTime();                          // stopWRTimer.stop() (3779)
    m_autoOn = now();                                   // m_tAutoOn (3817), on or off
    if (on) {
        if (!m_txEnabled) u.enableTx = true;
        m_txEnabled = true;
        if (m_pounce) m_pounceEnds = now().addMSecs(3000);   // "ensure to select only CQ messages" (3789)
        if (m_s.respond != Ft8Respond::None && m_progress == P::Calling) {
            m_autoReply = false;        // ready for next
            m_callingCq = true;         // allows tail-enders to be picked up
        }
        houndTxFreq(u);
    } else {
        if (m_waitCall) {               // 3780-3784: Wait & Call goes off with Enable Tx
            m_callEnds = QDateTime();
            m_waitCall = false;
            m_noWaitAndCall = false;
        }
        if (m_txEnabled) u.disableTx = true;
        m_txEnabled = false;
        m_callingCq = false;
        m_pounce = false;
        m_pounceEnds = QDateTime();
        resetPoints();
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
    disarmReply();
    // 12295-12315: Wait & Call off, the time-outs stopped, the points and the pounce reset.
    stopWaitTimers();
    m_waitCall = false;
    m_noWaitAndCall = false;
    m_pounce = false;
    m_pounceEnds = QDateTime();
    resetPoints();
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
    resetPoints();                      // 9816
    regenerate();
    if (m_s.specOp == Ft8SpecOp::Hound) {   // 9831-9836: a Hound goes back to Tx1, and is calling
        setNtx(1);
        setProgress(P::Calling);
    }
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
    if (Ft8Contest::isContest(m_s.specOp)) {
        const Ft8Contest::LogFields f = Ft8Contest::logFields(m_s.specOp, m_s.myGrid, m_dxGrid, m_xSent, m_xRcvd,
                                                              m_rptSent, m_rptRcvd, m_s.zz00);
        c.xSent = f.xSent;
        c.xRcvd = f.xRcvd;
        c.rptSent = f.rptSent;
        c.rptRcvd = f.rptRcvd;
        c.dxGrid = f.hisGrid;
    }
    return c;
}

// ---------------------------------------------------------------- processMessage

bool Ft8QsoSequencer::processMessage(const Ft8SeqDecode& d, Ft8SeqModifiers mod,
                                     bool doubleClicked, Ft8SeqUpdate& u)
{
    const bool shift = mod.shift;
    const bool ctrl = mod.ctrl;
    const Parsed p = parse(d);
    if (m_s.specOp == Ft8SpecOp::Hound && houndWrongSlot(d)) return false;   // 8848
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
    if (m_s.specOp == Ft8SpecOp::Hound) m_txFirst = false;         // 8965: a Hound must not transmit first
    u.txFirst = m_txFirst;

    if (p.words.size() < 3) return false;                         // 8967

    QString hiscall = p.deCall;
    QString hisgrid = p.grid;
    const Ft8SpecOp op = m_s.specOp;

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
    const int nw = w.size();
    if (nw >= 4) {                                                 // 8994-9001: an EU VHF exchange names the caller
        if (p.words.size() < 4) return false;
        const int n = w.at(nw - 2).toInt();
        if (n >= 520001 && n <= 592047) {
            hiscall = w.at(1);
            hisgrid = w.at(nw - 1);
        }
    }
    const bool is73 = p.is73;
    if (!is73 && !p.standard && !p.raw.contains(QLatin1Char('<'))) return false;   // 9004
    // 9014-9021: ignore calls by other hounds ("R+-nn" never matches a real report, so this is dead code in
    // WSJT-X 3.0.2; ported as it is).
    if (m_s.specOp == Ft8SpecOp::Hound) {
        static const QRegularExpression houndsReport(QStringLiteral(R"(R\+-[0-9]+)"));
        for (int i = 1; i < p.words.size(); ++i)
            if (houndsReport.match(p.words.at(i)).hasMatch()) return false;
    }

    QString firstcall = p.call;                                    // 9021
    if (firstcall.length() >= 4 && firstcall.left(3) == QLatin1String("CQ ")) firstcall = QStringLiteral("CQ");
    // The Tx offset follows the station unless it is calling us (9022-9037)
    if ((isCallsign(firstcall) && firstcall != m_s.myCall && firstcall != base
         && firstcall != QLatin1String("DE"))
        || firstcall == QLatin1String("CQ") || firstcall == QLatin1String("QRZ") || ctrl || shift) {
        // 9032: a Hound never follows the Fox (FT8) with its Tx offset
        if (m_s.specOp != Ft8SpecOp::Hound && (!m_s.holdTxFreq || shift || ctrl)) setTxFreqOut(frequency, u);
    }

    const QString partnerBase = baseCallsign(m_dxCall);            // 9040
    const QString baseHis = baseCallsign(hiscall);

    const QString dtext = padded;                                  // 9043-9051
    const auto sp = [](const QString& s) { return QLatin1Char(' ') + s + QLatin1Char(' '); };
    const bool forMe = dtext.contains(sp(base)) || dtext.contains(QLatin1Char('/') + base + QLatin1Char(' '))
        || dtext.contains(QLatin1Char(' ') + base + QLatin1Char('/')) || firstcall == QLatin1String("DE");

    if (forMe) {
        const QStringList& mw = p.words;
        // 9054-9101: what the exchange of an activity looks like. `t` is the message's words with the brackets
        // (WSJT-X's t also holds the five columns before the message, so its n-2 is our size-2).
        QString w2;
        if (nw >= 3) w2 = w.at(2);
        int nrpt = w2.toInt();
        QString w34;
        if (nw >= 4) {
            nrpt = w.at(nw - 2).toInt();
            w34 = w.at(nw - 1);
        }
        const bool bRtty = nrpt >= 529 && nrpt <= 599;
        const bool bEuVhfW2 = nrpt >= 520001 && nrpt <= 594000;
        if (bEuVhfW2 && op != Ft8SpecOp::EuVhf)
            u.activityHint = QObject::tr("Should you switch to EU VHF Contest mode? Select it on the Special "
                                         "Operating Activity page of the settings.");
        const QStringList t = p.raw.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const int n = int(t.size());
        QString t0 = n >= 2 ? t.at(n - 2) : QString();
        const QString t1 = t0.right(1);
        bool bFieldDay = n >= 4 && t1 >= QLatin1String("A") && t1 <= QLatin1String("F") && t0.size() <= 3;
        QString t0Num = t0;
        if (t0Num.remove(t1).toInt() < 1) bFieldDay = false;
        if (bFieldDay) {
            m_xRcvd = t.at(n - 2) + QLatin1Char(' ') + t.at(n - 1);
            t0 = t.at(n - 3);
        }
        if (bFieldDay && op != Ft8SpecOp::FieldDay)
            u.activityHint = QObject::tr("Should you switch to ARRL Field Day mode? Select it on the Special "
                                         "Operating Activity page of the settings.");
        if (bRtty && op != Ft8SpecOp::Rtty)
            u.activityHint = QObject::tr("Should you switch to FT Roundup mode? Select it on the Special "
                                         "Operating Activity page of the settings.");
        // 9098: double-clicking a message with an unknown hashed call would crash WSJT-X's exchange code
        if ((op == Ft8SpecOp::EuVhf || op == Ft8SpecOp::Rtty || op == Ft8SpecOp::FieldDay)
            && p.raw.contains(QStringLiteral("<...>")))
            return false;
        if (op == Ft8SpecOp::EuVhf && mw.value(2).contains(base) && !mw.value(3).contains(partnerBase) && !doubleClicked)
            return false;                                          // 9101: only the station we are working
        if (mw.size() > 4                                          // 9094
            && (mw.at(2).contains(base) || mw.at(2) == QLatin1String("DE"))
            && (mw.at(3).contains(partnerBase) || doubleClicked || bEuVhfW2 || m_progress == P::Calling)) {
            if (isGrid(mw.at(4)) && op != Ft8SpecOp::EuVhf) {      // 9111
                if (op == Ft8SpecOp::NaVhf || op == Ft8SpecOp::WwDigi || op == Ft8SpecOp::ArrlDigi) {
                    setNtx(3);                                     // 9112-9116: the exchange is the grid, send Tx3 at once
                    setProgress(P::RogerReport);
                } else {
                    setNtx(2);
                    setProgress(P::Report);
                }
            } else if (isGrid(w34) && op == Ft8SpecOp::EuVhf) {    // 9138: EU VHF
                if (nrpt == 0) {
                    setNtx(2);
                    setProgress(P::Report);
                } else if (w2 == QLatin1String("R")) {
                    setNtx(4);
                    setProgress(P::Rogers);
                } else {
                    setNtx(3);
                    setProgress(P::RogerReport);
                }
            } else if (op == Ft8SpecOp::Rtty && bRtty) {           // 9152
                if (w2 == QLatin1String("R")) {
                    setNtx(4);
                    setProgress(P::Rogers);
                } else {
                    setNtx(3);
                    setProgress(P::RogerReport);
                }
                m_xRcvd = t.at(n - 2) + QLatin1Char(' ') + t.at(n - 1);
            } else if (op == Ft8SpecOp::FieldDay && bFieldDay) {   // 9161
                if (t0 == QLatin1String("R")) {
                    setNtx(4);
                    setProgress(P::Rogers);
                } else {
                    setNtx(3);
                    setProgress(P::RogerReport);
                }
            } else {                                               // 9164: no grid on the end
                const QString word3 = mw.at(4);
                const int word3AsNumber = word3.toInt();
                if (word3 == QLatin1String("RRR")
                    || (word3AsNumber == 73 && m_progress == P::Rogers)
                    || word3 == QLatin1String("RR73")
                    || (word3 == QLatin1String("R") && m_progress != P::Report)) {
                    if (m_s.ft4 && word3 == QLatin1String("RR73")) m_rcvdRr73 = now();   // 9176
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
                    if (op == Ft8SpecOp::Rtty) {                   // 9256-9260
                        const int nRpt = t.at(n - 2).toInt();
                        if (nRpt >= 529 && nRpt <= 599) m_xRcvd = t.at(n - 2) + QLatin1Char(' ') + t.at(n - 1);
                    }
                } else {                                           // 9262: m_QSOProgress >= CALLING is always true
                    if ((word3AsNumber >= -50 && word3AsNumber <= 49)
                        || (word3AsNumber >= 529 && word3AsNumber <= 599)) {
                        if (op == Ft8SpecOp::EuVhf || op == Ft8SpecOp::FieldDay || op == Ft8SpecOp::Rtty) {   // 9267-9273
                            setNtx(2);
                            setProgress(P::Report);
                        } else if (word3.startsWith(QStringLiteral("R-")) || word3.startsWith(QStringLiteral("R+"))) {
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

    m_doubleClicking = doubleClicked;
    u.messagesChanged = regenerate().messagesChanged;              // 9443
    m_doubleClicking = false;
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
    // 7519-7531: an EU VHF exchange addressed to us is kept as the exchange received, whatever else happens.
    int nrpt = 0;
    if (w.size() > 3) {
        nrpt = w2.toInt();
        if (w2 == QLatin1String("R")) nrpt = w.at(3).toInt();
    }
    const bool bEuVhf = nrpt >= 520001 && nrpt <= 594000;
    if (bEuVhf && p.raw.contains(QLatin1Char('<') + m_s.myCall + QStringLiteral("> ")))
        m_xRcvd = p.raw.trimmed().right(13);

    static const QRegularExpression cq(QStringLiteral("^(CQ|QRZ)"));
    // auto stop to avoid accidental QRM (7532-7540)
    if (m_txEnabled
        && (m_progress == P::Replying || (!m_tx.tx1Enabled && m_progress == P::Report))
        && qAbs(m_txFreq - df) <= stopTol
        && mw.at(2) != QLatin1String("DE")
        && !(mw.at(2).contains(cq) || mw.at(2).contains(base))
        && mw.at(3).contains(baseCallsign(m_dxCall))) {
        halt(u);
        // WSJT-X stops silently; here the operator is told it was not their Halt (T3, 2026-12-12).
        u.haltReason = QStringLiteral("Stopped: %1 answered %2 on your Tx frequency").arg(mw.at(3), mw.at(2));
        return;
    }
    const bool sentFirst73 = m_sentFirst73 && m_txEnabled;         // 8181
    if (m_txEnabled && m_s.autoSeq
        && ((!m_callingCq && !sentFirst73
             && ((mw.at(2).contains(base) && (mw.at(3).contains(baseCallsign(m_dxCall)) || bEuVhf))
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

// ---------------------------------------------------------------- Wait & Reply / Wait & Call

// readFromStdout 6426-6462, ahead of the filters (so a filtered decode still counts): Wait & Call stops when
// the station calls us, Wait & Reply answers a station that calls us while Enable Tx is off, Wait & Call calls
// the DX Call when it sends CQ or signs off.
void Ft8QsoSequencer::waitFeaturesFor(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u)
{
    const QString text = QLatin1Char(' ') + p.msg + QLatin1Char(' ');
    const QString his = m_dxCall;
    if (his.isEmpty()) return;
    const bool toHim = text.contains(QLatin1Char(' ') + m_s.myCall + QLatin1Char(' ') + his);
    if (m_waitCall && toHim) {                                     // 6427-6431
        m_callEnds = QDateTime();
        m_waitCall = false;
        m_noWaitAndCall = false;
    }
    // A decode the automation bridge injected can never arm Enable Tx from nothing.
    if (d.simulated || !m_s.waitFeatures) return;

    // Wait & Reply (6438-6447), only while the Reply button's arm is in force (m_replyArmed). A Hound ignores a
    // station calling in the other slot (6438; processMessage says the same, 8848).
    if (m_s.specOp == Ft8SpecOp::Hound && houndWrongSlot(d)) return;
    if (toHim && !(p.msg + QLatin1Char(' ')).contains(QStringLiteral("73 ")) && !m_txEnabled && m_replyArmed) {
        if (processMessage(d, {}, true, u)) {
            setTxEnabledInternal(true, u);
            m_replyEnds = now().addMSecs(qint64(8000.0 * trPeriod()));   // Wait & Reply Tx max 8 * TRperiod
        }
    }

    // Wait & Call (6451-6463)
    if (m_waitCall && m_s.autoSeq && !m_noWaitAndCall
        && (text.contains(QStringLiteral("CQ ") + his) || text.contains(QStringLiteral("CQ DX ") + his)
            || text.contains(his + QStringLiteral(" RR73")) || text.contains(his + QStringLiteral(" RRR"))
            || text.contains(his + QStringLiteral(" 73")))) {
        if (processMessage(d, {}, true, u)) {
            setTxEnabledInternal(true, u);
            m_noWaitAndCall = true;
            m_callEnds = now().addMSecs(qint64(6200.0 * trPeriod()));    // Wait & Call Tx max 6 * TRperiod
        }
    }
}

// ---------------------------------------------------------------- the respond picks

// 7018-7125. `pounce` is the right-click on Enable Tx; with Enable Tx on, only a caller (a message with our call
// while we call CQ) is picked.
void Ft8QsoSequencer::pickRespond(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u)
{
    if (m_s.respond == Ft8Respond::None || !m_s.autoSeq) return;   // the combo is only shown with Auto Seq (14094)
    const bool pounce = pounceActive();
    const bool filtered = !d.eligible;
    // IgnoreB4 only counts while Enable Tx or pounce is on (2995, 6819)
    const bool ignored = d.ignored || (d.ignoredWorkedBand && (pounce || m_txEnabled));
    const QString text = QLatin1Char(' ') + p.msg + QLatin1Char(' ');
    const bool cqText = text.contains(QStringLiteral(" CQ "));
    const bool toMe = text.contains(QLatin1Char(' ') + m_s.myCall + QLatin1Char(' '));
    // (pounce && " CQ " && Wait features): never from a simulated decode
    const bool pounceCq = pounce && cqText && m_s.waitFeatures && !d.simulated;
    const bool callerToMe = m_callingCq && toMe && !(p.msg + QLatin1Char(' ')).contains(QStringLiteral("73 "));

    switch (m_s.respond) {
    case Ft8Respond::First:                                        // 7020-7032
        if ((pounceCq || (m_txEnabled && m_callingCq && toMe)) && !ignored && !filtered
            && m_selectedSlot != d.slotSeconds) {
            m_selectedSlot = d.slotSeconds;
            applyPick(d, p, pounce, true, u);
        }
        break;
    case Ft8Respond::MaxDist: {                                    // 7035-7069
        if (!(pounce || m_txEnabled)) break;
        const bool hasGrid = isGrid(p.grid);
        if (filtered || ignored || !(hasGrid || m_callingCq) || !((pounceCq && !d.loggedBefore) || callerToMe)) break;
        int points = 1;                                            // no grid, or none of ours: one point
        double km = 0, bearing = 0;
        if (hasGrid && MaidenheadLocator::gridDistance(m_s.myGrid, p.grid, km, bearing)) points = int(std::lround(km));
        if (points > m_maxDist) {
            m_maxDist = points;
            applyPick(d, p, pounce, false, u);
        }
        break;
    }
    case Ft8Respond::MaxDb:                                        // 7072-7101
        if (!(pounce || m_txEnabled)) break;
        if (!filtered && !ignored && ((pounceCq && !d.loggedBefore) || callerToMe) && d.snr > m_maxDb) {
            m_maxDb = d.snr;
            applyPick(d, p, pounce, false, u);
        }
        break;
    case Ft8Respond::MinDb:                                        // 7104-7125
        if (!(pounce || m_txEnabled)) break;
        if (!filtered && !ignored && ((pounceCq && !d.loggedBefore) || callerToMe) && d.snr < m_minDb) {
            m_minDb = d.snr;
            applyPick(d, p, pounce, false, u);
        }
        break;
    case Ft8Respond::None:
        break;
    }
}

// What every pick does once it has won: Enable Tx on and the message processed as a double-click would (with
// no arming at all if the message was not acted on), the 6.2 period timer of a pounce, then for the Max / Min
// picks the DX Call, the report, the Rx offset and the QSO start set again (7060-7068).
void Ft8QsoSequencer::applyPick(const Ft8SeqDecode& d, const Parsed& p, bool viaPounce, bool first, Ft8SeqUpdate& u)
{
    const bool wasArmed = m_txEnabled;
    setTxEnabledInternal(true, u);                                 // auto_tx_mode(true)
    const bool processed = processMessage(d, {}, true, u);         // m_bDoubleClicked = true
    if (!processed && !wasArmed) {
        // Nothing was acted on, so nothing is armed (WSJT-X arms regardless).
        m_txEnabled = false;
        u.enableTx = false;
        m_callingCq = false;
    }
    if (first) {
        if (processed) markQsoStart();                             // 7026
    } else {
        if (!p.deCall.isEmpty() && m_dxCall != p.deCall) {         // dxCallEntry->setText(deCall)
            m_dxCall = p.deCall;
            m_dxGrid.clear();
        }
        m_report = qBound(-50, d.snr, 49);                         // genStdMsgs(snr)
        u.messagesChanged = regenerate().messagesChanged || u.messagesChanged;
        setRxFreqOut(d.hz, u);
        markQsoStart();
    }
    if (viaPounce) m_callEnds = now().addMSecs(qint64(6200.0 * trPeriod()));   // Tx max 6 * TRperiod
}

// Best S+P (7243-7262), FT4 only: the first CQ that is a new call on the band, then a new DXCC, is answered.
void Ft8QsoSequencer::bestSpFor(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u)
{
    (void)p;
    if (!m_bestSpArmed || !m_s.ft4 || m_progress != P::Calling || d.simulated) return;
    const bool ignored = d.ignored || (d.ignoredWorkedBand && (pounceActive() || m_txEnabled));
    if (ignored || !d.eligible || d.highlightKey.isEmpty()) return;
    // Both tests read the same priority, so at most one runs. Both ask only what the last pick was, as WSJT-X
    // does: a new call on the band can replace a new DXCC picked earlier in the period.
    if (d.highlightKey == QLatin1String("callBand") && m_bestPriority != QLatin1String("callBand")
        && m_bestPriority != QLatin1String("multiplier")) {
        m_bestPriority = QStringLiteral("callBand");
        processMessage(d, {}, true, u);
    } else if (d.highlightKey == QLatin1String("dxcc") && m_bestPriority != QLatin1String("dxcc")
               && m_bestPriority != QLatin1String("multiplier")) {
        m_bestPriority = QStringLiteral("dxcc");
        processMessage(d, {}, true, u);
    }
}

Ft8SeqUpdate Ft8QsoSequencer::onDecode(const Ft8SeqDecode& decode)
{
    Ft8SeqUpdate u;
    if (m_s.myCall.isEmpty()) return snapshot(u);
    const Parsed p = parse(decode);
    if (decode.slotSeconds != m_bestSlot) {                        // m_BestCQpriority is cleared as a decode starts (5475)
        m_bestSlot = decode.slotSeconds;
        m_bestPriority.clear();
    }

    waitFeaturesFor(decode, p, u);                                 // 6426-6463, before the filters
    if (decode.listDropped) return snapshot(u);                    // 6522 and three more: `return`

    // A decode the lists filter resets a pounce's best scores (2706-2716 and three more)
    if (decode.listFiltered && pounceActive()
        && (m_s.respond == Ft8Respond::MaxDist || m_s.respond == Ft8Respond::MaxDb || m_s.respond == Ft8Respond::MinDb))
        resetPoints();

    pickRespond(decode, p, u);                                     // 7018-7125
    bestSpFor(decode, p, u);                                       // 7243

    if (m_s.specOp == Ft8SpecOp::Hound)
        houndDecode(decode, p, u);                                 // 7385-7428
    else
        autoSequence(decode, 25, 50, u);                           // 7434: not for a Hound (7431)
    captureReport(p);                                              // 7436
    return snapshot(u);
}

// ---------------------------------------------------------------- Wait buttons and the clock

Ft8SeqUpdate Ft8QsoSequencer::onDxCallButton(bool checked)
{
    Ft8SeqUpdate u;
    // 10096-10104: FT8 and FT4 only (the other modes are not here), with Auto Seq and a DX Call, and with no
    // activity but a Hound (which needs no DX Call to switch it on: 10098). statusChanged() (4216) cancels it
    // under any other activity.
    const bool allowed = m_s.specOp == Ft8SpecOp::None || m_s.specOp == Ft8SpecOp::Hound;
    const bool noCallNeeded = m_s.specOp == Ft8SpecOp::Hound && !m_s.ft4;
    m_waitCall = checked && allowed && m_s.autoSeq && (!m_dxCall.isEmpty() || noCallNeeded);
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onDxCallButtonRightClick()
{
    Ft8SeqUpdate u = onClearDx();                                  // clearDX (10161)
    m_dxGrid.clear();
    resetPoints();
    u.messagesChanged = regenerate(true).messagesChanged || u.messagesChanged;
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onPounceToggle()
{
    Ft8SeqUpdate u;
    if (m_s.respond == Ft8Respond::None) return snapshot(u);       // 10228
    if (!pounceActive() && !m_txEnabled && m_s.waitFeatures) {
        m_pounce = true;
        m_pounceEnds = QDateTime();
        stopWaitTimers();
    } else {
        m_pounce = false;
        m_pounceEnds = QDateTime();
    }
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onBestSp()
{
    Ft8SeqUpdate u;
    if (!m_s.ft4) return snapshot(u);                              // the button and Alt+B are FT4's (1319, 3880)
    m_bestSpArmed = !m_bestSpArmed;
    if (m_bestSpArmed) m_bestSpStart = now();
    return snapshot(u);
}

bool Ft8QsoSequencer::replyArmable() const
{
    const bool hound = m_s.specOp == Ft8SpecOp::Hound;
    return !m_txEnabled && m_s.waitFeatures && !m_s.myCall.isEmpty() && m_s.specOp != Ft8SpecOp::Fox
        && (!m_dxCall.isEmpty() || hound);
}

void Ft8QsoSequencer::disarmReply()
{
    m_replyArmed = false;
    m_replyArmEnds = QDateTime();
}

Ft8SeqUpdate Ft8QsoSequencer::onReplyButton(bool armed)
{
    Ft8SeqUpdate u;
    if (armed && replyArmable()) {
        m_replyArmed = true;
        m_replyArmEnds = now().addSecs(60 * qMax(1, m_s.replyWaitMinutes));
    } else {
        disarmReply();
    }
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onTick()
{
    Ft8SeqUpdate u;
    const QDateTime t = now();
    if (m_pounce && m_pounceEnds.isValid() && t >= m_pounceEnds) {
        m_pounce = false;
        m_pounceEnds = QDateTime();
    }
    if (m_replyArmed && m_replyArmEnds.isValid() && t >= m_replyArmEnds) disarmReply();   // the arm lapsed unused
    if (m_replyEnds.isValid() && t >= m_replyEnds) {               // stopWRTimeout (4569)
        m_replyEnds = QDateTime();
        setTxEnabledInternal(false, u);
    }
    if (m_callEnds.isValid() && t >= m_callEnds) {                 // stopWCTimeout (4574)
        m_callEnds = QDateTime();
        if (m_waitCall) {
            m_waitCall = false;
            setTxEnabledInternal(false, u);
        }
        m_noWaitAndCall = false;
    }
    if (m_bestSpArmed && m_bestSpStart.secsTo(t) >= 120) m_bestSpArmed = false;   // 8488
    // 8321-8336: a Hound keeps calling the Fox only while Enable Tx was clicked within the last five minutes.
    if (m_s.specOp == Ft8SpecOp::Hound && m_ntx == 1 && m_txEnabled && m_autoOn.isValid()
        && m_autoOn.secsTo(t) >= 300) {
        setTxEnabledInternal(false, u);
        u.houndWatchdog = true;
    }
    return snapshot(u);
}

Ft8SeqUpdate Ft8QsoSequencer::onLogQsoOpened()
{
    Ft8SeqUpdate u;
    if (m_s.respond != Ft8Respond::None) resetPoints();            // 10598
    if (m_pounce) m_pounceEnds = now().addMSecs(2000);             // 10608
    stopWaitTimers();                                              // 10615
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
    if (m_s.specOp == Ft8SpecOp::Hound) {
        if (m_ntx != 3) setNtx(1);                                 // 7888-7892: Tx1 or Tx3 only
        if (m_nSentFoxRrpt == 1) m_nSentFoxRrpt = 2;               // 7837-7839
    }
    // "Calling CQ forces Call 1st" (8542-8546)
    // Only when the respond combo says "CQ: None": another pick is left alone.
    if ((m_ntx == 6 || m_ntx == 7) && m_s.forceCall1st && m_s.respond == Ft8Respond::None) {
        m_s.autoSeq = true;
        m_s.respond = Ft8Respond::First;
        m_s.call1st = true;
        u.autoSeqForcedOn = true;
    }
    if (m_s.ft4 && m_bestSpArmed) {                                // 7893: Best S+P is spent when an over starts
        m_bestPriority.clear();
        m_bestSpArmed = false;
    }
    m_transmitting = true;
    if (m_s.ft4) m_sentTx3 = now();                                // 12673: any FT4 over (the name is WSJT-X's)
    // 8055-8066: the exchange being sent, read from the Tx2 box
    if (m_s.specOp == Ft8SpecOp::EuVhf) {
        if (m_ntx == 2) m_xSent = m_tx.tx[1].right(13);
        if (m_ntx == 3) m_xSent = m_tx.tx[2].right(13);
    }
    if (m_s.specOp == Ft8SpecOp::FieldDay || m_s.specOp == Ft8SpecOp::Rtty) {
        if (m_ntx == 2 || m_ntx == 3) {
            const QStringList t = m_tx.tx[1].split(QLatin1Char(' '), Qt::SkipEmptyParts);
            const int n = int(t.size());
            if (n > 3) m_xSent = t.at(n - 2) + QLatin1Char(' ') + t.at(n - 1);
        }
    }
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
    Ft8SeqUpdate u;
    m_transmitting = false;
    if (m_s.specOp == Ft8SpecOp::Hound) houndTxFreq(u);
    return snapshot(u);
}

// ---------------------------------------------------------------- Hound

// "Ignore stations calling in the wrong time slot" (6438, 7421, 8848): the Fox transmits in the first and third
// quarter of the minute (:00 and :30), the Hounds in the other two.
bool Ft8QsoSequencer::houndWrongSlot(const Ft8SeqDecode& d) const
{
    const int second = int(d.slotSeconds % 60);
    return second == 15 || second == 45;
}

int Ft8QsoSequencer::houndWatchdogMinutes() const
{
    if (m_s.specOp != Ft8SpecOp::Hound || m_ntx != 1 || !m_txEnabled || !m_autoOn.isValid()) return -1;
    const qint64 t = m_autoOn.secsTo(now());
    if (t >= 240 && t < 300) return 1;                             // 8329-8331
    if (t >= 180 && t < 240) return 2;                             // 8325-8327
    return -1;
}

// The Tx offset a Hound uses (7811-7840, at the start of an over; here between overs and when Enable Tx goes on,
// so the engine reads it before the key): below 999 Hz with anything but Tx3 it moves to a random 1000-2998 Hz
// ("the Fox listens below 1000 Hz"), and a Tx3 sent a second time moves 300 Hz off the Fox's frequency (down from
// above 600 Hz, so it stays below 900 Hz).
void Ft8QsoSequencer::houndTxFreq(Ft8SeqUpdate& u)
{
    if (m_s.specOp != Ft8SpecOp::Hound || m_tuning) return;
    if (m_txEnabled && m_txFreq < 999 && m_ntx != 3) {
        const int hz = m_random ? m_random(1000, 2999) : int(QRandomGenerator::global()->bounded(1000, 2999));
        setTxFreqOut(hz, u);
    }
    if (m_nSentFoxRrpt == 2 && m_ntx == 3) {
        int hz = m_nFoxFreq + 300;
        if (m_nFoxFreq > 600) hz = m_nFoxFreq - 300;
        setTxFreqOut(hz, u);
    }
}

// hound_reply (14261): the Fox answered with a report. Tx3 (R + our report of the Fox) goes out next, on the Fox's
// frequency, and Enable Tx comes on only if it is on already or the Reply button's arm is in force (RFC #8044
// condition 2), and never from a simulated decode; WSJT-X's auto_tx_mode(true) is unconditional.
void Ft8QsoSequencer::houndReply(const Ft8SeqDecode& d, int report, Ft8SeqUpdate& u)
{
    if (m_tuning) return;
    setNtx(3);
    m_nSentFoxRrpt = 1;
    m_report = qBound(-50, report, 49);                            // rptSpinBox->setValue(m_rptSent.toInt())
    regenerate();
    u.messagesChanged = true;
    u.processed = true;
    if (!m_txEnabled && m_replyArmed && !d.simulated) setTxEnabledInternal(true, u);   // auto_tx_mode(true)
    setTxFreqOut(m_nFoxFreq, u);
    m_replyEnds = now().addMSecs(qint64(11000.0 * trPeriod()));    // Tx3 time-out (14270)
}

// 7385-7428: what a Hound does with each decode.
void Ft8QsoSequencer::houndDecode(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u)
{
    if (m_tx.tx[2].isEmpty() || d.isTx) return;                    // `ui->tx3->text().length()>0`
    const QString mine = m_s.myCall;
    const QString base = baseCall();
    const QString text = stripBrackets(d.message.trimmed());       // "needed for MSHV multistream messages"
    QStringList w = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const auto isMe = [&](const QString& s) { return s == mine || s == base; };
    const auto isMyFox = [&](const QString& fox) {
        return !m_dxCall.isEmpty() && (fox == m_dxCall || fox == baseCallsign(m_dxCall));
    };
    const QString snr = QString::asprintf("%+03d", d.snr);

    if (text.contains(QLatin1Char(';'))) {
        // "<hound1> RR73; <hound2> <Fox> -08": w = [hound1, RR73;, hound2, Fox, rpt]
        if (w.size() < 5) return;
        if (isMe(w.at(0)) && isMyFox(w.at(3))) {
            // 7390-7394 (WSJT-X's own comment asks for the Fox check before logging, "###": it is made here)
            halt(u);
            emitQsoComplete(u);
        }
        if (isMe(w.at(2)) && isMyFox(w.at(3))) {
            m_rptRcvd = w.at(4);
            m_rptSent = snr;
            m_nFoxFreq = d.hz;
            houndReply(d, snr.toInt(), u);
        }
        return;
    }
    if (p.raw.contains(QLatin1Char('/'))) w.append(QStringLiteral(" +00"));   // 7406: a dummy report
    if (w.size() < 3) return;
    if (!isMe(w.at(0))) return;
    if (w.at(2) == QLatin1String("RR73")) {
        if (!isMyFox(w.at(1))) return;                             // (added: any station's RR73 logged our QSO)
        halt(u);
        emitQsoComplete(u);                                        // logQSOTimer.start(0)
        return;
    }
    const QChar first = w.at(2).isEmpty() ? QChar() : w.at(2).at(0);
    if (isMyFox(w.at(1)) && (first == QLatin1Char('+') || first == QLatin1Char('-'))) {
        m_rptRcvd = w.at(2);
        m_rptSent = snr;
        m_nFoxFreq = d.hz;
        houndReply(d, snr.toInt(), u);
        return;
    }
    if (houndWrongSlot(d)) return;                                 // 7421
    if (!m_dxCall.isEmpty()
        && (QLatin1Char(' ') + text + QLatin1Char(' ')).contains(QLatin1Char(' ') + mine + QLatin1Char(' ') + m_dxCall)
        && !text.contains(QStringLiteral("73 ")))
        processMessage(d, {}, false, u);                           // 7422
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

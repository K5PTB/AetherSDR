// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8CodecDecoder.h"

#include "Ft8Jt9Version.h"
#include "Ft8Message.h"
#include "Ft8StageSchedule.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <utility>

Q_DECLARE_LOGGING_CATEGORY(lcFt8)

namespace AetherSDR {

namespace {

constexpr int kHsym = Ft8ModeInfo::kHsymSamples;
constexpr int kReadyTimeoutMs = 10000;
constexpr int kExitTimeoutMs = 3000;
constexpr qint64 kStalledMs = 60000;                  // interface.md, "Telling a hang from a slow decode"
constexpr qint64 kStalledBytes = 4 * 1024 * 1024;     // ~3 minutes of audio it has not read
constexpr size_t kRecentSlots = 4;

QString labelOf(const Ft8DecoderSlot& slot)
{
    return QStringLiteral("%1").arg(Ft8ModeInfo::nutc(slot.startMs), 6, 10, QChar('0'));
}

// WSJT-X's contest numbers (nexp_decode) by the codec's names.
QString contestName(int exchange)
{
    static const char* const names[] = {"none", "na_vhf", "eu_vhf", "field_day", "rtty",
                                        "ww_digi", "fox", "hound", "arrl_digi"};
    return QLatin1String(exchange >= 0 && exchange < int(std::size(names)) ? names[exchange] : "none");
}

} // namespace

Ft8CodecDecoder::Ft8CodecDecoder(QObject* parent) : Ft8Decoder(parent) {}

Ft8CodecDecoder::~Ft8CodecDecoder()
{
    blockSignals(true);   // the receive model may be half gone
    if (!m_proc) return;
    m_proc->disconnect();
    m_proc->kill();       // it holds nothing that outlives it
    m_proc->waitForFinished(1000);
}

int Ft8CodecDecoder::lastStage(Ft8Mode mode) const { return ft8StageSchedule(mode, effectiveMultithread()).back().hsym; }

Ft8MultithreadSettings Ft8CodecDecoder::effectiveMultithread() const
{
    Ft8MultithreadSettings mt = m_settings.multithread;
    if (!info().multithread) mt.enabled = false;
    return mt;
}

QVector<double> Ft8CodecDecoder::passSeconds(Ft8Mode mode) const
{
    const auto seconds = [](int hsym) { return double(hsym) * kHsym / Ft8ModeInfo::kSampleRate; };
    if (!info().streams) return {seconds(lastStage(mode))};
    QVector<double> out;
    for (const Ft8Stage& st : ft8StageSchedule(mode, effectiveMultithread())) out.append(seconds(st.hsym));
    return out;
}

// ---- the process ------------------------------------------------------------

bool Ft8CodecDecoder::start()
{
    if (m_proc) return true;
    const QString program = m_settings.program;
    if (!QFileInfo(program).isExecutable()) {
        emit problem(tr("Decoder not found at %1. Set its path in Settings, then close and reopen the window.").arg(program));
        return false;
    }
    m_info = Ft8CodecInfo::detect(program);
    if (!m_info.valid()) {
        emit problem(tr("%1 is neither WSJT-X's jt9 (which needs \"jt9\" in its name) nor a decoder with wsjt-codec's "
                        "interface. Set another decoder in "
                        "Settings, then close and reopen the window.").arg(program));
        return false;
    }
    if (m_settings.multithread.enabled && !m_info.multithread)
        emit problem(tr("Multithreaded decoder off: %1 doesn't have it.").arg(m_info.text()));

    m_dir = std::make_shared<QTemporaryDir>();
    m_folder = m_dir->path();
    m_sent = {};
    m_lastError.clear();
    m_modeRefused = false;

    m_proc = std::make_unique<QProcess>();
    QProcess* proc = m_proc.get();
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("OMP_STACKSIZE"), QStringLiteral("10M"));
    proc->setProcessEnvironment(env);
    proc->setWorkingDirectory(m_folder);
    connect(proc, &QProcess::readyReadStandardOutput, this, &Ft8CodecDecoder::readLines);
    connect(proc, &QProcess::readyReadStandardError, this, [proc] {   // read, so that its pipe never fills
        const QByteArray err = proc->readAllStandardError().trimmed();
        if (!err.isEmpty()) qCDebug(lcFt8).noquote() << "codec:" << QString::fromLocal8Bit(err);
    });
    connect(proc, &QProcess::finished, this, [this, proc](int code) {
        if (m_proc.get() != proc) return;
        readLines();   // what it said last
        if (m_proc.get() != proc) return;
        fail(m_lastError.isEmpty()
                 ? tr("%1 exited unexpectedly (code %2). Decoding stopped: close and reopen the window to restart it.")
                       .arg(m_info.text()).arg(code)
                 : tr("%1 stopped: %2. Close and reopen the window to restart it.").arg(m_info.text(), m_lastError));
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_proc.get() != proc) return;
        fail(tr("%1 did not start: %2. Close and reopen the window to try again.").arg(m_info.text(), proc->errorString()));
    });
    QTimer::singleShot(kReadyTimeoutMs, proc, [this, proc] {
        if (m_proc.get() == proc && !m_running)
            fail(tr("%1 did not answer. Close and reopen the window to try again.").arg(m_info.text()));
    });
    const int fftThreads = std::clamp(QThread::idealThreadCount() - 1, 1, 3);   // as Ft8Jt9Decoder
    proc->start(program, {QStringLiteral("-a"), m_folder, QStringLiteral("-r"), ft8WsjtxDataDir(program),
                          QStringLiteral("-m"), QString::number(fftThreads)});
    if (m_proc.get() != proc) return false;   // refused at once; fail() has said why
    proc->write(Ft8CodecFrame::header());
    return true;
}

void Ft8CodecDecoder::stop()
{
    if (!m_proc) return;
    const bool was = m_running;
    if (was && m_opened && !m_dropped) sendControl("discontinuity");   // or `halt` decodes the slot in progress
    if (was) sendControl("halt");
    m_running = false;

    // Left to end on its own, and killed if it hasn't in 3 s. Nothing waits here.
    QProcess* p = m_proc.release();
    p->disconnect();
    if (p->state() == QProcess::NotRunning) {
        p->deleteLater();
    } else {
        connect(p, &QProcess::finished, p, [p, dir = m_dir] { p->deleteLater(); });
        connect(p, &QProcess::readyReadStandardOutput, p, [p] { p->readAllStandardOutput(); });
        connect(p, &QProcess::readyReadStandardError, p, [p] { p->readAllStandardError(); });
        QTimer::singleShot(kExitTimeoutMs, p, [p] { p->kill(); });
        p->closeWriteChannel();
    }
    m_dir.reset();
    m_waiting.reset();
    m_pass.reset();
    m_codecBusy = false;
    m_dropped = true;
    m_opened = false;
    m_filled = 0;
    m_recent.clear();
    if (was) emit runningChanged(false);
}

void Ft8CodecDecoder::fail(const QString& why)
{
    qCWarning(lcFt8).noquote() << why;
    stop();
    emit problem(why);
}

void Ft8CodecDecoder::send(const QByteArray& frame)
{
    if (m_running) m_proc->write(frame);   // never blocks: Qt keeps what the pipe doesn't take
}

void Ft8CodecDecoder::sendControl(const char* type) { send(Ft8CodecFrame::control({{QStringLiteral("t"), QLatin1String(type)}})); }

// ---- settings ---------------------------------------------------------------

// The values Ft8Jt9Decoder gives jt9, under the codec's names.
QJsonObject Ft8CodecDecoder::wanted(const Ft8DecoderSlot& slot) const
{
    const bool ft8 = slot.mode == Ft8Mode::Ft8;
    const Ft8MultithreadSettings mt = effectiveMultithread();
    const bool multi = ft8 && mt.enabled;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const Ft8QsoState q = slot.recorded ? Ft8QsoState{} : qsoState();
    QString dx = q.dxCall.trimmed().toUpper();
    if (dx.size() < 3) dx.clear();
    const QString label = labelOf(slot);

    QJsonObject o{
        {QStringLiteral("mode"), Ft8ModeInfo::name(slot.mode)},
        {QStringLiteral("trperiod"), double(Ft8ModeInfo::slotMs(slot.mode)) / 1000.0},
        {QStringLiteral("utc"), label.left(2) + QLatin1Char(':') + label.mid(2, 2) + QLatin1Char(':') + label.right(2)},
        {QStringLiteral("depth"), std::clamp(m_settings.depth, 1, 3)},
        {QStringLiteral("nfa"), m_settings.lowHz},
        {QStringLiteral("nfb"), m_settings.highHz},
        {QStringLiteral("ntol"), multi ? 50 : 20},
        {QStringLiteral("rxfreq"), m_settings.rxOffsetHz},
        {QStringLiteral("tx_audio_offset_hz"), q.txOffsetHz},
        {QStringLiteral("mycall"), m_settings.myCall.trimmed().toUpper()},
        {QStringLiteral("mygrid"), m_settings.myGrid},
        {QStringLiteral("contest_type"), contestName(m_settings.expectedExchange)},
        {QStringLiteral("his_call"), dx},
        {QStringLiteral("his_grid"), q.dxGrid.trimmed()},
        {QStringLiteral("qso_progress_state"), std::clamp(q.progress, 0, 5)},
        {QStringLiteral("ft8_ap_on"), m_settings.enableAp},
        {QStringLiteral("ap_cq_only"), !slot.recorded && (q.lastTxMs <= 0 || (now - q.lastTxMs) / 1000 > 300)},
        {QStringLiteral("ap_width_hz"), ft8ApWidthHz(multi, slot.dialMhz)},
        {QStringLiteral("live_audio"), !sendWhole()},
        {QStringLiteral("busy_events"), true},
    };
    // Only to a decoder that says it has it: another one may read "off" as one thread, and be late.
    if (info().multithread) {
        o.insert(QStringLiteral("multithreaded_ft8"), multi);
        o.insert(QStringLiteral("ft8_threads"), std::clamp(mt.threads, 0, 12));
    }
    if (multi) {
        o.insert(QStringLiteral("my_b_call"), Ft8Message::baseCall(m_settings.myCall));
        o.insert(QStringLiteral("his_b_call"), dx.isEmpty() ? QString() : Ft8Message::baseCall(dx));
        o.insert(QStringLiteral("enable_dxc_search"), !dx.isEmpty() && q.searchBand);
        o.insert(QStringLiteral("wide_dxc_search"), mt.wideDxSearch);
        o.insert(QStringLiteral("hide_ft8_duplicates"), mt.hideDupes);
        o.insert(QStringLiteral("ft8_cycles"), std::clamp(mt.cycles, 1, 3));
        o.insert(QStringLiteral("ft8_rxf_sensitivity"), std::clamp(mt.rxFreqSensitivity, 1, 3));
        o.insert(QStringLiteral("ft8_low_threshold"), mt.sensitivity != 1);
        o.insert(QStringLiteral("ft8_subpass"), mt.sensitivity == 3);
        o.insert(QStringLiteral("ft8_decoder_start"), std::clamp(mt.decoderStart, 0, 4));
    }
    return o;
}

void Ft8CodecDecoder::configure(const Ft8DecoderSlot& slot)
{
    const QJsonObject want = wanted(slot);
    const auto changed = [&](const char* key) { return want.value(QLatin1String(key)) != m_sent.value(QLatin1String(key)); };
    // Only what changed goes out: a frame with `mode` in it, changed or not, makes wsjt-codec start the mode anew. A
    // new mode, call, grid or contest makes it reset other settings too, so then they all go with it.
    const bool newMode = changed("mode") || changed("trperiod");
    const bool all = newMode || changed("mycall") || changed("mygrid") || changed("contest_type");
    QJsonObject out;
    for (auto it = want.begin(); it != want.end(); ++it) {
        if (all ? newMode || (it.key() != QLatin1String("mode") && it.key() != QLatin1String("trperiod"))
                : it.value() != m_sent.value(it.key()))
            out.insert(it.key(), it.value());
        m_sent.insert(it.key(), it.value());
    }
    // `rxfreq` alone moves the transmit offset as well.
    if (out.contains(QLatin1String("rxfreq")))
        out.insert(QStringLiteral("tx_audio_offset_hz"), want.value(QLatin1String("tx_audio_offset_hz")));
    if (m_bandChanged) out.insert(QStringLiteral("a7_hold"), true);   // no a7 decodes from the last band's stations
    m_bandChanged = false;
    if (out.isEmpty()) return;
    out.insert(QStringLiteral("t"), QStringLiteral("configure"));
    send(Ft8CodecFrame::control(out));
}

// ---- audio ------------------------------------------------------------------

void Ft8CodecDecoder::discard()
{
    m_waiting.reset();
    if (m_opened) {
        sendControl("cancel");
        sendControl("discontinuity");
    }
    m_opened = false;
    m_dropped = true;
    m_filled = 0;
}

void Ft8CodecDecoder::dropSlot()
{
    if (m_opened && !m_dropped) sendControl("discontinuity");
    m_dropped = true;
}

void Ft8CodecDecoder::beginSlot(const Ft8DecoderSlot& slot)
{
    if (m_waiting) qCInfo(lcFt8).noquote() << labelOf(m_waiting->slot) << "not decoded: the decoder was still busy";
    m_waiting.reset();
    m_opened = false;
    m_filled = 0;
    m_dropped = true;
    if (!m_running) return;
    if (isBusy() && !slot.recorded && (m_progress.elapsed() > kStalledMs || m_proc->bytesToWrite() > kStalledBytes)) {
        fail(tr("%1 stopped responding. Close and reopen the window to restart it.").arg(m_info.text()));
        return;
    }
    m_slot = slot;
    if (!m_lastBand.isEmpty() && slot.band != m_lastBand) m_bandChanged = true;
    m_lastBand = slot.band;
    if (!m_info.decodes(slot.mode)) {
        if (!m_modeRefused || m_refusedMode != slot.mode)
            emit problem(tr("%1 doesn't decode %2.").arg(m_info.text(), Ft8ModeInfo::name(slot.mode)));
        m_modeRefused = true;
        m_refusedMode = slot.mode;
        return;
    }
    m_dropped = false;
}

void Ft8CodecDecoder::feed(const qint16* samples, int count)
{
    if (m_dropped || !m_running || count <= 0) return;
    const int before = m_filled;
    const int slotSamples = Ft8ModeInfo::slotSamples(m_slot.mode);
    const int take = std::min(count, slotSamples - before);
    if (take <= 0) return;
    m_filled += take;

    if (sendWhole()) {
        if (before == 0) m_audio.assign(size_t(slotSamples), 0);   // what never comes is silence
        std::copy_n(samples, take, m_audio.begin() + before);
        const int due = lastStage(m_slot.mode) * kHsym;
        if (before >= due || m_filled < due) return;
        WholeSlot whole{m_slot, m_audio};
        if (isBusy()) m_waiting = std::move(whole);
        else startWhole(std::move(whole));
        return;
    }

    if (!m_opened) {
        // The slot starts with this sample, whatever the last one still lacked.
        m_opened = true;
        sendControl("discontinuity");
        m_recent.push_back(m_slot);
        if (m_recent.size() > kRecentSlots) m_recent.erase(m_recent.begin());
        configure(m_slot);
    } else {
        // A pass begins within this block: it works with the QSO and the settings as they are now.
        for (const Ft8Stage& st : ft8StageSchedule(m_slot.mode, effectiveMultithread())) {
            if (before < st.hsym * kHsym && m_filled >= st.hsym * kHsym) {
                configure(m_slot);
                break;
            }
        }
    }
    send(Ft8CodecFrame::audio(samples, take));
}

void Ft8CodecDecoder::startWhole(WholeSlot whole)
{
    m_recent.push_back(whole.slot);
    if (m_recent.size() > kRecentSlots) m_recent.erase(m_recent.begin());
    if (m_info.streams) sendControl("discontinuity");
    configure(whole.slot);
    send(Ft8CodecFrame::audio(whole.audio.data(), int(whole.audio.size())));
    m_pass = Pass{whole.slot, lastStage(whole.slot.mode), 0, true};
    m_progress.start();
    emit passStarted(whole.slot, m_pass->stage);
}

// ---- its lines --------------------------------------------------------------

const Ft8DecoderSlot* Ft8CodecDecoder::slotOf(const QString& label) const
{
    for (auto it = m_recent.rbegin(); it != m_recent.rend(); ++it)
        if (labelOf(*it) == label) return &*it;
    return nullptr;
}

void Ft8CodecDecoder::readLines()
{
    while (m_proc && m_proc->canReadLine()) {
        const QByteArray text = m_proc->readLine().trimmed();
        const QJsonObject line = QJsonDocument::fromJson(text).object();
        if (line.isEmpty()) {
            if (!text.isEmpty()) qCWarning(lcFt8).noquote() << "codec: not understood:" << text.left(200);
            continue;
        }
        m_progress.start();
        onLine(line);
    }
}

void Ft8CodecDecoder::onLine(const QJsonObject& line)
{
    const QString type = line.value(QLatin1String("t")).toString();
    if (type == QLatin1String("decode")) {
        onDecode(line);
    } else if (type == QLatin1String("busy")) {
        if (line.contains(QLatin1String("review")) || (m_pass && m_pass->whole)) return;   // a whole slot is one pass
        m_codecBusy = line.value(QLatin1String("busy")).toBool();
        if (m_pass) finishPass(false);   // an early pass has no other end
        if (!m_running) return;
        if (!m_codecBusy) {
            nextOrIdle();
        } else if (!line.value(QLatin1String("deferred")).toBool()) {
            const Ft8DecoderSlot* slot = slotOf(line.value(QLatin1String("period_end")).toString());
            if (!slot) return;
            m_pass = Pass{*slot, line.value(QLatin1String("nzhsym")).toInt(), 0, false};
            const Pass now = *m_pass;
            emit passStarted(now.slot, now.stage);
        }
    } else if (type == QLatin1String("decode_finished")) {
        QString label = line.value(QLatin1String("period_end")).toString();
        if (label.isEmpty()) label = line.value(QLatin1String("time")).toString();   // ft8dec
        if (m_pass && labelOf(m_pass->slot) == label) {
            const bool whole = m_pass->whole;
            finishPass(true);
            if (whole && m_running) nextOrIdle();
        } else if (const Ft8DecoderSlot* slot = slotOf(label)) {
            // Its last pass was skipped: the slot's decodes are final all the same.
            const Ft8DecoderSlot done = *slot;
            emit passFinished(done, lastStage(done.mode), 0, true);
        }
    } else if (type == QLatin1String("ready")) {
        if (m_running) return;
        m_running = true;
        qCInfo(lcFt8).noquote() << QStringLiteral("%1 running (%2), %3; working folder %4")
            .arg(m_info.text(), m_settings.program,
                 m_info.streams ? QStringLiteral("live audio") : QStringLiteral("whole slots"), m_folder);
        emit runningChanged(true);
    } else if (type == QLatin1String("pass_skipped")) {
        qCInfo(lcFt8).noquote() << line.value(QLatin1String("period_end")).toString() << "pass"
                                << line.value(QLatin1String("nzhsym")).toInt() << "skipped:"
                                << line.value(QLatin1String("reason")).toString();
    } else if (type == QLatin1String("error")) {
        QStringList parts;
        for (const char* key : {"code", "msg", "key", "field", "detail"}) {
            const QString v = line.value(QLatin1String(key)).toString();
            if (!v.isEmpty()) parts.append(v);
        }
        const QString why = parts.join(QStringLiteral(", "));
        qCWarning(lcFt8).noquote() << "codec error:" << why;
        if (why == m_lastError) return;   // said once
        m_lastError = why;
        if (m_running) emit problem(tr("%1 reported a problem: %2").arg(m_info.text(), why));
    }
}

void Ft8CodecDecoder::onDecode(const QJsonObject& line)
{
    const QString label = line.value(QLatin1String("time")).toString();
    const bool ofPass = m_pass && labelOf(m_pass->slot) == label;
    const Ft8DecoderSlot* known = ofPass ? &m_pass->slot : slotOf(label);
    if (!known) return;
    const Ft8DecoderSlot slot = *known;
    const int stage = ofPass && m_pass->whole ? m_pass->stage : line.value(QLatin1String("pass")).toInt();
    if (ofPass) ++m_pass->decodes;

    // jt9's own line (i6.6,i4,f5.1,i5,' ~ ',1x,a37,1x,a2), for ALL.TXT and for the rules that read it. printf rounds dt
    // as jt9 does; Qt would not.
    char numbers[48];
    std::snprintf(numbers, sizeof numbers, "%4d%5.1f%5d", line.value(QLatin1String("snr")).toInt(),
                  line.value(QLatin1String("dt")).toDouble(), line.value(QLatin1String("freq")).toInt());
    const int ap = line.value(QLatin1String("ap")).toInt();
    Ft8DecodedMessage out;
    out.line = (label + QLatin1String(numbers) + (slot.mode == Ft8Mode::Ft4 ? QStringLiteral(" +  ") : QStringLiteral(" ~  "))
                + line.value(QLatin1String("message")).toString().leftJustified(37)
                + (ap > 0 ? QStringLiteral(" a%1").arg(ap) : QString())).trimmed();
    out.message = out.line;
    Ft8ModeInfo::Line parsed;
    if (Ft8ModeInfo::parseLine(out.line, &parsed)) {
        out.snr = parsed.snr;
        out.dt = parsed.dt;
        out.hz = parsed.hz;
        out.message = parsed.message;
        out.ap = parsed.ap;
    }
    emit decoded(slot, stage, out);
}

void Ft8CodecDecoder::finishPass(bool last)
{
    const Pass done = *m_pass;
    m_pass.reset();   // a receiver may stop us or start another slot
    emit passFinished(done.slot, done.stage, done.decodes, last);
}

void Ft8CodecDecoder::nextOrIdle()
{
    if (isBusy()) return;
    if (m_waiting) {
        WholeSlot next = std::move(*m_waiting);
        m_waiting.reset();
        startWhole(std::move(next));
        return;
    }
    emit idle();
}

} // namespace AetherSDR

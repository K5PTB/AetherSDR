// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once

#include "Ft8CodecInfo.h"
#include "Ft8Decoder.h"

#include <QElapsedTimer>
#include <QJsonObject>

#include <memory>
#include <optional>
#include <vector>

class QProcess;
class QTemporaryDir;

namespace AetherSDR {

// A decoder that speaks WSJT-X 3.3's wsjt-codec protocol (Ft8CodecInfo.h), run as a child process on pipes.
//
// Live audio goes to wsjt-codec as it comes: it decides when to look at a slot, and its `busy` lines say when a pass
// begins and ends. A replayed slot, and every slot for a decoder that takes only whole ones, is collected here and
// sent in one piece, as one pass.
class Ft8CodecDecoder final : public Ft8Decoder {
    Q_OBJECT
public:
    explicit Ft8CodecDecoder(QObject* parent = nullptr);
    ~Ft8CodecDecoder() override;

    bool start() override;
    void stop() override;
    bool isRunning() const override { return m_running; }
    bool isBusy() const override { return m_pass.has_value() || m_codecBusy; }
    QString workingFolder() const override { return m_folder; }
    void setSettings(const Ft8DecoderSettings& settings) override { m_settings = settings; }
    Ft8MultithreadSettings effectiveMultithread() const override;
    QVector<double> passSeconds(Ft8Mode mode) const override;
    void beginSlot(const Ft8DecoderSlot& slot) override;
    void feed(const qint16* samples, int count) override;
    void dropSlot() override;
    void discard() override;

private:
    struct Pass {
        Ft8DecoderSlot slot;
        int stage = 0;
        int decodes = 0;
        bool whole = false;     // the slot was sent in one piece
    };
    struct WholeSlot {
        Ft8DecoderSlot slot;
        std::vector<qint16> audio;
    };

    Ft8CodecInfo info() const { return m_running ? m_info : Ft8CodecInfo::known(m_settings.program); }
    int lastStage(Ft8Mode mode) const;
    bool sendWhole() const { return m_slot.recorded || !m_info.streams; }
    void send(const QByteArray& frame);
    void sendControl(const char* type);
    // Sends the settings that differ from what the decoder has.
    void configure(const Ft8DecoderSlot& slot);
    QJsonObject wanted(const Ft8DecoderSlot& slot) const;
    void startWhole(WholeSlot whole);

    void readLines();
    void onLine(const QJsonObject& line);
    void onDecode(const QJsonObject& line);
    void finishPass(bool last);
    void nextOrIdle();
    const Ft8DecoderSlot* slotOf(const QString& label) const;
    void fail(const QString& why);

    Ft8DecoderSettings m_settings;
    Ft8CodecInfo m_info;                    // of the running decoder

    std::unique_ptr<QProcess> m_proc;       // set from start(); m_running once it has said `ready`
    std::shared_ptr<QTemporaryDir> m_dir;   // this run's own; removed when the process has ended
    QString m_folder;
    bool m_running = false;
    QJsonObject m_sent;                     // the settings the decoder has
    QString m_lastError;

    // The slot being filled.
    Ft8DecoderSlot m_slot;
    std::vector<qint16> m_audio;            // for a slot sent whole
    int m_filled = 0;
    bool m_dropped = true;
    bool m_opened = false;                  // its first audio is with the decoder
    QString m_lastBand;
    bool m_bandChanged = false;

    std::vector<Ft8DecoderSlot> m_recent;   // the slots sent last, to match the labels in the decoder's lines
    std::optional<Pass> m_pass;             // the pass now running
    std::optional<WholeSlot> m_waiting;     // complete while the decoder was busy
    bool m_codecBusy = false;               // its last `busy` line
    QElapsedTimer m_progress;               // since its last line, or since it was given a whole slot
    Ft8Mode m_refusedMode = Ft8Mode::Ft8;
    bool m_modeRefused = false;             // m_refusedMode was reported
};

} // namespace AetherSDR

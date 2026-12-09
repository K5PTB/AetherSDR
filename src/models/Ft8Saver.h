#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the files the FT8 tool saves, in WSJT-X's
// formats. Pure helpers (names, ALL.TXT lines, the .wav bytes, the cleanup's
// choice of files) plus the file operations the model queues on its writer
// thread; nothing here touches the GUI thread's state or AppSettings.

#include "Ft8PocConfig.h"

#include <QByteArray>
#include <QDateTime>
#include <QString>

#include <vector>

namespace AetherSDR {

class Ft8Saver {
public:
    using Saving = Ft8PocConfig::Saving;

    static constexpr int kSampleRate = 12000;
    static constexpr int kRemoveAfterDays = 30;   // "Remove saved files after 30 days"

    // The default directories under the app's data location: ALL.TXT in <data>/ft8, the
    // .wav files in <data>/ft8/save (WSJT-X: its log directory and its "save" directory).
    static QString defaultAllTxtDir();
    static QString defaultSaveDir();
    // The configured directory, or the default when none is set.
    static QString allTxtDir(const Saving& s);
    static QString saveDir(const Saving& s);

    // WSJT-X's MainWindow::write_all for an Rx FT8 decode: `jt9Line` is jt9's decode line as
    // printed ("152500  -4  0.0  779 ~  CQ ..."); `slotStartMs` the slot's start (UTC, ms since
    // the epoch); `dialMhz` the dial at the slot start. Returns "yymmdd_hhmmss  dial Rx FT8   -4
    // 0.0  779 CQ ...", trimmed, without the line end.
    static QString allTxtLine(qint64 slotStartMs, double dialMhz, const QString& jt9Line);
    // "ALL.TXT", "yyyy-ALL.TXT" or "yyyy-MM-ALL.TXT" by the slot's UTC time; empty when disabled.
    static QString allTxtFileName(Saving::AllTxt mode, qint64 slotStartMs);

    // WSJT-X names a slot's audio by its UTC start: "yyMMdd_hhmmss.wav".
    static QString wavFileName(qint64 slotStartMs);
    static bool isWavFileName(const QString& name);   // exactly our naming, nothing else
    // A 16-bit mono 12 kHz PCM .wav: the 44-byte RIFF header and the samples.
    static QByteArray wavBytes(const std::vector<qint16>& samples);
    // Whether a slot's .wav stays: Save all keeps every one, Save decoded those with decodes.
    static bool keepWav(Saving::Wav mode, int decodes);

    // Worker-thread operations. Each returns an empty string on success, else the reason.
    static QString writeWav(const QString& dir, qint64 slotStartMs, const std::vector<qint16>& samples);
    static QString appendLine(const QString& dir, const QString& fileName, const QString& line);
    static QString removeWav(const QString& dir, qint64 slotStartMs);
    // Removes our .wav files in `dir` last modified more than `days` before `now`: only names
    // isWavFileName() accepts, never ALL.TXT or anything else. Returns how many were removed.
    static int removeOld(const QString& dir, int days, const QDateTime& now = QDateTime::currentDateTime());
};

} // namespace AetherSDR

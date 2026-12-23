// FT8/FT4 tool saving (Ft8Saver): the ALL.TXT line against WSJT-X's write_all, the split file
// names, the .wav naming and bytes, which slots keep their .wav, and the 30-day cleanup,
// which may only ever remove our own .wav files. Files go in a temporary directory.

#include "models/Ft8Saver.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>

#include <cstdio>

using namespace AetherSDR;
using Saving = Ft8ToolConfig::Saving;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

qint64 utcMs(int y, int mo, int d, int h, int mi, int s)
{
    return QDateTime(QDate(y, mo, d), QTime(h, mi, s), QTimeZone::utc()).toMSecsSinceEpoch();
}

quint32 le32(const QByteArray& b, int at)
{
    return quint32(quint8(b[at])) | quint32(quint8(b[at + 1])) << 8 | quint32(quint8(b[at + 2])) << 16
           | quint32(quint8(b[at + 3])) << 24;
}

void touch(const QString& path, const QDateTime& modified)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write("x");
    f.close();   // flushes: the time is set after, on a reopened file
    if (f.open(QIODevice::ReadWrite)) f.setFileTime(modified, QFileDevice::FileModificationTime);
    f.close();
}

// WSJT-X's Tx line (write_all("Tx", ...)), checked against two lines of a real WSJT-X 3.0.2 ALL.TXT.
void allTxtTxLines()
{
    check(Ft8Saver::allTxtTxLine(utcMs(2026, 12, 11, 20, 22, 54), 14.074, 1554, QStringLiteral("AB3HP K5PTB EM13"))
              == QStringLiteral("261211_202254    14.074 Tx FT8      0  0.0 1554 AB3HP K5PTB EM13"),
          "a Tx line is WSJT-X's, to the character");
    check(Ft8Saver::allTxtTxLine(utcMs(2026, 12, 11, 15, 6, 30), 14.074, 2279, QStringLiteral("CQ K5PTB EM13"))
              == QStringLiteral("261211_150630    14.074 Tx FT8      0  0.0 2279 CQ K5PTB EM13"),
          "a CQ too");
    check(Ft8Saver::allTxtTxLine(utcMs(2026, 12, 12, 17, 56, 30) + 40, 14.074, 899, QStringLiteral("V31DL K5PTB EM13"),
                                 QStringLiteral("FT4"))
              == QStringLiteral("261212_175630    14.074 Tx FT4      0  0.0  899 V31DL K5PTB EM13"),
          "FT4, a 3-digit Tx frequency in a 5-wide field, and the stamp is the key time to the second");
}

void allTxtLines()
{
    // WSJT-X v3.0.2, MainWindow::write_all (mainwindow.cpp:15211): "yymmdd_hhmmss", the dial as
    // "%10.3f ", "Rx", the mode padded to six, then the decode without its time and "~ " columns.
    const qint64 slot = utcMs(2026, 12, 8, 15, 25, 0);
    check(Ft8Saver::allTxtLine(slot, 14.074, QStringLiteral("152500   6 -0.4 1172 ~  AD0AA N4FJB 73"))
              == QStringLiteral("261208_152500    14.074 Rx FT8      6 -0.4 1172 AD0AA N4FJB 73"),
          "an Rx line is WSJT-X's ALL.TXT line, to the character");
    check(Ft8Saver::allTxtLine(slot, 7.074, QStringLiteral("152500 -15  0.3  779 ~  CQ DX K1ABC FN42    a1"))
              == QStringLiteral("261208_152500     7.074 Rx FT8    -15  0.3  779 CQ DX K1ABC FN42    a1"),
          "a negative SNR and an AP tag keep their columns");
    check(Ft8Saver::allTxtLine(utcMs(2027, 1, 2, 3, 4, 15), 144.174, QStringLiteral("030415  -1  0.0 2500 ~  W1AW K1ABC RR73"))
              == QStringLiteral("270102_030415   144.174 Rx FT8     -1  0.0 2500 W1AW K1ABC RR73"),
          "the stamp is the slot's UTC start, the dial a 10-wide MHz field");
    check(Ft8Saver::allTxtLine(slot, 0.0, QStringLiteral("152500   6 -0.4 1172 ~  AD0AA N4FJB 73"))
              .startsWith(QStringLiteral("261208_152500     0.000 Rx FT8 ")),
          "no slice gives a 0.000 dial");
    // FT4: the '+' column goes the way FT8's '~' does, the mode is "FT4   ", the stamp is the slot
    // start with the seconds truncated (15:00:07.5 is 150007).
    const qint64 ft4Slot = utcMs(2026, 12, 8, 15, 0, 7) + 500;
    check(Ft8Saver::allTxtLine(ft4Slot, 14.080, QStringLiteral("150007 -10  0.2 1234 +  CQ K1ABC FN42"),
                               QStringLiteral("FT4"))
              == QStringLiteral("261208_150007    14.080 Rx FT4    -10  0.2 1234 CQ K1ABC FN42"),
          "an FT4 line: mode FT4, '+' column dropped, slot stamp truncated to :07");
}

void splitNames()
{
    const qint64 t = utcMs(2026, 3, 9, 23, 59, 45);
    check(Ft8Saver::allTxtFileName(Saving::AllTxt::NoSplit, t) == QLatin1String("ALL.TXT"), "Don't split: ALL.TXT");
    check(Ft8Saver::allTxtFileName(Saving::AllTxt::Yearly, t) == QLatin1String("2026-ALL.TXT"), "Split yearly: yyyy-ALL.TXT");
    check(Ft8Saver::allTxtFileName(Saving::AllTxt::Monthly, t) == QLatin1String("2026-03-ALL.TXT"),
          "Split monthly: yyyy-MM-ALL.TXT");
    check(Ft8Saver::allTxtFileName(Saving::AllTxt::Disabled, t).isEmpty(), "Disabled: no file");
    check(Ft8Saver::allTxtFileName(Saving::AllTxt::Monthly, utcMs(2026, 4, 1, 0, 0, 0)) == QLatin1String("2026-04-ALL.TXT"),
          "the split follows the slot's UTC time");
}

void wavNames()
{
    check(Ft8Saver::wavFileName(utcMs(2026, 12, 8, 15, 25, 30)) == QLatin1String("261208_152530.wav"),
          "a .wav is named yyMMdd_hhmmss.wav by the slot's UTC start");
    // FT4's odd slots start on a half second; WSJT-X names them by the next whole second
    // (mainwindow.cpp:2496-2499: now - int(fmod(sec, 7.5)) at the 6.05 s decode).
    check(Ft8Saver::wavFileName(utcMs(2026, 12, 8, 15, 0, 7) + 500) == QLatin1String("261208_150008.wav"),
          "an FT4 slot at 15:00:07.5 is named 150008, as WSJT-X names it");
    check(Ft8Saver::wavFileName(utcMs(2026, 12, 8, 15, 0, 22) + 500) == QLatin1String("261208_150023.wav"),
          "an FT4 slot at 15:00:22.5 is named 150023");
    check(Ft8Saver::wavFileName(utcMs(2026, 12, 8, 15, 0, 15)) == QLatin1String("261208_150015.wav"),
          "an FT4 slot on a whole second keeps its second");
    check(Ft8Saver::isWavFileName(QStringLiteral("261208_152530.wav")), "our name is recognized");
    for (const char* other : {"ALL.TXT", "2026-ALL.TXT", "261208_152530.WAV", "261208_1525.wav", "x261208_152530.wav",
                              "261208_152530.wav.bak", "261208_152530.c2", "notes.txt", "my_recording.wav", ""})
        check(!Ft8Saver::isWavFileName(QString::fromLatin1(other)), other);
}

void wavBytes()
{
    std::vector<qint16> samples(180000, 0);
    samples[0] = 1;
    samples[1] = -2;
    samples[179999] = 32767;
    const QByteArray b = Ft8Saver::wavBytes(samples);
    check(b.size() == 44 + 360000, "15 s at 12 kHz, 16-bit: a 44-byte header and 360000 data bytes");
    check(b.left(4) == "RIFF" && b.mid(8, 8) == "WAVEfmt " && b.mid(36, 4) == "data", "RIFF, WAVE, fmt and data tags");
    check(le32(b, 4) == 36 + 360000 && le32(b, 40) == 360000, "the RIFF and data sizes");
    check(le32(b, 16) == 16 && quint8(b[20]) == 1 && quint8(b[21]) == 0, "a 16-byte fmt chunk of PCM");
    check(quint8(b[22]) == 1 && quint8(b[23]) == 0, "one channel");
    check(le32(b, 24) == 12000 && le32(b, 28) == 24000, "12 kHz and 24000 bytes per second");
    check(quint8(b[32]) == 2 && quint8(b[34]) == 16, "block align 2, 16 bits");
    check(quint8(b[44]) == 1 && quint8(b[45]) == 0 && quint8(b[46]) == 0xfe && quint8(b[47]) == 0xff
              && quint8(b[b.size() - 2]) == 0xff && quint8(b[b.size() - 1]) == 0x7f,
          "samples are little-endian, in order");
}

void keepRules()
{
    check(!Ft8Saver::keepWav(Saving::Wav::None, 5), "Save None keeps nothing");
    check(Ft8Saver::keepWav(Saving::Wav::All, 0) && Ft8Saver::keepWav(Saving::Wav::All, 3), "Save all keeps every slot");
    check(Ft8Saver::keepWav(Saving::Wav::Decoded, 1) && !Ft8Saver::keepWav(Saving::Wav::Decoded, 0),
          "Save decoded keeps a slot only with decodes");
}

void fileOperations()
{
    QTemporaryDir tmp;
    const QString dir = tmp.filePath(QStringLiteral("a/b"));   // created on demand
    const qint64 slot = utcMs(2026, 12, 8, 15, 25, 0);
    std::vector<qint16> samples(1000, 7);
    check(Ft8Saver::writeWav(dir, slot, samples).isEmpty(), "writeWav creates the directory and the file");
    QFile f(QDir(dir).filePath(QStringLiteral("261208_152500.wav")));
    check(f.open(QIODevice::ReadOnly) && f.readAll() == Ft8Saver::wavBytes(samples), "the file holds wavBytes()");
    f.close();
    check(Ft8Saver::removeWav(dir, slot).isEmpty() && !f.exists(), "removeWav deletes it");
    check(Ft8Saver::removeWav(dir, slot).isEmpty(), "removing a .wav that is gone is not an error");

    check(Ft8Saver::appendLine(dir, QStringLiteral("ALL.TXT"), QStringLiteral("one")).isEmpty()
              && Ft8Saver::appendLine(dir, QStringLiteral("ALL.TXT"), QStringLiteral("two")).isEmpty(),
          "appendLine appends");
    QFile all(QDir(dir).filePath(QStringLiteral("ALL.TXT")));
    // Text mode: the file has the platform's line ends (CRLF on Windows, as WSJT-X writes ALL.TXT).
    check(all.open(QIODevice::ReadOnly | QIODevice::Text) && all.readAll() == "one\ntwo\n", "one line per call, appended");

    QFile blocker(tmp.filePath(QStringLiteral("file")));
    check(blocker.open(QIODevice::WriteOnly), "a plain file to stand in the way");
    blocker.close();
    check(!Ft8Saver::appendLine(blocker.fileName(), QStringLiteral("ALL.TXT"), QStringLiteral("x")).isEmpty(),
          "a directory that is a file is reported, not ignored");
}

void cleanup()
{
    QTemporaryDir tmp;
    const QDir d(tmp.path());
    const QDateTime now(QDate(2026, 12, 9), QTime(12, 0), QTimeZone::utc());
    const QDateTime old = now.addDays(-31), fresh = now.addDays(-29), edge = now.addDays(-30).addSecs(60);
    touch(d.filePath(QStringLiteral("261108_000000.wav")), old);          // ours, old: goes
    touch(d.filePath(QStringLiteral("261109_000000.wav")), fresh);        // ours, recent: stays
    touch(d.filePath(QStringLiteral("261109_120100.wav")), edge);         // ours, 29 d 23 h 59 m: stays
    touch(d.filePath(QStringLiteral("ALL.TXT")), old);                    // the log is never removed
    touch(d.filePath(QStringLiteral("2026-ALL.TXT")), old);
    touch(d.filePath(QStringLiteral("my_recording.wav")), old);           // someone else's .wav
    touch(d.filePath(QStringLiteral("261108_000000.wav.bak")), old);
    touch(d.filePath(QStringLiteral("notes.txt")), old);
    QDir().mkdir(d.filePath(QStringLiteral("261001_000000.wav")));        // a directory with our name
    QDir().mkdir(d.filePath(QStringLiteral("sub")));
    touch(d.filePath(QStringLiteral("sub/261001_000000.wav")), old);      // not recursive

    check(Ft8Saver::removeOld(tmp.path(), 30, now) == 1, "one old file of ours is removed");
    check(!d.exists(QStringLiteral("261108_000000.wav")), "the 31-day-old .wav is gone");
    check(d.exists(QStringLiteral("261109_000000.wav")) && d.exists(QStringLiteral("261109_120100.wav")),
          "recent .wav files stay");
    check(d.exists(QStringLiteral("ALL.TXT")) && d.exists(QStringLiteral("2026-ALL.TXT")), "ALL.TXT files stay");
    check(d.exists(QStringLiteral("my_recording.wav")) && d.exists(QStringLiteral("261108_000000.wav.bak"))
              && d.exists(QStringLiteral("notes.txt")),
          "files that are not named like ours stay, however old");
    check(QFileInfo(d.filePath(QStringLiteral("261001_000000.wav"))).isDir()
              && d.exists(QStringLiteral("sub/261001_000000.wav")),
          "a directory and a subdirectory's file stay");
    check(Ft8Saver::removeOld(tmp.filePath(QStringLiteral("missing")), 30, now) == 0, "a missing directory is not an error");
}

void defaults()
{
    check(Ft8Saver::saveDir(Saving()) == Ft8Saver::defaultSaveDir() && Ft8Saver::allTxtDir(Saving()) == Ft8Saver::defaultAllTxtDir(),
          "empty paths mean the defaults");
    check(Ft8Saver::defaultSaveDir() == Ft8Saver::defaultAllTxtDir() + QStringLiteral("/save")
              && Ft8Saver::defaultAllTxtDir().endsWith(QStringLiteral("/ft8")),
          "the .wav files go in ft8/save, ALL.TXT in ft8 (WSJT-X's save and log directories)");
    Saving s;
    s.saveDir = QStringLiteral("/x/wav");
    s.allTxtDir = QStringLiteral("/x/log");
    check(Ft8Saver::saveDir(s) == QLatin1String("/x/wav") && Ft8Saver::allTxtDir(s) == QLatin1String("/x/log"),
          "a set path is used as given");
}

} // namespace

int main()
{
    allTxtTxLines();
    allTxtLines();
    splitNames();
    wavNames();
    wavBytes();
    keepRules();
    fileOperations();
    cleanup();
    defaults();
    return g_failures ? 1 : 0;
}

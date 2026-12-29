#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

#include <optional>
#include <vector>

namespace AetherSDR::xiegu {

// Pure codecs for the OpenX6X00 firmware's Panel socket (docs/x6200-command-table.md): text
// and binary spectrum frames. Its TCI side is tci::TciClientProtocol. No I/O and no
// Qt networking, so every function here is unit-testable and is the single place
// untrusted radio bytes are validated (Constitution VII). Each parser returns
// std::nullopt for anything malformed: it bounds-checks, caps sizes up front and
// never allocates from a length the peer chose before that length is checked.

// dBm the preamp adds to a spectrum bin. Measured at 7.074 MHz on 2026-12-07 (one
// point); a per-band table comes later (design note D4).
inline constexpr double kPreampGainDb = 9.2;
// The baseband reports nothing below this (base byte 0).
inline constexpr double kBaseFloorDbm = -126.0;

inline constexpr qsizetype kMaxStateJsonBytes = 4096;
inline constexpr qsizetype kMaxPanelLineBytes = 64 * 1024;
inline constexpr int kMaxSpectrumBins = 4096;

// ---- Panel `state` JSON (command table 1.3) ----

struct PanelState {
    qint64 freq = 0;      // dial, Hz
    int mode = 0;         // 0..9, see the mode tables below
    int flo = 0;          // filter edges, Hz, positive as the radio reports them
    int fhi = 0;
    int kt = 700;         // CW key tone, Hz
    int agc = 3;          // 0 off, 1 slow, 2 fast, 3 auto
    bool pre = false;     // preamp
    bool att = false;
    bool nb = false;
    bool nr = false;
    int sql = 0;
    int rfg = 0;
    int vol = 0;
    double pwr = 0.0;     // RF power setting, W
    int step = 0;         // tuning step, Hz
    int zoom = 1;         // 1..8, span = 100 kHz / zoom
    int vfo = 0;
    bool atu = false;
    int bat = -1;         // -1 when none
    bool tx = false;
    bool lock = false;
    bool tune = false;
    int tuneS = 0;        // JSON "tune_s"
    bool ulock = false;
    bool cwrise = false;
    QString app;

    bool operator==(const PanelState&) const = default;
};

// Required: freq, mode, flo, fhi, zoom, pre, tx. Every other field is optional and
// defaulted, but if present it must have the right type and be in range.
[[nodiscard]] std::optional<PanelState> parsePanelState(QByteArrayView json);

// ---- Panel text lines ----

enum class PanelLineKind {
    Hello, Role, Ctl, Modes, VolMax, PwrMax, State, SMeter, TxMeters, TxState,
    Pong, Err, Paired, PairingShown, Other
};

struct PanelLine {
    PanelLineKind kind = PanelLineKind::Other;
    QString text;                 // Role, Ctl, Err, Paired, PairingShown: the text after the keyword
    QString version;              // Hello: everything between "hello " and the boot token
    QString boot;                 // Hello: the last token
    int number = 0;               // Modes, VolMax, PwrMax
    double dbm = 0.0;             // SMeter
    double watts = 0.0;           // TxMeters
    double swr = 0.0;
    double alc = 0.0;
    bool tx = false;              // TxState
    quint64 pongSeq = 0;          // Pong: the number its ping carried (0: none)
    std::optional<PanelState> state;  // State
};

// A line longer than kMaxPanelLineBytes, or one that does not parse, is Other.
[[nodiscard]] PanelLine classifyPanelLine(QByteArrayView line);

// ---- Spectrum frame (command table 1.4) ----

struct SpectrumFrame {
    quint32 centreHz = 0;
    quint32 widthHz = 0;
    quint32 seq = 0;
    QVector<qint8> bins;          // lowest frequency first
};

// Header is little endian {u16 0xFFFF, u16 n, u32 centre, u32 width, u32 seq}; the
// frame is exactly 16 + n bytes, 1 <= n <= 4096, width > 0.
[[nodiscard]] std::optional<SpectrumFrame> parseSpectrumFrame(QByteArrayView frame);

// dBm = bin - 3*log2(zoom) - (preamp on ? kPreampGainDb : 0). The radio adds 3 dB
// per zoom doubling and does not remove the preamp's gain from the bins.
[[nodiscard]] std::vector<float> spectrumToDbm(const SpectrumFrame& frame, int zoom, bool preampOn);

// ---- Raw spectrum frame ("psd?", modified firmware only) ----
//
// The radio's spectrum before its screen processing, one frame per "psd?" question, from a
// firmware with the query (OpenX6X00 branch feat/panel-raw-psd, src/remote_psd.h); a stock
// firmware answers "err unknown command psd?" and never sends one. Little endian: {u16 0xFFFC, u16 n,
// u32 centre Hz, u32 span Hz, u32 seq, u8 kind, u8 flags, u8 zoom, u8 0}, then n int16
// tenths of a dB (INT16_MIN: no data). Kind 1 is the X6200 base's PSD, dBm per base bin
// over the base's own span (192/96/48 kHz), no preamp correction; kind 2 the X6100's FFT.

inline constexpr quint16 kRawSpectrumMark = 0xFFFC;
inline constexpr quint8 kRawKindBaseDbm = 1;
inline constexpr quint8 kRawKindIqDb = 2;
inline constexpr quint8 kRawFlagSettling = 0x01;

struct RawSpectrumFrame {
    quint32 centreHz = 0;
    quint32 spanHz = 0;
    quint32 seq = 0;
    quint8 kind = 0;
    quint8 flags = 0;
    quint8 zoom = 0;
    std::vector<float> db;        // NaN where the radio had no data
};

// Exactly 20 + 2n bytes, 1 <= n <= 4096, span > 0, kind 1 or 2; else std::nullopt.
[[nodiscard]] std::optional<RawSpectrumFrame> parseRawSpectrumFrame(QByteArrayView frame);
// "psd?": asks a modified firmware for one raw frame.
[[nodiscard]] QString panelPsdQueryCommand();

// The radio's highest transmit power (firmware BOARD_PWR_MAX). TCI's `drive` is a percent of it.
inline constexpr double kX6200PowerMaxW = 8.0;

// The radio's RIT range (firmware BOARD_RIT_MAX).
inline constexpr int kX6200RitMaxHz = 1500;

// ---- Panel pairing and control (v2, docs/x6200-panel-controls.md section 7) ----

enum class PanelRole { View, Operate, Admin };

// `role ROLE TX NAME`: NAME (free text, may hold spaces) is everything after TX.
struct PanelRoleLine {
    PanelRole role = PanelRole::View;
    bool tx = false;
    QString name;
};
[[nodiscard]] std::optional<PanelRoleLine> parsePanelRole(const QString& text);

enum class PanelControlHolder { None, Local, Tci, Browser };

// `ctl none|local|tci 0`, `ctl browser NAME MINE`: MINE is the last token, NAME
// (Browser only, may hold spaces) what lies between.
struct PanelControl {
    PanelControlHolder holder = PanelControlHolder::None;
    QString name;
    bool mine = false;
};
[[nodiscard]] std::optional<PanelControl> parsePanelCtl(const QString& text);

// `paired TOKEN ROLE TX`. The token is exactly 32 lowercase hex characters.
struct PanelPaired {
    QString token;
    PanelRole role = PanelRole::View;
    bool tx = false;
};
[[nodiscard]] std::optional<PanelPaired> parsePanelPaired(const QString& text);

[[nodiscard]] bool validPanelToken(const QString& token);
// What the radio keeps of a session name: letters, digits, space and ` -_./'`, trailing
// spaces dropped, at most 24 characters (the page's limit; the radio keeps 31).
[[nodiscard]] QString panelSessionName(const QString& wanted);

// The commands AetherSDR sends on the Panel. Each returns std::nullopt for input the
// radio could not take, so nothing unchecked reaches the wire (Constitution VII).
[[nodiscard]] std::optional<QString> panelAuthCommand(const QString& token);
[[nodiscard]] QString panelPairRequestCommand();                       // "pair?"
// pair CODE NAME: CODE exactly six digits, NAME through panelSessionName.
[[nodiscard]] std::optional<QString> panelPairCommand(const QString& code, const QString& name);
[[nodiscard]] QString panelUnpairCommand();                             // "unpair"
[[nodiscard]] QString panelControlTakeCommand();                        // "control take"
// set lock 0/1: the operator's own frequency lock (LOCK, `ulock`); an app's hold stays.
[[nodiscard]] std::optional<QString> panelSetLockCommand(bool locked);
// set agc N, 0 off, 1 slow, 2 fast, 3 auto: for the two TCI cannot ask this firmware for.
[[nodiscard]] std::optional<QString> panelSetAgcCommand(int radioAgc);

// The two Panel commands that key the transmitter (docs/x6200-panel-controls.md
// sections 2 and 9), sent only behind the TX coordinator's fence.
// `tune 1 PRESS` starts a TUNE carrier at the radio's TUNE power; the same line again
// within the radio's 3 s lease keeps it on; `tune 0` stops it. PRESS is new for each
// press (a renewal of an ended tune starts nothing): std::nullopt for 0.
[[nodiscard]] std::optional<QString> panelTuneCommand(bool on, quint32 press);
// The radio's ATU key: held for kAtuHoldMs it starts the tuner's own matching cycle.
// A short press switches the ATU in or out of line instead, so the release must not
// come early.
[[nodiscard]] QString panelAtuKeyCommand(bool down);
// `set atu 0|1`: the ATU out of or into line, a setting (nothing is transmitted). The
// ATU button's bypass sends 0.
[[nodiscard]] QString panelSetAtuCommand(bool inLine);

// Zoom B (docs/x6200-zoom.md): AetherSDR's zoom stays free; the radio's zoom is chosen
// behind it so the bins on screen are as fine as the radio makes them.
// `set zoom N` for N in {1, 2, 4, 8} (the radio's steps), else std::nullopt.
[[nodiscard]] std::optional<QString> panelSetZoomCommand(int zoom);
// The span the radio sends at a zoom: the raw base PSD is 192 kHz over 2^dec with the
// decimation capped at zoom 4 (OpenX6X00 hw_x6200.c PSD_MAX_DEC = 3: 192, 96, 48, 48 kHz);
// the processed Panel spectrum is 100 kHz / zoom.
[[nodiscard]] double x6200RadioSpanHz(int zoom, bool raw);
// The radio zoom whose span is the narrowest that still holds viewHz with a quarter
// again of room (a small drag, a frame slightly off the dial); zoom 1 when none does.
// Raw never asks for 8, which is no finer than 4.
[[nodiscard]] int x6200ZoomForView(double viewHz, bool raw);
// The narrowest view offered: a few dozen raw bins at zoom 4.
inline constexpr double kX6200MinViewHz = 5000.0;
// Where a view of viewHz may sit: the radio's span is centred on the dial, so the view's
// centre is wantedHz kept within (radioSpanHz - viewHz) / 2 of the dial, and the dial
// itself when the view is as wide as the span (no room) or an input is not finite.
[[nodiscard]] double x6200ClampViewCentreHz(double wantedHz, double dialHz, double viewHz,
                                            double radioSpanHz);
// The part of a spectrum (bins evenly over spanHz centred on centreHz) that covers viewHz
// centred on viewCentreHz, at the source's bin width (nearest bin, no interpolation, so
// the values stay the radio's). Where the view runs past the source, floorDbm. At least
// one bin, at most 4096; empty for an empty or non-finite source.
[[nodiscard]] std::vector<float> cropSpectrumToView(const std::vector<float>& bins, double centreHz,
                                                    double spanHz, double viewCentreHz, double viewHz,
                                                    float floorDbm);

// The receive front end (P3, docs/x6200-panel-controls.md section 8). Each `set` the
// radio takes as a number; the server reads only digits (`set nr on` is OFF), so the
// switches go out as 0/1 and the levels as 0..100, nothing else.
enum class PanelRxControl { RfGain, Preamp, Attenuator, NoiseBlanker, NoiseReduction, Squelch };
inline constexpr int kPanelRxControlCount = 6;
// The control's value in a state: rfg and sql 0..100, the switches 0/1.
[[nodiscard]] int panelRxValue(PanelRxControl control, const PanelState& state);
// The highest value the control takes (100, or 1 for a switch).
[[nodiscard]] int panelRxMaximum(PanelRxControl control);
// `set rfg|pre|att|nb|nr|sql VALUE`; std::nullopt outside 0..panelRxMaximum.
[[nodiscard]] std::optional<QString> panelSetRxCommand(PanelRxControl control, int value);

// The keychain id for one radio: lowercase hex SHA-256 of "x6200|<host>|<port>", host
// lowercased and trimmed. 64 characters, the scoped-credential guard's length.
[[nodiscard]] QString x6200CredentialId(const QString& host, quint16 panelPort);

}  // namespace AetherSDR::xiegu

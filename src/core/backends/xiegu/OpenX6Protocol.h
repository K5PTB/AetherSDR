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

// Pure codecs for the OpenX6X00 firmware's two sockets (docs/x6200-command-table.md):
// the Panel (text + a binary spectrum frame) and the TCI audio stream. No I/O and no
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
inline constexpr quint32 kTciAudioHeaderBytes = 64;
inline constexpr quint32 kMaxTciAudioSamples = 16384;
inline constexpr qsizetype kMaxTciTextBytes = 64 * 1024;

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

// ---- TCI audio frame (command table 2.2) ----

struct TciAudioHeader {
    quint32 receiver = 0;
    quint32 sampleRate = 0;
    quint32 format = 0;       // 0 int16, 1 int24, 2 int32, 3 float32
    quint32 codec = 0;
    quint32 crc = 0;
    quint32 length = 0;       // samples, all channels
    quint32 type = 0;         // 0 IQ, 1 RX audio, 2 TX audio, 3 TX_CHRONO
    quint32 channels = 0;
};

inline constexpr quint32 kTciFormatFloat32 = 3;
inline constexpr quint32 kTciTypeRxAudio = 1;
inline constexpr quint32 kTciTypeTxAudio = 2;
inline constexpr quint32 kTciTypeTxChrono = 3;
// Largest TX chunk either side may name; the radio asks for 512 at 24 kHz.
inline constexpr quint32 kMaxTciTxSamples = 4096;

struct TciAudioFrame {
    TciAudioHeader header;
    std::vector<float> samples;   // header.length samples
};

// M1 accepts only float32 mono: type 0..3, format 3, channels 1, length <= 16384,
// payload exactly length * 4 bytes, every sample finite.
[[nodiscard]] std::optional<TciAudioFrame> parseTciAudio(QByteArrayView frame);

// The 64-byte header (16 x u32 little endian, the last 8 reserved and zero).
[[nodiscard]] QByteArray encodeTciAudioHeader(const TciAudioHeader& header);

// ---- TCI text ----

struct TciCommand {
    QString name;
    QStringList args;
};

// Splits a frame on ';' into trimmed commands, `name:args` on the first ':' and the
// args on ','. Empty commands are dropped; a frame over kMaxTciTextBytes yields none.
[[nodiscard]] std::vector<TciCommand> parseTciText(const QString& frame);

// The only commands the backend sends on the TCI socket: the RX audio setup (M1) ...
[[nodiscard]] QString tciAudioSampleRateCommand();
[[nodiscard]] QString tciAudioSampleTypeCommand();
[[nodiscard]] QString tciAudioChannelsCommand();
[[nodiscard]] QString tciAudioStartCommand();
[[nodiscard]] QString tciAudioStopCommand();

// ... and the four M2 controls, receiver 0 only. Each returns std::nullopt for input
// the radio could not take, so nothing out of range ever reaches the wire.
// vfo:0,0,HZ; for 0 <= hz <= 9 999 999 999 (ten digits).
[[nodiscard]] std::optional<QString> tciVfoCommand(qint64 hz);
// modulation:0,NAME; for the radio's mode index 0..9 (lsb digl usb digu cw cwr am nfm sam wfm).
[[nodiscard]] std::optional<QString> tciModulationCommand(int radioMode);
// rx_filter_band:0,LO,HI; for 0 <= lo < hi <= 999 999 (the radio's own edges, never signed).
[[nodiscard]] std::optional<QString> tciFilterCommand(int loHz, int hiHz);
// agc_mode:0,NAME; for the radio's AGC index 0..3 (off slow fast auto).
[[nodiscard]] std::optional<QString> tciAgcCommand(int radioAgc);
// RIT over TCI (the Panel has none): `rit_offset:0,HZ;`, the radio's one RIT value, 0 =
// off, within +-kX6200RitMaxHz (board.h BOARD_RIT_MAX); std::nullopt outside. The radio
// answers every client with `rit_offset:0,HZ;` when it changes, and a refused change with
// its value as it is.
inline constexpr int kX6200RitMaxHz = 1500;
[[nodiscard]] std::optional<QString> tciRitOffsetCommand(int hz);

// ... and the M3 transmit commands, receiver 0 only.
// trx:0,true,tci; keys with the TX audio coming from this client; trx:0,false; unkeys.
[[nodiscard]] QString tciTrxStartCommand();
[[nodiscard]] QString tciTrxStopCommand();
// drive:0,N; for an integer 0 <= percent <= 100, else std::nullopt.
[[nodiscard]] std::optional<QString> tciDriveCommand(int percent);

// CW text over TCI (docs/x6200-panel-controls.md section 11): `cw_macros:0,TEXT;` keys
// TEXT with the radio's own keyer at its KEY Speed, in CW and CW-R only; it is a start
// like a key (refused: `trx:0,false;`), more text while it plays waits on the radio
// (OpenX6X00 CW_QUEUE, 1024 bytes, beyond which the radio drops it with no answer), and
// the session ends with `cw_macros_empty:0;`. `cw_macros_stop;` stops it.
// The text carries only what the radio can key (morse_code.c): letters, digits, space
// and ! " $ ' , - . / : ; = ? @ _ . TCI's stand-ins replace the separators (: as ^, ,
// as ~, ; as *). A text the radio would key nothing of is refused here: the radio
// ignores it without an answer.
inline constexpr int kX6200CwTextMax = 250;      // characters in one cw_macros
inline constexpr int kX6200CwQueueMax = 1000;    // characters waiting, under CW_QUEUE
struct TciCwText {
    std::optional<QString> command;   // the line, or std::nullopt with...
    QString rejection;                // ...the operator-facing reason
};
[[nodiscard]] TciCwText tciCwMacrosCommand(const QString& text);
[[nodiscard]] QString tciCwMacrosStopCommand();

// The radio's drive <-> watts map (firmware BOARD_PWR_MIN/MAX): linear, watts =
// 0.1 + drive * 7.9 / 100.
inline constexpr double kX6200PowerMinW = 0.1;
inline constexpr double kX6200PowerMaxW = 8.0;
// The drive percent the firmware reports for a watt setting, lround((W - 0.1) * 100 / 7.9)
// clamped to 0..100; a non-finite value reads as 0.
[[nodiscard]] int driveForWatts(double watts);
// The watts a drive percent (clamped to 0..100) stands for.
[[nodiscard]] double wattsForDrive(int percent);

// ---- TCI transmit audio ----

// The radio's TX_CHRONO: exactly the 64-byte header, no payload, type 3, in OUR audio
// format (float32, 24 kHz, one channel), 1 <= length <= kMaxTciTxSamples. Returns the
// samples it asks for; a chrono in any other format must not be answered in ours.
[[nodiscard]] std::optional<quint32> parseTciChrono(QByteArrayView frame);

// A TX audio frame (header type 2, receiver 0, 24 kHz float32 mono, length n) followed
// by n float32 samples. std::nullopt unless 1 <= n <= kMaxTciTxSamples. A non-finite
// sample is sent as silence and the rest are clamped to [-1, 1].
[[nodiscard]] std::optional<QByteArray> encodeTciTxAudio(const std::vector<float>& mono);

// The LAST `trx` command of one TCI text frame whose args are exactly "0" and a bool
// (true/false, any case; a further arg is ignored): that bool. std::nullopt when there is none.
[[nodiscard]] std::optional<bool> parseTciTrxReply(const QString& text);
// The last `rit_offset:0,HZ;` in a TCI text message, if any.
[[nodiscard]] std::optional<int> parseTciRitOffset(const QString& text);
// Whether a TCI text message carries `cw_macros_empty:0;` (this client's CW is over).
[[nodiscard]] bool parseTciCwMacrosEmpty(const QString& text);
// The radio's KEY Speed from the last `cw_macros_speed:N;` or `cw_keyer_speed:N;` (also
// with the transceiver first, `:0,N;`), told on connect and on every change; 5..100 WPM.
[[nodiscard]] std::optional<int> parseTciCwSpeed(const QString& text);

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
// set freq HZ, 0 < hz <= 9 999 999 999 (the radio checks its own ranges too).
[[nodiscard]] std::optional<QString> panelSetFreqCommand(qint64 hz);
[[nodiscard]] std::optional<QString> panelSetModeCommand(int radioMode);       // 0..9
// set filter LO HI with 0 <= lo < hi <= 999 999: the radio itself checks no range.
[[nodiscard]] std::optional<QString> panelSetFilterCommand(int loHz, int hiHz);
[[nodiscard]] std::optional<QString> panelSetAgcCommand(int radioAgc);         // 0..3
// set lock 0/1: the operator's own frequency lock (LOCK, `ulock`); an app's hold stays.
[[nodiscard]] std::optional<QString> panelSetLockCommand(bool locked);
// set pwr in TENTHS of a watt, 1..80 (0.1..8.0 W on the X6200).
[[nodiscard]] std::optional<QString> panelSetPowerCommand(int tenths);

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

// ---- Mode, AGC and filter vocabulary ----

// The radio's mode index (0..9) <-> AetherSDR's neutral mode names, the strings
// IcomModels.cpp / CivCodec.cpp use: CW-R is "CWL" and the narrow FM is "FM".
[[nodiscard]] std::optional<QString> neutralModeForRadio(int radioMode);
[[nodiscard]] std::optional<int> radioModeForNeutral(const QString& neutralMode);
// The names the slice's mode list offers, in radio index order.
[[nodiscard]] QStringList neutralModeList();
// The radio receives WFM but cannot transmit it.
[[nodiscard]] QStringList neutralReceiveOnlyModes();

// Radio AGC 0..3 <-> the neutral "off" / "slow" / "med" / "fast". The radio's "auto"
// has no neutral name and reads as "med" (as the Icom backend collapses its own).
[[nodiscard]] std::optional<QString> neutralAgcForRadio(int radioAgc);
[[nodiscard]] std::optional<int> radioAgcForNeutral(const QString& neutralAgc);

struct FilterEdges {
    int lowHz = 0;
    int highHz = 0;
};

// The slice's filter edges, signed relative to the slice frequency like the Icom
// backend's (CivCodec.cpp passbandForModeAndFilter): the lower sidebands (LSB, DIGL)
// run below the dial, the upper ones above, and CW, AM, SAM, FM and WFM straddle it.
[[nodiscard]] FilterEdges sliceFilterEdges(int radioMode, int flo, int fhi);

// The radio's own filter edges (positive, flo < fhi), as the Panel reports them.
struct RadioFilter {
    int flo = 0;
    int fhi = 0;
};

// The inverse of sliceFilterEdges for the slice's lowHz/highHz in the radio's CURRENT
// mode: the lower sidebands read the edges below the dial, the upper ones above; CW
// takes the width and places it about the key tone (keyTone is the Panel's `kt`); the
// AM family keeps the radio's current low edge (currentFlo) and sets the high edge.
// std::nullopt when the result would have flo >= fhi, a negative edge, or fhi > 20000.
// The round trip is exact where the forward map is invertible (CW loses 1 Hz on an odd width).
[[nodiscard]] std::optional<RadioFilter> radioFilterForSlice(int radioMode, int lowHz, int highHz,
                                                              int keyTone, int currentFlo);

}  // namespace AetherSDR::xiegu

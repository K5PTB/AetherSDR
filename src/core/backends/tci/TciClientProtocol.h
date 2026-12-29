#pragma once

#include "core/TciAudioHeader.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <optional>
#include <vector>

// The client side of TCI 2.1 (docs/specs/tci): what AetherSDR says to, and reads from,
// somebody else's TCI server. Pure codecs, no I/O, so this is the one place untrusted
// server bytes are validated (Constitution VII): sizes are checked before anything is
// allocated from them, and a malformed input is std::nullopt or skipped.
//
// Only what TCI 2.1 defines is sent. A server that lacks a command, or gets one wrong,
// is fixed in that server.
namespace AetherSDR::tci {

// ---- Text ----

struct Command {
    QString name;          // lower case
    QStringList args;      // trimmed
};

inline constexpr qsizetype kMaxTextBytes = 64 * 1024;

// Splits a text frame, which may carry many commands, on ';', each on its first ':' and
// its arguments on ','. A frame over kMaxTextBytes yields none.
[[nodiscard]] std::vector<Command> parseCommands(const QString& text);

[[nodiscard]] std::optional<qint64> argInt(const Command& c, int i);
[[nodiscard]] std::optional<double> argDouble(const Command& c, int i);
// true/false or 1/0, any case; anything else is std::nullopt.
[[nodiscard]] std::optional<bool> argBool(const Command& c, int i);

// The only texts the client sends. Each returns std::nullopt for a value that has no
// place on the wire. `receiver` is TCI's transceiver number, 0..9.
[[nodiscard]] QStringList audioFormatCommands();      // 24 kHz, float32, mono
[[nodiscard]] QString audioStartCommand(int receiver);
[[nodiscard]] QString audioStopCommand(int receiver);
[[nodiscard]] QString rxSensorsCommand(int intervalMs);
[[nodiscard]] QString txSensorsCommand(int intervalMs);
[[nodiscard]] std::optional<QString> vfoCommand(int receiver, qint64 hz);
[[nodiscard]] std::optional<QString> modulationCommand(int receiver, const QString& name);
[[nodiscard]] std::optional<QString> filterCommand(int receiver, int lowHz, int highHz);
[[nodiscard]] std::optional<QString> agcCommand(int receiver, const QString& word);
enum class Offset { Rit, Xit };
// The radio's own noise controls: TCI has them as switches, without a level.
enum class NoiseControl { Nb, Nr, Anf, Notch };
constexpr int kNoiseControls = 4;
// rx_nb_enable and so on.
[[nodiscard]] QString noiseCommandName(NoiseControl which);
[[nodiscard]] QString noiseCommand(NoiseControl which, int receiver, bool on);
[[nodiscard]] QString offsetEnableCommand(Offset which, int receiver, bool on);
[[nodiscard]] std::optional<QString> offsetCommand(Offset which, int receiver, int hz);
[[nodiscard]] std::optional<QString> driveCommand(int receiver, int percent);
[[nodiscard]] QString lockCommand(int receiver, bool on);
[[nodiscard]] QString squelchCommand(int receiver, bool on);
inline constexpr int kSquelchMinDb = -140;       // TCI's range: -140..0
[[nodiscard]] std::optional<QString> squelchLevelCommand(int receiver, int db);
inline constexpr int kVolumeMinDb = -60;         // TCI's range: -60 (silent)..0
// The radio's own volume, not AetherSDR's.
[[nodiscard]] std::optional<QString> volumeCommand(int db);
[[nodiscard]] QString muteCommand(bool on);
[[nodiscard]] std::optional<QString> tuneDriveCommand(int receiver, int percent);
// Keys the transmitter with a steady carrier, until it is sent with false.
[[nodiscard]] QString tuneCommand(int receiver, bool on);
// Keys the transmitter. withAudio: the transmit audio comes from this client
// (`trx:N,true,tci;`), else from wherever the radio takes it (`trx:N,true;`).
[[nodiscard]] QString keyCommand(int receiver, bool withAudio);
[[nodiscard]] QString unkeyCommand(int receiver);

// CW text for the radio's own keyer. ':' ',' and ';' go out as TCI's stand-ins ^ ~ *.
inline constexpr int kCwTextMax = 250;      // characters in one cw_macros
struct CwText {
    std::optional<QString> command;         // the line, or std::nullopt with...
    QString rejection;                      // ...the operator-facing reason
};
[[nodiscard]] CwText cwMacrosCommand(int receiver, const QString& text);
[[nodiscard]] QString cwMacrosStopCommand();

// Exactly the texts the builders above can make. The link refuses anything else, so a
// keying text can only ever be one of those above.
[[nodiscard]] bool isAllowedText(const QString& text);

// ---- Binary audio ----

inline constexpr quint32 kSampleRateHz = 24000;      // what audioFormatCommands() asks for
inline constexpr quint32 kFormatFloat32 = 3;
inline constexpr quint32 kTypeRxAudio = 1;
inline constexpr quint32 kTypeTxAudio = 2;
inline constexpr quint32 kTypeTxChrono = 3;
inline constexpr quint32 kMaxAudioSamples = 16384;   // in one received frame
inline constexpr quint32 kMaxTxSamples = 4096;       // in one transmit request

struct AudioFrame {
    int receiver = 0;
    quint32 sampleRate = 0;
    quint32 type = 0;
    std::vector<float> mono;                // a stereo frame as the mean of its channels
};
// float32 with one or two channels, the payload exactly the length the header gives, and
// every sample finite.
[[nodiscard]] std::optional<AudioFrame> parseAudio(QByteArrayView frame);

struct TxRequest {
    int receiver = 0;
    int frames = 0;                         // samples per channel
    int channels = 1;
};
// The server's TX_CHRONO: the header alone, in the format we asked for.
[[nodiscard]] std::optional<TxRequest> parseTxChrono(QByteArrayView frame);

// The answer to a TX_CHRONO, `mono` copied to each channel. A non-finite sample goes out
// as silence, the rest clamped to [-1, 1]. std::nullopt for a size no request can have.
[[nodiscard]] std::optional<QByteArray> encodeTxAudio(int receiver, const std::vector<float>& mono,
                                                      int channels);
[[nodiscard]] QByteArray encodeHeader(const TciAudioHeader& header);

// ---- Vocabulary ----

// TCI's modulation name to AetherSDR's mode name (cwr is "CWL"); std::nullopt for one
// AetherSDR has no mode for.
[[nodiscard]] std::optional<QString> neutralMode(const QString& tciName);
// The name to send for `mode`: the server's own spelling from its modulations_list.
// std::nullopt when the server does not offer it.
[[nodiscard]] std::optional<QString> tciModeFor(const QString& mode, const QStringList& serverModes);

// AGC: TCI 2.1 has normal, fast and off. "slow" and "auto", which some servers report,
// are shown but never asked for.
[[nodiscard]] std::optional<QString> neutralAgc(const QString& word);
[[nodiscard]] std::optional<QString> agcWordFor(const QString& neutral);

struct FilterEdges {
    int lowHz = 0;
    int highHz = 0;
    bool operator==(const FilterEdges&) const = default;
};
// TCI 2.1 does not say how the edges of CW and of the two-sided modes are measured, and
// servers differ. CW: about the carrier (tcid, -400..400) or about the key tone
// (OpenX6X00, 300..1100). AM, FM and the like: both sides (tcid, -4000..4000) or one side
// standing for both (OpenX6X00, 0..4000). The slice always gets edges about its own
// frequency; the server always gets back the form it uses.
[[nodiscard]] FilterEdges sliceFilter(const QString& mode, FilterEdges server);
// `reported` is what the server last sent in this mode, which shows its form.
// std::nullopt for edges that make no filter.
[[nodiscard]] std::optional<FilterEdges> serverFilter(const QString& mode, FilterEdges slice,
                                                      FilterEdges reported);

}  // namespace AetherSDR::tci

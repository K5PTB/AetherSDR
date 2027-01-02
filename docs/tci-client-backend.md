# TCI client backend (family `tci`)

AetherSDR as a TCI **client**: any radio behind a TCI 2.1 server is one more radio family.
This is the other direction from `TciServer`, which offers AetherSDR's own radio to TCI
programs. The specification is in [`docs/specs/tci`](specs/tci/).

| Part | File |
|---|---|
| Codec: text, audio frames, modes, filter forms. No I/O | `src/core/backends/tci/TciClientProtocol` |
| The session, with one whitelisted send path | `src/core/backends/tci/TciClientLink` |
| The WebSocket under it, replaceable in tests | `src/core/backends/tci/TciTransport` |
| One control's outstanding request | `src/core/backends/tci/TciControlRequest.h` |
| The backend | `src/core/backends/tci/TciClientBackend` |

Connect with **Connect by IP > TCI server** and `host` or `host:port`. Without a port it is
50001, ExpertSDR3's. TCI has no login, so use it on a trusted network. AetherSDR's own TCI
server starts from the same port: a connection to it is refused (`TciOwnListeners`).

## Rules

- **Only TCI 2.1 is sent.** No extensions. What a server lacks or gets wrong is fixed in
  that server.
- **The server owns every setting.** A setter asks; the model moves when the server reports
  the value. TCI does not say when it refuses, so a request that is not reported within
  2.5 s is undone on screen. A later report wins over that. A filter the radio took
  differently (its nearest one) is shown at once.
- **A control is offered once its value has been reported.** TCI has no list of what a radio
  can do, and a value may first come after `ready`.
- **Nothing is set while the radio transmits.** A new frequency would move the transmitter.
- One receiver: TCI's receiver 0 is slice 0. The commands carry the receiver number, so
  more can follow.

## Receive only

The backend declares no transmitter (`canTransmit` is false), and it has no code that could key
one, set its power or send transmit audio. The whitelist (`isAllowedText`) refuses such a command,
and `tci_client_protocol_test` pins them by name. The operator can still transmit at the radio;
receive audio is muted meanwhile.

## Where servers differ

| | tcid | OpenX6X00 (Xiegu X6200) | Here |
|---|---|---|---|
| CW filter edges | about the carrier, -400..400 | about the key tone, 300..1100 | the slice gets them about its frequency, the server its own form |
| AM, FM filter edges | both sides, -4000..4000 | one side for both, 0..4000 | the same |
| AGC | normal, fast, off | off, slow, fast, auto; ignores `normal` | sends TCI's three, shows the others |
| RIT | an on/off and an offset | one value, 0 = off | On brings the last offset back |
| Filter request | a width only: the edges come back where tcid puts them | both edges | what the server reports |
| Audio | only with a sound device | always | the greeting's `audio_*` lines decide |

## Squelch and volume

The squelch level (`sql_level`, -140..0 dB) is shown as 0..100 %, and greyed for a server that
reports only `sql_enable`. `volume` is the radio's own, shown as the radio's line out; AetherSDR's
volume on this computer is separate. Its mute (`mute`) is offered once the server has reported
it; a server that has only the volume leaves the mute button greyed.

## Not there yet

- **Spectrum.** TCI has it only as raw IQ, which neither server sends. The pan is empty
  and says so (`RadioCapabilities::panWithoutSpectrum`). It can be zoomed (5 kHz to 4 MHz)
  and dragged, to click-tune along the band plan; nothing of that is sent. The view moves by
  itself only when the radio is tuned outside it.
- Transmit, and with it power, TUNE, CW text and split.
- APF.
- A level for NB, NR and ANF, and the manual notch's frequency: TCI 2.1 has only the
  switches (`rx_nb_enable`, `rx_nr_enable`, `rx_anf_enable`, `rx_nf_enable`).
- Greying a control the server reports but never lets anyone change.
- A resampler: audio is asked for at 24 kHz, and any other rate is dropped with a warning.

## Tests

`tci_client_protocol_test` and `tci_client_backend_test`. Neither opens a socket: the greetings
of the two servers are fed in through an injected `TciTransport`. To try it without a radio:
`tcid -m 1 --audio dummy`, then connect to `127.0.0.1:50002`.

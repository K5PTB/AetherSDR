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
  2.5 s is undone on screen. A later report wins over that. A filter or a power the radio
  took differently (its nearest filter, less power on battery) is shown at once.
- **A control is offered once its value has been reported.** TCI has no list of what a radio
  can do, and a value may first come after `ready`.
- **Nothing is set while transmitting.**
- One receiver: TCI's receiver 0 is slice 0. The commands carry the receiver number, so
  more can follow.

## Transmit

- A key is sent once, `trx:0,true,tci;` when the server described an audio stream in its
  greeting, else `trx:0,true;`. It is never repeated.
- With audio, the key counts as taken at the server's first request for audio
  (`TX_CHRONO`). `trx:0,true` alone may be the operator at the radio. Without one in 2 s the
  key is withdrawn.
- An unkey is never gated, and goes out before the socket closes.
- At the end of generated audio, `finishTxAudio()` gives the audio still queued here plus an
  allowance for the server: 220 ms and the last round trip (150 ms at most), so 620 ms in
  all at most. The producer keeps PTT for that long; a stop or an abort does not wait.
- When the link is lost, no unkey can reach the radio: only the server can stop it, and the
  operator is told to check. tcid unkeys at once when the connection closes, and when the
  client falls silent after 2.0 to 3.0 s (measured with a simulated radio, 60 runs,
  2026-12-29). OpenX6X00 unkeys 500 ms after the last transmit audio (its source; not
  measured). TCI 2.1 asks nothing of a server here, so another one may not stop at all.
- Requests for audio that fall 500 ms behind real time end the transmission: an unkey would
  reach the radio as late. Keying then waits until the radio is on receive and a ping comes
  back within 250 ms.

## Where servers differ

| | tcid | OpenX6X00 (Xiegu X6200) | Here |
|---|---|---|---|
| CW filter edges | about the carrier, -400..400 | about the key tone, 300..1100 | the slice gets them about its frequency, the server its own form |
| AM, FM filter edges | both sides, -4000..4000 | one side for both, 0..4000 | the same |
| AGC | normal, fast, off | off, slow, fast, auto; ignores `normal` | sends TCI's three, shows the others |
| RIT | an on/off and an offset | one value, 0 = off | On brings the last offset back |
| Filter request | a width only: the edges come back where tcid puts them | both edges | what the server reports |
| Audio | only with a sound device | always | the greeting's `audio_*` lines decide |

## TUNE

`tune` is the server's own carrier, at its `tune_drive` power, and a server need not limit how
long it lasts (tcid stops after 30 s). AetherSDR stops it after 15 s, when the TX button goes off and
when the session ends. A stop sends `tune:0,false;` and an unkey, and is never gated.

## Squelch and volume

The squelch level (`sql_level`, -140..0 dB) is shown as 0..100 %, and greyed for a server that
reports only `sql_enable`. `volume` is the radio's own, shown as the radio's line out; AetherSDR's
volume on this computer is separate. Its mute (`mute`) is offered once the server has reported
it; a server that has only the volume leaves the mute button greyed.

## No split for now

AetherSDR's split creates a second slice and moves transmit to it. There is one receiver here, so
one slice, and VFO B is not emulated as another: it could not be listened to. The Split button is
greyed, and `split_enable` is never sent. While the server reports it on, nothing is keyed from
here: the radio would transmit on VFO B, which is not shown. Not excluded for good: it needs a
way to fit AetherSDR's split.

## The TX button

There is one slice, so its TX button is AetherSDR's own transmit switch
(`RadioCapabilities::operatorTxSwitch`). Off, every key from AetherSDR is refused with the
reason, and an over in progress is unkeyed. Nothing is sent to change the radio: its own PTT
and other clients of the server still transmit. Only the button turns it on again. A program
that asks AetherSDR for the TX slice is refused, and the switch is remembered for each radio over a
reconnect and a restart.

## An RTL-SDR on the panadapter (prototype)

A TCI radio sends no spectrum, so a second receiver can give one. The gold line at the bottom of
the VFO flag, **Add RTL-SDR for panadapter**, or **Tools > RTL-SDR Panadapter...**, opens the
settings. They are kept for each radio model, as the server names it. Once it is chosen the line
names the receiver, or says what is wrong, with an X that ends it.

- **Which dongle:** one in this computer, or one that another computer shares with `rtl_tcp`. It
  cannot be a radio tab of its own at the same time.
- **On its own antenna** it is tuned to the radio's frequency, a little to the side so that its own
  carrier is off the screen, and again only when the view leaves what it receives.
- **On the radio's antenna through a directional coupler** it is tuned the same way. The settings
  give the attenuation to the dongle, which is added to the levels on the pan. Of 100 W, a 20 dB coupler can pass 1 W, and about
  10 mW can destroy a dongle, so it needs a transmit/receive switch too. **Not tried on a radio.**
- **On the radio's IF output** it stays at the IF while the radio tunes. The settings give the IF
  frequency, whether the IF is reversed (a K3 is on 6 m, and is not on HF), how far above the dial the
  middle of the IF lies in each mode, and an adjustment of the level when the tap is weaker or stronger than the antenna. **Not tried on a radio yet.**
  `RtlIfOutputs.h` has what is published about a few radios, which the settings start with. A K3 also
  moves its IF in CW with the width of the filter, which is not followed.
- Nothing it hears is played, measured or decoded. Transmit is not affected: the operator listens
  on the radio. `RadioCapabilities::panSpectrumSource` offers the line and says what is on the pan;
  the adaptive receive filter does not run on it.
- While the radio transmits the spectrum goes on. The waterfall does too, all of it, with **Show TX in
  Waterfall** on (Radio Setup > Transmit, kept for each radio), and waits with it off. TCI itself
  sends no spectrum of the transmission, so without a second receiver there is nothing to show.
- Below 24 MHz, where the tuner does not reach, most dongles sample the antenna directly, which a V3
  needs for HF. An RTL-SDR Blog V4 or V4 Lite must not: its driver converts up to the tuner. Both say
  what they are over USB. Over `rtl_tcp` a V4 is known by its tuner and a Lite is not, so there is a
  setting. **Not tried with a V4.**
- `rtl_tcp` has no password and sends 16 bits for every sample: 4 Mbit/s for the narrowest view.
- When the picture ends the pan is cleared. A receiver that had worked is tried again ten times.

### Protecting the dongle

An RTL-SDR is made for signals far below a microwatt. About 10 mW (+10 dBm) at its input can destroy
it; this is a rule of thumb, not a figure of its maker. Nothing AetherSDR does protects it, also
when the picture waits while the radio transmits.

| Transmitter | Into the dongle through a 20 dB coupler |
|---|---|
| 5 W | 50 mW |
| 10 W | 100 mW |
| 100 W | 1 W |

- **A coupler** needs a transmit/receive switch that disconnects the dongle, worked by the radio's PTT
  line. The table leaves out the coupler's directivity, which keeps most of this away from the dongle
  only while the SWR is good and the plugs are the right way round.
- **A splitter** in the antenna line is worse: it passes more, and few survive the transmitter.
- **An antenna of its own** is a risk too when it is near. Between two antennas that are 20 to 30 dB
  apart, 100 W brings 100 mW to 1 W. Keep them well apart, and put a receive limiter before the dongle.
- **At another place, with `rtl_tcp`,** distance does the work.
- **An IF output** must be one made for a receiver, or a tap with a buffer. It carries the transmitted
  signal too, at a level that depends on the radio: about -30 dBm at one IC-7100 tap (KV5R).
- Try it first with the radio on a dummy load and at its lowest power.

False signals all over the picture are overload, far below what does damage: turn the gain down.

`RtlPanFeed` does this. It reads the dongle with the device classes and the spectrum code of the
RTL-SDR backend, on its own thread, and does not touch `RtlSdrBackend`. `RtlPanGeometry` is the
arithmetic for both connections.

## A KiwiSDR on the panadapter (prototype)

Instead of the RTL-SDR, the spectrum can be a KiwiSDR's or a Web-888's. The line under the VFO flag
then says **Add spectrum for panadapter** and opens a list of both: the RTL-SDR's settings, and the
saved KiwiSDRs with the one last used with this radio first. **Tools > KiwiSDR Panadapter** lists
them too. One of the two is on at a time; choosing one ends the other.

- `KiwiPanFeed` uses only the waterfall rows. The receiver's audio is not asked for
  (`KiwiSdrClient::setWaterfallOnly`), which measured on two public receivers is a half to a third
  of the data. Its S-meter, squelch and AGC go nowhere.
- Transmit is not affected, so the rule for a pan whose receiver is a KiwiSDR
  (`RadioModel::setPanTransmitInhibited`) does not apply: the operator hears the local radio.
- It takes one user place at the receiver. A full receiver ends it; a lost one is tried again. It
  ends with the session and is never started by itself.
- Most KiwiSDRs stop at 30 MHz.

## Not there yet

- **Spectrum.** TCI has it only as raw IQ, which neither server sends. The pan is empty
  and says so (`RadioCapabilities::panWithoutSpectrum`). It can be zoomed (5 kHz to 4 MHz)
  and dragged, to click-tune along the band plan; nothing of that is sent. The view moves by
  itself only when the radio is tuned outside it.
- APF, CW speed.
- A level for NB, NR and ANF, and the manual notch's frequency: TCI 2.1 has only the
  switches (`rx_nb_enable`, `rx_nr_enable`, `rx_anf_enable`, `rx_nf_enable`).
- Greying a control the server reports but never lets anyone change.
- The radio's rated power: TCI gives the setting in percent and never says of how many watts.
  It is published as not known; the power meter shows the watts the server reports.
- A resampler: audio is asked for at 24 kHz, and any other rate is dropped with a warning.

## Tests

`tci_client_protocol_test` and `tci_client_backend_test`, and `rtl_pan_feed_test` for the RTL-SDR on the
panadapter. None opens a socket or a dongle: the greetings
of the two servers are fed in through an injected `TciTransport`. To try it without a radio:
`tcid -m 1 --audio dummy`, then connect to `127.0.0.1:50002`.

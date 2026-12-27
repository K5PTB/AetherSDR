# X6200 backend: design note (draft for review)

Status: design agreed 2026-12-07 (Paul accepted D1-D6 as recommended); nothing built yet. Branch `feat/x6200-backend` (K5PTB fork), worktree
`~/AetherSDR-x6200`, base upstream `579c403f8` (2026-12-06). Personal effort; not an
upstream PR (moratorium on new radios).

Goal: a Flex-like operating experience on a QRP radio. AetherSDR drives a Xiegu X6200 running
OpenX6X00 firmware (v0.3.14 tested) over the network: one slice, one panadapter, AetherSDR's
DSP (noise reduction above all) on the radio's audio.

Decisions are marked **D1..D7** and collected at the end, with the outcome.

## 1. What the radio offers (all observed on Paul's radio, 2026-12-06/07)

Two WebSocket servers, both reachable over the tailnet (`x6200.tail1426fe.ts.net`):

| Socket | Gives | Verified |
|---|---|---|
| **Panel**, port 50002 | Full state as JSON (`state {...}`: freq, mode, filter, AGC, preamp, att, NB, NR, squelch, RF gain, volume, power in W, step, zoom, ATU, lock, tx, tune); S-meter `m <dBm>` ~10/s; TX meters `t W SWR ALC`; `tx 0/1`; bands and band plan; DX spots; spectrum as binary frames (1024 int8 dB bins + centre + width + sequence), ~8-10/s | read-only probes |
| **TCI**, port 50001 (ExpertSDR3 1.9, modelled on AetherSDR's own TCI server) | RX audio (24 kHz float32 mono, 1024-sample frames); TX audio (radio pulls with TX_CHRONO every 21.3 ms, client answers AT_TX); `trx` keying; `vfo`, `modulation`, `rx_filter_band`, `agc_mode`, RIT, `drive`; `tx_sensors` every 200 ms while keyed | RX audio decoded 20 FT8 msgs in 45 s via WSJT-X; TX run 2 into a dummy load: PASS, 3.0 s, 0.6 W, SWR 1.00 |

Firmware facts the backend depends on (source: OpenX6X00 `main` e96d159):
- A new Panel connection is view-only. Control via the Panel needs pairing (`pair?` shows a
  6-digit code on the radio's screen, `pair CODE NAME` returns a token; the FIRST pairing ever
  becomes admin) and `control take`.
- TCI has no pairing: `/mnt/tci.conf` trust=operate (default) lets any TCI client tune, change
  mode and key. A TCI set takes control automatically unless the radio is on the air; a
  transmission's control is handed back when it ends.
- Ask before TX: a TCI start may be refused (`trx:0,false`) while the radio asks on its screen;
  after "Allow once" only the NEXT start keys. (On Paul's radio it currently keys at once.)
- Radio-side TX stops: 500 ms without TCI audio; 3 minutes absolute.
- Idle rules: Panel pings after 10 s of client silence and drops at 30 s; TCI pings at 20 s,
  drops at 60 s. (QWebSocket answers pings itself; the backend must not block its event loop.)

Limits found in testing:
- Spectrum bins are display values: radio dBm per **base** bin plus 3 dB per zoom doubling;
  the preamp's gain is NOT removed (+9 dB at 7 MHz) although the S-meter's is.
- The baseband reports nothing below -126 dBm (byte 0) and its bins are coarse (375 Hz at zoom
  1, 94 Hz at zoom 4). Weak signals that decode easily (FT8 at -5 dB SNR) do not show as
  signals; with the preamp the FT8 sub-band shows as a ~2.5 dB hump.
- Only 1 dB steps; int8 on the wire.

## 2. Architecture

New directory `src/core/backends/xiegu/` (name per **D1**), in namespace `AetherSDR::xiegu`:

| File | Role | Network? |
|---|---|---|
| `OpenX6Protocol.{h,cpp}` | Pure codecs: Panel `state` JSON -> `OpenX6State`; spectrum frame -> bins + centre/width (bounds-checked); `m`/`t`/`tx` lines; TCI text commands out and replies in; TCI audio header encode/decode. No Qt networking, no I/O: unit-testable. | no |
| `OpenX6PanelLink.{h,cpp}` | QWebSocket to 50002: greeting, `screen 0`, `panel 1`, parses with the codecs, emits typed signals (state, meter, txMeters, spectrum, spots). View-only in v1. | yes |
| `OpenX6TciLink.{h,cpp}` | QWebSocket to 50001: audio format + `audio_start`, RX audio out, TX_CHRONO -> AT_TX in, `trx`, and the core control commands. | yes |
| `X6200Backend.{h,cpp}` | `IRadioBackend` implementation: owns both links, maps state to `SliceDelta`/`RadioDelta`/`TransmitDelta`, meters to `meterUpdate`, spectrum to `spectrumFrameReady`, declares honest `RadioCapabilities`. | via links |
| `X6200Spectrum.{h,cpp}` | Turns a Panel frame into dBm floats: removes the zoom lift and the preamp gain, maps coverage, marks the -126 dBm floor. | no |

Pattern: a "pure seam" backend like Icom/HL2 (owns no RadioConnection/PanadapterStream),
radio authoritative, no client-side settings domains. `RemoteEngineBackend` (aetherd) is the
closest existing example of an `IRadioBackend` over QWebSocket; `IcomCivBackend` is the
closest for semantics (single radio, scope, TX audio over the seam).

Registration (found by survey, to be re-checked when coding): `RadioModel::makeBackend`
(RadioModel.cpp:760, behind `HAVE_WEBSOCKETS`); `populateFamilyParams`; ConnectionPanel
(radio-type combo, family constant, automation whitelist, `familyFromProfile`, row
visibility, profile save); `CMakeLists.txt` source list; `tests/tests.cmake`. No discovery
source in v1 (host entered by hand, like Icom).

## 3. Control path (D2)

**Recommended for v1: TCI for the controls the interface requires, the Panel read-only.**
- TCI sends: frequency (`vfo`), mode (`modulation`), filter (`rx_filter_band`), AGC
  (`agc_mode`), drive (`drive`), keying (`trx ...,tci`). These are exactly the backend's
  required setters, need no pairing, and are the radio's designed path for TCI programs.
- The Panel is the one **truth path**: every model update comes from its `state` JSON, never
  from TCI echoes, so there is one source of truth and no feedback loop (Constitution II).
  TCI echoes are used only to answer "did my request land" where needed.
- The extras that only the Panel can set (preamp, attenuator, NB, NR, squelch, RF gain, zoom,
  step, ATU, lock, power in watts) are shown read-only in v1, and become settable in v2 via
  pairing. v2 then moves ALL control to the Panel, so there is still one control owner.

Alternative: Panel control from the start (pairing dialog, keychain token, `control take`).
More complete at once, but puts pairing UI and credential storage on the critical path.

## 4. State and settings (Constitution II, III)

- The radio owns every setting. The backend persists only: host, ports, (v2) the pairing token.
- A user action is a request; the model changes when the Panel's `state` says so. Optimistic
  updates only where there is no echo (none known: the Panel re-sends state on every change,
  50 ms cadence).
- A Panel `hello` with a new boot number means the radio restarted: re-read everything.

## 5. Spectrum

- One panadapter, centre = dial (the firmware's own assumption: the base does not say where
  it is tuned). Span follows the radio's zoom: 100 kHz / zoom (1 and 4 observed); in v1 the
  span is read-only (changing it needs Panel control, v2).
- dBm = bin - 3*log2(zoom) - preampGain(band). Preamp gain: measure per band with the
  S-meter as the reference (it is preamp-corrected); one constant to start (D4).
- Bins at -126 dBm + lift are "at the floor": drawn as floor, not as signal.
- Frame rate is what the radio sends (8-10/s; nominal 15). The waterfall uses the same frames.
- Not in v1 (D5): a fine spectrum around the slice computed from the 24 kHz audio, which
  WOULD show weak FT8/CW; and the opt-in raw-PSD firmware PR (Option 1, both radios).

## 6. Audio

- RX: TCI 24 kHz float32 mono -> the AudioEngine at its native 24 kHz (no resampling;
  `ownsRxAudio` true, like Icom/Sim). AetherSDR's NR then works on it as on any radio.
- TX: `takesTxAudioOverSeam`. AudioEngine's TX samples are buffered; each TX_CHRONO pulls
  exactly the requested count (mono float32). Underrun sends silence for that frame, never
  stale audio. Buffer bounded (as Icom's 24 000-byte cap); oldest dropped.

## 7. Transmit and safety (Constitution VI)

- `setKeying(true)` sends ONE `trx:0,true,tci`. If the radio answers false (Ask before TX on
  its screen), the backend reports a configuration warning ("the radio asked on its screen:
  allow it there, then key again") and **never retries on its own**. The operator keys again.
- Unkey always goes through (as Icom). On unkey: stop sending TX audio, send `trx:0,false`,
  zero the TX meters, confirm with the Panel's `tx 0`.
- Disconnect while keyed: closing TCI ends the transmission on the radio; the radio's 500 ms
  silence stop and 3-minute limit stand behind it.
- `canTransmit` is false until milestone 3 (below), and TX is certified only through
  `radiocert tx` with the TX safety gate (dummy load named, watt limit, ATU bypass,
  force-unkey on over-limit / missing telemetry / SWR / timeout / disconnect).
- Tune (the radio's TUNE carrier) is out of v1.

## 8. Meters (radiocert's kMeterTable names)

| Meter | Source | Notes |
|---|---|---|
| SLC:LEVEL | Panel `m <dBm>` ~10/s | already preamp-corrected |
| TX:FWDPWR | Panel `t W ...` (or TCI `tx_sensors`) | published in dBm from watts, per the table |
| TX:SWR | Panel `t` | firmware floors it at 1.00 |
| TX:ALC | Panel `t` | not published: see "ALC, settled" below |
| TX:REFPWR | derived from FWD and SWR | or declare absent |
| RAD:PATEMP, +13.8A | none | declared absent |

One TX meter source only (D6): Panel `t`, which every client gets, or TCI `tx_sensors`.

## 9. Untrusted input (Constitution VII)

All parsing lives in `OpenX6Protocol` and is bounds-checked once: JSON size cap and type
checks; spectrum frames must be exactly 16 + n bytes with n <= 4096; TCI audio headers
validated (type, format, length == payload); text lines capped; unknown messages ignored.
Fuzz-style unit tests on every codec.

## 10. Milestones (radiocert §3 order)

| M | Delivers | Certification |
|---|---|---|
| M0 | Command table document from both sockets (this note's §1, expanded) | §3 step 1 |
| M1 | Connect view-only: state, S-meter, spectrum, RX audio; no control, `canTransmit` false | connect twice, liveness, controls map |
| M2 | TCI control: frequency, mode, filter, AGC, both directions + change at the radio + restart | `radiocert tune`, `radiocert rx` (WWV, zero shift, sidebands) |
| M3 | TX: keying, TX audio, TX meters, safety envelope | `radiocert meters` (TX off), `radiocert tx`, `radiocert meters` keyed, manual checks |
| v2 | Pairing + Panel control of the extras; fine audio spectrum; raw-PSD PR | later |

Each milestone is usable on its own: after M1 AetherSDR is a panadapter + NR listener for the
X6200 while the radio is operated at its front panel.

## 11. Testing

- Unit tests: every codec in `OpenX6Protocol`, the spectrum corrections, the TX audio framing
  (TX_CHRONO count in == AT_TX count out), the no-retry keying rule.
- A fake radio for integration tests: a `QWebSocketServer` pair in the test binary speaking the
  Panel and TCI subsets (the Python fakes in `~/x6200-probe` are the reference).
- Live checks only read-only until M3; TX only into a dummy load on Paul's explicit go.
- Each new test is shown to fail without its fix before it counts.

## 12. Open questions (to settle by measurement, not assumption)

- Board identity: nothing seen so far says X6200 vs X6100 (hello, size, keys, TCI device).
  The X6100's spectrum carries an extra -34 dB offset, so the backend must know. v1: X6200
  only, declared; X6100 later (D1).
- Preamp gain per band (measured 9.2 dB at 7.074 MHz).
- ALC scale and the meaning of the Panel `t` fields.
- Whether TCI control and a Panel-paired browser fight over control when both are used (v2).
- Frame rate 8-10/s vs nominal 15: cause unknown; acceptable to Paul.

## 13. Decisions (accepted as recommended, 2026-12-07)

- **D1 Name and scope.** Recommend: backend named for the firmware's protocol
  (`xiegu` dir, family `"x6200"` in the UI), X6200 only in v1; X6100 when a test radio and
  a board-identity answer exist.
- **D2 Control path.** Recommend TCI for the core controls in v1, Panel read-only truth;
  all control to the Panel with pairing in v2. If vetoed: pairing in M2.
- **D3 Pairing token storage (v2).** Keychain like Icom (ad-hoc signing means a prompt, which
  you've solved with allow-all) or AppSettings. Recommend keychain.
- **D4 Preamp correction.** Recommend one measured constant in v1, per-band table later.
- **D5 Fine audio spectrum.** Recommend deferring to v2.
- **D6 TX meter source.** Recommend the Panel's `t` (one stream, every client sees it).
- **D7 Commits.** This note committed on its own, at the start of the branch.

## ALC, settled from the firmware (2026-12-17)

The Panel's `t W SWR ALC` carries the radio's own ALC reading, on the radio's 0..10 bar
(`tx_level.c` clamps it there; CAT scales it `alc * 120 / 10`). It is not published as
TX:ALC, for two reasons found in OpenX6X00 v0.3.14:

- The X6200's ALC barely moves: `tx_level.c` says it "reads about 0 whatever it gets",
  and the firmware's own TX levelling ignores it on this radio (`power_hold`). In CW and
  CW-R it only tells how far the base turned its own carrier down (`tx_info_get_alc`
  greys it).
- AetherSDR's TX:ALC is a host ALC peak in dBFS (MeterModel's TX waveform route, the
  Phone/CW ALC gauges). A 0..10 radio bar fed into it would read as a level it is not.

If an ALC meter is wanted later, it needs its own definition (a radio ALC, 0..10, no
dBFS gauge), not TX:ALC.


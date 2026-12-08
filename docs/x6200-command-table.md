# X6200 (OpenX6X00) command table — radiocert §3 step 1

The protocol the X6200 backend speaks, taken from the firmware's own source (OpenX6X00 `main`
e96d159, 2026-12-05; Paul's radio runs release v0.3.14) and checked on the radio where the
**On air** column says so. Companion to [x6200-backend-design.md](x6200-backend-design.md).

Legend for **On air**: ✔ seen on Paul's radio (2026-12-06/07); — not yet exercised.
**v1** says whether the first version of the backend uses it.

## 1. Panel socket — `ws://HOST:50002/` (`src/remote_server.c`)

WebSocket text frames, one message per frame, words separated by spaces. Binary frames for
the spectrum. The server pings a silent client after 10 s and closes it at 30 s (`PING_MS`,
`IDLE_MS`). No Origin header is needed from a non-browser client.

### 1.1 Client → radio

| Message | Meaning | Needs | v1 | On air |
|---|---|---|---|---|
| `panel 1` / `panel 0` | Start / stop the Panel stream (state, meters, spectrum, spots) | — | ✔ | ✔ |
| `screen 0` / `screen 1` | Stop / start the JPEG screen mirror (on by default) | — | ✔ (`0`) | ✔ |
| `ping [N]` | Answered `pong [N]` | — | keep-alive | ✔ |
| `pair?` | Show a 6-digit code on the radio for 2 min (rate-limited; waits double after burned codes) | — | v2 | — |
| `pair CODE NAME` | Make a session → `paired TOKEN ROLE TX`. The first session ever is admin | code | v2 | — |
| `auth TOKEN` | Resume a session → `role ROLE TX NAME` | token | v2 | — |
| `control take` / `control release` | Take / give back control of the RF side (refused on the air) | operate | v2 | — |
| `set freq HZ` | Dial frequency (refused when locked or out of range) | control | v2 | — |
| `set mode N` | Mode index, §3 (refused if unsupported) | control | v2 | — |
| `set filter LO HI` | Filter edges in Hz (absolute values, ordered by the radio) | control | v2 | — |
| `set agc N` | 0 off, 1 slow, 2 fast, 3 auto | control | v2 | — |
| `set pre 0/1`, `set att 0/1`, `set nb 0/1`, `set nr 0/1` | Switches | control | v2 | — |
| `set sql N`, `set rfg N`, `set vol N` | Clamped to the board maxima (`volmax` is sent) | control | v2 | — |
| `set pwr N` | Power in tenths of a watt, clamped to `pwrmax` | control | v2 | — |
| `set step N`, `set zoom N` | Tuning step (Hz); zoom 1..8 | control | v2 | — |
| `set band ±1`, `set vfo X`, `set atu 0/1`, `set lock 0/1` | Band step, VFO toggle, ATU, the user's dial lock | control | v2 | — |
| `key NAME 1/0`, `knob ...`, `tune 1 HOLD`, `key PTT 1 HOLD` | Front-panel keys, knobs, the external-tuner lease, the PTT lease | control | no | — |

A refused `set` is answered `err <reason>` and followed by the whole `state` line, changed or
not. `err unknown setting NAME` for a name not in the list.

### 1.2 Radio → client

| Message | Meaning | v1 | On air |
|---|---|---|---|
| `hello <version> <boot>` | Firmware version; `<boot>` changes when the radio restarts (nothing asked survives) | ✔ | ✔ `hello OpenX6X00 - v0.3.14 1560037428` |
| `size W H`, `keys ...` | Screen size and front-panel key names | ignore | ✔ |
| `role ROLE TX NAME` | This connection's role: `view`, `operate`, `admin`; TX 0/1 | ✔ (expect `view 0 -`) | ✔ |
| `ctl WHO MINE` | Who holds control: `none`, `local`, `tci`, `browser NAME`; MINE 0/1 | ✔ (show it) | ✔ `ctl none 0` |
| `modes N` | Number of modes this radio has (10 on the X6200: SAM and WFM included) | ✔ | ✔ `modes 10` |
| `volmax N`, `pwrmax N` | Volume maximum; power maximum in tenths of a W | ✔ | ✔ `volmax 100`, `pwrmax 80` |
| `state {json}` | The radio's state, §1.3; to everyone on a change (50 ms cadence), whole to a new client | ✔ truth | ✔ |
| `m DBM` | S-meter, dBm, preamp-corrected; ~10/s, **only while receiving** | ✔ SLC:LEVEL | ✔ `m -115.8` |
| `t W SWR ALC` | TX meters: watts, SWR (floored at 1.00), ALC; **only while transmitting**; 0 until the TX's first reading | M3 | — (TCI equivalent ✔) |
| `tx 0/1` | TX state changed | ✔ | — |
| `bands [...]`, `plan [...]` | Band list `{"n","a","b"}`; band plan `[lo,hi,kind]` | later | ✔ |
| `spots [...]` | DX cluster spots `{"f","c","m","s","k",...}` | later | ✔ |
| `ft8 {...}`, `ft8r {...}`, `js8 {...}`, `wefax {...}` | The radio's own apps | no (read `open` for safety) | ✔ |
| `pong [N]`, `err TEXT` | — | ✔ | ✔ |
| binary `0xFFFF` frame | Spectrum, §1.4 | ✔ | ✔ |
| binary `0xFFFE`, `0xFFFD` | WeFax rows, app waterfall (only when asked) | no | — |

### 1.3 `state` JSON fields

| Field | Type | Meaning | On air example |
|---|---|---|---|
| `freq` | int Hz | Dial frequency | 7074000 |
| `mode` | int | Mode index, §3 | 3 (DIGU) |
| `flo`, `fhi` | int Hz | Filter edges (CW: tones around the dial, see `kt`, `cwrise`) | 100, 2900 |
| `kt` | int Hz | CW key tone | 700 |
| `agc` | int | 0 off, 1 slow, 2 fast, 3 auto | 3 |
| `pre`, `att`, `nb`, `nr` | 0/1 | Preamp, attenuator, noise blanker, noise reduction | 0 |
| `sql`, `rfg`, `vol` | int | Squelch, RF gain, volume | 0, 63, 0 |
| `pwr` | W, one decimal | RF power setting | 5.0, 1.0 |
| `step` | int Hz | Tuning step | 500 |
| `zoom` | int 1..8 | Spectrum zoom: span = 100 kHz / zoom | 1, 4 |
| `vfo` | int | Current VFO (0 = A) | 0 |
| `atu` | 0/1 | ATU enabled | 1, 0 |
| `bat` | int | Battery, −1 when none | −1 |
| `tx` | 0/1 | Transmitting (any cause, the radio's own modems included) | 0 |
| `lock`, `ulock` | 0/1 | Dial locked (any cause / the user's own lock) | 1, 0 |
| `tune`, `tune_s` | int | External-tuner TUNE on; its time limit (s) | 0, 15 |
| `cwrise` | 0/1 | The CW tone rises with the dial | 1 |
| `app` | string | Digital app open (`""`, `"FT8"`, ...) | `"FT8"`, `""` |

### 1.4 Spectrum frame

Little endian: `u16 0xFFFF, u16 n, u32 centre_hz, u32 width_hz, u32 seq`, then `n` int8 dB
values, lowest frequency first. Seen: n = 1024, width = 100 kHz / zoom, centre = dial,
8–10 frames/s. Value = base dBm per base bin + 3·log2(zoom) (`dsp.cpp:552`); the preamp's gain
is not removed (+9.2 dB measured at 7.074 MHz); floor −126 dBm (base byte 0). Base bins:
375 Hz at zoom 1, 94 Hz at zoom 4 and up (`hw_x6200.c`: zoom v asks the base for decimation
v+1, capped at 3). Frames are not sent while transmitting.

## 2. TCI socket — `ws://HOST:50001/` (`src/tci_server.c`)

ExpertSDR3 TCI 1.9 subset; text commands end in `;`, several per frame allowed. No pairing:
`/mnt/tci.conf` trust (`operate` default, or `view`). The server pings a silent client after
20 s and closes it at 60 s. A set that changes nothing is answered at once with the current
value; one that changes something is answered when the radio has done it. A set takes control
(`ctl tci`) unless the radio is on the air; a question (`vfo:0,0;`) takes none.

### 2.1 Commands used or relevant

| Command | Format | v1 | On air |
|---|---|---|---|
| `vfo` | `vfo:0,0,HZ;` (receiver 0, channel 0 only) | M2 | read ✔ |
| `dds` | answered with the dial; changes nothing | no | — |
| `modulation` | `modulation:0,NAME;` NAME in `lsb digl usb digu cw cwr am nfm sam wfm` | M2 | read ✔ `digu` |
| `rx_filter_band` | `rx_filter_band:0,LO,HI;` signed: LSB, DIGL and CW-R are reported negative | M2 | — |
| `agc_mode` | `agc_mode:0,NAME;` NAME in `off slow fast auto` | M2 | — |
| `drive` | `drive:0,PCT;` 0..100 | M3 | read ✔ (11 % with `pwr` 1.0 W: the mapping is not linear in watts) |
| `trx` | `trx:0,true,tci;` key with TCI audio; `trx:0,false;` unkey (never refused for the client that keyed); refused start answered `trx:0,false;` | M3 | ✔ |
| `rit_enable`, `rit_offset` | `rit_offset:0,HZ;` clamped | later | — |
| `audio_samplerate`, `audio_stream_sample_type`, `audio_stream_channels`, `audio_stream_samples` | This client's stream format only | M1 | ✔ 24000, float32, 1 |
| `audio_start:0;` / `audio_stop:0;` | RX audio stream on/off | M1 | ✔ |
| `tx_sensors_enable:true;` | `tx_sensors:0,-20.0,W,W,SWR,ALC;` every 200 ms while keyed | M3 (if D6 changes) | ✔ |
| `rx_sensors_enable`, `rx_smeter` | S-meter (broadcast `rx_smeter:0,0,DB;` every 100 ms while receiving) | no (Panel `m`) | ✔ |
| `rx_enable`, `tx_enable`, `rx_mute`, `rx_balance`, `mon_volume`, `xit_*`, `cw_*`, `stop`, `auth` | Not used in v1 | no | — |

Not supported by this firmware: `tune`, `tune_drive`, spot commands, DSP switches
(silently ignored).

### 2.2 Audio frames (binary)

Header 16 × u32 little endian: `receiver, sample_rate, format, codec, crc, length, type,
channels, reserved[8]`, then the samples. `format`: 0 int16, 1 int24, 2 int32, 3 float32.
`type`: 0 IQ, 1 RX audio, 2 TX audio, 3 TX_CHRONO. `length` = samples (all channels).

- RX: type 1, 24 kHz float32 mono, 1024 samples, ~23.6 frames/s ✔.
- TX: while keyed with `,tci` the radio sends TX_CHRONO (type 3) every 21.3 ms (512 samples);
  the client answers each with one type-2 frame of exactly `length` samples ✔ (140 in 3.0 s).
  500 ms without TX audio unkeys; 3 minutes is absolute.

### 2.3 Transmit permission

A start is refused (`trx:0,false;`) when another client or the radio is on the air, under
`trust=view`, or while "Ask before TX" asks the operator on the radio's screen (20 s, Allow
once / Always / No). After Allow once, only the NEXT start keys. On Paul's radio the first
start keyed at once (2026-12-07): Ask before TX is off or set to Always for TCI.

## 3. Mode indices (`src/radio_types.h`)

| Index | Panel | TCI name | AetherSDR mode |
|---|---|---|---|
| 0 | LSB | `lsb` | LSB |
| 1 | LSB-D | `digl` | DIGL |
| 2 | USB | `usb` | USB |
| 3 | USB-D | `digu` | DIGU |
| 4 | CW | `cw` | CW |
| 5 | CW-R | `cwr` | CWR (mapping to be checked against AetherSDR's mode list) |
| 6 | AM | `am` | AM |
| 7 | NFM | `nfm` | FM / NFM |
| 8 | SAM | `sam` | SAM (X6200 only) |
| 9 | WFM | `wfm` | WFM, receive only |

## 4. Open items (measure, don't assume)

- `drive` percent vs watts (11 % read with `pwr` 1.0 W).
- ALC scale in `t` / `tx_sensors`.
- Preamp gain per band (one point: 9.2 dB at 7.074 MHz).
- How X6100 and X6200 can be told apart on the wire (nothing seen so far).
- Spectrum frame rate 8–10/s against the nominal 15/s.

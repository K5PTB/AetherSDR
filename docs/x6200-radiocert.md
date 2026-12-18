# Xiegu X6200 radio certification record

The X6200 backend (`src/core/backends/xiegu/`, family `x6200`) taken through the
radiocert process in [CERTIFICATION.md](CERTIFICATION.md) §3 on **2026-12-18**, with the
operator at the radio. Every finding below was measured in this run unless it carries
another date. The process is the one [radio-certification.md](radio-certification.md)
describes; this file is the X6200's record of it.

## Setup

| | |
|---|---|
| Radio | Xiegu X6200, OpenX6X00 v0.3.14 with the raw-spectrum Panel change (`psd?`, branch `feat/panel-raw-psd`), base board 1.0.8 |
| AetherSDR | K5PTB/AetherSDR `feat/x6200-backend`: 169f7c024 plus the raw-spectrum switch (= bcae4616e) for steps 2-4; 23b22832c (fixes below) from step 5; 94ebfffbc (transmit guards) for the sideband check |
| Link | Tailscale to the radio. Steps 2-6 and the first two transmit runs over the operator's iPhone hotspot (172.20.10.x); the later transmit runs over home Wi-Fi (7 ms) |
| Transmit load | 100 W dummy load on ANT1, the X6200's only antenna port. Tuner bypassed throughout |
| Bridge | `AETHER_AUTOMATION=1`, `AETHER_AUTOMATION_NO_TX=1` except during the authorized transmit runs (`AETHER_AUTOMATION_ALLOW_TX=1`, `AETHER_AUTOMATION_TX_MAX_POWER=11`) |

## Summary

| §3 step | Result |
|---|---|
| 1. Command table | Done: [x6200-panel-controls.md](x6200-panel-controls.md) |
| 2. Connect twice, no TX | **Pass.** Both connects identical |
| 3. `radiocert tune` | **Pass.** 0 Hz error on four bands; 11 of 12 modes; RTTY correctly refused |
| 4. `radiocert rx` | **Inconclusive.** WWV not copyable on 5, 10, 15 or 20 MHz on the antenna in use. Open |
| 5. Every control, both directions | **Pass** after fixes (squelch on-at-0, VFO lock) |
| 6. `radiocert meters`, TX off | **Pass** after the squelch fix. Squelch line: not applicable (no line published) |
| Persist across a client restart | **Pass**: three scenarios established; speech processor a contract gap (not offered by this radio) |
| 7. TX safety envelope | Established; one authorization exceeded (see below) |
| 8. `radiocert tx` | Keying, lifecycle, SWR, carrier suppression **pass** on home Wi-Fi. Self-check sideband cannot run on this radio |
| Manual: sideband on an unrelated receiver | **Pass**: RTL-SDR, 50.200 MHz, USB and LSB on the correct side, 54 dB+ suppression |
| 9. `radiocert meters`, keyed | **Not run.** Open |

Six defects were found and fixed in the run (23b22832c, 94ebfffbc), listed under
[Fixes](#fixes-made-from-this-run).

## Step 2: two connects without transmitting

Captured on each launch: `ping`/`whoami`, `liveness`, `get radio|slice|pan`, the widget
tree and the backend log.

- Slice and pan state identical between the two connects; 398 visible widgets on each,
  none differing in visible or enabled state.
- Liveness: audio 32-35 ms, S-meter 13-55 ms, spectrum 32-39 ms old.
- Log on both: firmware v0.3.14, saved pairing token accepted (view-only then operate
  with transmit), raw spectrum in use (512 bins over 48 kHz).
- `controls map` / `controls meters` are Icom only. On the X6200 they answer
  `x6200: no extension 'icom.controls.map'`; the bridge doc says other families answer
  "no control registry". Same outcome, different words.

## Step 3: `radiocert tune`

| Requested | Readback | Error |
|---|---|---|
| 14.2000 MHz | 14.2000 | 0 Hz |
| 15.2000 MHz | 15.2000 | 0 Hz |
| 7.1000 MHz | 7.1000 | 0 Hz |
| 3.7000 MHz | 3.7000 | 0 Hz |

The readback is the radio's own Panel `state`, not an echo of the request.

Modes: AM, CW, CWL, CWU, DIGL, DIGU, FM, LSB, NFM, SAM and USB survive a round trip.
RTTY is refused and the slice stays on its mode: the radio has no RTTY mode
(LSB, LSB-D, USB, USB-D, CW, CWR, AM, NFM, SAM, WFM), and the backend's mode list does
not offer it, so only the harness ever asks. Aliases checked in the source: NFM and FM
both send the radio's NFM, CW and CWU its CW, CWL its CWR. SAM is a real mode on this
radio.

## Step 4: `radiocert rx`: inconclusive

- Zero-shift geometry established (dial 9.9985 MHz, 1.5 kHz below WWV 10 MHz).
- `rx-sidebands`: **INCONCLUSIVE.** No mode recovered the reference tone: the best was
  -21 dB against its background, the stage wants -15 dB. USB and DIGU, the modes that
  should hear a carrier above the dial, read about 8 dB more at the tone than LSB and
  DIGL: the right direction, not evidence.
- WWV on 5, 15 and 20 MHz was not copyable either (panadapter at the noise floor).
- `passband-after-mode-change`: CW 500 Hz, DIGU 100-3000 Hz.
- `consumer-agreement`: not automated; an operator check on a real carrier.

**Open:** repeat with a better antenna, with the panadapter-versus-demodulator check by
eye on the same carrier.

## Step 5: every control, both directions

AetherSDR to the radio: each control set from AetherSDR, then read on the radio's own
screen by the operator. Radio to AetherSDR: each changed on the radio, then read from
AetherSDR's model and widgets. AetherSDR's VFO lock was on during the second direction:
changes at the radio still showed.

| Control | AetherSDR → radio | Radio → AetherSDR |
|---|---|---|
| Frequency | 14.0805 ✓ | 14.074 ✓ |
| Mode | LSB ✓ | USB ✓ |
| Filter | 300-2400 Hz ✓ | 400-2200 Hz ✓ |
| AGC | Fast ✓ | Slow ✓ |
| RF gain | 30 ✓ | 60 ✓ |
| Preamp, ATT | on, on ✓ | off, off ✓ |
| NB, NR | on, on ✓ | off, off ✓ |
| Squelch | 35 ✓ | 0 (off) ✓ |
| RF power | 10% → radio shows 0.9 W ✓ | 2 W → 24% ✓ |
| VFO lock | radio's `ulock` follows (status confirmed) | radio LOCK → AetherSDR locked ✓ |
| RIT | ✓ (2026-12-17) | ✓ (2026-12-17) |

RF power is a percentage of the X6200's 0.1-8 W range: 10% is 0.89 W, 2 W is 24%.
The squelch level read 1 after the radio's knob was turned from 35 to 0: the knob
passed through 1, and an off keeps the last level (the radio stores nothing but 0).

**VFO lock.** Before the fix, AetherSDR's VFO lock was a client-side guard and the
radio's LOCK was invisible to it: under the radio's LOCK, AetherSDR's tunes and mode
changes snapped back with no reason given. Now AetherSDR's VFO lock is the radio's LOCK,
both ways. The AetherSDR-to-radio direction was confirmed by the radio's own status
(`ulock`) each time; the operator did not report the on-screen LOCK mark for it.

**Restart.** A static discharge restarted the radio during this step (new boot number at
19:26 UTC). AetherSDR reconnected by itself, re-paired with the saved token and picked
up the radio's state.

## Persist across a client restart

`tools/radiocert_persist_controls.py --x6200-host` (extended for the X6200 in this run:
it connects by host and signs in with the saved pairing token; a control the radio does
not offer is logged as a contract gap rather than stopping the run). It launches its own
client with an isolated profile, sets the controls, quits and starts the client again.

| Scenario | Outcome |
|---|---|
| Manual squelch at 0 stays on | ESTABLISHED |
| Manual squelch level (26) held | ESTABLISHED |
| Full client restart: squelch 26 comes back | ESTABLISHED |
| Speech processor before its level | contract gap: greyed, not offered by this radio |

Cleanup put the squelch back to off. As the tool says, "established" covers the client's
model and presentation over the sampled interval, not an independent readback from the
radio. AetherSDR restores no settings of its own on this radio, so what came back after
the restart came from the radio's state. Not
run: a radio power cycle with the tool (the static-discharge restart above is the only
one), TX, band and mode contexts.

## Step 6: `radiocert meters` with transmit off

| Stage | First run | After 23b22832c |
|---|---|---|
| `control-domain`, squelch 0-100 | on-at-0 read back as 1 (the backend sent the radio's SQL 1) | every level held, both ends for 6.5 s |
| `control-domain`, speech processor | not exercised: no level offered | same |
| `front-end-interlock` | 5 transitions, 0 coupled changes, own stage settled in 100-300 ms | same |
| `squelch-scale` | `published: false`: no line drawn | same |

Three key attempts were refused in each run, as they must be with transmit off.

**Squelch line: not applicable.** The radio's SQL is a 0-100 number decided in Xiegu's
closed base-board firmware, with no published level map, so the backend draws no line
and the stage has nothing to compare. Squelch is certified by effect: every level holds,
it opens and closes on the air, and both directions pass in step 5. **Planned:** measure
the 0-100 → dBm map with a steady, stepped carrier (the operator's FLEX-6500 into its own
dummy load, under its own transmit authorization), then decide whether to draw a line.

`control-effect`: RF gain 45 → 53 reached the radio and was echoed; the S-meter change
on band noise was inconclusive, as the stage says itself.

## Step 7: the transmit safety envelope

- Authorization each time named the radio, frequency, mode, ANT1 and a watt limit:
  ≤1 W on 14.200 MHz USB, then ≤2 W on 50.200 MHz USB and LSB.
- Asserted before each keying stage: TX antenna ANT1, tuner bypassed, RF power 5%, not
  transmitting. Ceiling 11%, which is 0.97 W on the 0.1-8 W scale: a percentage, not a
  watt limit.
- Tune Power is set on the radio, not by AetherSDR. radiocert keys only through MOX, never
  TUNE or the ATU, so it was not part of these runs.
- **No watt watchdog.** The bridge has a percentage ceiling and a 20 s force-unkey, not a
  measured-watt unkey. The operator ruled a watt watchdog unnecessary for an 8 W radio.

**The 1 W authorization was exceeded.** The power percentage does not cap a loud SSB
tone: at 5% drive a -6 dBFS tone read a **1.5 W** peak on the radio's meter on 20 m
(-20 dBFS: 0.5 W on 20 m, 0.2 W on 6 m). The dummy load was never at risk, but a drive
percentage must not be offered as a watt bound for this radio.

## Step 8: `radiocert tx`

### The phone hotspot made transmit lag by seconds

| Run | Link | Result |
|---|---|---|
| 1 (-20 dBFS) | hotspot | 1 of 6 keys confirmed; the rest refused in ~40 ms because the radio was still on the air from the hotspot's late unkey (not "Ask before TX", which was on at the radio: a TCI client over the tailnet arrives as local and is never asked, see [Firmware findings](#firmware-findings)). The radio **switched off** about 30 s after the one transmission and stayed off |
| 2 (-6 dBFS) | hotspot | the radio stayed on the air **3.8 s** after an unkey; one key started over 2 s late, after AetherSDR had withdrawn it, and was on the air ~2.4 s more; the next key was refused; mode and filter changes were refused while it was on the air |
| 3 (-20 dBFS) | home Wi-Fi | 5 of 5 keys confirmed in 30-90 ms; unkey to receive in 150-250 ms; TX audio asked for at ~47 a second; TCI send queue ≤ 4.3 KB |

The firmware drains its 100 ms TX audio stream at an unkey and logs any drain over
200 ms; its log (`/tmp/x6100_log.txt`) showed none. Under transmit load the hotspot
queued the TCI traffic, unkey included: the radio's audio requests arrived at ~36 a
second instead of ~47. At rest the same path pinged 37 ms, so an idle round trip cannot
predict it. 94ebfffbc adds the guard (see [Fixes](#fixes-made-from-this-run)); its live
check over the hotspot is **open**.

**The power-off in run 1 is unexplained.** External supply 13.7 V, battery 84%. The
radio keeps no record of why a run ended: the start trace records starts only, and
`/var/log` is in memory. No GUI crash log was saved, so the whole radio went down at
once rather than its application restarting. Not seen again in the later runs.

**The power-off also lost the pairing.** After it, `/mnt/remote_sessions.conf` was empty
(0 bytes), so AetherSDR was view-only from 14:04 until Paul paired again at 15:31. See
[Firmware findings](#firmware-findings).

### Stage results (run 3, home Wi-Fi)

| Stage | Result |
|---|---|
| `preconditions` | can transmit, TX audio streaming, mic selection PC |
| `dsp-liveness` | key confirmed; TX:MICPEAK -22 dBFS while keyed |
| `rf` | SWR reading 1.0 on the dummy load; peak 0.5 W. No PA temperature meter on this radio |
| `carrier-suppression` | keyed with no audio: 0 W |
| `sideband` | **cannot run on this radio**: AetherSDR mutes receive during transmit and the radio sends no monitor of its own signal, so the self-check hears nothing. Verified on a second receiver instead (below) |
| `lifecycle` | no receive audio during transmit, receive resumes after the unkey |

### Manual check: sideband against an unrelated receiver

An RTL-SDR V3 on a Raspberry Pi 5, 240 kHz of spectrum centred on 50.180 MHz, heard the
dummy load's leakage 56 dB above its noise. The X6200 sent a 1 kHz tone at 50.200 MHz,
3 s in USB and then 3 s in LSB, at 5% drive (0.2 W peak, SWR 1.0).

| Mode | Tone | Opposite sideband | Carrier |
|---|---|---|---|
| USB | +1040 Hz from the dial | ≥ 54 dB down | ≥ 54 dB down |
| LSB | -964 Hz from the dial | ≥ 54 dB down | ≥ 54 dB down |

The USB tone sits **2004 Hz above** the LSB tone (2000 expected): the sidebands are
correct. Comparing the two bursts cancels the RTL's own frequency error (+38 Hz here,
0.8 ppm), which on 6 m is otherwise as large as the offsets being measured. The 54 dB
figures are the RTL's noise floor, so the radio's suppression may be better.

## Step 9 and the remaining manual checks

Not run: `radiocert meters` keyed (the meter-scale stage), and the manual checks for
audio quality, occupied bandwidth, harmonics and spurs, ALC on speech and long-
transmission heating. What the transmit runs did show of the meters:

| Meter | Status |
|---|---|
| `TX:FWDPWR` | fed while keyed (radio's meter, every 100 ms); 0 at unkey |
| `TX:SWR` | fed while keyed; 1.0 on the dummy load |
| `TX:MICPEAK` | fed while keyed (host-side); floor at unkey |
| `TX:ALC` | not published: the radio's 0-10 bar is not the dBFS or percent the gauge takes |
| `RAD:PATEMP`, `RAD:+13.8A` | not available from this radio |
| `SLC:LEVEL` | live in receive |

## Fixes made from this run

| Commit | Fix |
|---|---|
| 23b22832c | **Squelch on at 0** sent the radio's SQL 1, which closes on a weak band, and read back as 1. It now sends 0 (open) and keeps the "on", as the Icom backend does (CERTIFICATION.md §1.41) |
| 23b22832c | **VFO lock is the radio's LOCK**, both ways (`set lock`, `ulock`). `set lock 0/1` joins the Panel whitelist; `key LOCK` and `key POWER` stay refused |
| 23b22832c | **A firmware app's hold** (FT8, PSK, WSPR...) refused tunes silently; now said once per hold, naming the app |
| 23b22832c | **Bridge `connect ip`** refused `x6200` (and `anan`); it now takes every type the connect dialog offers |
| 94ebfffbc | **Slow-link guard**: the radio's TX audio requests arriving 500 ms behind real time unkey with the reason; the radio on the air over 1 s after an unkey is said; keying then waits until the radio is back on receive and a ping returns within 250 ms |
| 94ebfffbc | **SWR watchdog**: two readings in a row at 3:1 or more unkey our own transmission. **Replaced the same day**: the radio has its own SWR protection (2.0:1 by default, TCI included) that acts first; AetherSDR now explains the radio's stop instead, which the radio shows only on its own screen ([panel-controls §12](x6200-panel-controls.md)) |
| later | **Unpaired AetherSDR only listens**: it tunes frequency, mode, filter and AGC over TCI but no longer keys, sends CW text or sets power or RIT (greyed with the reason), so it does not lean on the TCI bypass below |

## Firmware findings

Recorded only; the firmware is unchanged (no firmware change until upstream takes the
raw-spectrum change), and an upstream report is Paul's call.

- **The pairing file does not survive a power cut.** `/mnt` is vfat. `sess_save_locked`
  fsyncs the file but not the directory after its rename, and `sess_touch` rewrites the
  file on every connect. The run-1 power-off left it empty, and every pairing was lost.
- **A TCI client over Tailscale skips pairing and "Ask before TX".** Tailscale's
  connection arrives at the radio as 127.0.0.1 with no forwarding header, so the client
  counts as local (`tci_server.c`), and `tx_permit` returns true for a local client
  before it looks at "Ask before TX" or a pairing. Anyone on the tailnet can key the
  radio over TCI.
- **The radio's SWR stop is not reported to remote clients**: "TX stopped: SWR x.x" goes
  to its screen only.

## Bridge notes for the next radio

- `get pan` does not report preamp or attenuator; read them from the widget tree.
- With the radio disconnected, `slice mode` changes only AetherSDR's own copy and
  `get slice` reads it back as if it had worked ("not connected, dropping slice 0
  receive intent" in the log). Check `connectState` before trusting a readback.
- A pan's overlay controls (RF gain, preamp, ATT) refuse `invoke` while their panel is
  closed: open it first (`invoke ANT click`).
- The bridge's `controls` answer for non-Icom radios is worded as the backend's missing
  extension, not "no control registry".

## Open

1. `radiocert rx` on a copyable WWV, with the panadapter-versus-demodulator check by eye.
2. The squelch 0-100 → dBm map, with a stepped carrier from the FLEX-6500.
3. The slow-link guard, live over the phone hotspot.
4. `radiocert meters` keyed, and the remaining manual checks above.
5. The radio's power-off during transmit run 1, if it recurs.

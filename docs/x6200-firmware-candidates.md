# X6200: firmware changes that would enable AetherSDR controls

Started 2026-12-17. Paul, 2026-12-17: no further firmware changes until upstream is
known to accept the raw-spectrum change; and whatever comes later, AetherSDR must detect
whether the radio has it, feature by feature if need be (as `psd?` is detected today:
stock firmware answers `err unknown command psd?` and AetherSDR falls back). The Panel
already answers an unknown `set` with `err unknown setting NAME`, so a new setting can be
told apart from stock firmware per setting; a single `features?` query answered with a
list (stock: `err unknown command`) would tell them all at connect, before a control is
shown live. A running list of OpenX6X00 changes that would turn on a control
AetherSDR greys on the X6200 today. None is planned; Paul decides if and when there is a
firmware round (decision 2026-12-08: no firmware change for NB/NR levels or RIT/XIT "for
now, maybe later"; RIT has since gone over TCI with no firmware change).

"Easy" means the pattern already exists: one more name in the Panel's `set` table
(`panel_set` in remote_server.c: freq, mode, agc, pre, att, nb, nr, sql, rfg, vol, pwr,
step, zoom, band, vfo, filter, atu, lock), the value in `state`, and on the AetherSDR side
a declaration plus the P3 request/settle path. A Panel `set` uses the paired session's
control, as every P3 control does, so none of these steals control the way a TCI setting
does (the reason the CW speed is read-only today).

## Easy: the radio setting exists (cfg_api.h), the Panel only lacks the name

| AetherSDR control (greyed today) | Radio setting | Notes |
|---|---|---|
| CW speed (CWX Speed box, P/CW speed) | `cfg_key_speed` | Greyed 2026-12-17: TCI's `cw_macros_speed` would set it but claims control. A Panel `set wpm` would not. |
| CW pitch | `cfg_key_tone` | Already in `state` as `kt`; only the `set` is missing. |
| CW break-in delay | `cfg_qsk_time` | |
| CW sidetone volume | `cfg_key_vol` | |
| CW keyer mode, iambic A/B | `cfg_key_mode`, `cfg_iambic_mode` | `key_mode` is straight (0), paddle with the dot on the left (1) or right (2): AetherSDR's Iambic button is straight vs paddle, and a paddle swap rides in the same value. `iambic_mode` 0 A, 1 B. |
| NB level, NR level | `cfg_nb_level`, `cfg_nb_width`, `cfg_nr_level` | The level slider is greyed (switch only). Parked by Paul 2026-12-08. |
| TUNE power | `cfg_tune_pwr` (+ `cfg_tune_time`, 5-30 s) | Set on the radio today (Ext tune pages). |
| Speech processor | `cfg_comp` 1-8 (+ threshold, makeup offsets) | To check: what the numbers mean against AetherSDR's PROC level (NOR/DX/DX+). The radio also has CESSB (`cfg_cessb_on`, `cfg_cessb_power_up`), which AetherSDR has no control for. |
| APF (greyed) | `cfg_cw_peak_on`, `cfg_cw_peak_q` (Q 1-16) | The radio's CW peaking filter. AetherSDR's APF is a switch and a level; the level against Q needs a look. Sweep 2026-12-18. |
| ANF (hidden) | `cfg_dnf_auto` (with `cfg_dnf`) | The radio's automatic notch. Sweep 2026-12-18. |
| Manual notch (hidden) | `cfg_dnf`, `cfg_dnf_center` (100-3000 Hz), `cfg_dnf_width` (10-100) | One notch, in audio Hz, so it moves with the dial: the shape of the Icom-style `ManualNotch` feature, not a Flex TNF pinned to an RF frequency. Sweep 2026-12-18. |
| TX filter, Low Cut and High Cut (greyed) | `cfg_tx_filter_low`, `cfg_tx_filter_high` (defaults 160/3000 Hz) | Applied in the base (`HW_TX_FILTER_*`), so it should shape AetherSDR's TCI audio too; check on the air. Sweep 2026-12-18. |
| TX monitor (greyed) | `cfg_moni` 0-100 | Off by default on purpose (the mic fed back on PTT, issue #15). Whether it monitors TCI audio or only the radio's mic needs a check. Sweep 2026-12-18. |
| Mic source (greyed) | `cfg_mic`: built-in, hand mic, auto | Matters only for `key PTT` with the radio's own mic; AetherSDR's audio comes over TCI. Low value. Sweep 2026-12-18. |
| XIT (toggle, offset) | `cfg_xit` | XIT is in the TCI spec (`xit_enable`/`xit_offset`, as RIT), but OpenX6X00 answers them with fixed off/0 (tci_server.c). The radio applies XIT on transmit ("the base adds it in TX", cw_messages.c). Making TCI's XIT real like its RIT lets AetherSDR do XIT exactly as it does RIT now (one value, 0 = off). |
| VOX on, gain, delay | `cfg_vox_on`, `cfg_vox_gain`, `cfg_vox_delay` (+ anti-VOX `cfg_vox_ag`) | The radio's VOX on its own mic; worth having only if Paul uses the radio's mic. |
| RIT over the Panel | `cfg_rit` | RIT is the one setting AetherSDR still sets over TCI when paired (the Panel's `set` table has no `rit`); a `set rit HZ` would put every paired setting on the Panel and stop RIT moving control to TCI. Sweep 2026-12-18. |
| A listen role (new, not a setting) | pairing roles in remote_server.c | An unpaired AetherSDR tunes over TCI, which takes control from whoever holds it and follows the radio-wide TCI trust. A Panel role allowed `set freq/mode/filter/agc` only would make the shortwave-receiver use exact, per client, and revocable. Sweep 2026-12-18. |
| Voice keyer (DVK) on the radio (new, not a setting) | `voice_messages.c`: messages recorded from the hand mic as MP3 files under `BOARD_DATA/msg`, played from MSG > Voice (and its beacon repeat, `voice_msg_period`) | No Panel or TCI command lists, plays or stops them (only pressing the radio's keys). A Panel `msg list` / `msg play N` / `msg stop` would let AetherSDR offer them as its "Radio" voice keyer source (`hasVoiceKeyer`), as on a Flex; until then AetherSDR's Local keyer (recordings on the computer, sent as TX audio over TCI) is the way. Sweep 2026-12-18. Design draft: [x6200-voice-keyer.md](x6200-voice-keyer.md). |
| SWR trip reported (new, not a setting) | `swr_trips` / `swr_trip_at` (radio.c) | The radio's SWR stop is said only on its screen; AetherSDR infers it from the last SWR readings (panel-controls section 12). A Panel line such as `swrtrip SWR` (unknown on stock firmware: nothing arrives, so the inference stays) would make it exact; the limit itself in `state` would help too. Sweep 2026-12-18. |

## Moderate

- **A direct band recall.** Panel `set band 1|0` steps to the next or previous band
  (`cfg_band_load_next`), like the BAND keys. A `set band <id>` loading one band's memory
  would let AetherSDR's band buttons recall the radio's last frequency and mode on that
  band, as a Flex does. Paul, 2026-12-17: band buttons stay as on the other non-Flex
  radios for now; listed only as the firmware option.
- **AGC threshold.** The radio has AGC hang, knee, slope (`cfg_agc_*`); whether one of
  them is what AetherSDR's AGC-T means needs a look before any `set`.
- **FM repeater offset** (greyed: `hasFmRepeaterOffset = false`). The radio has one: a
  per-band TX shift (`cfg_band_tx_shift`, ±10 MHz) that works with split on
  (`cfg_band_split`), the other VFO following the active one plus the shift. AetherSDR's
  offset, up/down/simplex map onto shift and its sign plus split. Two settings change
  together and both are kept per band, hence moderate. TCI's `split_enable` is a stub
  (fixed false). Sweep 2026-12-18.
- **Split** (greyed under `ReceiveSlices`). The radio splits between VFO A and B
  (`cfg_band_split`), but AetherSDR's split is a second slice, which a one-receiver radio
  does not fit. Would need AetherSDR-side design as well. Sweep 2026-12-18.
- **Transverters** (Transverter setup greyed). The radio has two transverter definitions
  (`cfg_transverter_0/1_from/to/shift/pwr_max`, IF at 28 MHz, off by default after #121).
  The alternative needing no firmware is AetherSDR's own client transverters, as on Icom
  (the open question from the controls sweep). Sweep 2026-12-18.

## Not a firmware job (or not an easy one)

- Squelch scale: the value goes as is to Xiegu's closed library; a firmware change cannot
  say what 1..100 mean. Needs a measurement with a good antenna.
- ALC reading: the X6200 reads about 0 whatever it gets (tx_level.c); a hardware limit.
- Second receiver, second antenna port: the radio does not have them. (Transverters it
  does have: see Moderate.)
- FM CTCSS tones (hidden): the radio has no tone of its own; `ctcss.c` puts one only under
  the internet voice apps' audio. AetherSDR's TX audio also passes through the radio's
  Linux side over TCI, so AetherSDR could mix a tone into its own audio: a host-side job.
- No such setting on the radio: AM carrier level, DEXP, TX/RX graphic EQ, profiles, DAX,
  APD, diversity.

## Full sweep (2026-12-18)

Method: every setting in OpenX6X00 `bb4c6ace` (`src/cfg/settings_manager.h`, 267
parameters, plus the legacy `params` struct) set against what a remote client can change:
the Panel's `set` table (18 names), the Panel's other commands, TCI (`tci_server.c`), and
the web configurator socket (`cfg_socket.cpp`). Then every AetherSDR control the X6200
greys or hides (docs/x6200-controls-sweep.md, `X6200Backend::capabilities()`, the
Phone/CW and TX applets' availability wiring in MainWindow) was matched to a radio setting.

What a remote client can set today:
- Panel `set`: freq, mode, filter, agc, pre, att, nb, nr, sql, rfg, vol, pwr, step, zoom,
  band (next/previous), vfo (A/B toggle), atu, lock.
- TCI that changes something: vfo, modulation, rx_filter_band, agc_mode, rit_enable,
  rit_offset, drive, trx, cw_macros, cw_macros_speed / cw_keyer_speed. Answered with a
  fixed value and changing nothing: lock, split_enable, xit_enable, xit_offset, tune,
  mute, rx_mute, volume, mon_volume, rx_volume, rx_balance, tx_enable, rx_enable.
  Ignored: spot, tune_drive, the DSP switches, cw_msg, cw_terminal.
- Web configurator (port 80 to `/tmp/x6100_cfg.sock`): display and station preferences
  only (waterfall, colours, band plan, TX ranges...); none is an AetherSDR control.
- Panel `key` and `knob` press the radio's own keys and turn its knobs, so every menu is
  reachable in principle. Not counted as an interface: it depends on what the screen
  shows, and `key POWER` / `key LOCK` stay banned.

Firmware remote paths AetherSDR does not use (no firmware change needed): `set vol` (the
radio's speaker; AetherSDR's AF gain is the TCI stream), `set step`, `set vfo`, `set band`
(band buttons stay as on the other non-Flex radios, Paul 2026-12-17), `clk` (the radio's
clock), `pos` (its position), and the FT8/JS8/WEFAX app commands.

Radio settings with no AetherSDR control at all, so out of scope: the display and UI,
the apps (FT8, WSPR, JS8, Zello, SVX, DMR, weather...), spoken feedback, the CW decoder
and trainer, S-meter calibration, TX I/Q offsets, charger, brightness, Wi-Fi, callsign and
QTH, CW weight (`cfg_key_ratio`), SWR protection level (`cfg_swr_protect`), IF shift.

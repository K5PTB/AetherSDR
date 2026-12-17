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
| CW keyer mode, iambic A/B | `cfg_key_mode`, `cfg_iambic_mode` | AetherSDR's iambic button is on/off; the mapping needs a look. |
| NB level, NR level | `cfg_nb_level`, `cfg_nb_width`, `cfg_nr_level` | The level slider is greyed (switch only). Parked by Paul 2026-12-08. |
| TUNE power | `cfg_tune_pwr` | Set on the radio today (Ext tune pages). |
| Speech processor | `cfg_comp` (+ threshold, makeup offsets) | To check: what the numbers mean against AetherSDR's PROC level. |
| XIT (toggle, offset) | `cfg_xit` | XIT is in the TCI spec (`xit_enable`/`xit_offset`, as RIT), but OpenX6X00 answers them with fixed off/0 (tci_server.c). The radio applies XIT on transmit ("the base adds it in TX", cw_messages.c). Making TCI's XIT real like its RIT lets AetherSDR do XIT exactly as it does RIT now (one value, 0 = off). |
| VOX on, gain, delay | `cfg_vox_on`, `cfg_vox_gain`, `cfg_vox_delay` | The radio's VOX on its own mic; worth having only if Paul uses the radio's mic. |

## Moderate

- **A direct band recall.** Panel `set band 1|0` steps to the next or previous band
  (`cfg_band_load_next`), like the BAND keys. A `set band <id>` loading one band's memory
  would let AetherSDR's band buttons recall the radio's last frequency and mode on that
  band, as a Flex does. Paul, 2026-12-17: band buttons stay as on the other non-Flex
  radios for now; listed only as the firmware option.
- **AGC threshold.** The radio has AGC hang, knee, slope (`cfg_agc_*`); whether one of
  them is what AetherSDR's AGC-T means needs a look before any `set`.

## Not a firmware job (or not an easy one)

- Squelch scale: the value goes as is to Xiegu's closed library; a firmware change cannot
  say what 1..100 mean. Needs a measurement with a good antenna.
- ALC reading: the X6200 reads about 0 whatever it gets (tx_level.c); a hardware limit.
- Second receiver, second antenna port, transverters: the radio does not have them.

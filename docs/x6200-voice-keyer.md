# X6200: the radio's voice keyer from AetherSDR (design draft)

**Parked (Paul, 2026-12-23):** it needs a firmware change, and nothing more that does is
started until OpenX6X00 answers issue #508. AetherSDR's Local keyer needs none of this.

Draft 2026-12-23, nothing built. Read against OpenX6X00 main `91dd8fc4` and this branch.
Goal: AetherSDR's voice keyer panel drives the messages stored on the X6200, as it drives
a Flex's DVK.

## What already works

AetherSDR's **Local** keyer should work on the X6200 as it is: `VoiceKeyerTxRoute` asks
only for `canTransmit`, a voice mode and `takesTxAudioOverSeam`, and the X6200 backend
declares all of it. Not yet tried on the radio (radiocert open item 6).

## The radio's side

`src/voice_messages.c`, MSG > Voice:

- A message is an **MP3** file in `/mnt/msg`, known by its **name** (up to 40 characters),
  sorted by name, up to 64 of them. There are no numbered slots.
- Recording takes the **hand microphone** only, 60 s at most.
- Sending keys the radio itself (`radio_set_modem`), plays the file and unkeys. The front
  PTT key stops it, and so does an SWR stop.
- `msg_voice_send_toggle(name)` and `msg_voice_poll()` already send a message without the
  window; Field Ops' voice CQ uses them. Somebody must poll until it has ended, or the
  keyer stays "playing" for good.
- Neither the Panel nor TCI has a command for any of this.

## Panel commands proposed

| Command | Answer | Notes |
|---|---|---|
| `msg?` | `msgs [{"n":"CQ","s":5.2},...]` | Any client. Stock firmware: `err unknown command msg?`, which is how AetherSDR detects it |
| `msg play HOLD NAME` | `msg play NAME`, later `msg idle` | A lease, as `tune 1 HOLD` and `key PTT 1 HOLD` are: renewed every second, stopped after 3 s without. A dropped link or a closed AetherSDR takes the radio off the air |
| `msg stop` | `msg idle` | Its own at any time; another's needs control |

`msg play` goes through every check TUNE and PTT go through (operate role, control, the
session's transmit permission, no TX on this band, no data from the base), and is refused
outside a voice mode or while the keyer is busy. NAME is the rest of the line, matched
against the list and never used as a path. `msg play` / `msg idle` go to every Panel
client, so AetherSDR also shows a message started at the radio.

## AetherSDR's side

The seam exists and is not Flex-specific: `IRadioBackend::requestDvk`,
`dvkStatusObserved`, `hasVoiceKeyer`, all behind the transmit coordinator.

- `X6200Backend` asks `msg?` after the Panel's hello and declares `hasVoiceKeyer` only
  when it is answered, so stock firmware keeps the Local keyer and nothing changes.
- Playback start and stop map to `msg play` / `msg stop`, with the lease renewed while it
  plays. Paired only, refused on a slow link, as keying is.
- The panel needs a way to grey what this radio cannot do (record, clear, rename, WAV
  import and export). Today it assumes a radio keyer does them all.

## Decisions for Paul

- **D1 Firmware (decided: wait for #508).** This cannot be done without a firmware change, and the ruling is no
  more of those until upstream takes the raw spectrum (#508, no answer yet). Recommend:
  build AetherSDR's side and the firmware branch on the forks only, propose nothing
  upstream. If vetoed: AetherSDR's side alone, tested on the fake radio, waits.
- **D2 Which message is F1.** The panel has 12 slots, the radio has names. Recommend: the
  first 12 by name, so `1 CQ`, `2 Report` puts them in order. If vetoed: AetherSDR keeps
  its own list of name to slot for each radio.
- **D3 First version.** Recommend list, play and stop; recording stays at the radio's hand
  microphone. Later: rename and delete, then sending a recording made in AetherSDR to the
  radio.
- **D4 Which keyer by default.** With `hasVoiceKeyer`, "Auto" picks the radio's.
  Recommend keeping that, as on a Flex; "Local" is one click away and is remembered.
- **D5 Interval calls.** The radio can repeat a message (3 to 300 s). Recommend leaving
  that at the radio: an unattended repeat over a network link is a different risk.

## Order of work

1. Try the Local keyer on the radio (one short transmission, Paul's go).
2. AetherSDR's side against the fake radio, off unless the radio answers `msg?`.
3. The firmware commands on `K5PTB/OpenX6X00`, with a host test.
4. Together on the radio, into the dummy load.

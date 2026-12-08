# X6200 raw spectrum (firmware `psd?` query)

Status 2026-12-08: the firmware change is one commit (bb4c6ace) on tag v0.3.14, branch
`feat/panel-raw-psd` of the personal fork K5PTB/OpenX6X00 (not proposed upstream). Its CI
build (run 48142527217) passed for both radios; the X6200 update bundle is unsigned, so a
radio takes it only with `/mnt/update/allow-unsigned` present. Not yet installed on the
radio. AetherSDR side tested against fake radios of both kinds, and live against stock
v0.3.14, where it falls back to the processed spectrum as designed.

## Why

The Panel's normal spectrum (`0xFFFF` frames) is the radio's screen data: the base's 512
bins stretched to 1024, cropped to the screen's 100 kHz / zoom, averaged, lifted 3 dB per
zoom doubling and clipped to int8. The raw feed sends what the radio had before that: on
the X6200 the base's own PSD packet (512 bins of dBm over 192, 96 or 48 kHz, every ~35 ms);
on the X6100 the waterfall FFT's power before `LEVEL_DB`, the zoom lift and the clip.

It does not fix what the base itself limits: 375 Hz bins at zoom 1 and the -126 dBm floor.
Weak digital signals stay invisible in the PSD (measured 2026-12-07).

## A question, so stock firmware and stock clients are unaffected

Paul's ruling 2026-12-08: a separate command, no opt-in or subscription.

- A client sends `psd?` on the Panel. The modified firmware answers that client alone with one
  `0xFFFC` frame of the latest raw spectrum, or `err psd: no spectrum yet` / `err psd: busy`
  (its send queue is over the Panel's usual 16 KB). Nothing is ever sent to a client that did
  not ask, so the browser Panel page (which would take any non-`0xFFFF` binary frame for a
  screen picture), the Remote page and TCI see nothing new.
- Stock firmware answers `err unknown command psd?`.
- AetherSDR asks once after the Panel's `hello` (again every 500 ms until something answers)
  and stops for the session on `err unknown command psd?`. After the first frame, questions
  go on a clock every 30 ms with at most three unanswered; `err psd: ...` holds them for
  500 ms, and answers missing for 500 ms free their places. Measured 2026-12-08 over the
  tailnet: the radio makes ~21 frames/s and answers in ~15 ms (p90 ~45 ms). Asking only
  after each answer gave ~7 frames/s while the GUI thread painted the waterfall (~20/s with
  the screen saver on); the clock gives ~18 FPS on screen. It does not redraw a frame whose
  sequence number it already drew. It uses raw frames while
  they keep arriving: a gap over 1 s falls back to the `0xFFFF` frames and their span.

## Frame (firmware `src/remote_psd.h`)

Little endian, 20-byte header then n int16:
`{u16 0xFFFC, u16 n, u32 centre Hz, u32 span Hz, u32 seq, u8 kind, u8 flags, u8 zoom, u8 0}`,
bins in tenths of a dB, `INT16_MIN` = no data. Kind 1: X6200 base PSD, dBm, no preamp
correction. Kind 2: X6100 FFT power in dB (uncalibrated). Flag 1: settling (the radio was
just tuned). One frame per question.

## AetherSDR use

Kind 1 only (the X6200 backend). Settling frames and frames whose centre is more than a
quarter span from the dial are skipped. dBm = value − 9.2 dB with the preamp on, no-data bins
at the pan floor. The pan's width becomes the frame's span (192/96/48 kHz) while raw frames
flow, so at zoom 1 AetherSDR shows 192 kHz rather than 100 kHz.

## Firmware files

`src/remote_psd.{h,c}` (new, pure: the frame builder), `src/dsp.{h,cpp}` (raw snapshot on
both paths under the existing snapshot lock), `src/remote_server.c` (the `psd?` question and its
answer, protocol comment), `src/CMakeLists.txt`,
`tools/remote_psd/` (host test: `make`). The firmware's own `tools/apps_web` command-order
test still passes.

## Not yet verified

- The firmware has not been compiled: its build needs Linux (buildroot in Docker, or the host
  build), which this Mac does not have. The two C++ initialisers were compiled standalone with
  narrowing checks; the frame builder has a passing host test.
- No run on a radio. The X6200 path exists only on real hardware (the PC stub radio is the
  X6100 IQ path).
- The X6100 kind is untested and unused by AetherSDR.

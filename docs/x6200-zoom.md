# X6200 zoom: using the radio's zoom to make AetherSDR's zoom better (DRAFT)

Status 2026-12-08 night: research only, nothing built. **Paul's decisions: B; the radio's
screen may zoom with AetherSDR; a retune must no longer undo the zoom.**

## What happens today

- AetherSDR's zoom on the X6200 is **local**: the radio keeps sending the same frames and
  AetherSDR shows a narrower part of them. Zooming in therefore magnifies bins without adding
  any: with the raw spectrum at the radio's zoom 1, the base measures 192 kHz in 512 bins,
  375 Hz each. Zoomed 4x in AetherSDR, the 48 kHz on screen still holds only 128 of them.
- **A retune undoes the local zoom.** Every change of frequency or radio zoom republishes the
  pan's span, and AetherSDR's spectrum widget takes the incoming span as its window (it keeps
  no separate "visible window"). This is the "clicking recentres and the spectrum fills the
  window" Paul saw on day one.
- The radio's own zoom (1, 2, 4, 8; kept per mode group unless "zoom and step per mode" is off
  on the radio) sets the base's decimation, so its spectrum gets finer as it narrows. Measured
  so far: zoom 1 gives 192 kHz raw. Expected: 96 kHz at zoom 2, 48 kHz at zoom 4; zoom 8 is
  to be measured (earlier reading of the source suggested it stays at 48 kHz). Stock firmware's
  processed spectrum is 100 kHz / zoom.
- The Panel has `set zoom 1-8` (paired only). It changes the radio's own display too, and, if
  "step per zoom" is on in the radio's settings (off by default), its tuning step.

## Options

**A. The radio's zoom becomes AetherSDR's zoom steps (as Icom scopes do).** AetherSDR already
has this pattern: Icom declares its scope's spans as "native span" detents
(`RadioCapabilities::PanZoomModes::NativeScopeSpan`, `nativeWidthsHz`) and its zoom sends the
radio a span. For the X6200: zoom in/out steps 192 → 96 → 48 kHz (raw) or 100 → 50 → 25 →
12.5 kHz (stock), each step sends `set zoom`, and the view follows the radio's confirmed span.
The radio's screen and AetherSDR stay in step.
- For: an existing, tested pattern; every step is real resolution; little new code.
- Against: zoom becomes stepped (3-4 positions) instead of free; nothing narrower than the
  finest step unless local zoom is kept below it (to check how the Icom path behaves there);
  paired only (unpaired, zoom stays local as today).

**B. AetherSDR's zoom stays free and local; the radio's zoom is chosen behind it.** As the
view narrows, the backend asks the radio for the narrowest span that still covers what is on
screen (plus room for a drag), so the bins on screen are as fine as the radio can make them.
- For: zoom feels exactly as now, but sharper when zoomed in.
- Against: needs a new path from the spectrum widget to the backend ("this is the window on
  screen"), which nothing in AetherSDR has today (Icom and Flex either own the span or ignore
  the view); the radio's display zooms by itself as the operator zooms AetherSDR; more work
  and more GUI code to review.

**C. Keep zoom local; only stop a retune from undoing it.** Smallest change; no finer bins.

## How B can be built without a new path (found after the decision)

The RTL-SDR backend already works this way: it declares the pan's Bandwidth, AetherSDR's
zoom asks it for a view span (`setPanBandwidth`), and it keeps capturing wide while it cuts
the requested span out of its frames and reports that span back. For the X6200:

- Declare `PanDisplayField::Geometry` with `PanGeometryComponent::Bandwidth` (Center stays
  undeclared: the centre is the dial, and a drag must not retune). Publish bandwidth limits:
  the finest the radio can show (to measure) up to its widest span.
- `setPanBandwidth(view)`: remember the view span; choose the narrowest radio zoom whose span
  covers the view with room for a drag; `set zoom N` if paired and it differs (radio-confirmed
  from `state.zoom`, as every P2/P3 request).
- Frames: cut the radio's frame (raw or processed) to the view around the dial, resampled to
  a fixed bin count, and publish `panCenterBandwidthChanged(dial, view)`. A retune publishes
  the same view span, so the zoom survives it.
- Unpaired: no `set zoom`, the cut-out still works on whatever span the radio sends (finer
  only if the radio is already zoomed).

To check before building: how a drag behaves once Geometry is declared without Center (it
must stay a local shift, as Paul chose on day one, not snap back); what the widget does when
the view is wider than the radio's span (today: black edges).

## Recommendation (before the decision)

A first: it reuses the Icom path, needs no new seam, and gives the finer bins. If the stepped
feel is not acceptable once tried, B on top of it (B can reuse A's backend half: "set the
radio's zoom to N, confirm it from the state").

## To measure at the radio (Paul sets the zoom, a read-only probe reads the frames)

- Raw span and bin count at radio zoom 1, 2, 4, 8 (`~/x6200-probe/psd_probe.py`).
- How long frames are flagged settling after a zoom change.
- Whether the radio keeps zoom per mode group on this radio (Settings > Display).

## Decisions for Paul

1. A (stepped, radio and AetherSDR in step), B (free zoom, radio follows behind), or C?
2. Is it acceptable that AetherSDR's zoom also zooms the radio's own screen?
3. Fix "a retune undoes the local zoom" in any case?

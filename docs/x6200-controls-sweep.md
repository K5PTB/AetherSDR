# X6200 controls sweep (2026-12-08 night)

Goal (Paul): every AetherSDR control that does nothing on the X6200 is greyed, with a reason,
including the right-side applets.

Method: AetherSDR connected to the X6200 (unpaired; nothing sent but the stream setup), the
automation bridge's `dumpTree` listed every control with its enabled state, accessible name
and tooltip; each VFO tab was opened to see what it shows. Each enabled radio-facing control
was then traced to what it sends and to what decides whether it is enabled.

Not the radio's business, left alone: the amplifier, tuner and switch applets (external
devices), AetherSDR's own audio chain (AetherRX/AetherTX, client EQ, compressor...), the
decoders, display settings, recording, memories.

## Already right

- Greyed with a reason: AGC threshold, Auto AGC-T, RIT (P3), squelch, NB and NR while
  unpaired (P3), VOX, TX monitor, mic source, accessory mic, DAX TX, ATU, APF.
- Hidden: CWX panel (no radio CW keyer), DAX VFO tab and pan DAX button (no DAX streams), WFM,
  APD, FM tone combos, the Flex DSP filters (NRL, NRS, RNN, NRF, ANFL, ANFT), ANF (P3).
- Display rates (FFT FPS, averaging, weighted average, waterfall rate): kept by AetherSDR
  itself on this radio; nothing is sent, nothing refused.
- RTTY decoder mark/shift: the decoder runs only in RTTY mode, which the X6200 does not have.

## Fixed by a declaration (done, uncommitted)

- FM repeater offset, offset up/down, simplex, reverse: the X6200 now declares
  `hasFmRepeaterOffset = false`, which greys them (they show only in FM).

## Enabled but doing nothing: no capability gates them (GUI changes, for Paul's review)

Each would be a restriction in the existing availability registry (greyed, reason in the
tooltip), keyed on a capability. Where a capability already exists it is reused; a new one
defaults to today's behaviour so no other radio changes.

| Control(s) | Where | What happens today | Proposed gate (reason shown) |
|---|---|---|---|
| Add receive slice (+RX) | pan menu | "slice limit" message | existing `canCreateSlices` ("This radio has one receiver") |
| Split | VFO | refused with a notice | existing `canCreateSlices` (split needs a second slice) |
| TX slice selector | VFO, RX applet | the one slice is always TX; clicking it off is refused | existing `maxSlices <= 1` ("The only slice always transmits") |
| TX profile, Microphone profile | TX applet, Phone/CW | empty lists; a choice is refused | existing `hasProfiles` (already hides the profile applet and menu) |
| XIT toggle, zero, -, + | VFO X/RIT tab, RX applet | refused | new `hasXit` (true by default) |
| Tune, Tune power | TX applet | Tune refused with "use TUNE on the radio"; tune power refused | new `hasClientTune` (true by default); X6200 false until the TUNE stage |
| SWR sweep (start, limit range) | pan ANT/Display panel | starts, then the tune is refused | same `hasClientTune` (the sweep is a tune carrier); clear/export stay |
| Speech processor, Processor level | Phone/CW | refused | new `hasSpeechProcessor` (true by default); absence of `speechProcessorControl` today means "the default PROC", not "none" |
| CW speed, delay, sidetone, sidetone volume, break-in, iambic, hold delay, audio pan, CW pitch | Phone/CW (CW mode) | refused | new `hasCwTransmitControls` (true by default) |
| Transverter setup | Band applet | opens the XVTR setup page | open question: the X6200 could use client transverters (as Icom does) instead of greying |

## Minor, noted only

- RX/TX antenna buttons show "ANT1" with nothing else to choose. Done 2026-12-17: a new
  `OptionalControl::AntennaSelection`, listed by the X6200, greys the RX and TX ANT buttons
  (VFO flag and RX applet) and the pan menu's RX ANT combo with "This radio has one antenna
  port". They stay live when a KiwiSDR receiver (RX only) or a station antenna switch is on
  offer, since those are real choices.
- DSP parameter reset: the target combo is enabled while the Reset button is greyed. Done
  2026-12-17: the combo greys with Reset whenever no target is available (all radios).

## Done (2026-12-08 night, uncommitted)

Paul approved the table and greying Transverter setup. Implemented with one new capability
record, `RadioCapabilities::unofferedControls` (a set of `OptionalControl`: Xit, ClientTune,
SpeechProcessor, CwTransmit, TransverterSetup, ReceiveSlices, TxSliceSelection (since
2026-12-27 offered: the TX button is AetherSDR's transmit switch), Profiles;
empty by default, no new bool, so the capability-records ratchet holds). The X6200 lists all
eight. The slice and profile entries replaced the first draft's reuse of `canCreateSlices`,
`maxSlices` and `hasProfiles`, which are false on HL2, ANAN, Icom and others for other
reasons and would have greyed those radios too; a test pins that a one-receiver radio that
lists nothing is not greyed.

Second bridge sweep on the radio confirmed every row greyed with its reason (+RX, Split, TX
slice selector in VFO and RX applet, TX and microphone profiles, XIT x4 in both, Tune, Tune
power, SWR Start and Limit range with Clear/Export kept, speech processor and level, the CW
section, Transverter setup, the FM repeater controls) and the working controls (RF power,
MOX, AF gain, AGC) still enabled.

2026-12-09, from Paul's on-screen check: the RX applet's RIT row looked live while the VFO
flag's was greyed. The applet restricted the row's container; that disables the buttons but
the grey treatment and the reason land on the container, so the buttons looked enabled with no
reason on hover (pre-existing, from #6432). Now restricted per control like XIT; test
`unsupportedRitGreyedPerControl` fails on the container version.

2026-12-09: TUNE and ATU are live (panel-controls section 9). TUNE power and the SWR sweep
stay greyed under their own records (`TunePower`, `SwrSweep`), no longer riding on `ClientTune`.

# X6200 Panel controls and pairing (v2 audit)

Source audited: OpenX6X00 **v0.3.14** (tag `v0.3.14`, 8b190f0f), the firmware on the test
radio. Read-only; nothing was sent to the radio. File references are to that tree:
`src/remote_server.c` (RS), `src/control_owner.c`, `src/tci_server.c`,
`webserver/.../views/panel.html` and `static/js/radio_session.js` (the browser page).

M1-M3 drive the radio over TCI (frequency, mode, filter, AGC, drive, keying, audio) and read
it over the Panel. TCI cannot set RF gain, preamp, attenuator, NB, NR, squelch, zoom, ATU or
TUNE. The Panel can, but only for a **paired** client that **holds control**.

## 1. What the Panel can set

`set NAME VALUE` (RS:1074-1095, applied RS:1006-1052). Silent on success; the change shows in
the next `state` line (50 ms poll). A refusal is `err ...` followed by the state again. Values
are parsed with `strtol`: `set nr on` is **off**; only digits count.

| `set` name | Wire value | Radio effect | `state` field | Notes |
|---|---|---|---|---|
| `freq` | Hz | dial | `freq` | `err freq: locked`, `err freq: not a frequency this radio tunes`; stops a running TUNE |
| `mode` | 0-9 (as TCI's list) | mode | `mode` | 8/9 only where the hardware has SAM/WFM |
| `filter` | `LO HI` Hz | filter edges | `flo`,`fhi` | `abs()` and ordered; **no range check** in the server |
| `agc` | 0-3 (off slow fast auto) | AGC | `agc` | clamped |
| `pre` | 0/1 | preamp | `pre` | accepted on the X6200 although it has no PRE key |
| `att` | 0/1 | attenuator | `att` | |
| `nb` | 0/1 | radio noise blanker | `nb` | global, not per band |
| `nr` | 0/1 | radio noise reduction | `nr` | global |
| `sql` | 0-100 | squelch | `sql` | |
| `rfg` | 0-100 | RF gain | `rfg` | |
| `vol` | 0-100 (X6200) | speaker volume | `vol` | does not change the TCI audio stream |
| `pwr` | **tenths of a watt**, 1-80 | TX power | `pwr` (W) | then clipped to 5 W on battery; saved |
| `step` | Hz | tuning step | `step` | |
| `zoom` | 1-8 | spectrum span 100 kHz/zoom | `zoom` | changes the radio's own display too |
| `band` | `>0` up, anything else down | next band | — | `set band` with no value is **down** |
| `vfo` | ignored | toggles A/B | `vfo` | skips the app VFO lock the front key honours |
| `atu` | 0/1 | ATU in line | `atu` | above 1 W of tune power a TUNE switches it off |
| `lock` | 0/1 | user LOCK | `ulock` (`lock` = effective) | AetherSDR's VFO lock, both ways (radiocert 2026-12-18, Paul: "They should match each other"); `set lock` is on the whitelist, `key LOCK` never |

Not settable from the Panel: CW key tone (`kt`), TUNE time (`tune_s`, 5-30 s) and TUNE power
(Settings > TX Cal).

## 2. Commands that key the transmitter

| Command | What it is | Lease and limits | How it ends | Feedback |
|---|---|---|---|---|
| `tune 1 N` | external-tuner TUNE: a carrier at the radio's TUNE power | N = press number (new each press); renew with the same `tune 1 N` every 1 s; lapses after 3 s without renewal | `tune 0`, lease lapse, time limit (5-30 s), retune/mode/VFO change, disconnect, SWR cut | `state.tune`, `tx 1`; refusals `err tune: <why>` (no TX on band, on the air, no data from the base) |
| `key PTT 1 N` | PTT with the **radio's microphone** | renew every 1 s; lapses after 3 s; 180 s limit | `key PTT 0`, lapse, limit, disconnect, control lost | `tx 1`; a radio-side refusal is **not** reported |
| `key ATU 1`, `key ATU 0` after ≥1 s | the radio's own tuner cycle | none: the cycle runs on its own (about 3 s) | its own end, a band change | refusals are silent; tunes at the base's power, not PWR |

AetherSDR keeps keying and TX audio on TCI (`trx:0,true,tci;`, M3). The Panel PTT carries no
audio from the client.

## 3. Pairing and control

**Pairing** (RS:726-820, 2382-2448):

1. Client sends `pair?`. The radio shows a 6-digit code on its screen for 15 s (and speaks it);
   the code is valid for 2 minutes. The radio's Settings > Browser remote > Pair code shows one
   too.
2. Client sends `pair CODE NAME`. Reply: `paired TOKEN ROLE TX`, then `role` and `ctl` lines.
   Three wrong codes burn the code; after that new codes are refused for 30 s, doubling to 1 h.
3. Later connections send `auth TOKEN` first. A bad token gets `err unknown session: pair
   this browser again` and stays view-only.

- Token: 32 hex characters (128 bits). The radio keeps only its SHA-256, in
  `/mnt/remote_sessions.conf`. Tokens **never expire**. They end only by `unpair` (the client
  itself), by an admin's `revoke N` (browser page, Sessions), or by "Forget all" in the radio's
  Settings.
- Roles: the first session paired into an **empty** table is admin; every later one is
  operate. Every pairing may transmit.
- Up to 16 sessions and 4 Panel sockets. Pairing AetherSDR does not affect the browser's
  token. NAME is free text, up to 24 characters of letters, digits, space and ` -_./'`.
- Pairing is refused over Tailscale Funnel. The tailnet and the LAN are allowed.

**Control** (`control_owner.c`): one holder at a time: the radio's own operator (front
panel, knob, touch), one Panel client, or one TCI client.

- A paired client's `set` claims control if nobody holds it; otherwise
  `err controlled by <holder>: take control first`. `control take` takes it from anyone
  unless the radio is transmitting.
- The radio's own knob or keys take control at any time.
- **Every TCI command that sets something takes control** (`take=true`, tci_server.c:1669),
  unless the radio is transmitting. A TCI transmit start borrows control and **gives it
  back** to the previous holder when the transmission ends (`tx_give_back`).
- Every change is broadcast as `ctl none|local|tci|browser NAME MINE`.

## 4. Consequences for AetherSDR

**Superseded 2026-12-27 (Paul): TCI first.** Where TCI 2.1 has a command and the radio takes
it, AetherSDR uses TCI, paired or not; the Panel carries only what TCI has no command for,
and nothing extends TCI. So frequency, mode, filter, AGC and power (`drive`) moved from the
Panel to TCI, beside RIT, CW text, audio and keying. The Panel keeps the spectrum and state,
RF gain, preamp, attenuator, ATU, zoom, pairing, and for now NB, NR, squelch, LOCK and TUNE:
the radio's TCI lacks NB, NR, LOCK and TUNE (NB and NR are proposed in OpenX6X00), its
squelch scale is not in dB, and the Panel's TUNE is a lease that ends by itself. Point 1
below and the P2 control path of section 7 describe the rule before.
- **Control moves between our own two links.** A TCI setting takes it from our Panel session,
  so the next Panel `set` sends `control take` first, also when the radio's `ctl tci` has not
  arrived yet or an earlier take was less than a second ago. Test:
  `aPanelSettingAfterATciOneTakesControlFirst`.
- **No setting on the air.** The radio takes TCI settings from the client that keyed, so a tune
  would move the transmitter mid-over. AetherSDR refuses them from its key request until the
  radio is back on receive. That includes a tune during TUNE, which over the Panel ended it.
- **Power** is a percent now, which the radio rounds to tenths of a watt itself; a tenth either
  side of the asked watts confirms it.
- **"Clients: Listen only" on the radio** (Settings > General > TCI SERVER) now stops these
  settings when paired too. The radio does not tell that setting and answers with its own
  value, so a frequency, mode, AGC or lower power that does not take effect is explained once.

1. **One control path once paired.** If AetherSDR sent settings over both sockets, each TCI
   `vfo`/`modulation`/`drive` would take control away from AetherSDR's own Panel session and its
   next Panel `set` would be refused. So once paired, **every setting goes over the Panel**
   (`set freq`, `set mode`, `set filter`, `set agc`, `set pwr`, ...) and TCI carries only
   audio and `trx` keying (which hands control back after the over). Unpaired, AetherSDR keeps
   working exactly as M3 does, over TCI.
   Revised 2026-12-18 (Paul): paired, TCI carries only what the Panel has no command for
   (audio both ways, `trx` keying with AetherSDR's audio, CW text, RIT); every setting
   both can make goes over the Panel, so two APIs never race. Unpaired, AetherSDR is a
   shortwave receiver: it watches, and tunes frequency, mode, filter and AGC over TCI (the
   Panel refuses every `set` from an unpaired client). It keys nothing, sends no CW text
   and sets no power or RIT: the backend refuses them with the reason (shortcuts, the
   bridge, CAT and TCI servers included), and MOX, RF power, the CWX input/Send/Live, RIT
   and the VFO lock are greyed with "Pair with the radio to enable ...", as TUNE, the ATU
   and the receive front end already were. Keying over TCI unpaired would have leaned on
   TCI trusting a tailnet client as local, past pairing and Ask before TX. Still true of
   unpaired tuning: a TCI tune takes control from whoever holds it (the radio's rule), and
   the radio's TCI trust setting (Operate / View) applies to it.
   CWX Practice mode (from main, 2026-12-23) keeps the CWX controls usable while unpaired:
   it plays local sidetone and sends the radio nothing.
   Checked on the radio 2026-12-18 over the automation bridge, connected unpaired (by the
   radio's LAN address, which had no saved pairing): MOX, RF power, TUNE, ATU, the CWX text
   box, Send and Live, RIT (VFO flag and RX applet), both VFO lock buttons, squelch, NB,
   NR, RF gain, preamp and attenuator all greyed with "Pair with the radio to enable ...";
   tuning 14.074 to 14.075 and back followed on the radio.
2. **Settings from the radio still win** (Constitution II): the knob takes control; the
   `state` line is still the only truth path for every control.
3. **Never on the whitelist:** `key POWER` (a hold powers the radio off), `key LOCK` (a hold
   resets the baseband), the other front keys and knobs, `ft8`/`js8`/`wefax`, `revoke`,
   `away`, `sessions`. The Panel whitelist grows to `auth`, `pair?`, `pair`, `unpair`,
   `control take|release`, the `set` names AetherSDR maps, and, behind the TX gate, `tune`
   and `key ATU`.
4. **Validate before sending** (Constitution VII): the server does not range-check `filter`,
   reads `nr on` as off, and treats a missing `band` value as down. AetherSDR sends only
   numbers it has checked.

## 5. AetherSDR control map (proposed)

| AetherSDR control | Panel | Order |
|---|---|---|
| RF gain | `set rfg 0-100` | 1 |
| Preamp | `set pre 0/1` (one step: off/on) | 1 |
| Attenuator | `set att 0/1` | 1 |
| Radio NB / NR | `set nb`, `set nr` (the radio's, beside AetherSDR's own NR) | 1 |
| Squelch | `set sql 0-100` | 1 |
| ATU in line | `set atu 0/1` | 1 |
| Frequency, mode, filter, AGC | `set freq/mode/filter/agc` (move off TCI once paired) | 1 |
| RF power | `set pwr` tenths (move off TCI `drive` once paired) | 1 |
| Zoom | `set zoom 1-8` (radio span; finer bins when zoomed) | 2, Paul's call |
| TUNE | `tune 1 N` lease, renewed every 1 s | 3, keys: dummy-load gate |
| ATU tune | `key ATU 1`, `key ATU 0` after 1.2 s | 3, keys at base power, no stop |

## 6. Open questions

- Whether AetherSDR should `control take` by itself when the operator changes a control in
  AetherSDR while someone else holds control (as the knob and TCI do), or ask first.
- Zoom: radio span vs AetherSDR's local zoom (Paul preferred the local zoom in M2).
- ATU tune has no stop and refuses silently. It may be better left to the radio's front panel.
- Not verified in source: TX guards inside `cfg_band_load_next` and `main_screen_set_freq`;
  `radio_set_ptt` refusal semantics.

## 7. Pairing and control design (P1, P2)

Agreed with Paul 2026-12-08: P1 pairing with the token in the keychain; P2 AetherSDR takes
control itself for an operator action, never while the radio transmits. After the live test
(2026-12-08) the pairing moved from a dialog onto the connection window's card for the
connected radio (`X6200PairingPanel`): not paired, a note, a code field and Pair (empty field:
ask the radio for a code; six digits: pair); paired, a note and Unpair (confirmed first). When
an X6200 connects, the window's auto-hide waits for the pairing status and does not happen
while the radio is not paired.
Modelled on the aetherd remote-engine pairing (`RemoteEnginePairing`, `RemoteEngineStore`,
`RemoteEngineCredentials`).

**Storage (core, `X6200Credentials`).** Keychain service `AetherSDR`, key
`x6200/<id>/token`, where `<id>` is the lowercase hex SHA-256 of `x6200|<host>|<panel
port>` (host lowercased, as typed). It is registered in `SettingsCredentialPolicy` like
`icom/` and `aetherd/`. A main-thread session cache holds what was read, so a reconnect
never waits on the keychain or prompts twice. The token never goes into
`RadioConnectRequest`, settings, `QVariant` results or the log.

**Connect.** The backend starts one keychain read for its host at `connectRadio`. The Panel
socket comes up view-only as today; when the token arrives (immediately from the cache)
the backend sends `auth TOKEN`, then reads `role ROLE TX NAME` and `ctl ...`. Paired means
role `operate` or `admin`. `err unknown session` or `err session revoked` leaves it
view-only and raises one `configurationWarning` ("pair again"); the stored token is kept,
as for Icom and aetherd, until the operator pairs again or unpairs.

**Pairing (backend extension `x6200`, driven by the card's pairing panel).**

| Verb | Wire | Result |
|---|---|---|
| `pair.request` | `pair?` | the radio's line: "pairing code shown on the radio for 2 min" or the pause it names |
| `pair.complete` (arg: 6 digits) | `pair CODE NAME` | on `paired TOKEN ROLE TX`: the backend saves the token (keychain, cache) and answers `{role, tx, persisted}`; on `err pairing refused...`: an error |
| `unpair` | `unpair` | forgets the token (keychain and cache); the radio closes the socket, which reconnects view-only |
| `status` | — | `{paired, role, tx, control, mine}` |

NAME is `AetherSDR <host name>` reduced to the radio's characters and 24 characters.
Pairing changes nothing about receive or transmit; it only enables the Panel control path.

**Control path (P2).** Unpaired: exactly M3 (TCI sets). Paired: frequency, mode, filter,
AGC and power go to the Panel as `set freq|mode|filter|agc|pwr`, TCI carries audio and
`trx` only. Every request keeps the M2 rules: requested, confirmed only by `state`,
snapped back on a refusal or after the settle time. Before a `set`, if the last `ctl` line
did not say we hold control, the backend sends `control take` first, unless the radio is
transmitting (then the request is refused and snapped back at once). An
`err controlled by ...` or `err busy ...` reply snaps the pending request back at once. When
control moves away from AetherSDR (the knob, a browser, a TCI program), one
`configurationWarning` names the new holder.

Power over the Panel is in tenths of a watt: AetherSDR's percent maps through
`wattsForDrive`, rounded to 0.1 W. The request is confirmed when the radio's `pwr` equals
those tenths, and the slider then shows what the radio holds (e.g. 50 % → 4.0 W → 49 %).

**Panel whitelist after P1/P2:** `screen 0`, `panel 1`, `ping N`, `auth <32 hex>`, `pair?`,
`pair <6 digits> <name>`, `unpair`, `control take`, `set freq <Hz>`, `set mode <0-9>`,
`set filter <lo> <hi>`, `set agc <0-3>`, `set pwr <1-80>`. A refused line is logged with
everything after its first word redacted.

## 8. P3 design: the receive controls (decided 2026-12-08)

Scope: the controls that change only what the radio receives. Nothing here keys the
transmitter. TUNE and the ATU are a later step under the dummy-load gate.

All of them need a paired session: the Panel takes `set` only from one. They use the P2
path unchanged: `control take` first when needed (never on the air), the request held as
pending, confirmed only by the next `state` line, snapped back on a refusal or after the
1.5 s settle time, and a change made on the radio (its knob, its touch screen, a browser)
flows into AetherSDR from `state` like any other.

| AetherSDR control | Where it lives in AetherSDR | Panel | `state` | Notes |
|---|---|---|---|---|
| RF gain | pan RF gain slider (SpectrumOverlayMenu) | `set rfg 0-100` | `rfg` | percent, as Icom's; `panRfGainInfoChanged(0, 100, 1, "%")`; `PanDisplayField::RfGain` declared |
| Preamp | pan preamp button | `set pre 0/1` | `pre` | labels `{"0", "PRE"}`; the radio keeps it per band |
| Attenuator | pan attenuator button | `set att 0/1` | `att` | labels `{"0", "ATT"}`; per band; the X6200's is deep (calibrated per band, up to 70 dB) |
| Radio NB | slice NB button | `set nb 0/1` | `nb` | the radio's blanker, global (not per band); on/off only, no level over the Panel |
| Radio NR | slice NR button | `set nr 0/1` | `nr` | the radio's NR, global; AetherSDR's own NR modules stay separate and unchanged |
| VFO lock | slice VFO lock (🔒) | `set lock 0/1` | `ulock` | the radio's own LOCK (`hasRadioDialLock`, `requestSliceLock`, `radioDialLockChanged`, as Icom); held until `ulock` shows it, else the radio's again after the settle time. An app's hold (`lock` without `ulock`: FT8, PSK, WSPR ...) is not the VFO lock: the tune or mode change it refuses is said once per hold, naming the app |
| Squelch | slice SQL | `set sql 0-100` | `sql` | no enable of its own: off is 0, and on at 0 is 0 too (open), remembered so its echo reads back on, as Icom (radiocert 2026-12-18 found it sent 1, which closes on a weak band); no SQL line or Auto SQL (no measured dBm map) |

Seams (from the Icom and HL2 backends):

- RF gain: `panDisplayControl` gains `PanDisplayField::RfGain`; `setPanRfGain` sends
  `set rfg`; `panRfGainChanged` from `state.rfg`.
- Preamp, attenuator: `setPanPreamp`, `setPanAttenuator`; `panPreampInfoChanged` /
  `panAttenuatorInfoChanged` publish the labels, `panPreampChanged` / `panAttenuatorChanged`
  the radio's value. No capability flag: an empty label list hides the button.
- NB, NR: `hasRadioSideDsp = true` and `requestSliceDsp` for `Feature::Nb` / `Feature::Nr`
  (`Field::Enabled` only; a level or another feature is Unsupported); `SliceDelta::nb` /
  `nr` from `state`. `hasRadioSideDsp` also shows ANF, which the X6200 cannot do over the
  Panel: it must be hidden or refused (to check in the GUI gating).
- Squelch: `requestSliceSquelch` (manual only); `SliceDelta::squelchOn` / `squelchLevel`
  from `state.sql`.

Whitelist additions: `set rfg <0-100>`, `set pre <0|1>`, `set att <0|1>`, `set nb <0|1>`,
`set nr <0|1>`, `set sql <0-100>`.

Two things the seams needed (found while building):

- **The span must stay local.** A declared `panDisplayControl` without `Bandwidth` reads
  as "the span is fixed" (`spanFixedOnPan`) and dims AetherSDR's -/+ zoom, which is what
  broke zoom in the M2 drag experiment. `PanDisplayControl::localSpan` (new) says the client
  zooms its own view; read beside `declaresSpan()`, it keeps the pair live. Nothing is sent for a zoom.
- **The lock is a capability.** `RadioCapabilities::receiveControlsLockedReason` (new): a
  sentence with `%1` for the control's name ("Pair with the radio to enable %1"), set while
  connected and unpaired, announced with `capabilitiesChanged` only when it changes. The
  GUI greys the six controls with that tooltip; every other backend leaves it empty.

The `receiveDspControl` record that hides ANF also greys RIT/XIT ("unavailable in this
mode"): the X6200 has no RIT over the Panel, and the controls did nothing before.

### Decisions (Paul, 2026-12-08)

- **D1 Unpaired: greyed out, not hidden.** While unpaired the controls show the radio's
  values but cannot be changed, with "Pair with the radio to change this" where the control
  can carry a reason.
- **D2 Spectrum level with PRE and ATT.** The base's spectrum is not corrected for either.
  AetherSDR already takes 9.2 dB off for the preamp (measured on 40 m; the firmware's
  S-meter default is 16 dB, 14-20 by band). The attenuator's depth is per band and lives in
  the radio's calibration, which the Panel does not report. Recommended: keep the preamp
  correction, leave ATT uncorrected (the trace drops when ATT is on, as on the radio's own
  screen), and measure the ATT depth on a band or two at the live test. **Agreed.**
- **D3 Squelch.** Whether the radio's squelch mutes the TCI receive audio is not known from
  the source. Recommended: build it, check it live (Paul sets SQL, we listen), and drop it
  from P3 if the TCI audio is not gated. **Agreed.**
  Live test 2026-12-08: it gates the audio, but the radio mutes completely at level 1.
  Firmware check 2026-12-17: the level's meaning is not in OpenX6X00. `hw_x6200.c` passes
  `sql` (0..100, `BOARD_SQL_MAX`) unchanged to the base, as both the voice squelch and the
  FM squelch (`x6200_control_sql_set`, `x6200_control_sql_fm_set`, Xiegu's closed
  library). So the scale needs a measurement: per mode (USB, FM), the lowest level that
  closes on band noise with no antenna and with an antenna. Until then AetherSDR sends
  its 1..100 as is.
- **D4 Zoom (separate).** The radio's zoom sets the base's span: 192, 96 and 48 kHz at zoom
  1, 2 and 4 (4-8 all 48 kHz), so 375, 188 and 94 Hz bins. AetherSDR's zoom is local today
  (Paul's M2 choice). Recommended: not in P3; first look at zoom 4 on an FT8 frequency with
  the raw spectrum, then decide whether AetherSDR's zoom should drive the radio's.
  **Deferred to the next stage**, where the question is how the radio's zoom can make
  AetherSDR's zoom better.
- **ANF: hidden.** A greyed or refused ANF button could read as "ANF is off"; the X6200
  has none over the Panel, so the button does not appear.

### Live test (Paul at the radio, nothing transmits)

Each control from AetherSDR, seen on the radio's screen; each from the radio, seen in
AetherSDR; a refusal while unpaired or while another client holds control; NB and NR
heard; squelch heard (D3); the ATT depth from the spectrum (D2).

## 9. Stage 3: TUNE and the ATU (built and tested live 2026-12-09)

Tested by Paul at 1 W into a dummy load (TUNE power 1.0 W, the radio's default).

**TUNE** is the radio's "Ext tune" (a carrier for an external tuner), set on the radio in
the digital apps (FT8 page 4, JS8 page 3, RTTY's power page); its power and its 5-30 s
limit are not settable from the Panel. `setTune(true)` sends `tune 1 N` (N new per press,
at least the epoch seconds so it beats any earlier press) and renews the same line every
`kTuneRenewMs` (1 s); the radio ends it 3 s after the last renewal. Each renewal re-checks
the coordinator's operation, so a cancelled transmission stops the carrier at the next
second. Confirmed by `state.tune`; none within `kTuneConfirmMs` (3 s): `tune 0` and a
report. `err tune: ...`, `err tune stopped: ...` and `err this session may not transmit`
end it with a report. A tune 1 -> 0 at the radio (its time limit, an SWR cut, a retune) ends
the renewals. `setTune(false)` always sends `tune 0` (never gated); it also stops a TUNE
started at the radio, whose `state.tune` lights AetherSDR's button.

**ATU** is the radio's own matching cycle: `key ATU 1`, released after `kAtuHoldMs`
(1.5 s, a precise timer: a short press switches the ATU in or out of line instead). The
cycle shows only as TX: in progress from the press, over when that TX ends, then
`TUNE_SUCCESSFUL` if the ATU is in line, else `TUNE_FAIL_BYPASS`. No TX within
`kAtuStartMs` (4 s): the radio refused silently; reported, `TUNE_ABORTED`. It tunes at the
radio's own tuning power, not PWR. Bypass (AetherSDR's usual ATU button: a click when
tuned on this frequency) sends `set atu 0`, a setting; during a cycle it does nothing (no
stop exists). Outside a cycle the radio's `atu` field is the status: in line `TUNE_OK`
(Success lamp), out `TUNE_BYPASS` (Byp lamp). The transmit frequency is published as
`TransmitDelta::transmitFreq` so the button can tell "tuned here" from "moved".

**Greyed:** TUNE power (`OptionalControl::TunePower`, set on the radio) and the SWR sweep
(`OptionalControl::SwrSweep`: a retune stops the radio's TUNE). Unpaired, TUNE and the ATU
are greyed with the pairing sentence (`ClientTune` unoffered, `TxApplet::setTunerLockedReason`).

Whitelist additions: `tune 0`, `tune 1 N`, `key ATU 0|1`, `set atu 0|1`. Still never
`key POWER` or `key LOCK`.

## 10. RIT over TCI (built 2026-12-09, tested on the radio 2026-12-17)

The Panel has no RIT, but the firmware's TCI does (tci_server.c): `rit_offset:0,HZ;` sets
the radio's one RIT value, 0 = off, clamped to +-1500 Hz (board.h `BOARD_RIT_MAX`);
`rit_enable:0,false;` clears it. The radio sends `rit_offset` (and `rit_enable` when on/off
flips) to every TCI client on connect and on every change, and answers a refused change
with its value as it is. XIT has no path: TCI's `xit_enable`/`xit_offset` are stubs that
always answer off/0, so XIT stays greyed.

AetherSDR's RIT (on/off + offset) arrives on `requestSliceControl(Field::Rit)` (the X6200
uses the optimistic policy) and goes out as one `rit_offset` (the offset, or 0 when off),
coalesced per 50 ms during a drag, held until the radio's `rit_offset` shows it, and snapped
back to the radio's value after the settle time otherwise.

AetherSDR shows the radio's one value exactly (changed after Paul's live test, 2026-12-17:
first built as a Flex slice, with the offset kept while off, AetherSDR showed +-10 Hz while
the radio showed 0, and an offset moved while off did nothing until On):
- off is off at 0 Hz, whether turned off here or at the radio;
- an offset moved while off turns RIT on at it, as the radio's own RIT knob does;
- On brings back the last offset in use this session; with none, it stays off (the radio
  cannot be on at 0);
- where the result is not what AetherSDR asked (On at the last offset, Off at 0, on by an
  offset), it is published at once, inside the request, so the next step of a drag starts
  from it; an Off is told from a moved offset by the offset (an Off sends the one shown). A TCI
setting moves control from our Panel session to TCI, so the "control went to ..." warning is
suppressed for 3 s after our own TCI setting, as it is for our own keying; the next Panel
`set` takes control back as usual. Test: `ritOverTci`.

## 11. CW text over TCI (built 2026-12-17, tested on the radio 2026-12-17)

The Panel has no CW text or CW speed command; TCI has `cw_macros` (OpenX6X00 #179,
`tci_server.c`). AetherSDR's CWX panel, its F1-F12 macros and every other CW text
entry point reach the radio through `sendCwText` / `abortCwText`, as on the Icom:
`hasRadioSideCwKeyer = true`, `cwTextControl` empty.

- **Send.** `cw_macros:0,TEXT;` keys TEXT with the radio's own keyer (the CW keyboard's).
  It is a start like a key: the same trust, control, "Ask before TX" and one
  transmission at a time; refused, the radio answers `trx:0,false;`. It borrows control
  of the radio as a TCI key does and gives it back, so no "control went to TCI" warning
  is shown while our CW text plays.
- **Refused here first:** a mode other than CW or CW-R (the radio refuses it there too),
  above 55 MHz, while AetherSDR's own key, TUNE or ATU cycle is out, a character the
  radio cannot key, more than 250 characters a message, or text that keys nothing (the
  radio ignores that with no answer, so it would look sent).
- **Characters.** Only what the radio keys (`morse_code.c`): letters, digits, space and
  `! " $ ' , - . / : ; = ? @ _`. The radio leaves any other character out without
  saying so, hence the refusal with its position. TCI's stand-ins carry the separators:
  `:` as `^`, `,` as `~`, `;` as `*`. No prosign syntax (`<SK>`, `|AR|`) is offered:
  `<` and `>` are speed steps on the radio, and `+` and `(` have no sign there.
- **Live typing** sends a character at a time. A lone space keys nothing on the radio
  (it would ignore the text), so it is held and sent in front of the next text, which
  keeps the word gap.
- **More text** while ours plays waits on the radio (`CW_QUEUE`, 1024 bytes); beyond that
  the radio drops it with only a log line. AetherSDR counts the characters sent in one
  session and refuses past 1000 ("the X6200's CW buffer is full"), a conservative bound,
  since the radio's first text is already on the keyer, not in the queue.
- **End.** `cw_macros_empty:0;` ends the session (all sent, or cut short). The radio's
  `trx:0,false;` is three things: its refusal (before it keys, no end follows), its cut
  (the end follows), and its back-to-receive sent to every client, which can come before
  the end of a text that went whole. So once the radio has keyed for the session, a
  `trx:0,false;` only waits for the end; a cut is no longer told apart (Paul's live test,
  2026-12-17: told as "The X6200 stopped the CW text", live typing failed on almost every
  character). Before it keyed, it is a refusal ("The X6200 refused the CW text", the
  usual reasons) unless TX or the end follows within 500 ms (an earlier text's
  back-to-receive arriving late). A session starts keyed when the radio is still on the
  air from the text before. If the end is lost, the session is let go once the radio has
  been on receive for two settle times (3 s), so the queue count never stays full.
- **Stop.** `cw_macros_stop;`, never gated (like an unkey). Our unkey and our leaving
  stop it on the radio as well.
- **Speed.** The radio's KEY Speed, one speed for its paddle, its messages and TCI text.
  `cw_macros_speed` sets it, but as a TCI set it takes control of the radio from the
  Panel session, so AetherSDR does not set it: the CW speed control stays greyed
  (`OptionalControl::CwTransmit`). The radio's `cw_macros_speed:N;` (on connect and on
  every change) is read and published as the transmit model's CW speed, which also
  bounds AetherSDR's "may still be playing" estimate.

Open: the CWX panel's own Speed box still looks live and changes nothing on the X6200
(the text goes at the radio's KEY Speed). Grey it, or have it show the radio's speed,
in a later pass. Live test (dummy load, Paul's go): CWX text in CW and CW-R, a
refusal with "Ask before TX", a stop mid-text, the KEY Speed shown.

## 12. Transmit guards: a slow link, and SWR (built 2026-12-18, tested on the fakes; SWR reworked the same day)

Found by radiocert on 2026-12-18. Over Paul's iPhone hotspot (172.20.10.x) the TCI link
queued seconds of traffic under transmit load: an unkey reached the radio 3.8 s late, a
key came more than 2 s late and outlived its withdrawal, and the next key was refused
because the radio was still on the air. On home Wi-Fi the same run keyed in 30-90 ms and
unkeyed in 150-250 ms. The firmware drains its 100 ms TX stream at the unkey
(`audio_play_wait`); its log showed no long drains, so the delay was the network. Paul
chose: unkey and refuse until the link catches up, with the reason (option A).

- **While keyed.** The radio asks for TX audio on its own clock (`TX_CHRONO`, 512 samples,
  ~47 a second). From the first ask of a key, real time less the audio asked for since is
  how far behind the asks reach us; checked every 100 ms, so asks that stop count too.
  Past `kTxLinkLagMs` (500 ms) AetherSDR unkeys and says why. On the hotspot's numbers
  (36 asks a second) that is about 2 s into a transmission.
- **After the unkey.** The radio still on the air more than `kTxTailWarnMs` (1 s) after
  our unkey is said once (`configurationWarning`).
- **Until it catches up.** Either of those, or a key not confirmed in `kKeyConfirmMs`, sets
  a slow-link latch: keys are refused with the reason. A Panel `ping N` goes out every
  `kLinkProbeMs` (1 s) and on each refused key; the latch clears when the radio is back
  on receive and a pong (`pong N`, timed per ping) returns within `kLinkOkRttMs` (250 ms),
  so whatever was queued has reached the radio before a new start. An idle round trip
  alone cannot predict this: the hotspot pinged 37 ms at rest.
- **SWR: the radio's protection, explained here.** The radio has its own SWR protection
  (Settings > SWR protection: 1.5:1 to 5.0:1 in 0.5 steps or Off, 2.0:1 by default;
  `cfg_swr_protect`, `radio.c`, `swr_guard.h`). Over the limit for 300 ms it ends every
  transmission, TCI's included (the modem bit drops, `swr_trip_cb`), and says "TX
  stopped: SWR x.x" on its own screen only: the Panel reports no trip and the limit is
  not in `state`. AetherSDR therefore does not unkey for SWR (an own 3:1 watchdog built
  earlier the same day was removed, Paul 2026-12-18: at the radio's default it never
  acted first). When the radio ends our voice/data transmission after `kSwrStopReadings`
  (3) `t` readings in a row at `kSwrStopMin` (1.5:1, the lowest limit offered) or more,
  the failure says "stopped the transmission with the SWR at x:1, most likely its SWR
  protection"; otherwise the general "ended the transmission" names it among the causes.
  It can be wrong only when the SWR sat between 1.5:1 and the radio's limit and the
  transmission ended for another reason. CW text is left out: the radio's break-in takes
  it off the air between words. Not the TUNE or ATU cycle, nor anyone else's TX.

Not a watt limit: Paul ruled one unnecessary for a QRP radio (the X6200 tops out at 8 W).
Note that the power percentage does not cap a loud SSB tone: 5% read a 1.5 W peak with a
-6 dBFS tone, 0.5 W with -20 dBFS.

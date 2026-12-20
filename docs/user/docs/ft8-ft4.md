---
title: "FT8 and FT4"
slug: "/ft8-ft4"
description: "Operate FT8 and FT4 from inside AetherSDR, decoding with the jt9 program of an installed WSJT-X."
status: "Experimental"
applies_to: ["FlexRadio"]
platforms: ["Linux", "macOS", "Windows"]
---

:::info[Status]

**Status:** Experimental · **Applies to:** FlexRadio · **Platforms:** Linux, macOS, Windows

:::

The **FT8/FT4** window lets you operate FT8 and FT4 without running WSJT-X: it decodes the slice's audio, shows the stations on a waterfall and a map, sequences QSOs and transmits through the radio's own audio stream, so no virtual audio device and no CAT link are needed.

Decoding is done by `jt9`, the decoder of an installed WSJT-X; WSJT-X itself does not need to be running. Its behavior follows WSJT-X 3.0.2's wherever it can, and parts of it are derived from WSJT-X (see **File → About FT8/FT4...**).

This is a different tool from the [FT8 Receiver](./ft8-receiver.md), which runs on the radio itself and only receives.

## Requirements

- A FlexRadio. Transmitting uses the radio's DAX transmit stream.
- WSJT-X **3.0.0, 3.0.1 or 3.0.2** installed. Any other version is refused, with a message naming it. The window looks for `jt9` here:

  | Platform | Location |
  |----------|----------|
  | macOS | `/Applications/wsjtx.app/Contents/MacOS/jt9` |
  | Windows | `wsjtx\bin\jt9.exe` under Program Files, then `C:\WSJT\wsjtx\bin\jt9.exe` |
  | Linux | `/usr/bin/jt9`, then `/usr/local/bin/jt9` |

  On Linux, install the official package from the WSJT-X website. A distribution's own package (Debian ships 2.7.0) is refused, and an AppImage doesn't work because its `jt9` isn't a separate program.
- WSJT-X 3.0.2 for the multithreaded FT8 decoder. With 3.0.0 or 3.0.1 the window decodes without it.
- Your own callsign and grid in the window's settings. The window never uses the radio's callsign, and without yours it doesn't transmit.
- The computer's clock synchronized to within a second, as for WSJT-X.

## Setup

1. Install WSJT-X 3.0.2 (or 3.0.0 or 3.0.1). If it is somewhere other than the locations above, you'll point the window at its `jt9` in step 4.
2. Open **Tools → FT8/FT4...**
3. Click **Settings** at the bottom left. On the **Station** page, enter **My Call** and **My Grid**.
4. On the **Decoder** page, check that the **Decoder program** shows your `jt9` and its WSJT-X version. If it says **not supported**, install one of the supported versions or browse to its `jt9`.
5. If you changed the decoder program, close the window and open it again: the decoder starts with the window.

To bring over settings you already use in WSJT-X, click **Import from WSJT-X...** in the settings window. It lists only the settings that differ from WSJT-X's defaults, each with a box to tick, and never writes to WSJT-X's own files.

## Receiving

The window decodes whenever it is open, and stops when you close it.

- Choose the band with the band selector and the mode (**FT8** or **FT4**) beside it, at the bottom left. The band selector tunes the slice to the working frequency and sets DIGU. It reads **Other**, in red, when the dial is not on a frequency in the list.
- **Band activity** lists every decode; **RX Frequency** lists the messages near your receive offset and those addressed to you.
- The waterfall shows each decoded callsign on its signal. A plain click sets the receive offset; Shift-click or right-click sets the transmit offset.
- The map shows the stations heard (**Heard**) or, with PSK Reporter, the stations that heard you (**Sent**). **Display** sets the time span, the globe, paths and a dark map.

## Making a QSO

Read [Before You Transmit](./before-you-transmit.md) first.

**Answering a CQ:** double-click its line in **Band activity**. That fills **DX Call**, makes the messages Tx1 to Tx6 and, with **Double-click on call sets Tx enable** on (the default), turns **Enable TX** on. With **Auto Seq** on, the window then picks each next message from what the other station sends, and turns **Enable TX** off after the 73.

**Calling CQ:** select Tx6 (the CQ) and click **Enable TX**. Choose how to answer callers with the box beside **DX Call** (**CQ: First**, **Max Dist**, **Max dB**, **Min dB**); it needs **Auto Seq**.

**Stopping:** **Halt TX** (or Esc) stops at once and turns **Enable TX** off. The **Tx watchdog** turns **Enable TX** off after 6 minutes without a key or click in the window (**Settings → Transmit**).

When a QSO is complete, the **Log QSO** dialog opens; **Log QSO** also opens it by hand.

### Waiting for a station

These buttons each wait for something and then turn **Enable TX** on once. None of them is saved; each starts off.

| Button | What it waits for |
|--------|-------------------|
| **Reply** | The station in **DX Call** calling you, while **Enable TX** is off. Pressable only while **Enable TX** is off and there is a **DX Call**. It answers once, and lapses after the Tx watchdog's minutes, on **Halt TX**, when **Enable TX** changes, or when **DX Call** changes. |
| **Pounce** | A CQ chosen by the box beside **DX Call**. Needs **Auto Seq** and a pick other than **CQ: None**. |
| **DX Call** | The station in **DX Call** calling CQ or signing off, then calls it. |
| **Best S+P** | (FT4 only) The first CQ from a new call on this band, then a new DXCC. Lasts 2 minutes. |

## Reference

### Controls

| Control | What it does |
|---------|--------------|
| **Enable TX** | Arms transmit: the selected message goes out in your transmit slot. |
| **Halt TX** | Stops transmitting now and turns **Enable TX** off. |
| **Tune** | A steady carrier at the transmit offset, for a tuner. Stops by itself after the Tune watchdog. |
| **Log QSO** | Opens the **Log QSO** dialog. |
| **Auto Seq** | Picks each next message from what the other station sends. |
| **TX even/1st** | Transmit in the first half of the minute (FT8) or the even slots (FT4). |
| **Hold TX Freq** | Keeps the transmit offset when you pick a station. |
| **TX**, **RX** | The transmit and receive audio offsets, in Hz. |
| **Report** | The signal report you send. |
| **Pwr** | The transmit audio level (bottom strip). |

### File menu

| Item | What it does |
|------|--------------|
| **Open...**, **Decode remaining files in directory...**, **Open folder...** | Decode saved slot `.wav` files. Transmit is off while they are decoded. |
| **Contest log...**, **Export Cabrillo log...**, **Reset Cabrillo log...** | The contest log for a special operating activity. |
| **Fox log...** | The Fox log. |
| **Open log directory** | The folder with `ALL.TXT` and the window's ADIF log. |
| **Show jt9 working folder** | `jt9`'s scratch folder while decoding. |
| **About FT8/FT4...** | What the tool is, and WSJT-X's copyright notice. |

## Troubleshooting

### "jt9 not found"

No `jt9` is in the locations above, or the path set on the **Decoder** page is wrong.

1. Install WSJT-X 3.0.2. On Linux, use the official package from the WSJT-X website.
2. If it is installed somewhere else, open **Settings → Decoder** and browse to its `jt9`.
3. Close the window and open it again.

### "This jt9 is from WSJT-X ...; the FT8 window supports WSJT-X 3.0.0, 3.0.1 and 3.0.2"

The installed WSJT-X is a version whose decoder interface hasn't been checked, such as a distribution's 2.7.0 or a newer release.

1. Install WSJT-X 3.0.2, or browse to the `jt9` of a supported version on the **Decoder** page.
2. Close the window and open it again.

### "Shared memory ... not available" (macOS)

`jt9` exchanges audio through 48 MB of shared memory, within limits that WSJT-X's installer raises on macOS. With those limits, two decoders fit at once, counting WSJT-X and another AetherSDR.

1. Install WSJT-X with its own installer, which sets the limits, and restart the computer if it asks.
2. Close WSJT-X, or another AetherSDR's FT8/FT4 window, if one is decoding.
3. Close this window and open it again.

### "Running, but there is no active slice"

The window decodes the active slice's audio. Select a slice in AetherSDR, or open one.

## See also

- [Before You Transmit](./before-you-transmit.md)
- [FT8 Receiver](./ft8-receiver.md)
- [WSJT-X Integration](./wsjt-x-integration.md)
- [WSPR Receiver](./wspr-receiver.md)
- [Callsign Lookup](./callsign-lookup.md)
- [WSJT-X](https://wsjt.sourceforge.io/wsjtx.html)

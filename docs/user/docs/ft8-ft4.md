---
title: "FT8 and FT4"
slug: "/ft8-ft4"
description: "Decode FT8 and FT4 and make contacts inside AetherSDR, with the jt9 program of an installed WSJT-X."
status: "Experimental"
applies_to: ["FlexRadio"]
platforms: ["Linux", "macOS", "Windows"]
---

:::info[Status]

**Status:** Experimental · **Applies to:** FlexRadio · **Platforms:** Linux, macOS, Windows

:::

The **FT8/FT4** window decodes the active slice's audio and shows the stations in two lists, on a waterfall and on a map. It takes the audio straight from the radio, so it needs no virtual audio device and no CAT link. It also transmits: you can call CQ, make contacts and log them from the same window.

Press Space on a focused warning to dismiss it. Decoder version checks run in the background.

Decoding is done by `jt9`, the decoder of an installed WSJT-X; WSJT-X itself does not need to be running. The window follows WSJT-X 3.0.2's behavior wherever it can, and parts of it are derived from WSJT-X (see **File → About FT8/FT4...**).

This is a different tool from the [FT8 Receiver](./ft8-receiver.md), which runs on the radio itself.

## Requirements

- WSJT-X **3.0.0, 3.0.1 or 3.0.2** installed. Any other version is refused, with a message naming it. The window looks for `jt9` here:

  | Platform | Location |
  |----------|----------|
  | macOS | `/Applications/wsjtx.app/Contents/MacOS/jt9` |
  | Windows | `wsjtx\bin\jt9.exe` under Program Files, then `C:\WSJT\wsjtx\bin\jt9.exe` |
  | Linux | `/usr/bin/jt9`, then `/usr/local/bin/jt9` |

  On Linux, install the official package from the WSJT-X website. A distribution's own package (Debian ships 2.7.0) is refused, and an AppImage doesn't work because its `jt9` isn't a separate program.
- WSJT-X 3.0.2 for the multithreaded FT8 decoder. With 3.0.0 or 3.0.1 the window decodes without it.
- WSJT-X 3.0.2 or 3.2.0 for the multithreaded FT8 decoder. With 3.0.0 or 3.0.1 the window decodes without it.
- Experimental: instead of `jt9`, **Decoder program** also takes `wsjt-codec`, a separate download on the WSJT-X 3.3.0 beta release pages, or another decoder with the same interface. The **Decoder** page shows what it is and which modes it decodes. A decoder that takes only whole slots shows its decodes after the slot, not while it fills.
- The computer's clock synchronized to within a second, as for WSJT-X.

## Setup

1. Install WSJT-X 3.0.2 (or 3.0.0 or 3.0.1). If it is somewhere other than the locations above, you'll point the window at its `jt9` in step 4.
2. Open **Tools → FT8/FT4...**
3. Click **Settings** at the bottom left. On the **Station** page, enter **My Call** and **My Grid**.
4. On the **Decoder** page, check that **Decoder program** shows your `jt9` and its WSJT-X version. If it says **not supported**, install one of the supported versions or browse to its `jt9`.
5. If you changed the decoder program, close the window and open it again: the decoder starts with the window.

### Import from WSJT-X

If you use WSJT-X on this computer, you can take its settings over instead of entering them again.

1. In the settings window, click **Import from WSJT-X...**. The list shows each setting that isn't at WSJT-X's own default, what it is here now, and a check box.
2. If WSJT-X has several configurations, choose one. **Choose file...** is for a `WSJT-X.ini` in another place.
3. Clear the check boxes of what you don't want, and click **OK**. The settings go into the pages of the settings window, where you can look at them.
4. Click **OK** in the settings window to keep them, or **Cancel** to leave everything as it was.

- WSJT-X's file is only read.
- Your Cloudlog or Wavelog API key and your eQSL password are in the list without being shown, and are not checked at first. If you check them, they go into your system's keychain.
- **Show what is not imported** lists the rest with the reason: the radio and sound settings, which belong to AetherSDR, the window layout, and other modes' settings. **Accept UDP requests** is never imported. Switch it on here if you want it.

## Receiving

The window decodes whenever it is open, and stops when you close it.

- Choose the band and the mode (**FT8** or **FT4**) at the bottom left. Selecting another slice moves decoding and tuning to that slice. The band selector tunes the active slice to the working frequency and sets DIGU. It reads **Other**, in red, when the dial is not on a frequency in the list. The list is on the **Frequencies** page of the settings.
- **Band activity** lists every decode. **RX/QSO** lists the messages near your receive offset and those addressed to you.
- The waterfall shows each decoded callsign on its signal. Click a signal to move the receive offset to it.
- Choose the band and the mode (**FT8** or **FT4**) in the panel under the lists. The band selector tunes the slice to the working frequency and sets DIGU. It reads **Other**, in red, when the dial is not on a frequency in the list. The list is on the **Frequencies** page of the settings.
- **Band activity** lists every decode. **RX/QSO** lists the messages near your receive offset, those addressed to you and those you send. **Next:** under it is the message that goes out next.
- The waterfall shows each decoded callsign on its signal. Click a signal to move the receive offset to it, Shift-click or right-click to move the transmit offset, and Ctrl-click (Command-click on macOS) to move both. The green bracket on the frequency scale is the receive offset, the red one the transmit offset.
- The map shows the stations that sent a grid. **Display** sets which ones and how long they stay, and the globe, paths and a dark map.
- **Rx**, at the bottom right, sets the level the decoder hears. About 30 dB on the meter with only noise is right; **LOW** indicates a weak signal and **CLIP** warns that peaks may clip.
- **Heard** above the map switches it to **Sent**: the stations that reported your signal to [PSK Reporter](https://pskreporter.info) on this band and in this mode, colored by the signal report they gave. Many receivers send their reports only every few minutes, so set **Stations stay** to 10 minutes or more. **Live** shows only the reports of your last transmission. While the window is open, AetherSDR asks PSK Reporter for the reports of your callsign, and only those.
- **Rx**, at the bottom right, sets the level the decoder hears. About 30 dB on the meter with only noise is right; red means that the peaks may clip.

### Colors

Decodes are colored by rules: messages to you, new DXCC entities, continents, zones, grids and calls, LoTW users and CQs. The first rule that applies, in the order on the **Colors** page of the settings, gives a decode its color in the lists, on the waterfall and on the map. Hold the pointer over a decode, its waterfall label or its station on the map to see which rule applied. You can turn rules on and off, reorder them and change their colors.

"New" is judged by the ADIF log chosen in **SpotHub → Display**, the one the spot colors use. Without a log, everything is new. A change of the rules or the log applies to decodes from then on; lines already shown keep their colors.

DXCC entities follow the ARRL's list, so Sicily counts as Italy. **Include extra WAE entities** counts and names such entities on their own, for the WAE award and CQ contests.

To color LoTW users, the window downloads the ARRL's public list of LoTW users once a week. Nothing is sent with the request.

### Filters

- **CQ/73** above **Band activity** shows only CQs, and sign-offs while **Highlight also messages with 73 or RR73** is on.
- The **Filters** page of the settings hides decodes by text, callsign, country, continent or what you have worked, and holds lists of what to always show. **Bypass** switches these filters off for a moment.
- **RX/QSO** ignores the filters, except the three text lists.
- `ALL.TXT` keeps the decodes these filters hide. As in WSJT-X, it leaves out those judged false: a few unusual message forms below -12 dB, and more with **Reduce false decodes** on.

### Alerts

The **Alerts** page of the settings plays a short tone on the computer's default audio output, for example when someone calls you or a new DXCC entity appears. Alerts are off by default and never sound while the radio transmits. A decode that a filter hides is silent, except a message to your call that **RX/QSO** still shows.

### Reporting

The **Network Services** page of the settings holds two services.

**UDP Server** sends the decodes to a program such as GridTracker or JTAlert, in WSJT-X's own format. It is on by default and sends only to this computer (`127.0.0.1`, port 2237). A multicast group such as `224.0.0.1` reaches several programs, among them AetherSDR's own WSJT-X spot listener. The programs see the window as `AetherSDR-FT8`.

With **Accept UDP requests** on, such a program can clear the lists, ask for the decodes again, highlight a callsign, change your grid for this session, and set the mode, the receive offset and the station to call. It can also answer a decode for you, which starts transmitting as your own double-click would, send a free text and halt transmit. Requests are taken only from this computer, from the server you entered or, with a multicast group, from your own network. Off by default.

**PSK Reporter** reports the stations you decode to [pskreporter.info](https://pskreporter.info): those calling CQ or sending their grid. Off by default. It needs your callsign and grid, and sends every two minutes. The antenna comes from **Station Information** on the **Frequencies** page.

### What isn't decoded

A slot is not decoded if its audio started more than a second late (half a second for FT4), if audio is missing in it, or if the radio transmitted during it.

## Transmitting

Transmitting needs **My Call** on the **Station** page of the settings, a slice that is the radio's TX slice, and a radio TX time-out of at least 15 seconds for FT8 or 7 seconds for FT4. The window uses your callsign from its own settings, never the one stored in the radio.

Set the power at the radio as for any digital mode, then use **Pwr** at the bottom of the window to lower the audio if you need to. All the way right is full level.

### Calling CQ

1. Choose the band and mode, and pick a clear transmit offset on the waterfall.
2. Turn on **Auto**, so that the window moves through the messages by itself.
3. Set the **CQ:** box to **CQ: First** to answer the first station that calls you. With **CQ: None** you choose the caller yourself.
4. Click **Call CQ**. It turns on **Enable TX**, which is red while transmit is enabled.

To call only some stations, choose or type a word in the field beside **Call CQ** first: `POTA` sends `CQ POTA`. It can be 1 to 4 letters or 3 digits. A new word joins the list, which you can edit on the **Transmit** page of the settings. The field is empty again when you close the window. It is off in a contest, which has its own word, and for a callsign such as `PJ4/K1ABC`, which leaves no room for one.

The message goes out in your own time slots: the even ones or the odd ones. The **TX even** button shows which, and a click changes it to **TX odd**. **Hold TX** keeps your transmit offset where it is when you pick a station.

### Answering a station

Double-click its line in **Band activity** or **RX/QSO**. The window fills in the call, grid, report and messages, picks the other time slots, and turns on **Enable TX**. To choose the station without transmitting, turn off **Double-click on call sets Tx enable** on the **Transmit** page of the settings.

You can also double-click a callsign on the waterfall, or a station on the map, after turning on the option for it on the **Decoder** page.

With QRZ lookups set up in **Radio Setup**, the card at the right shows the station's name and address.

While you transmit, and for 5 minutes after, the decoder also looks for messages to you and from the station in **DX Call**, so weaker replies decode. For FT8 this needs **Enable AP** in the settings under **Decoder**. FT4 always does it. Clear **DX Call** when you are done with a station.

### Waiting for a station

These buttons let a decode turn on **Enable TX** later. Nothing else does.

| Button | What it waits for |
|--------|-------------------|
| **Reply** | A call to you from the station in **DX Call**, once |
| **DX Call** | A CQ from the station in **DX Call** |
| **Pounce** | A CQ, chosen as the **CQ:** box says |

With **CQ: New Ones**, **Pounce** answers only a CQ colored as a new call on this band or a new DXCC entity. **Alt+B** chooses it and turns **Pounce** on or off, like **Best S+P** in WSJT-X. Without a log every station is new.

Each is off when the window opens. **Halt TX**, a watchdog, a transmit fault, a change of mode or callsign, a disconnect and closing the window turn all of them off.

### The messages

The window makes **Tx1** to **Tx6** for each contact, and **Auto** picks among them. You need the rows only to step in, or without **Auto**. Show them with **View > Tx1 to Tx6**. Under **Messages** on the **Transmit** page of the settings you can leave out **Tx1**, choose **RRR** or **RR73** for **Tx4**, and choose a sign-off for **Tx5** from your **Tx Macros**. The sign-off must contain the word `73`.

### Stopping

- **Halt TX** or **Esc** stops at once, in the middle of a message.
- Clicking **Enable TX** again lets the message on the air finish.
- **Enable TX** goes off by itself after the final 73, and after six minutes without a key press or click in the window. Both are settings on the **Transmit** page.
- Closing the window stops transmitting.

**Tune** sends a steady carrier at the transmit offset, for 90 seconds at most.

While the FT8/FT4 window is the active one, the Space bar and the CW keys don't key the radio.

### With other programs

Between messages the transmitter is free, and whoever keys first has it until it unkeys. If another program is transmitting at your slot, the window waits, starts late if there is still time, and turns **Enable TX** off after missing two slots in a row.

The speech processor, compander, VOX and transmit equalizer are off from your first message until **Enable TX** goes off, and then return to what they were. The transmit filter is narrowed only during each message.

### Keys

| Key | What it does |
|-----|--------------|
| **Alt+N** | **Enable TX** on or off |
| **Esc** | Halt, and clear the station |
| **Alt+H** | Halt |
| **Alt+T** | **Tune** on or off |
| **Alt+1** to **Alt+6** | Send that message now |
| **Ctrl+1** to **Ctrl+6** | Send that message next |
| **Alt+G** | Make the standard messages |
| **Alt+B** | **Pounce** with **CQ: New Ones** on or off |
| **Alt+Q** | Log the contact |
| **F4** | Clear the station |
| **F11**, **F12** | Receive offset down or up 1 Hz; with Ctrl, both offsets |
| **Shift+F11**, **Shift+F12** | Transmit offset down or up 60 Hz (90 Hz in FT4) |

## Logging

When a contact is complete, the **Log QSO** window opens with what is known of it. Check it, add what you like, and click **OK**. **Log QSO** in the main window, or **Alt+Q**, opens it at any time. **Retain** keeps a value for the next contact. If another contact ends while the window is open, its own window follows.

- **Where contacts go:** `wsjtx_log.adi`, an ADIF file in the same folder as `ALL.TXT` (**File → Open log directory**). WSJT-X's own log is never touched.
- **Your ADIF log:** if you chose one in **SpotHub → Display**, each contact is added to it too, so the colors stay current. To stop that, turn off **Add QSOs logged here to this ADIF log** on the **Colors** page of the settings.
- **Other programs:** the UDP server announces each logged contact, as WSJT-X does.

On the **Logging** page of the settings:

- To log every contact without the window, keep **Log automatically** on and turn **Contesting only** off.
- To log only when you ask, turn off both **Prompt me to log QSO** and **Log automatically**.

The **Transmit** page can clear the station or move the receive offset after a contact is logged.

### Uploading

The **Logging** page can also send each logged contact to **Cloudlog** or **Wavelog** and to **eQSL.cc**. Both are off by default.

- **Cloudlog or Wavelog:** enter its address, an API key and your station ID. **Test API Key** checks the key. Use an `https://` address if you can: with `http://` the key can be read on the way.
- **eQSL.cc:** enter your username, password and QTH nickname.

The API key and the password are kept in the system keychain, not in the settings file. If an upload fails, the top of the window says so. The contact is still in your log, but it is not sent again: upload it from the log file yourself.

### If something goes wrong

If the log can't be written, the window stays open and says why. The contact is not lost or sent anywhere until it is in the file.

## Contests

Choose the contest on the **Special Operating Activity** page of the settings. Its name then shows at the top of the window. These are here: NA VHF, EU VHF, ARRL Field Day, FT Roundup, WW Digi and ARRL Digi. Choose **None** when the contest is over.

| Contest | What you send | What to fill in first |
|---------|---------------|-----------------------|
| NA VHF, WW Digi, ARRL Digi | Your 4-character grid | **My Grid** |
| EU VHF | Report, serial number and 6-character grid | **My Grid**, with 6 characters |
| ARRL Field Day | Class and section, like `6A SNJ` | **Field Day** |
| FT Roundup | Report and state or province; with `DX`, a serial number | **FT Roundup** |

- The CQ says `CQ TEST`, `CQ FD`, `CQ RU` or `CQ WW`. For another contest with the same exchange, turn on **CQ with individual contest name** and enter up to four letters.
- Except in EU VHF, a contact starts with the exchange, so **Tx1** is left out.
- **Tx#** is the next serial number. It goes up by one with each contact you log. You can change it.
- With the settings of a new installation, contest contacts are logged at once, without the **Log QSO** window. If an exchange is missing, the window opens so that you can fill it in.
- **DX Call** can't wait for a station in a contest. **Reply** and **Pounce** can.

### Contest log and Cabrillo file

Contest contacts go in the ADIF log like any other, and also in a contest log. In the **File** menu:

1. **Reset contest log...** before each contest. The old log is kept beside the new one, under a name with the date.
2. **Contest log...** shows the contacts.
3. **Export Cabrillo log...** asks for the header lines and where to save the file. Check the file against the contest's rules before you send it: the window doesn't work out the score, and every contact is in it, duplicates too.

## Calling a DXpedition (Hound)

Some DXpeditions use FT8's Fox and Hound mode: one station, the Fox, answers several callers, the Hounds, at once. **Hound** is for calling such a station, in FT8 only. Choose it on the **Special Operating Activity** page of the settings, and **None** afterwards. Being the Fox, and **SuperFox**, aren't supported: use WSJT-X for them.

1. Choose **Hound**, and tune to the frequency the DXpedition announced.
2. Double-click one of the Fox's messages. You call it above 1000 Hz, in the second half of each half-minute.
3. When the Fox sends you a report, the window answers on the Fox's frequency. The Fox's **RR73** ends the contact and logs it.

- A Hound calls for five minutes, then **Enable TX** goes off. Click it again to go on.
- The window decodes only below 1000 Hz, where the Fox is. **Rx All** above **Band activity** shows the other Hounds too.

## Reference

### View menu

**View**, at the bottom of the window, chooses the panels. The waterfall, **RX/QSO** and the controls are always shown. You can hide the map, **Band activity**, the QRZ card and **Tx1 to Tx6**.

- **Tx1 to Tx6** starts hidden. The rows appear by themselves while **Auto** is off, because you then choose each message.
- With **Band activity** hidden, double-click a callsign on the waterfall to answer it.
- While the map is hidden, the window doesn't ask PSK Reporter who heard you. While the QRZ card is hidden, it doesn't look stations up.
- **RX/QSO beside the waterfall** gives a short, wide window. **RX/QSO below the waterfall** gives a tall, narrow one when the other panels are hidden.
- **Reset layout** brings back the panels, their sizes and the column widths.

### File menu

| Item | What it does |
|------|--------------|
| **Open...**, **Decode remaining files in directory...**, **Open folder...** | Decode saved slot `.wav` files. |
| **Open log directory** | The folder with `ALL.TXT` and `wsjtx_log.adi`. |
| **Contest log...**, **Export Cabrillo log...**, **Reset contest log...** | The contest log. See [Contests](#contests). |
| **Show jt9 working folder** | `jt9`'s scratch folder while decoding. |
| **About FT8/FT4...** | What the tool is, and WSJT-X's copyright notice. |

### Saving

The **Saving** page of the settings chooses whether each slot's audio is kept as a `.wav` file (none, only slots with decodes, or all) and how `ALL.TXT` is split. As in WSJT-X, no audio is kept by default.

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

1. In Terminal, run `sysctl kern.sysv.shmmax`. If it says `52428800`, close WSJT-X or another AetherSDR's FT8/FT4 window, then close this window and open it again.
2. If it says anything smaller, WSJT-X's setting is not in force. Install it as WSJT-X's own instructions for macOS say, turn on **sysctl** in **System Settings → General → Login Items & Extensions** if it is off, and restart the Mac. A macOS upgrade can turn it off.

### Enable TX is gray, or goes off again

Hold the pointer over **Enable TX** for the reason it is gray. If it goes off after a click, the reason is at the top of the window. The common ones:

- **"Enter your callsign in Settings before transmitting"**: fill in **My Call** on the **Station** page.
- **"The FT8 tool's slice is not the TX slice"**: make the window's slice the radio's TX slice.
- **A TX timeout that is too short**: raise the radio's TX time-out to 15 seconds or more.

### "Running, but there is no active slice"

The window decodes the active slice's audio. Select a slice in AetherSDR, or open one.

## See also

- [FT8 Receiver](./ft8-receiver.md)
- [WSJT-X Integration](./wsjt-x-integration.md)
- [WSPR Receiver](./wspr-receiver.md)
- [WSJT-X](https://wsjt.sourceforge.io/wsjtx.html)

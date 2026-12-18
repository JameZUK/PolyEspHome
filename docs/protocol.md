# Protocol

How a Poly Sync 20 reports call, mute and button state to a Bluetooth client, as PolyEspHome uses it. Each claim
carries a label: **CONFIRMED** (seen on a live device), **LIKELY** (strong inference, not tested every way) or
**OPEN** (unknown).

The protocol is Plantronics' BladeRunner ("deckard"), the one Poly's desktop software uses to talk to its devices.
It was worked out for interoperability from live captures and from how that software frames and names its
messages. No Poly code or files are included in this project.

## Transport

| | |
|---|---|
| Bluetooth | Classic (BR/EDR) only. The Sync 20 has no BLE advertising. **CONFIRMED** |
| Service | SDP record "PltHeadsetDataService", UUID `82972387-294e-4d62-97b5-2668aa35f618`, over RFCOMM. **CONFIRMED** |
| RFCOMM channel | Assigned when the speaker boots. One unit used 14, then 15 after a restart, so look it up over SDP before each connect. **CONFIRMED** |
| Security | Needs an authenticated (bonded) link. Pair once with the speaker in pairing mode (SSP, Just Works). Outside pairing mode a new device gets "Pairing Not Allowed" (HCI 0x18). **CONFIRMED** |
| Coexistence | Works alongside the speaker's audio link to a BT600 or phone, and reports that link's call state. **CONFIRMED** |
| Link limit | The speaker stopped accepting pages (page timeout) while it had two other hosts connected, the BT600 and a PC's audio link. It looks like it allows two links at a time. **LIKELY** |
| Device ID | Vendor 0x0055 (Plantronics, Bluetooth SIG source), product 0x016D. **CONFIRMED** |

## Framing (protocol version 1)

```
byte0     (version << 4) | (length >> 8)     version = 1
byte1     length & 0xff                      length = bytes after these two (= 4 + payload)
byte2..4  address bits 27..4                 28-bit "Type 1" address; the host uses 0
byte5     (address bits 3..0 << 4) | message type
byte6..   payload
```

| Type | Message | Payload |
|---|---|---|
| 1 | HostNegotiate | min version, max version, 0 |
| 2 | GetSetting | u16 ID (big-endian) |
| 3 | SettingSuccess | u16 ID, value |
| 4 | SettingException | u16 ID, … |
| 5 | Command | u16 ID, arguments |
| 6 | CommandSuccess | u16 ID |
| 7 | CommandException | u16 ID, … |
| 8 | DeviceProtocolVersion | min, max |
| 9 | Metadata | three u16-counted lists of u16 IDs: commands, settings, events |
| 0xA | Event | u16 ID, value |
| 0xB | CloseSession | |
| 0xC | ProtocolRejection | |

A packet can split across RFCOMM reads, or several can share one; reassemble by the length field.

## Session

1. Host sends `10 07 00 00 00 01 01 02 00`: HostNegotiate, versions 1 to 2. **CONFIRMED**
2. The speaker answers `10 06 00 00 00 08 01 02` (DeviceProtocolVersion 1..2), then Metadata (48 commands,
   68 settings, 52 events on firmware `47041905`), then event 0x0C00. **CONFIRMED**
3. From then on the speaker sends events on its own. Read a setting with `10 06 00 00 00 02 <ID hi> <ID lo>`.
   **The speaker handles one GetSetting at a time.** Requests sent while one is outstanding are dropped, so send
   the next one only after the answer. **CONFIRMED**

## Names

Message names and value lists below are the ones Poly's desktop software uses for these IDs, read from it for
interoperability. Where a name is missing, nothing in that software names the ID and the meaning comes from live
values only.

## Call, audio and buttons

### 0x0E1E Audio Status (event, setting)

`CC PP SS MM`: codec, port, speaker gain, mic gain.

| Byte | Meaning |
|---|---|
| CC | Codec on the audio path, below. **CONFIRMED** for 0, 4 and 5 |
| PP | Port (host link) carrying the audio, numbered as in 0x0E22. 2 and 3 seen, matching the BT600's link. **CONFIRMED** |
| SS | Speaker gain, 0–15. Each path keeps its own: 7 for call audio, 15 otherwise on the test unit. **CONFIRMED** |
| MM | Mic gain: 0x0F live, 0x00 muted. Mute from the speaker's button and from a softphone (Teams, Zoom) both show here. **CONFIRMED**. Only meaningful with a voice codec: A2DP has no microphone path and always shows 0x00. **CONFIRMED** |

Codec values (Poly's list, by position): 0 none, 1 CVSD, 2 G.726, 3 G.722, 4 mSBC, 5 A2DP sink, 6 stereo SBC,
7 aptX, 8 aptX low latency, 9 USB audio (telephony), 10 USB audio (music), 11 CELT, 12 WBS, 13 BV32, 14 BV16,
15 WBMC, 16 CELT duplex 48 kHz, 17–20 LC3 variants, 21 aptX Adaptive, 22 aptX HD, 23 AAC.

- A call through the BT600 uses 4 (mSBC, wideband HFP). **CONFIRMED**
- Media audio uses 5 (A2DP). **CONFIRMED**. Short A2DP bursts came before a softphone call connected, probably
  its ring-back tone. **LIKELY**
- A softphone without Poly call control that mutes by closing the microphone: the host drops the voice link and
  the speaker moves from 4 to 5 within 0.2 s, and back when the app unmutes. Seen with one softphone on macOS.
  **LIKELY** for others.

### 0x0E22 Headset Call Status (event, setting)

u16 count, then one entry per host link:

```
LL            connection ID (port), as in 0x0E1E PP
SS            call state
u16 n, n      caller number   (u16 byte length, then bytes)
u16 n, n      caller name
```

States: 0 idle, 1 active (**CONFIRMED**), 2 ringing, 3 dialing, 4 active and ringing, 5 on hold (**LIKELY**,
Poly's list by position).

- With the BT600 the number and name are empty, so each entry is 6 bytes. **CONFIRMED**. Their encoding (byte
  length, ASCII) matches Poly's other string values. **LIKELY**
- The state follows the BT600's call control. A softphone with Poly call control (Teams, Zoom) sets the link
  active for the call. **CONFIRMED**
- A softphone without call control opens the voice audio (0x0E1E codec 4) but leaves the state idle. **CONFIRMED**.
  The same softphone has done both on the same day: two calls only opened the audio, two later ones set the link
  active and ended it on hang-up. **CONFIRMED**
- With call control, mute and unmute in the app show only as 0x0E1E mic gain (0x00 / 0x0F), with no button event;
  the speaker's own mute button also sends 0x0E2B. **CONFIRMED**
- The speaker's call button toggles the BT600's hook state even then: pressing it during such a call set the link
  active, and pressing it again set it idle. **CONFIRMED**
- The list has had two entries, ports 2 and 3, with the BT600 on 3 (and on 2 on an earlier day). What the second
  entry is: **OPEN**.

### 0x0E32 Extended Call Status (setting)

`SS` + u16 length + number + u16 length + name. Read `01 00 00 00 00` during an active call, so 1 is active here
too. Poly's value list for this message leaves "active" out, so its values aren't list positions. **LIKELY**

### 0x0E2B Headset Button Pressed Report (event)

`AA` + u16 count + count × u16 button ID.

| Field | Values |
|---|---|
| Action | 0 short press, 1 medium, 2 long, 3 very long, 4 double, 5 very very long, 6 super long, 7 press, 8 release, 9 slide up, 10 slide down, 11 slide short, 12 triple, 13 slide left, 14 slide right. The Sync 20 sends 7 for mute and volume, 0 for the call button. **CONFIRMED** for 0 and 7 |
| Button | 0 call answer/end, 1 mute, 2 volume up, 3 volume down, 4 mobile call, 5 computer call, 6 desk-phone call, 7 hook, 8 voice recognition, 9 power, 10 DECT subscription, 11 Bluetooth pairing, 12 play, 13 track forward, 14 track back, 15 ANC, 16 pairing, 17 ANC low, 18 ANC high, 19 Teams, 20–21 boom left/right, 22 dock, 23 custom, 24 daisy chain, 25 headset swap, 26–28 sliders, 29 battery status |

On the Sync 20: mute = 1, volume = 2 and 3, the call button = 7 (hook), the rocket button = 23 (custom).
**CONFIRMED**. Long presses: **OPEN**.

### 0x0C00 / 0x0C02 Port connected / disconnected (events)

`PP`: a host link came up or went down on port PP. After the ESP32 connects the speaker sends 0x0C00 for each
connected port (3 and 4 seen). 0x0C02 then 0x0C00 for port 2 when a host dropped and came back. **LIKELY**

The 0x0C00 setting reads `00 04 01 02 03 04 00 02 03 04 02` (all ports, then the connected ones, then one more
byte); 0x0C04 reads ports 1–4 with a type each (`02 08 08 01`). Layout **OPEN**.

## Battery

### 0x0A1A Battery Info (setting), 0x0A1C (event)

`LL NN CC TTTT HH`: level, number of levels, charging, u16 minutes of talk time (0xFFFF = unknown), talk time is a
high estimate. The test unit reads level 10 of 11 (full). **LIKELY**. The charging byte has toggled 0 → 1 → 0
within a few seconds; what caused it is **OPEN**.

## Settings on the Sync 20

Read with GetSetting; the value is the reply after the ID. Values as read on the test unit (firmware `47041905`),
with Poly's value names where it has them. Most can be set with a Command of the same ID; where the read and the
write IDs differ, both are listed.

| ID | Name | Read | Values |
|---|---|---|---|
| 0x0403 | Volume Level Tones | 02 | 1 at every level, 2 min/max only |
| 0x0404 / 0x0406 | Second Incoming Call (write / read) | 01 | 0 ignore, 1 once, 2 continuous |
| 0x040B | Mute On/Off Alerts | 02 | 0 voice, 1 double tone, 2 single tone |
| 0x040C | Answering Call | 01 | |
| 0x0411 | Notification Tones | 01 | on/off |
| 0x0412 | Connection Indication | 03 | 2 voice, 3 tone |
| 0x0418 | Volume Min/Max Alerts | 00 | 0 tone, 1 voice |
| 0x041A | Custom Button (the rocket button) | 04 | 0 play/pause, 1 redial, 2 voice assistant, 3 clear trusted device, 4 status check, 5 hold/resume |
| 0x041B | Battery Level Indicator | 01 | on/off |
| 0x041E | Bluetooth Permission Mode | 01 | on/off |
| 0x041F | Clear Trusted Devices | 00 | |
| 0x0423 | Mute Alerts | 01 | on/off |
| 0x0424 | Standby Disconnect Bluetooth | 01 | on/off. "Disconnect Bluetooth when device enters standby mode" (Poly Lens). With it on, the speaker closes an idle data link 60 minutes after the last audio change or new connection. Command 0x0424 `00` turns it off: CommandSuccess, event 0x0424 `00`, and it reads back `00`. **CONFIRMED** |
| 0x042F | Bluetooth Friendly Name | u16 length + ASCII, NUL-terminated | "Poly Sync 20" |
| 0x0808 | Headset LED Alert Mode (Enable, Timeout) | 00 00 | |
| 0x0A24 / 0x0A26 | Pairing Mode (write / read) | 00 | |
| 0x0A32 / 0x0A34 | Lync Dial Tone (write / read) | 01 | on/off |
| 0x0E0A | Speaker Volume | 00 00 07 | value type, then a u16 volume |
| 0x0E1A | Language Selection | 08 09 | 0x0809: a Windows language ID, English (UK). **LIKELY** |
| 0x0E2C | Teams Button Invocation Mode | 00 | |
| 0x0F0E | Noise Exposure | 01 | |
| 0x0F10 | Hours on Phone Per Day | 04 | |
| 0x0F18 / 0x0F19 | Mobile / VoIP Interface Audio Bandwidth | 02 | 1 narrowband, 2 wideband |
| 0x0F3A | Audio Channels | 01 | |
| 0x0F3B / 0x0F3C | Ringtone (VoIP / mobile) | 01 | on/off |
| 0x0F45 | Equalizer | 01 | 0 bass, 1 flat, 2 bright |
| 0x0321 | MS Teams Device Support | 00 | |

Device information (per-unit values such as serial numbers and the Bluetooth address are left out here):

| ID | Name | Format |
|---|---|---|
| 0x0A00 | Product name | u16 character count + UTF-16BE: "Poly Sync 20". **CONFIRMED** |
| 0x0A01 | Serial Number Tattoo | u16 length + ASCII. **CONFIRMED** |
| 0x0A02 | Product Id | u16: 0x016D. **CONFIRMED** |
| 0x0A03 | Build Code | u16 length + ASCII. **CONFIRMED** |
| 0x0A04 | Firmware Version | 4 bytes: `47041905`. **CONFIRMED** |
| 0x0A1D | Set ID | Major, Minor, Revision, Build: four u16 |
| 0x0A1E | Serial Number | u16 length + 16-byte ID |
| 0x0A25 | Updateable Version Components | `00 02 01 A0`. Layout **OPEN** |
| 0x0A27 | Component Version | Needs an argument (exception without one). **OPEN** |
| 0x0A40 | (no name) | The speaker's own Bluetooth address as NAP (2 bytes), UAP (1), LAP (4). **LIKELY** |
| 0x0A42 | Bluetooth Connection Info | Needs a connection offset argument (connection_offset, nap, uap, lap, priority, product name). **OPEN** |
| 0x0A52 | Vendor Id | u16: 0x047F, Plantronics' USB vendor ID. **CONFIRMED** |
| 0x0A11 | (no name) | u16: 0x016D, the product ID again. **OPEN** |
| 0x0A18 | (no name) | UTF-16BE "Poly Sync 20", a second name. **OPEN** |
| 0x0A36 | (no name) | UTF-16BE "COM.PLANTRONICS". **OPEN** |
| 0x0A61 | (no name) | u32: 400. **OPEN** |
| 0x0AFE | (no name) | 7 bytes. **OPEN** |

Also unnamed and **OPEN**: 0x030F and 0x03B2 (44- and 46-byte tables, likely calibration), 0x03AE, 0x041C,
0x041D, 0x0818, 0x0F00.

### Exceptions

A SettingException or CommandException carries the ID, then a u16 code. 0x0012 came back for settings with no
value at the time (0x0422, 0x0E2E). 0x0014 came back with a count, for settings that need an argument (0x0810,
0x0814, 0x0A27, 0x0A42, 0x0E30). **LIKELY**

## Every ID the Sync 20 lists

From its Metadata (firmware `47041905`). "?" = no name found.

| ID | Name | Command | Setting | Event |
|---|---|:-:|:-:|:-:|
| 0x0001 | ? | ✓ |  |  |
| 0x0004 | ? |  |  | ✓ |
| 0x0300 | ? | ✓ |  |  |
| 0x030F | ? |  | ✓ |  |
| 0x0318 | Digital Microphone Mode | ✓ |  | ✓ |
| 0x0321 | MS Teams Device Support |  | ✓ |  |
| 0x03AA | Factory Test Mode | ✓ |  | ✓ |
| 0x03AE | ? |  | ✓ |  |
| 0x03AF | ? | ✓ |  |  |
| 0x03B2 | ? | ✓ | ✓ |  |
| 0x0403 | Volume Level Tones | ✓ | ✓ | ✓ |
| 0x0404 | Second Incoming Call | ✓ |  | ✓ |
| 0x0406 | Second Incoming Call |  | ✓ |  |
| 0x040B | Mute On/Off Alerts | ✓ | ✓ | ✓ |
| 0x040C | Answering Call | ✓ | ✓ | ✓ |
| 0x0411 | Notification Tones | ✓ | ✓ | ✓ |
| 0x0412 | Connection Indication | ✓ | ✓ | ✓ |
| 0x0418 | Volume Min/Max Alerts | ✓ | ✓ | ✓ |
| 0x041A | Custom Button | ✓ | ✓ | ✓ |
| 0x041B | Battery Level Indicator | ✓ | ✓ | ✓ |
| 0x041C | ? | ✓ | ✓ | ✓ |
| 0x041D | ? | ✓ | ✓ | ✓ |
| 0x041E | Bluetooth Permission Mode | ✓ | ✓ | ✓ |
| 0x041F | Clear Trusted Devices | ✓ | ✓ | ✓ |
| 0x0422 | ? | ✓ | ✓ | ✓ |
| 0x0423 | Mute Alerts | ✓ | ✓ | ✓ |
| 0x0424 | Standby Disconnect Bluetooth | ✓ | ✓ | ✓ |
| 0x042F | Bluetooth Friendly Name | ✓ | ✓ | ✓ |
| 0x0808 | Headset LED Alert Mode On/Off | ✓ | ✓ | ✓ |
| 0x0810 | ? | ✓ | ✓ | ✓ |
| 0x0812 | ? |  |  | ✓ |
| 0x0814 | Device Power State | ✓ | ✓ |  |
| 0x0818 | ? |  | ✓ |  |
| 0x081B | ? | ✓ |  |  |
| 0x0A00 | Product Name |  | ✓ |  |
| 0x0A01 | Serial Number Tattoo |  | ✓ | ✓ |
| 0x0A02 | Product Id |  | ✓ |  |
| 0x0A03 | Build Code |  | ✓ | ✓ |
| 0x0A04 | Firmware Version |  | ✓ |  |
| 0x0A11 | ? |  | ✓ |  |
| 0x0A18 | ? |  | ✓ |  |
| 0x0A1A | Battery Info |  | ✓ |  |
| 0x0A1B | ? |  | ✓ |  |
| 0x0A1C | Battery Info |  |  | ✓ |
| 0x0A1D | Set ID | ✓ | ✓ | ✓ |
| 0x0A1E | Serial Number |  | ✓ |  |
| 0x0A1F | ? |  | ✓ |  |
| 0x0A21 | Set ID Write Mode | ✓ | ✓ | ✓ |
| 0x0A24 | Pairing Mode On/Off | ✓ |  | ✓ |
| 0x0A25 | Updateable Version Components |  | ✓ |  |
| 0x0A26 | Pairing Mode On/Off |  | ✓ |  |
| 0x0A27 | Component Version |  | ✓ |  |
| 0x0A28 | Low Battery Voice Prompt |  |  | ✓ |
| 0x0A32 | Lync Dial Tone | ✓ |  | ✓ |
| 0x0A34 | Lync Dial Tone (read) |  | ✓ |  |
| 0x0A36 | ? |  | ✓ |  |
| 0x0A38 | ? |  | ✓ |  |
| 0x0A3A | Clear Tombstone | ✓ |  | ✓ |
| 0x0A40 | ? |  | ✓ |  |
| 0x0A42 | Bluetooth Connection Info |  | ✓ | ✓ |
| 0x0A44 | Bluetooth Connection Priority | ✓ |  |  |
| 0x0A46 | Bluetooth Connect Disconnect | ✓ |  |  |
| 0x0A4A | Bluetooth Add Pairing | ✓ |  |  |
| 0x0A52 | Vendor Id |  | ✓ |  |
| 0x0A61 | ? |  | ✓ |  |
| 0x0AFE | ? |  | ✓ |  |
| 0x0C00 | Port Connected |  | ✓ | ✓ |
| 0x0C02 | Port Disconnected |  |  | ✓ |
| 0x0C04 | ? |  | ✓ |  |
| 0x0E0A | Speaker Volume | ✓ | ✓ | ✓ |
| 0x0E1A | Language Selection | ✓ | ✓ | ✓ |
| 0x0E1E | Audio Status |  | ✓ | ✓ |
| 0x0E22 | Headset Call Status |  | ✓ | ✓ |
| 0x0E2B | Headset Button Pressed Report |  |  | ✓ |
| 0x0E2C | Teams Button Invocation Mode | ✓ | ✓ | ✓ |
| 0x0E2D | Teams Button Invocation Mode |  |  | ✓ |
| 0x0E2E | Teams Notification Status | ✓ | ✓ | ✓ |
| 0x0E30 | ? |  | ✓ |  |
| 0x0E32 | Extended Call Status |  | ✓ |  |
| 0x0F00 | ? |  | ✓ |  |
| 0x0F0E | Noise Exposure | ✓ | ✓ | ✓ |
| 0x0F10 | Hours on Phone Per Day | ✓ | ✓ | ✓ |
| 0x0F13 | Restore Defaults | ✓ |  |  |
| 0x0F18 | Mobile Interface Audio Bandwidth | ✓ | ✓ | ✓ |
| 0x0F19 | VoIP Interface Audio Bandwidth |  | ✓ | ✓ |
| 0x0F3A | Audio Channels | ✓ | ✓ | ✓ |
| 0x0F3B | Ringtone | ✓ | ✓ | ✓ |
| 0x0F3C | Mobile Interface Ringtone Mode | ✓ | ✓ | ✓ |
| 0x0F45 | Equalizer | ✓ | ✓ | ✓ |
| 0x1241 | Clear Paired Devices | ✓ |  |  |

## How the ESP32 uses it

`components/poly_bladerunner` runs Bluedroid with Classic only (BLE released, which frees RAM for Wi-Fi):

1. SDP search for the service UUID; if that finds nothing, it searches every record and matches the service name.
2. `esp_spp_connect` with authentication on the channel found. The first connect bonds, if the speaker is in pairing
   mode; the bond is kept in NVS.
3. HostNegotiate, then GetSetting 0x0A00, 0x0A04, 0x0E1E, 0x0E22 and 0x0A1A, one at a time, so a reboot mid-call
   reports the call straight away. 0x0E1E, 0x0E22 and 0x0A1A are read again every `poll_interval`. With
   `log_all_settings: true` it also reads every setting the Metadata lists and logs the replies, which is how the
   settings table above was filled in. With `standby_disconnect` set it also reads 0x0424 and, if it differs, sends
   Command 0x0424 once per connection, holding the request queue until CommandSuccess or CommandException.
4. Events update the entities:
   - In call: any link active, dialing, active and ringing, or on hold; or voice audio up for
     `audio_only_call_after` with no call state (a softphone without call control). Such an audio-only call
     carries on through media audio that starts within 5 s of the voice audio going (an app mute), and ends after
     5 s with no audio.
   - Ringing: any link ringing, or active and ringing.
   - Muted: mic gain 0 on a voice codec, or an audio-only call that has moved to media audio.
5. A closed or refused link retries after `reconnect_interval`, backing off to 5 minutes after repeated failures.
   A link the speaker closes after it was open retries after 2 s, and the entities hold their state for a minute.

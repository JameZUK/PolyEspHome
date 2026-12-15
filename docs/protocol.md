# Protocol

How a Poly Sync 20 reports call, mute and button state to a Bluetooth client, as PolyEspHome uses it. Each claim
carries a label: **CONFIRMED** (seen on a live device), **LIKELY** (strong inference, not tested every way) or
**OPEN** (unknown).

The protocol is Plantronics' BladeRunner ("deckard"), the one Poly's desktop software uses to talk to its devices.
It was worked out for interoperability from live captures and from how that software frames its packets. No Poly code
or files are included in this project.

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

## IDs

| ID | Kind | Value | Meaning |
|---|---|---|---|
| 0x0E1E | event, setting | `AA SS VV MM` | AA: 0x04 call audio up, 0x00 none. SS: the host link carrying audio (2 or 3 seen). VV: speaker volume 0–15. MM: microphone, 0x0F live, 0x00 muted. Mute from the speaker's button and from the softphone (Teams, Zoom) both show here. **CONFIRMED** |
| 0x0E22 | event, setting | u16 count, then per host link `LL CC 00 00 00 00` | Call state per host link. LL: link ID. CC: 0x00 idle, 0x01 in a call. Other CC values (ringing, held) are **OPEN**. **CONFIRMED** for 0 and 1 |
| 0x0E2B | event | `PP 00 01 00 BB` | Button. BB: 0x01 mute, 0x02 volume up, 0x03 volume down, 0x07 call, 0x17 the rocket (app launch) button. PP: 0x07 for mute and volume, 0x00 for call and rocket. **CONFIRMED** (meaning of PP **OPEN**) |
| 0x0C00 | event, setting | | Connected hosts or ports. **LIKELY** |
| 0x0A00 | setting | u16 count + UTF-16BE | Product name, "Poly Sync 20". **CONFIRMED** |
| 0x0A01 | setting | u16 count + ASCII | Serial number. **CONFIRMED** |
| 0x0A02 | setting | u16 | Product ID, 0x016D. **CONFIRMED** |
| 0x0A03 | setting | u16 count + ASCII | Build code. **CONFIRMED** |
| 0x0A04 | setting | 4 bytes | Firmware version. **CONFIRMED** |
| 0x0A1A | setting | `0A 0B xx FF FF 01` | Probably battery (level 10 of 11). Byte 2 toggles between 00 and 01. **OPEN** |
| 0x0A1C | event | as 0x0A1A | Change notice for 0x0A1A. **LIKELY** |

## How the ESP32 uses it

`components/poly_bladerunner` runs Bluedroid with Classic only (BLE released, which frees RAM for Wi-Fi):

1. SDP search for the service UUID; if that finds nothing, it searches every record and matches the service name.
2. `esp_spp_connect` with authentication on the channel found. The first connect bonds, if the speaker is in pairing
   mode; the bond is kept in NVS.
3. HostNegotiate, then GetSetting 0x0A00, 0x0A04, 0x0E1E, 0x0E22 and 0x0A1A, one at a time, so a reboot mid-call
   reports the call straight away. 0x0E1E, 0x0E22 and 0x0A1A are read again every `poll_interval`.
4. Events update the entities. A closed or refused link retries after `reconnect_interval`, backing off to 5 minutes
   after repeated failures.

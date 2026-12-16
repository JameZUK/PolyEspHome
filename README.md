<h1 align="center">PolyEspHome</h1>

<p align="center">
  <strong>Know when you're on a call, and whether you're muted.</strong><br>
  An ESPHome component that reads call, mute and volume state from a Poly Sync 20<br>
  speakerphone over Bluetooth, from a cheap ESP32. Nothing to install on the PC.
</p>

<p align="center">
  <a href="#quick-start"><strong>Quick start</strong></a> ·
  <a href="docs/README.md">Docs</a> ·
  <a href="docs/protocol.md">Protocol</a> ·
  <a href="docs/changelog.md">Changelog</a>
</p>

The Poly Sync 20 (and Sync 20+) talks to Poly's own software over a Bluetooth Classic data channel, using
Plantronics' BladeRunner ("deckard") protocol. This component makes an ESP32 a second client on that channel. The
speaker stays connected to its BT600 dongle or phone as normal; the ESP32 just listens and reports to Home Assistant.

Use it for an "on air" light, to pause announcements during calls, to warn you when you start talking while
muted, or anything else that needs to know the call state of a locked-down work laptop.

Nothing runs on the computer, so it doesn't matter what the BT600 or phone is connected to: Windows, macOS, Linux
or a phone all look the same to the speaker. Tested with a BT600 on a Mac.

## Features

| Entity | Type | What it reports |
|--------|------|-----------------|
| In call | binary sensor | A call is active, dialing or on hold on the speaker (any connected host: BT600, phone…), or its voice audio has been up for 10 s (softphones without Poly call control) |
| Ringing | binary sensor | A call is ringing |
| Muted | binary sensor | The microphone is muted, from the speaker's button **or** from the softphone (Teams, Zoom…) |
| Call status | text sensor | Idle, Active, Ringing, Dialing, Active and ringing, On hold |
| Audio | text sensor | The codec in use: None, mSBC (call), A2DP (media)… |
| Call audio | binary sensor | The voice audio link is up |
| Volume | sensor | Speaker volume, 0–15 |
| Battery, Charging | sensor, binary sensor | Speaker battery level and charging state |
| Button | event | Each press: `mute`, `volume_up`, `volume_down`, `call`, `rocket`, `teams` |
| Caller | text sensor | Caller name or number, when the host sends one (optional) |
| Call state | sensor | The call status as a number (diagnostic) |
| Link | binary sensor | The ESP32's data link to the speaker is up |
| Speaker model, Speaker firmware | text sensors | Read from the speaker on connect |

<p align="center">
  <img src="images/dashboard-desktop.png" width="560" alt="Home Assistant dashboard: call, mute, volume and button tiles, an automation that quietens the office speaker during calls, and the monitor's link, Wi-Fi, model and firmware">
  &nbsp;
  <img src="images/dashboard-mobile.png" width="200" alt="The same dashboard on a phone">
</p>

<p align="center"><sub>A Home Assistant dashboard built on these entities, with an automation that turns the office speaker down during calls.</sub></p>

Events arrive within a second. On connect the component reads the current state, so a reboot mid-call
reports the call straight away. Tested with Teams and Zoom calls through a BT600.

## Quick start

1. You need an **original ESP32** (ESP32-WROOM-32, ESP32-D0WD and similar). The S2, S3, C3, C6 and H2 have no
   Bluetooth Classic and cannot work.
2. Find the speaker's Bluetooth address, for example from your phone's or PC's Bluetooth settings, or
   `bluetoothctl devices` on Linux.
3. Copy [`example_config.yaml`](example_config.yaml), set `mac_address`, and install it with ESPHome
   (ESP-IDF framework).
4. **Pair once.** While the ESP32 is trying to connect, put the speaker in pairing mode (hold the Bluetooth
   button). The ESP32 pairs, keeps the bond, and connects on its own from then on. The speaker goes back to
   its BT600 or phone when it leaves pairing mode.

```yaml
external_components:
  - source: github://JameZUK/PolyEspHome@v0.2.0
    refresh: 0s
    components: [poly_bladerunner]

poly_bladerunner:
  mac_address: AA:BB:CC:DD:EE:FF   # your speaker
  in_call:
    name: "In call"
  muted:
    name: "Muted"
```

The full option list is in [docs/configuration.md](docs/configuration.md).

## Requirements

- An original ESP32 with ESP-IDF (ESPHome 2025.12 or later).
- A Poly Sync 20 or Sync 20+. Other Poly/Plantronics devices with a "PltHeadsetDataService" may work, but they are
  untested.
- The ESP32 takes one of the speaker's Bluetooth connection slots. The speaker keeps its BT600 (or phone) link
  alongside it, but it seems to allow only two links, so a third host may not connect at the same time.

## Documentation

| File | Read it when you want to… |
|------|---------------------------|
| [docs/install.md](docs/install.md) | Flash the ESP32, pair it with the speaker, add it to Home Assistant |
| [docs/configuration.md](docs/configuration.md) | Look up an option or entity |
| [docs/troubleshooting.md](docs/troubleshooting.md) | Fix a symptom |
| [docs/protocol.md](docs/protocol.md) | Understand the BladeRunner framing and the IDs this uses |
| [docs/development.md](docs/development.md) | Build, test with the Linux bench client, add an ID |
| [docs/changelog.md](docs/changelog.md) | See what changed in each release |

## Credits

The packet format and IDs were worked out for interoperability, from live captures and from how Poly's
desktop software talks to the speaker. No Poly code or files are included.

## Licence

MIT, see [LICENSE](LICENSE).

## Disclaimer

Not affiliated with, or endorsed by, HP, Poly or Plantronics. Poly, Plantronics and Sync are their owners'
trademarks. Use at your own risk.

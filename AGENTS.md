# Notes for AI coding agents

PolyEspHome is an ESPHome external component that reads call, mute, volume and button state from a Poly Sync 20
speakerphone over Bluetooth Classic (Plantronics BladeRunner protocol), on an original ESP32. Human docs start at
[README.md](README.md); the full index is [docs/README.md](docs/README.md).

## Facts that are easy to get wrong

- **Original ESP32 only.** The other variants have no Bluetooth Classic. Don't add `esp32_ble`,
  `esp32_ble_tracker` or `bluetooth_proxy` to the same device: the component owns the Bluetooth controller.
- **The RFCOMM channel is not fixed.** The speaker assigns it at boot (14, then 15 on the same unit). The component
  looks it up over SDP before each connect; never hard-code 14.
- **One GetSetting at a time.** The speaker drops requests sent while one is outstanding; `pump_gets_()` queues them.
- **0x0E22 is per host link, and variable-length.** u16 count, then per link: id, state, u16-length number, u16-length
  name. With the BT600 the strings are empty (6-byte entries), but a phone can send caller ID. The BT600 has been
  link 2 or 3 depending on connection order.
- **Mute is 0x0E1E byte 3** (0x0F live, 0x00 muted), for both the speaker's button and softphone mute, but only on a
  voice codec (byte 0 = 4 mSBC, 1 CVSD…). A2DP (5) always shows 0.
- **Bluedroid callbacks run on its own task.** They only queue `LinkEvent`s; all work happens in `loop()`.
- **Two ESPHome versions.** CI builds 2025.12.4 and 2026.11.3; see [docs/development.md](docs/development.md) for
  the API differences.
- **Secrets:** never commit a `secrets.yaml`, API keys, flash dumps, or captures (they hold device addresses and
  serial numbers).

## How to verify a protocol claim

Capture it on a real device (ESP32 DEBUG log or `tools/br_session.py`) and label it in
[docs/protocol.md](docs/protocol.md): **CONFIRMED** (seen on a live device), **LIKELY** or **OPEN**.

# Install

## What you need

- An **original ESP32** board (ESP32-WROOM-32, ESP32-D0WD, an "ESP32 DevKit"). The S2, S3, C3, C6 and H2 have no
  Bluetooth Classic and cannot work.
- ESPHome 2025.12 or later (the Device Builder app in Home Assistant is fine).
- The speaker's Bluetooth address: look in the Bluetooth settings of a phone or PC it has paired with, or run
  `bluetoothctl devices` on Linux.

## 1. Flash the ESP32

Copy [`example_config.yaml`](../example_config.yaml) into ESPHome, set `mac_address`, and install it the usual way:
over USB the first time, over the air afterwards. Put the ESP32 within a few metres of the speaker.

## 2. Pair it once

The data channel needs a bond, and the speaker only accepts new bonds in pairing mode.

1. Watch the ESP32's logs. Every `reconnect_interval` (20 s) it logs `Looking up the data channel over SDP`.
2. Put the speaker in pairing mode (hold its Bluetooth button until it announces pairing).
3. Within the next attempt the log shows `RFCOMM open … negotiating BladeRunner`, then the speaker's settings.
   You can restart the ESP32 to make it try at once.
4. Leave pairing mode. The speaker goes back to its BT600 or phone; the ESP32 stays connected alongside.

The bond is kept in the ESP32's NVS, so it survives restarts and OTA updates. A serial flash of a factory image erases
NVS: pair again after one.

## 3. Add it to Home Assistant

Home Assistant usually discovers the device. If it doesn't (mDNS doesn't cross VLANs), add the **ESPHome**
integration by hand with the device's hostname or IP and its API encryption key.

## Check it

Start a call on the PC or phone using the speaker. **In call** turns on within a second; mute on the speaker or in the
softphone and **Muted** follows.

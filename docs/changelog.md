# Changelog

Changes in PolyEspHome, newest first. ⚠ marks changes that may need a config update.

## v0.1.0 (2026-12-15)

First release.

- Connects an original ESP32 to a Poly Sync 20's BladeRunner data channel over Bluetooth Classic, alongside the
  speaker's BT600 or phone link.
- Entities: in call, muted, call audio, link, volume, call state, speaker model, speaker firmware, and a button event
  (mute, volume up/down, call, rocket).
- Looks up the data channel over SDP before each connect, since the speaker assigns it at boot.
- Reads the current state on connect, so a restart mid-call reports the call straight away.
- Builds with ESPHome 2025.12 and 2026.11.

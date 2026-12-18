# Changelog

Changes in PolyEspHome, newest first. ⚠ marks changes that may need a config update.

## v0.2.1 (2026-12-18)

- New `standby_disconnect` option. The speaker's "Disconnect Bluetooth when device enters standby mode" setting
  (on from the factory) made it close the ESP32's link an hour after the last audio or connection and announce the
  disconnect; the reconnect started the hour again, so it repeated through the day. `standby_disconnect: false`
  turns the setting off on each connect. Left alone unless set.

## v0.2.0 (2026-12-16)

Every message the Sync 20 supports is now decoded and documented in [protocol.md](protocol.md): names, payload
layouts and value lists for call state, audio codecs, buttons, battery and the speaker's settings.

- **In call** now also turns on when voice audio stays up for 10 seconds without the softphone signalling a call.
  Softphones without Poly call control only open the audio, so **In call** missed their calls. The delay is the
  new `audio_only_call_after` option; `0s` restores the old behaviour. Such a call carries on when the app mutes by
  closing the microphone (the speaker moves to A2DP media audio), and ends after 5 seconds with no audio.
- **In call** no longer turns on for a call that is only ringing. Ringing, dialing and on-hold calls are now
  told apart.
- **Muted** only counts mic gain 0 while voice audio is up. Media audio (A2DP) has no microphone and always reported
  gain 0. During an audio-only call that moved to media audio, **Muted** is on.
- Call status is parsed at its real, variable length, so caller names and numbers no longer throw off the
  per-host entries.
- New entities: **Ringing**, **Call status** (text), **Audio** (codec), **Battery**, **Charging**, **Caller**.
- Buttons: a `teams` event type. Release reports are ignored, so a press fires once.
- **Call state** now uses the full range: 0 idle, 1 active, 2 ringing, 3 dialing, 4 active and ringing, 5 on hold.
- When the speaker drops the data link (it closes an idle link now and then and takes it back within seconds), the
  ESP32 retries after 2 seconds instead of 20, and the call, mute and audio entities keep their state for up to a
  minute meanwhile. Before, a drop mid-call showed the call as ended.
- New `log_all_settings` option: logs every setting the speaker lists, for working out other Poly models.

## v0.1.0 (2026-12-15)

First release.

- Connects an original ESP32 to a Poly Sync 20's BladeRunner data channel over Bluetooth Classic, alongside the
  speaker's BT600 or phone link.
- Entities: in call, muted, call audio, link, volume, call state, speaker model, speaker firmware, and a button event
  (mute, volume up/down, call, rocket).
- Looks up the data channel over SDP before each connect, since the speaker assigns it at boot.
- Reads the current state on connect, so a restart mid-call reports the call straight away.
- Builds with ESPHome 2025.12 and 2026.11.

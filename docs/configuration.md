# Configuration

```yaml
external_components:
  - source: github://JameZUK/PolyEspHome@v0.2.0
    refresh: 0s
    components: [poly_bladerunner]

poly_bladerunner:
  mac_address: AA:BB:CC:DD:EE:FF
  in_call:
    name: "In call"
```

The component needs an **original ESP32** and the **ESP-IDF** framework. It has been built with ESPHome 2025.12.4
and 2026.11.3.

## Options

| Option | Default | Meaning |
|---|---|---|
| `mac_address` | required | The speaker's Bluetooth address |
| `channel` | looked up | Fixed RFCOMM channel. Leave it out: the speaker assigns the channel at boot, and the component looks it up over SDP before each connect |
| `device_name` | `ESPHome Poly Monitor` | The ESP32's Bluetooth name, as the speaker sees it |
| `reconnect_interval` | `20s` | Wait between connect attempts. After three failures in a row the wait grows, up to 5 minutes |
| `poll_interval` | `5min` | How often call, audio and battery settings are read again, besides the events |
| `audio_only_call_after` | `10s` | Count the call audio as a call once it has been up this long, even if the softphone never signals a call. Covers softphones without Poly call control; shorter blips (an app checking the microphone) don't count. `0s` turns it off |
| `standby_disconnect` | not set | The speaker's "Disconnect Bluetooth when device enters standby mode" setting. With it on (the factory default), the speaker goes to standby after an hour without audio or a new connection, closes the ESP32's link and announces the disconnect. `false` turns it off on every connect; `true` turns it back on. Leave it out to leave the speaker's setting alone. See [troubleshooting](troubleshooting.md) |
| `log_all_settings` | `false` | Diagnostic: on each connect, read every setting the speaker lists and log the replies at DEBUG. Useful for other Poly models; see [protocol.md](protocol.md) |

## Entities

Each one is optional. Leave out what you don't need.

| Key | Type | State |
|---|---|---|
| `in_call` | binary sensor | ON while any host connected to the speaker has a call active, dialing or on hold, or while voice audio has been up for `audio_only_call_after`. A ringing call alone doesn't count |
| `ringing` | binary sensor | ON while a call rings on any host |
| `muted` | binary sensor | ON while the microphone is muted, from the speaker's button or from the softphone. Also ON when a softphone without call control mutes by closing the microphone mid-call |
| `call_audio` | binary sensor | ON while the speaker's voice audio link is up |
| `audio` | text sensor | The codec on the audio path: `None`, `mSBC` (wideband call audio), `CVSD` (narrowband), `A2DP` (media), and others |
| `call_status` | text sensor | `Idle`, `Active`, `Ringing`, `Dialing`, `Active and ringing` or `On hold`, for the busiest host |
| `caller` | text sensor | The caller's name or number, when the host sends one (a BT600 doesn't). Publishes it to Home Assistant |
| `battery_level` | sensor | Speaker battery, % |
| `charging` | binary sensor | ON while the speaker's battery charges |
| `connected` | binary sensor (diagnostic) | ON while the ESP32's data link to the speaker is open |
| `volume` | sensor | Speaker volume, 0–15 |
| `call_state` | sensor (diagnostic) | The busiest host's call state as a number: 0 idle, 1 active, 2 ringing, 3 dialing, 4 active and ringing, 5 on hold. Stays 0 for audio-only calls |
| `buttons` | event | Fires on each press: `mute`, `volume_up`, `volume_down`, `call`, `rocket`, `teams`, or `other` |
| `firmware_version` | text sensor (diagnostic) | Speaker firmware, as hex |
| `product_name` | text sensor (diagnostic) | Speaker model name |

When the data link drops, `connected` goes OFF at once and the ESP32 retries after 2 seconds. The other entities
keep their last state for up to a minute meanwhile, so a brief drop doesn't look like a call ending. If it hasn't
reconnected by then, `in_call`, `ringing`, `muted` and `call_audio` go OFF, `volume` becomes unknown, and
`call_status` and `audio` read `Unknown`. Check `connected`
to tell "not in a call" from "not connected".

## Wi-Fi

Wi-Fi and Bluetooth share the ESP32's radio. Keep `power_save_mode: LIGHT` (the default) on the `wifi:` block.
ESP-IDF requires modem sleep while both are on.

## Automations

Examples for Home Assistant:

- **On-air light:** turn a light red while `binary_sensor.<name>_in_call` is on.
- **"You're muted" reminder:** use `binary_sensor.<name>_muted` with `in_call`.
- **Incoming call:** trigger on `binary_sensor.<name>_ringing` turning on (for hosts that report ringing).
- **Button presses:** trigger on `event.<name>_button`. The `event_type` attribute says which button was pressed.

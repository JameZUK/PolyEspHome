# Configuration

```yaml
external_components:
  - source: github://JameZUK/PolyEspHome@v0.1.0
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

## Entities

Each one is optional. Leave out what you don't need.

| Key | Type | State |
|---|---|---|
| `in_call` | binary sensor | ON while any host connected to the speaker has a call up |
| `muted` | binary sensor | ON while the microphone is muted, from the speaker's button or from the softphone |
| `call_audio` | binary sensor | ON while the speaker's call audio link is up |
| `connected` | binary sensor (diagnostic) | ON while the ESP32's data link to the speaker is open |
| `volume` | sensor | Speaker volume, 0–15 |
| `call_state` | sensor (diagnostic) | Highest per-link call state: 0 idle, 1 in a call |
| `buttons` | event | Fires on each press: `mute`, `volume_up`, `volume_down`, `call`, `rocket`, or `other` |
| `firmware_version` | text sensor (diagnostic) | Speaker firmware, as hex |
| `product_name` | text sensor (diagnostic) | Speaker model name |

When the data link drops, `in_call`, `muted` and `call_audio` go OFF and `volume` becomes unknown. Check `connected`
to tell "not in a call" from "not connected".

## Wi-Fi

Wi-Fi and Bluetooth share the ESP32's radio. Keep `power_save_mode: LIGHT` (the default) on the `wifi:` block.
ESP-IDF requires modem sleep while both are on.

## Automations

Examples for Home Assistant:

- **On-air light:** turn a light red while `binary_sensor.<name>_in_call` is on.
- **"You're muted" reminder:** use `binary_sensor.<name>_muted` with `in_call`.
- **Button presses:** trigger on `event.<name>_button`. The `event_type` attribute says which button was pressed.

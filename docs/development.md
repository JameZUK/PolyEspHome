# Development

## Layout

| Path | What it is |
|------|------------|
| `components/poly_bladerunner/` | The component: `__init__.py` (YAML schema, codegen, sdkconfig), `poly_bladerunner.cpp/.h` (Bluetooth stack, SDP lookup, BladeRunner client) |
| `example_config.yaml` | A full device config |
| `tests/build-test.yaml` | The example with the component from this checkout; CI compiles it |
| `tools/br_session.py` | Linux bench client: opens a BladeRunner session from a BlueZ adapter and logs every packet |
| `docs/` | One file per topic, indexed in [docs/README.md](README.md) |

## Build

```sh
cd tests
printf 'wifi_ssid: "x"\nwifi_password: "xxxxxxxx"\napi_encryption_key: "%s"\n' \
  "$(python3 -c 'import base64,os;print(base64.b64encode(os.urandom(32)).decode())')" > secrets.yaml
esphome compile build-test.yaml
```

CI compiles it with ESPHome 2025.12.4 and 2026.11.3. The component handles both:

- **2026** leaves the IDF `bt` component out unless something asks for it, so `__init__.py` calls
  `request_bluetooth()` and, with Wi-Fi, `request_software_coexistence()` when they exist.
- `cv.only_with_esp_idf` is gone in 2026; use `cv.only_with_framework("esp-idf")`.
- `format_hex()` and `format_hex_pretty()` are gone in 2026; the component has its own `hex_str()`.

## Threading

Bluedroid calls back from its own task. The callbacks only copy what they need into a `LinkEvent` and queue it under
a mutex; `loop()` drains the queue and does all the work.

## Bench client

On Linux with a spare Bluetooth adapter (BlueZ), bond with the speaker once (in pairing mode), then:

```sh
python3 tools/br_session.py --local <adapter address> --addr <speaker address> --channel <N> --secs 60 --log s.jsonl
```

Get `<N>` from the speaker's "PltHeadsetDataService" SDP record. Add `--send HEX` to send extra packets, for example
`--send 1006000000020e22` to read the call state. Remove the bond afterwards: otherwise the speaker may reconnect
to that computer as an audio device after it restarts.

## Adding an ID

1. Capture it with the bench client or the ESP32's DEBUG log (every event and setting is logged as hex).
2. Add it to [protocol.md](protocol.md) with its evidence label.
3. Decode it in `PolyBladeRunner::handle_value_()` and, if it gets an entity, add the key to `__init__.py`,
   `example_config.yaml`, `tests/build-test.yaml` and [configuration.md](configuration.md).

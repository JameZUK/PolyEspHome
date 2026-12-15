# Troubleshooting

| Symptom (in the ESP32 log) | Cause | Fix |
|---|---|---|
| `SDP lookup failed (status 1)`, and `hcif conn complete … st 0x4` (page timeout) | The speaker is off or out of range, or it already has two hosts connected and won't take a third link | Move the ESP32 closer. Disconnect a host the speaker doesn't need (another PC, a phone) |
| `Connection closed (status 0)` straight after `Connecting to …`, with `Closed (res: 19)` | The speaker refused the data channel: wrong channel, or no bond yet | Leave `channel:` out so it's looked up over SDP. Pair again (see [install](install.md#2-pair-it-once)) |
| `Authentication failed` | The speaker lost or refused the bond | Put the speaker in pairing mode while the ESP32 connects |
| Connects, then **In call** never turns on | The softphone isn't using the speaker for audio, or the call is on another device | Pick the speaker (or its BT600) as the call device in Teams or Zoom |
| The speaker plays audio from an unexpected PC | Another computer paired with it reconnects as an audio device after the speaker restarts | Remove the speaker from that computer's Bluetooth devices |
| `controller init failed` or `bluedroid init failed` | Not an original ESP32, or another Bluetooth component is in the config | Use an original ESP32; remove `esp32_ble`, `esp32_ble_tracker` and `bluetooth_proxy` from this device |

## Known limitations

- Only an original ESP32 has Bluetooth Classic.
- The ESP32 takes one of the speaker's connection slots. The speaker seems to allow two links: with the BT600 and the
  ESP32 connected, a phone may not be able to connect at the same time.
- Only the Poly Sync 20 has been tested. Other Poly and Plantronics devices with a "PltHeadsetDataService" record
  may work.
- Call states other than idle and in-call (ringing, on hold) haven't been seen yet; they show as **Call state**
  values above 1 and turn **In call** on.

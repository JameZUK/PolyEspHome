"""Poly/Plantronics BladeRunner client over Bluetooth Classic RFCOMM (original ESP32 only).

Looks up a Poly speakerphone or headset's PltHeadsetDataService over SDP, connects to it over RFCOMM, negotiates
BladeRunner protocol version 1, and publishes call, mute, volume and button state. See docs/protocol.md.
"""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, event, sensor, text_sensor
from esphome.components.esp32 import add_idf_sdkconfig_option, only_on_variant

try:  # ESPHome 2026+ leaves the IDF bt component out unless a component asks for it
    from esphome.components.esp32 import request_bluetooth, request_software_coexistence
except ImportError:  # ESPHome 2025.x builds every IDF component
    request_bluetooth = request_software_coexistence = None
from esphome.core import CORE
from esphome.components.esp32.const import VARIANT_ESP32
from esphome.const import (
    CONF_ID,
    CONF_MAC_ADDRESS,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_BATTERY_CHARGING,
    DEVICE_CLASS_CONNECTIVITY,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_PERCENT,
)

CODEOWNERS = []
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["binary_sensor", "event", "sensor", "text_sensor"]

CONF_CHANNEL = "channel"
CONF_RECONNECT_INTERVAL = "reconnect_interval"
CONF_POLL_INTERVAL = "poll_interval"
CONF_AUDIO_ONLY_CALL_AFTER = "audio_only_call_after"
CONF_LOG_ALL_SETTINGS = "log_all_settings"
CONF_STANDBY_DISCONNECT = "standby_disconnect"
CONF_DEVICE_NAME = "device_name"
CONF_CONNECTED = "connected"
CONF_IN_CALL = "in_call"
CONF_MUTED = "muted"
CONF_CALL_AUDIO = "call_audio"
CONF_VOLUME = "volume"
CONF_CALL_STATE = "call_state"
CONF_CALL_STATUS = "call_status"
CONF_RINGING = "ringing"
CONF_CALLER = "caller"
CONF_AUDIO = "audio"
CONF_BATTERY_LEVEL = "battery_level"
CONF_CHARGING = "charging"
CONF_BUTTONS = "buttons"
CONF_FIRMWARE = "firmware_version"
CONF_PRODUCT = "product_name"

# Event types for the buttons entity, in the order of BUTTON_* in poly_bladerunner.cpp.
BUTTON_EVENT_TYPES = ["mute", "volume_up", "volume_down", "call", "rocket", "teams", "other"]

poly_ns = cg.esphome_ns.namespace("poly_bladerunner")
PolyBladeRunner = poly_ns.class_("PolyBladeRunner", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PolyBladeRunner),
            cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
            cv.Optional(CONF_CHANNEL): cv.int_range(min=1, max=30),  # default: look it up over SDP
            cv.Optional(CONF_DEVICE_NAME, default="ESPHome Poly Monitor"): cv.string,
            cv.Optional(CONF_RECONNECT_INTERVAL, default="20s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_POLL_INTERVAL, default="5min"): cv.positive_time_period_milliseconds,
            # Softphones without Poly call control only open the call audio; count it as a
            # call once it has been up this long. Short blips (an app checking the microphone) stay out. 0s = off.
            cv.Optional(CONF_AUDIO_ONLY_CALL_AFTER, default="10s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_LOG_ALL_SETTINGS, default=False): cv.boolean,
            # The speaker's "Disconnect Bluetooth when device enters standby mode" setting (0x0424). Left as it
            # is unless set; false stops the speaker dropping this link after an hour without audio.
            cv.Optional(CONF_STANDBY_DISCONNECT): cv.boolean,
            cv.Optional(CONF_CONNECTED): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_CONNECTIVITY, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_IN_CALL): binary_sensor.binary_sensor_schema(icon="mdi:phone-in-talk"),
            cv.Optional(CONF_MUTED): binary_sensor.binary_sensor_schema(icon="mdi:microphone-off"),
            cv.Optional(CONF_CALL_AUDIO): binary_sensor.binary_sensor_schema(icon="mdi:headset"),
            cv.Optional(CONF_VOLUME): sensor.sensor_schema(
                icon="mdi:volume-high", accuracy_decimals=0, state_class=STATE_CLASS_MEASUREMENT
            ),
            cv.Optional(CONF_CALL_STATE): sensor.sensor_schema(
                icon="mdi:phone", accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_CALL_STATUS): text_sensor.text_sensor_schema(icon="mdi:phone"),
            cv.Optional(CONF_RINGING): binary_sensor.binary_sensor_schema(icon="mdi:phone-ring"),
            cv.Optional(CONF_CALLER): text_sensor.text_sensor_schema(icon="mdi:card-account-phone"),
            cv.Optional(CONF_AUDIO): text_sensor.text_sensor_schema(icon="mdi:waveform"),
            cv.Optional(CONF_BATTERY_LEVEL): sensor.sensor_schema(
                unit_of_measurement=UNIT_PERCENT,
                device_class=DEVICE_CLASS_BATTERY,
                state_class=STATE_CLASS_MEASUREMENT,
                accuracy_decimals=0,
            ),
            cv.Optional(CONF_CHARGING): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_BATTERY_CHARGING
            ),
            cv.Optional(CONF_BUTTONS): event.event_schema(icon="mdi:gesture-tap-button", device_class="button"),
            cv.Optional(CONF_FIRMWARE): text_sensor.text_sensor_schema(
                icon="mdi:chip", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_PRODUCT): text_sensor.text_sensor_schema(
                icon="mdi:speaker", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_with_framework("esp-idf"),  # only_with_esp_idf was removed in ESPHome 2026
    only_on_variant(supported=[VARIANT_ESP32]),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_address(config[CONF_MAC_ADDRESS].as_hex))
    if CONF_CHANNEL in config:
        cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(var.set_device_name(config[CONF_DEVICE_NAME]))
    cg.add(var.set_reconnect_interval(config[CONF_RECONNECT_INTERVAL]))
    cg.add(var.set_poll_interval(config[CONF_POLL_INTERVAL]))
    cg.add(var.set_audio_only_call_after(config[CONF_AUDIO_ONLY_CALL_AFTER]))
    cg.add(var.set_log_all_settings(config[CONF_LOG_ALL_SETTINGS]))
    if CONF_STANDBY_DISCONNECT in config:
        cg.add(var.set_standby_disconnect(config[CONF_STANDBY_DISCONNECT]))

    for key, setter in (
        (CONF_CONNECTED, "set_connected_sensor"),
        (CONF_IN_CALL, "set_in_call_sensor"),
        (CONF_MUTED, "set_muted_sensor"),
        (CONF_CALL_AUDIO, "set_call_audio_sensor"),
        (CONF_RINGING, "set_ringing_sensor"),
        (CONF_CHARGING, "set_charging_sensor"),
    ):
        if key in config:
            s = await binary_sensor.new_binary_sensor(config[key])
            cg.add(getattr(var, setter)(s))
    for key, setter in (
        (CONF_VOLUME, "set_volume_sensor"),
        (CONF_CALL_STATE, "set_call_state_sensor"),
        (CONF_BATTERY_LEVEL, "set_battery_sensor"),
    ):
        if key in config:
            s = await sensor.new_sensor(config[key])
            cg.add(getattr(var, setter)(s))
    for key, setter in (
        (CONF_FIRMWARE, "set_firmware_sensor"),
        (CONF_PRODUCT, "set_product_sensor"),
        (CONF_CALL_STATUS, "set_call_status_sensor"),
        (CONF_CALLER, "set_caller_sensor"),
        (CONF_AUDIO, "set_audio_sensor"),
    ):
        if key in config:
            s = await text_sensor.new_text_sensor(config[key])
            cg.add(getattr(var, setter)(s))

    if CONF_BUTTONS in config:
        e = await event.new_event(config[CONF_BUTTONS], event_types=BUTTON_EVENT_TYPES)
        cg.add(var.set_buttons_event(e))

    if request_bluetooth is not None:
        request_bluetooth()
        if "wifi" in CORE.config:
            request_software_coexistence()

    # Bluedroid with Classic BT + SPP; BLE off (the controller runs BR/EDR only, which frees RAM for Wi-Fi).
    add_idf_sdkconfig_option("CONFIG_BT_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_BLUEDROID_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_CLASSIC_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_SPP_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BT_SDP_COMMON_ENABLED", True)  # esp_sdp_search_record: find the data channel
    add_idf_sdkconfig_option("CONFIG_BT_SSP_ENABLED", True)
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY", True)
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BTDM", False)
    add_idf_sdkconfig_option("CONFIG_BTDM_CTRL_MODE_BLE_ONLY", False)
    add_idf_sdkconfig_option("CONFIG_BT_BLE_ENABLED", False)

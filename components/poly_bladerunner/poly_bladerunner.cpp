#include "poly_bladerunner.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_bt.h>
#include <esp_bt_main.h>
#include <esp_gap_bt_api.h>
#include <esp_sdp_api.h>
#include <esp_spp_api.h>

#include <cmath>
#include <cstring>

namespace esphome {
namespace poly_bladerunner {

static const char *const TAG = "poly_bladerunner";

// BladeRunner message types (low nibble of byte 5).
static const uint8_t MT_HOST_NEGOTIATE = 0x1;
static const uint8_t MT_GET_SETTING = 0x2;
static const uint8_t MT_SETTING_SUCCESS = 0x3;
static const uint8_t MT_SETTING_EXCEPTION = 0x4;
static const uint8_t MT_COMMAND = 0x5;
static const uint8_t MT_COMMAND_SUCCESS = 0x6;
static const uint8_t MT_COMMAND_EXCEPTION = 0x7;
static const uint8_t MT_DEVICE_PROTOCOL = 0x8;
static const uint8_t MT_METADATA = 0x9;
static const uint8_t MT_EVENT = 0xA;
static const uint8_t MT_PROTOCOL_REJECTION = 0xC;

// Deckard IDs used here; the full list is in docs/protocol.md.
static const uint16_t ID_PRODUCT_NAME = 0x0A00;  // u16 character count, UTF-16BE
static const uint16_t ID_FIRMWARE = 0x0A04;
static const uint16_t ID_BATTERY = 0x0A1A;       // Battery Info (read); 0x0A1C is the same payload as an event
static const uint16_t ID_BATTERY_EVENT = 0x0A1C;
static const uint16_t ID_PORT_CONNECTED = 0x0C00;     // event: [port]
static const uint16_t ID_PORT_DISCONNECTED = 0x0C02;  // event: [port]
// Setting, command and event: [bool]. "Disconnect Bluetooth when device enters standby mode" (Poly Lens). The
// speaker goes to standby after an hour without audio or a new connection and then closes this link.
static const uint16_t ID_STANDBY_DISCONNECT = 0x0424;
static const uint16_t ID_AUDIO_STATUS = 0x0E1E;  // [codec][port][speaker gain][mic gain]
static const uint16_t ID_CALL_STATUS = 0x0E22;   // u16 count, per host link: [id][state][u16 len+number][u16 len+name]
static const uint16_t ID_BUTTON = 0x0E2B;        // [action][u16 count][u16 button id]...

// 0x0E1E codec (Poly Lens "Audio Status"). Voice codecs carry a call's audio with the microphone open; media codecs
// are one-way audio (music, or a softphone that has closed the microphone).
static const uint8_t AUDIO_NONE = 0;
static const uint8_t AUDIO_VOICE = 1;
static const uint8_t AUDIO_MEDIA = 2;
static const char *const CODEC_NAMES[] = {
    "None",        "CVSD",       "G.726",        "G.722",       "mSBC",        "A2DP",        "Stereo SBC",
    "aptX",        "aptX LL",    "USB voice",    "USB media",   "CELT",        "WBS",         "BV32",
    "BV16",        "WBMC",       "CELT duplex",  "LC3",         "LC3 LL",      "LC3",         "LC3 stereo",
    "aptX Adaptive", "aptX HD",  "AAC"};
static uint8_t codec_kind(uint8_t codec) {
  switch (codec) {
    case 0:
      return AUDIO_NONE;
    case 5: case 6: case 7: case 8: case 10: case 21: case 22: case 23:
      return AUDIO_MEDIA;
    default:
      return codec < sizeof(CODEC_NAMES) / sizeof(CODEC_NAMES[0]) ? AUDIO_VOICE : AUDIO_NONE;
  }
}
// After voice audio goes away, an audio-only call survives this long without audio, and moves on to media audio
// (app mute) only if that starts within this time.
static const uint32_t AUDIO_ONLY_GRACE_MS = 5000;
// When an open link drops: first retry after this long, and keep the entities' states this long.
static const uint32_t LINK_DROP_RETRY_MS = 2000;
static const uint32_t LINK_DROP_HOLD_MS = 60000;

// 0x0E22 per-link call state (Poly Lens "Headset Call Status").
static const uint8_t CALL_IDLE = 0;
static const uint8_t CALL_ACTIVE = 1;
static const uint8_t CALL_RINGING = 2;
static const uint8_t CALL_DIALING = 3;
static const uint8_t CALL_ACTIVE_RINGING = 4;
static const uint8_t CALL_ON_HOLD = 5;
static const char *const CALL_STATE_NAMES[] = {"Idle", "Active", "Ringing", "Dialing", "Active and ringing",
                                               "On hold"};
// Which link's state the speaker as a whole shows: higher wins.
static int call_state_rank(uint8_t s) {
  switch (s) {
    case CALL_ACTIVE_RINGING: return 6;
    case CALL_ACTIVE: return 5;
    case CALL_ON_HOLD: return 4;
    case CALL_DIALING: return 3;
    case CALL_RINGING: return 2;
    case CALL_IDLE: return 0;
    default: return 1;  // unknown, but not idle
  }
}

// 0x0E2B button action (Poly Lens "Button Action"); the Sync 20 sends Press (7) for mute and volume, SKP (0) for the
// call button.
static const char *const BUTTON_ACTION_NAMES[] = {"short", "medium", "long", "very long", "double", "very very long",
                                                  "super long", "press", "release", "slide up", "slide down",
                                                  "slide short", "triple", "slide left", "slide right"};
static const uint8_t BUTTON_ACTION_RELEASE = 8;

// "PltHeadsetDataService": the BladeRunner data channel. Its RFCOMM channel is assigned when the speaker boots
// (seen as 14 and as 15 on the same unit), so it is looked up over SDP before each connect.
static const uint8_t PLT_DATA_SERVICE_UUID[16] = {0x82, 0x97, 0x23, 0x87, 0x29, 0x4e, 0x4d, 0x62,
                                                  0x97, 0xb5, 0x26, 0x68, 0xaa, 0x35, 0xf6, 0x18};
static const char *const PLT_DATA_SERVICE_NAME = "PltHeadsetDataService";

static PolyBladeRunner *g_instance = nullptr;

// Hex dump helper: ESPHome 2026 replaced format_hex()/format_hex_pretty() with buffer-based variants,
// so keep our own to build on both. sep = 0 gives "0a0b00", sep = '.' gives "0A.0B.00 (n)".
static std::string hex_str(const uint8_t *d, size_t n, char sep) {
  static const char *const LOWER = "0123456789abcdef";
  static const char *const UPPER = "0123456789ABCDEF";
  const char *digits = sep ? UPPER : LOWER;
  std::string out;
  out.reserve(n * 3 + 8);
  for (size_t i = 0; i < n; i++) {
    if (sep && i)
      out.push_back(sep);
    out.push_back(digits[d[i] >> 4]);
    out.push_back(digits[d[i] & 0x0F]);
  }
  if (sep && n > 4)
    out += " (" + std::to_string(n) + ")";
  return out;
}

static void gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  if (g_instance == nullptr)
    return;
  switch (event) {
    case ESP_BT_GAP_AUTH_CMPL_EVT: {
      LinkEvent ev{param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS ? LinkEvent::AUTH_OK : LinkEvent::AUTH_FAILED};
      ev.status = param->auth_cmpl.stat;
      g_instance->push_event(std::move(ev));
      break;
    }
    case ESP_BT_GAP_PIN_REQ_EVT: {  // legacy pairing fallback
      esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
      esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin);
      break;
    }
    case ESP_BT_GAP_CFM_REQ_EVT:  // SSP numeric comparison: accept (Just Works)
      esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
      break;
    default:
      break;
  }
}

static void sdp_cb(esp_sdp_cb_event_t event, esp_sdp_cb_param_t *param) {
  if (g_instance == nullptr)
    return;
  if (event == ESP_SDP_INIT_EVT) {
    LinkEvent ev{LinkEvent::SDP_READY};
    ev.status = param->init.status;
    g_instance->push_event(std::move(ev));
    return;
  }
  if (event != ESP_SDP_SEARCH_COMP_EVT)
    return;
  // Pick the data service: by name if the record carries one, else any RFCOMM record from a search by its UUID.
  const bool by_uuid = param->search.sdp_uuid.len == ESP_UUID_LEN_128;
  int by_name = 0, any = 0;
  for (int i = 0; i < param->search.record_count; i++) {
    const esp_bluetooth_sdp_hdr_overlay_t &hdr = param->search.records[i].hdr;
    if (hdr.rfcomm_channel_number <= 0 || hdr.rfcomm_channel_number > 30)
      continue;
    const size_t name_len = strlen(PLT_DATA_SERVICE_NAME);
    if (hdr.service_name != nullptr && hdr.service_name_length >= name_len &&
        strncmp(hdr.service_name, PLT_DATA_SERVICE_NAME, name_len) == 0)
      by_name = hdr.rfcomm_channel_number;
    else if (by_uuid && any == 0)
      any = hdr.rfcomm_channel_number;
  }
  LinkEvent ev{LinkEvent::SDP_DONE};
  ev.status = param->search.status;
  ev.handle = by_name ? by_name : any;
  g_instance->push_event(std::move(ev));
}

static void spp_cb(esp_spp_cb_event_t event, esp_spp_cb_param_t *param) {
  if (g_instance == nullptr)
    return;
  switch (event) {
    case ESP_SPP_INIT_EVT: {
      LinkEvent ev{LinkEvent::INIT_DONE};
      ev.status = param->init.status;
      g_instance->push_event(std::move(ev));
      break;
    }
    case ESP_SPP_CL_INIT_EVT:
      if (param->cl_init.status != ESP_SPP_SUCCESS) {
        LinkEvent ev{LinkEvent::OPEN_FAILED};
        ev.status = param->cl_init.status;
        g_instance->push_event(std::move(ev));
      }
      break;
    case ESP_SPP_OPEN_EVT: {
      LinkEvent ev{param->open.status == ESP_SPP_SUCCESS ? LinkEvent::OPENED : LinkEvent::OPEN_FAILED};
      ev.status = param->open.status;
      ev.handle = param->open.handle;
      g_instance->push_event(std::move(ev));
      break;
    }
    case ESP_SPP_CLOSE_EVT: {
      LinkEvent ev{LinkEvent::CLOSED};
      ev.status = param->close.status;
      ev.handle = param->close.handle;
      g_instance->push_event(std::move(ev));
      break;
    }
    case ESP_SPP_DATA_IND_EVT: {
      LinkEvent ev{LinkEvent::DATA};
      ev.data.assign(param->data_ind.data, param->data_ind.data + param->data_ind.len);
      g_instance->push_event(std::move(ev));
      break;
    }
    default:
      break;
  }
}

void PolyBladeRunner::set_address(uint64_t mac) {
  for (int i = 0; i < 6; i++)
    this->peer_[i] = (mac >> (8 * (5 - i))) & 0xFF;
}

void PolyBladeRunner::push_event(LinkEvent &&ev) {
  std::lock_guard<std::mutex> guard(this->lock_);
  this->events_.push_back(std::move(ev));
}

void PolyBladeRunner::setup() {
  g_instance = this;
  esp_err_t err;

  esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
  esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  if ((err = esp_bt_controller_init(&bt_cfg)) != ESP_OK) {
    ESP_LOGE(TAG, "controller init failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  if ((err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT)) != ESP_OK) {
    ESP_LOGE(TAG, "controller enable failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  esp_bluedroid_config_t bd_cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
  bd_cfg.ssp_en = true;
  if ((err = esp_bluedroid_init_with_cfg(&bd_cfg)) != ESP_OK || (err = esp_bluedroid_enable()) != ESP_OK) {
    ESP_LOGE(TAG, "bluedroid init failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  esp_bt_gap_register_callback(gap_cb);
  esp_sdp_register_callback(sdp_cb);
  if ((err = esp_sdp_init()) != ESP_OK)
    ESP_LOGW(TAG, "SDP init failed (%s): only a fixed channel will work", esp_err_to_name(err));
  esp_spp_register_callback(spp_cb);
  esp_spp_cfg_t spp_cfg = {};
  spp_cfg.mode = ESP_SPP_MODE_CB;
  spp_cfg.enable_l2cap_ertm = true;
  spp_cfg.tx_buffer_size = 0;
  if ((err = esp_spp_enhanced_init(&spp_cfg)) != ESP_OK) {
    ESP_LOGE(TAG, "spp init failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  // The rest happens on ESP_SPP_INIT_EVT.
}

void PolyBladeRunner::dump_config() {
  ESP_LOGCONFIG(TAG, "Poly BladeRunner:");
  ESP_LOGCONFIG(TAG, "  Peer: %02X:%02X:%02X:%02X:%02X:%02X", this->peer_[0], this->peer_[1], this->peer_[2],
                this->peer_[3], this->peer_[4], this->peer_[5]);
  if (this->fixed_channel_ != 0)
    ESP_LOGCONFIG(TAG, "  RFCOMM channel: %u (fixed)", this->fixed_channel_);
  else
    ESP_LOGCONFIG(TAG, "  RFCOMM channel: looked up over SDP (last %u)", this->channel_);
  ESP_LOGCONFIG(TAG, "  Reconnect every %u ms, poll every %u ms", (unsigned) this->reconnect_interval_,
                (unsigned) this->poll_interval_);
  if (this->audio_only_call_after_ > 0)
    ESP_LOGCONFIG(TAG, "  Call audio counts as a call after %u ms", (unsigned) this->audio_only_call_after_);
  else
    ESP_LOGCONFIG(TAG, "  Only the speaker's call state counts as a call");
}

void PolyBladeRunner::start_connect_() {
  this->connecting_ = true;
  this->connect_started_ms_ = millis();
  if (this->fixed_channel_ != 0) {
    this->channel_ = this->fixed_channel_;
    this->connect_();
  } else if (this->sdp_ready_) {
    this->search_channel_(false);
  } else if (this->channel_ != 0) {
    this->connect_();  // SDP unavailable: reuse the last channel
  } else {
    ESP_LOGW(TAG, "SDP not ready and no channel known yet");
    this->connecting_ = false;
    this->next_connect_ms_ = millis() + this->reconnect_interval_;
  }
}

void PolyBladeRunner::search_channel_(bool all_records) {
  this->sdp_all_records_ = all_records;
  esp_bt_uuid_t uuid{};
  if (all_records) {
    uuid.len = ESP_UUID_LEN_16;
    uuid.uuid.uuid16 = 0x0100;  // L2CAP: matches every record
  } else {
    uuid.len = ESP_UUID_LEN_128;
    memcpy(uuid.uuid.uuid128, PLT_DATA_SERVICE_UUID, sizeof(PLT_DATA_SERVICE_UUID));
  }
  ESP_LOGD(TAG, "Looking up the data channel over SDP (%s)", all_records ? "all records" : "service UUID");
  esp_err_t err = esp_sdp_search_record(this->peer_, uuid);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "SDP search failed to start: %s", esp_err_to_name(err));
    LinkEvent ev{LinkEvent::SDP_DONE};
    ev.status = -1;
    this->push_event(std::move(ev));
  }
}

void PolyBladeRunner::connect_() {
  ESP_LOGI(TAG, "Connecting to %02X:%02X:%02X:%02X:%02X:%02X channel %u", this->peer_[0], this->peer_[1],
           this->peer_[2], this->peer_[3], this->peer_[4], this->peer_[5], this->channel_);
  this->connecting_ = true;
  esp_err_t err = esp_spp_connect(ESP_SPP_SEC_AUTHENTICATE, ESP_SPP_ROLE_MASTER, this->channel_, this->peer_);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_spp_connect failed: %s", esp_err_to_name(err));
    this->connecting_ = false;
    this->next_connect_ms_ = millis() + this->reconnect_interval_;
  }
}

void PolyBladeRunner::loop() {
  const uint32_t t = millis();
  if (this->audio_kind_ == AUDIO_VOICE && !this->audio_only_call_ && !this->speaker_in_call_ &&
      this->audio_only_call_after_ > 0 && t - this->voice_since_ms_ >= this->audio_only_call_after_) {
    this->audio_only_call_ = true;
    ESP_LOGI(TAG, "Voice audio up for %u s without a call from the host: counting it as a call",
             (unsigned) (this->audio_only_call_after_ / 1000));
    this->update_in_call_();
  }
  if (this->audio_only_call_ && this->audio_kind_ == AUDIO_NONE && t - this->audio_kind_since_ms_ > AUDIO_ONLY_GRACE_MS) {
    ESP_LOGI(TAG, "Audio-only call ended (no audio for %u s)", (unsigned) (AUDIO_ONLY_GRACE_MS / 1000));
    this->audio_only_call_ = false;
    this->media_hold_ = false;
    this->update_in_call_();
    this->update_muted_();
  }

  std::deque<LinkEvent> evs;
  {
    std::lock_guard<std::mutex> guard(this->lock_);
    evs.swap(this->events_);
  }
  for (auto &ev : evs) {
    switch (ev.kind) {
      case LinkEvent::INIT_DONE:
        if (ev.status != ESP_SPP_SUCCESS) {
          ESP_LOGE(TAG, "SPP init status %d", ev.status);
          this->mark_failed();
          return;
        }
        {
          esp_bt_gap_set_device_name(this->device_name_.c_str());
          esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
          esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(iocap));
          esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
        }
        this->stack_ready_ = true;
        this->next_connect_ms_ = millis() + 2000;
        ESP_LOGI(TAG, "Bluetooth Classic stack ready");
        break;
      case LinkEvent::SDP_READY:
        this->sdp_ready_ = ev.status == ESP_SDP_SUCCESS;
        if (!this->sdp_ready_)
          ESP_LOGW(TAG, "SDP init status %d: only a fixed channel will work", ev.status);
        break;
      case LinkEvent::SDP_DONE:
        if (!this->connecting_ || this->open_)
          break;
        if (ev.handle != 0) {
          if (ev.handle != this->channel_)
            ESP_LOGI(TAG, "Data service is on RFCOMM channel %u", (unsigned) ev.handle);
          this->channel_ = ev.handle;
          this->connect_();
        } else if (!this->sdp_all_records_ && ev.status == ESP_SDP_SUCCESS) {
          this->search_channel_(true);  // the UUID search found nothing: try every record by name
        } else if (this->channel_ != 0) {
          ESP_LOGW(TAG, "SDP lookup failed (status %d), trying the last channel %u", ev.status, this->channel_);
          this->connect_();
        } else {
          ESP_LOGW(TAG, "SDP lookup failed (status %d); is the speaker on and in range?", ev.status);
          this->on_closed_();
        }
        break;
      case LinkEvent::AUTH_OK:
        ESP_LOGI(TAG, "Authenticated with the speaker (bond in NVS)");
        break;
      case LinkEvent::AUTH_FAILED:
        ESP_LOGW(TAG, "Authentication failed (status %d). If not bonded yet, put the speaker in pairing mode.",
                 ev.status);
        break;
      case LinkEvent::OPENED:
        this->on_opened_(ev.handle);
        break;
      case LinkEvent::OPEN_FAILED:
        ESP_LOGW(TAG, "Connection failed (status %d)", ev.status);
        this->on_closed_();
        break;
      case LinkEvent::CLOSED:
        ESP_LOGW(TAG, "Connection closed (status %d)", ev.status);
        this->on_closed_();
        break;
      case LinkEvent::DATA:
        this->on_data_(ev.data);
        break;
    }
  }

  const uint32_t now = millis();
  if (this->hold_states_ && !this->open_ && (int32_t) (now - this->hold_until_ms_) >= 0) {
    this->hold_states_ = false;
    ESP_LOGW(TAG, "Still not reconnected: clearing call, mute and audio states");
    this->publish_disconnected_();
  }
  if (!this->stack_ready_)
    return;
  if (this->connecting_ && now - this->connect_started_ms_ > 60000) {
    ESP_LOGW(TAG, "Connect attempt timed out");
    this->on_closed_();
  }
  if (!this->open_ && !this->connecting_ && (int32_t) (now - this->next_connect_ms_) >= 0)
    this->start_connect_();
  if (this->open_ && now - this->last_poll_ms_ > this->poll_interval_) {
    this->last_poll_ms_ = now;
    this->get_setting_(ID_AUDIO_STATUS);
    this->get_setting_(ID_CALL_STATUS);
    this->get_setting_(ID_BATTERY);
  }
  this->pump_gets_();
}

void PolyBladeRunner::on_opened_(uint32_t handle) {
  ESP_LOGI(TAG, "RFCOMM open (handle %u), negotiating BladeRunner", (unsigned) handle);
  this->connecting_ = false;
  this->open_ = true;
  this->handle_ = handle;
  this->failures_ = 0;
  this->hold_states_ = false;  // fresh values are read straight away
  this->standby_write_tried_ = false;
  this->rx_.clear();
  this->last_poll_ms_ = millis();
  if (this->connected_ != nullptr)
    this->connected_->publish_state(true);
  const uint8_t negotiate[] = {0x01, 0x02, 0x00};  // min version 1, max version 2, as Poly Lens sends it
  this->send_packet_(MT_HOST_NEGOTIATE, negotiate, sizeof(negotiate));
}

void PolyBladeRunner::on_closed_() {
  const bool was_open = this->open_;
  this->open_ = false;
  this->connecting_ = false;
  this->handle_ = 0;
  this->get_queue_.clear();
  this->get_outstanding_ = 0;
  this->failures_++;
  const uint32_t now = millis();
  uint32_t delay = this->reconnect_interval_;
  if (this->failures_ > 3)
    delay = std::min<uint32_t>(this->reconnect_interval_ * (this->failures_ - 2), 300000);
  if (was_open) {
    // The speaker sometimes closes an idle link and takes it back straight away: retry soon, and hold the states.
    delay = std::min<uint32_t>(delay, LINK_DROP_RETRY_MS);
    this->hold_states_ = true;
    this->hold_until_ms_ = now + LINK_DROP_HOLD_MS;
    if (this->connected_ != nullptr)
      this->connected_->publish_state(false);
    ESP_LOGI(TAG, "Link dropped: retrying in %u s, holding the last states for %u s", (unsigned) (delay / 1000),
             (unsigned) (LINK_DROP_HOLD_MS / 1000));
  } else if (this->failures_ == 1 && !this->hold_states_) {
    this->publish_disconnected_();
  }
  this->next_connect_ms_ = now + delay;
}

void PolyBladeRunner::update_in_call_() {
  if (this->in_call_ != nullptr)
    this->in_call_->publish_state(this->speaker_in_call_ || this->audio_only_call_);
}

void PolyBladeRunner::update_muted_() {
  // Mic gain 0 means muted only while a voice codec has the microphone open; media audio has no microphone path.
  // In an audio-only call that moved to media audio, the app has closed the microphone: muted.
  const bool muted = (this->audio_kind_ == AUDIO_VOICE && this->mic_gain_ == 0) ||
                     (this->audio_only_call_ && this->media_hold_ && this->audio_kind_ == AUDIO_MEDIA);
  if (this->muted_ != nullptr)
    this->muted_->publish_state(muted);
}

void PolyBladeRunner::publish_disconnected_() {
  this->speaker_in_call_ = false;
  this->audio_kind_ = AUDIO_NONE;
  this->mic_gain_ = 0x0F;
  this->audio_only_call_ = false;
  this->media_hold_ = false;
  if (this->connected_ != nullptr)
    this->connected_->publish_state(false);
  if (this->in_call_ != nullptr)
    this->in_call_->publish_state(false);
  if (this->muted_ != nullptr)
    this->muted_->publish_state(false);
  if (this->call_audio_ != nullptr)
    this->call_audio_->publish_state(false);
  if (this->volume_ != nullptr)
    this->volume_->publish_state(NAN);
  if (this->ringing_ != nullptr)
    this->ringing_->publish_state(false);
  if (this->call_status_ != nullptr)
    this->call_status_->publish_state("Unknown");
  if (this->audio_ != nullptr)
    this->audio_->publish_state("Unknown");
}

void PolyBladeRunner::send_packet_(uint8_t msg_type, const uint8_t *payload, size_t len) {
  if (!this->open_)
    return;
  const uint16_t body = 4 + len;
  std::vector<uint8_t> p;
  p.reserve(2 + body);
  p.push_back(0x10 | ((body >> 8) & 0x0F));  // protocol version 1
  p.push_back(body & 0xFF);
  p.push_back(0x00);  // Type1 address 0 (the device itself)
  p.push_back(0x00);
  p.push_back(0x00);
  p.push_back(msg_type & 0x0F);
  p.insert(p.end(), payload, payload + len);
  esp_err_t err = esp_spp_write(this->handle_, p.size(), p.data());
  if (err != ESP_OK)
    ESP_LOGW(TAG, "write failed: %s", esp_err_to_name(err));
}

void PolyBladeRunner::get_setting_(uint16_t id) {
  for (uint16_t q : this->get_queue_)
    if (q == id)
      return;
  this->get_queue_.push_back(id);
}

void PolyBladeRunner::pump_gets_() {
  const uint32_t now = millis();
  if (this->get_outstanding_ != 0 && now - this->get_sent_ms_ > 1500) {
    ESP_LOGD(TAG, "No answer for setting 0x%04X", this->get_outstanding_);
    this->get_outstanding_ = 0;
  }
  if (!this->open_ || this->get_outstanding_ != 0 || this->get_queue_.empty())
    return;
  const uint16_t id = this->get_queue_.front();
  this->get_queue_.pop_front();
  const uint8_t payload[] = {(uint8_t) (id >> 8), (uint8_t) (id & 0xFF)};
  this->send_packet_(MT_GET_SETTING, payload, sizeof(payload));
  this->get_outstanding_ = id;
  this->get_sent_ms_ = now;
}

void PolyBladeRunner::on_data_(const std::vector<uint8_t> &data) {
  this->rx_.insert(this->rx_.end(), data.begin(), data.end());
  while (this->rx_.size() >= 2) {
    const uint8_t ver = this->rx_[0] >> 4;
    if (ver < 1 || ver > 3) {
      ESP_LOGW(TAG, "Bad header byte 0x%02X, dropping %u buffered bytes", this->rx_[0], (unsigned) this->rx_.size());
      this->rx_.clear();
      return;
    }
    const size_t len = 2 + (((this->rx_[0] & 0x0F) << 8) | this->rx_[1]);
    if (this->rx_.size() < len)
      return;
    this->handle_packet_(this->rx_.data(), len);
    this->rx_.erase(this->rx_.begin(), this->rx_.begin() + len);
  }
}

void PolyBladeRunner::handle_packet_(const uint8_t *p, size_t len) {
  if (len < 6)
    return;
  const uint8_t type = p[5] & 0x0F;
  const uint8_t *pl = p + 6;
  const size_t n = len - 6;
  switch (type) {
    case MT_DEVICE_PROTOCOL:
      ESP_LOGI(TAG, "Device protocol versions %u..%u", n > 0 ? pl[0] : 0, n > 1 ? pl[1] : 0);
      this->get_setting_(ID_PRODUCT_NAME);
      this->get_setting_(ID_FIRMWARE);
      this->get_setting_(ID_AUDIO_STATUS);
      this->get_setting_(ID_CALL_STATUS);
      this->get_setting_(ID_BATTERY);
      if (this->standby_disconnect_want_ >= 0)
        this->get_setting_(ID_STANDBY_DISCONNECT);
      break;
    case MT_METADATA: {
      // Three u16-counted lists of u16 IDs: commands, settings, events.
      size_t off = 0;
      uint16_t counts[3] = {0, 0, 0};
      for (int list = 0; list < 3 && off + 2 <= n; list++) {
        counts[list] = (pl[off] << 8) | pl[off + 1];
        off += 2;
        if (list == 1 && this->log_all_settings_) {
          for (size_t k = 0; k < counts[1] && off + 2 * k + 2 <= n; k++)
            this->get_setting_((pl[off + 2 * k] << 8) | pl[off + 2 * k + 1]);
        }
        off += 2 * (size_t) counts[list];
      }
      ESP_LOGD(TAG, "Metadata: %u commands, %u settings, %u events", counts[0], counts[1], counts[2]);
      if (this->log_all_settings_)
        ESP_LOGI(TAG, "Reading all %u settings (log_all_settings)", counts[1]);
      break;
    }
    case MT_EVENT:
    case MT_SETTING_SUCCESS:
      if (type == MT_SETTING_SUCCESS)
        this->get_outstanding_ = 0;
      if (n >= 2)
        this->handle_value_((pl[0] << 8) | pl[1], pl + 2, n - 2, type == MT_EVENT);
      break;
    case MT_COMMAND_SUCCESS:
      this->get_outstanding_ = 0;
      ESP_LOGD(TAG, "Command 0x%04X accepted", n >= 2 ? (pl[0] << 8) | pl[1] : 0);
      if (n >= 2 && ((pl[0] << 8) | pl[1]) == ID_STANDBY_DISCONNECT)
        this->get_setting_(ID_STANDBY_DISCONNECT);  // read it back
      break;
    case MT_SETTING_EXCEPTION:
    case MT_COMMAND_EXCEPTION:
      this->get_outstanding_ = 0;
      ESP_LOGD(TAG, "%s exception for 0x%04X: %s", type == MT_SETTING_EXCEPTION ? "Setting" : "Command",
               n >= 2 ? (pl[0] << 8) | pl[1] : 0, n > 2 ? hex_str(pl + 2, n - 2, '.').c_str() : "");
      break;
    case MT_PROTOCOL_REJECTION:
      ESP_LOGW(TAG, "Protocol rejected by the device");
      break;
    default:
      ESP_LOGV(TAG, "Unhandled message type %u", type);
      break;
  }
}

void PolyBladeRunner::handle_value_(uint16_t id, const uint8_t *d, size_t n, bool is_event) {
  ESP_LOGD(TAG, "%s 0x%04X: %s", is_event ? "event" : "setting", id, hex_str(d, n, '.').c_str());
  switch (id) {
    case ID_AUDIO_STATUS:
      this->handle_audio_status_(d, n);
      break;
    case ID_CALL_STATUS:
      this->handle_call_status_(d, n);
      break;
    case ID_BUTTON:
      this->handle_button_(d, n);
      break;
    case ID_BATTERY:
    case ID_BATTERY_EVENT:
      this->handle_battery_(d, n);
      break;
    case ID_PORT_CONNECTED:
    case ID_PORT_DISCONNECTED:
      if (is_event && n >= 1)  // the 0x0C00 setting is a port list, not a single port
        ESP_LOGI(TAG, "Host on port %u %s", d[0], id == ID_PORT_CONNECTED ? "connected" : "disconnected");
      break;
    case ID_STANDBY_DISCONNECT:
      if (n >= 1)
        this->handle_standby_disconnect_(d[0] != 0, is_event);
      break;
    case ID_PRODUCT_NAME:
      if (n >= 2 && this->product_ != nullptr) {
        const size_t chars = (d[0] << 8) | d[1];
        std::string s;
        for (size_t i = 0; i < chars && 2 + 2 * i + 1 < n; i++)
          s.push_back((char) d[2 + 2 * i + 1]);  // UTF-16BE, ASCII range
        this->product_->publish_state(s);
      }
      break;
    case ID_FIRMWARE:
      if (n >= 1 && this->firmware_ != nullptr)
        this->firmware_->publish_state(hex_str(d, n, 0));
      break;
    default:
      break;
  }
}


void PolyBladeRunner::send_command_(uint16_t id, const uint8_t *args, size_t len) {
  // Commands share the one-request-at-a-time rule with GetSetting: hold the queue until CommandSuccess/Exception.
  std::vector<uint8_t> payload{(uint8_t) (id >> 8), (uint8_t) (id & 0xFF)};
  payload.insert(payload.end(), args, args + len);
  this->send_packet_(MT_COMMAND, payload.data(), payload.size());
  this->get_outstanding_ = id;
  this->get_sent_ms_ = millis();
}

void PolyBladeRunner::handle_standby_disconnect_(bool on, bool is_event) {
  ESP_LOGI(TAG, "Speaker setting \"disconnect Bluetooth in standby\" is %s", on ? "on" : "off");
  if (is_event || this->standby_disconnect_want_ < 0 || on == (this->standby_disconnect_want_ == 1))
    return;
  if (this->standby_write_tried_) {
    ESP_LOGW(TAG, "The speaker kept \"disconnect Bluetooth in standby\" %s", on ? "on" : "off");
    return;
  }
  this->standby_write_tried_ = true;
  ESP_LOGI(TAG, "Turning \"disconnect Bluetooth in standby\" %s (standby_disconnect)", on ? "off" : "on");
  const uint8_t arg = this->standby_disconnect_want_ == 1 ? 1 : 0;
  this->send_command_(ID_STANDBY_DISCONNECT, &arg, 1);
}

void PolyBladeRunner::handle_audio_status_(const uint8_t *d, size_t n) {
  // [codec][port: the host link carrying the audio][speaker gain 0-15][mic gain: 0 = muted]
  if (n < 4)
    return;
  const uint32_t now = millis();
  const uint8_t codec = d[0];
  const uint8_t kind = codec_kind(codec);
  if (kind != this->audio_kind_) {
    if (kind == AUDIO_VOICE) {
      if (!this->audio_only_call_)
        this->voice_since_ms_ = now;
      this->media_hold_ = false;
    } else if (this->audio_kind_ == AUDIO_VOICE) {
      this->voice_down_ms_ = now;
    }
    if (kind == AUDIO_MEDIA && this->audio_only_call_ &&
        (this->media_hold_ || now - this->voice_down_ms_ <= AUDIO_ONLY_GRACE_MS)) {
      if (!this->media_hold_)
        ESP_LOGI(TAG, "Audio-only call moved to media audio (microphone closed by the app): still in the call");
      this->media_hold_ = true;
    }
    this->audio_kind_ = kind;
    this->audio_kind_since_ms_ = now;
  }
  this->mic_gain_ = d[3];
  if (this->call_audio_ != nullptr)
    this->call_audio_->publish_state(kind == AUDIO_VOICE);
  if (this->audio_ != nullptr) {
    if (codec < sizeof(CODEC_NAMES) / sizeof(CODEC_NAMES[0])) {
      this->audio_->publish_state(CODEC_NAMES[codec]);
    } else {
      char buf[16];
      snprintf(buf, sizeof(buf), "Codec %u", codec);
      this->audio_->publish_state(buf);
    }
  }
  if (this->volume_ != nullptr)
    this->volume_->publish_state(d[2]);
  this->update_muted_();
}

void PolyBladeRunner::handle_call_status_(const uint8_t *d, size_t n) {
  // u16 count, then per host link: [connection id][state][u16 length + number][u16 length + name].
  if (n < 2)
    return;
  const size_t count = (d[0] << 8) | d[1];
  size_t off = 2;
  uint8_t top = CALL_IDLE;
  bool ringing = false, in_call = false;
  std::string caller;
  for (size_t i = 0; i < count; i++) {
    if (off + 2 > n)
      break;
    const uint8_t link = d[off], state = d[off + 1];
    off += 2;
    std::string text[2];
    for (auto &t : text) {
      if (off + 2 > n)
        break;
      const size_t len = (d[off] << 8) | d[off + 1];
      off += 2;
      const size_t take = std::min(len, n - off);
      t.assign(reinterpret_cast<const char *>(d + off), take);
      while (!t.empty() && t.back() == '\0')
        t.pop_back();
      off += take;
    }
    ESP_LOGV(TAG, "  link %u: state %u", link, state);
    if (state == CALL_RINGING || state == CALL_ACTIVE_RINGING)
      ringing = true;
    if (state == CALL_ACTIVE || state == CALL_ACTIVE_RINGING || state == CALL_DIALING || state == CALL_ON_HOLD)
      in_call = true;
    if (call_state_rank(state) > call_state_rank(top)) {
      top = state;
      caller = !text[1].empty() ? text[1] : text[0];
    }
  }
  const bool was_in_call = this->speaker_in_call_;
  this->speaker_in_call_ = in_call;
  if (in_call) {
    // The host's call state takes over; the audio-only fallback only covers calls it doesn't report.
    this->audio_only_call_ = false;
    this->media_hold_ = false;
  } else if (was_in_call) {
    // The host ended its call. If voice audio carries on (the call button toggled the BT600's hook during a softphone
    // call without call control), the call goes on as an audio-only one; otherwise it ends now.
    this->audio_only_call_ = this->audio_kind_ == AUDIO_VOICE && this->audio_only_call_after_ > 0;
    this->media_hold_ = false;
    this->voice_since_ms_ = millis();
  }
  if (this->call_state_ != nullptr)
    this->call_state_->publish_state(top);
  if (this->call_status_ != nullptr) {
    if (top < sizeof(CALL_STATE_NAMES) / sizeof(CALL_STATE_NAMES[0])) {
      this->call_status_->publish_state(CALL_STATE_NAMES[top]);
    } else {
      char buf[16];
      snprintf(buf, sizeof(buf), "State %u", top);
      this->call_status_->publish_state(buf);
    }
  }
  if (this->ringing_ != nullptr)
    this->ringing_->publish_state(ringing);
  if (this->caller_ != nullptr)
    this->caller_->publish_state(caller);
  this->update_in_call_();
  this->update_muted_();
}

void PolyBladeRunner::handle_button_(const uint8_t *d, size_t n) {
  // [action][u16 count][u16 button id]...
  if (n < 3 || this->buttons_ == nullptr)
    return;
  const uint8_t action = d[0];
  const size_t count = (d[1] << 8) | d[2];
  const char *action_name =
      action < sizeof(BUTTON_ACTION_NAMES) / sizeof(BUTTON_ACTION_NAMES[0]) ? BUTTON_ACTION_NAMES[action] : "?";
  for (size_t i = 0; i < count && 3 + 2 * i + 2 <= n; i++) {
    const uint16_t button = (d[3 + 2 * i] << 8) | d[3 + 2 * i + 1];
    const char *name;
    switch (button) {
      case 0x00:  // Call Answer End
      case 0x07:  // Hook: the Sync 20's call button
        name = "call";
        break;
      case 0x01: name = "mute"; break;
      case 0x02: name = "volume_up"; break;
      case 0x03: name = "volume_down"; break;
      case 0x13: name = "teams"; break;
      case 0x17: name = "rocket"; break;  // Custom: the Sync 20's rocket button
      default: name = "other"; break;
    }
    ESP_LOGD(TAG, "Button 0x%02X (%s), action %u (%s)", button, name, action, action_name);
    if (action == BUTTON_ACTION_RELEASE)
      continue;  // a Press was already reported
    this->buttons_->trigger(std::string(name));
  }
}

void PolyBladeRunner::handle_battery_(const uint8_t *d, size_t n) {
  // [level][number of levels][charging][u16 minutes of talk time, 0xFFFF unknown][talk time is a high estimate]
  if (n < 3)
    return;
  const uint8_t level = d[0], levels = d[1];
  if (this->battery_ != nullptr && levels > 1 && level < levels)
    this->battery_->publish_state(std::round(level * 100.0f / (levels - 1)));
  if (this->charging_ != nullptr)
    this->charging_->publish_state(d[2] != 0);
}

}  // namespace poly_bladerunner
}  // namespace esphome

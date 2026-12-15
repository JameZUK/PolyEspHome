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
static const uint8_t MT_COMMAND_EXCEPTION = 0x7;
static const uint8_t MT_DEVICE_PROTOCOL = 0x8;
static const uint8_t MT_METADATA = 0x9;
static const uint8_t MT_EVENT = 0xA;
static const uint8_t MT_PROTOCOL_REJECTION = 0xC;

// Deckard IDs seen on the Poly Sync 20 (docs/bladerunner-protocol.md).
static const uint16_t ID_PRODUCT_NAME = 0x0A00;
static const uint16_t ID_FIRMWARE = 0x0A04;
static const uint16_t ID_BATTERY = 0x0A1A;
static const uint16_t ID_AUDIO_STATUS = 0x0E1E;  // [audio 0x04/0x00][source][volume 0-15][mic 0x0f live / 0x00 muted]
static const uint16_t ID_CALL_STATUS = 0x0E22;   // u16 count, then per host link: [link id][call state][4 bytes]
static const uint16_t ID_BUTTON = 0x0E2B;        // [07 on the speaker's own buttons, 00 call-control][00][01][00][button]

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
  uint32_t delay = this->reconnect_interval_;
  if (this->failures_ > 3)
    delay = std::min<uint32_t>(this->reconnect_interval_ * (this->failures_ - 2), 300000);
  this->next_connect_ms_ = millis() + delay;
  if (was_open || this->failures_ == 1)
    this->publish_disconnected_();
}

void PolyBladeRunner::publish_disconnected_() {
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
      break;
    case MT_METADATA:
      ESP_LOGD(TAG, "Metadata received (%u bytes)", (unsigned) n);
      break;
    case MT_EVENT:
    case MT_SETTING_SUCCESS:
      if (type == MT_SETTING_SUCCESS)
        this->get_outstanding_ = 0;
      if (n >= 2)
        this->handle_value_((pl[0] << 8) | pl[1], pl + 2, n - 2, type == MT_EVENT);
      break;
    case MT_SETTING_EXCEPTION:
    case MT_COMMAND_EXCEPTION:
      if (type == MT_SETTING_EXCEPTION)
        this->get_outstanding_ = 0;
      ESP_LOGD(TAG, "Exception for 0x%04X", n >= 2 ? (pl[0] << 8) | pl[1] : 0);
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
      if (n >= 4) {
        if (this->call_audio_ != nullptr)
          this->call_audio_->publish_state(d[0] == 0x04);
        if (this->volume_ != nullptr)
          this->volume_->publish_state(d[2]);
        if (this->muted_ != nullptr)
          this->muted_->publish_state(d[3] == 0x00);
      }
      break;
    case ID_CALL_STATUS:
      // One 6-byte entry per host link (the BT600 has been link 2 or 3, depending on connection order).
      // Byte 1 of an entry is that link's call state: 0 idle, 1 in a call (other values not seen yet).
      if (n >= 2) {
        const size_t count = (d[0] << 8) | d[1];
        uint8_t state = 0;
        for (size_t i = 0; i < count && 2 + 6 * i + 1 < n; i++) {
          const uint8_t s = d[2 + 6 * i + 1];
          if (s > state)
            state = s;
        }
        if (this->call_state_ != nullptr)
          this->call_state_->publish_state(state);
        if (this->in_call_ != nullptr)
          this->in_call_->publish_state(state != 0);
      }
      break;
    case ID_BUTTON:
      if (n >= 5 && this->buttons_ != nullptr) {
        const char *name;
        switch (d[4]) {
          case 0x01: name = "mute"; break;
          case 0x02: name = "volume_up"; break;
          case 0x03: name = "volume_down"; break;
          case 0x07: name = "call"; break;
          case 0x17: name = "rocket"; break;  // the rocket (app launch) button
          default:
            ESP_LOGI(TAG, "Unknown button code 0x%02X", d[4]);
            name = "other";
        }
        this->buttons_->trigger(std::string(name));
      }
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
    case ID_BATTERY:
      ESP_LOGD(TAG, "battery-ish 0x0A1A: %s", hex_str(d, n, '.').c_str());
      break;
    default:
      break;
  }
}

}  // namespace poly_bladerunner
}  // namespace esphome

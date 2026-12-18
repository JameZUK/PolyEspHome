#pragma once

#include "esphome/core/component.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/event/event.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace esphome {
namespace poly_bladerunner {

// One link event handed from the Bluedroid task to the ESPHome loop.
struct LinkEvent {
  enum Kind : uint8_t { OPENED, OPEN_FAILED, CLOSED, DATA, AUTH_OK, AUTH_FAILED, INIT_DONE, SDP_READY, SDP_DONE } kind;
  uint32_t handle{0};  // RFCOMM handle, or the channel found for SDP_DONE (0 = none)
  int status{0};
  std::vector<uint8_t> data;
};

class PolyBladeRunner : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_address(uint64_t mac);
  // A fixed RFCOMM channel; without one the channel is looked up over SDP before every connect.
  void set_channel(uint8_t ch) { this->fixed_channel_ = ch; }
  void set_device_name(const std::string &name) { this->device_name_ = name; }
  void set_reconnect_interval(uint32_t ms) { this->reconnect_interval_ = ms; }
  void set_poll_interval(uint32_t ms) { this->poll_interval_ = ms; }
  // Count call audio that stays up this long as a call, for softphones that open the audio without signalling a
  // call (no Poly call control). 0 turns it off, so only the speaker's own call state counts.
  void set_audio_only_call_after(uint32_t ms) { this->audio_only_call_after_ = ms; }
  // Diagnostic: on connect, read every setting the device lists in its metadata and log the replies (DEBUG).
  void set_log_all_settings(bool on) { this->log_all_settings_ = on; }
  void set_standby_disconnect(bool on) { this->standby_disconnect_want_ = on ? 1 : 0; }

  void set_connected_sensor(binary_sensor::BinarySensor *s) { this->connected_ = s; }
  void set_in_call_sensor(binary_sensor::BinarySensor *s) { this->in_call_ = s; }
  void set_muted_sensor(binary_sensor::BinarySensor *s) { this->muted_ = s; }
  void set_call_audio_sensor(binary_sensor::BinarySensor *s) { this->call_audio_ = s; }
  void set_volume_sensor(sensor::Sensor *s) { this->volume_ = s; }
  void set_call_state_sensor(sensor::Sensor *s) { this->call_state_ = s; }
  void set_ringing_sensor(binary_sensor::BinarySensor *s) { this->ringing_ = s; }
  void set_call_status_sensor(text_sensor::TextSensor *s) { this->call_status_ = s; }
  void set_caller_sensor(text_sensor::TextSensor *s) { this->caller_ = s; }
  void set_audio_sensor(text_sensor::TextSensor *s) { this->audio_ = s; }
  void set_battery_sensor(sensor::Sensor *s) { this->battery_ = s; }
  void set_charging_sensor(binary_sensor::BinarySensor *s) { this->charging_ = s; }
  void set_buttons_event(event::Event *e) { this->buttons_ = e; }
  void set_firmware_sensor(text_sensor::TextSensor *s) { this->firmware_ = s; }
  void set_product_sensor(text_sensor::TextSensor *s) { this->product_ = s; }

  // Called from the Bluedroid task (static callbacks forward here).
  void push_event(LinkEvent &&ev);

 protected:
  void start_connect_();
  void search_channel_(bool all_records);
  void connect_();
  void on_opened_(uint32_t handle);
  void on_closed_();
  void on_data_(const std::vector<uint8_t> &data);
  void handle_packet_(const uint8_t *p, size_t len);
  void handle_value_(uint16_t id, const uint8_t *d, size_t n, bool is_event);
  void send_packet_(uint8_t msg_type, const uint8_t *payload, size_t len);
  void get_setting_(uint16_t id);
  void pump_gets_();
  void publish_disconnected_();
  void update_in_call_();
  void update_muted_();
  void handle_audio_status_(const uint8_t *d, size_t n);
  void handle_call_status_(const uint8_t *d, size_t n);
  void handle_button_(const uint8_t *d, size_t n);
  void handle_battery_(const uint8_t *d, size_t n);
  void handle_standby_disconnect_(bool on, bool is_event);
  void send_command_(uint16_t id, const uint8_t *args, size_t len);

  uint8_t peer_[6]{};
  uint8_t fixed_channel_{0};  // 0 = look it up over SDP
  uint8_t channel_{0};        // channel used for the current / last connect
  std::string device_name_;
  uint32_t reconnect_interval_{20000};
  uint32_t poll_interval_{300000};
  uint32_t audio_only_call_after_{10000};
  bool log_all_settings_{false};
  int8_t standby_disconnect_want_{-1};  // -1 leave the speaker's setting alone, else 0 or 1
  bool standby_write_tried_{false};      // one write per connection

  // In call = a host link is in a call (active, dialing, on hold), or voice audio has been up for
  // audio_only_call_after_ without one (a softphone without Poly call control).
  bool speaker_in_call_{false};
  uint8_t audio_kind_{0};            // AUDIO_NONE / AUDIO_VOICE / AUDIO_MEDIA (0x0E1E codec class)
  uint8_t mic_gain_{0x0F};
  uint32_t audio_kind_since_ms_{0};  // when audio_kind_ last changed
  uint32_t voice_since_ms_{0};       // when voice audio came up
  uint32_t voice_down_ms_{0};        // when voice audio last went away
  bool audio_only_call_{false};
  // An app mute closes the microphone, and the host moves the speaker from the voice link to A2DP. While that
  // follows straight on from an audio-only call, the call goes on, muted.
  bool media_hold_{false};

  bool stack_ready_{false};
  bool sdp_ready_{false};
  bool sdp_all_records_{false};  // second lookup: every record, matched by service name
  bool connecting_{false};
  bool open_{false};
  uint32_t handle_{0};
  uint32_t next_connect_ms_{0};
  uint32_t connect_started_ms_{0};
  uint32_t last_poll_ms_{0};
  uint32_t failures_{0};
  // After an open link drops, the call / mute / audio entities keep their last state until this deadline, so a
  // brief drop and reconnect doesn't look like the call ending. Link goes OFF at once.
  bool hold_states_{false};
  uint32_t hold_until_ms_{0};
  std::vector<uint8_t> rx_;
  // The speaker answers one GetSetting at a time and drops requests sent while one is outstanding.
  std::deque<uint16_t> get_queue_;
  uint16_t get_outstanding_{0};
  uint32_t get_sent_ms_{0};

  std::mutex lock_;
  std::deque<LinkEvent> events_;

  binary_sensor::BinarySensor *connected_{nullptr};
  binary_sensor::BinarySensor *in_call_{nullptr};
  binary_sensor::BinarySensor *muted_{nullptr};
  binary_sensor::BinarySensor *call_audio_{nullptr};
  sensor::Sensor *volume_{nullptr};
  sensor::Sensor *call_state_{nullptr};
  binary_sensor::BinarySensor *ringing_{nullptr};
  text_sensor::TextSensor *call_status_{nullptr};
  text_sensor::TextSensor *caller_{nullptr};
  text_sensor::TextSensor *audio_{nullptr};
  sensor::Sensor *battery_{nullptr};
  binary_sensor::BinarySensor *charging_{nullptr};
  event::Event *buttons_{nullptr};
  text_sensor::TextSensor *firmware_{nullptr};
  text_sensor::TextSensor *product_{nullptr};
};

}  // namespace poly_bladerunner
}  // namespace esphome

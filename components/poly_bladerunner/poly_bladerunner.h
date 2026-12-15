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

  void set_connected_sensor(binary_sensor::BinarySensor *s) { this->connected_ = s; }
  void set_in_call_sensor(binary_sensor::BinarySensor *s) { this->in_call_ = s; }
  void set_muted_sensor(binary_sensor::BinarySensor *s) { this->muted_ = s; }
  void set_call_audio_sensor(binary_sensor::BinarySensor *s) { this->call_audio_ = s; }
  void set_volume_sensor(sensor::Sensor *s) { this->volume_ = s; }
  void set_call_state_sensor(sensor::Sensor *s) { this->call_state_ = s; }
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

  uint8_t peer_[6]{};
  uint8_t fixed_channel_{0};  // 0 = look it up over SDP
  uint8_t channel_{0};        // channel used for the current / last connect
  std::string device_name_;
  uint32_t reconnect_interval_{20000};
  uint32_t poll_interval_{300000};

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
  event::Event *buttons_{nullptr};
  text_sensor::TextSensor *firmware_{nullptr};
  text_sensor::TextSensor *product_{nullptr};
};

}  // namespace poly_bladerunner
}  // namespace esphome

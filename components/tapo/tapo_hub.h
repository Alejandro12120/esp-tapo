#pragma once

#include <cstdint>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esphome/components/socket/socket.h"
#include "esphome/core/component.h"
#include "tapo_client.h"
#include "tapo_transport_esphome.h"

namespace esphome {
namespace tapo {

class TapoLight;
class TapoSwitch;

// Active color mode on the device (or none, e.g. a plug).
enum class DeviceColorMode : uint8_t { NONE, RGB, COLOR_TEMPERATURE };

// Desired state to write to the device via set_device_info.
struct DeviceState {
  bool on = false;
  bool has_brightness = false;
  int brightness = 100;  // 1-100
  DeviceColorMode color_mode = DeviceColorMode::NONE;
  int hue = 0;                 // 0-360 (RGB)
  int saturation = 0;          // 0-100 (RGB)
  int color_temp_kelvin = 4000;  // 2500-6500 (CT)
};

// Actual state read from get_device_info, ready for the platform to apply.
struct PolledState {
  bool on = false;
  float brightness = 0.0f;  // 0..1
  DeviceColorMode color_mode = DeviceColorMode::NONE;
  float hue = 0.0f;               // 0..360
  float saturation = 0.0f;        // 0..100
  float color_temp_kelvin = 0.0f;  // 2500-6500
};

// Hub managing a single KLAP session with one Tapo device on a dedicated
// FreeRTOS task. Receives device commands ("latest wins" queue) and polls
// get_device_info to keep the real state in sync. Serves both lights
// (light platform) and plugs/switches (switch platform).
class TapoHub : public PollingComponent {
 public:
  TapoHub();

  void set_host(const std::string &host) { this->host_ = host; }
  void set_username(const std::string &username) { this->username_ = username; }
  void set_password(const std::string &password) { this->password_ = password; }
  void set_light(TapoLight *light) { this->light_ = light; }
  TapoLight *light() { return this->light_; }
  void set_switch(TapoSwitch *sw) { this->switch_ = sw; }
  TapoSwitch *get_switch() { return this->switch_; }

  void setup() override;
  void update() override;  // polling interval -> flags poll_pending_
  void dump_config() override;
  float get_setup_priority() const override;

  // Called from the main loop (write_state) - non blocking.
  void request_device_state(const DeviceState &state);

  // Actual state read from the device (get_device_info), for the platform to
  // apply on the main loop. Must only be called from the main loop.
  bool consume_polled_state(PolledState &out);

 protected:
  std::string host_;
  uint16_t port_ = 80;
  std::string username_;
  std::string password_;

  TapoClient client_;
  EsphomeTransport transport_;
  TapoLight *light_ = nullptr;
  TapoSwitch *switch_ = nullptr;

  SemaphoreHandle_t lock_;
  SemaphoreHandle_t wake_sem_;
  TaskHandle_t task_handle_ = nullptr;

  bool command_pending_ = false;
  DeviceState command_{};
  bool poll_pending_ = false;

  bool polled_available_ = false;
  PolledState polled_{};

  bool failure_active_ = false;
  uint32_t last_failure_millis_ = 0;
  std::string last_error_;

  static constexpr uint32_t RETRY_BACKOFF_MS = 10000;

  void task_fn();
  static void task_entry(void *arg);

  bool ensure_session();
  std::string send_with_retry(const std::string &json);
  void run_command(const DeviceState &state);
  void run_poll();
  void note_failure();
  void note_success();
  bool in_backoff() const;
};

}  // namespace tapo
}  // namespace esphome
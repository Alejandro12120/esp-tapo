#include "tapo_hub.h"

#include <algorithm>
#include <string>

#include "esphome/components/json/json_util.h"
#include "esphome/core/log.h"

static const char *const TAG = "tapo";

namespace esphome {
namespace tapo {

TapoHub::TapoHub() {
  this->lock_ = xSemaphoreCreateMutex();
  this->wake_sem_ = xSemaphoreCreateBinary();
}

void TapoHub::setup() {
  this->transport_.set_host(this->host_);
  this->transport_.set_port(this->port_);
  this->client_.set_transport(&this->transport_);

  ESP_LOGCONFIG(TAG, "Tapo hub ready for %s:%u", this->host_.c_str(), this->port_);
  xTaskCreate(&TapoHub::task_entry, "tapo_task", 8192, this, 2, &this->task_handle_);
}

void TapoHub::update() {
  xSemaphoreTake(this->lock_, portMAX_DELAY);
  this->poll_pending_ = true;
  xSemaphoreGive(this->wake_sem_);
  xSemaphoreGive(this->lock_);
}

float TapoHub::get_setup_priority() const { return setup_priority::AFTER_WIFI; }

void TapoHub::dump_config() {
  ESP_LOGCONFIG(TAG, "Tapo hub:");
  ESP_LOGCONFIG(TAG, "  Host: %s:%u", this->host_.c_str(), this->port_);
}

void TapoHub::request_device_state(const DeviceState &state) {
  xSemaphoreTake(this->lock_, portMAX_DELAY);
  this->command_ = state;
  this->command_pending_ = true;
  xSemaphoreGive(this->wake_sem_);
  xSemaphoreGive(this->lock_);
}

bool TapoHub::consume_polled_state(PolledState &out) {
  xSemaphoreTake(this->lock_, portMAX_DELAY);
  bool available = this->polled_available_;
  if (available) {
    out = this->polled_;
    this->polled_available_ = false;
  }
  xSemaphoreGive(this->lock_);
  return available;
}

bool TapoHub::in_backoff() const {
  if (!this->failure_active_) {
    return false;
  }
  return (millis() - this->last_failure_millis_) < RETRY_BACKOFF_MS;
}

void TapoHub::note_failure() {
  this->failure_active_ = true;
  this->last_failure_millis_ = millis();
}

void TapoHub::note_success() {
  this->failure_active_ = false;
  this->last_failure_millis_ = 0;
}

void TapoHub::task_entry(void *arg) {
  auto *hub = static_cast<TapoHub *>(arg);
  hub->task_fn();
}

void TapoHub::task_fn() {
  for (;;) {
    // Wake on semaphore or after a 250 ms timeout.
    xSemaphoreTake(this->wake_sem_, pdMS_TO_TICKS(250));

    bool backoff = this->in_backoff();

    xSemaphoreTake(this->lock_, portMAX_DELAY);
    bool have_cmd = this->command_pending_;
    DeviceState cmd = this->command_;
    bool poll = this->poll_pending_;
    if (have_cmd) {
      this->command_pending_ = false;
    }
    if (poll && !have_cmd) {
      this->poll_pending_ = false;
    }
    xSemaphoreGive(this->lock_);

    if (backoff) {
      // Retry later; keep the pending command.
      if (have_cmd) {
        xSemaphoreTake(this->lock_, portMAX_DELAY);
        this->command_pending_ = true;
        xSemaphoreGive(this->lock_);
      }
      continue;
    }

    if (have_cmd) {
      this->run_command(cmd);
    } else if (poll) {
      this->run_poll();
    }
  }
}

bool TapoHub::ensure_session() {
  if (this->client_.is_ready()) {
    return true;
  }
  bool ok = this->client_.handshake(this->username_, this->password_);
  if (!ok) {
    const std::string &err = this->client_.get_error_message();
    if (err != this->last_error_) {
      this->last_error_ = err;
      ESP_LOGW(TAG, "Handshake failed: %s", err.c_str());
    }
  }
  return ok;
}

std::string TapoHub::send_with_retry(const std::string &json) {
  std::string resp = this->client_.send_message(json);
  if (!resp.empty()) {
    return resp;
  }
  // The session may have expired -> retry once with a fresh handshake.
  if (this->client_.handshake(this->username_, this->password_)) {
    resp = this->client_.send_message(json);
  }
  return resp;
}

void TapoHub::run_command(const DeviceState &state) {
  if (!this->ensure_session()) {
    this->note_failure();
    return;
  }

  std::string json = esphome::json::build_json([&](JsonObject root) {
    root["method"] = "set_device_info";
    JsonObject params = root["params"].to<JsonObject>();
    params["device_on"] = state.on;
    if (state.on) {
      if (state.has_brightness) {
        params["brightness"] = state.brightness;
      }
      if (state.color_mode == DeviceColorMode::RGB) {
        params["hue"] = state.hue;
        params["saturation"] = state.saturation;
        params["color_temp"] = 0;
      } else if (state.color_mode == DeviceColorMode::COLOR_TEMPERATURE) {
        params["color_temp"] = state.color_temp_kelvin;
        params["hue"] = 0;
        params["saturation"] = 0;
      }
    }
  });

  std::string resp = this->send_with_retry(json);
  if (resp.empty()) {
    ESP_LOGW(TAG, "set_device_info failed (no response)");
    this->note_failure();
    return;
  }

  int error_code = -1;
  esphome::json::parse_json(resp, [&](JsonObject root) {
    error_code = root["error_code"] | -1;
    return true;
  });
  if (error_code != 0) {
    ESP_LOGW(TAG, "set_device_info returned error_code %d", error_code);
    this->note_failure();
    return;
  }

  this->note_success();
}

void TapoHub::run_poll() {
  if (!this->ensure_session()) {
    this->note_failure();
    return;
  }

  std::string resp = this->send_with_retry("{\"method\":\"get_device_info\",\"params\":{}}");
  if (resp.empty()) {
    this->note_failure();
    return;
  }

  bool on = false;
  int brightness = 0;
  int hue = 0;
  int saturation = 0;
  int color_temp = 0;
  bool parsed = esphome::json::parse_json(
      resp, [&](JsonObject root) {
        JsonObject result = root["result"];
        if (result) {
          on = result["device_on"] | false;
          brightness = result["brightness"] | 0;
          hue = result["hue"] | 0;
          saturation = result["saturation"] | 0;
          color_temp = result["color_temp"] | 0;
        }
        return true;
      });
  if (!parsed) {
    this->note_failure();
    return;
  }

  PolledState ps;
  ps.on = on;
  ps.brightness = std::max(0.0f, std::min(1.0f, brightness / 100.0f));
  if (hue > 0 || saturation > 0) {
    ps.color_mode = DeviceColorMode::RGB;
    ps.hue = static_cast<float>(hue);
    ps.saturation = static_cast<float>(saturation);
  } else {
    ps.color_mode = DeviceColorMode::COLOR_TEMPERATURE;
    ps.color_temp_kelvin = static_cast<float>(color_temp);
  }

  xSemaphoreTake(this->lock_, portMAX_DELAY);
  this->polled_ = ps;
  this->polled_available_ = true;
  xSemaphoreGive(this->lock_);

  this->note_success();
}

}  // namespace tapo
}  // namespace esphome
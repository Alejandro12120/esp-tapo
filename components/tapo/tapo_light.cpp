#include "tapo_light.h"

#ifdef USE_LIGHT

#include <algorithm>
#include <cmath>

#include "esphome/components/light/esp_hsv_color.h"
#include "esphome/components/light/light_state.h"

namespace esphome {
namespace tapo {

static constexpr float MIN_KELVIN = 2500.0f;
static constexpr float MAX_KELVIN = 6500.0f;

static int clamp_pct(float value) {
  int pct = static_cast<int>(value * 100.0f + 0.5f);
  if (pct < 1) {
    pct = 1;
  }
  if (pct > 100) {
    pct = 100;
  }
  return pct;
}

// RGB (0..1) -> hue (0..360), saturation (0..100).
struct RgbHsv {
  float hue;
  float saturation;
};
static RgbHsv rgb_to_hsv(float r, float g, float b) {
  float max = std::max(r, std::max(g, b));
  float min = std::min(r, std::min(g, b));
  float d = max - min;
  float h = 0.0f;
  if (d > 0.0f) {
    if (max == r) {
      h = 60.0f * std::fmod((g - b) / d, 6.0f);
    } else if (max == g) {
      h = 60.0f * ((b - r) / d + 2.0f);
    } else {
      h = 60.0f * ((r - g) / d + 4.0f);
    }
  }
  if (h < 0.0f) {
    h += 360.0f;
  }
  float s = (max > 0.0f) ? (d / max) : 0.0f;
  return {h, s * 100.0f};
}

light::LightTraits TapoLight::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::RGB, light::ColorMode::COLOR_TEMPERATURE});
  traits.set_min_mireds(1000000.0f / MAX_KELVIN);  // 6500 K = coolest
  traits.set_max_mireds(1000000.0f / MIN_KELVIN);  // 2500 K = warmest
  return traits;
}

void TapoLight::write_state(light::LightState *state) {
  this->state_ = state;
  if (this->get_parent()->light() == nullptr) {
    this->get_parent()->set_light(this);
  }

  if (this->incoming_) {
    // This change came from polling the bulb; do not send it back to the device.
    this->incoming_ = false;
    return;
  }

  auto cv = state->current_values;
  DeviceState ds;
  ds.on = cv.is_on();
  ds.has_brightness = true;
  ds.brightness = clamp_pct(cv.get_brightness());

  switch (cv.get_color_mode()) {
    case light::ColorMode::RGB:
      ds.color_mode = DeviceColorMode::RGB;
      {
        auto hsv = rgb_to_hsv(cv.get_red(), cv.get_green(), cv.get_blue());
        ds.hue = static_cast<int>(hsv.hue);
        ds.saturation = static_cast<int>(hsv.saturation);
      }
      break;
    case light::ColorMode::COLOR_TEMPERATURE:
      ds.color_mode = DeviceColorMode::COLOR_TEMPERATURE;
      ds.color_temp_kelvin = static_cast<int>(std::max(MIN_KELVIN, std::min(MAX_KELVIN, cv.get_color_temperature_kelvin())));
      break;
    default:
      // Unknown mode: fall back to warm white.
      ds.color_mode = DeviceColorMode::COLOR_TEMPERATURE;
      ds.color_temp_kelvin = static_cast<int>(4000.0f);
      break;
  }

  this->get_parent()->request_device_state(ds);
}

void TapoLight::loop() {
  if (this->state_ == nullptr) {
    return;
  }
  PolledState ps;
  if (this->get_parent()->consume_polled_state(ps)) {
    this->apply_external(ps);
  }
}

void TapoLight::apply_external(const PolledState &ps) {
  auto cv = this->state_->current_values;

  bool changed = cv.is_on() != ps.on;
  if (!changed && ps.on) {
    if (std::abs(cv.get_brightness() - ps.brightness) > 0.01f) {
      changed = true;
    } else if (ps.color_mode == DeviceColorMode::RGB) {
      if (cv.get_color_mode() != light::ColorMode::RGB) {
        changed = true;
      } else {
        auto hsv = rgb_to_hsv(cv.get_red(), cv.get_green(), cv.get_blue());
        if (std::abs(hsv.hue - ps.hue) > 5.0f || std::abs(hsv.saturation - ps.saturation) > 5.0f) {
          changed = true;
        }
      }
    } else if (ps.color_mode == DeviceColorMode::COLOR_TEMPERATURE && ps.color_temp_kelvin > 0.0f) {
      float cur_kelvin = cv.get_color_temperature_kelvin();
      if (cur_kelvin <= 0.0f || std::abs(cur_kelvin - ps.color_temp_kelvin) > 50.0f) {
        changed = true;
      }
    }
  }
  if (!changed) {
    return;
  }

  this->incoming_ = true;
  auto call = this->state_->make_call();
  call.set_state(ps.on);
  if (ps.on) {
    call.set_brightness(ps.brightness);
    if (ps.color_mode == DeviceColorMode::RGB) {
      call.set_color_mode(light::ColorMode::RGB);
      auto hsv = light::ESPHSVColor(static_cast<uint8_t>(ps.hue / 360.0f * 255.0f),
                                    static_cast<uint8_t>(ps.saturation / 100.0f * 255.0f), 255);
      auto col = hsv.to_rgb();
      call.set_red(col.red / 255.0f);
      call.set_green(col.green / 255.0f);
      call.set_blue(col.blue / 255.0f);
    } else if (ps.color_mode == DeviceColorMode::COLOR_TEMPERATURE && ps.color_temp_kelvin > 0.0f) {
      call.set_color_mode(light::ColorMode::COLOR_TEMPERATURE);
      call.set_color_temperature(1000000.0f / ps.color_temp_kelvin);
    }
  }
  call.perform();
}

}  // namespace tapo
}  // namespace esphome

#endif  // USE_LIGHT
#pragma once

#include "esphome/core/component.h"
#include "tapo_hub.h"

#ifdef USE_LIGHT
#include "esphome/components/light/light_output.h"
#include "esphome/core/color.h"

namespace esphome {
namespace tapo {

// Light platform for Tapo RGB/CCT bulbs (L530...). Translates the desired
// ESPHome state (RGB and COLOR_TEMPERATURE modes) into set_device_info
// commands, and mirrors the real device state from polling on the main loop.
class TapoLight : public light::LightOutput, public Component, public Parented<TapoHub> {
 public:
  void loop() override;

  light::LightTraits get_traits() override;
  void write_state(light::LightState *state) override;

 protected:
  light::LightState *state_{nullptr};
  bool incoming_ = false;

  void apply_external(const PolledState &ps);
};

}  // namespace tapo
}  // namespace esphome

#endif  // USE_LIGHT
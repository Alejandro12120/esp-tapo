#pragma once

#include "esphome/core/component.h"
#include "tapo_hub.h"

#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"

namespace esphome {
namespace tapo {

// Switch platform for Tapo plugs/switches (P100/P110/...): on/off via
// set_device_info device_on. The real state from polling is published from
// loop() (main loop); publish_state does not echo back to write_state.
class TapoSwitch : public switch_::Switch, public Component, public Parented<TapoHub> {
 public:
  void loop() override;

  void write_state(bool state) override;
};

}  // namespace tapo
}  // namespace esphome

#endif  // USE_SWITCH
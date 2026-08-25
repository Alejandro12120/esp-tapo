#include "tapo_switch.h"

#ifdef USE_SWITCH

namespace esphome {
namespace tapo {

void TapoSwitch::write_state(bool state) {
  if (this->get_parent()->get_switch() == nullptr) {
    this->get_parent()->set_switch(this);
  }
  DeviceState ds;
  ds.on = state;
  this->get_parent()->request_device_state(ds);
}

void TapoSwitch::loop() {
  PolledState ps;
  if (this->get_parent()->consume_polled_state(ps)) {
    if (this->state != ps.on) {
      this->publish_state(ps.on);
    }
  }
}

}  // namespace tapo
}  // namespace esphome

#endif  // USE_SWITCH
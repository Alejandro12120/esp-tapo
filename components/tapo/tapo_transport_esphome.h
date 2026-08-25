#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "esphome/components/socket/socket.h"
#include "tapo_client.h"

namespace esphome {
namespace tapo {

// TapoTransport implementation on top of ESPHome's cross-framework socket API.
// Reuses a single TCP connection across handshake1, handshake2 and requests:
// the L530 (and most KLAP devices) require the handshake to happen on the same
// connection. Reconnects automatically if the device closes it. Blocking, so it
// must only be called from the hub task.
class EsphomeTransport : public TapoTransport {
 public:
  EsphomeTransport() = default;
  void set_host(const std::string &host) { this->host_ = host; }
  void set_port(uint16_t port) { this->port_ = port; }
  void set_timeout(uint32_t timeout_ms) { this->timeout_ms_ = timeout_ms; }

  TapoTransport::Response post(const std::string &path, const std::string &body, const std::string &cookie) override;
  void reset() override { this->sock_.reset(); }

 protected:
  std::string host_;
  uint16_t port_ = 80;
  uint32_t timeout_ms_ = 5000;
  std::unique_ptr<socket::Socket> sock_;

  bool open_socket();
  bool exchange_once(const std::string &request, std::string &raw);
};

}  // namespace tapo
}  // namespace esphome
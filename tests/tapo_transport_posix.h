#pragma once

#include <string>

#include "tapo_client.h"

namespace esphome {
namespace tapo {

// TapoTransport implementation on top of POSIX sockets, used only by the
// host-side tests (runs against mock/tapo_mock_server.py). Keeps a single TCP
// connection just like the firmware transport.
class PosixTransport : public TapoTransport {
 public:
  PosixTransport(std::string host, uint16_t port, int timeout_ms = 3000);
  ~PosixTransport() override;
  TapoTransport::Response post(const std::string &path, const std::string &body, const std::string &cookie) override;
  void reset() override { this->close_socket(); }

 private:
  std::string host_;
  uint16_t port_;
  int timeout_ms_;
  int fd_ = -1;

  bool open_socket();
  void close_socket();
};

}  // namespace tapo
}  // namespace esphome
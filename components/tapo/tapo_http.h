#pragma once

#include <string>

#include "tapo_client.h"

namespace esphome {
namespace tapo {

// Parse an HTTP/1.x response (status line + headers + body) into a
// TapoTransport::Response. Handles Content-Length, chunked and
// read-until-close bodies. Input is the full raw bytes read from the socket.
TapoTransport::Response parse_http_response(const std::string &raw);

}  // namespace tapo
}  // namespace esphome

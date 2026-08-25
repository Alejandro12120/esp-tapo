#include "tapo_transport_esphome.h"

#include <sys/socket.h>
#include <sys/time.h>

#include <cstdlib>
#include <string>

#include "esphome/core/log.h"
#include "tapo_http.h"

static const char *const TAG = "tapo.transport";

namespace esphome {
namespace tapo {

static std::string http_lower(std::string s) {
  for (auto &c : s) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return s;
}

bool EsphomeTransport::open_socket() {
  sockaddr_storage addr{};
  socklen_t addrlen = socket::set_sockaddr(reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr), this->host_.c_str(),
                                           this->port_);
  if (addrlen == 0) {
    ESP_LOGE(TAG, "Invalid IP: %s", this->host_.c_str());
    return false;
  }

  auto sock = socket::socket(AF_INET, SOCK_STREAM, 0);
  if (!sock) {
    ESP_LOGW(TAG, "Failed to create socket");
    return false;
  }

  int err = sock->connect(reinterpret_cast<struct sockaddr *>(&addr), addrlen);
  if (err != 0) {
    ESP_LOGW(TAG, "Connection to %s:%u failed", this->host_.c_str(), this->port_);
    return false;
  }

  struct timeval tv;
  tv.tv_sec = this->timeout_ms_ / 1000;
  tv.tv_usec = (this->timeout_ms_ % 1000) * 1000;
  sock->setsockopt(SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  sock->setsockopt(SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  this->sock_ = std::move(sock);
  return true;
}

// Read the full HTTP response on the current connection. Fills `raw` and
// returns false if the connection closed/failed before the response completed
// (in which case `closed` marks that the connection is no longer reusable).
static bool read_response(socket::Socket *sock, std::string &raw, bool &closed) {
  char buf[512];
  closed = false;

  while (raw.find("\r\n\r\n") == std::string::npos) {
    ssize_t n = sock->read(buf, sizeof(buf));
    if (n <= 0) {
      closed = true;
      return false;
    }
    raw.append(buf, static_cast<size_t>(n));
  }

  size_t header_end = raw.find("\r\n\r\n");
  int content_length = -1;
  bool chunked = false;

  size_t pos = 0;
  while (pos < header_end) {
    size_t eol = raw.find("\r\n", pos);
    if (eol == std::string::npos || eol > header_end) {
      eol = header_end;
    }
    std::string line = raw.substr(pos, eol - pos);
    size_t colon = line.find(':');
    if (colon != std::string::npos) {
      std::string name = http_lower(line.substr(0, colon));
      std::string value = line.substr(colon + 1);
      size_t vs = value.find_first_not_of(" \t");
      if (vs != std::string::npos) {
        value = value.substr(vs);
      }
      if (name == "content-length") {
        content_length = std::atoi(value.c_str());
      } else if (name == "transfer-encoding" && value.find("chunked") != std::string::npos) {
        chunked = true;
      }
    }
    pos = eol + 2;
  }

  if (chunked) {
    while (raw.find("\r\n0\r\n\r\n", header_end + 4) == std::string::npos) {
      ssize_t n = sock->read(buf, sizeof(buf));
      if (n <= 0) {
        closed = true;
        break;
      }
      raw.append(buf, static_cast<size_t>(n));
    }
  } else if (content_length >= 0) {
    size_t want = header_end + 4 + static_cast<size_t>(content_length);
    while (raw.size() < want) {
      ssize_t n = sock->read(buf, sizeof(buf));
      if (n <= 0) {
        closed = true;
        break;
      }
      raw.append(buf, static_cast<size_t>(n));
    }
  } else {
    // No Content-Length: read until the connection closes.
    for (;;) {
      ssize_t n = sock->read(buf, sizeof(buf));
      if (n <= 0) {
        closed = true;
        break;
      }
      raw.append(buf, static_cast<size_t>(n));
    }
  }
  return true;
}

bool EsphomeTransport::exchange_once(const std::string &request, std::string &raw) {
  size_t sent = 0;
  while (sent < request.size()) {
    ssize_t n = this->sock_->send(request.data() + sent, request.size() - sent, 0);
    if (n < 0) {
      return false;
    }
    sent += static_cast<size_t>(n);
  }

  bool closed = false;
  read_response(this->sock_.get(), raw, closed);
  if (closed) {
    this->sock_.reset();
  }
  return !raw.empty();
}

TapoTransport::Response EsphomeTransport::post(const std::string &path, const std::string &body,
                                               const std::string &cookie) {
  TapoTransport::Response response;

  if (!this->sock_ && !this->open_socket()) {
    response.status = -1;
    return response;
  }

  // No "Connection: close": keep-alive so the KLAP session stays on the same
  // TCP connection.
  std::string request = "POST " + path + " HTTP/1.1\r\nHost: " + this->host_ + "\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\n";
  if (!cookie.empty()) {
    request += "Cookie: " + cookie + "\r\n";
  }
  request += "\r\n";
  request += body;

  std::string raw;
  bool ok = this->exchange_once(request, raw);

  if (!ok && this->sock_ == nullptr) {
    // The connection died before a response: reconnect and retry once.
    if (this->open_socket()) {
      raw.clear();
      ok = this->exchange_once(request, raw);
    }
  }

  if (!ok) {
    ESP_LOGW(TAG, "Request got no response (%s)", path.c_str());
    response.status = -1;
    return response;
  }

  return parse_http_response(raw);
}

}  // namespace tapo
}  // namespace esphome
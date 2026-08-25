#include "tapo_transport_posix.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <utility>

#include "tapo_http.h"

namespace esphome {
namespace tapo {

PosixTransport::PosixTransport(std::string host, uint16_t port, int timeout_ms)
    : host_(std::move(host)), port_(port), timeout_ms_(timeout_ms) {}

PosixTransport::~PosixTransport() { this->close_socket(); }

bool PosixTransport::open_socket() {
  struct addrinfo hints = {};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = nullptr;
  std::string portstr = std::to_string(this->port_);
  if (getaddrinfo(this->host_.c_str(), portstr.c_str(), &hints, &res) != 0 || res == nullptr) {
    return false;
  }

  int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (fd < 0) {
    freeaddrinfo(res);
    return false;
  }

  struct timeval tv;
  tv.tv_sec = this->timeout_ms_ / 1000;
  tv.tv_usec = (this->timeout_ms_ % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
    close(fd);
    freeaddrinfo(res);
    return false;
  }
  freeaddrinfo(res);
  this->fd_ = fd;
  return true;
}

void PosixTransport::close_socket() {
  if (this->fd_ >= 0) {
    close(this->fd_);
    this->fd_ = -1;
  }
}

static std::string http_lower(std::string s) {
  for (auto &c : s) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return s;
}

static bool read_response(int fd, std::string &raw, bool &closed) {
  char buf[4096];
  closed = false;

  while (raw.find("\r\n\r\n") == std::string::npos) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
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
      ssize_t n = recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) {
        closed = true;
        break;
      }
      raw.append(buf, static_cast<size_t>(n));
    }
  } else if (content_length >= 0) {
    size_t want = header_end + 4 + static_cast<size_t>(content_length);
    while (raw.size() < want) {
      ssize_t n = recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) {
        closed = true;
        break;
      }
      raw.append(buf, static_cast<size_t>(n));
    }
  } else {
    for (;;) {
      ssize_t n = recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) {
        closed = true;
        break;
      }
      raw.append(buf, static_cast<size_t>(n));
    }
  }
  return true;
}

TapoTransport::Response PosixTransport::post(const std::string &path, const std::string &body,
                                             const std::string &cookie) {
  TapoTransport::Response response;

  if (this->fd_ < 0 && !this->open_socket()) {
    response.status = -1;
    return response;
  }

  std::string request = "POST " + path + " HTTP/1.1\r\nHost: " + this->host_ + "\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\n";
  if (!cookie.empty()) {
    request += "Cookie: " + cookie + "\r\n";
  }
  request += "\r\n";
  request += body;

  auto exchange = [&](int fd) {
    size_t sent = 0;
    while (sent < request.size()) {
      ssize_t n = send(fd, request.data() + sent, request.size() - sent, 0);
      if (n <= 0) {
        return std::string();
      }
      sent += static_cast<size_t>(n);
    }
    std::string raw;
    bool closed = false;
    read_response(fd, raw, closed);
    if (closed) {
      this->close_socket();
    }
    return raw;
  };

  std::string raw = exchange(this->fd_);
  if (raw.empty() && this->fd_ == -1) {
    // The connection died before a response: reconnect and retry once.
    if (this->open_socket()) {
      raw = exchange(this->fd_);
    }
  }

  if (raw.empty()) {
    response.status = -1;
    return response;
  }

  return parse_http_response(raw);
}

}  // namespace tapo
}  // namespace esphome
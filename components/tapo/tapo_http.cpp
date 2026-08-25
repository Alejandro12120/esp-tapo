#include "tapo_http.h"

#include <cstdlib>
#include <string>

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

TapoTransport::Response parse_http_response(const std::string &raw) {
  TapoTransport::Response response;

  size_t header_end = raw.find("\r\n\r\n");
  if (header_end == std::string::npos) {
    response.status = -1;
    return response;
  }
  std::string header = raw.substr(0, header_end);
  std::string body_raw = raw.substr(header_end + 4);

  // Status line: "HTTP/1.1 200 OK"
  if (header.rfind("HTTP/", 0) == 0) {
    size_t sp1 = header.find(' ');
    size_t sp2 = header.find(' ', sp1 + 1);
    if (sp1 != std::string::npos && sp2 != std::string::npos) {
      response.status = std::atoi(header.substr(sp1 + 1, sp2 - sp1 - 1).c_str());
    }
  }

  int content_length = -1;
  bool chunked = false;
  std::string set_cookie;

  size_t pos = 0;
  while (pos < header.size()) {
    size_t eol = header.find("\r\n", pos);
    if (eol == std::string::npos) {
      eol = header.size();
    }
    std::string line = header.substr(pos, eol - pos);
    pos = eol + 2;

    size_t colon = line.find(':');
    if (colon == std::string::npos) {
      continue;
    }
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
    } else if (name == "set-cookie") {
      // The device may send several Set-Cookie headers (e.g. TP_SESSIONID and
      // TIMEOUT). Accumulate them all so the client can find TP_SESSIONID.
      set_cookie += value + "; ";
    }
  }

  std::string body_out;
  if (chunked) {
    size_t i = 0;
    while (i < body_raw.size()) {
      size_t crlf = body_raw.find("\r\n", i);
      if (crlf == std::string::npos) {
        break;
      }
      size_t chunk_len = static_cast<size_t>(strtoul(body_raw.substr(i, crlf - i).c_str(), nullptr, 16));
      if (chunk_len == 0) {
        break;  // last chunk
      }
      if (crlf + 2 + chunk_len > body_raw.size()) {
        break;
      }
      body_out.append(body_raw, crlf + 2, chunk_len);
      i = crlf + 2 + chunk_len + 2;
    }
  } else if (content_length >= 0) {
    body_out = body_raw.substr(0, static_cast<size_t>(content_length));
  } else {
    body_out = body_raw;
  }

  response.body = body_out;
  response.set_cookie = set_cookie;
  return response;
}

}  // namespace tapo
}  // namespace esphome

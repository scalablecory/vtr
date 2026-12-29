// What is asked for, again and again: a page of a server, and what goes with each request.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace load {

// What the requests speak, by TLS or without. HTTP/2 without it (h2c) begins at once, as the server
// is known to speak it (RFC 9113 3.3). HTTP/3 has TLS always, in QUIC.
enum class protocol : std::uint8_t { http1, http2, http3 };

// "HTTP/1.1", "HTTP/2", "HTTP/3".
[[nodiscard]] constexpr std::string_view name_of(protocol one) noexcept {
  switch (one) {
  case protocol::http2:
    return "HTTP/2";
  case protocol::http3:
    return "HTTP/3";
  default:
    return "HTTP/1.1";
  }
}

// A header field of a request.
struct header {
  std::string name, value;
};

// Where the requests go, taken apart from an address as a browser has it, and what they carry.
struct target {
  std::string host; // a name, or an address without brackets
  std::uint16_t port = 80;
  bool secure = false;         // https: TLS 1.3
  std::string authority;       // host and port as in the Host field
  std::string path = "/";      // with the query
  std::vector<header> headers; // beside the Host field

  // The whole address, as a browser shows it.
  [[nodiscard]] std::string address() const {
    return (secure ? "https://" : "http://") + authority + path;
  }
  // The bytes of one request of HTTP/1.1.
  [[nodiscard]] std::string request() const {
    std::string out = "GET " + path + " HTTP/1.1\r\nHost: " + authority + "\r\n";
    for (const header& each : headers)
      out += each.name + ": " + each.value + "\r\n";
    return out + "\r\n";
  }
};

} // namespace load

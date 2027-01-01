// An HTTP/1.1 answer as the bytes that a client got, looked at from their beginning: slow, and
// plain. For the tests of rooms (rooms_twin.hpp, rooms_over.hpp).
#pragma once

#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

namespace {

// One request's answer, as the client has it so far, with the bytes of its connection.
struct answer_bytes {
  int status = 0;
  int heads = 0; // head and trailer sections
  bool ended = false;
  bool reset = false;  // it ended, and not as a whole response
  bool closed = false; // the server closed the connection
  bool broken = false; // the connection ended with a reset
  std::string got, length, trailers;

  std::string raw;
  bool head = false;  // of a HEAD
  int continues = 0;  // `100 Continue`s in front of it
  std::string behind; // what follows a whole answer: the next one's, with looked_at()
  static answer_bytes looked_at(std::string raw) {
    answer_bytes one;
    one.raw = std::move(raw);
    one.look();
    return one;
  }

  // Looks at all that came, and sets the rest.
  void look() {
    for (; raw.starts_with("HTTP/1.1 100 Continue\r\n\r\n"); ++continues)
      raw.erase(0, 25);
    const std::size_t at = raw.find("\r\n\r\n");
    heads = at == std::string::npos ? 0 : 1;
    if (heads == 0)
      return settle(false);
    const std::string_view top = std::string_view(raw).substr(0, at + 2);
    status = std::atoi(raw.c_str() + 9);
    length = field(top, "\r\nContent-Length: ");
    const bool chunked = field(top, "\r\nTransfer-Encoding: ") == "chunked";
    std::string_view rest = std::string_view(raw).substr(at + 4);
    if (head || status == 204 || status == 304) {
      behind = rest;
      return settle(true);
    }
    if (!chunked && !length.empty()) {
      const std::size_t size = std::strtoull(length.c_str(), nullptr, 10);
      got = rest.substr(0, size);
      if (rest.size() >= size)
        behind = rest.substr(size);
      return settle(rest.size() >= size);
    }
    if (!chunked) { // the close ends it
      got = rest;
      return settle(closed && !broken);
    }
    got.clear();
    for (;;) {
      const std::size_t line = rest.find("\r\n");
      if (line == std::string_view::npos)
        return settle(false);
      const std::size_t size =
          std::strtoull(std::string(rest.substr(0, line)).c_str(), nullptr, 16);
      rest.remove_prefix(line + 2);
      if (size == 0)
        break;
      got += rest.substr(0, size);
      if (rest.size() < size + 2)
        return settle(false);
      rest.remove_prefix(size + 2);
    }
    trailers.clear();
    while (!rest.starts_with("\r\n")) {
      const std::size_t line = rest.find("\r\n");
      if (line == std::string_view::npos)
        return settle(false);
      trailers += std::string(rest.substr(0, line)) + "\n";
      rest.remove_prefix(line + 2);
    }
    heads = trailers.empty() ? 1 : 2;
    behind = rest.substr(2);
    settle(true);
  }

private:
  static std::string field(std::string_view top, std::string_view name) {
    const std::size_t at = top.find(name);
    if (at == std::string_view::npos)
      return {};
    const std::string_view value = top.substr(at + name.size());
    return std::string(value.substr(0, value.find("\r\n")));
  }
  void settle(bool whole) noexcept {
    ended = whole || closed;
    reset = ended && !whole;
  }
};

} // namespace

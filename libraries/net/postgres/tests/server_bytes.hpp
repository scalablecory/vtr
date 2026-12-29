// What a server says, byte by byte, for the tests of the layers without I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace server {

// The bytes of a message's body, put together piece by piece.
struct body {
  std::vector<std::byte> bytes;

  body& number(std::uint64_t value, int size) {
    for (int at = size - 1; at >= 0; --at)
      bytes.push_back(static_cast<std::byte>(value >> (8 * at)));
    return *this;
  }
  body& raw(std::string_view text) {
    for (const char c : text)
      bytes.push_back(static_cast<std::byte>(c));
    return *this;
  }
  body& text(std::string_view text) { return raw(text).number(0, 1); }
  operator std::span<const std::byte>() const { return bytes; }
};

struct column {
  std::string_view name;
  std::uint32_t type;
};
inline body row_description(std::initializer_list<column> columns) {
  body out;
  out.number(columns.size(), 2);
  for (const column& one : columns)
    out.text(one.name)
        .number(0, 4)
        .number(0, 2)
        .number(one.type, 4)
        .number(0, 2)
        .number(0, 4)
        .number(0, 2);
  return out;
}

// The binary form of an integer.
inline std::string whole(std::uint64_t value, int size) {
  body out;
  out.number(value, size);
  return {reinterpret_cast<const char*>(out.bytes.data()), out.bytes.size()};
}
inline body data_row(std::initializer_list<std::optional<std::string>> values) {
  body out;
  out.number(values.size(), 2);
  for (const auto& one : values) {
    if (one)
      out.number(one->size(), 4).raw(*one);
    else
      out.number(0xffff'ffff, 4);
  }
  return out;
}

} // namespace server

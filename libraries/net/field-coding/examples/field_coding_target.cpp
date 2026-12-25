// Writes a header with a name of its own for HTTP/2 and for HTTP/3, and reads one back.
#include <cstddef>
#include <print>
#include <span>
#include <string_view>
#include <vtr/field_coding/writer.hpp>

namespace fc = vtr::field_coding;

// HTTP/2 (RFC 7541, 6.2.2 and 6.2.3): 000sxxxx, where the number 0 says that the name follows
// as a text. A `secret` header is marked, so that no proxy on the way keeps it in its table.
// Empty: `room` is too small.
std::span<const std::byte> write_named(std::span<std::byte> room, std::string_view name,
                                       std::string_view value, bool secret) {
  fc::writer out(room);
  out.integer(0, 4, secret ? 0x10 : 0x00);
  out.string(name, {.lowercase = true});
  out.string(value);
  return out.written();
}

// HTTP/3 (RFC 9204, 4.5.6): 001shxxx, where the length of the name begins in the last 3 bits.
std::span<const std::byte> write_named_h3(std::span<std::byte> room, std::string_view name,
                                          std::string_view value, bool secret) {
  fc::writer out(room);
  out.string(name, {.prefix = 3, .bits = secret ? 0x30 : 0x20, .lowercase = true});
  out.string(value);
  return out.written();
}

void show(std::string_view what, std::span<const std::byte> bytes) {
  std::print("{}, {} bytes:", what, bytes.size());
  for (const std::byte b : bytes)
    std::print(" {:02x}", std::to_integer<unsigned>(b));
  std::println("");
}

int main() {
  std::byte room[64];
  show("HTTP/3", write_named_h3(room, "Custom-Key", "custom-value", false));
  show("no room", write_named(std::span(room).first(10), "Custom-Key", "custom-value", false));
  const auto sent = write_named(room, "Custom-Key", "custom-value", false);
  show("HTTP/2", sent);

  std::size_t at = 1; // behind the number 0
  char name_room[32], value_room[8];
  if (const auto name = fc::read_text(sent, at, name_room))
    std::println("name: {}", *name);
  if (const auto value = fc::read_text(sent, at, value_room); !value)
    std::println("value: {}", fc::describe(value.error())); // 12 characters, room for 8
}

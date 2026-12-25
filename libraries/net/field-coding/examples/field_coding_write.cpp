// Writes headers for HTTP/2 and HTTP/3, one of them already while it is compiled.
#include <array>
#include <cstddef>
#include <cstdint>
#include <print>
#include <span>
#include <string_view>
#include <vtr/field_coding/writer.hpp>

namespace fc = vtr::field_coding;

// guide: http2
// Writes a header for HTTP/2 whose name is in appendix A of RFC 7541, as number `name`, 1 to
// 61. A `secret` one is marked, so that no proxy on the way keeps it in its table.
// Empty: `room` is too small.
std::span<const std::byte> write_known(std::span<std::byte> room, std::uint32_t name,
                                       std::string_view value, bool secret) {
  fc::writer out(room);
  out.integer(name, 4, secret ? 0x10 : 0x00); // 000sxxxx: the number in the last 4 bits
  out.string(value);
  return out.written();
}

// The same for any other name. Number 0 says that the name follows as a text.
std::span<const std::byte> write_named(std::span<std::byte> room, std::string_view name,
                                       std::string_view value, bool secret) {
  fc::writer out(room);
  out.integer(0, 4, secret ? 0x10 : 0x00);
  out.string(name, {.lowercase = true});
  out.string(value);
  return out.written();
}
// guide: end

// guide: http3
// Writes a header with a name of its own for HTTP/3 (RFC 9204, 4.5.6): 001shxxx, where the
// length of the name begins in the last 3 bits.
std::span<const std::byte> write_named_h3(std::span<std::byte> room, std::string_view name,
                                          std::string_view value, bool secret) {
  fc::writer out(room);
  out.string(name, {.prefix = 3, .bits = secret ? 0x30 : 0x20, .lowercase = true});
  out.string(value);
  return out.written();
}
// guide: end

// guide: constant
constexpr auto write_server = [](std::span<std::byte> room) {
  fc::writer out(room);
  out.integer(54, 4); // HTTP/2's number for "server"
  out.string("vtr");
  return out.needed();
};
constexpr auto server_header = [] {
  std::array<std::byte, write_server({})> out{};
  write_server(out);
  return out;
}();
// guide: end

// guide: show
void show(std::string_view what, std::span<const std::byte> bytes) {
  std::print("{}, {} bytes:", what, bytes.size());
  for (const std::byte b : bytes)
    std::print(" {:02x}", std::to_integer<unsigned>(b));
  std::println("");
}

int main() {
  std::byte room[64];
  constexpr std::uint32_t date = 33, authorization = 23;
  show("date", write_known(room, date, "Mon, 21 Oct 2013 20:13:21 GMT", false));
  show("authorization",
       write_known(room, authorization, "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==", true));
  show("custom-key", write_named(room, "Custom-Key", "custom-value", false));
  show("the same for HTTP/3", write_named_h3(room, "Custom-Key", "custom-value", false));
  show("server", server_header);
  show("no room", write_named(std::span(room).first(10), "Custom-Key", "custom-value", false));
}
// guide: end

// Writes headers for HTTP/2 and HTTP/3, one of them already while it is compiled.
#include <array>
#include <cstddef>
#include <cstdint>
#include <print>
#include <span>
#include <string_view>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

namespace fc = vtr::field_coding;

// guide: http2
// Writes a header for HTTP/2 whose name is in appendix A of RFC 7541, as number `name`, 1 to
// 61. A `secret` one is marked, so that no proxy on the way keeps it in its table.
// Empty: `out` is too small.
std::span<std::byte> write_known(std::span<std::byte> out, std::uint32_t name,
                                 std::string_view value, bool secret) {
  constexpr int prefix = 4; // 000sxxxx: the number of the name in the last 4 bits
  if (fc::integer_size(name, prefix) + fc::string_size(value) > out.size())
    return {};
  std::size_t n = fc::encode_integer(out.data(), name, prefix, secret ? 0x10 : 0x00);
  n += fc::encode_string(out.data() + n, value);
  return out.first(n);
}

// The same for any other name. Number 0 says that the name follows as a text.
std::span<std::byte> write_named(std::span<std::byte> out, std::string_view name,
                                 std::string_view value, bool secret) {
  if (1 + fc::string_size(name, true) + fc::string_size(value) > out.size())
    return {};
  out[0] = secret ? std::byte{0x10} : std::byte{0x00};
  std::size_t n = 1;
  n += fc::encode_string(out.data() + n, name, true); // true: in small letters
  n += fc::encode_string(out.data() + n, value);
  return out.first(n);
}
// guide: end

// guide: http3
// Writes a header with a name of its own for HTTP/3 (RFC 9204, 4.5.6).
std::span<std::byte> write_named_h3(std::span<std::byte> out, std::string_view name,
                                    std::string_view value, bool secret) {
  if (fc::string_size<3>(name, true) + fc::string_size(value) > out.size())
    return {};
  std::size_t n = fc::encode_string<3>(out.data(), name, true);
  out[0] |= secret ? std::byte{0x30} : std::byte{0x20}; // 001shxxx
  n += fc::encode_string(out.data() + n, value);
  return out.first(n);
}
// guide: end

// guide: constant
constexpr std::string_view server = "vtr";
constexpr std::uint32_t server_name = 54; // HTTP/2's number for "server"
constexpr auto server_header = [] {
  std::array<std::byte, fc::integer_size(server_name, 4) + fc::string_size(server)> out{};
  const std::size_t n = fc::encode_integer(out.data(), server_name, 4, 0x00);
  fc::encode_string(out.data() + n, server);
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

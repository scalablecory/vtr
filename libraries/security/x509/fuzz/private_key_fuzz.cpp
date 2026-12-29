// Fuzzes read_p256_key and read_pem_chain with a file that somebody was given. The input is read
// as a text: a refusal names a line that the text has, and leaves the key's place as it was; a
// chain that is read is what read_pem reads from the same text. Then the input is taken as a
// key's bytes and written as PEM, in the form that its first byte chooses: a key that is read is
// 32 of its bytes.
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vtr/x509/pem.hpp>
#include <vtr/x509/pem_chain.hpp>
#include <vtr/x509/private_key.hpp>

namespace {

using namespace vtr::x509;

void require(bool holds) {
  if (!holds)
    __builtin_trap();
}

bool has_line(std::string_view text, std::size_t line) {
  const auto ends = std::ranges::count(text, '\n') + std::ranges::count(text, '\r');
  return line >= 1 && line <= 1 + static_cast<std::size_t>(ends);
}

// Whether a key was read, into `out`.
bool key(std::string_view text, std::array<std::byte, 32>& out) {
  out.fill(std::byte{0x5a});
  const auto untouched = out;
  const auto read = read_p256_key(text, out);
  if (!read)
    require(out == untouched && has_line(text, read.error().line) &&
            describe(read.error()) != "unknown");
  return read.has_value();
}

void chain(std::string_view text) {
  constexpr std::size_t room_size = 4096, most = 3;
  const std::unique_ptr<std::byte[]> room(new std::byte[room_size]);
  const std::unique_ptr<bytes[]> places(new bytes[most]);
  const auto read = read_pem_chain(text, {room.get(), room_size}, {places.get(), most});
  const auto list = read_pem(text);
  if (!read) {
    require(has_line(text, read.error().line));
    require(read.error().why == pem_refusal::no_chain_room || !list);
    return;
  }
  require(list && *read == list->encoded().size());
  for (std::size_t i = 0; i < *read; ++i)
    require(der::equal(places[i], list->encoded()[i]));
}

std::string write(std::string_view label, bytes der) {
  constexpr std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out = "-----BEGIN " + std::string(label) + "-----\n";
  for (std::size_t i = 0; i < der.size(); i += 3) {
    unsigned three = 0;
    for (std::size_t j = 0; j < 3; ++j)
      three = (three << 8) | (i + j < der.size() ? std::to_integer<unsigned>(der[i + j]) : 0);
    for (std::size_t j = 0; j < 4; ++j)
      out += i + j > der.size() ? '=' : digits[(three >> (18 - 6 * j)) & 63];
  }
  return out + "\n-----END " + std::string(label) + "-----\n";
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const auto in = std::as_bytes(std::span(data, size));
  std::array<std::byte, 32> out;
  (void)key(der::as_chars(in), out);
  chain(der::as_chars(in));

  const bytes der = in.subspan(1);
  if (key(write(data[0] % 2 == 0 ? "PRIVATE KEY" : "EC PRIVATE KEY", der), out))
    require(!std::ranges::search(der, out).empty());
  return 0;
}

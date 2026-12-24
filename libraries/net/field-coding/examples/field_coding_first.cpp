// Reads the headers of an HTTP/2 request out of the 17 bytes that they are on the wire.
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <print>
#include <span>
#include <string_view>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>

namespace fc = vtr::field_coding;

struct header {
  std::string_view name, value;
};

// The first of the 61 headers that both sides know by number, from 1 (RFC 7541, appendix A).
constexpr header known[] = {
    {":authority", ""},       {":method", "GET"},  {":method", "POST"},  {":path", "/"},
    {":path", "/index.html"}, {":scheme", "http"}, {":scheme", "https"},
};

// Prints each header. false: the bytes are broken, or use what this small reader leaves out.
bool print_headers(std::span<const std::byte> in) {
  std::size_t at = 0;
  while (at < in.size()) {
    const auto first = std::to_integer<unsigned>(in[at]);
    const bool whole = (first & 0x80) != 0; // 1xxxxxxx: the number of a name and a value
    if (!whole && (first & 0x40) == 0)      // 01xxxxxx: the number of a name, then a value
      return false;
    const auto number = fc::decode_integer(in.subspan(at), whole ? 7 : 6);
    if (!number || number->value == 0 || number->value > std::size(known))
      return false;
    at += number->used;
    const header& found = known[number->value - 1];
    if (whole) {
      std::println("{} = {}", found.name, found.value);
      continue;
    }
    const auto sent = fc::read_string(in, at); // moves `at` behind it
    if (!sent)
      return false;
    char text[256];
    const auto size = fc::decode_string(*sent, text);
    if (!size || *size > sizeof text)
      return false;
    const std::string_view value(text, *size);
    if (std::ranges::any_of(value, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
      return false; // a line break or the like, which could forge a line
    std::println("{} = {}", found.name, value);
  }
  return true;
}

int main() {
  constexpr unsigned char captured[] = {0x82, 0x86, 0x84, 0x41, 0x8c, 0xf1, 0xe3, 0xc2, 0xe5,
                                        0xf2, 0x3a, 0x6b, 0xa0, 0xab, 0x90, 0xf4, 0xff};
  const auto request = std::as_bytes(std::span(captured));
  if (!print_headers(request))
    return 1;
  std::println("\nthe first 10 bytes of it:");
  if (!print_headers(request.first(10)))
    std::println("broken");
}

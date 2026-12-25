// Fuzzes text_reader. The input is lines, cut at the bytes 0x80 to 0xff: a piece that begins
// with a letter gets its ends, a right checksum included, which a fuzzer does not guess;
// any other is fed as it is. What the reader takes must be, written by the library again,
// the line that came, and its moments and errors must be numbers.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/hatproto/text_reader.hpp>

using namespace vtr;

namespace {
template <class T>
void check(const T& value, std::string_view body) {
  std::array<char, 128> out{};
  const auto size = hatproto::format_sentence(out, value);
  if (!size || std::string_view(out.data(), *size).substr(1, *size - 6) != body)
    __builtin_trap();
}

bool feed(hatproto::text_reader& hat, std::string_view text) {
  bool news = false;
  for (const char c : text)
    news = hat.feed(c);
  return news;
}

void line(hatproto::text_reader& hat, std::string_view body) {
  const unsigned sum = nmea::checksum(body);
  constexpr std::string_view hex = "0123456789ABCDEF";
  const std::array<char, 4> end{'*', hex[sum >> 4], hex[sum & 15], '\n'};
  feed(hat, "\n$");
  feed(hat, body);
  if (!feed(hat, std::string_view(end.data(), end.size())))
    return;
  // A '$' within the piece began another line, whose checksum can fit too ("Ea$" sums to 0).
  body.remove_prefix(body.rfind('$') + 1);
  if (const auto* second = hat.as<hatproto::pvtrt>()) {
    check(*second, body);
    const auto utc = second->utc();
    if (utc.posix < 946'684'800 || utc.posix > 253'402'300'799 || // 2000 to 9999
        (second->good_to() && !(second->good_to()->ns() >= 0 && second->good_to()->ns() < 2e7)))
      __builtin_trap();
  } else if (const auto* state = hat.as<hatproto::pvtrs>()) {
    check(*state, body);
  } else if (const auto* clock = hat.as<hatproto::pvtrx>()) {
    check(*clock, body);
  } else if (const auto* answer = hat.as<hatproto::command>()) {
    std::array<char, 300> out{};
    const auto size = hatproto::format_command(out, answer->name,
                                               std::span(answer->args.data(), answer->arg_count));
    // Up to a line's length: the reader takes an answer of up to 254 characters.
    if (size ? std::string_view(out.data(), *size).substr(1, *size - 6) != body
             : size.error() != hatproto::error::too_long)
      __builtin_trap();
  } else {
    __builtin_trap();
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  hatproto::text_reader hat;
  const std::string_view in(reinterpret_cast<const char*>(data), size);
  std::size_t from = 0;
  for (std::size_t i = 0; i <= size; ++i) {
    if (i < size && data[i] < 0x80)
      continue;
    const std::string_view piece = in.substr(from, i - from);
    from = i + 1;
    if (!piece.empty() && piece[0] >= 'A' && piece[0] <= 'Z')
      line(hat, piece);
    else
      feed(hat, piece);
  }
  return 0;
}

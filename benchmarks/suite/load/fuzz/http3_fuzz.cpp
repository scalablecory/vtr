// Fuzzes what a server says on the streams of HTTP/3: the answer on a request's stream, and the
// server's own streams. Either is judged the same when it comes in one piece and when it comes in
// three.
//
// Input: bytes 0 and 1 pick the two cuts, and byte 2 what the rest is: even, the bytes of an
// answer (the right one is a 200 with "hello"); odd, pieces of the server's streams, each of a
// stream (its lowest three bits; the highest bit ends the stream behind the piece), a length and so
// many bytes, of which the last piece may have fewer.
#include "../http3_reader.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace {

using bytes = std::span<const std::byte>;

// Calls `take` with a copy of exactly this size, so that a read past its end is seen.
template <class Take>
auto copied(bytes piece, Take&& take) {
  const auto own = std::make_unique<std::byte[]>(piece.size());
  std::copy(piece.begin(), piece.end(), own.get());
  return take(bytes(own.get(), piece.size()));
}

struct heard {
  load::http3_error wrong = load::http3_error::no_error;
  bool bad = false, begun = false, whole = false, in_frame = false;
  int verdict = -1;
  std::uint16_t status = 0;
  std::string content;
  bool operator==(const heard&) const = default;
};

heard answer(bytes all, std::size_t first, std::size_t second) {
  static load::http3_fields fields;
  const load::right_answer right{.status = 200, .content = "hello"};
  load::http3_answer one;
  heard out;
  for (const bytes piece :
       {all.first(first), all.subspan(first, second - first), all.subspan(second)}) {
    out.wrong =
        copied(piece, [&](bytes own) { return one.feed(own, right, &out.content, fields); });
    if (out.wrong != load::http3_error::no_error)
      break;
  }
  out.bad = one.bad();
  out.begun = one.begun();
  if (out.wrong != load::http3_error::no_error || out.bad)
    return out;
  out.in_frame = one.in_frame();
  out.whole = one.whole();
  if (out.begun) {
    out.verdict = static_cast<int>(one.judge(right));
    out.status = one.status();
  }
  return out;
}

struct told {
  load::http3_error wrong = load::http3_error::no_error;
  std::optional<std::uint64_t> goaway;
  bool operator==(const told&) const = default;
};

// Each piece whole, or in two, of which the first has `cut` of 255 parts.
told streams(bytes all, std::size_t cut) {
  load::http3_server_streams theirs;
  told out;
  while (all.size() >= 2 && out.wrong == load::http3_error::no_error) {
    const auto which = std::to_integer<std::uint64_t>(all[0]);
    const std::size_t length = std::min(std::to_integer<std::size_t>(all[1]), all.size() - 2);
    const bytes piece = all.subspan(2, length);
    all = all.subspan(2 + length);
    const std::uint64_t id = (which & 7) * 4 + 3;
    const std::size_t first = cut * length / 255;
    for (const bytes part : {piece.first(first), piece.subspan(first)}) {
      out.wrong = copied(part, [&](bytes own) { return theirs.feed(id, own); });
      if (out.wrong != load::http3_error::no_error)
        break;
    }
    if (out.wrong == load::http3_error::no_error && (which & 0x80) != 0)
      out.wrong = theirs.ended(id);
  }
  if (out.wrong == load::http3_error::no_error)
    out.goaway = theirs.goaway();
  return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 4 || size > 40'000)
    return 0;
  const bytes all = std::as_bytes(std::span(data, size)).subspan(3);
  if (data[2] % 2 != 0) {
    if (streams(all, 255) != streams(all, data[0]))
      __builtin_trap();
    return 0;
  }
  const std::size_t one = data[0] * all.size() / 255;
  const std::size_t other = data[1] * all.size() / 255;
  if (answer(all, all.size(), all.size()) !=
      answer(all, std::min(one, other), std::max(one, other)))
    __builtin_trap();
  return 0;
}

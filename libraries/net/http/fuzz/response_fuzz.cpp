// Fuzzes the response parser (fed in two segments at a data-derived split, for a GET or a
// HEAD) and, for a chunked body, the decoder and the trailer parser, as the client uses
// them: trailer bytes collected over the calls, then parsed.
//
// Input: byte 0 picks the split, byte 1 holds flags (bit 0: the request was HEAD; bit 1:
// LF becomes CR LF, so seeds can be written as plain text; bit 2: feed_unfolding, as the
// client calls it, which rewrites obs-folds in place), the message follows.
#include <cstdint>
#include <cstring>
#include <string>
#include <vtr/http/parser.hpp>
#include <vtr/http/testing/entries.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t in_size) {
  static char buf[1 << 17];
  if (in_size > (sizeof buf) / 2 || in_size < 3)
    return 0;
  const bool head_request = (data[1] & 1) != 0;
  const bool crlf = (data[1] & 2) != 0;
  std::size_t size = 0;
  for (std::size_t i = 2; i < in_size; ++i) {
    if (crlf && data[i] == '\n' && (i == 2 || data[i - 1] != '\r'))
      buf[size++] = '\r';
    buf[size++] = static_cast<char>(data[i]);
  }
  if (size == 0)
    return 0;
  vtr::http::limits lim;
  lim.max_head = 4096;
  vtr::http::response_parser p;
  vtr::http::response_head h;
  static vtr::http::testing::entries<> head_entries, trailer_entries;
  const bool unfolding = (data[1] & 4) != 0;
  const auto feed = [&](std::size_t n) {
    return unfolding ? p.feed_unfolding({buf, n}, lim, head_request, h, head_entries)
                     : p.feed(std::span<const char>{buf, n}, lim, head_request, h, head_entries);
  };
  const std::size_t split = data[0] % size;
  auto st = feed(split);
  if (st == vtr::http::head_state::incomplete)
    st = feed(size);
  if (st != vtr::http::head_state::complete)
    return 0;
  if (p.head_size() > size || h.status < 100 || h.status > 999 ||
      p.head_size() + std::size_t{h.field_count} * vtr::http::field_entry_bytes > lim.max_head)
    __builtin_trap();
  for (const auto& f : h.all_fields()) // unfolded or refused: no CR or LF left
    for (const char c : f.value)
      if (c == '\r' || c == '\n')
        __builtin_trap();
  if (head_request && h.body != vtr::http::response_framing::none)
    __builtin_trap();
  if (h.body == vtr::http::response_framing::length &&
      (h.content_length == 0 || h.content_length > lim.max_body))
    __builtin_trap();
  (void)h.find("content-type");
  if (h.body == vtr::http::response_framing::chunked) {
    vtr::http::chunked_decoder d;
    std::string trailers;
    std::size_t at = p.head_size();
    const std::size_t mid = at + (size - at) / 2;
    bool done = false;
    for (std::size_t end : {mid, size}) {
      auto r = d.feed({buf + at, end - at}, lim);
      if (r.consumed > end - at || r.produced > r.consumed)
        __builtin_trap();
      if (r.trailer_size) {
        if (r.trailer_from < r.produced || r.trailer_from + r.trailer_size > end - at)
          __builtin_trap();
        trailers.append(buf + at + r.trailer_from, r.trailer_size);
      }
      at += r.consumed;
      if (r.failed)
        return 0;
      if (r.done) {
        done = true;
        break;
      }
    }
    if (done) {
      vtr::http::parse_error err;
      // The client unfolds them in place when it unfolds the head.
      const bool ok =
          unfolding
              ? vtr::http::parse_response_trailers_unfolding(trailers, lim, h, trailer_entries, err)
              : vtr::http::parse_response_trailers(trailers, lim, h, trailer_entries, err);
      if (ok) {
        if (trailers.size() + std::size_t{h.trailer_count} * vtr::http::field_entry_bytes >
            lim.max_trailer)
          __builtin_trap();
        for (const auto& f : h.trailers())
          if (f.value.find_first_of("\r\n") != std::string_view::npos)
            __builtin_trap(); // unfolded or refused: no CR or LF left
        (void)h.find_trailer("x");
      }
    }
  }
  return 0;
}

// The chunked decoder alone: the input is split into segments at data-derived points and
// fed as a connection would (unconsumed bytes offered again with the next segment). The
// decoded output and trailer section must not depend on the segmentation, and the
// decoder's accounting must stay within its input.
#include <cstdint>
#include <cstring>
#include <string>
#include <vtr/http/parser.hpp>
#include <vtr/http/testing/entries.hpp>

using namespace vtr::http;

namespace {
struct outcome {
  std::string body, trailer;
  bool done = false, failed = false;
  std::uint16_t status = 0;
  std::size_t consumed = 0;
};

outcome decode(const std::string& in, std::size_t step, const limits& lim) {
  outcome o;
  chunked_decoder d;
  std::string buf; // unconsumed input
  std::size_t at = 0;
  while (!o.done && !o.failed) {
    if (at < in.size()) {
      const std::size_t n = std::min(step, in.size() - at);
      buf.append(in, at, n);
      at += n;
    } else if (buf.empty()) {
      break;
    }
    auto r = d.feed({buf.data(), buf.size()}, lim);
    if (r.consumed > buf.size() || r.produced > r.consumed ||
        (r.trailer_size && r.trailer_from + r.trailer_size > r.consumed) ||
        (r.trailer_size && r.trailer_from < r.produced))
      __builtin_trap();
    o.body.append(buf, 0, r.produced);
    if (r.trailer_size)
      o.trailer.append(buf, r.trailer_from, r.trailer_size);
    o.consumed += r.consumed;
    buf.erase(0, r.consumed);
    o.done = r.done;
    o.failed = r.failed;
    if (r.failed)
      o.status = d.error().status;
    if (!r.done && !r.failed && r.consumed == 0 && at >= in.size())
      break; // needs more input than there is
  }
  if (o.body.size() > lim.max_body || d.total() != o.body.size())
    __builtin_trap();
  return o;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1 || size > 1 << 14)
    return 0;
  const std::string in(reinterpret_cast<const char*>(data) + 1, size - 1);
  limits lim;
  lim.max_body = 4096;
  lim.max_trailer = 512;
  const outcome whole = decode(in, in.size() + 1, lim);
  const outcome split = decode(in, 1 + data[0] % 7, lim);
  if (whole.done != split.done || whole.failed != split.failed)
    __builtin_trap();
  if (whole.done && (whole.body != split.body || whole.trailer != split.trailer ||
                     whole.consumed != split.consumed))
    __builtin_trap();
  if (whole.failed && whole.status != split.status)
    __builtin_trap();
  if (whole.done) {
    request_head h;
    parse_error e;
    static vtr::http::testing::entries<> entries;
    if (parse_trailers(whole.trailer, lim, h, entries, e) &&
        whole.trailer.size() + std::size_t{h.trailer_count} * field_entry_bytes > lim.max_trailer)
      __builtin_trap(); // the budget counts the section's bytes and an entry per field
  }
  return 0;
}

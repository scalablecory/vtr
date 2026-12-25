// Fuzzes the framer on a byte stream split at a data-derived point, every decoder on each
// sentence it accepts, and the writer: each accepted sentence is rebuilt from its address
// and fields, framed again and must come back identical.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/nmea/nmea.hpp>

namespace {
using namespace vtr::nmea;

void check_sentence(const sentence& s) {
  const auto p = parse(s);
  if (!p)
    return;
  (void)decode_rmc(*p);
  (void)decode_gga(*p);
  (void)decode_zda(*p);
  (void)decode_gsa(*p);
  (void)decode_gns(*p);
  (void)decode_gbs(*p);
  if (const auto g = decode_gsv(*p); g && g->count > 4)
    __builtin_trap();
  (void)decode_vtg(*p);
  (void)decode_gll(*p);
  (void)decode_gst(*p);
  if (const auto t = decode_txt(*p); t && !p->fields.text().ends_with(t->text))
    __builtin_trap();
  (void)decode_pstm_ppsdata(*p);
  (void)decode_pstm_utc(*p);
  (void)decode_pstm_poshold(*p);
  (void)decode_pstm_pps_reply(*p);
  if (const auto t = decode_rmc(*p); t && t->time && t->time->nanoseconds() >= 1'000'000'000u)
    __builtin_trap();

  // Round trip through the writer.
  std::array<char, 300> out{};
  writer w(out, s.start);
  w.address(p->address);
  field_cursor c(p->fields);
  for (std::size_t i = 0; i < p->fields.size(); ++i)
    w.field(c.next());
  const auto line = w.finish();
  if (!line)
    __builtin_trap(); // everything framed fits the writer's 300 bytes
  basic_framer<300> again;
  const auto r = again.feed(*line);
  // The sentence ends at the CR; the LF is consumed by the next feed.
  if (r.what != event::sentence || r.consumed != line->size() - 1 ||
      again.current().body != s.body || again.current().start != s.start)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::string_view in(reinterpret_cast<const char*>(data), size);
  const std::size_t split = data[0] % size;
  basic_framer<256> f(framer_config{.require_checksum = (data[0] & 0x80) == 0});
  std::uint64_t accepted = 0;
  std::uint64_t rejected = 0;
  for (std::string_view part : {in.substr(0, split), in.substr(split)}) {
    while (!part.empty()) {
      const feed_result r = f.feed(part);
      if (r.consumed == 0 || r.consumed > part.size())
        __builtin_trap();
      part.remove_prefix(r.consumed);
      if (r.what == event::sentence) {
        ++accepted;
        const sentence s = f.current();
        // The limit: 256 counted with CR LF, so 254 before them.
        if (s.body.size() + 1 + (s.has_checksum ? 3 : 0) > 254)
          __builtin_trap();
        if (!s.has_checksum && f.config().require_checksum)
          __builtin_trap();
        check_sentence(s);
      } else if (r.what == event::rejected) {
        ++rejected;
      }
    }
  }
  if (f.counters().sentences != accepted || f.counters().rejected() != rejected)
    __builtin_trap();
  return 0;
}

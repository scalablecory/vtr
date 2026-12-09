// Fuzzes what SNTP does with a datagram from the network: decode (and re-encode), the
// client's judgement of it as a reply, and the server's answer to it as a request, through
// the rate table, from a source the input picks.
// Input: 8 bytes giving the local time, 1 byte picking the source, then the datagram.
#include <array>
#include <cstdint>
#include <cstring>
#include <vtr/ntp/ntp.hpp>

namespace {
struct fuzz_clock {
  vtr::ntp::instant now;
  vtr::ntp::instant tai_now() const { return now; }
  vtr::ntp::server_status status() const { return {.synchronized = true, .stratum = 2}; }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 9)
    return 0;
  static const vtr::ntp::leap_table leaps = vtr::ntp::leap_table::builtin();
  std::uint64_t raw = 0;
  std::memcpy(&raw, data, 8);
  // Local time from 1972 to about 2100.
  const auto now =
      vtr::ntp::instant::from_seconds(100'000'000 + static_cast<std::int64_t>(raw % 4'000'000'000));
  const auto dgram = std::as_bytes(std::span(data + 9, size - 9));
  if (const auto p = vtr::ntp::decode(dgram)) {
    std::array<std::byte, 64> out{};
    if (vtr::ntp::encode(*p, out) != vtr::ntp::packet_size ||
        std::memcmp(out.data(), dgram.data(), vtr::ntp::packet_size) != 0)
      __builtin_trap(); // encode(decode(x)) == x for any header
    const auto v =
        vtr::ntp::judge_reply(*p, p->origin, now, now + vtr::ntp::duration::ratio(1, 100), leaps);
    if (v.what == vtr::ntp::verdict::accepted && v.s.delay < vtr::ntp::duration{})
      __builtin_trap();
  }
  // Fresh per input (the rate table included), so a crash reproduces from its one input.
  fuzz_clock clock{now};
  const vtr::ntp::server_config cfg{.seed = vtr::random::key{1, 2}};
  vtr::ntp::server_stats stats;
  vtr::ntp::responder<vtr::io::ipv4_endpoint, fuzz_clock, 4> r(clock, leaps, cfg, stats);
  const vtr::io::ipv4_endpoint from{vtr::io::ipv4_address::from_octets(10, 0, 0, data[8] & 7),
                                    static_cast<std::uint16_t>(data[8] >> 3)};
  // The request comes 1 to 16 times (the top bits of the time), so the burst limit and its
  // kiss are reached from one input.
  const unsigned repeat = 1 + static_cast<unsigned>(raw >> 60);
  for (unsigned i = 0; i < repeat; ++i) {
    std::array<std::byte, vtr::ntp::packet_size> reply{};
    const std::size_t n = r.respond(dgram, from, now, now, reply);
    if (n != 0 && n != vtr::ntp::packet_size)
      __builtin_trap();
    if (n) {
      const auto rp = vtr::ntp::decode(reply);
      if (!rp || rp->mode != 4)
        __builtin_trap(); // only replies go out: never an answer to an answer
    }
  }
  if (stats.replies + stats.kisses + stats.dropped + stats.no_time != repeat)
    __builtin_trap(); // every request is accounted for exactly once
  return 0;
}

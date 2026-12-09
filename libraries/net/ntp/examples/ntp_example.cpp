// ntp: one SNTP exchange without a network. A client's request is built, a server
// (ntp::responder) whose clock is 1.25 s ahead answers it, and the client's side judges
// the reply (ntp::judge_reply): offset 1.25 s, delay 20 ms.
#include <array>
#include <cstdio>
#include <vtr/ntp/ntp.hpp>

using namespace vtr;

namespace {
struct server_clock {
  ntp::instant now;
  ntp::instant tai_now() const { return now; }
  ntp::server_status status() const {
    return {.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  }
};
} // namespace

int main() {
  const ntp::leap_table leaps = ntp::leap_table::builtin();
  // 2026-12-09 12:00:00 UTC on the client's clock.
  const ntp::instant t1 =
      *leaps.to_tai({timebase::days_from_civil(2026, 12, 9) * 86400 + 12 * 3600, 0, false});
  const ntp::duration ahead = ntp::duration::ratio(5, 4), one_way = ntp::duration::ratio(1, 100);

  ntp::packet rq;
  rq.mode = static_cast<std::uint8_t>(ntp::mode::client);
  rq.transmit = {0x5eed, 0x1234}; // a random nonce in a real client (client_config::seed)
  std::array<std::byte, ntp::packet_size> wire{};
  ntp::encode(rq, wire);

  server_clock clock{t1 + ahead + one_way};
  const ntp::server_config cfg{.seed = random::key{1, 2}};
  ntp::server_stats stats;
  ntp::responder<io::ipv4_endpoint, server_clock> server(clock, leaps, cfg, stats);
  std::array<std::byte, ntp::packet_size> reply{};
  const io::ipv4_endpoint client{io::ipv4_address::from_octets(192, 0, 2, 1), 50123};
  if (server.respond(wire, client, clock.now, clock.now, reply) != ntp::packet_size)
    return 1;

  const ntp::instant t4 = t1 + one_way + one_way;
  const auto r = ntp::decode(reply);
  const auto v = ntp::judge_reply(*r, rq.transmit, t1, t4, leaps);
  if (v.what != ntp::verdict::accepted)
    return 1;
  std::printf("stratum %u, offset %.6f s, delay %.6f s\n", static_cast<unsigned>(v.s.stratum),
              v.s.offset.seconds_double(), v.s.delay.seconds_double());
  const bool ok = v.s.offset.ns_nearest() == 1'250'000'000 && v.s.delay.ns_nearest() == 20'000'000;
  return ok ? 0 : 1;
}

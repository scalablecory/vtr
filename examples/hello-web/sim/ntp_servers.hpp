// Simulated NTP servers for hello-web's twins (web::ntp, decision 0108 items 8 to 12 and
// amendment A1): ntp's own server (ntp::server) on simulated hosts of the twin's segment,
// each with a clock that is the virtual time from a fixed UTC start, optionally skewed (a
// falseticker), or a server that answers every request with a kiss-o'-death (DENY, RSTR),
// or none at all (unreachable). The servers' addresses are the scripted DNS server's
// "pool.ntp.org" entries, answered four at a time and rotated, as the real pool's are.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/ntp/filter.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/timebase/instant.hpp>
#include <vtr/timebase/timescale.hpp>

namespace hello_twin {

using namespace vtr;

// The servers' time at virtual time zero, in Unix seconds (a morning in December, after the
// builtin leap table's last change, so the clock steps forward to it).
inline constexpr std::int64_t start_unix = 1797330030;

// What one simulated server does.
enum class ntp_role : std::uint8_t {
  answer,      // answers with its clock
  falseticker, // answers with its clock `skew` ahead of the others'
  deny,        // answers every request with a DENY kiss
  restrict,    // answers every request with an RSTR kiss
  silent,      // never answers (the host is there, the server is not)
};

// A server's clock: the start plus the virtual time, plus its skew.
struct server_clock {
  const exec::executor* ex;
  ntp::instant base;
  ntp::duration skew{};
  ntp::server_status st{.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  [[nodiscard]] ntp::instant tai_now() const noexcept {
    return base + skew + ntp::duration::nanoseconds(ex->now().ns);
  }
  [[nodiscard]] ntp::server_status status() const noexcept { return st; }
};

using server_type = ntp::server<net::legacy::udp_socket, exec::executor, server_clock>;

// The servers of one twin: each on its own simulated host, all named "pool.ntp.org".
class ntp_servers {
public:
  // A falseticker's skew, far outside the others' intersection.
  static constexpr double falseticker_skew_s = 10.0;

  // Adds a host for each of `roles` to `sim` (last octets from `first_octet`), each named
  // "pool.ntp.org" in `script` (rotated, four an answer, `ttl_s` each), and starts their
  // servers until `stop`. `sim` and `script` must outlive this.
  ntp_servers(net::testing::sim_network& sim, dns::testing::server_script& script,
              std::uint8_t first_octet, std::initializer_list<ntp_role> roles,
              io::cancel_token stop, std::uint32_t ttl_s = 60)
      : sim_(&sim), stop_(stop) {
    VTR_ASSERT(roles.size() <= dns::testing::server_script::max_hosts);
    const ntp::instant base =
        *leaps_.to_tai({timebase::days_from_civil(2026, 12, 15) * 86400 + 37230, 0, false});
    std::size_t entry = 0;
    while (entry < script.hosts.size() && script.hosts[entry].name != nullptr)
      ++entry;
    std::uint8_t octet = first_octet;
    for (const ntp_role role : roles) {
      auto& host = sim.add_host(octet);
      VTR_ASSERT(entry < script.hosts.size());
      script.hosts[entry++] = {"pool.ntp.org", net::testing::addr(octet), ttl_s};
      auto& clock =
          *clocks_.emplace_back(std::make_unique<server_clock>(server_clock{&sim.ex, base}));
      if (role == ntp_role::falseticker)
        clock.skew = ntp::from_seconds(falseticker_skew_s);
      auto& stats = *stats_.emplace_back(std::make_unique<ntp::server_stats>());
      if (role == ntp_role::answer || role == ntp_role::falseticker)
        sim.ex.spawn(serve(host.net, clock, stats));
      else if (role == ntp_role::deny || role == ntp_role::restrict)
        sim.ex.spawn(kiss(host.net, role == ntp_role::deny ? ntp::deny_code : ntp::rstr_code));
      ++octet;
    }
    script.answer_max = 4;
    script.rotate = true;
  }
  ntp_servers(const ntp_servers&) = delete;
  ntp_servers& operator=(const ntp_servers&) = delete;

  // Requests server `index` answered (in roles order).
  [[nodiscard]] std::uint64_t answered(std::size_t index) const noexcept {
    return stats_[index]->replies;
  }
  // Kisses sent by the kiss servers.
  [[nodiscard]] std::uint64_t kisses() const noexcept { return kisses_; }

private:
  vtr::task<void> serve(net::stack& stack, server_clock& clock, ntp::server_stats& stats) {
    auto socket = net::legacy::udp_bind(stack, ntp::port);
    VTR_ASSERT(socket.has_value());
    server_type server(*socket, sim_->ex, clock, leaps_, pool_, cfg_, stats);
    co_await server.run(stop_);
  }
  // Answers every request with the kiss `code` (RFC 5905 7.4).
  vtr::task<void> kiss(net::stack& stack, std::uint32_t code) {
    auto socket = net::legacy::udp_bind(stack, ntp::port);
    VTR_ASSERT(socket.has_value());
    while (!stop_.requested()) {
      auto got = co_await socket->receive_from(pool_.try_acquire(), stop_);
      if (!got.status)
        break;
      const auto request = ntp::decode(got.buffer.bytes());
      if (!request)
        continue;
      ntp::packet reply;
      reply.leap = 3;
      reply.mode = 4;
      reply.stratum = 0;
      reply.reference_id = code;
      reply.origin = request->transmit;
      reply.receive = request->transmit;
      reply.transmit = request->transmit;
      vtr::lease out = pool_.try_acquire();
      if (out.empty())
        continue;
      out.commit(static_cast<std::uint32_t>(ntp::encode(reply, out.spare())));
      ++kisses_;
      (void)co_await socket->send_to(std::move(out), got.status->source, stop_);
    }
  }

  net::testing::sim_network* sim_;
  io::cancel_token stop_;
  timebase::leap_table leaps_ = timebase::leap_table::builtin();
  fixed_buffer_pool<128, 32> pool_;
  ntp::server_config cfg_{.seed = random::key{0x6e7470, 0x736572}, .burst = 16};
  std::vector<std::unique_ptr<server_clock>> clocks_;
  std::vector<std::unique_ptr<ntp::server_stats>> stats_;
  std::uint64_t kisses_ = 0;
};

} // namespace hello_twin

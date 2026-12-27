// The time server of a made-up office (vtr/net_config/testing/office.hpp): time.example, which is
// 10.0.0.20. It is right, and midnight of 24 December 2026 is when the office begins.
#pragma once

#include <vtr/net/legacy.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>

class office_clock {
public:
  explicit office_clock(vtr::net::testing::office& at)
      : loop_(&at.loop), machine_(&at.add_machine(20)) {
    machine_->configure({vtr::net::testing::addr(20), 24, {}});
    at.name_server.hosts[1] = {.name = "time.example",
                               .address = vtr::io::ipv4_address::from_octets(10, 0, 0, 20)};
  }
  // Answers until `stop`, from `opens` on.
  vtr::task<void> run(vtr::time::duration opens, vtr::io::cancel_token stop) {
    (void)co_await loop_->sleep_for(opens, stop);
    auto socket = vtr::net::legacy::udp_bind(*machine_, vtr::ntp::port);
    if (!socket)
      co_return;
    vtr::paged_buffer_pool<> buffers{2048};
    const vtr::ntp::server_config config{.seed = vtr::random::key{20, 7}}; // a test may take any
    vtr::ntp::server_stats stats;
    vtr::ntp::server server(*socket, *loop_, *this, leaps_, buffers, config, stats);
    co_await server.run(stop);
  }

  // What vtr::ntp::server reads of a clock.
  [[nodiscard]] vtr::ntp::instant tai_now() const {
    constexpr auto day = vtr::timebase::days_from_civil(2026, 12, 24) * 86400;
    return *leaps_.to_tai({day, 0, false}) + vtr::ntp::duration::nanoseconds(loop_->now().ns);
  }
  [[nodiscard]] vtr::ntp::server_status status() const {
    return {.synchronized = true, .stratum = 1, .reference_id = vtr::ntp::code("GPS\0")};
  }

private:
  vtr::ntp::leap_table leaps_ = vtr::ntp::leap_table::builtin();
  vtr::exec::executor* loop_;
  vtr::net::stack* machine_;
};

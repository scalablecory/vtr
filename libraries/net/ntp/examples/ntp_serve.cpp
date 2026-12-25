// A time server for an office, for ten minutes: a laptop asks it every 64 s, as a client should,
// and a broken gadget asks twice a second. The server answers the laptop each time and slows the
// gadget down, without answering it more than its limit allows.
#include "office.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/ntp/client.hpp>

namespace io = vtr::io;
namespace ntp = vtr::ntp;
using vtr::net::testing::addr;

struct laptop_log {
  unsigned samples = 0;
  double last_offset = 0.0;
};

void heard(void* context, const ntp::sample& sample) noexcept {
  auto& log = *static_cast<laptop_log*>(context);
  ++log.samples;
  log.last_offset = sample.offset.seconds_double();
}

// guide: laptop
// Asks the server every poll interval (64 s unless the config says otherwise), until `stop` or a
// refusal; each answer goes to `heard`.
vtr::task<void> laptop(office& net, laptop_log& log, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(net.add_host(10).net, 0);
  if (!socket)
    co_return;
  office_clock clock{&net.ex, ntp::duration::ratio(-3, 4)};
  vtr::paged_buffer_pool<> buffers{2048};
  const ntp::client_config config{.seed = vtr::random::key{10, 1}};
  ntp::client_stats stats;
  ntp::client client(*socket, net.ex, clock, leaps, buffers, config, stats);
  const ntp::query_error ended = co_await client.run({addr(2), ntp::port}, &heard, &log, stop);
  std::printf("laptop: %u answers, %llu questions, the last offset %+.3f s, ended: %s\n",
              log.samples, static_cast<unsigned long long>(stats.sent), log.last_offset,
              ended == ntp::query_error::canceled ? "stopped" : "refused");
}
// guide: end

// Asks twice a second whatever the answer, as no client should.
vtr::task<void> gadget(office& net, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(net.add_host(20).net, 0);
  if (!socket)
    co_return;
  office_clock clock{&net.ex};
  vtr::paged_buffer_pool<> buffers{2048};
  const ntp::client_config config{
      .seed = vtr::random::key{20, 1}, .timeout = vtr::time::milliseconds(500), .attempts = 1};
  ntp::client_stats stats;
  ntp::client client(*socket, net.ex, clock, leaps, buffers, config, stats);
  unsigned answers = 0, slow_down = 0, silence = 0;
  while (!stop.requested()) {
    const auto started = net.ex.now();
    const auto got = co_await client.query({addr(2), ntp::port}, stop);
    if (got)
      ++answers;
    else if (got.error() == ntp::query_error::kiss_rate)
      ++slow_down;
    else if (got.error() == ntp::query_error::timeout)
      ++silence;
    co_await io::pause_until(net.ex, started + vtr::time::milliseconds(500), stop);
  }
  std::printf("gadget: %u answers, %u requests to slow down, %u left unanswered\n", answers,
              slow_down, silence);
}

vtr::task<void> stop_after(office& net, vtr::time::duration how_long, io::cancel_source& stop) {
  co_await net.ex.sleep_for(how_long);
  stop.request_cancel();
}

vtr::task<void> ten_minutes(office& net) {
  ntp::server_stats served;
  laptop_log log;
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, time_server(net, 2, {}, served, stop.token()),
                               laptop(net, log, stop.token()), gadget(net, stop.token()),
                               stop_after(net, vtr::time::seconds(600), stop));
  std::printf("server: %llu requests, %llu answers, %llu requests to slow down, %llu dropped\n",
              static_cast<unsigned long long>(served.requests),
              static_cast<unsigned long long>(served.replies),
              static_cast<unsigned long long>(served.kisses),
              static_cast<unsigned long long>(served.dropped));
}

int main() {
  office net;
  return net.run(ten_minutes(net), vtr::time::seconds(700)) ? 0 : 1;
}

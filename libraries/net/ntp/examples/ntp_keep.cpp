// Keeps a clock right from four time servers, of which one is 3 s wrong. The clock starts 2.5 s
// behind and its crystal runs 30 parts per million fast. All of it is in a simulated office
// (office.hpp), where an hour takes a moment, and where the true time is known, so we can print
// the error.
#include "office.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/ntp/full_client.hpp>

namespace io = vtr::io;
namespace ntp = vtr::ntp;
using vtr::net::testing::addr;

// guide: clock
// The clock that the program reads: the machine's own, which runs freely, steered by what the
// NTP client decides. Only the steering changes; the machine's clock is never set.
template <class Raw>
struct disciplined_clock {
  Raw raw;
  ntp::steered_clock steer{raw.tai_now()};
  ntp::instant tai_now() const { return steer.at(raw.tai_now()); }
};

// Called by the client with each decision: a step at the start, then small changes of rate.
template <class Clock>
void adjust(void* context, const ntp::adjustment& change) noexcept {
  auto& clock = *static_cast<Clock*>(context);
  clock.steer.apply(change, clock.raw.tai_now());
  if (change.what == ntp::adjustment::kind::stepped)
    std::printf("stepped by %+.3f s\n", change.step);
}

// Polls `servers` and steers `clock` until `stop`. The same code runs on io_uring sockets: give
// it a vtr::uring::legacy::udp_socket and a vtr::exec::executor.
template <class Socket, class Timers, class Clock>
vtr::task<void> keep_time(Socket& socket, Timers& timers, Clock& clock,
                          std::span<const io::ipv4_endpoint> servers, vtr::random::key secret,
                          io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048};
  ntp::full_client_stats stats;
  ntp::full_client<Socket, Timers, Clock> client(socket, timers, clock, leaps, buffers,
                                                 {.seed = secret}, stats);
  for (const auto& server : servers)
    if (!client.add_server(server)) {
      std::puts("more than eight servers, or the config is not valid");
      co_return;
    }
  (void)co_await client.run(&adjust<Clock>, &clock, stop); // it ends only when stopped

  const auto now = client.snapshot();
  std::printf("the rate is corrected by %+.1f ppm\n", now.system.frequency * 1e6);
  for (std::size_t i = 0; i < now.sources.size(); ++i) {
    if (now.sources[i].state == ntp::source_state::unused)
      continue;
    char text[io::ipv4_endpoint::text_max];
    const auto length = static_cast<int>(io::format(now.servers[i].address(), text));
    std::printf("%.*s is %s\n", length, text, ntp::name(now.sources[i].state));
  }
}
// guide: end

// Every ten minutes for an hour, how far the steered clock is from the truth; then stops.
template <class Clock>
vtr::task<void> watch(office& net, const Clock& clock, io::cancel_source& stop) {
  const office_clock truth{&net.ex};
  for (int minutes = 10; minutes <= 60; minutes += 10) {
    co_await net.ex.sleep_for(vtr::time::seconds(600));
    const double error = (clock.tai_now() - truth.tai_now()).seconds_double();
    std::printf("after %2d minutes: %+.6f s from the true time\n", minutes, error);
  }
  stop.request_cancel();
}

vtr::task<void> morning(office& net) {
  auto socket = vtr::net::legacy::udp_bind(net.add_host(1).net, 0);
  if (!socket)
    co_return;
  disciplined_clock<office_clock> clock{{&net.ex, ntp::duration::ratio(-5, 2), 30e-6}};
  const io::ipv4_endpoint servers[] = {
      {addr(2), ntp::port}, {addr(3), ntp::port}, {addr(4), ntp::port}, {addr(5), ntp::port}};
  ntp::server_stats served[4];
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, time_server(net, 2, {}, served[0], stop.token()),
      time_server(net, 3, {}, served[1], stop.token()),
      time_server(net, 4, {}, served[2], stop.token()),
      time_server(net, 5, ntp::duration::seconds(3), served[3], stop.token()), // the liar
      watch(net, clock, stop),
      keep_time(*socket, net.ex, clock, servers, vtr::random::key{1, 2}, stop.token()));
}

int main() {
  // A busy network: each packet takes 2 to 3 ms, and one in twenty is lost.
  office net{
      /*seed=*/1,
      {.latency = vtr::time::milliseconds(2), .jitter = vtr::time::milliseconds(1), .loss = 0.05}};
  return net.run(morning(net), vtr::time::seconds(3700)) ? 0 : 1;
}

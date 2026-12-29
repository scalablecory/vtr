// What the tests of the layers over iocp share: an executor on a completion port, and UDP
// sockets that count what they are asked and what ICMP ended.
#pragma once

#include <coroutine>
#include <cstdint>
#include <utility>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::windows_tests {

inline constexpr io::ipv4_address localhost = io::ipv4_address::from_octets(127, 0, 0, 1);
inline constexpr random::key key{0x0123456789abcdef, 0xfedcba9876543210};

// The receives a socket was asked for, and those that a port unreachable ended.
struct tally {
  int receives = 0, refused = 0;
  time::instant first_refusal{}, last_refusal{};
};
// A receive that counts its refusal.
template <class A>
struct watched_receive {
  A receive;
  tally* seen;
  bool await_ready() noexcept { return receive.await_ready(); }
  auto await_suspend(std::coroutine_handle<> waiter) noexcept {
    return receive.await_suspend(waiter);
  }
  auto await_resume() {
    auto c = receive.await_resume();
    if (!c.status && c.status.error() == io::error::connection_refused) {
      seen->last_refusal = iocp::monotonic_clock{}.now();
      if (++seen->refused == 1)
        seen->first_refusal = seen->last_refusal;
    }
    return c;
  }
};

// Whether a socket's receives end with a port unreachable (iocp::udp_options).
enum class refusals : std::uint8_t { dropped, reported };

// An iocp socket on loopback in the form the unconverted layers take, counting.
class socket : public io::legacy_datagram_socket<iocp::udp_socket> {
  using base = io::legacy_datagram_socket<iocp::udp_socket>;

public:
  socket(iocp::port& on, tally& counts, refusals r = refusals::dropped, std::uint16_t number = 0)
      : base(iocp::udp_socket::bind(on, {localhost, number},
                                    {.report_unreachable = r == refusals::reported})),
        seen_(&counts) {}
  auto receive_from(lease buffer, io::cancel_token token = {}) {
    ++seen_->receives;
    return watched_receive<decltype(base::receive_from(std::move(buffer), token))>{
        base::receive_from(std::move(buffer), token), seen_};
  }

private:
  tally* seen_;
};

struct host {
  iocp::port events;
  iocp::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 64> pool;
  io::cancel_source stop;
  void run(task<void> t) { exec::run(ex, std::move(t), events); }
  // Ends the spawned tasks; before what they use goes.
  void finish() {
    stop.request_cancel();
    exec::drain(ex, events);
  }
  // A port nobody holds.
  io::ipv4_endpoint unused() {
    return iocp::udp_socket::bind(events, {localhost, 0}).local_endpoint();
  }
};

// Windows reports so many refusals in each half second, for all programs together (measured on
// Windows 11, loopback); the datagrams after them are dropped without a word.
inline constexpr int refusals_of_windows = 100;

// Sends `count` datagrams from `from` to a port nobody holds: as many refusals wait for its
// receives, if it has them reported, unless other tests have used up Windows' number.
inline task<void> provoke(host& h, socket& from, int count) {
  CHECK(count <= refusals_of_windows * 6 / 10); // the rest is for tests at the same time
  const io::ipv4_endpoint nobody = h.unused();
  for (int i = 0; i < count; ++i) {
    lease one = h.pool.try_acquire();
    one.append(1);
    auto sent = co_await from.send_to(std::move(one), nobody);
    CHECK(sent.status.has_value());
  }
}

} // namespace vtr::windows_tests

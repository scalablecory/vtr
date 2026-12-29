// A datagram that arrives while its receive is being canceled: another thread sends it at the
// moment of the cancel, thousands of times. The receive ends with it, or the next one gets it.
#include "fixtures.hpp"

#include <atomic>
#include <cstring>
#include <thread>

#include <winsock2.h>
#include <ws2tcpip.h>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::ipv4_endpoint;

namespace {
time::instant now() { return iocp::monotonic_clock{}.now(); }

struct ending {
  bool done = false;
  bool arrived = false;
  int number = -1; // the datagram's, or -1 for one that is not whole
  io::error code{};
};
task<void> receive(iocp::udp_socket& s, lease buffer, ending* out, io::cancel_token stop = {}) {
  auto c = co_await s.receive_from(std::move(buffer), stop);
  out->arrived = c.status.has_value();
  if (!c.status)
    out->code = c.status.error();
  else if (c.buffer.size() == sizeof out->number)
    std::memcpy(&out->number, c.buffer.bytes().data(), sizeof out->number);
  out->done = true;
}

// A thread that sends a datagram for each go(), with a number from 0 on. It has a socket of its
// own, for a port and its sockets are of one thread.
class sender {
public:
  explicit sender(const ipv4_endpoint& to) : to_(iocp::to_native(to)) {
    REQUIRE(socket_ != INVALID_SOCKET);
    const auto own = iocp::to_native(loopback<ipv4_endpoint>());
    REQUIRE(::bind(socket_, reinterpret_cast<const ::sockaddr*>(own.bytes.data()), own.size) == 0);
    thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
  }
  sender(const sender&) = delete;
  sender& operator=(const sender&) = delete;
  ~sender() {
    thread_ = {}; // asked to stop, and joined
    ::closesocket(socket_);
  }
  void go() noexcept { asked_.fetch_add(1, std::memory_order_release); }
  [[nodiscard]] int refused() const noexcept { return refused_.load(); }

private:
  void run(const std::stop_token& stop) noexcept {
    for (int sent = 0; !stop.stop_requested();) {
      if (asked_.load(std::memory_order_acquire) == sent) {
        ::YieldProcessor();
        continue;
      }
      if (::sendto(socket_, reinterpret_cast<const char*>(&sent), sizeof sent, 0,
                   reinterpret_cast<const ::sockaddr*>(to_.bytes.data()),
                   to_.size) != int{sizeof sent})
        ++refused_;
      ++sent;
    }
  }
  iocp::socket_address to_;
  SOCKET socket_ = ::socket(AF_INET, SOCK_DGRAM, 0);
  std::atomic<int> asked_{0}, refused_{0};
  std::jthread thread_;
};
} // namespace

TEST_CASE("iocp: a datagram that meets the cancel of its receive is not lost") {
  iocp::port p;
  fixed_buffer_pool<64, 4> pool;
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  sender from(s.local_endpoint());
  int arrived = 0, canceled = 0;
  // Between go() and the cancel: longer after a cancel that came first, shorter after one that
  // came late, so that it stays where the two meet.
  time::duration pause = time::microseconds(10);
  const time::duration step = time::nanoseconds(200);
  for (int i = 0; i < 5000; ++i) {
    io::cancel_source stop;
    ending first;
    start_detached(receive(s, pool.try_acquire(), &first, stop.token()));
    const time::instant until = now() + pause;
    from.go();
    while (now() < until) {
    }
    stop.request_cancel();
    REQUIRE(turn_until(p, [&] { return first.done; }));
    if (first.arrived) {
      REQUIRE(first.number == i);
      ++arrived;
      pause = pause > step ? pause - step : pause;
      continue;
    }
    CHECK(first.code == io::error::canceled);
    ++canceled;
    pause = pause + step;
    ending second;
    start_detached(receive(s, pool.try_acquire(), &second));
    REQUIRE(turn_until(p, [&] { return second.done; })); // else the datagram is lost
    REQUIRE(second.number == i);
  }
  CHECK_EQ(from.refused(), 0);
  // They met: each came first in a good part of the rounds.
  CHECK(arrived >= 500);
  CHECK(canceled >= 500);
}

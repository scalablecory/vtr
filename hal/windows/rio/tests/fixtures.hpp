// What the Registered I/O tests share: a loop with nothing but the port, connected pairs
// and the fixtures of the contract suites over loopback, for either address family.
#pragma once

#include <cstdio>
#include <type_traits>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rio/datagram.hpp>
#include <vtr/rio/stream.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::rio::testing {

inline void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
}

// Runs `t` to completion with nothing but the port; false when it takes longer than `limit`.
inline bool drive(iocp::port& p, task<void> t, time::duration limit = time::seconds(20)) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const iocp::monotonic_clock clock;
  const auto end = clock.now() + limit;
  while (!hook.done) {
    if (clock.now() > end)
      return false;
    p.wait(clock.now() + time::milliseconds(100));
  }
  return true;
}
// Turns the loop until `done()`, for at most `turns` hundredths of a second.
template <class F>
bool turn_until(iocp::port& p, F done, int turns = 100) {
  for (int i = 0; i < turns && !done(); ++i)
    p.wait(iocp::monotonic_clock{}.now() + time::milliseconds(10));
  return done();
}

// Loopback in `E`'s family.
template <class E>
constexpr E loopback(std::uint16_t number = 0) noexcept {
  if constexpr (std::is_same_v<E, io::ipv4_endpoint>)
    return {io::ipv4_address::from_octets(127, 0, 0, 1), number};
  else
    return {io::ipv6_address::loopback(), number};
}

template <class E>
task<void> accept_into(iocp::basic_tcp_listener<E>& listener, iocp::basic_tcp_stream<E>* out) {
  auto s = co_await listener.accept();
  if (!s)
    io::raise_failure(s.error());
  *out = std::move(*s);
}
template <class E>
task<void> connect_into(iocp::port& p, E to, iocp::basic_tcp_stream<E>* out,
                        iocp::tcp_options options) {
  auto s = co_await iocp::connect(p, to, {}, options);
  VTR_ASSERT(s.has_value());
  *out = std::move(*s);
}
// Closes `listener` when `connecting` fails, for the accept beside it would wait for good. A
// machine out of ports refuses a connection at any time.
template <class E>
task<void> or_close(iocp::basic_tcp_listener<E>& listener, task<void> connecting) {
  try {
    co_await std::move(connecting);
  } catch (...) {
    listener.close();
    throw;
  }
}
// Two connected sockets, each opened for Registered I/O or not: the connecting end first.
template <class E>
task<std::pair<iocp::basic_tcp_stream<E>, iocp::basic_tcp_stream<E>>>
connected_sockets(iocp::port& p, bool registered_client = true, bool registered_server = true) {
  auto listener = iocp::basic_tcp_listener<E>::listen(p, loopback<E>(), 128,
                                                      {.registered_io = registered_server});
  iocp::basic_tcp_stream<E> a, b;
  co_await when_all(accept_into(listener, &b),
                    or_close(listener, connect_into(p, listener.local_endpoint(), &a,
                                                    {.registered_io = registered_client})));
  co_return std::pair{std::move(a), std::move(b)};
}
template <class E>
basic_tcp_stream<E> adopted(engine& on, iocp::basic_tcp_stream<E>&& from,
                            const stream_options& options = {}) {
  auto stream = basic_tcp_stream<E>::adopt(on, std::move(from), options);
  VTR_ASSERT(stream.has_value());
  return std::move(*stream);
}
template <class E>
task<std::pair<basic_tcp_stream<E>, basic_tcp_stream<E>>>
connected_pair(engine& on, stream_options options = {}) {
  auto [a, b] = co_await connected_sockets<E>(on.owner());
  auto client = adopted(on, std::move(a), options);
  auto server = adopted(on, std::move(b), options);
  co_return std::pair{std::move(client), std::move(server)};
}

// An engine without limits.
constexpr engine_options roomy(std::uint32_t buffer_size = 4096) noexcept {
  return {.buffer_size = buffer_size, .close_wait = time::seconds(10)};
}
// One that may register `buffers` buffers and no more.
constexpr engine_options only(std::uint32_t buffers, std::uint32_t buffer_size) noexcept {
  engine_options options = roomy(buffer_size);
  options.locked_bytes =
      engine::unread_bytes + std::size_t{buffers} * ((buffer_size + 63) / 64 * 64);
  return options;
}
// The engine's buffers in use.
inline std::size_t leased(engine& on) noexcept {
  return on.buffers().stats().live_bytes / on.buffers().buffer_size();
}

template <class E>
struct stream_fixture {
  using stream_type = basic_tcp_stream<E>;
  iocp::port events;
  engine on{events, roomy()};
  task<std::pair<stream_type, stream_type>> connect() { return connected_pair<E>(on); }
  bool run(task<void> t) { return drive(events, std::move(t)); }
  std::size_t buffers_free() noexcept { return ~std::size_t{0} - leased(on); } // no limit
};

template <class E>
struct datagram_fixture {
  using socket_type = basic_udp_socket<E>;
  static constexpr datagram_limits limits{
      .receives = 32, .receive_size = 2048, .sends = 8, .send_size = 2048};
  iocp::port events;
  engine on{events, roomy()};
  fixed_buffer_pool<2048, 64> pool;
  task<std::pair<socket_type, socket_type>> open_pair() {
    auto a = socket_type::bind(on, loopback<E>(), limits);
    auto b = socket_type::bind(on, loopback<E>(), limits);
    co_return std::pair{std::move(a), std::move(b)};
  }
  // The pair, the first having sent to a loopback port nobody is bound to: Windows reports
  // the port unreachable through one of the sender's receives, as its options ask.
  task<std::pair<socket_type, socket_type>> refused_pair() {
    auto a = socket_type::bind(on, loopback<E>(), limits, {.report_unreachable = true});
    auto b = socket_type::bind(on, loopback<E>(), limits);
    const E nobody = iocp::basic_udp_socket<E>::bind(events, loopback<E>()).local_endpoint();
    auto out = buffer();
    out.append(1);
    auto sent = co_await a.send_to(std::move(out), nobody);
    VTR_ASSERT(sent.status.has_value());
    co_return std::pair{std::move(a), std::move(b)};
  }
  socket_type bind_same(const socket_type& s) {
    return socket_type::bind(on, s.local_endpoint(), limits);
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(events, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

} // namespace vtr::rio::testing

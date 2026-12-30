// What the IOCP tests share: a loop with nothing but the port, and the fixtures of the
// contract suites over loopback, for either address family.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::iocp::testing {

// `count` binds, those after the next `after`, are refused with `error`, a Winsock code,
// without asking Windows. Returns how many of the last call's were left. In
// iocp_loopback_only.cpp.
int refuse_binds(int count, int error, int after = 0) noexcept;
// `count` sockets, those after the next `after`, are refused with `error` in the same way; there
// too.
void refuse_sockets(int count, int error, int after = 0) noexcept;
// From now on, or no longer, IPv6 sockets are refused as on a machine without IPv6; there too.
void without_ipv6(bool now) noexcept;
// Whether the guard there lets a UDP socket be bound to `address`, a sockaddr of `size` bytes,
// in a program that `asks` name servers (ASKS_NAMES in its CMake line).
bool may_bind_datagrams(const void* address, int size, bool asks) noexcept;
// An IPv4 address, in the computer's byte order, that Windows has on an adapter; defined there too.
struct adapter {
  std::wstring name;
  std::uint32_t address;
  unsigned bits;
};
// Lets UDP sockets be connected to this machine from now on, for good, and to no second one: one
// on the Default Switch by these adapters, or by those of this computer. Null, or why not.
const char* let_machine(std::uint32_t machine, const std::vector<adapter>& adapters);
const char* let_machine(std::uint32_t machine);
// Whether the guard lets a UDP socket be connected to `address`, a sockaddr.
bool may_call_datagrams(const void* address, int size) noexcept;
// How many of the computer's ports for outgoing connections wait since a client of a listener of
// this program closed first; there too.
int ports_left();
// Panics when they are more than `most`. Each program with a listener does it at its end.
void end_if_ports_are_left(int most);

inline void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
}

// Runs `t` to completion with nothing but the port; false when it takes longer than `limit`.
inline bool drive(port& p, task<void> t, time::duration limit = time::seconds(20)) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const auto end = monotonic_clock{}.now() + limit;
  while (!hook.done) {
    if (monotonic_clock{}.now() > end)
      return false;
    p.wait(monotonic_clock{}.now() + time::milliseconds(100));
  }
  return true;
}
// Turns the loop until `done()`, for at most a second.
template <class F>
bool turn_until(port& p, F done) {
  for (int i = 0; i < 100 && !done(); ++i)
    p.wait(monotonic_clock{}.now() + time::milliseconds(10));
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

// A pair of connected streams on `p`: the connecting end first.
template <class E>
task<void> accept_into(basic_tcp_listener<E>& listener, basic_tcp_stream<E>* out) {
  auto s = co_await listener.accept();
  if (!s)
    io::raise_failure(s.error());
  *out = std::move(*s);
}
template <class E>
task<void> connect_into(port& p, E to, basic_tcp_stream<E>* out) {
  auto s = co_await iocp::connect(p, to);
  VTR_ASSERT(s.has_value());
  *out = std::move(*s);
}
// Closes `listener` when `connecting` fails, for the accept beside it would wait for good. A
// machine out of ports refuses a connection at any time.
template <class E>
task<void> or_close(basic_tcp_listener<E>& listener, task<void> connecting) {
  try {
    co_await std::move(connecting);
  } catch (...) {
    listener.close();
    throw;
  }
}
template <class E>
task<std::pair<basic_tcp_stream<E>, basic_tcp_stream<E>>> connected_pair(port& p) {
  auto listener = basic_tcp_listener<E>::listen(p, loopback<E>());
  basic_tcp_stream<E> a, b;
  co_await when_all(accept_into(listener, &b),
                    or_close(listener, connect_into(p, listener.local_endpoint(), &a)));
  co_return std::pair{std::move(a), std::move(b)};
}

// iocp_native_helpers.cpp, for tests that need no Windows header of their own. Gives a
// socket kernel buffers of `bytes`; an integer option of a socket; the handles this process
// has open, sockets included.
void set_buffers(native_socket socket, int bytes);
int option_of(native_socket socket, int level, int name);
unsigned open_handles();

template <class E>
struct stream_fixture {
  using stream_type = basic_tcp_stream<E>;
  port events;
  fixed_buffer_pool<2048, 64> pool; // on the stack, of which Windows gives 1 MiB
  bool small_buffers = false;       // 4 KiB socket buffers: a large send waits for the peer
  task<std::pair<stream_type, stream_type>> connect() {
    auto pair = co_await connected_pair<E>(events);
    if (small_buffers)
      for (const native_socket s : {pair.first.socket(), pair.second.socket()})
        set_buffers(s, 4096);
    co_return pair;
  }
  lease buffer() {
    auto taken = pool.try_acquire();
    VTR_ASSERT(!taken.empty());
    return taken;
  }
  bool run(task<void> t) { return drive(events, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

template <class E>
struct datagram_fixture {
  using socket_type = basic_udp_socket<E>;
  port events;
  fixed_buffer_pool<2048, 64> pool;
  task<std::pair<socket_type, socket_type>> open_pair() {
    auto a = socket_type::bind(events, loopback<E>());
    auto b = socket_type::bind(events, loopback<E>());
    co_return std::pair{std::move(a), std::move(b)};
  }
  // The pair, the first having sent to a loopback port nobody is bound to: Windows reports
  // the port unreachable on the sender's next receive, as the sender's options ask.
  task<std::pair<socket_type, socket_type>> refused_pair() {
    auto a = socket_type::bind(events, loopback<E>(), {.report_unreachable = true});
    auto b = socket_type::bind(events, loopback<E>());
    const E nobody = socket_type::bind(events, loopback<E>()).local_endpoint();
    auto out = buffer();
    out.append(1);
    auto sent = co_await a.send_to(std::move(out), nobody);
    VTR_ASSERT(sent.status.has_value());
    co_return std::pair{std::move(a), std::move(b)};
  }
  socket_type bind_same(const socket_type& s) {
    return socket_type::bind(events, s.local_endpoint());
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(events, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

// A listener on loopback and a source of connections to it, for the listener queue's and
// the stream source's contracts, with a port nobody listens on.
template <class E>
struct listener_fixture {
  using source_type = basic_tcp_stream_source<E>;
  port events;
  fixed_buffer_pool<2048, 64> pool;
  source_type src{&events};
  basic_tcp_listener<E> open = basic_tcp_listener<E>::listen(events, loopback<E>());
  E closed = basic_tcp_listener<E>::listen(events, loopback<E>()).local_endpoint();
  source_type& source() { return src; }
  basic_tcp_listener<E>& listener() { return open; }
  E listener_endpoint() const { return open.local_endpoint(); }
  E closed_endpoint() const { return closed; }
  lease buffer() { return pool.try_acquire(); }
  // A connection is in the listener's queue once connect() completed.
  task<void> settle() { co_return; }
  bool run(task<void> t) { return drive(events, std::move(t)); }
};

// The source of fresh sockets a DNS resolver takes, answered by a peer on loopback.
template <class E>
struct socket_source_fixture {
  using source_type = basic_udp_socket_source<E>;
  port events;
  fixed_buffer_pool<2048, 64> pool;
  // On loopback, as iocp_loopback_only.cpp demands.
  source_type src{&events, loopback<E>()};
  basic_udp_socket<E> peer_socket = basic_udp_socket<E>::bind(events, loopback<E>());
  source_type& source() { return src; }
  basic_udp_socket<E>& peer() { return peer_socket; }
  E peer_endpoint() const { return peer_socket.local_endpoint(); }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(events, std::move(t)); }
};

} // namespace vtr::iocp::testing

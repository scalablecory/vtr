// The port itself and what the contract suites do not ask of its sockets: waiting, slots,
// error codes, options and addresses.
#include "fixtures.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/time/tick_scale.hpp>

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::ipv4_endpoint;
using io::ipv6_endpoint;
using io::testing::caught;
using io::testing::caught_from;
using io::testing::kind_of;
using io::testing::thrown;
using iocp::port;
using iocp::wait_timer;

namespace {
time::instant now() { return iocp::monotonic_clock{}.now(); }

struct limited_pages {
  int allowed = 0;
  int taken = 0;
  static void* take(void* ctx, std::size_t bytes) noexcept {
    auto* self = static_cast<limited_pages*>(ctx);
    if (self->taken == self->allowed)
      return nullptr;
    ++self->taken;
    return alloc::pages::allocate(bytes);
  }
  static void give(void* ctx, void* memory, std::size_t bytes) noexcept {
    --static_cast<limited_pages*>(ctx)->taken;
    alloc::pages::deallocate(memory, bytes);
  }
  io::op_page_source source() noexcept { return {this, &take, &give}; }
};

// `ticks` of a counter of `hz`, in nanoseconds rounded down. Whole seconds and the rest
// apart: ticks * 1e9 does not fit.
std::uint64_t exact_ns(std::uint64_t ticks, std::uint64_t hz) {
  return ticks / hz * 1'000'000'000 + ticks % hz * 1'000'000'000 / hz;
}
// How far the clock may be behind the exact quotient: its header comment.
std::uint64_t allowed_ns(std::uint64_t ticks, std::uint64_t hz) {
  return (std::uint64_t{1'000'000'000} << 32) % hz == 0 ? 0 : (ticks >> 32) + 1;
}

template <class E>
struct arrival {
  bool done = false;
  std::optional<io::datagram_info<E>> info;
  io::error code{};
};
template <class E>
task<void> receive(iocp::basic_udp_socket<E>& s, lease buffer, arrival<E>* out,
                   io::cancel_token stop = {}) {
  auto c = co_await s.receive_from(std::move(buffer), stop);
  if (c.status)
    out->info = *c.status;
  else
    out->code = c.status.error();
  out->done = true;
}
template <class E>
task<void> send(iocp::basic_udp_socket<E>& s, lease buffer, E to, caught* threw = nullptr) {
  try {
    auto c = co_await s.send_to(std::move(buffer), to);
    CHECK(c.status.has_value());
  } catch (const vtr::failure& failed) {
    if (threw != nullptr)
      *threw = {kind_of(failed), failed.code()};
  }
}
lease letter(buffer_pool& pool) {
  lease one = pool.try_acquire();
  one.append(1);
  return one;
}

// A connect and what it came to.
struct attempt {
  bool done = false;
  bool connected = false;
  io::error code{};
  caught threw{};
};
task<void> try_connect(port& p, ipv4_endpoint to, attempt* out, io::cancel_token t = {}) {
  try {
    auto s = co_await iocp::connect(p, to, t);
    out->connected = s.has_value();
    if (!s)
      out->code = s.error();
  } catch (const vtr::failure& failed) {
    out->threw = {kind_of(failed), failed.code()};
  }
  out->done = true;
}
ipv4_endpoint nobody(port& p) {
  return iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>()).local_endpoint();
}
} // namespace

namespace {
template <class E>
bool lets_bind(const E& at, bool asks_names) {
  const iocp::socket_address native = iocp::to_native(at);
  return may_bind_datagrams(native.bytes.data(), native.size, asks_names);
}
int send_to_loopback(SOCKET from) {
  const iocp::socket_address to =
      iocp::to_native(ipv4_endpoint(loopback<ipv4_endpoint>().address(), 9));
  char letter = 'x';
  ::WSABUF buffer{1, &letter};
  DWORD sent = 0;
  return ::WSASendTo(from, &buffer, 1, &sent, 0,
                     reinterpret_cast<const ::sockaddr*>(to.bytes.data()), to.size, nullptr,
                     nullptr);
}
// Addresses that no machine here has: Windows refuses them, should a bind get that far.
constexpr io::ipv4_address far4 = io::ipv4_address::from_octets(198, 51, 100, 7);
constexpr io::ipv6_address far6 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 7);
} // namespace

// Asked of the guard alone: a guard that is wrong here would open the port.
TEST_CASE("iocp tests: off loopback, a UDP socket may only be bound to port 0 of any address, and "
          "only in a program that asks name servers") {
  CHECK(lets_bind(ipv4_endpoint({}, 0), true));
  CHECK(lets_bind(ipv6_endpoint({}, 0), true));
  CHECK(!lets_bind(ipv4_endpoint({}, 0), false));
  CHECK(!lets_bind(ipv6_endpoint({}, 0), false));
  CHECK(!lets_bind(ipv4_endpoint({}, 5353), true));
  CHECK(!lets_bind(ipv6_endpoint({}, 5353), true));
  CHECK(!lets_bind(ipv4_endpoint(far4, 0), true));
  CHECK(!lets_bind(ipv6_endpoint(far6, 0), true));
  CHECK(!lets_bind(ipv6_endpoint(io::ipv6_address::mapped({}), 0), true));
  CHECK(lets_bind(ipv4_endpoint(io::ipv4_address::from_octets(127, 9, 8, 7), 53), false));
}

TEST_CASE("iocp tests: a datagram from a socket that nobody bound ends the test program") {
  const port p; // Winsock, for the calls below
  CHECK(vtr::testing::panics(
      [] { (void)send_to_loopback(::WSASocketW(AF_INET, SOCK_DGRAM, 0, nullptr, 0, 0)); }));
  port q;
  const auto bound = iocp::udp_socket::bind(q, loopback<ipv4_endpoint>());
  CHECK_EQ(send_to_loopback(bound.socket()), 0);
}

TEST_CASE("iocp tests: a UDP socket or a listener off loopback ends the test program") {
  CHECK(vtr::testing::panics([] {
    port p;
    (void)iocp::udp_socket::bind(p, {far4, 0});
  }));
  CHECK(vtr::testing::panics([] {
    port p;
    (void)iocp::udp6_socket::bind(p, {far6, 0});
  }));
  CHECK(vtr::testing::panics([] {
    port p;
    (void)iocp::tcp_listener::listen(p, {});
  }));
  CHECK(!vtr::testing::panics([] {
    port p;
    (void)iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
    (void)iocp::tcp6_listener::listen(p, loopback<ipv6_endpoint>());
  }));
}

namespace {
constexpr std::uint32_t numbered(unsigned a, unsigned b, unsigned c, unsigned d) {
  return a << 24 | b << 16 | c << 8 | d;
}
template <class E>
bool lets_call(const E& to) {
  const iocp::socket_address native = iocp::to_native(to);
  return may_call_datagrams(native.bytes.data(), native.size);
}
constexpr io::ipv4_address a_machine = io::ipv4_address::from_octets(172, 20, 16, 9);
const std::vector<adapter> made_up{{L"Ethernet", numbered(198, 51, 100, 2), 24},
                                   {L"vEthernet (WSL)", numbered(172, 21, 16, 1), 20},
                                   {L"vEthernet (Default Switch)", numbered(172, 20, 16, 1), 20}};
} // namespace

// Asked of the guard alone, and no socket is made: the guard remembers a machine for good, so what
// it lets through is tried in a child.
TEST_CASE("iocp tests: a UDP socket may call one machine of the Default Switch, once it is named") {
  CHECK(!lets_call(ipv4_endpoint(a_machine, 443)));
  CHECK(!lets_call(ipv6_endpoint(io::ipv6_address::mapped(a_machine), 443)));
  CHECK(!lets_call(ipv4_endpoint({}, 443)));
  CHECK(!lets_call(ipv6_endpoint({}, 443)));
  CHECK(!lets_call(ipv6_endpoint(far6, 443)));
  CHECK(lets_call(loopback<ipv4_endpoint>()));
  CHECK(lets_call(loopback<ipv6_endpoint>()));
  // Outside the switch: in another adapter's network, just before and behind its own, and three
  // addresses of it that are no machine's.
  for (const std::uint32_t outside :
       {numbered(198, 51, 100, 7), numbered(172, 21, 16, 9), numbered(172, 20, 15, 255),
        numbered(172, 20, 32, 0), numbered(172, 20, 16, 0), numbered(172, 20, 31, 255),
        numbered(172, 20, 16, 1), std::uint32_t{0}})
    CHECK(let_machine(outside, made_up) != nullptr);
  CHECK(let_machine(numbered(172, 20, 16, 9), {made_up[0], made_up[1]}) != nullptr);
  CHECK(let_machine(numbered(172, 20, 16, 9), {}) != nullptr);
  CHECK(!lets_call(ipv4_endpoint(a_machine, 443))); // a refusal lets nothing through
  const auto [ended, said] = vtr::testing::panics_with([] {
    if (let_machine(numbered(172, 20, 16, 9), made_up) == nullptr &&
        lets_call(ipv4_endpoint(a_machine, 443)) &&
        lets_call(ipv6_endpoint(io::ipv6_address::mapped(a_machine), 443)) &&
        !lets_call(ipv4_endpoint(io::ipv4_address::from_octets(172, 20, 16, 10), 443)) &&
        !lets_call(ipv4_endpoint(far4, 443)) && !lets_call(ipv6_endpoint(far6, 443)) &&
        !lets_bind(ipv4_endpoint(a_machine, 0), true) &&
        let_machine(numbered(172, 20, 16, 10), made_up) != nullptr &&
        !lets_call(ipv4_endpoint(io::ipv4_address::from_octets(172, 20, 16, 10), 443)) &&
        lets_call(ipv4_endpoint(a_machine, 443)))
      vtr::panic("one machine and no other");
  });
  CHECK(ended);
  CHECK(said.find("one machine and no other") != std::string::npos);
}

TEST_CASE("iocp tests: a UDP socket that is connected off loopback ends the test program") {
  const auto [ended, said] = vtr::testing::panics_with([] {
    const port p; // Winsock
    const iocp::socket_address to = iocp::to_native(ipv4_endpoint(far4, 443));
    (void)::connect(::WSASocketW(AF_INET, SOCK_DGRAM, 0, nullptr, 0, 0),
                    reinterpret_cast<const ::sockaddr*>(to.bytes.data()), to.size);
  });
  CHECK(ended);
  CHECK(said.find("called another computer") != std::string::npos);
}

// --- waiting ------------------------------------------------------------------------------

TEST_CASE("iocp: the clock is the counter over its frequency, and never goes back") {
  LARGE_INTEGER frequency;
  REQUIRE(::QueryPerformanceFrequency(&frequency) != 0);
  const auto hz = static_cast<std::uint64_t>(frequency.QuadPart);
  const auto count = [] {
    LARGE_INTEGER at;
    ::QueryPerformanceCounter(&at);
    return static_cast<std::uint64_t>(at.QuadPart);
  };
  std::int64_t last = 0;
  for (int i = 0; i < 10'000; ++i) {
    const std::uint64_t before = count();
    const std::int64_t read = now().ns;
    const std::uint64_t after = count();
    REQUIRE(read >= last);
    REQUIRE(static_cast<std::uint64_t>(read) + allowed_ns(before, hz) >= exact_ns(before, hz));
    REQUIRE(static_cast<std::uint64_t>(read) <= exact_ns(after, hz));
    last = read;
  }
}

TEST_CASE("iocp: the clock's scale keeps its bound for 292 years at every frequency") {
  // Windows' own 10 MHz, the ACPI timer, the Arm and HPET counters, and time stamp counters.
  for (const std::uint64_t hz : {10'000'000ull, 3'579'545ull, 14'318'180ull, 19'200'000ull,
                                 24'000'000ull, 2'994'373'000ull, 4'200'000'001ull}) {
    const std::uint64_t scale = time::tick_scale::from_hz(hz).ns_mult;
    // The counter and the time are both signed 64-bit numbers: the first of them to run out.
    constexpr auto most = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    const std::uint64_t seconds = std::min(most / 1'000'000'000, most / hz);
    std::uint64_t last = 0;
    const auto check = [&](std::uint64_t ticks) {
      const std::uint64_t read = time::tick_scale::mul_shift32(ticks, scale);
      const std::uint64_t exact = exact_ns(ticks, hz);
      REQUIRE(read >= last);
      REQUIRE(read <= exact);
      REQUIRE(exact - read <= allowed_ns(ticks, hz));
      last = read;
    };
    // Runs of neighbouring counts, spread over the whole range.
    constexpr std::uint64_t runs = 1000;
    for (std::uint64_t run = 0; run <= runs; ++run)
      for (std::uint64_t i = 0; i < 100; ++i)
        check(seconds * hz / runs * run + i);
  }
}

TEST_CASE("iocp: wait ends at its deadline, never before, and within a system tick") {
  port p;
  REQUIRE(p.timer() == wait_timer::high_resolution);
  time::duration least = time::seconds(1);
  for (int i = 0; i < 20; ++i) {
    const auto deadline = now() + time::milliseconds(1);
    p.wait(deadline);
    const time::duration late = now() - deadline;
    CHECK(late.ns >= 0);
    least = std::min(least, late);
  }
  // The best of twenty: a busy machine delays some. A tick is 15.6 ms.
  CHECK(least < time::milliseconds(5));
  CHECK_EQ(p.stats().timer_arms, 20u);
}

TEST_CASE("iocp: without the high-resolution timer wait still ends after its deadline") {
  limited_pages pages{.allowed = 2};
  port p(pages.source(), wait_timer::system_tick);
  REQUIRE(p.timer() == wait_timer::system_tick);
  for (int i = 0; i < 5; ++i) {
    const auto deadline = now() + time::milliseconds(3);
    while (now() < deadline) // a tick may end just before it
      p.wait(deadline);
    CHECK(now() - deadline < time::seconds(1));
  }
  CHECK_EQ(p.stats().timer_arms, 0u);
  CHECK(p.stats().dequeues <= 15u); // blocked, not turned
}

TEST_CASE("iocp: a wait whose deadline passed returns at once") {
  port p;
  const auto start = now();
  for (int i = 0; i < 100; ++i)
    p.wait(start - time::seconds(1));
  CHECK(now() - start < time::milliseconds(500));
  CHECK_EQ(p.stats().timer_arms, 0u);
}

TEST_CASE("iocp: a completion ends a wait before its deadline, and the next deadline holds") {
  port p;
  fixed_buffer_pool<64, 1> pool;
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  arrival<ipv4_endpoint> got;
  io::cancel_source stop;
  auto t = receive(s, pool.try_acquire(), &got, stop.token());
  t.handle().resume();
  stop.request_cancel(); // its completion comes from Windows, not from the port's own list
  const auto start = now();
  p.wait(start + time::seconds(30)); // arms the timer far ahead
  CHECK(got.done);
  CHECK_EQ(p.stats().timer_arms, 1u);
  CHECK(now() - start < time::seconds(5));
  const auto deadline = now() + time::milliseconds(20); // earlier than the armed one
  p.wait(deadline);
  CHECK(now() >= deadline);
  CHECK(now() - deadline < time::seconds(5));
  const auto later = now() + time::milliseconds(20);
  p.wait(later); // the first timer is gone: it does not end this one
  CHECK(now() >= later);
}

TEST_CASE("iocp: poll asks Windows only while it holds operations") {
  port p;
  fixed_buffer_pool<64, 1> pool;
  for (int i = 0; i < 10; ++i)
    CHECK(!p.poll());
  CHECK_EQ(p.stats().dequeues, 0u);
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  arrival<ipv4_endpoint> got;
  {
    auto t = receive(s, pool.try_acquire(), &got);
    t.handle().resume();
    CHECK(!p.poll());
    CHECK_EQ(p.stats().dequeues, 1u);
  }
  CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
}

// --- slots --------------------------------------------------------------------------------

TEST_CASE("iocp: operations in flight grow the port's table past one chunk") {
  port p;
  constexpr std::uint32_t n = port::table_type::per_chunk + 2;
  static fixed_buffer_pool<64, n> pool;
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  {
    std::vector<task<void>> receives;
    std::vector<arrival<ipv4_endpoint>> got(n);
    for (std::uint32_t i = 0; i < n; ++i) {
      receives.push_back(receive(s, pool.try_acquire(), &got[i]));
      receives.back().handle().resume();
    }
    CHECK_EQ(p.in_flight(), std::size_t{n});
    CHECK_EQ(p.table().chunks_held(), 2u);
  }
  CHECK(turn_until(p, [&] { return pool.available() == n; }));
}

TEST_CASE("iocp: an operation that cannot get a slot's memory fails at once") {
  limited_pages pages{.allowed = 2}; // the table's directory and its first chunk
  {
    port p(pages.source());
    constexpr std::uint32_t n = port::table_type::per_chunk;
    static fixed_buffer_pool<64, n + 1> pool;
    auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
    {
      std::vector<task<void>> receives;
      std::vector<arrival<ipv4_endpoint>> got(n + 1);
      for (std::uint32_t i = 0; i <= n; ++i) {
        receives.push_back(receive(s, pool.try_acquire(), &got[i]));
        receives.back().handle().resume();
      }
      CHECK(got[n].done);
      CHECK(got[n].code == io::error::no_buffer_space);
      CHECK_EQ(p.in_flight(), std::size_t{n});
      CHECK_EQ(p.table().stats().exhausted, 1u);
      CHECK_EQ(pool.available(), 1u);
    }
    CHECK(turn_until(p, [&] { return pool.available() == n + 1; }));
  }
  CHECK_EQ(pages.taken, 0);
}

// --- connecting to a port nobody listens on, which Windows tries for two seconds -----------

TEST_CASE("iocp: a deadline ends a connect that Windows is still trying") {
  port p;
  const auto to = nobody(p);
  io::cancel_source stop;
  attempt a;
  auto t = try_connect(p, to, &a, stop.token());
  const auto start = now();
  t.handle().resume();
  const auto deadline = start + time::milliseconds(200);
  while (!a.done && now() < deadline)
    p.wait(deadline);
  REQUIRE(!a.done); // refused later than this, or the case proves nothing
  stop.request_cancel();
  CHECK(turn_until(p, [&] { return a.done; }));
  CHECK(a.code == io::error::canceled);
  CHECK(!a.connected);
  CHECK(now() - start < time::milliseconds(1500));
  CHECK_EQ(p.table().in_use(), 0u);
}

TEST_CASE("iocp: a connect canceled as soon as it started ends at once") {
  port p;
  const auto to = nobody(p);
  io::cancel_source stop;
  attempt a;
  auto t = try_connect(p, to, &a, stop.token());
  const auto start = now();
  t.handle().resume();
  REQUIRE(p.in_flight() == 1);
  stop.request_cancel();
  CHECK(!a.done); // from poll, not from the request
  CHECK(turn_until(p, [&] { return a.done; }));
  CHECK(a.code == io::error::canceled);
  CHECK(now() - start < time::milliseconds(1000));
}

TEST_CASE("iocp: a connect abandoned while Windows tries it closes its socket") {
  port p;
  const auto to = nobody(p);
  attempt a;
  const auto start = now();
  {
    auto t = try_connect(p, to, &a);
    t.handle().resume();
    REQUIRE(p.in_flight() == 1);
  }
  CHECK(turn_until(p, [&] { return p.in_flight() == 0; }));
  CHECK(now() - start < time::milliseconds(1000));
  CHECK_EQ(p.table().in_use(), 0u);
}

TEST_CASE("iocp: a connect to a port nobody listens on throws connection_refused") {
  port p;
  attempt a;
  CHECK(drive(p, try_connect(p, nobody(p), &a)));
  CHECK(a.threw == (caught{thrown::connection_failure, vtr::errc::connection_refused}));
}

TEST_CASE("iocp: only a machine that says it has no IPv6 is taken for one without") {
  refuse_sockets(1, WSAENOBUFS, 2); // after the two of IPv4: no socket just now
  const auto caught_now = io::testing::caught_from([] { const port p; });
  CHECK(caught_now == (caught{thrown::io_failure, vtr::errc::io_failure}));
  without_ipv6(true);
  CHECK(port().functions(true).connect == nullptr);
  without_ipv6(false);
  CHECK(port().functions(true).connect != nullptr);
}

// --- addresses and options ----------------------------------------------------------------

TEST_CASE("iocp: a datagram carries its source and the address it was sent to") {
  port p;
  fixed_buffer_pool<64, 4> pool;
  auto a = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  auto b = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  arrival<ipv4_endpoint> got;
  CHECK(drive(p, send(a, letter(pool), b.local_endpoint())));
  CHECK(drive(p, receive(b, pool.try_acquire(), &got)));
  REQUIRE(got.info.has_value());
  CHECK(got.info->source == a.local_endpoint());
  CHECK(got.info->destination == b.local_endpoint().address());

  auto a6 = iocp::udp6_socket::bind(p, loopback<ipv6_endpoint>());
  auto b6 = iocp::udp6_socket::bind(p, loopback<ipv6_endpoint>());
  arrival<ipv6_endpoint> got6;
  CHECK(drive(p, send(a6, letter(pool), b6.local_endpoint())));
  CHECK(drive(p, receive(b6, pool.try_acquire(), &got6)));
  REQUIRE(got6.info.has_value());
  CHECK(got6.info->source == a6.local_endpoint());
  CHECK(got6.info->destination == io::ipv6_address::loopback());
}

TEST_CASE("iocp: an IPv4 datagram reaches an IPv6 socket with mapped addresses") {
  port p;
  fixed_buffer_pool<64, 4> pool;
  const ipv6_endpoint mapped{loopback<ipv4_endpoint>()};
  auto six = iocp::udp6_socket::bind(p, mapped);
  auto four = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  CHECK(six.local_endpoint().is_v4());
  arrival<ipv6_endpoint> got;
  CHECK(drive(p, send(four, letter(pool), six.local_endpoint().v4())));
  CHECK(drive(p, receive(six, pool.try_acquire(), &got)));
  REQUIRE(got.info.has_value());
  CHECK(got.info->source == ipv6_endpoint{four.local_endpoint()});
  CHECK(got.info->destination == mapped.address());
}

TEST_CASE("iocp: an IPv4 client reaches an IPv6 listener and is seen mapped") {
  port p;
  auto listener = iocp::tcp6_listener::listen(p, ipv6_endpoint{loopback<ipv4_endpoint>()});
  iocp::tcp_stream client;
  iocp::tcp6_stream server;
  CHECK(drive(p, connect_into(p, listener.local_endpoint().v4(), &client)));
  CHECK(drive(p, accept_into(listener, &server)));
  CHECK(server.peer_endpoint() == ipv6_endpoint{client.local_endpoint()});
  CHECK(client.peer_endpoint() == listener.local_endpoint().v4());
}

TEST_CASE("iocp: a port taken throws address_in_use and leaves no socket open") {
  port p;
  constexpr caught taken{thrown::state_conflict, vtr::errc::address_in_use};
  const auto listener = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>());
  CHECK(caught_from([&] { (void)iocp::tcp_listener::listen(p, listener.local_endpoint()); }) ==
        taken);
  const unsigned before = open_handles();
  for (int i = 0; i < 50; ++i)
    (void)caught_from([&] { (void)iocp::tcp_listener::listen(p, listener.local_endpoint()); });
  CHECK(open_handles() < before + 25);
}

TEST_CASE("iocp: a refused bind carries Windows' own number") {
  port p;
  constexpr int unknown = 15'050; // no number that from_win32 knows
  for (const int code :
       std::initializer_list<int>{WSAEACCES, WSAEADDRNOTAVAIL, WSAEFAULT, WSAEMFILE, unknown}) {
    refuse_binds(1, code);
    unsigned number = 0;
    try {
      (void)iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
    } catch (const vtr::failure& why) {
      REQUIRE(why.domain() != nullptr);
      CHECK_EQ(std::string(why.domain()->name), std::string("Windows"));
      CHECK_EQ(std::string(why.what()), std::string(vtr::errc_name(why.code())));
      number = why.detail();
      CHECK(code != WSAEACCES || why.is(iocp::windows_code{10013}));
    }
    CHECK_EQ(number, static_cast<unsigned>(code));
    CHECK_EQ(refuse_binds(0, 0), 0);
  }
}

TEST_CASE("iocp: UDP sockets share a port only when both ask for it") {
  port p;
  constexpr caught taken{thrown::state_conflict, vtr::errc::address_in_use};
  const auto shared = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>(), {.reuse_address = true});
  const auto at = shared.local_endpoint();
  CHECK(caught_from([&] { (void)iocp::udp_socket::bind(p, at, {.reuse_address = true}); }) ==
        caught{});
  CHECK(caught_from([&] { (void)iocp::udp_socket::bind(p, at); }) == taken);
  // Not even one that asks may take the port of one that did not.
  const auto alone = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  CHECK(caught_from([&] {
          (void)iocp::udp_socket::bind(p, alone.local_endpoint(), {.reuse_address = true});
        }) == taken);
}

TEST_CASE("iocp: a bind to any port that Windows refuses is tried again, a few times") {
  port p;
  const auto server = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>());
  for (const int code : {WSAENOBUFS, WSAEADDRINUSE}) {
    // Sockets, listeners and outgoing connections alike.
    refuse_binds(3, code);
    CHECK(iocp::udp_socket::bind(p, loopback<ipv4_endpoint>()).local_endpoint().port() != 0);
    CHECK_EQ(refuse_binds(3, code), 0);
    CHECK(iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>()).local_endpoint().port() != 0);
    CHECK_EQ(refuse_binds(3, code), 0);
    attempt out;
    CHECK(drive(p, try_connect(p, server.local_endpoint(), &out)));
    CHECK(out.connected);
    CHECK_EQ(refuse_binds(1000, code), 0);
    // One that is refused every time ends: there is no port, whichever code said so.
    constexpr caught no_port{thrown::out_of_space, vtr::errc::no_buffer_space};
    CHECK(caught_from([&] { (void)iocp::udp_socket::bind(p, loopback<ipv4_endpoint>()); }) ==
          no_port);
    CHECK_EQ(refuse_binds(1000, code), 1000 - 8);
    attempt none;
    CHECK(drive(p, try_connect(p, server.local_endpoint(), &none)));
    CHECK(none.threw == no_port);
    CHECK_EQ(refuse_binds(0, 0), 1000 - 8);
  }
  // A port that the program names is asked for once, and so is one refused for good.
  refuse_binds(5, WSAEADDRINUSE);
  CHECK(caught_from([&] { (void)iocp::tcp_listener::listen(p, server.local_endpoint()); }) !=
        caught{});
  CHECK_EQ(refuse_binds(5, WSAEACCES), 4);
  CHECK(caught_from([&] { (void)iocp::udp_socket::bind(p, loopback<ipv4_endpoint>()); }) !=
        caught{});
  CHECK_EQ(refuse_binds(0, 0), 4);
}

namespace {
task<void> pair_without_port(port& p, caught* threw) {
  refuse_binds(1000, WSAENOBUFS, 1); // the listener gets its port, the connection none
  try {
    (void)co_await connected_pair<ipv4_endpoint>(p);
  } catch (const vtr::failure& failed) {
    *threw = {kind_of(failed), failed.code()};
  }
  refuse_binds(0, 0);
}
} // namespace

TEST_CASE("iocp: the tests' pair of streams ends with the connection's failure, not in a wait") {
  port p;
  caught threw;
  CHECK(drive(p, pair_without_port(p, &threw), time::seconds(5)));
  CHECK(threw == (caught{thrown::out_of_space, vtr::errc::no_buffer_space}));
  CHECK_EQ(p.in_flight(), 0u);
}

TEST_CASE("iocp: a port destroyed before a socket with an operation panics; it waits for none") {
  CHECK(vtr::testing::panics([] {
    // A port that waits for that operation ends this process as one that did not panic.
    ::CloseHandle(::CreateThread(
        nullptr, 0,
        [](void*) -> DWORD {
          ::Sleep(3000);
          ::ExitProcess(0);
        },
        nullptr, 0, nullptr));
    // On the heap and not freed again: the socket is to outlive the port.
    auto* listener = new iocp::tcp_listener;
    port p;
    *listener = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>());
    start_detached(accept_into(*listener, new iocp::tcp_stream));
  }));
}

namespace {
task<void> connect_pairs(port& p, std::vector<iocp::tcp_stream>& all, std::size_t count) {
  auto door = iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>());
  while (all.size() < count) {
    all.push_back(std::move(*co_await iocp::connect(p, door.local_endpoint())));
    all.push_back(std::move(*co_await door.accept()));
  }
}
// Reads a stream until it is closed, and then turns to a socket of its own that is open: it
// sends to itself for ever, or only waits.
task<void> read_then_use_another(port& p, iocp::tcp_stream& stream, bool sends) {
  std::array<std::byte, 8> room;
  std::array<std::byte, 1> sent{};
  auto own = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  try {
    (void)co_await stream.read(vtr::lease::borrow(room));
  } catch (const vtr::state_conflict&) { // closed
  }
  for (;;) {
    if (sends) {
      lease one = vtr::lease::borrow(sent);
      one.commit(1);
      (void)co_await own.send_to(std::move(one), own.local_endpoint());
    }
    (void)co_await own.receive_from(vtr::lease::borrow(room));
  }
}
} // namespace

TEST_CASE("iocp: a coroutine that starts anew on an open socket while the port goes is named") {
  for (const bool sends : {true, false}) {
    const auto start = now();
    const auto [panicked, text] = vtr::testing::panics_with([sends] {
      ::CloseHandle(::CreateThread( // a port that goes on for ever
          nullptr, 0,
          [](void*) -> DWORD {
            ::Sleep(10'000);
            ::ExitProcess(0);
          },
          nullptr, 0, nullptr));
      std::vector<iocp::tcp_stream> pair;
      port p;
      VTR_ASSERT(drive(p, connect_pairs(p, pair, 2)));
      start_detached(read_then_use_another(p, pair.front(), sends));
      pair.front().close();
      pair.back().close();
    });
    CHECK(panicked && text.contains("started another operation on an open socket"));
    CHECK(now() - start < time::seconds(4)); // not when Windows' time is up
  }
}

TEST_CASE("iocp: a port that Windows does not let go panics after five seconds and says why") {
  const auto start = now();
  const auto [panicked, text] = vtr::testing::panics_with([] {
    port p;
    p.packet_due(); // as of a packet that never comes
  });
  CHECK(panicked && text.contains("does not let go of it"));
  CHECK(now() - start < time::seconds(20));
}

namespace {
// Reads until the stream is closed, and then is busy for longer than ~port waits for Windows.
task<void> read_and_be_busy(iocp::tcp_stream& stream, bool busy) {
  std::array<std::byte, 4> room;
  bool closed = false;
  try {
    (void)co_await stream.read(vtr::lease::borrow(room));
  } catch (const vtr::state_conflict&) {
    closed = true;
  }
  if (closed && busy)
    ::Sleep(5200);
}
} // namespace

TEST_CASE("iocp: a port that resumes a slow coroutine while it goes takes back the rest") {
  CHECK(vtr::testing::holds_in_child([] {
    // More than one call to Windows gives back, so that some are left after the slow one.
    constexpr std::size_t count = 80;
    std::vector<iocp::tcp_stream> all;
    all.reserve(count);
    {
      port p;
      if (!drive(p, connect_pairs(p, all, count)))
        return false;
      for (iocp::tcp_stream& each : all)
        start_detached(read_and_be_busy(each, &each == &all.front()));
      for (iocp::tcp_stream& each : all)
        each.close();
    }
    return true;
  }));
}

namespace {
// A socket sends to a port nobody holds; one that did not ask for the report then sends to
// itself. What its first receive gets.
template <class E>
arrival<E> after_unreachable(bool report) {
  port p;
  fixed_buffer_pool<64, 4> pool;
  auto s = iocp::basic_udp_socket<E>::bind(p, loopback<E>(), {.report_unreachable = report});
  arrival<E> got;
  start_detached(receive(s, pool.try_acquire(), &got));
  // Another program may take the port, and Windows limits these reports for the whole
  // machine: send again, to another port, when none came within a second.
  for (int tries = 0; tries < (report ? 10 : 1) && !got.done; ++tries) {
    const E nobody = iocp::basic_udp_socket<E>::bind(p, loopback<E>()).local_endpoint();
    CHECK(drive(p, send(s, letter(pool), nobody)));
    (void)turn_until(p, [&] { return got.done; });
  }
  if (!report)
    CHECK(drive(p, send(s, letter(pool), s.local_endpoint())));
  REQUIRE(turn_until(p, [&] { return got.done; }));
  return got;
}
} // namespace

TEST_CASE("iocp: a port unreachable ends a receive only on a socket that asked for it") {
  CHECK(after_unreachable<ipv4_endpoint>(false).info.has_value());
  CHECK(after_unreachable<ipv6_endpoint>(false).info.has_value());
  CHECK(!after_unreachable<ipv4_endpoint>(true).info.has_value());
  CHECK(!after_unreachable<ipv6_endpoint>(true).info.has_value());
}

TEST_CASE("iocp: a datagram larger than UDP carries throws message_too_long") {
  port p;
  static fixed_buffer_pool<70000, 1> pool;
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  lease buffer = pool.try_acquire();
  buffer.commit(70000);
  caught threw;
  CHECK(drive(p, send(s, std::move(buffer), s.local_endpoint(), &threw)));
  CHECK(threw == (caught{thrown::invalid_argument, vtr::errc::message_too_long}));
  CHECK_EQ(pool.available(), 1u);
}

namespace {
task<void> nodelay_pair(port& p, bool nodelay, iocp::tcp_stream* a, iocp::tcp_stream* b) {
  auto listener =
      iocp::tcp_listener::listen(p, loopback<ipv4_endpoint>(), 16, {.nodelay = nodelay});
  auto s = co_await iocp::connect(p, listener.local_endpoint(), {}, {.nodelay = nodelay});
  VTR_ASSERT(s.has_value());
  *a = std::move(*s);
  co_await accept_into(listener, b);
}
} // namespace

TEST_CASE("iocp: TCP_NODELAY is the application's choice, off by default") {
  port p;
  for (const bool nodelay : {false, true}) {
    iocp::tcp_stream a, b;
    CHECK(drive(p, nodelay_pair(p, nodelay, &a, &b)));
    CHECK_EQ(option_of(a.socket(), IPPROTO_TCP, TCP_NODELAY) != 0, nodelay);
    CHECK_EQ(option_of(b.socket(), IPPROTO_TCP, TCP_NODELAY) != 0, nodelay);
  }
}

TEST_CASE("iocp: set_ttl sets the hops of unicast and multicast datagrams; 0 restores them") {
  port p;
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  const int usual = option_of(s.socket(), IPPROTO_IP, IP_TTL);
  s.set_ttl(7);
  CHECK_EQ(option_of(s.socket(), IPPROTO_IP, IP_TTL), 7);
  CHECK_EQ(option_of(s.socket(), IPPROTO_IP, IP_MULTICAST_TTL), 7);
  s.set_ttl(0);
  CHECK_EQ(option_of(s.socket(), IPPROTO_IP, IP_TTL), usual);
  CHECK_EQ(option_of(s.socket(), IPPROTO_IP, IP_MULTICAST_TTL), 1);
  auto six = iocp::udp6_socket::bind(p, loopback<ipv6_endpoint>());
  six.set_ttl(9);
  CHECK_EQ(option_of(six.socket(), IPPROTO_IPV6, IPV6_UNICAST_HOPS), 9);
  s.close();
  CHECK(caught_from([&] { s.set_ttl(7); }) == (caught{thrown::state_conflict, vtr::errc::closed}));
}

// The options alone: Windows cuts nothing on its way to itself, and a test goes no further. Nor
// does one bind to every address, where both options are asked for.
TEST_CASE(
    "iocp: never_fragment sets the option of the bound family, and is false without a socket") {
  port p;
  auto s = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  CHECK(option_of(s.socket(), IPPROTO_IP, IP_MTU_DISCOVER) != IP_PMTUDISC_PROBE);
  CHECK(s.never_fragment());
  CHECK_EQ(option_of(s.socket(), IPPROTO_IP, IP_MTU_DISCOVER), int{IP_PMTUDISC_PROBE});
  auto six = iocp::udp6_socket::bind(p, loopback<ipv6_endpoint>());
  CHECK(six.never_fragment());
  CHECK_EQ(option_of(six.socket(), IPPROTO_IPV6, IPV6_MTU_DISCOVER), int{IP_PMTUDISC_PROBE});
  auto mapped = iocp::udp6_socket::bind(p, ipv6_endpoint{loopback<ipv4_endpoint>()});
  CHECK(mapped.never_fragment());
  CHECK_EQ(option_of(mapped.socket(), IPPROTO_IP, IP_MTU_DISCOVER), int{IP_PMTUDISC_PROBE});
  s.close();
  CHECK(!s.never_fragment());
  six.close();
  CHECK(!six.never_fragment());
}

namespace {
// A packet source that asks to be served again in every pass while `again`, and says it
// delivered something.
struct scripted_source : iocp::packet_source {
  explicit scripted_source(port& on) : at(on) {
    pass = [](iocp::packet_source& s, bool) noexcept {
      auto& self = static_cast<scripted_source&>(s);
      ++self.passes;
      if (self.other != nullptr)
        self.at.withdraw(*self.other);
      if (self.again)
        self.at.serve(self);
      return true;
    };
    packet = [](iocp::packet_source&) noexcept { return false; };
  }
  scripted_source(const scripted_source&) = delete;
  scripted_source& operator=(const scripted_source&) = delete;
  ~scripted_source() { at.withdraw(*this); }
  port& at;
  bool again = true;
  int passes = 0;
  scripted_source* other = nullptr; // withdrawn in this one's pass
};
} // namespace

TEST_CASE("iocp: a packet source that always has something does not starve a socket") {
  port p;
  port senders; // of its own, or the send's end would turn the port's loop
  fixed_buffer_pool<2048, 4> pool;
  auto from = iocp::udp_socket::bind(senders, loopback<ipv4_endpoint>());
  auto to = iocp::udp_socket::bind(p, loopback<ipv4_endpoint>());
  scripted_source busy(p);
  p.serve(busy);
  arrival<ipv4_endpoint> got;
  start_detached(receive(to, pool.try_acquire(), &got));
  p.wait(now() + time::milliseconds(1)); // the receive's start is behind it
  start_detached(send(from, letter(pool), to.local_endpoint()));
  for (int i = 0; i < 1000 && !got.done; ++i)
    p.wait(now() + time::milliseconds(1));
  CHECK(got.info.has_value());
  to.close();
  while (p.in_flight() != 0) // before the pool goes
    p.poll();
  senders.poll();
}

TEST_CASE("iocp: a packet source is asked once per pass, and only when it asked to be") {
  port p;
  scripted_source source(p);
  p.poll();
  CHECK_EQ(source.passes, 0);
  p.serve(source);
  p.serve(source); // once is enough
  p.poll();
  CHECK_EQ(source.passes, 1);
  source.again = false;
  const auto start = now();
  p.wait(start + time::seconds(2)); // it delivers, so the port does not sleep
  CHECK(now() - start < time::seconds(1));
  CHECK_EQ(source.passes, 2);
  p.poll();
  CHECK_EQ(source.passes, 2);
}

namespace {
// A source that delivers nothing and has a deadline while `at` is set.
struct timed_source : iocp::packet_source {
  explicit timed_source(port& on) : owner(on) {
    pass = [](iocp::packet_source& s, bool blocking) noexcept {
      auto& self = static_cast<timed_source&>(s);
      if (blocking && self.at)
        self.owner.wake_by(*self.at);
      return false;
    };
    packet = [](iocp::packet_source&) noexcept { return false; };
  }
  timed_source(const timed_source&) = delete;
  timed_source& operator=(const timed_source&) = delete;
  ~timed_source() { owner.withdraw(*this); }
  port& owner;
  std::optional<time::instant> at;
};
} // namespace

TEST_CASE("iocp: a wait ends by a packet source's deadline, and the next wait forgets it") {
  port p;
  timed_source source(p);
  const auto start = now();
  source.at = start + time::milliseconds(30);
  p.serve(source);
  p.wait(start + time::seconds(5));
  const auto took = now() - start;
  CHECK(took >= time::milliseconds(30));
  CHECK(took < time::seconds(1));
  // Asked again without a deadline: the wait's own holds.
  source.at.reset();
  p.serve(source);
  const auto again = now();
  p.wait(again + time::milliseconds(60));
  CHECK(now() - again >= time::milliseconds(60));
  // The earlier of the two ends a wait.
  const auto last = now();
  source.at = last + time::seconds(5);
  p.serve(source);
  p.wait(last + time::milliseconds(20));
  CHECK(now() - last < time::seconds(1));
}

TEST_CASE("iocp: a packet source withdrawn during a pass is not asked again") {
  port p;
  scripted_source first(p);
  scripted_source second(p);
  first.other = &second;
  p.serve(second);
  p.serve(first); // the last to ask is the first served
  p.poll();
  p.poll();
  CHECK_EQ(first.passes, 2);
  CHECK_EQ(second.passes, 0);
}

TEST_CASE("iocp: Windows error codes map to io::error") {
  using io::error;
  const std::pair<DWORD, error> cases[] = {{ERROR_OPERATION_ABORTED, error::canceled},
                                           {WSAECONNRESET, error::connection_reset},
                                           {ERROR_NETNAME_DELETED, error::connection_reset},
                                           {WSAECONNREFUSED, error::connection_refused},
                                           {ERROR_CONNECTION_REFUSED, error::connection_refused},
                                           {ERROR_PORT_UNREACHABLE, error::connection_refused},
                                           {WSAECONNABORTED, error::connection_aborted},
                                           {ERROR_CONNECTION_ABORTED, error::connection_aborted},
                                           {WSAETIMEDOUT, error::timed_out},
                                           {ERROR_SEM_TIMEOUT, error::timed_out},
                                           {WSAENOTCONN, error::not_connected},
                                           {WSAEISCONN, error::already_connected},
                                           {WSAEADDRINUSE, error::address_in_use},
                                           {WSAEADDRNOTAVAIL, error::address_unavailable},
                                           {WSAENETUNREACH, error::network_unreachable},
                                           {ERROR_NETWORK_UNREACHABLE, error::network_unreachable},
                                           {WSAEHOSTUNREACH, error::host_unreachable},
                                           {ERROR_HOST_UNREACHABLE, error::host_unreachable},
                                           {WSAENOBUFS, error::no_buffer_space},
                                           {ERROR_NO_SYSTEM_RESOURCES, error::no_buffer_space},
                                           {WSAEMFILE, error::no_descriptors},
                                           {WSAEMSGSIZE, error::message_too_long},
                                           {ERROR_MORE_DATA, error::message_too_long},
                                           {ERROR_INVALID_USER_BUFFER, error::message_too_long},
                                           {WSAEINVAL, error::invalid_argument},
                                           {WSAENOTSOCK, error::closed},
                                           {WSAEOPNOTSUPP, error::unsupported},
                                           {WSAEAFNOSUPPORT, error::unsupported},
                                           {ERROR_NOT_SUPPORTED, error::unsupported},
                                           {ERROR_INVALID_FUNCTION, error::unsupported},
                                           {ERROR_DISK_FULL, error::no_space},
                                           {ERROR_HANDLE_DISK_FULL, error::no_space},
                                           {ERROR_WRITE_PROTECT, error::read_only},
                                           {ERROR_GEN_FAILURE, error::io_failure}};
  for (const auto& [code, want] : cases) {
    if (iocp::from_win32(code) != want)
      std::fprintf(stderr, "  code %lu -> %s\n", code,
                   io::to_string(iocp::from_win32(code)).data());
    CHECK(iocp::from_win32(code) == want);
  }
}

// What an engine holds: nothing before its first use, more as use rises, never a limit that
// nobody set, and a reason for each refusal. The refusals by Windows are injected.
#include "../src/native.hpp"
#include "fixtures.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

using namespace vtr;
using namespace vtr::rio::testing;
using io::ipv4_endpoint;
using rio::resource;

namespace {
constexpr std::uint32_t buffer = 4096;
constexpr std::size_t in_first = rio::registered_pool::first_region / buffer;

std::vector<lease> take(rio::engine& on, std::size_t count) {
  std::vector<lease> taken;
  for (std::size_t i = 0; i < count; ++i)
    taken.push_back(on.buffers().try_acquire());
  return taken;
}
bool all_there(const std::vector<lease>& taken) {
  return std::ranges::none_of(taken, [](const lease& each) { return each.empty(); });
}

struct streams {
  rio::tcp_stream left;
  rio::tcp_stream right;
};
task<void> connect(rio::engine& on, streams* out) {
  auto [a, b] = co_await connected_pair<ipv4_endpoint>(on);
  out->left = std::move(a);
  out->right = std::move(b);
}
streams connected(rio::engine& on) {
  streams made;
  REQUIRE(drive(on.owner(), connect(on, &made)));
  return made;
}
using ordinary = iocp::tcp_stream;
task<void> connect_sockets(iocp::port& p, ordinary* peer, ordinary* own) {
  auto [a, b] = co_await connected_sockets<ipv4_endpoint>(p, false);
  *peer = std::move(a);
  *own = std::move(b);
}
struct sockets {
  ordinary peer;
  ordinary own;
};
sockets open_sockets(iocp::port& p) {
  sockets made;
  REQUIRE(drive(p, connect_sockets(p, &made.peer, &made.own)));
  return made;
}

// Writes `bytes` from where they are, and compares what the other end reads.
task<void> cross(streams& over, std::span<const std::byte> bytes, bool* same) {
  const auto sent = co_await over.left.write(bytes);
  if (!sent)
    co_return;
  std::size_t at = 0;
  while (at < bytes.size()) {
    const auto got = co_await over.right.read();
    if (!got || got->empty())
      co_return;
    const auto part = got->bytes();
    if (part.size() > bytes.size() - at ||
        !std::ranges::equal(part, bytes.subspan(at, part.size())))
      co_return;
    at += part.size();
  }
  *same = true;
}
bool crosses(rio::engine& on, streams& over, std::span<const std::byte> bytes) {
  bool same = false;
  return drive(on.owner(), cross(over, bytes, &same)) && same;
}

task<void> send_one(rio::udp_socket& from, lease bytes, ipv4_endpoint to, unsigned* sent) {
  const auto done = co_await from.send_to(std::move(bytes), to);
  *sent += done.status.has_value();
}
task<void> receive_one(rio::udp_socket& at, lease into, std::vector<int>* got) {
  const auto in = co_await at.receive_from(std::move(into));
  if (in.status)
    got->push_back(std::to_integer<int>(in.buffer.bytes()[0]));
}

// The real functions, back in place when it goes out of scope.
struct replaced {
  RIO_EXTENSION_FUNCTION_TABLE real = rio::functions();
  replaced() = default;
  replaced(const replaced&) = delete;
  replaced& operator=(const replaced&) = delete;
  ~replaced() { rio::functions() = real; }
};
decltype(RIO_EXTENSION_FUNCTION_TABLE::RIORegisterBuffer) real_register = nullptr;
decltype(RIO_EXTENSION_FUNCTION_TABLE::RIOResizeCompletionQueue) real_resize = nullptr;
decltype(RIO_EXTENSION_FUNCTION_TABLE::RIOCreateRequestQueue) real_create = nullptr;
DWORD most = 0;        // the largest registration or queue that a replaced function lets through
unsigned refusals = 0; // how often one still has to refuse, or has refused
} // namespace

// --- growth -------------------------------------------------------------------------------

TEST_CASE("rio: an engine takes buffers as they are used, doubles them, and keeps them") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  CHECK_EQ(on.regions().regions(), 0u);
  CHECK_EQ(on.locked_bytes(), rio::engine::unread_bytes);
  {
    const auto some = take(on, in_first);
    CHECK(all_there(some));
    CHECK_EQ(on.regions().regions(), 1u);
    CHECK_EQ(on.buffers().count(), in_first);
    const auto more = take(on, 3 * in_first + 1);
    CHECK(all_there(more));
    CHECK_EQ(on.regions().regions(), 4u); // 16, 16, 32 and 64
    CHECK_EQ(on.buffers().count(), 8 * in_first);
  }
  const std::size_t peak = on.locked_bytes();
  CHECK_EQ(peak, rio::engine::unread_bytes + 8 * in_first * buffer);
  const auto again = take(on, 8 * in_first);
  CHECK(all_there(again));
  CHECK_EQ(on.locked_bytes(), peak);
  CHECK(on.last_refusal().what == resource::none);
}

TEST_CASE("rio: one step of growth is at most largest_region") {
  iocp::port p;
  rio::engine on(p, roomy(rio::registered_pool::largest_region));
  const auto three = take(on, 3); // not doubled to four
  CHECK(all_there(three));
  CHECK_EQ(on.buffers().count(), 3u);
}

TEST_CASE("rio: a large pool grows by 2 MiB at a time, however much it has") {
  iocp::port p;
  constexpr std::uint32_t large = 65536;
  rio::engine on(p, roomy(large));
  std::vector<lease> taken;
  std::size_t steps = 0;
  while (on.buffers().count() < 16 * 1024 * 1024 / large) {
    const std::size_t before = on.locked_bytes();
    taken.push_back(on.buffers().try_acquire());
    REQUIRE(!taken.back().empty());
    const std::size_t added = on.locked_bytes() - before;
    CHECK(added <= 2 * 1024 * 1024);
    steps += added != 0;
  }
  // To 2 MiB in six steps, then seven of 2 MiB.
  CHECK_EQ(steps, 13u);
  CHECK_EQ(on.regions().regions(), 13u);
}

TEST_CASE("rio: bytes in any region are sent from where they are, and received into any") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  auto over = connected(on);
  auto taken = take(on, 4 * in_first);
  REQUIRE(all_there(taken));
  CHECK_EQ(on.regions().regions(), 3u);
  for (std::size_t i = 0; i < taken.size(); ++i) {
    const auto bytes = taken[i].append(buffer);
    for (std::size_t at = 0; at < bytes.size(); ++at)
      bytes[at] = static_cast<std::byte>(i * 7 + at);
    const rio::registered_memory* home = on.regions().region_of(bytes);
    REQUIRE(home != nullptr);
    CHECK(home->contains(bytes));
  }
  for (lease& each : taken) {
    CHECK(crosses(on, over, each.bytes()));
    each.reset(); // the reads use it next
  }
}

TEST_CASE("rio: the completion queue grows with requests under way, and loses none") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  fixed_buffer_pool<2048, 64> pool;
  constexpr rio::datagram_limits limits{
      .receives = 32, .receive_size = 100, .sends = 32, .send_size = 100};
  const auto bound = [&] { return rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), limits); };
  auto first = bound();
  CHECK_EQ(on.queue_size(), 64u); // full of its requests
  unsigned sent = 0;
  std::vector<int> got;
  for (int i = 0; i < 16; ++i) {
    lease out = pool.try_acquire();
    out.append(1)[0] = static_cast<std::byte>(i);
    start_detached(send_one(first, std::move(out), first.local_endpoint(), &sent));
    start_detached(receive_one(first, pool.try_acquire(), &got));
  }
  // Commits them, so that some have ended and wait in the queue while it grows.
  p.poll();
  std::vector<rio::udp_socket> others;
  for (int i = 0; i < 4; ++i)
    others.push_back(bound());
  CHECK_EQ(on.reserved(), 5u * 64);
  CHECK_EQ(on.queue_size(), 512u);
  CHECK(turn_until(p, [&] { return sent == 16 && got.size() == 16; }));
  std::vector<int> expected;
  for (int i = 0; i < 16; ++i)
    expected.push_back(i);
  CHECK(got == expected);
}

TEST_CASE("rio: the completion queue keeps places for the requests of closed sockets") {
  iocp::port p;
  rio::engine on(p, roomy(0));
  constexpr rio::datagram_limits limits{
      .receives = 32, .receive_size = 100, .sends = 32, .send_size = 100};
  rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), limits).close();
  CHECK_EQ(on.reserved(), 0u); // but its 32 receives have not come back
  const auto next = rio::udp_socket::bind(on, loopback<ipv4_endpoint>(), limits);
  CHECK_EQ(on.queue_size(), 128u);
}

TEST_CASE("rio: without a limit no connection gives way, however many are closing") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  std::vector<sockets> made;
  for (int i = 0; i < 60; ++i)
    made.push_back(open_sockets(p));
  for (int i = 0; i < 60; ++i)
    adopted(on, std::move(made[static_cast<std::size_t>(i)].own)).close();
  CHECK_EQ(on.connections(), 60u);
  CHECK_EQ(on.closing(), 60u);
  CHECK_EQ(on.stats().closed_evicted, 0u);
  for (sockets& each : made)
    each.peer.close();
  CHECK(turn_until(p, [&] { return on.connections() == 0; }));
  CHECK_EQ(on.stats().closed_clean, 60u);
}

// --- refusals by Windows, by injection only -----------------------------------------------

namespace {
RIO_BUFFERID PASCAL register_up_to_most(PCHAR at, DWORD size) {
  if (size <= most)
    return real_register(at, size);
  ::WSASetLastError(WSAENOBUFS);
  return RIO_INVALID_BUFFERID;
}
BOOL PASCAL resize_up_to_most(RIO_CQ queue, DWORD size) {
  if (size <= most)
    return real_resize(queue, size);
  ::WSASetLastError(WSAENOBUFS);
  return FALSE;
}
RIO_RQ PASCAL create_after_refusals(SOCKET socket, ULONG receives, ULONG receive_parts, ULONG sends,
                                    ULONG send_parts, RIO_CQ received, RIO_CQ sent, PVOID context) {
  if (refusals == 0)
    return real_create(socket, receives, receive_parts, sends, send_parts, received, sent, context);
  --refusals;
  ::WSASetLastError(WSAENOBUFS);
  return RIO_INVALID_RQ;
}
} // namespace

TEST_CASE("rio: where Windows refuses a region, a smaller one serves; then the reason is told") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  const replaced calls;
  real_register = calls.real.RIORegisterBuffer;
  most = 3 * buffer;
  rio::functions().RIORegisterBuffer = &register_up_to_most;
  auto two = take(on, 2);
  CHECK(all_there(two));
  CHECK_EQ(on.buffers().count(), 2u); // 16, 8 and 4 were refused
  CHECK(on.last_refusal().what == resource::none);
  most = 0;
  CHECK(on.buffers().try_acquire().empty());
  CHECK(on.last_refusal().what == resource::registration);
  CHECK_EQ(on.last_refusal().windows_error, std::uint32_t{WSAENOBUFS});
  CHECK_EQ(on.locked_bytes(), rio::engine::unread_bytes + 2 * buffer);
  most = 0xffff'ffff; // and later there is memory again
  CHECK(!on.buffers().try_acquire().empty());
}

TEST_CASE("rio: a queue that cannot double grows to what is needed, or refuses the socket") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  const replaced calls;
  real_resize = calls.real.RIOResizeCompletionQueue;
  most = 70;
  rio::functions().RIOResizeCompletionQueue = &resize_up_to_most;
  const auto bound = [&](std::uint32_t receives) {
    return rio::udp_socket::bind(
        on, loopback<ipv4_endpoint>(),
        {.receives = receives, .receive_size = 100, .sends = 1, .send_size = 100});
  };
  const auto full = bound(63);
  const auto more = bound(5);
  CHECK_EQ(on.queue_size(), 70u);
  CHECK(on.last_refusal().what == resource::none);
  auto made = open_sockets(p);
  const auto refused = rio::tcp_stream::adopt(on, std::move(made.own));
  CHECK(!refused && refused.error() == io::error::no_buffer_space);
  CHECK(on.last_refusal().what == resource::completion_queue);
  CHECK_EQ(on.last_refusal().windows_error, std::uint32_t{WSAENOBUFS});
  CHECK(made.own.socket() != iocp::no_socket);
  CHECK_EQ(on.connections(), 0u);
  most = 0xffff'ffff;
  const auto later = rio::tcp_stream::adopt(on, std::move(made.own));
  CHECK(later.has_value());
}

TEST_CASE("rio: where Windows has no memory for a queue, closing connections make room") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  std::vector<sockets> made;
  for (int i = 0; i < 4; ++i)
    made.push_back(open_sockets(p));
  for (int i = 0; i < 3; ++i)
    adopted(on, std::move(made[static_cast<std::size_t>(i)].own)).close();
  const replaced calls;
  real_create = calls.real.RIOCreateRequestQueue;
  refusals = 2;
  rio::functions().RIOCreateRequestQueue = &create_after_refusals;
  const auto stream = rio::tcp_stream::adopt(on, std::move(made[3].own));
  CHECK(stream.has_value());
  CHECK_EQ(on.stats().closed_evicted, 2u);
  CHECK_EQ(on.closing(), 1u);
  CHECK(on.last_refusal().what == resource::none);
}

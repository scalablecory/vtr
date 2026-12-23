// A stream's slot: where it waits for data without holding a buffer, when it takes a buffer
// instead, and when it goes back.
#include "stream_steps.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

using namespace vtr;
using namespace vtr::rio::testing;
using io::testing::caught_from;
using io::testing::thrown;

namespace {
constexpr std::uint32_t slot = 1024;
constexpr std::uint32_t buffer = 4096;
constexpr rio::stream_options slotted{.slot_bytes = slot};

struct streams {
  iocp::port events;
  rio::engine on;
  pair ends;
  explicit streams(rio::engine_options options = roomy(buffer), rio::stream_options each = slotted)
      : on(events, options), ends(registered_pair(on, each)) {}

  void send(std::span<const std::byte> bytes) {
    ended sent;
    REQUIRE(drive(events, write(ends.left, bytes, &sent)));
    REQUIRE(sent.ok);
  }
  // The server's answer, which nobody reads.
  void answer() {
    ended sent;
    const auto bytes = pattern(10);
    REQUIRE(drive(events, write(ends.right, bytes, &sent)));
    REQUIRE(sent.ok);
  }
  // The server's next bytes, into `all` too.
  std::size_t next(std::vector<std::byte>* all = nullptr) {
    ended in;
    REQUIRE(drive(events, read(ends.right, &in)));
    REQUIRE(in.ok);
    if (all != nullptr)
      all->insert(all->end(), in.got.bytes().begin(), in.got.bytes().end());
    return in.got.size();
  }
  // The buffers that a read holds while it waits for nothing. It is canceled then; its
  // receive stays.
  std::size_t waiting_holds() {
    io::cancel_source cancel;
    ended in;
    start_detached(read(ends.right, &in, cancel.token()));
    const std::size_t held = leased(on);
    cancel.request_cancel();
    REQUIRE(turn_until(events, [&] { return in.done; }));
    REQUIRE(is_value(in, io::error::canceled));
    return held;
  }
};
} // namespace

TEST_CASE("rio: a read waiting on an idle connection holds no buffer") {
  streams s;
  ended in;
  start_detached(read(s.ends.right, &in));
  CHECK_EQ(leased(s.on), 0u);
  CHECK_EQ(s.on.buffers().stats().live_bytes, 0u);
  const auto bytes = pattern(100);
  s.send(bytes);
  CHECK(turn_until(s.events, [&] { return in.done; }));
  REQUIRE(in.ok);
  CHECK(std::ranges::equal(in.got.bytes(), bytes));
  CHECK_EQ(leased(s.on), 1u); // the reader's lease
  in.got.reset();
  CHECK_EQ(s.waiting_holds(), 0u); // and the next one waits so again
}

TEST_CASE("rio: a message longer than the slot arrives whole and in order") {
  streams s;
  const auto bytes = pattern(3 * buffer + 77);
  std::vector<std::byte> got;
  ended in;
  start_detached(read(s.ends.right, &in));
  s.send(bytes);
  CHECK(turn_until(s.events, [&] { return in.done; }));
  REQUIRE(in.ok);
  CHECK_EQ(in.got.size(), slot);
  got.assign(in.got.bytes().begin(), in.got.bytes().end());
  std::size_t largest = 0;
  while (got.size() < bytes.size())
    largest = std::max(largest, s.next(&got));
  CHECK(got == bytes);
  CHECK_EQ(largest, buffer); // what follows the slot's bytes comes in buffers
}

TEST_CASE("rio: after a receive that fits a slot, the stream waits in its slot again") {
  streams s;
  s.send(pattern(slot + 10));
  CHECK_EQ(s.next(), slot);
  CHECK_EQ(s.next(), 10u);
  CHECK_EQ(s.waiting_holds(), 0u);
}

TEST_CASE("rio: after an answer to all that came, the stream waits in its slot again") {
  streams s;
  s.send(pattern(slot + 2000));
  CHECK_EQ(s.next(), slot);
  CHECK_EQ(s.next(), 2000u);
  s.answer();
  CHECK_EQ(s.waiting_holds(), 0u);
}

TEST_CASE("rio: a stream whose peer sends much and gets no answer waits with one buffer") {
  streams s;
  s.send(pattern(slot + 2000));
  CHECK_EQ(s.next(), slot);
  CHECK_EQ(s.next(), 2000u);
  CHECK_EQ(s.waiting_holds(), 1u);
  // Until the peer sends again.
  s.send(pattern(10));
  CHECK_EQ(s.next(), 10u);
  CHECK_EQ(s.waiting_holds(), 0u);
}

TEST_CASE("rio: writes between the reads of a long transfer do not bring it back to the slot") {
  streams s;
  const auto bytes = pattern(slot + 4 * buffer);
  s.send(bytes);
  std::vector<std::byte> got;
  CHECK_EQ(s.next(&got), slot);
  for (int i = 0; i < 4; ++i) {
    s.answer();
    CHECK_EQ(s.next(&got), buffer);
  }
  CHECK(got == bytes);
}

TEST_CASE("rio: bytes in the slot wait for a canceled read's successor") {
  streams s;
  CHECK_EQ(s.waiting_holds(), 0u); // its receive stays
  const auto bytes = pattern(100);
  s.send(bytes);
  CHECK(!turn_until(s.events, [] { return false; }, 5));
  CHECK_EQ(leased(s.on), 0u);
  std::vector<std::byte> got;
  CHECK_EQ(s.next(&got), 100u);
  CHECK(got == bytes);
}

TEST_CASE("rio: bytes that find no buffer stay in the slot, and the read says so") {
  rio::engine_options options = only(2, buffer);
  options.locked_bytes += rio::registered_pool::first_region;
  streams s(options);
  std::vector<lease> all;
  while (all.size() < 1000) {
    lease one = s.on.buffers().try_acquire();
    if (one.empty())
      break;
    all.push_back(std::move(one));
  }
  REQUIRE(!all.empty() && all.size() < 1000);
  all.back().append(100);
  const auto bytes = pattern(100);
  std::ranges::copy(bytes, all.back().bytes().begin());
  ended in;
  start_detached(read(s.ends.right, &in));
  CHECK(!in.done);            // it waits all the same
  s.send(all.back().bytes()); // from where they are
  CHECK(turn_until(s.events, [&] { return in.done; }));
  CHECK(is_value(in, io::error::no_buffer_space));
  CHECK_EQ(s.on.stats().no_buffer, 1u);
  all.pop_back();
  std::vector<std::byte> got;
  CHECK_EQ(s.next(&got), 100u);
  CHECK(got == bytes);
}

TEST_CASE("rio: a slot of 0, or as large as a buffer, registers nothing") {
  for (const std::uint32_t size : {0u, buffer, 2 * buffer}) {
    streams s(roomy(buffer), {.slot_bytes = size});
    CHECK_EQ(s.on.locked_bytes(), std::size_t{rio::engine::unread_bytes});
    CHECK_EQ(s.waiting_holds(), 1u);
  }
}

TEST_CASE("rio: a slot's size is rounded up to the buffers' alignment") {
  streams s(roomy(buffer), {.slot_bytes = 1});
  s.send(pattern(65));
  CHECK_EQ(s.next(), 64u);
  CHECK_EQ(s.next(), 1u);
}

TEST_CASE("rio: slots grow with the streams, one pool for each size, and come back") {
  iocp::port p;
  rio::engine on(p, roomy(buffer));
  constexpr std::size_t in_first = rio::registered_pool::first_region / slot;
  {
    std::vector<pair> many;
    while (many.size() * 2 < in_first)
      many.push_back(registered_pair(on, slotted));
    const std::size_t full = on.locked_bytes();
    CHECK_EQ(full, rio::engine::unread_bytes + std::size_t{rio::registered_pool::first_region});
    many.push_back(registered_pair(on, slotted));
    CHECK(on.locked_bytes() > full);
    CHECK_EQ(on.slots(slot).stats().live_bytes, many.size() * 2 * slot);
    many.push_back(registered_pair(on, {.slot_bytes = 64}));
    CHECK_EQ(on.slots(64).stats().live_bytes, 2u * 64);
  }
  CHECK(turn_until(p, [&] { return on.closing() == 0; }));
  CHECK_EQ(on.slots(slot).stats().live_bytes, 0u);
}

namespace {
task<void> connect_sockets(iocp::port& p, iocp::tcp_stream* left, iocp::tcp_stream* right) {
  auto [a, b] = co_await connected_sockets<io::ipv4_endpoint>(p);
  *left = std::move(a);
  *right = std::move(b);
}
} // namespace

TEST_CASE("rio: a stream whose slot does not fit locked_bytes is refused, its socket kept") {
  iocp::port p;
  rio::engine_options options = roomy(buffer);
  options.locked_bytes = rio::engine::unread_bytes + slot; // for one
  rio::engine on(p, options);
  iocp::tcp_stream left, right;
  REQUIRE(drive(p, connect_sockets(p, &left, &right)));
  const auto first = rio::tcp_stream::adopt(on, std::move(left), slotted);
  CHECK(first.has_value());
  const auto second = rio::tcp_stream::adopt(on, std::move(right), slotted);
  REQUIRE(!second.has_value());
  CHECK(second.error() == io::error::no_buffer_space);
  CHECK(on.last_refusal().what == rio::resource::locked_bytes);
  // The refused stream took nothing.
  CHECK(right.socket() != iocp::no_socket); // NOLINT(bugprone-use-after-move)
  CHECK_EQ(on.reserved(), 3u);              // the first one's
}

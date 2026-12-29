// The driver's memory for what came while it worked (detail/backlog.hpp), over a socket of the
// test's own: the order, the octets, its bound, and what happens without memory.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/detail/backlog.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

struct sent {
  io::ipv4_endpoint from;
  std::vector<std::byte> octets;
};

// Hands out what the test put into it.
struct full_socket {
  using endpoint_type = io::ipv4_endpoint;
  std::deque<sent> waiting;
  unsigned calls = 0;
  std::size_t receive_waiting(std::span<io::waiting_datagram<endpoint_type>> into) noexcept {
    ++calls;
    std::size_t came = 0;
    for (; came < into.size() && !waiting.empty(); ++came, waiting.pop_front()) {
      const sent& next = waiting.front();
      auto& out = into[came];
      out.size = std::min(out.room.size(), next.octets.size());
      std::copy_n(next.octets.begin(), out.size, out.room.begin());
      out.source = next.from;
      out.truncated = out.size < next.octets.size();
    }
    return came;
  }
};

struct counts {
  std::uint64_t datagrams_in = 0, truncated = 0, no_buffer = 0;
};

// The page heap, which has only so many blocks when a test says so.
struct few_pages {
  static constexpr std::size_t plenty = 1'000'000;
  static inline std::size_t left = plenty;
  static inline std::size_t out = 0; // blocks that nobody has given back
  static void* allocate(std::size_t bytes) noexcept {
    if (left == 0)
      return nullptr;
    --left;
    ++out;
    return alloc::pages{}.allocate(bytes);
  }
  static void deallocate(void* at, std::size_t bytes) noexcept {
    ++left;
    --out;
    alloc::pages{}.deallocate(at, bytes);
  }
};

using backlog = quic::detail::backlog<full_socket, few_pages>;
constexpr std::size_t largest = 2048;

struct fixture {
  full_socket socket;
  counts stats;
  backlog kept;
  fixed_buffer_pool<largest, 1> pool;
  std::uint32_t made = 0;

  // The next datagram, whose octets and sender tell its number.
  sent next(std::size_t size) {
    ++made;
    sent out{{io::ipv4_address{made}, static_cast<std::uint16_t>(made * 7)}, {}};
    for (std::size_t i = 0; i < size; ++i)
      out.octets.push_back(static_cast<std::byte>(made * 31 + i));
    return out;
  }
  // Whether the oldest that is kept is this one.
  bool gives(const sent& expected) {
    vtr::lease buffer = pool.try_acquire();
    const io::ipv4_endpoint from = kept.pop(buffer);
    return from == expected.from && std::ranges::equal(buffer.bytes(), expected.octets);
  }
};

} // namespace

TEST_CASE("quic backlog: datagrams of every size come out whole, in their order, with their "
          "senders") {
  fixture rig;
  std::deque<sent> expected;
  std::uint32_t dice = 1;
  const auto below = [&dice](std::uint32_t bound) {
    dice = dice * 1664525 + 1013904223;
    return (dice >> 8) % bound;
  };
  std::size_t most = 0, emptied = 0;
  for (int round = 0; round < 2000; ++round) {
    const bool filling = round / 100 % 2 == 0; // so that it grows to many blocks and is emptied
    for (std::uint32_t i = below(filling ? 40 : 4); i != 0; --i) {
      const std::uint32_t kind = below(8);
      const sent one = rig.next(kind == 0 ? 0 : kind == 1 ? largest : below(largest));
      if (below(8) == 0) { // what a receive brought, behind the others
        REQUIRE(rig.kept.put(one.from, one.octets));
        expected.push_back(one);
      } else {
        rig.socket.waiting.push_back(one);
        expected.push_back(one);
        rig.kept.take(rig.socket, largest, rig.stats);
      }
    }
    emptied += !filling && expected.empty();
    for (std::uint32_t i = below(filling ? 4 : 100); i != 0 && !expected.empty(); --i) {
      REQUIRE(rig.gives(expected.front()));
      expected.pop_front();
    }
    REQUIRE(rig.kept.empty() == expected.empty());
    most = std::max(most, expected.size());
  }
  CHECK(most > 200); // over ten blocks
  CHECK(emptied > 100);
  CHECK_EQ(rig.stats.truncated + rig.stats.no_buffer, 0u);
}

TEST_CASE("quic backlog: one look takes at most 256 datagrams, and no more calls than it needs") {
  fixture f;
  for (int i = 0; i < 300; ++i)
    f.socket.waiting.push_back(f.next(40));
  f.kept.take(f.socket, largest, f.stats);
  CHECK_EQ(f.socket.waiting.size(), 44u);
  CHECK_EQ(f.socket.calls, 16u);
  f.kept.take(f.socket, largest, f.stats);
  CHECK_EQ(f.socket.waiting.size(), 0u);
  CHECK_EQ(f.socket.calls, 19u); // 16, 16 and 12
  CHECK_EQ(f.stats.datagrams_in, 300u);
}

TEST_CASE("quic backlog: when it is full, what comes stays with the system") {
  fixture f;
  const std::size_t bound = backlog::most_blocks * backlog::block_bytes / 1200;
  for (std::size_t i = 0; i < bound + 1000; ++i)
    f.socket.waiting.push_back(f.next(1200));
  const std::deque<sent> all = f.socket.waiting;
  for (int looks = 0; looks < 100; ++looks)
    f.kept.take(f.socket, largest, f.stats);
  const std::size_t taken = all.size() - f.socket.waiting.size();
  CHECK(taken > bound * 9 / 10);
  CHECK(taken <= bound);
  CHECK_EQ(f.stats.datagrams_in, taken);
  CHECK_EQ(f.stats.no_buffer, 0u);
  // Once a part is served there is room again, and none was lost or changed places.
  for (std::size_t i = 0; i < 100; ++i)
    REQUIRE(f.gives(all[i]));
  f.kept.take(f.socket, largest, f.stats);
  CHECK(all.size() - f.socket.waiting.size() > taken);
  for (std::size_t i = 100; i < all.size(); ++i) {
    if (f.kept.empty())
      f.kept.take(f.socket, largest, f.stats);
    REQUIRE(f.gives(all[i]));
  }
  CHECK(f.kept.empty());
}

TEST_CASE("quic backlog: a datagram larger than a buffer is dropped and counted, and its "
          "neighbours are kept") {
  fixture f;
  const sent before = f.next(100), too_large = f.next(largest + 1), after = f.next(largest);
  for (const sent& one : {before, too_large, after})
    f.socket.waiting.push_back(one);
  f.kept.take(f.socket, largest, f.stats);
  CHECK_EQ(f.stats.datagrams_in, 3u);
  CHECK_EQ(f.stats.truncated, 1u);
  CHECK(f.gives(before));
  CHECK(f.gives(after));
  CHECK(f.kept.empty());
}

TEST_CASE("quic backlog: buffers of over half a block are never filled from it") {
  fixture f;
  f.socket.waiting.push_back(f.next(100));
  f.kept.take(f.socket, backlog::block_bytes / 2 + 1, f.stats);
  f.kept.take(f.socket, 0, f.stats);
  CHECK_EQ(f.socket.calls, 0u);
  f.kept.take(f.socket, backlog::block_bytes / 2, f.stats);
  CHECK_EQ(f.socket.waiting.size(), 0u);
}

TEST_CASE("quic backlog: without memory the system keeps the datagrams, or they are dropped and "
          "counted") {
  fixture f;
  const sent first = f.next(100);
  for (int i = 0; i < 40; ++i)
    f.socket.waiting.push_back(first);
  few_pages::left = 0;
  f.kept.take(f.socket, largest, f.stats);
  CHECK_EQ(f.socket.waiting.size(), 40u);
  CHECK(!f.kept.put(first.from, first.octets));
  CHECK(f.kept.empty());
  // Memory for the system to write to, and for no block behind it: one call's are lost.
  few_pages::left = 1;
  f.kept.take(f.socket, largest, f.stats);
  few_pages::left = few_pages::plenty;
  CHECK_EQ(f.socket.waiting.size(), 24u);
  CHECK_EQ(f.stats.no_buffer, 16u);
  CHECK(f.kept.empty());
  f.kept.take(f.socket, largest, f.stats);
  CHECK_EQ(f.socket.waiting.size(), 0u);
  CHECK(f.gives(first));
  CHECK_EQ(f.stats.datagrams_in, 40u);
}

TEST_CASE("quic backlog: a server that is done with a crowd holds two blocks, and one that ends "
          "in its midst none") {
  {
    fixture f;
    CHECK_EQ(few_pages::out, 0u);
    std::deque<sent> all;
    for (int i = 0; i < 200; ++i)
      all.push_back(f.next(1200));
    f.socket.waiting = all;
    f.kept.take(f.socket, largest, f.stats);
    CHECK(few_pages::out > 6);
    for (const sent& one : all)
      REQUIRE(f.gives(one));
    CHECK_EQ(few_pages::out, 2u); // the last block, and where the system writes
    f.socket.waiting = all;
    f.kept.take(f.socket, largest, f.stats);
    REQUIRE(f.gives(all.front()));
  }
  CHECK_EQ(few_pages::out, 0u);
}

TEST_CASE("quic backlog: a look is due once the driver has worked for its time, and not for the "
          "time that it waited") {
  backlog kept;
  const time::instant start{};
  const auto at = [start](std::int64_t us) { return start + time::microseconds(us); };
  CHECK(!kept.look_due(at(5000))); // it was at the socket until now
  CHECK(!kept.look_due(at(5099)));
  CHECK(kept.look_due(at(5100)));
  kept.at_socket();
  CHECK(!kept.look_due(at(9000)));
  CHECK(kept.look_due(at(9100)));
}

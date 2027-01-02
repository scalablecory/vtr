// io::received_pieces: a list of filled buffers against a plain byte string that does the same,
// and who gives each buffer back, and when.
#include <vtr/io/received_pieces.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdlib>
#include <random>
#include <utility>
#include <vector>

using namespace vtr;
using io::received_pieces;

namespace {

// Buffers and blocks of exactly the size asked for, and how many are out.
struct memory {
  int buffers = 0;
  int blocks = 0;
  static void give_buffer(void* ctx, std::byte* storage) noexcept {
    --static_cast<memory*>(ctx)->buffers;
    std::free(storage);
  }
  // A buffer with `bytes` received behind the head's room and `front` bytes more, and with
  // `behind` bytes free after them.
  lease filled(const std::vector<std::byte>& bytes, std::uint32_t front = 0,
               std::uint32_t behind = 0) {
    const auto size =
        static_cast<std::uint32_t>(received_pieces::head_size + front + bytes.size() + behind);
    ++buffers;
    lease made(static_cast<std::byte*>(std::malloc(size)), size, &give_buffer, this);
    made.clear(received_pieces::head_size + front);
    (void)made.append(std::span<const std::byte>(bytes));
    return made;
  }
  io::op_page_source pages() {
    return {this,
            [](void* ctx, std::size_t bytes) noexcept -> void* {
              ++static_cast<memory*>(ctx)->blocks;
              return std::malloc(bytes);
            },
            [](void* ctx, void* block, std::size_t) noexcept {
              --static_cast<memory*>(ctx)->blocks;
              std::free(block);
            }};
  }
};

std::vector<std::byte> some(std::size_t count, std::uint8_t first) {
  std::vector<std::byte> bytes(count);
  for (std::byte& b : bytes)
    b = std::byte{first++};
  return bytes;
}
bool same(std::span<const std::byte> a, std::span<const std::byte> b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
}

} // namespace

TEST_CASE("received pieces: each buffer goes back when its last byte is consumed") {
  memory from;
  received_pieces list;
  list.append(from.filled(some(10, 0)));
  list.append(from.filled(some(5, 10)));
  CHECK_EQ(list.size(), 15u);
  list.consume(9);
  CHECK_EQ(from.buffers, 2);
  CHECK_EQ(list.first().size(), 1u);
  list.consume(1);
  CHECK_EQ(from.buffers, 1);
  CHECK(same(list.first(), some(5, 10)));
  list.clear();
  CHECK_EQ(from.buffers, 0);
  CHECK_EQ(list.size(), 0u);
  CHECK(list.first().empty());
}

TEST_CASE("received pieces: a taken part keeps its buffer, and so does the part that is left") {
  memory from;
  lease part;
  {
    received_pieces list;
    list.append(from.filled(some(10, 0)));
    part = list.take(4);
    CHECK(same(list.first(), some(6, 4)));
    lease rest = list.take(6);
    CHECK_EQ(list.size(), 0u);
    CHECK(same(rest.bytes(), some(6, 4)));
  }
  CHECK_EQ(from.buffers, 1);
  CHECK(same(part.bytes(), some(4, 0)));
  CHECK_EQ(part.tailroom(), 0u); // what lies behind is somebody else's
  part.reset();
  CHECK_EQ(from.buffers, 0);
}

TEST_CASE("received pieces: a joined block takes what comes next behind its bytes") {
  memory from;
  received_pieces list;
  CHECK(list.room_behind().empty());
  list.append(from.filled(some(10, 0)));
  CHECK(list.room_behind().empty()); // a buffer may be full behind its bytes
  list.append(from.filled(some(10, 10)));
  list.consume(3);
  list.join(from.pages());
  CHECK_EQ(from.buffers, 0);
  CHECK_EQ(from.blocks, 1);
  CHECK(same(list.first(), some(17, 3)));
  const std::byte* const where = list.first().data();
  const auto room = list.room_behind();
  REQUIRE(room.size() >= 512);
  void* const block = list.hold_last();
  const auto next = some(5, 20);
  std::copy(next.begin(), next.end(), room.begin());
  list.landed(block, 5);
  CHECK(list.first().data() == where && same(list.first(), some(22, 3)));
  list.append(from.filled(some(1, 0)));
  CHECK(list.room_behind().empty()); // no longer the last
  list.clear();
  CHECK_EQ(from.blocks, 0);
}

TEST_CASE("received pieces: what nobody asked for lies in pages, and moves nothing") {
  memory from;
  received_pieces list;
  list.append(from.filled(some(10, 0), 0, 200)); // whose own room is not for them
  const auto looked_at = list.first();
  for (std::uint8_t at = 10; at < 110; at += 10)
    list.append_copy(from.pages(), some(10, at));
  CHECK(list.first().data() == looked_at.data() && list.first().size() == 10);
  CHECK_EQ(from.buffers, 1);
  CHECK_EQ(from.blocks, 1); // for all ten
  CHECK_EQ(list.size(), 110u);
  // The bytes before a block go into no headroom: its head is there.
  list.join(from.pages());
  CHECK(same(list.first(), some(110, 0)));
  CHECK_EQ(from.buffers, 0);
  CHECK_EQ(from.blocks, 1);
  list.append_copy(from.pages(), some(10, 110));
  CHECK_EQ(from.blocks, 1); // behind the joined ones
  CHECK(same(list.first(), some(120, 0)));
  list.append_copy(from.pages(), std::vector<std::byte>(5000));
  CHECK_EQ(from.blocks, 2); // no room
  CHECK_EQ(list.first().size(), 120u);
  list.clear();
  list.append_copy(from.pages(), some(10, 0)); // where nothing is
  CHECK(same(list.first(), some(10, 0)));
  list.clear();
  CHECK_EQ(from.blocks, 0);
}

TEST_CASE("received pieces: a block has the room that is asked for, and no more for a small rest") {
  memory from;
  received_pieces list;
  list.append(from.filled(some(10, 0)));
  list.join(from.pages());
  CHECK(list.room_behind().size() < 4096);
  CHECK(list.room_behind(60'000).size() >= 60'000);
  CHECK(same(list.first(), some(10, 0)));
  CHECK_EQ(from.blocks, 1);
  // Nobody asks for so much any more: a small block takes its place, once.
  const auto small = list.room_behind();
  CHECK(small.size() >= 512 && small.size() < 4096);
  CHECK(list.room_behind().data() == small.data());
  CHECK(same(list.first(), some(10, 0)));
  CHECK_EQ(from.blocks, 1);
}

TEST_CASE("received pieces: a rest that fits in front of what came next is moved there") {
  for (const std::uint32_t front : {9u, 10u}) {
    memory from;
    received_pieces list;
    list.append(from.filled(some(13, 0)));
    list.consume(3);
    list.append(from.filled(some(20, 13), front));
    list.join(from.pages());
    CHECK(same(list.first(), some(30, 3)));
    CHECK_EQ(list.size(), 30u);
    CHECK_EQ(from.buffers, front == 10 ? 1 : 0);
    CHECK_EQ(from.blocks, front == 10 ? 0 : 1);
    list.consume(30);
    CHECK_EQ(from.buffers + from.blocks, 0);
  }
  // Room is asked for, which the buffer doesn't have; and three pieces, of which the last could
  // take the first.
  memory from;
  received_pieces list;
  list.append(from.filled(some(1, 0)));
  list.append(from.filled(some(1, 1), 10));
  list.join(from.pages(), 1000);
  CHECK(list.room_behind().size() >= 1000);
  list.append(from.filled(some(1, 2)));
  list.append(from.filled(some(1, 3), 10));
  list.join(from.pages());
  CHECK(same(list.first(), some(4, 0)));
}

TEST_CASE("received pieces: a part that waits for its rest lies in a block of about its size") {
  memory from;
  received_pieces list;
  list.settle(from.pages()); // nothing is there, and nothing is taken
  CHECK_EQ(from.buffers + from.blocks, 0);
  list.append(from.filled(some(10, 0), 0, 100));
  list.settle(from.pages());
  CHECK_EQ(from.buffers, 0); // others may have the buffer
  CHECK_EQ(from.blocks, 1);
  CHECK(same(list.first(), some(10, 0)));
  const auto* const there = list.first().data();
  list.settle(from.pages());
  CHECK(list.first().data() == there); // it lies in such a block already
  CHECK(list.room_behind().size() >= received_pieces::least_room);
  CHECK(list.first().data() == there); // with room for what comes next
  // A burst made the block large, and a byte of it is left.
  list.join(from.pages(), 60'000);
  CHECK(list.room_behind(60'000).size() >= 60'000);
  list.consume(9);
  const auto* const large = list.first().data();
  list.settle(from.pages());
  CHECK(list.first().data() != large);
  CHECK_EQ(from.blocks, 1);
  CHECK(list.room_behind().size() < 4096);
  CHECK(same(list.first(), some(1, 9)));
  // Two pieces: both.
  list.append(from.filled(some(10, 10)));
  list.settle(from.pages());
  CHECK_EQ(from.buffers, 0);
  CHECK(same(list.first(), some(11, 9)));
  // One that nearly fills a page has room behind it as well.
  received_pieces other;
  other.append(from.filled(some(4000, 0)));
  other.settle(from.pages());
  const auto* const part = other.first().data();
  CHECK(other.room_behind().size() >= received_pieces::least_room);
  CHECK(other.first().data() == part);
}

TEST_CASE("received pieces: one join makes the room that is asked for") {
  for (const std::uint32_t there : {1u, 600u, 2000u, 30'000u, 60'000u})
    for (const std::size_t room : {std::size_t{512}, std::size_t{16'384}, std::size_t{65'536}}) {
      memory from;
      received_pieces list;
      list.append(from.filled(some(there, 0)));
      list.join(from.pages(), room);
      const auto* const joined = list.first().data();
      CHECK(list.room_behind(room).size() >= room);
      CHECK(list.first().data() == joined); // not copied a second time
    }
}

TEST_CASE("received pieces: what lands after all before it was used up is a piece again") {
  for (const bool lent : {false, true}) {
    memory from;
    received_pieces list;
    lease part;
    list.append(from.filled(some(10, 0)));
    list.join(from.pages());
    const auto room = list.room_behind();
    void* const block = list.hold_last();
    if (lent)
      part = list.take(10);
    else
      list.consume(10);
    CHECK_EQ(from.blocks, 1); // the operation's
    const auto next = some(5, 10);
    std::copy(next.begin(), next.end(), room.begin());
    list.landed(block, 5);
    CHECK_EQ(list.size(), 5u);
    CHECK(same(list.first(), next));
    if (lent)
      CHECK(same(part.bytes(), some(10, 0)));
    list.consume(5);
    CHECK_EQ(from.blocks, lent ? 1 : 0);
    part.reset();
    CHECK_EQ(from.blocks, 0);
  }
}

TEST_CASE("received pieces: a block that is cleared under an operation goes when that ends") {
  memory from;
  received_pieces list;
  list.append(from.filled(some(10, 0)));
  list.join(from.pages());
  void* const block = list.hold_last();
  list.clear();
  CHECK_EQ(from.blocks, 1);
  list.landed(block, 0);
  CHECK_EQ(from.blocks, 0);
  CHECK_EQ(list.size(), 0u);
}

TEST_CASE("received pieces: a buffer without room for the head is refused") {
  CHECK(testing::panics_saying("filled.offset() >= head_size", [] {
    alignas(8) std::byte storage[64];
    lease small = lease::borrow(storage);
    small.clear(received_pieces::head_size - 1);
    small.commit(1);
    received_pieces{}.append(std::move(small));
  }));
}

TEST_CASE("received pieces: any order of calls gives the bytes of a plain string") {
  for (std::uint64_t seed = 0; seed < 300; ++seed) {
    std::mt19937_64 dice(seed);
    memory from;
    received_pieces list;
    std::vector<std::byte> plain;
    std::vector<std::pair<lease, std::vector<std::byte>>> taken;
    std::uint8_t next = 0;
    std::size_t behind = 0;
    for (int step = 0; step < 200; ++step) {
      const auto more = some(1 + dice() % (dice() % 8 == 0 ? 6000 : 40), next);
      const auto room = list.room_behind();
      if (dice() % 2 == 0) { // something comes
        std::size_t n = more.size();
        if (seed % 2 == 0 && dice() % 3 == 0) { // and nobody asked for it
          list.append_copy(from.pages(), more);
        } else if (room.empty()) {
          list.append(from.filled(more, static_cast<std::uint32_t>(dice() % 60)));
        } else {
          REQUIRE(room.size() >= list.size() / 4 + 512);
          n = std::min(n, room.size());
          std::copy_n(more.begin(), n, room.begin());
          list.landed(list.hold_last(), n);
          ++behind;
        }
        plain.insert(plain.end(), more.begin(), more.begin() + static_cast<std::ptrdiff_t>(n));
        next = static_cast<std::uint8_t>(next + n);
      }
      if (dice() % 6 == 0 && list.size() != 0) {
        list.join(from.pages());
        REQUIRE(list.first().size() == plain.size());
      }
      REQUIRE(list.size() == plain.size());
      const auto first = list.first();
      REQUIRE(first.size() <= plain.size() && (first.empty() == plain.empty()));
      REQUIRE(std::equal(first.begin(), first.end(), plain.begin()));
      if (first.empty())
        continue;
      const std::size_t n = dice() % 3 == 0 ? first.size() : dice() % first.size();
      const std::vector<std::byte> bytes(plain.begin(),
                                         plain.begin() + static_cast<std::ptrdiff_t>(n));
      if (n != 0 && dice() % 3 == 0)
        taken.emplace_back(list.take(n), bytes);
      else
        list.consume(n);
      plain.erase(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n));
      if (taken.size() > 3) {
        for (const auto& [part, was] : taken)
          REQUIRE(same(part.bytes(), was));
        taken.erase(taken.begin() + static_cast<std::ptrdiff_t>(dice() % taken.size()));
      }
    }
    CHECK(behind != 0);
    list.clear();
    taken.clear();
    CHECK_EQ(from.buffers, 0);
    CHECK_EQ(from.blocks, 0);
  }
}

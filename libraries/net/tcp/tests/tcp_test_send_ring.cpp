// tcp_test: a send ring whose memory comes with the first byte to copy and goes back when
// all that was copied is acknowledged (connection::lend_send_ring, return_send_ring).
#include "tcp_test.hpp"

#include <vtr/testing/panics.hpp>

namespace {

constexpr std::size_t ring_bytes = 8192;

// End 0 has a send ring of `ring_bytes` without memory; `ring` is what it can be lent.
struct late_ring : harness {
  explicit late_ring(std::size_t bytes = ring_bytes) : memory(4096), ring(ring_bytes) {
    c[0].reset(std::span(memory), bytes, test_config());
    connect();
  }
  std::vector<std::byte> memory, ring;
};

} // namespace

TEST_CASE("tcp: a send ring without memory has the room that it will have") {
  late_ring h;
  CHECK(h.c[0].needs_send_ring());
  CHECK_EQ(h.c[0].writable_bytes(), ring_bytes);
  CHECK(h.c[0].copies_owned(300)); // else each small owned write would stay lent
  CHECK(h.c[0].owned_room(300));
  CHECK(!h.c[0].return_send_ring()); // there is none to give back
}

TEST_CASE("tcp: a send ring's memory goes back with the acknowledgment of its last byte, and "
          "other memory serves the next write") {
  late_ring h;
  std::vector<std::byte> other(ring_bytes);
  for (int round = 0; round < 3; ++round) {
    auto& memory = round == 1 ? other : h.ring;
    const auto data = pattern(3000, round);
    h.c[0].lend_send_ring(memory.data());
    CHECK(!h.c[0].needs_send_ring());
    REQUIRE(h.c[0].write(data) == data.size());
    h.flush(0);
    CHECK(!h.c[0].return_send_ring()); // it may have to be sent again
    std::vector<std::byte> got;
    REQUIRE(h.run_until([&] {
      std::vector<std::byte> some(4096);
      some.resize(h.c[1].read(some));
      got.insert(got.end(), some.begin(), some.end());
      return h.c[0].unsent_or_unacked() == 0;
    }));
    CHECK(got == data);
    CHECK(h.c[0].return_send_ring());
    CHECK(h.c[0].needs_send_ring());
    std::ranges::fill(memory, std::byte{0xee}); // nobody reads it any more
  }
}

TEST_CASE("tcp: a lent write on its way doesn't hold the send ring's memory") {
  late_ring h;
  const auto data = pattern(1000, 3);
  h.c[0].lend_send_ring(h.ring.data());
  REQUIRE(h.c[0].write(data) == data.size());
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  REQUIRE(h.c[0].write_external(data, 0));
  CHECK_EQ(h.c[0].unsent_or_unacked(), data.size());
  CHECK(h.c[0].return_send_ring());
}

TEST_CASE("tcp: a closed connection gives its send ring's memory back with what was never "
          "acknowledged") {
  late_ring h;
  h.c[0].lend_send_ring(h.ring.data());
  REQUIRE(h.c[0].write(pattern(3000, 4)) == 3000u);
  h.flush(0);
  h.c[1].abort(); // its reset ends ours with the bytes still there
  REQUIRE(h.run_until([&] { return h.c[0].finished(); }));
  CHECK(h.c[0].return_send_ring());
  h.flush(0); // and nothing is read from it
  h.c[0].on_timer(h.now + seconds(100));
  h.flush(0);
}

TEST_CASE("tcp: a promised tail is held with a send ring that has no memory, as with one that "
          "has") {
  late_ring h;
  const auto data = pattern(100, 5);
  h.c[0].lend_send_ring(h.ring.data());
  REQUIRE(h.c[0].write(data) == data.size());
  REQUIRE(h.run_until([&] { return h.c[0].unsent_or_unacked() == 0; }));
  REQUIRE(h.c[0].return_send_ring());
  REQUIRE(h.c[0].write_external(data, 0, true));
  CHECK(h.c[0].held());
}

TEST_CASE("tcp: a write to a send ring that has no memory is a broken contract") {
  late_ring h;
  CHECK(vtr::testing::panics_saying("has_storage", [&] { (void)h.c[0].write(pattern(10, 6)); }));
  CHECK_EQ(h.c[0].write({}), 0u); // nothing to copy needs none
}

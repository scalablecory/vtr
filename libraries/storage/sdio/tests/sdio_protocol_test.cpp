// sdio's functions without I/O: the arguments of CMD52 and CMD53, the fields of R4 and R5,
// and the CIS reader with the chains a card may hold: whole, short, damaged, without end.
#include <cstring>
#include <initializer_list>
#include <vector>
#include <vtr/sdio/cis.hpp>
#include <vtr/sdio/protocol.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using sdio::cis_kind;
using sdio::cis_state;

namespace {

struct walk {
  cis_state state;
  sdio::cis_info found;
  unsigned reads;
  std::uint32_t last; // the highest address read
};

// Walks the chain `bytes`, which lies at `at`; an address outside it reads as 0.
walk read_chain(std::initializer_list<int> bytes, cis_kind kind, std::uint32_t at = 0x1000) {
  const std::vector<int> chain(bytes);
  sdio::cis_reader reader(at, kind);
  walk w{};
  while (const auto address = reader.next()) {
    REQUIRE(++w.reads < 20'000u);
    w.last = std::max(w.last, *address);
    const std::uint32_t i = *address - at;
    reader.take(i < chain.size() ? static_cast<std::uint8_t>(chain[i]) : std::uint8_t{0});
  }
  w.state = reader.state();
  w.found = reader.found();
  return w;
}

} // namespace

TEST_CASE("CMD52's argument holds the direction, the function, the address and the value") {
  CHECK_EQ(sdio::direct_read(1, 0x1'ffff), 0x13ff'fe00u);
  CHECK_EQ(sdio::direct_read(0, 0x05), 0x0000'0a00u);
  CHECK_EQ(sdio::direct_write(7, 0x100, 0xa5), 0xf002'00a5u);
  CHECK_EQ(sdio::direct_read(0, 0x2'0001), sdio::direct_read(0, 1)); // 17 bits
}

TEST_CASE("CMD53's argument sends 512 bytes as 0 and 511 blocks as they are") {
  using enum sdio::addressing;
  CHECK_EQ(sdio::extended(false, 2, false, fixed, 0x8000, 512), 0x2100'0000u);
  CHECK_EQ(sdio::extended(true, 1, true, counting, 0, 511), 0x9c00'01ffu);
  CHECK_EQ(sdio::extended(true, 1, false, counting, 1, 4), 0x9400'0204u);
}

TEST_CASE("R4 gives the readiness, the functions, the memory and the voltages") {
  const auto r = sdio::parse_r4(0xb8ff'8000);
  CHECK(r.ready);
  CHECK_EQ(int{r.functions}, 3);
  CHECK(r.memory);
  CHECK_EQ(r.voltages, 0xff'8000u);
  const auto busy = sdio::parse_r4(0x7000'0000);
  CHECK(!busy.ready);
  CHECK_EQ(int{busy.functions}, 7);
  CHECK(!busy.memory);
}

TEST_CASE("a transfer rate is decoded, and a reserved one is nothing") {
  CHECK_EQ(sdio::transfer_rate(0x32), 25'000'000u);
  CHECK_EQ(sdio::transfer_rate(0x48), 400'000u);
  CHECK_EQ(sdio::transfer_rate(0x5a), 50'000'000u);
  CHECK_EQ(sdio::transfer_rate(0x34), 0u); // a reserved unit
  CHECK_EQ(sdio::transfer_rate(0x02), 0u); // a reserved factor
  CHECK_EQ(sdio::transfer_rate(0xb2), 0u); // the reserved bit
}

TEST_CASE("a card's chain gives the maker, the product and the clock, and unknown tuples are "
          "skipped unread") {
  const walk w = read_chain({0x15, 200, 1, 2, 3, 4, 5, 6}, cis_kind::common);
  CHECK(w.state != cis_state::complete); // all zeros after it: null tuples without end
  const walk good = read_chain({0x00, 0x15, 3, 9,    9, 9, 0x20, 5,    0xd0, 0x02,
                                0xa6, 0xa9, 7, 0x22, 4, 0, 0x20, 0x00, 0x32, 0xff},
                               cis_kind::common);
  CHECK(good.state == cis_state::complete);
  CHECK_EQ(good.found.manufacturer, 0x02d0);
  CHECK_EQ(good.found.product, 0xa9a6);
  CHECK_EQ(good.found.max_block_size, 32);
  CHECK_EQ(good.found.max_clock_hz, 25'000'000u);
  CHECK_EQ(good.reads, 20u - 3u - 1u); // not the unknown body, nor the byte past a known one
}

TEST_CASE("a function's chain gives its largest block and its ready time") {
  std::vector<int> body(42, 0);
  const walk w = read_chain({0x21, 2,    0x0c, 0, 0x22, 42, 1, 0, 0, 0, 0, 0, 0, 0, 0,   0, 0,
                             0,    0x40, 0x01, 0, 0,    0,  0, 0, 0, 0, 0, 0, 0, 0, 0,   0, 0,
                             0x2c, 0x01, 0,    0, 0,    0,  0, 0, 0, 0, 0, 0, 0, 0, 0xff},
                            cis_kind::function);
  CHECK(w.state == cis_state::complete);
  CHECK_EQ(w.found.max_block_size, 0x140);
  CHECK_EQ(w.found.ready_ticks, 300);
}

TEST_CASE("a function's chain from before SDIO 1.10 has no ready time") {
  const walk w = read_chain({0x21, 2, 0x0c, 0, 0x22, 0x1c, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,   0,
                             64,   0, 0,    0, 0,    0,    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff},
                            cis_kind::function);
  CHECK(w.state == cis_state::complete);
  CHECK_EQ(w.found.max_block_size, 64);
  CHECK_EQ(w.found.ready_ticks, 0);
}

TEST_CASE("a chain without a mandatory tuple is incomplete") {
  CHECK(read_chain({0x22, 4, 0, 32, 0, 0x32, 0xff}, cis_kind::common).state ==
        cis_state::incomplete);
  CHECK(read_chain({0x20, 3, 1, 2, 3, 0xff}, cis_kind::common).state == cis_state::incomplete);
  CHECK(read_chain({0x21, 2, 0x0c, 0, 0xff}, cis_kind::function).state == cis_state::incomplete);
  // A largest block of 0 is not valid, and an extension of the other kind is not this one's.
  CHECK(read_chain({0x21, 0, 0x22, 0x0e, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff},
                   cis_kind::function)
            .state == cis_state::incomplete);
  CHECK(read_chain({0x21, 0, 0x22, 0x0e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0, 0xff},
                   cis_kind::function)
            .state == cis_state::incomplete);
}

TEST_CASE("an extension cut short before its largest block is not taken") {
  CHECK(read_chain({0x21, 0, 0x22, 0x0d, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0xff},
                   cis_kind::function)
            .state == cis_state::incomplete);
}

TEST_CASE("a chain that begins with its end is empty") {
  const walk w = read_chain({0xff}, cis_kind::function);
  CHECK(w.state == cis_state::empty);
  CHECK_EQ(w.reads, 1u);
}

TEST_CASE("a link of FFh ends the chain after its tuple") {
  const walk w = read_chain({0x20, 0xff, 1, 0, 2, 0, 0x22, 4, 0, 32, 0, 0x32}, cis_kind::common);
  CHECK(w.state == cis_state::complete);
  CHECK_EQ(w.reads, 6u);
  CHECK_EQ(w.found.product, 2);
}

TEST_CASE("a chain with too many tuples, or outside the CIS area, is given up") {
  const walk many = read_chain({}, cis_kind::common); // null tuples without end
  CHECK(many.state == cis_state::runaway);
  CHECK_EQ(many.reads, sdio::max_tuples + 1);
  const walk before = read_chain({0xff}, cis_kind::common, 0xfff);
  CHECK(before.state == cis_state::runaway);
  CHECK_EQ(before.reads, 0u);
  // The last byte of the area may be read, and none after it.
  const walk past = read_chain({0x20, 200}, cis_kind::common, 0x1'7ffe);
  CHECK(past.state == cis_state::runaway);
  CHECK_EQ(past.last, 0x1'7fffu);
  CHECK(read_chain({0xff}, cis_kind::common, 0x1'7fff).state == cis_state::empty);
  // A link that jumps over the end.
  CHECK(read_chain({0x15, 200}, cis_kind::common, 0x1'7f80).state == cis_state::runaway);
}

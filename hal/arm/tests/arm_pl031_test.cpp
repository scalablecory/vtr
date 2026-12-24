// Host tests of the PL031 real-time clock (pl031.hpp) against a simulated register space
// written from DDI 0224: the count read when the identification matches and the counter
// runs, and the reasons when not. Nothing is written to the clock.
#include <cstdint>
#include <vtr/arm/pl031.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace pl031 = vtr::arm::pl031;

TEST_CASE("pl031: each reason why there is no time has a text") {
  CHECK_EQ(testing::error_text_fault(pl031::absent::not_pl031, pl031::absent::stopped), "");
}

namespace {
using sim = regs::sim_space<8>;
// A PL031 counting `seconds`, started or not, identifying as `id0`.
struct model {
  sim space;
  explicit model(std::uint32_t seconds, bool started = true, std::uint32_t id0 = pl031::id0) {
    space.add<pl031::dr>(seconds);
    space.add<pl031::cr>(started ? 1 : 0);
    space.add<pl031::periph_id0>(id0);
    space.add<pl031::periph_id1>(pl031::id1);
  }
};
} // namespace

TEST_CASE("pl031: a running PL031's count, read without a write") {
  model m(1797330030u);
  regs::block<sim::bus_type> rtc(m.space.bus());
  const auto got = pl031::read_seconds(rtc);
  CHECK(got == std::expected<std::uint32_t, pl031::absent>(1797330030u));
  CHECK_EQ(m.space.writes(), 0u);
  CHECK_EQ(m.space.faults(), 0u);
}

TEST_CASE("pl031: a stopped counter and another part are no count") {
  model stopped(1797330030u, false);
  regs::block<sim::bus_type> a(stopped.space.bus());
  CHECK(pl031::read_seconds(a) ==
        std::expected<std::uint32_t, pl031::absent>(std::unexpected(pl031::absent::stopped)));
  model other(1797330030u, true, 0x11); // a PL011's part number
  regs::block<sim::bus_type> b(other.space.bus());
  CHECK(pl031::read_seconds(b) ==
        std::expected<std::uint32_t, pl031::absent>(std::unexpected(pl031::absent::not_pl031)));
}

// The cost of a link poll, the per-second work of a composition whose PHY has no interrupt:
// link_changed() on a clause 22 PHY that is up (one BMSR read for the latched drop, two
// for the link now, BMCR, the advertisements and 1000BASE-T control and status, and the
// resolution), and on a clause 45 PHY (PMA/PMD, PCS and AN status). Over the simulated bus
// (testing/sim_mdio.hpp), whose map lookups for clause 45 registers are included; on a real
// bus each read is an MDIO frame of about 26 us at 2.5 MHz, which dwarfs this.
#include <vtr/bench/bench.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

using namespace vtr;

BENCHMARK("phy: clause 22 link poll, link up at 1000 Mb/s", n) {
  phy::testing::sim_mdio b;
  b.add_c22(23);
  phy::c22_phy p(b, 23);
  if (!p.start_autoneg())
    __builtin_trap();
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = p.link_changed();
    bench::do_not_optimize(c);
  }
}

BENCHMARK("phy: clause 22 status (resolution only, no change tracking)", n) {
  phy::testing::sim_mdio b;
  b.add_c22(23);
  phy::c22_phy p(b, 23);
  if (!p.start_autoneg())
    __builtin_trap();
  for (std::uint64_t i = 0; i < n; ++i) {
    auto s = p.status();
    bench::do_not_optimize(s);
  }
}

BENCHMARK("phy: clause 45 link poll, link up at 10 Gb/s", n) {
  phy::testing::sim_mdio b;
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  if (!p.identify())
    __builtin_trap();
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = p.link_changed();
    bench::do_not_optimize(c);
  }
}

VTR_BENCH_MAIN

// The simulated twin of the rpi_3b_sd image (platforms/aarch64-kernel/demo/sd_demo.cpp):
// the same checks (sd_check.hpp, compiled here as there) over the same drivers, hal/sdhci
// on its register model (hal/sdhci/tests/sim_sdhci.hpp) with the base clock the image
// takes from the tree and the card detect the BCM2835 lacks, and the card driver; the card
// is the SD model holding the pattern qemu_run.py --sd-pattern writes, shaped like the
// QEMU test's (SDSC version 2, 4 MiB). Each run checks the lines the QEMU test expects, and
// that the model saw no access the controller or the card would refuse.
//
// What it does not cover: the image's GPIO routing of the card pins (ALT3) and its
// interrupt binding (rpi_3b_sd_qemu does).
#include "sd_check.hpp"
#include "sim_sdhci.hpp"

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using sdhci::testing::sim_sdhci;

namespace {

using host_t = sdhci::host<sim_sdhci::space::bus_type>;
using card_t = sd::card<host_t, exec::executor>;

std::string serial; // what the image would print
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));
void print(const char* fmt, ...) noexcept {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  serial += line;
}

struct twin {
  explicit twin(bool card_in) : sc(card_options()), dev(sc) {
    for (std::uint32_t lba = 0; lba < 8192; ++lba)
      for (std::uint32_t j = 0; j < 512; ++j)
        sc.block(lba)[j] = sd_demo::pattern_byte(lba, j);
    dev.inserted = card_in;
    if (!card_in)
      sc.removed = true;
    sdhci::options o;
    o.base_clock_hz = 250'000'000; // the tree's clock for the BCM2837's EMMC block
    o.card_detect_broken = true;
    REQUIRE(hc.init(dev.bus(), time::clock_ref(clock), o).has_value());
    serial.clear();
  }
  ~twin() {
    hc.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  the driver broke a controller rule: %s\n", v);
    for (const char* v : sc.violations)
      std::fprintf(stderr, "  the driver broke a card rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK(sc.violations.empty());
    CHECK_EQ(dev.s.faults(), 0u);
  }
  static sd::testing::card_options card_options() {
    sd::testing::card_options o;
    o.high_capacity = false; // QEMU's 4 MiB image is an SDSC card
    o.blocks = 8192;
    return o;
  }

  sd::testing::sim_card sc;
  sim_sdhci dev;
  sim::world w;
  sim::virtual_clock clock{w};
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  host_t hc;
  alignas(64) fixed_buffer_pool<65536, 2> pool; // the image's
  sd_demo::outcome out = sd_demo::outcome::failed;

  static task<void> app(twin& t) {
    card_t card(t.hc, t.ex);
    t.out = co_await sd_demo::run(card, t.hc, t.pool, &print, time::clock_ref(t.clock));
  }
  // The image's loop: the executor, the controller (its interrupt and exec::run's source).
  bool run() {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(app(*this), &hook);
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 20'000'000)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(16) > 0;
      progress |= dev.step();
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max())
        return false;
      w.wait(d);
    }
    return true;
  }
};

bool printed(const char* s) {
  if (serial.find(s) != std::string::npos)
    return true;
  std::fprintf(stderr, "  missing from the serial output: %s\n  output:\n%s", s, serial.c_str());
  return false;
}

} // namespace

TEST_CASE("rpi-3b sd twin: the card is identified, 337 blocks checked, a write read back") {
  twin t(true);
  REQUIRE(t.run());
  CHECK(t.out == sd_demo::outcome::ok);
  // rpi_3b_sd_qemu's expectations.
  CHECK(printed("sd: SDSC v2 card VT SDSIM, 8192 blocks"));
  CHECK(printed("sd: blocks read and checked: 337"));
  CHECK(printed("sd: write and read-back of 2 blocks ok"));
}

TEST_CASE("rpi-3b sd twin: no card is reported, status 2") {
  twin t(false);
  REQUIRE(t.run());
  CHECK(t.out == sd_demo::outcome::no_card);
  CHECK(printed("sd: no card"));
}

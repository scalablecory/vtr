// The simulated twin of the rpi_3b_sd and rpi_3b_sdhost images
// (platforms/aarch64-kernel/demo/sd_demo.cpp): the same checks (sd_check.hpp, compiled here
// as there) over the same drivers. For rpi_3b_sd that is hal/sdhci on its register model
// (vtr/sdhci/testing/sim_sdhci.hpp) with the base clock the image takes from the tree and the
// card detect the BCM2835 lacks; for rpi_3b_sdhost, hal/bcm2835's sdhost on its model
// (vtr/bcm2835/testing/sdhost_model.hpp) with the tree's core clock. Over either the card
// driver; the card is the SD model holding the pattern qemu_run.py --sd-pattern writes,
// shaped like the QEMU test's (SDSC version 2, 4 MiB). Each run checks the lines the QEMU
// test expects, and that the model saw no access the controller or the card would refuse.
//
// What it does not cover: the images' GPIO routing of the card pins (ALT3, ALT0) and their
// interrupt binding (rpi_3b_sd_qemu and rpi_3b_sdhost_qemu do).
#include "sd_check.hpp"

#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/bcm2835/testing/sdhost_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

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

// The controllers, each with its model and the image's way to start it. Both clocks are the
// tree's.
struct arasan {
  using model = sdhci::testing::sim_sdhci<>;
  using host = sdhci::host<sdhci::bcm2835_emmc<model::space::bus_type>>;
  using card = sd::high_speed_card<host, exec::executor>;
  static constexpr const char* bus = "4-bit bus at 41666666 Hz";
  static model make(sd::testing::sim_card& sc) {
    model::options o;
    o.capabilities = 0; // as the BCM2835's
    o.base_clock_hz = 250'000'000;
    o.loses_close_writes = true;
    return model(sc, o);
  }
  static void start(host& hc, model& dev, time::clock_ref clock, bool card_in) {
    dev.inserted = card_in;
    sdhci::options o;
    o.base_clock_hz = 250'000'000;
    o.card_detect_broken = true;
    REQUIRE(hc.init(dev.bus(), clock, o).has_value());
  }
  static std::uint64_t faults(const model& dev) { return dev.s.faults(); }
};
struct sdhost {
  using model = bcm2835::testing::sdhost_model;
  using host = bcm2835::sdhost<model::space::bus_type>;
  using card = sd::card<host, exec::executor>;
  static constexpr const char* bus = "4-bit bus at 25000000 Hz";
  static model make(sd::testing::sim_card& sc) { return model(sc); }
  static void start(host& hc, model& dev, time::clock_ref clock, bool) {
    hc.init(dev.bus(), clock, {.core_hz = 250'000'000});
  }
  static std::uint64_t faults(const model& dev) { return dev.registers.faults(); }
};

template <class Controller>
struct twin {
  using card_t = Controller::card;

  explicit twin(bool card_in) : sc(card_options()), dev(Controller::make(sc)) {
    for (std::uint32_t lba = 0; lba < 8192; ++lba)
      for (std::uint32_t j = 0; j < 512; ++j)
        sc.block(lba)[j] = sd_demo::pattern_byte(lba, j);
    if (!card_in)
      sc.removed = true;
    Controller::start(hc, dev, time::clock_ref(clock), card_in);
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
    CHECK_EQ(Controller::faults(dev), 0u);
  }
  static sd::testing::card_options card_options() {
    sd::testing::card_options o;
    o.high_capacity = false; // QEMU's 4 MiB image is an SDSC card
    o.blocks = 8192;
    return o;
  }

  sd::testing::sim_card sc;
  typename Controller::model dev;
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  typename Controller::host hc;
  alignas(64) fixed_buffer_pool<65536, 2> pool; // the image's
  sd_demo::outcome out = sd_demo::outcome::failed;

  static task<void> app(twin& t) {
    card_t card(t.hc, t.ex);
    t.out = co_await sd_demo::run(card, t.hc, t.pool, &print, time::clock_ref(t.clock));
  }
  // The image's loop: the executor, the controller (its interrupt and exec::run's source).
  // A pass takes a microsecond: a controller that waits by the clock polls until it is due.
  bool run() {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(app(*this), &hook);
    struct controller {
      decltype(dev)& model;
      bool poll() noexcept { return model.step(); }
    } controller{dev};
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 20'000'000)
        return false;
      time::instant next = w.now() + time::microseconds(1);
      if (!exec::turn(ex, controller, hc) && !hook.done) {
        next = ex.next_timer();
        exec::min_deadline(next, hc);
        if (next == time::instant::max())
          return false;
      }
      w.wait(next);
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

// The QEMU tests' expectations, with a card and without.
template <class Controller>
void checks_the_card() {
  twin<Controller> t(true);
  REQUIRE(t.run());
  CHECK(t.out == sd_demo::outcome::ok);
  CHECK(printed("sd: SDSC v2 card VT SDSIM, 8192 blocks"));
  CHECK(printed(Controller::bus));
  CHECK(printed("sd: blocks read and checked: 337"));
  CHECK(printed("sd: write and read-back of 2 blocks ok"));
}
template <class Controller>
void reports_no_card() {
  twin<Controller> t(false);
  REQUIRE(t.run());
  CHECK(t.out == sd_demo::outcome::no_card);
  CHECK(printed("sd: no card"));
}

} // namespace

TEST_CASE("rpi-3b sd twin: the card is identified, 337 blocks checked, a write read back") {
  checks_the_card<arasan>();
}

TEST_CASE("rpi-3b sd twin: a card without the pattern is read twice and not written") {
  twin<arasan> t(true);
  for (std::uint32_t lba = 0; lba < 8192; ++lba)
    t.sc.block(lba)[7] ^= std::byte{0x5a};
  const auto written = t.sc.block(8189); // the first block the demo writes on a card of its own
  const std::vector<std::byte> before(written.begin(), written.end());
  REQUIRE(t.run());
  CHECK(t.out == sd_demo::outcome::ok);
  CHECK(printed("sd: no test pattern: 1024 blocks read twice, the same; nothing written"));
  CHECK(printed(" 0 writes, "));
  CHECK(std::memcmp(before.data(), t.sc.block(8189).data(), before.size()) == 0);
}

TEST_CASE("rpi-3b sd twin: no card is reported, status 2") { reports_no_card<arasan>(); }

TEST_CASE("rpi-3b sd twin: the same card on SDHOST passes the same checks") {
  checks_the_card<sdhost>();
}

TEST_CASE("rpi-3b sd twin: no card on SDHOST is reported, status 2") { reports_no_card<sdhost>(); }

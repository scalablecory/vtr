// The capability registers as untrusted input: where the controller says its register sets
// and extended capabilities are, against the window the bus reaches.
#include "caps_model.hpp"
#include "fixture.hpp"

using namespace xt;
using vtr::xhci::testing::caps_model;
namespace cap = vtr::xhci::cap;
namespace ext = vtr::xhci::ext;

namespace {
using caps_driver = xhci::host<caps_model::bus_type, host_dma>;

// Where a controller puts its register sets.
struct layout {
  std::uint32_t caplength = 0x20, runtime = 0x1000, doorbells = 0x2000;
  std::uint32_t slots = 8, ports = 4;
  std::uint32_t xecp = 0; // extended capabilities, in bytes; 0: none
};

// The driver over a window of `bytes` laid out as `where` says.
struct rig {
  rig(const layout& where, std::uint32_t bytes) : model(bytes) {
    if (bytes < cap::bytes)
      return;
    model.set(cap::caplength, where.caplength | (0x0110u << 16));
    model.set(cap::hcsparams1, where.slots | (1u << 8) | (where.ports << 24));
    model.set(cap::hccparams1, xhci::bits::hcc_ac64 | ((where.xecp / 4) << 16));
    model.set(cap::dboff, where.doorbells);
    model.set(cap::rtsoff, where.runtime);
  }
  bool init() {
    const auto r = drv.init(model.bus(), model.window(), dma, time::clock_ref(clock));
    if (!r)
      error = r.error();
    return r.has_value();
  }
  caps_model model;
  host_dma dma;
  ticking_clock clock;
  caps_driver drv;
  xhci::init_error error{};
};
void check_refused(const layout& where, std::uint32_t bytes) {
  rig r(where, bytes);
  CHECK(!r.init());
  CHECK(r.error == xhci::init_error::no_device);
  CHECK_EQ(r.model.outside, 0u);
}
void check_accepted(const layout& where, std::uint32_t bytes) {
  rig r(where, bytes);
  CHECK(r.init());
  r.drv.shutdown();
  CHECK_EQ(r.model.outside, 0u);
}
} // namespace

TEST_CASE("xhci: init refuses doorbells that end past the register window") {
  check_accepted({}, 0x2000 + 4 * 9); // the command doorbell and eight slots'
  check_refused({}, 0x2000 + 4 * 8);
  layout far;
  far.doorbells = 0xfffffffc; // the end would wrap a 32-bit sum
  check_refused(far, 0x4000);
}

TEST_CASE("xhci: init refuses runtime registers that end past the register window") {
  layout where;
  where.doorbells = 0x1000;
  where.runtime = 0x2000;
  check_accepted(where, 0x2040); // interrupter 0 ends at 0x40
  check_refused(where, 0x203c);
  where.runtime = 0xffffffe0;
  check_refused(where, 0x4000);
}

TEST_CASE("xhci: init refuses ports that end past the register window") {
  layout where;
  where.ports = 32;
  where.runtime = 0x100;
  where.doorbells = 0x200;
  check_accepted(where, 0x620);
  check_refused(where, 0x61c);
}

TEST_CASE("xhci: init refuses a CAPLENGTH that leaves the registers unaligned") {
  layout where;
  where.caplength = 0x22;
  check_refused(where, 0x4000);
}

TEST_CASE("xhci: init refuses a window smaller than the capability registers, unread") {
  rig r({}, 0x1c);
  CHECK(!r.init());
  CHECK(r.error == xhci::init_error::no_device);
  CHECK_EQ(r.model.accesses, 0u);
}

TEST_CASE("xhci: extended capabilities past the register window are not read") {
  layout where;
  where.xecp = 0x3000;
  check_accepted(where, 0x3000); // the list starts at the window's end

  // A legacy support capability whose second dword is outside: no handoff is tried.
  where.xecp = 0x2ffc;
  rig r(where, 0x3000);
  r.model.set(0x2ffc, ext::legacy | ext::bios_owned);
  CHECK(r.init());
  CHECK_EQ(r.model.outside, 0u);
  CHECK_EQ(r.model.get(0x2ffc), ext::legacy | ext::bios_owned);
}

TEST_CASE("xhci: a protocol capability is taken whole, its speed IDs as far as the window goes") {
  // USB 3 on ports 1 to 4 with three speed IDs, the capability `at` bytes into the window:
  // the major revision the driver takes for port 1.
  const auto major = [](std::uint32_t at) {
    layout where;
    where.xecp = at;
    rig r(where, 0x3000);
    r.model.set(at, ext::protocol | (3u << 24));
    r.model.set(at + 8, 1u | (4u << 8) | (3u << 28));
    CHECK(r.init());
    CHECK_EQ(r.model.outside, 0u);
    return r.drv.port_major(1);
  };
  CHECK_EQ(major(0x2ff4), 0u); // its fourth dword is outside: passed over
  CHECK_EQ(major(0x2ff0), 3u); // no speed ID inside
  CHECK_EQ(major(0x2fec), 3u); // one inside
  CHECK_EQ(major(0x2fe4), 3u); // all three
}

TEST_CASE("xhci: a controller that starts after init gave up keeps the rings until it halts") {
  rig r({}, 0x3000);
  r.model.late_start = true;
  CHECK(!r.init());
  CHECK(r.error == xhci::init_error::halt_timeout);
  CHECK(r.drv.wedged());
  CHECK_EQ(r.dma.live(), 1);
  r.model.late_start = false;
  CHECK(r.drv.poll());
  CHECK(!r.drv.wedged());
  CHECK_EQ(r.dma.live(), 0);
  CHECK(r.init());
}

TEST_CASE("xhci: a status of all ones does not say that the controller halted") {
  rig r({}, 0x3000);
  REQUIRE(r.init());
  r.model.gone = true;
  r.drv.shutdown();
  CHECK(r.drv.wedged());
  CHECK_EQ(r.dma.live(), 1);
  r.model.gone = false;
  r.drv.shutdown(); // looks again too
  CHECK(!r.drv.wedged());
  CHECK_EQ(r.dma.live(), 0);
}

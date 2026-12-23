// A USB stick (usb::msc::disk) through the DWC2 driver and its register model: the block
// contract, a stick pulled out while it moves data, and the recovery after a lost status.
#include "sim_dwc2.hpp"

#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/testing/storage_rig.hpp>

using namespace vtr;
using dwc2::testing::host_dma;
using dwc2::testing::sim_dwc2;
using io::testing::thrown;
using usb::testing::storage_buffers;
using usb::testing::storage_options;

namespace {

// The controller with nothing on its port. It checks on destruction that the driver broke no
// rule of the device and that every buffer was unmapped.
struct dwc2_bed {
  using driver = dwc2::host<sim_dwc2::space::bus_type, host_dma>;
  host_dma dma;
  sim_dwc2 dev{dma};
  driver drv;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  // Pull the stick out after this many turns of the loop.
  int unplug_after = -1;

  dwc2_bed() { REQUIRE(drv.init(dev.bus(), dma).has_value()); }
  ~dwc2_bed() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dev.toggle_mismatches, 0u);
    CHECK_EQ(dma.mismatched, 0);
    CHECK_EQ(dma.live, 0);
  }
  driver& host() { return drv; }
  void plug(usb::testing::standard_function& f) { dev.attach(&f); }
  void unplug() { dev.detach(); }
  task<io::result<usb::speed>> reset_port() { return usb::reset_root_port(drv, ex, {}); }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = world.now() + time::seconds(200);
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 2'000'000)
        return false;
      if (unplug_after >= 0 && unplug_after-- == 0)
        dev.detach();
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= dev.step();
      progress |= drv.poll();
      if (progress)
        continue;
      const time::instant next = ex.next_timer();
      if (next == time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
};
using rig = usb::testing::storage_rig<dwc2_bed>;

storage_options at_speed(usb::speed s) {
  storage_options o;
  o.speed = s;
  o.bulk_packet = s == usb::speed::high ? 512 : 64;
  return o;
}

} // namespace

TEST_CASE("dwc2: a USB stick passes the block contract at high and full speed") {
  for (const usb::speed s : {usb::speed::high, usb::speed::full})
    for (const char* name : io::testing::block_case_names) {
      rig f(at_speed(s));
      REQUIRE(f.start().has_value());
      const auto r = io::testing::run_block_case(f, name);
      if (!r.ok())
        std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case,
                     r.line, r.expr);
      CHECK(r.ok());
      CHECK_EQ(f.stick.invalid, 0u);
    }
}

TEST_CASE("dwc2: a USB stick with 8-byte packets is read and written") {
  storage_options o = at_speed(usb::speed::full);
  o.bulk_packet = 8; // the status takes two packets, the command block four
  rig f(o);
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(10, 16, 0x2d).ok());
  CHECK(f.reads_as(25, 0x2d));
  CHECK_EQ(f.drive.stats().recoveries, 0u);
}

TEST_CASE("dwc2: a 64 KiB request to a full-speed stick is more than one channel program") {
  rig f(at_speed(usb::speed::full)); // 1024 packets, over the channel's 1023
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(10, 128, 0x2d).ok());
  const auto r = f.read(10, 128);
  REQUIRE(r.ok());
  CHECK_EQ(*r.done.status, 65536u);
  CHECK(r.done.buffer.bytes()[65535] == std::byte{0x2d});
}

TEST_CASE("dwc2: a USB stick pulled out while it moves data fails the request") {
  for (const bool writes : {false, true}) {
    rig f;
    REQUIRE(f.start().has_value());
    f.unplug_after = 60;
    const auto r = writes ? f.write(0, 128, 1) : f.read(0, 128);
    CHECK_EQ(f.unplug_after, -1);
    CHECK(r.kind == thrown::io_failure);
    CHECK(r.code() == io::error::not_connected);
    CHECK_EQ(f.buffers_free(), storage_buffers::count);
  }
}

TEST_CASE("dwc2: a USB stick whose status never comes is recovered, its toggles in step") {
  rig f;
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(5, 1, 0x61).ok());
  f.stick.status_faults = {usb::testing::status_fault::never};
  CHECK(f.read(5).code() == io::error::timed_out);
  f.stick.status_faults.clear();
  CHECK(f.reads_as(5, 0x61));
  CHECK_EQ(f.drive.stats().recoveries, 1u);
}

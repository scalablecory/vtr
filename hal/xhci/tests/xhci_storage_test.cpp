// A USB stick (usb::msc::disk) through the xHCI driver and its register model: the block
// contract, a stick pulled out while it moves data, and the recovery after a lost status.
#include "fixture.hpp"

#include <cstdio>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/usb/testing/storage_rig.hpp>

using namespace xt;
using io::testing::thrown;
using usb::testing::storage_buffers;
using usb::testing::storage_options;

namespace {

struct xhci_bed : fixture {
  unsigned port = 0;
  root view = drv.root_port(usb2_port);
  driver& host() { return drv; }
  void plug(usb::testing::standard_function& f) {
    port = f.speed == usb::speed::super ? usb3_port : usb2_port;
    view = drv.root_port(port);
    dev.attach(port, &f);
  }
  void unplug() { dev.detach(port); }
  task<io::result<usb::speed>> reset_port() { return usb::reset_root_port(view, ex, {}); }
};
using rig = usb::testing::storage_rig<xhci_bed>;

storage_options at_speed(usb::speed s) {
  storage_options o;
  o.speed = s;
  o.bulk_packet = s == usb::speed::super ? 1024 : 512;
  return o;
}

task<void> pull_out(xhci_bed& bed, time::duration after) {
  co_await bed.ex.sleep_for(after);
  bed.unplug();
}
task<void> read_and_pull(rig& f, usb::testing::storage_outcome& out) {
  co_await when_all(rig::read_task(f, 0, 128, {}, out), pull_out(f, time::milliseconds(5)));
}

} // namespace

TEST_CASE("xhci: a USB stick passes the block contract at super and high speed") {
  for (const usb::speed s : {usb::speed::super, usb::speed::high})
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

TEST_CASE("xhci: a USB stick pulled out during a read fails it and gives its buffer back") {
  rig f(at_speed(usb::speed::super));
  REQUIRE(f.start().has_value());
  f.stick.status_faults = {usb::testing::status_fault::never}; // the read is still open then
  usb::testing::storage_outcome out;
  REQUIRE(f.run(read_and_pull(f, out)));
  CHECK(out.kind == thrown::io_failure);
  CHECK(out.code() == io::error::not_connected);
  CHECK_EQ(f.buffers_free(), storage_buffers::count);
}

TEST_CASE("xhci: a USB stick whose status never comes is recovered, its toggles in step") {
  storage_options o = at_speed(usb::speed::super);
  o.removable = false; // of a medium that can be another one by then, find_medium() comes first
  rig f(o);
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(5, 1, 0x61).ok());
  f.stick.status_faults = {usb::testing::status_fault::never};
  CHECK(f.read(5).code() == io::error::timed_out);
  f.stick.status_faults.clear();
  CHECK(f.reads_as(5, 0x61));
  CHECK_EQ(f.drive.stats().recoveries, 1u);
}

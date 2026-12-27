// A USB stick (usb::msc::disk) through the DWC2 driver and its register model: the block
// contract, a stick pulled out while it moves data, and the recovery after a lost status. And
// what a domain that is not coherent asks of a read's buffer (line_dma.hpp), for the stick and
// for transfers made here on a network function's pipes.
#include "line_dma.hpp"

#include <cstdio>
#include <cstring>
#include <vtr/coro/detached.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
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
template <class Domain>
struct bed_on {
  using driver = dwc2::host<sim_dwc2::space::bus_type, Domain>;
  Domain dma;
  sim_dwc2 dev{dma};
  driver drv;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  // Pull the stick out after this many turns of the loop.
  int unplug_after = -1;

  bed_on() { REQUIRE(drv.init(dev.bus(), dma).has_value()); }
  ~bed_on() {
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
using rig = usb::testing::storage_rig<bed_on<host_dma>>;
using lines_bed = bed_on<dwc2::testing::line_dma>;

// A network function whose bulk IN endpoint sends what `function.to_host` holds, a frame
// after another, on a controller that is not coherent.
struct lines_rig {
  usb::testing::ecm_model function;
  lines_bed bed;
  usb::device device;
  alignas(64) std::byte memory[8192];
  bool up = false;

  lines_rig() {
    bed.plug(function);
    std::memset(memory, 0xee, sizeof memory);
    up = bed.run(bring_up());
    function.configuration = 2; // the data interface on
    function.alternates[1] = 1;
  }
  task<void> bring_up() {
    const auto speed = co_await bed.reset_port();
    if (speed) {
      lease scratch = lease::borrow(memory);
      (void)co_await usb::enumerate(bed.drv, bed.ex, *speed, 1, scratch, device, {});
    }
  }
  // A read into `room` bytes at `memory + offset`, after `headroom` more of the lease.
  io::completion<std::size_t> receive(std::size_t offset, std::size_t room,
                                      std::uint32_t headroom = 0) {
    lease into = lease::borrow(std::span(memory).subspan(offset - headroom, headroom + room));
    into.set_region(headroom, 0);
    io::completion<std::size_t> out{};
    CHECK(bed.run(submit_in(std::move(into), out)));
    return out;
  }
  task<void> submit_in(lease into, io::completion<std::size_t>& out) {
    out = co_await usb::submit(bed.drv, in, std::move(into), {});
  }
  io::completion<std::size_t> descriptor(std::uint16_t length, std::size_t offset,
                                         std::size_t room) {
    io::completion<std::size_t> out{};
    CHECK(bed.run(submit_control(usb::get_descriptor(usb::descriptor::device, 0, length),
                                 lease::borrow(std::span(memory).subspan(offset, room)), out)));
    return out;
  }
  task<void> submit_control(usb::setup_packet setup, lease into, io::completion<std::size_t>& out) {
    out = co_await usb::submit(bed.drv, device.ep0, setup, std::move(into));
  }
  usb::pipe in{1, 2, usb::direction::in, usb::transfer_type::bulk, 64, 0, usb::speed::full};
};

usb::testing::bytes counted(std::size_t bytes) {
  usb::testing::bytes out(bytes);
  for (std::size_t i = 0; i < bytes; ++i)
    out[i] = static_cast<std::byte>(i % 251);
  return out;
}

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
  // Of a medium that can be another one by then, find_medium() comes first.
  rig f(storage_options{.removable = false});
  REQUIRE(f.start().has_value());
  REQUIRE(f.write(5, 1, 0x61).ok());
  f.stick.status_faults = {usb::testing::status_fault::never};
  CHECK(f.read(5).code() == io::error::timed_out);
  f.stick.status_faults.clear();
  CHECK(f.reads_as(5, 0x61));
  CHECK_EQ(f.drive.stats().recoveries, 1u);
}

TEST_CASE("dwc2: without coherence a USB stick's data still goes straight to the caller's lease") {
  for (const std::uint16_t packet : {std::uint16_t{64}, std::uint16_t{8}}) {
    storage_options o = at_speed(usb::speed::full);
    o.bulk_packet = packet;
    usb::testing::storage_rig<lines_bed> f(o);
    REQUIRE(f.start().has_value());
    const std::uint64_t copied = f.drv.stats().bounced; // the enumeration's
    REQUIRE(f.write(10, 32, 0x2d).ok());
    const auto r = f.read(10, 32);
    REQUIRE(r.ok());
    for (const std::byte b : r.done.buffer.bytes())
      REQUIRE(b == std::byte{0x2d});
    CHECK_EQ(f.drv.stats().bounced, copied);
    CHECK_EQ(f.dma.lost, 0u);
  }
}

TEST_CASE("dwc2: without coherence a read into part of a cache line loses no byte") {
  lines_rig rig;
  REQUIRE(rig.up);
  const std::uint64_t copied = rig.bed.drv.stats().bounced;
  const auto frame = counted(100);
  struct place {
    std::size_t offset, room;
    std::uint32_t headroom;
    bool shared;
  };
  constexpr place places[] = {{0, 128, 0, false},     // whole lines
                              {260, 188, 0, true},    // the first is a neighbour's too
                              {532, 128, 20, true},   // the last is
                              {788, 172, 20, false}}; // the lease's own on both sides
  std::uint64_t expected = copied;
  for (const place& at : places) {
    rig.function.to_host.push_back(frame);
    const auto got = rig.receive(at.offset, at.room, at.headroom);
    REQUIRE(got.status.has_value());
    REQUIRE(got.buffer.size() == 100u);
    CHECK(std::memcmp(rig.memory + at.offset, frame.data(), 100) == 0);
    expected += at.shared ? 1 : 0;
    CHECK_EQ(rig.bed.drv.stats().bounced, expected);
  }
  const auto got = rig.descriptor(18, 1028, 64); // a control request's data stage
  REQUIRE(got.status.has_value());
  CHECK(std::memcmp(rig.memory + 1028, rig.function.device_descriptor.data(), 18) == 0);
  CHECK_EQ(rig.bed.dma.lost, 0u);
}

TEST_CASE("dwc2: a read into shared lines that the bounce buffer cannot hold comes in parts") {
  lines_rig rig;
  REQUIRE(rig.up);
  const auto frame = counted(3000);
  rig.function.to_host.push_back(frame);
  auto got = rig.receive(4, 4000);
  REQUIRE(got.status.has_value());
  CHECK_EQ(got.buffer.size(), dwc2::bounce_bytes); // as from a lease with that much room
  got = rig.receive(4 + dwc2::bounce_bytes, 1024);
  REQUIRE(got.status.has_value());
  CHECK_EQ(got.buffer.size(), 3000 - dwc2::bounce_bytes);
  CHECK(std::memcmp(rig.memory + 4, frame.data(), frame.size()) == 0);
  CHECK_EQ(rig.bed.dma.lost, 0u);
  // A control request's data stage has one length: refused.
  got = rig.descriptor(3000, 4, 4000);
  REQUIRE(!got.status.has_value());
  CHECK(got.status.error() == io::error::invalid_argument);
}

// A virtual machine that writes on its disk when it was switched on. This is the program itself:
// it runs on the simulated host of hyperv_first.cpp, and in the image of hyperv_machine.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv/vmbus.hpp>

// guide: diary
namespace hv = vtr::hyperv;

// What the program works with. The start-up code has made these, and its loop polls them.
struct vm_devices {
  vtr::exec::executor& loop;
  hv::vmbus& bus;                     // the way to the host's devices
  hv::vmbus_interrupts& channels;     // tells their drivers that something has come
  hv::storvsc& controller;            // the disk controller
  std::uint32_t vp;                   // the number of this processor
  std::optional<hv::host_time>& told; // the time, once the host has told it; lasts until power off
};

// Memory that the host works in. It is static, because a host that stops answering keeps it.
template <std::size_t Pages>
vtr::lease lend(hv::page (&memory)[Pages]) {
  return vtr::lease::borrow(std::as_writable_bytes(std::span(memory)));
}
inline hv::page time_memory[4], disk_memory[32], block_memory[1];

// Seconds since 1970, as the host believes them. Nothing when it offers no time. It is asked once,
// because it stays silent for 5 s after it has told the time. The loop's clock counts from there.
inline vtr::task<std::optional<std::int64_t>> ask_time(vm_devices& vm) {
  if (!vm.told) {
    const auto service = vm.bus.find_offer(hv::time_sync_class);
    if (!service)
      co_return std::nullopt;
    const auto latest = vm.loop.now() + vtr::time::seconds(10);
    vm.told = co_await hv::read_host_time(vm.loop, vm.bus, vm.channels, *service, lend(time_memory),
                                          vm.vp, latest);
    if (!vm.told)
      co_return std::nullopt;
  }
  co_return vm.told->unix_ns_at(vm.loop.now()) / 1'000'000'000;
}

// Writes `now` into the disk's block 0, after the word "switched", and returns what was there.
// Nothing, and nothing written, for a disk without that word: it is somebody else's.
inline vtr::task<std::optional<std::int64_t>> note(hv::storvsc_disk& disk, std::int64_t now) {
  auto read = co_await disk.read_blocks(0, 1, lend(block_memory));
  if (!read.status)
    vtr::io::raise_failure(read.status.error());
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "switched", 8) != 0)
    co_return std::nullopt;

  const auto before = static_cast<std::int64_t>(vtr::load_le64(block + 8));
  vtr::store_le64(block + 8, static_cast<std::uint64_t>(now));
  const auto written = co_await disk.write_blocks(0, std::move(read.buffer));
  if (!written.status)
    vtr::io::raise_failure(written.status.error());
  if (const auto safe = co_await disk.flush(); !safe) // now a power cut cannot undo it
    vtr::io::raise_failure(safe.error());
  co_return before;
}

using say_times = void (*)(std::int64_t now, std::int64_t before); // before: 0 for never

inline vtr::task<const char*> use_devices(vm_devices& vm, hv::scsi_address where, say_times say) {
  const auto now = co_await ask_time(vm);
  if (!now)
    co_return "the host offers no time";
  const auto offer = vm.bus.find_offer(hv::scsi_class);
  if (!offer)
    co_return "the host offers no disks";

  // Half of the memory carries what we say to the controller, and half what it answers.
  (void)co_await vm.controller.start(*offer, lend(disk_memory),
                                     {.vp = vm.vp, .out_ring_bytes = sizeof(disk_memory) / 2});
  hv::storvsc_disk disk(vm.controller, where);
  (void)co_await disk.open(lend(block_memory));
  const auto before = co_await note(disk, *now);
  if (!before)
    co_return "the disk is somebody else's, left alone";
  say(*now, *before);
  co_return nullptr;
}

// Tells `say` when the machine was switched on, and when the time before. Returns what kept it
// from that, or a null pointer. Throws a vtr::failure when the host does not let go of our memory.
inline vtr::task<const char*> write_diary(vm_devices& vm, hv::scsi_address where, say_times say) {
  const char* problem = nullptr;
  try {
    (void)co_await vm.bus.connect({.vp = vm.vp}); // now the bus knows what the host offers
    problem = co_await use_devices(vm, where, say);
  } catch (const vtr::failure& failed) {
    problem = failed.what();
  }
  try {
    (void)co_await vm.controller.stop();
  } catch (const vtr::failure&) {
    // The host still has the controller's memory. Leaving the bus asks for all of it.
  }
  (void)co_await vm.bus.disconnect();
  co_return problem;
}
// guide: end

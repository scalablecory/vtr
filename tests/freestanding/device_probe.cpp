// The devices that start in one call, compiled for each freestanding target, where a header-only
// template is otherwise built by nothing: 32-bit ones among them. A Raspberry Pi's are in
// raspberry_pi_probe.cpp: a compiler each, since a build waits for its longest file.
#include "device_probe.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/transfers.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/virtio/card.hpp>
#include <vtr/virtio/disk.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/timed_disk.hpp>
#include <vtr/xhci/controller.hpp>

namespace {

using namespace device_probe;

struct direct_map {
  volatile void* operator()(vtr::phys_addr at, std::uint64_t) const noexcept {
    return reinterpret_cast<volatile void*>(static_cast<std::uintptr_t>(at.value));
  }
};
using machine_pci =
    vtr::pci::host<vtr::pci::ecam_access, direct_map, vtr::machine::linear_dma_domain<same_memory>>;

template <class Drive>
vtr::task<void> first_block(Drive& drive, std::optional<vtr::pci::address> place,
                            vtr::machine::msi_message line, bool* out_done) {
  alignas(4) static std::array<std::byte, 512> block;
  co_await drive.start(place, {.interrupt = line});
  const auto read = co_await drive.read_blocks(0, 1, vtr::lease::borrow(block));
  *out_done = read.status.has_value();
}

} // namespace

extern "C" bool vtr_freestanding_nvme(machine_pci& pc, vtr::exec::executor& time,
                                      vtr::exec::basic_interrupt_source<line_gate>& interrupts,
                                      vtr::machine::msi_message line, bool* done) {
  static vtr::nvme::drive drive(pc, time);
  vtr::exec::on_line held(interrupts, 0, drive);
  return time.spawn(first_block(drive, pc.first(vtr::nvme::is_drive), line, done)) && held.poll();
}

extern "C" bool vtr_freestanding_e1000(machine_pci& pc, vtr::exec::executor& time,
                                       vtr::buffer_pool& buffers, vtr::machine::msi_message line) {
  static vtr::e1000::igb_card card(pc, time, buffers);
  static vtr::e1000::e1000e_card second(pc, time, buffers);
  card.start(pc.first(vtr::e1000::is_card<vtr::e1000::igb_chip>), {.interrupt = line});
  second.start(pc.first(vtr::e1000::is_card<vtr::e1000::e1000e_chip>));
  return card.poll() && second.poll() && time.spawn(first_frame(card, time, buffers));
}

extern "C" bool vtr_freestanding_xhci(machine_pci& pc, vtr::exec::executor& time,
                                      vtr::buffer_pool& buffers, vtr::machine::msi_message line) {
  static vtr::xhci::controller usb(pc, time);
  usb.start(pc.first(vtr::xhci::is_controller), {.interrupt = line});
  return usb.poll() && time.spawn(first_key(usb, time, buffers));
}

// A driver's own transfers, in every way that one can end, over memory that devices see as the
// processor does and over memory behind a cache.
struct no_order {
  static void before_device() noexcept {}
  static void after_device() noexcept {}
};
struct cached_memory : same_memory {
  static constexpr bool coherent = false;
};
template <class Memory>
std::size_t transfer_each_way(vtr::lease in, vtr::lease out, std::uint32_t& start) {
  static vtr::machine::linear_dma_domain<Memory> domain;
  static vtr::machine::transfers<vtr::machine::linear_dma_domain<Memory>, no_order, 2> with_device(
      domain);
  const auto tell = [&](vtr::dma_addr at) { start = static_cast<std::uint32_t>(at.value); };
  std::size_t moved = 0;
  if (auto read = with_device.device_writes(in)) {
    read->give(tell);
    moved += read->received(4).size();
  }
  if (auto sent = with_device.device_reads(out)) {
    sent->give(tell);
    out = sent->finished();
  }
  if (auto given_up = with_device.device_reads(out))
    given_up->give(tell);
  moved += with_device.held_back();
  with_device.device_stopped();
  return moved;
}

extern "C" std::size_t vtr_freestanding_transfers(vtr::buffer_pool& buffers, std::uint32_t& start) {
  return transfer_each_way<same_memory>(buffers.try_acquire(), buffers.try_acquire(), start) +
         transfer_each_way<cached_memory>(buffers.try_acquire(), buffers.try_acquire(), start);
}

template <class Disk>
vtr::task<void> first_sector(Disk& disk) {
  alignas(4) static std::array<std::byte, 512> block;
  (void)co_await disk.read_blocks(0, 1, vtr::lease::borrow(block));
}

extern "C" bool vtr_freestanding_virtio(machine_pci& pc, vtr::exec::executor& time,
                                        vtr::buffer_pool& buffers, vtr::machine::msi_message line) {
  static vtr::virtio::disk disk(pc, time);
  static vtr::virtio::card card(pc, time, buffers);
  disk.start(pc.first(vtr::virtio::is_disk), {.interrupt = line});
  card.start(pc.first(vtr::virtio::is_card), {.interrupt = line});
  return disk.poll() && card.poll() && time.spawn(first_sector(disk)) &&
         time.spawn(first_frame(card, time, buffers));
}

extern "C" bool vtr_freestanding_timed_disk(vtr::virtio::pci_transport& registers,
                                            vtr::machine::linear_dma_domain<same_memory>& dma,
                                            vtr::exec::executor& time, std::span<std::byte> rings) {
  static vtr::virtio::timed_disk<vtr::virtio::pci_transport,
                                 vtr::machine::linear_dma_domain<same_memory>, vtr::exec::executor>
      disk(time);
  return disk.init(registers, dma, rings).has_value() && disk.poll() &&
         time.spawn(first_sector(disk));
}

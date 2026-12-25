// The devices that start in one call, compiled for each freestanding target, where a header-only
// template is otherwise built by nothing: 32-bit ones among them.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/transfers.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/network_socket.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/timed_disk.hpp>
#include <vtr/xhci/controller.hpp>

namespace {

namespace pi = vtr::raspberry_pi;

// A machine whose devices see memory as the processor does.
struct same_memory {
  static vtr::phys_addr phys_of(const void* at) noexcept {
    return vtr::phys_addr{reinterpret_cast<std::uintptr_t>(at)};
  }
  static constexpr bool coherent = true;
  static void clean(std::span<const std::byte>) noexcept {}
  static void invalidate(std::span<const std::byte>) noexcept {}
};
struct direct_map {
  volatile void* operator()(vtr::phys_addr at, std::uint64_t) const noexcept {
    return reinterpret_cast<volatile void*>(static_cast<std::uintptr_t>(at.value));
  }
};
using machine_pci =
    vtr::pci::host<vtr::pci::ecam_access, direct_map, vtr::machine::linear_dma_domain<same_memory>>;

struct line_gate {
  static void open(unsigned) noexcept {}
};

template <class Drive>
vtr::task<void> first_block(Drive& drive, std::optional<vtr::pci::address> place,
                            vtr::machine::msi_message line, bool* out_done) {
  alignas(4) static std::array<std::byte, 512> block;
  co_await drive.start(place, {.interrupt = line});
  const auto read = co_await drive.read_blocks(0, 1, vtr::lease::borrow(block));
  *out_done = read.status.has_value();
}

template <class Card>
vtr::task<void> first_frame(Card& card, vtr::exec::executor& time, vtr::buffer_pool& buffers) {
  (void)co_await vtr::io::link_change(card, time);
  auto got = co_await card.receive(buffers.try_acquire());
  if (got.status.has_value())
    (void)card.try_transmit(std::move(got.buffer));
}

// Under usb::sockets, on any controller.
template <class Usb>
vtr::task<void> first_key(Usb& usb, vtr::exec::executor& time, vtr::buffer_pool& buffers) {
  vtr::usb::keyboards keys(usb, time, buffers);
  vtr::usb::sockets sockets(usb, time, buffers, keys);
  vtr::io::cancel_source stop;
  vtr::exec::task_scope beside(time);
  beside.spawn(sockets.run(stop.token()));
  (void)co_await keys.pressed();
  stop.request_cancel();
  co_await beside.join();
  co_await keys.close();
}

template <class Slot>
vtr::task<void> meet_card(Slot& slot, vtr::exec::executor& time) {
  vtr::sd::card card(slot, time);
  (void)co_await card.init({});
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

extern "C" bool vtr_freestanding_raspberry_pi(vtr::exec::executor& time, vtr::buffer_pool& buffers,
                                              vtr::exec::basic_interrupt_source<line_gate>& lines) {
  static pi::board<same_memory> board(pi::pi3, time);
  static pi::card_slot slot(board);
  static pi::usb_port usb(board);
  slot.start();
  usb.start();
  vtr::exec::on_line usb_line(lines, 0, usb);
  vtr::exec::on_line slot_line(lines, 1, slot);
  return usb_line.poll() && slot_line.poll() && time.spawn(first_key(usb, time, buffers)) &&
         time.spawn(meet_card(slot, time));
}

extern "C" bool vtr_freestanding_network_socket(vtr::exec::executor& time,
                                                vtr::buffer_pool& buffers) {
  static pi::board<same_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  static pi::network_socket own(usb, board, time, buffers);
  static pi::network_socket adapter(usb, board, time, buffers, pi::ecm_adapter{});
  static vtr::usb::sockets sockets(usb, time, buffers, own, adapter);
  own.start();
  adapter.start();
  return time.spawn(sockets.run({})) && time.spawn(own.run({})) && time.spawn(adapter.run({})) &&
         time.spawn(first_frame(own, time, buffers)) &&
         time.spawn(first_frame(adapter, time, buffers));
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

extern "C" bool vtr_freestanding_timed_disk(vtr::virtio::pci_transport& registers,
                                            vtr::machine::linear_dma_domain<same_memory>& dma,
                                            vtr::exec::executor& time, std::span<std::byte> rings) {
  static vtr::virtio::timed_disk<vtr::virtio::pci_transport,
                                 vtr::machine::linear_dma_domain<same_memory>, vtr::exec::executor>
      disk(time);
  return disk.init(registers, dma, rings).has_value() && disk.poll() &&
         time.spawn(first_sector(disk));
}

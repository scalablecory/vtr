// The devices that start in one call, compiled for each freestanding target, where a header-only
// template is otherwise built by nothing: 32-bit ones among them.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>

namespace {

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

} // namespace

extern "C" bool vtr_freestanding_nvme(machine_pci& pc, vtr::exec::executor& time,
                                      vtr::exec::basic_interrupt_source<line_gate>& interrupts,
                                      vtr::machine::msi_message line, bool* done) {
  static vtr::nvme::drive drive(pc, time);
  vtr::exec::on_line held(interrupts, 0, drive);
  return time.spawn(first_block(drive, pc.first(vtr::nvme::is_drive), line, done)) && held.poll();
}

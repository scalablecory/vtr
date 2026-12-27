// What virtio::disk (disk.hpp) and virtio::card (card.hpp) share: a virtio device at a place of a
// machine's PCI, from the search for its registers to the end of its DMA, with the memory of its
// rings.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/address.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/virtio/transport.hpp>

namespace vtr::virtio::detail {

// The registers of a virtio device of `Pc`: pci_transport, or what a simulated PC names, which
// then also has `bool find_registers(address, virtio_registers&)` in the place of
// pci_transport::find.
template <class Pc>
struct registers_of {
  using type = pci_transport;
};
template <class Pc>
  requires requires { typename Pc::virtio_registers; }
struct registers_of<Pc> {
  using type = typename Pc::virtio_registers;
};

// The device (above). In this order: open(), begin_dma(), take_memory(), and end() when its driver
// has shut it down.
template <class Pc>
class machine_function {
public:
  using registers_type = typename registers_of<Pc>::type;
  enum class found : std::uint8_t { ready, absent, unusable, silent };

  explicit machine_function(Pc& pc) noexcept : pc_(&pc) {}

  // Finds the registers of the device at `place`, if `match` takes it, and resets it: it was
  // possibly left running, and gets the bus only after that. For a device that does not react
  // the core waits a million reads of a register, seconds under a hypervisor.
  template <class Match>
  [[nodiscard]] found open(pci::address place, Match match) noexcept {
    if (place != place_)
      bars_ = {};
    place_ = place;
    auto function = pc_->function(place);
    if (function.vendor() == 0xffff)
      return found::absent;
    if (!match(function))
      return found::unusable;
    settle(function);
    if (!find(function))
      return found::unusable;
    if (registers.reset())
      return found::ready;
    return registers.status() == status::absent ? found::absent : found::silent;
  }
  void begin_dma() noexcept {
    pc_->function(place_).set_command(pci::cmd::bus_master);
    dma_ = true;
  }
  // From the page heap. Empty when it has none.
  [[nodiscard]] std::span<std::byte> take_memory(std::size_t bytes) noexcept {
    auto* const memory = static_cast<std::byte*>(alloc::pages::allocate(bytes, alignment));
    if (memory != nullptr)
      memory_ = {memory, bytes};
    return memory_;
  }
  void end_dma() noexcept {
    if (!dma_)
      return; // and the function is left alone: another driver may have it by now
    dma_ = false;
    pc_->function(place_).set_command(0, pci::cmd::bus_master);
  }
  void end() noexcept {
    end_dma();
    if (!memory_.empty())
      alloc::pages::deallocate(memory_.data(), memory_.size(), alignment);
    memory_ = {};
  }

  registers_type registers{};

private:
  static constexpr std::size_t alignment = 4096;

  // A device that was pulled out and is back has lost the addresses of its registers: it gets
  // those that it had at the last open() here. Its memory is not decoded until find().
  template <class Function>
  void settle(Function& function) noexcept {
    function.set_command(pci::cmd::intx_disable, pci::cmd::memory | pci::cmd::bus_master);
    for (unsigned i = 0; i < bars_.size(); ++i) {
      const pci::bar at = function.read_bar(i);
      if (!at.present() || !at.memory)
        continue;
      if (at.base.value != 0) {
        bars_[i] = at.base;
      } else if (bars_[i].value != 0) {
        const auto offset = static_cast<std::uint16_t>(pci::reg::bar0 + 4 * i);
        function.write32(offset, static_cast<std::uint32_t>(bars_[i].value));
        if (at.is64)
          function.write32(offset + 4u, static_cast<std::uint32_t>(bars_[i].value >> 32));
      }
    }
  }
  template <class Function>
  bool find(Function& function) noexcept {
    if constexpr (requires { typename Pc::virtio_registers; })
      return pc_->find_registers(place_, registers);
    else
      return registers.find(function, pc_->bridge(), pc_->mapper());
  }

  Pc* pc_;
  pci::address place_{};
  std::array<bus_addr, 6> bars_{}; // of the device at place_
  std::span<std::byte> memory_{};  // the driver's rings
  bool dma_ = false;
};

} // namespace vtr::virtio::detail

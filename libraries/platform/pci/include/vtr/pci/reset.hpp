// Resets what is behind a port and gives it back what its configuration space held, whoever
// had put it there: firmware, `assign` or a driver.
//
//   std::array<pci::saved_function, 8> storage;       // one for the port, one for each function
//   if (const auto port = pci::port_above(pc.function(card)))
//     const auto did = pci::reset_below(*port, storage, now, sleep);
//
// Everything behind the port is reset, not only the card: the drivers of all of it stop first
// and start again after it, as after the first start. The addresses, the command register
// (memory decoding and DMA as they were), MSI, and the control registers of PCI Express come
// back. What does not:
//   - The table of an MSI-X interrupt. It is in the device's own registers, and each of its
//     vectors is masked after a reset. `empty_tables` counts the functions that had one in
//     use; a driver that sends its interrupts again, as host::send_interrupts does, needs
//     nothing else.
//   - Extended capabilities (from 0x100 on), such as the masks of error reporting.
//   - A function that did not answer before the reset. For a device that may fall silent, save
//     while it is well (`saved_functions`) and drive the reset yourself (`subtree_reset`).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/topology.hpp>

namespace vtr::pci {

// The bridge whose secondary bus `function` is on: for a card, the port that it is plugged into.
// Nothing on the bus where the host bridge's numbers begin, `first_bus`, and nothing where no
// bridge leads to the function's bus.
template <config_access C>
[[nodiscard]] std::optional<device<C>> port_above(const device<C>& function,
                                                  std::uint8_t first_bus = 0) noexcept;

// What the configuration space of one function held. For saved_functions alone.
struct saved_function {
  address addr{};
  std::uint16_t parent = node::none; // the index of the bridge above it; none for the port
  std::uint8_t header = 0;           // header type, without bit 7
  // The offsets of its capabilities; 0: it has none.
  std::uint8_t pcie = 0, msi = 0, msix = 0;
  std::uint32_t words[16]{}; // the header
  std::uint16_t device_control = 0, link_control = 0, device_control_2 = 0;
  std::uint32_t message[6]{}; // the MSI capability, its control register included
  std::uint16_t msix_control = 0;
};

// A port and the functions behind it, as they were when `save` read them.
class saved_functions {
public:
  // One place for the port and one for each function behind it. `storage` outlives this.
  explicit saved_functions(std::span<saved_function> storage) noexcept : places_(storage) {}
  saved_functions(const saved_functions&) = delete;
  saved_functions& operator=(const saved_functions&) = delete;

  // Reads `port` and all that answers behind it, by the bus numbers that the bridges have, and
  // writes nothing: drivers may be running. False, and nothing is kept, if `port` is no bridge
  // or the storage is too small.
  template <config_access C>
  [[nodiscard]] bool save(const device<C>& port) noexcept;

  // The functions behind the port.
  [[nodiscard]] std::size_t functions() const noexcept { return count_ ? count_ - 1 : 0; }

  // --- for subtree_reset ---
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] const saved_function& operator[](std::size_t i) const noexcept {
    return places_[i];
  }
  [[nodiscard]] address root() const noexcept { return root_; }
  // Writes back what that function held. False, and nothing written, if another device is there.
  // The port, index 0, keeps its registers through the reset and is left alone.
  template <config_access C>
  [[nodiscard]] bool program(C& access, std::size_t index) const noexcept;

private:
  template <config_access C>
  bool save_bus(C& access, std::size_t bridge) noexcept;

  std::span<saved_function> places_;
  std::size_t count_ = 0;
  address root_{}; // the bridge on the first bus that the port is behind, or the port
};

// Resets the port, waits, and programs again what `saved` holds of it, a level at a time and
// each wait bounded: secondary_reset and then the steps of subtree_restore. `poll` never waits;
// call it until it returns nothing, or the port may hold the reset for good. `saved` and the
// configuration access outlive it.
template <config_access C>
class subtree_reset {
public:
  // Starts the reset. `saved` holds something.
  explicit subtree_reset(C& access, const saved_functions& saved, std::uint64_t now_us,
                         reset_timing timing = {}) noexcept
      : access_(&access), saved_(&saved), timing_(timing),
        resetting_(device<C>(access, saved[0].addr), now_us, timing) {}

  // Goes on at `now_us`; returns when to call again, or nothing once finished.
  std::optional<std::uint64_t> poll(std::uint64_t now_us) noexcept {
    if (!restoring_) {
      if (const auto next = resetting_.poll(now_us))
        return next;
      if (resetting_.state() != reset_state::done)
        return std::nullopt;
      restoring_.emplace(*access_, *saved_, 0, saved_->root(), now_us, timing_);
    }
    return restoring_->poll(now_us);
  }

  // How the reset went, for the device directly behind the port.
  [[nodiscard]] reset_state state() const noexcept { return resetting_.state(); }
  // The functions that did not come back, or are another device now: they were not programmed.
  // Whole once finished.
  [[nodiscard]] std::size_t missing() const noexcept {
    return restoring_ ? restoring_->missing() : saved_->functions();
  }

private:
  C* access_;
  const saved_functions* saved_;
  reset_timing timing_;
  secondary_reset<C> resetting_;
  std::optional<detail::level_restore<C, saved_functions>> restoring_{}; // after the reset
};

// What reset_below did.
struct reset_report {
  reset_state state = reset_state::no_port; // done: the device behind the port answers again
  std::size_t functions = 0;                // behind the port, before the reset
  std::size_t missing = 0;                  // of those, not back: they have no address
  std::size_t empty_tables = 0; // had MSI-X on: their drivers send their interrupts again
  std::uint64_t took_us = 0;
  // Whether all that was there is there again.
  [[nodiscard]] bool complete() const noexcept {
    return state == reset_state::done && missing == 0;
  }
};

// All of it in one call that blocks, 0.1 s at least, for a program that has nothing else to do;
// otherwise use subtree_reset. `now()` gives microseconds of a clock that only goes forward, and
// `sleep(us)` waits about that long. With no_port and no_room nothing was reset.
template <config_access C, class Now, class Sleep>
[[nodiscard]] reset_report reset_below(device<C> port, std::span<saved_function> storage, Now&& now,
                                       Sleep&& sleep, reset_timing timing = {}) noexcept;

} // namespace vtr::pci

#include <vtr/pci/detail/reset_impl.hpp> // IWYU pragma: export

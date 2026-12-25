// The bodies of host.hpp's functions. Their declarations and contracts are in `../host.hpp`,
// which includes this file at its end.
#pragma once

#include <vtr/pci/host.hpp>

namespace vtr::pci {

template <config_access C, class Match>
bool places<C, Match>::next_bus() noexcept {
  for (unsigned word = 0; word < 8; ++word) {
    std::uint32_t& bits = waiting_.bits[word];
    if (bits == 0)
      continue;
    bus_ = static_cast<std::uint8_t>(word * 32 + static_cast<unsigned>(std::countr_zero(bits)));
    bits &= bits - 1;
    device_ = function_ = 0;
    functions_ = 1;
    return true;
  }
  return false;
}

template <config_access C, class Match>
bool places<C, Match>::next() {
  for (;;) {
    if (function_ == functions_) { // the next device, or the next bus
      function_ = 0;
      functions_ = 1;
      if (++device_ >= 32 && !next_bus())
        return false;
    }
    at_ = {bus_, device_, function_++};
    const device<C> found(*config_, at_);
    if (absent(found.vendor()))
      continue; // without a function 0 there is no device
    if (at_.function == 0 && found.multifunction())
      functions_ = 8;
    if (found.header_type() == 1)
      if (const std::uint8_t below = found.read8(reg::secondary_bus); below > bus_)
        waiting_.insert(below);
    if (match_(found))
      return true;
  }
}

template <config_access C, class Map, class Dma>
auto host<C, Map, Dma>::map(bus_addr at, std::uint64_t size) noexcept -> registers_type {
  const auto where = bridge_.to_phys(at, size);
  return where ? registers_type(map_(*where, size)) : registers_type{};
}

template <config_access C, class Map, class Dma>
bus_addr host<C, Map, Dma>::settle(device<C>& function, unsigned number, const bar& found,
                                   bus_addr before) noexcept {
  if (found.base.value != 0 || before.value == 0)
    return found.base;
  const unsigned low = reg::bar0 + 4 * number;
  function.write32(low, static_cast<std::uint32_t>(before.value));
  if (found.is64)
    function.write32(low + 4, static_cast<std::uint32_t>(before.value >> 32));
  return before;
}

template <config_access C, class Map, class Dma>
auto host<C, Map, Dma>::open(address place, const register_window& wanted) -> opened_type {
  device<C> function(config_, place);
  if (absent(function.vendor()))
    vtr::raise<vtr::io_failure>(open_error::absent);
  function.set_command(cmd::intx_disable, cmd::bus_master);
  bar_addresses bus{};
  if (msix_info table; function.read_msix(table)) {
    function.enable_msix(table, false);
    if (table.table_bar != wanted.bar)
      if (const bar at = function.read_bar(table.table_bar); at.present() && at.memory)
        bus.table = settle(function, table.table_bar, at, wanted.before.table);
  }
  if (msi_info message; function.read_msi(message))
    function.disable_msi(message);

  const bar at = function.read_bar(wanted.bar);
  if (!at.present() || !at.memory || at.size < wanted.least)
    vtr::raise<vtr::invalid_argument>(open_error::no_registers);
  bus.registers = settle(function, wanted.bar, at, wanted.before.registers);
  const std::uint64_t size = at.size < wanted.most ? at.size : wanted.most;
  const registers_type registers =
      bus.registers.value != 0 ? map(bus.registers, size) : registers_type{};
  if (!registers)
    vtr::raise<vtr::invalid_argument>(open_error::unreachable);
  function.set_command(cmd::memory);
  return opened_type(function, registers, size, bus);
}

template <config_access C, class Map, class Dma>
interrupt_kind host<C, Map, Dma>::send_interrupts(address place, dma_addr where, std::uint32_t data,
                                                  unsigned vector) noexcept {
  device<C> function(config_, place);
  if (msix_info table; function.read_msix(table) && vector < table.table_size) {
    if (const bar at = function.read_bar(table.table_bar); table.table_fits(at)) {
      const std::uint64_t entry = std::uint64_t{table.table_offset} + vector * 16u;
      const registers_type words =
          at.base.value != 0 ? map(bus_addr{at.base.value + entry}, 16) : registers_type{};
      if (words) {
        words.template write<std::uint32_t>(12, 1); // masked while it changes
        words.template write<std::uint32_t>(0, static_cast<std::uint32_t>(where.value));
        words.template write<std::uint32_t>(4, static_cast<std::uint32_t>(where.value >> 32));
        words.template write<std::uint32_t>(8, data);
        words.template write<std::uint32_t>(12, 0);
        function.enable_msix(table, true);
        return interrupt_kind::msix;
      }
    }
  }
  if (msi_info message;
      vector == 0 && function.read_msi(message) && function.enable_msi(message, where, data))
    return interrupt_kind::msi;
  return interrupt_kind::none;
}

} // namespace vtr::pci

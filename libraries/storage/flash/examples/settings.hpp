// A thermostat's settings, kept in raw flash. Two erase units take turns, so that the settings
// in force stay where they are until the new ones are complete.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/flash/flash.hpp>

namespace thermostat {

struct settings {
  std::uint32_t number = 0; // of the save that wrote them; 0: there are none
  std::int32_t celsius = 20;
  std::uint32_t check = 0;
};

// FNV-1a of what `check` protects. Erased flash, which is all ones, does not have the right one.
inline std::uint32_t check_of(const settings& s) {
  std::uint32_t hash = 2166136261u;
  for (const std::byte b : std::as_bytes(std::span(&s, 1)).first(offsetof(settings, check)))
    hash = (hash ^ std::to_integer<std::uint32_t>(b)) * 16777619u;
  return hash;
}

// What is at `offset`, or settings with the number 0 when that is not whole. Where the power
// went during a write, flash may give the right bytes now and others later, so only what is
// the same 16 times counts.
template <vtr::flash::device Flash>
vtr::task<settings> look(Flash& flash, std::uint64_t offset) {
  settings first;
  for (int reading = 0; reading < 16; ++reading) {
    settings found;
    const auto bytes = std::as_writable_bytes(std::span(&found, 1));
    const auto read = co_await flash.read(offset, sizeof found, vtr::lease::borrow(bytes));
    read.status.value();
    if (reading == 0)
      first = found;
    if (found.check != check_of(found) || found.number != first.number ||
        found.celsius != first.celsius)
      co_return settings{};
  }
  co_return first;
}

template <vtr::flash::device Flash>
vtr::task<settings> load(Flash& flash) {
  const settings one = co_await look(flash, 0);
  const settings other = co_await look(flash, flash.geometry().erase_unit);
  co_return one.number > other.number ? one : other;
}

// Whether the first two erase units read as a new chip does.
template <vtr::flash::device Flash>
vtr::task<bool> blank(Flash& flash) {
  const std::uint32_t unit = flash.geometry().erase_unit;
  std::vector<std::byte> memory(unit);
  for (std::uint64_t at = 0; at < 2ull * unit; at += unit) {
    const auto read = co_await flash.read(at, unit, vtr::lease::borrow(memory));
    read.status.value();
    if (std::ranges::any_of(memory, [](std::byte b) { return b != std::byte{0xff}; }))
      co_return false;
  }
  co_return true;
}

// When it returns, the chip has said that the settings are written. It uses the first two erase
// units of the flash, and throws when they hold something else. One save at a time, and no
// load() meanwhile.
template <vtr::flash::device Flash>
vtr::task<void> save(Flash& flash, std::int32_t celsius) {
  const vtr::flash::geometry size = flash.geometry();
  if (size.erase_unit < sizeof(settings) || size.bytes / size.erase_unit < 2)
    throw std::length_error("no room for the settings, or the chip is not open");
  const settings one = co_await look(flash, 0);
  const settings other = co_await look(flash, size.erase_unit);
  if (one.number == 0 && other.number == 0) {
    const bool unused = co_await blank(flash);
    if (!unused)
      throw std::runtime_error("no settings are here, and something else is");
  }
  settings next{.number = std::max(one.number, other.number) + 1, .celsius = celsius};
  next.check = check_of(next);

  const std::uint64_t place = one.number > other.number ? size.erase_unit : 0; // the older ones
  const auto erased = co_await flash.erase(place, size.erase_unit);
  erased.value();

  // Whole program units: as many bytes as the flash writes at once.
  const std::size_t units = (sizeof next + size.program_unit - 1) / size.program_unit;
  std::vector<std::byte> memory(units * size.program_unit);
  std::memcpy(memory.data(), &next, sizeof next);
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size()));
  const auto programmed = co_await flash.program(place, std::move(bytes));
  programmed.status.value();
}

} // namespace thermostat

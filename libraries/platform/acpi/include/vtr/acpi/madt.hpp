// What the MADT, the table of processors and interrupt controllers, says about a legacy
// interrupt and about the processors that may be started (ACPI 6.5, 5.2.12).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/acpi/entries.hpp>

namespace vtr::acpi {

// Where a legacy interrupt arrives, and how that input has to be set up.
struct interrupt_pin {
  std::uint32_t io_apic = 0; // the physical address of the I/O APIC's registers
  std::uint8_t pin = 0;      // which of its inputs, from 0
  bool level = false;        // level triggered, else edge triggered
  bool active_low = false;   // else active high
};

// The processors that basic_tables::list_processors found.
struct processor_list {
  std::span<std::uint32_t> listed; // the front of the caller's array: APIC ids
  // No processor is missing: there was room for all, and the MADT was there and could be
  // read to its end.
  bool complete = false;
};

namespace detail {
// basic_tables::interrupt_input on the bytes of an MADT.
inline std::optional<interrupt_pin> interrupt_input(std::span<const std::byte> madt,
                                                    unsigned irq) noexcept {
  if (irq > 15)
    return std::nullopt;
  // Without an entry that says otherwise, an ISA interrupt has the global number that it
  // had on the 8259, on an edge and active high.
  std::uint32_t global = irq;
  std::uint16_t flags = 0;
  bool named = false, taken = false; // irq has an entry; its own number is another's
  for (const entry record : entries(madt)) {
    const std::byte* p = record.bytes.data();
    if (record.type != 2 || record.bytes.size() < 10 || load<std::uint8_t>(p + 2) != 0)
      continue;
    const auto target = load<std::uint32_t>(p + 4);
    if (load<std::uint8_t>(p + 3) != irq) {
      taken |= target == irq;
    } else if (!named) {
      named = true;
      global = target;
      flags = load<std::uint16_t>(p + 8);
    }
  }
  const unsigned polarity = flags & 3, trigger = flags >> 2 & 3; // 0: as the bus has it
  if ((!named && taken) || polarity == 2 || trigger == 2)        // 2 is reserved
    return std::nullopt;

  // The I/O APIC whose first input is the nearest at or below the number.
  std::optional<interrupt_pin> found;
  std::uint32_t nearest = 0;
  for (const entry record : entries(madt)) {
    const std::byte* p = record.bytes.data();
    if (record.type != 1 || record.bytes.size() < 12)
      continue;
    const auto address = load<std::uint32_t>(p + 4), first = load<std::uint32_t>(p + 8);
    if (address == 0 || first > global || (found && first <= nearest))
      continue;
    nearest = first;
    const auto input = std::min<std::uint32_t>(global - first, 255);
    found = interrupt_pin{address, static_cast<std::uint8_t>(input), trigger == 3, polarity == 3};
  }
  if (found && global - nearest >= 240) // the most inputs that an I/O APIC can have
    return std::nullopt;
  return found;
}

// basic_tables::list_processors on the bytes of an MADT.
inline processor_list list_processors(std::span<const std::byte> madt, std::span<std::uint32_t> out,
                                      std::uint32_t boot) noexcept {
  if (out.empty())
    return {};
  out[0] = boot;
  std::size_t count = 1, end = 44;
  for (const entry record : entries(madt)) {
    const std::byte* p = record.bytes.data();
    end += record.bytes.size();
    std::uint32_t id = 0;
    if (record.type == 0 && record.bytes.size() >= 8 && (load<std::uint32_t>(p + 4) & 1))
      id = load<std::uint8_t>(p + 3);
    else if (record.type == 9 && record.bytes.size() >= 16 && (load<std::uint32_t>(p + 8) & 1))
      id = load<std::uint32_t>(p + 4);
    else
      continue;
    if (std::ranges::contains(out.first(count), id))
      continue;
    if (count == out.size())
      return {out, false};
    out[count++] = id;
  }
  return {out.first(count), end == madt.size()};
}
} // namespace detail

} // namespace vtr::acpi

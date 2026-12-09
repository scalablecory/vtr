// The machine services a HAL backend provides to drivers and compositions (decision 0025),
// as concepts: selection is static, so a backend is a type the composition names, and an
// unselected one adds nothing. The other HAL concepts live with their libraries; this
// README lists them all.
#pragma once

#include <concepts>
#include <cstdint>
#include <string_view>
#include <vtr/buffer/lease.hpp>

namespace vtr::machine {

// DMA: device addresses for leases (buffer's dma_mapper: map/unmap around each transfer)
// and for driver-owned memory such as descriptor rings (`address_of`). `coherent` states
// whether the device sees CPU caches without maintenance (true for x86-64 and virtio);
// a driver for a non-coherent machine must flush and invalidate around transfers, and a
// driver that has no code for that refuses a mapper whose `coherent` is false.
template <class M>
concept dma_mapper = vtr::dma_mapper<M> && requires(const void* p) {
  { M::address_of(p) } -> std::same_as<std::uint64_t>;
  { M::coherent } -> std::convertible_to<bool>;
};

// MMIO: maps [phys, phys+size) uncached and returns its address (nullptr if it cannot).
template <class F>
concept mmio_mapper = requires(F& f, std::uint64_t phys, std::uint64_t size) {
  { f(phys, size) } -> std::convertible_to<volatile void*>;
};

// A message-signalled interrupt: what a device writes, and where, to raise a line.
struct msi_message {
  std::uint64_t address = 0;
  std::uint32_t data = 0;
};

// Interrupt lines a device can be wired to (MSI/MSI-X on PCI): `lines()` of them, numbered
// from 0; `message_for(line)` is what to program into the device; `set_sink(s)` routes
// every line to `s` (an exec::interrupt_source on the targets that have the executor; the
// sink type is a parameter so this library does not depend on it). Register the sink
// before enabling device interrupts.
template <class I, class Sink>
concept interrupt_lines = requires(I& i, const I& ci, unsigned line, Sink* s) {
  { ci.lines() } -> std::convertible_to<unsigned>;
  { ci.message_for(line) } -> std::same_as<msi_message>;
  i.set_sink(s);
};

// A diagnostic console (serial port, stderr): writes text, never blocks for long and
// never fails visibly (a console that cannot write drops the text).
template <class C>
concept console = requires(C& c, std::string_view s) {
  { c.write(s) } -> std::same_as<void>;
};

} // namespace vtr::machine

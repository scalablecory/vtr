// The machine services a HAL backend provides to drivers and compositions (decision 0025),
// as concepts: selection is static, so a backend is a type the composition names, and an
// unselected one adds nothing. The other HAL concepts live with their libraries; the
// machine README ("HAL concepts") has a table of those that most backends implement.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>

namespace vtr::machine {

// --- DMA domains (decision 0039) -----------------------------------------------------------
// Which way a transfer goes: what cache maintenance a non-coherent domain does.
enum class dma_direction : std::uint8_t { to_device, from_device, both };
enum class dma_error : std::uint8_t {
  unaddressable, // the memory lies outside what the device can reach (its window or mask)
  exhausted,     // the domain has no mapping left (an IOMMU's or bounce pool's), or a
                 // `transfers` no place
  shares_a_line, // `transfers` only: a cache line of the buffer holds bytes of others too
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(dma_error why) noexcept {
  switch (why) {
  case dma_error::unaddressable:
    return "the device cannot reach this memory";
  case dma_error::exhausted:
    return "the device has as much memory in use as it can: it needs some back first";
  case dma_error::shares_a_line:
    return "the buffer shares a cache line with other data";
  }
  return "unknown error";
}

// The bytes a lease's mapping covers: its data and its tailroom, what a device reads
// when sending it and may write when receiving into it. The lease's offset and size must
// not change between map and unmap.
[[nodiscard]] inline std::span<std::byte> dma_range(const lease& l) noexcept {
  return {l.bytes().data(), std::size_t{l.size()} + l.tailroom()};
}
// The direction to map (and unmap) `buffer` with when the device writes into its tailroom. The
// mapping covers the bytes it holds already, and `from_device` alone lets a domain drop
// those (a cache invalidated, a bounce copy written back), so with any it is `both`.
[[nodiscard]] inline dma_direction dma_read_direction(const lease& buffer) noexcept {
  return buffer.size() == 0 ? dma_direction::from_device : dma_direction::both;
}

// One device's view of memory. `map(l, dir)` gives the device an address for
// dma_range(l), valid until `unmap(l, dir)`, which the driver calls when the device is
// done with it and before the lease is handed on. `map_static(s)` maps memory the driver
// keeps while the device runs (rings, headers), once; addresses inside it are its result
// plus the offset; `unmap_static(s)` ends it. Either map can fail (dma_error): a driver
// treats that as a resource failure, counted, never as an address. `coherent`: the
// device sees CPU caches without maintenance; a non-coherent domain cleans and
// invalidates in map and unmap by direction, and a driver whose shared rings need
// coherence refuses one whose `coherent` is false. What a device writes through a
// non-coherent domain is whole cache lines: bytes it writes into a line that also holds
// someone else's can be lost behind a success, so a driver checks owns_dma_lines()
// (dma_lines.hpp) and refuses or copies the rest.
template <class D>
concept dma_domain =
    requires(D& d, const lease& l, dma_direction dir, std::span<const std::byte> s) {
      { d.map(l, dir) } -> std::same_as<std::expected<dma_addr, dma_error>>;
      d.unmap(l, dir);
      { d.map_static(s) } -> std::same_as<std::expected<dma_addr, dma_error>>;
      d.unmap_static(s);
      { D::coherent } -> std::convertible_to<bool>;
    };

// How a platform's memory looks to its devices, for linear_dma_domain: the physical
// address of a pointer, whether DMA is coherent, and the cache maintenance otherwise
// (`clean`: write dirty lines back before a device reads; `invalidate`: drop stale lines
// before the CPU reads what a device wrote).
template <class M>
concept dma_memory = requires(const void* p, std::span<const std::byte> s) {
  { M::phys_of(p) } -> std::same_as<phys_addr>;
  { M::coherent } -> std::convertible_to<bool>;
  M::clean(s);
  M::invalidate(s);
};

// A domain whose device sees physical memory through one window (`dma-ranges`, a DMA
// mask: physical [from, from + size) is device [to, to + size)). Mappings hold no
// resource; a range outside the window is unaddressable.
template <dma_memory Memory>
class linear_dma_domain {
public:
  static constexpr bool coherent = Memory::coherent;
  using window = address_window<phys_addr, dma_addr>;

  constexpr linear_dma_domain() noexcept = default;
  constexpr explicit linear_dma_domain(window w) noexcept : w_(w) {}

  std::expected<dma_addr, dma_error> map(const lease& l, dma_direction dir) noexcept {
    const auto r = dma_range(l);
    const auto a = translate(r);
    if (a && !coherent) {
      if (dir != dma_direction::from_device)
        Memory::clean(r);
      if (dir != dma_direction::to_device)
        Memory::invalidate(r); // no dirty line may be written over what the device writes
    }
    return a;
  }
  void unmap(const lease& l, dma_direction dir) noexcept {
    if (!coherent && dir != dma_direction::to_device)
      Memory::invalidate(dma_range(l)); // lines the CPU fetched while the device wrote
  }
  std::expected<dma_addr, dma_error> map_static(std::span<const std::byte> s) noexcept {
    return translate(s);
  }
  void unmap_static(std::span<const std::byte>) noexcept {}

  [[nodiscard]] constexpr window bounds() const noexcept { return w_; }

private:
  std::expected<dma_addr, dma_error> translate(std::span<const std::byte> s) const noexcept {
    if (const auto a = w_.translate(Memory::phys_of(s.data()), s.size()))
      return *a;
    return std::unexpected(dma_error::unaddressable);
  }
  window w_ = window::identity();
};

// MMIO: maps physical [phys, phys + size) uncached and returns its address (nullptr if it
// cannot). A PCI BAR is a bus address: translate it with pci::host_bridge first.
template <class F>
concept mmio_mapper = requires(F& f, phys_addr phys, std::uint64_t size) {
  { f(phys, size) } -> std::convertible_to<volatile void*>;
};

// A message-signalled interrupt: what a device writes, and where (an address in the
// device's view of memory), to raise a line.
struct msi_message {
  dma_addr address{};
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

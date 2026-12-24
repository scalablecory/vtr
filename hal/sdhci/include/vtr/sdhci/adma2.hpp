// ADMA2 for sdhci::host (SD Host Controller Simplified Specification 4.20, 1.13): the
// controller moves a request's data between the card and memory itself, by a table of
// descriptors. host<adma2<Bus, Domain>> is a host<Bus> with it; a host<Bus> has none of it, in
// code or in fields. It goes with an SDIO card too: host<sdio_slot<adma2<Bus, Domain>>>.
//
// 32-bit descriptors only (8 bytes: attributes, length, address). A request takes one for each
// `adma2_piece` bytes, less than the field's most, so that no descriptor needs the length 0
// that stands for 64 KiB. The data and the table are mapped with the machine::dma_domain for
// the request, so a domain that is not coherent maintains both.
//
// A request goes through the data port instead, and is counted in adma2_stats::by_port, when
// the controller has no ADMA2 (its capabilities), the data's address or length is not a
// multiple of 4, the table is too short, the domain gives no address below 4 GiB, or the domain
// is not coherent and a read's first or last cache line is not all its lease's
// (machine::owns_dma_lines).
//
// The controller writes to the lease of a read until it is stopped. An error, a cancellation or
// shutdown() stops it by the reset of the DAT line, which ends its DMA (2.2.12), before the
// lease is unmapped and given back. When that reset does not finish, nothing says that the DMA
// has ended: the driver keeps the lease, mapped, completes the request without it
// (`request::buffer` empty), and stops running: every later request is completed with closed.
// The next init() that resets the controller gives the lease back. A host destroyed before
// that leaks the lease: its release is never called. The table is the caller's, and has to stay
// valid just as long.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vtr/barrier/dma.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/sdhci/sdhci.hpp>

namespace vtr::sdhci {

inline constexpr std::uint32_t adma2_piece = 32 * 1024;  // bytes a descriptor moves at most
inline constexpr std::size_t adma2_descriptor_bytes = 8; // of the 32-bit form
inline constexpr std::uint32_t adma2_alignment = 4;      // of the table and the data (1.13.3)
inline constexpr std::uint16_t adma2_valid = 1, adma2_end = 2, adma2_transfer = 2 << 4;

// The table memory that requests of `bytes` need.
constexpr std::size_t adma2_table_bytes(std::size_t bytes) noexcept {
  return (bytes + adma2_piece - 1) / adma2_piece * adma2_descriptor_bytes;
}

// What the DMA did (host::dma_stats()).
struct adma2_stats {
  std::uint64_t transfers = 0;  // requests moved by DMA
  std::uint64_t by_port = 0;    // requests with data that went through the data port
  std::uint64_t errors = 0;     // ADMA errors
  std::uint64_t kept = 0;       // leases kept from a controller that did not stop
  std::uint32_t last_error = 0; // the ADMA Error Status of the last one (2.2.30)
};

// A request's DMA, for host only: its mappings, its table, and a lease that the controller may
// still write to.
template <machine::dma_domain Domain>
class adma2_engine {
public:
  adma2_engine() noexcept = default;
  adma2_engine(const adma2_engine&) = delete;
  adma2_engine& operator=(const adma2_engine&) = delete;
  ~adma2_engine() {} // a kept lease is leaked: the controller may still write to it

  // The controller was reset, so it writes to nothing: a kept lease goes back.
  void after_reset() noexcept {
    if (!std::exchange(keeping_, false))
      return;
    unmap(slot_.held, held_direction_);
    slot_.held.~lease();
  }
  void attach(Domain* domain, std::span<std::byte> table, bool capable) noexcept {
    domain_ = domain;
    table_ = table;
    capable_ = capable && domain != nullptr;
  }

  // Maps the request's data and its table, written, in the device's order. The table's device
  // address, or nullopt: this request goes through the data port.
  std::optional<std::uint32_t> start(const sd::request& asked) noexcept;
  [[nodiscard]] bool running() const noexcept { return used_ != 0; }
  // The controller is done with the request's memory, or stopped: both mappings end.
  void end(const sd::request& asked) noexcept {
    barrier::dma_rmb();
    unmap(asked.buffer, direction_of(asked));
  }
  // The controller could not be stopped: the lease stays mapped, and here.
  void keep(sd::request& asked) noexcept {
    held_direction_ = direction_of(asked);
    ::new (static_cast<void*>(&slot_.held)) lease(std::move(asked.buffer));
    keeping_ = true;
    ++stats.kept;
  }

  adma2_stats stats;

private:
  static machine::dma_direction direction_of(const sd::request& asked) noexcept {
    return asked.data == sd::data_direction::read ? machine::dma_read_direction(asked.buffer)
                                                  : machine::dma_direction::to_device;
  }
  lease table_lease() const noexcept { return lease::borrow(table_.first(used_)); }
  void unmap(const lease& data, machine::dma_direction direction) noexcept {
    domain_->unmap(table_lease(), machine::dma_direction::to_device);
    domain_->unmap(data, direction);
    used_ = 0;
  }

  union slot {
    slot() noexcept {}
    ~slot() {}
    lease held;
  };

  Domain* domain_ = nullptr;
  std::span<std::byte> table_;
  std::size_t used_ = 0; // bytes of the table mapped; 0: no transfer
  slot slot_;            // holds a lease while keeping_
  bool capable_ = false, keeping_ = false;
  machine::dma_direction held_direction_{};
};

// The registers of a controller used with ADMA2 (see the top of this file). `domain`: how the
// controller sees memory. `table`: adma2_table_bytes() of the largest request (sd::card's:
// 64 KiB), aligned to adma2_alignment, in memory the domain reaches. Both outlive the host.
template <regs::bus B, machine::dma_domain Domain>
struct adma2 : B {
  using dma_engine = adma2_engine<Domain>; // what host looks for
  constexpr adma2() noexcept = default;
  constexpr adma2(B registers, Domain& memory, std::span<std::byte> descriptors) noexcept
      : B(registers), domain(&memory), table(descriptors) {}
  Domain* domain = nullptr;
  std::span<std::byte> table;
};

template <machine::dma_domain Domain>
std::optional<std::uint32_t> adma2_engine<Domain>::start(const sd::request& asked) noexcept {
  constexpr std::uint64_t reach = std::uint64_t{1} << 32; // a descriptor's address field
  const std::uint64_t bytes = sd::data_bytes(asked);
  const std::size_t need = adma2_table_bytes(static_cast<std::size_t>(bytes));
  const machine::dma_direction direction = direction_of(asked);
  ++stats.by_port; // until it is known better
  if (!capable_ || bytes % adma2_alignment != 0 || need > table_.size())
    return std::nullopt;
  if (direction != machine::dma_direction::to_device &&
      !machine::owns_dma_lines<Domain>(asked.buffer, asked.buffer.size(),
                                       static_cast<std::size_t>(bytes)))
    return std::nullopt;
  const auto data = domain_->map(asked.buffer, direction);
  if (!data)
    return std::nullopt;
  // A read goes after what the lease holds.
  std::uint64_t at =
      data->value + (direction == machine::dma_direction::to_device ? 0 : asked.buffer.size());
  if (at % adma2_alignment != 0 || at + bytes > reach) {
    domain_->unmap(asked.buffer, direction);
    return std::nullopt;
  }
  std::uint64_t left = bytes;
  for (std::byte* line = table_.data(); left != 0; line += adma2_descriptor_bytes) {
    const auto piece = static_cast<std::uint32_t>(left < adma2_piece ? left : adma2_piece);
    left -= piece;
    store_le16(line, static_cast<std::uint16_t>(adma2_valid | adma2_transfer |
                                                (left == 0 ? adma2_end : 0)));
    store_le16(line + 2, static_cast<std::uint16_t>(piece));
    store_le32(line + 4, static_cast<std::uint32_t>(at));
    at += piece;
  }
  used_ = need;
  const auto table = domain_->map(table_lease(), machine::dma_direction::to_device);
  if (!table || table->value % adma2_alignment != 0 || table->value + need > reach) {
    if (table)
      domain_->unmap(table_lease(), machine::dma_direction::to_device);
    domain_->unmap(asked.buffer, direction);
    used_ = 0;
    return std::nullopt;
  }
  barrier::dma_wmb(); // the data and the table before the command that starts the DMA
  --stats.by_port;
  ++stats.transfers;
  return static_cast<std::uint32_t>(table->value);
}

} // namespace vtr::sdhci

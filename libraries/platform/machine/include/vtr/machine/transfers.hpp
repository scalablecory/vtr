// The buffers that a driver has given to its device. A driver has one `transfers` as a member,
// and it, not the operation that waits, owns a buffer from the moment the device is told of it.
//
// A device goes on writing whatever the driver does: a wait that ran out, an exception and a
// cancelled coroutine all leave the scope, and a buffer that went back to its pool there would
// be somebody else's when the data arrives. So two things only end a transfer that has been
// given: the driver's word that the device is done (`received`, `finished`), and its word that
// the device touches no memory any more (`device_stopped`, after a reset). A transfer that is
// given up stays here, is counted by `held_back()`, and keeps one of the `N` places; when all
// are taken, the next is refused. The words are the driver's: no library can check them, and a
// false one gives away memory that the device still writes.
//
//   auto transfer = transfers_.device_writes(buffer);   // takes `buffer`, or says why not
//   if (!transfer) ...                                  // and it is still the caller's
//   transfer->give([&](vtr::dma_addr to) { registers.start(to); });
//   ... wait; on a time-out just return ...
//   return transfer->received(count);
//
// Order: a driver stops its device and says `device_stopped()` before `transfers` ends, as in
// its destructor. Buffers that are with the device at that point go back to nobody: their
// memory is lost rather than used twice, and a pool that counts its buffers notices. A
// transfer must not outlive its `transfers`. A buffer that was only borrowed has no owner to
// keep it from: its memory has to outlive the device's use. One context at a time.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>

namespace vtr::machine {

// The order of memory and registers, as the board has it. `before_device()` stands between the
// last write to memory and the register that starts the device, `after_device()` between the
// read that says that the device is done and the first read of its data. On most boards that
// is `vtr::barrier::dma_order`. There is no default: a missing barrier shows on no PC.
template <class O>
concept device_order = requires {
  { O::before_device() } noexcept;
  { O::after_device() } noexcept;
};

// A driver's transfers, at most `N` at a time (the comment above). `memory`, the device's
// view of it, must outlive this.
template <dma_domain Domain, device_order Order, std::size_t N>
class transfers {
  // `mapped` and `stopped` belong to a `transfer` that is alive, `abandoned` to none.
  enum class state : std::uint8_t {
    free,      // no buffer
    mapped,    // the device does not know of it yet
    given,     // with the device
    abandoned, // with the device, and nobody waits for it
    stopped,   // the device was stopped before it said that it was done
  };
  struct place {
    lease buffer;       // as it was handed in
    dma_addr address{}; // of the first byte that the device reads or writes
    dma_direction direction = dma_direction::to_device;
    state now = state::free;
  };

public:
  // One buffer on its way. It gives up when it ends: before `give` the buffer goes back to its
  // pool, and after `give` it stays with the device.
  class transfer {
  public:
    transfer(transfer&& other) noexcept
        : of_(std::exchange(other.of_, nullptr)), at_(std::exchange(other.at_, nullptr)) {}
    transfer& operator=(transfer&& other) noexcept {
      if (this != &other) {
        give_up();
        of_ = std::exchange(other.of_, nullptr);
        at_ = std::exchange(other.at_, nullptr);
      }
      return *this;
    }
    ~transfer() { give_up(); }

    // Tells the device: calls `start(address)`, which writes the device's registers. Memory is
    // in order before it. The device has the buffer from before the call, since `start` may
    // reach the device and then throw; what it throws comes out here. Once for a transfer.
    template <std::invocable<dma_addr> Start>
    void give(Start&& start) {
      VTR_ASSERT(at_ != nullptr && at_->now == state::mapped);
      at_->now = state::given;
      Order::before_device();
      std::forward<Start>(start)(at_->address);
    }

    // The device is done and has written `count` bytes: the buffer, with those behind what it
    // held. An empty lease if nobody can say what arrived, because the device was stopped
    // first or claims more than there was room for; the buffer is then back in its pool. The
    // transfer has ended.
    [[nodiscard]] lease received(std::size_t count) noexcept {
      lease buffer = finished();
      if (count > (buffer ? buffer.tailroom() : 0))
        return {};
      buffer.commit(static_cast<std::uint32_t>(count));
      return buffer;
    }

    // The device is done: the buffer as it was handed in, or an empty lease if the device was
    // stopped first. The transfer has ended. Only after `give`.
    lease finished() noexcept {
      VTR_ASSERT(at_ != nullptr && (at_->now == state::given || at_->now == state::stopped));
      place& mine = *at_;
      if (mine.now == state::stopped) {
        give_up();
        return {};
      }
      Order::after_device();
      of_->memory_->unmap(mine.buffer, mine.direction);
      at_ = nullptr;
      mine.now = state::free;
      return std::move(mine.buffer);
    }

  private:
    friend class transfers;
    transfer(transfers* of, place* at) noexcept : of_(of), at_(at) {}

    void give_up() noexcept {
      if (at_ == nullptr)
        return;
      place& mine = *std::exchange(at_, nullptr);
      if (mine.now == state::given) {
        mine.now = state::abandoned;
        return;
      }
      if (mine.now == state::mapped)
        of_->memory_->unmap(mine.buffer, mine.direction);
      mine.now = state::free;
      mine.buffer.reset();
    }

    transfers* of_;
    place* at_; // null once it has ended
  };

  explicit transfers(Domain& memory) noexcept : memory_(&memory) {}
  explicit transfers(Domain&&) = delete;
  transfers(const transfers&) = delete;
  transfers& operator=(const transfers&) = delete;
  ~transfers() {
    for (place& each : places_)
      if (each.now == state::given || each.now == state::abandoned)
        (void)each.buffer.detach();
  }

  // For a device that writes into the free room behind the bytes of `buffer`: takes it, or
  // leaves it with the caller and says why. `exhausted` when all `N` places are taken;
  // `shares_a_line` when a cache line of it also holds bytes of somebody else, which could
  // cost either of them a write; or what the domain says. An empty lease is `unaddressable`.
  // How much room there is, the caller has looked at: the device is only told the address.
  [[nodiscard]] std::expected<transfer, dma_error> device_writes(lease& buffer) noexcept {
    if (!owns_dma_lines<Domain>(buffer, 0, std::size_t{buffer.size()} + buffer.tailroom()))
      return std::unexpected(dma_error::shares_a_line);
    return take(buffer, dma_read_direction(buffer), buffer.size());
  }

  // For a device that reads the bytes of `buffer`; otherwise as `device_writes`. The buffer may
  // share cache lines, since the device changes nothing. The bytes are final from here on.
  [[nodiscard]] std::expected<transfer, dma_error> device_reads(lease& buffer) noexcept {
    return take(buffer, dma_direction::to_device, 0);
  }

  // The device touches no memory any more, until it is given some again: it was reset, or was
  // never started. What was given up goes back to its pool; a transfer that somebody still
  // waits for ends without data.
  void device_stopped() noexcept {
    for (place& each : places_) {
      if (each.now != state::given && each.now != state::abandoned)
        continue;
      memory_->unmap(each.buffer, each.direction);
      const bool waited_for = each.now == state::given;
      each.now = waited_for ? state::stopped : state::free;
      if (!waited_for)
        each.buffer.reset();
    }
  }

  // How many buffers the device has that nobody waits for any more.
  [[nodiscard]] std::size_t held_back() const noexcept {
    std::size_t count = 0;
    for (const place& each : places_)
      count += each.now == state::abandoned;
    return count;
  }

private:
  std::expected<transfer, dma_error> take(lease& buffer, dma_direction direction,
                                          std::uint32_t first) noexcept {
    if (!buffer)
      return std::unexpected(dma_error::unaddressable);
    for (place& each : places_) {
      if (each.now != state::free)
        continue;
      const auto address = memory_->map(buffer, direction);
      if (!address)
        return std::unexpected(address.error());
      each.buffer = std::move(buffer);
      each.address = *address + first;
      each.direction = direction;
      each.now = state::mapped;
      return transfer(this, &each);
    }
    return std::unexpected(dma_error::exhausted);
  }

  Domain* memory_;
  std::array<place, N> places_;
};

} // namespace vtr::machine

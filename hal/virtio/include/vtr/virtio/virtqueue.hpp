// Split virtqueue, driver side (VIRTIO 1.2 section 2.7). The rings live in caller-supplied
// DMA memory; the device sees them at the addresses the caller's address function gives.
// Fields are little-endian; this implementation stores native order and so is restricted
// to little-endian CPUs (x86-64, AArch64 as configured), checked at compile time.
//
// Ordering (decision 0095, vtr/barrier/dma.hpp): publish() reads nothing of what it hands
// back after a dma_rmb (the used entries and buffers read before), and stores the
// descriptors and ring before the avail index after a dma_wmb; used entries are read after
// a dma_rmb on the used index; the notification-suppression checks (a store, then a load)
// need dma_mb. On x86-64 all but dma_mb are compiler barriers.
//
// Notification suppression either way (VIRTIO 1.2 2.7.7, 2.7.10): with the flags (the
// device's NO_NOTIFY, our NO_INTERRUPT), or with VIRTIO_F_RING_EVENT_IDX, where each side
// names the ring index at which it next wants to hear from the other (`avail_event` in the
// used ring, `used_event` in the avail ring).
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/barrier/dma.hpp>

namespace vtr::virtio {

static_assert(std::endian::native == std::endian::little, "virtio rings are little-endian");

struct desc {
  std::uint64_t addr;
  std::uint32_t len;
  std::uint16_t flags;
  std::uint16_t next;
};
inline constexpr std::uint16_t desc_next = 1, desc_write = 2, desc_indirect = 4;
inline constexpr std::uint16_t avail_no_interrupt = 1, used_no_notify = 1;

struct used_elem {
  std::uint32_t id;
  std::uint32_t len;
};

class split_queue {
public:
  static constexpr std::size_t align(std::size_t v, std::size_t a) noexcept {
    return (v + a - 1) & ~(a - 1);
  }
  static constexpr std::size_t avail_offset(std::uint16_t n) noexcept { return align(16u * n, 64); }
  static constexpr std::size_t used_offset(std::uint16_t n) noexcept {
    return align(avail_offset(n) + 6 + 2u * n, 64);
  }
  static constexpr std::size_t bytes_needed(std::uint16_t n) noexcept {
    return align(used_offset(n) + 6 + 8u * n, 64);
  }

  // `mem` must be at least bytes_needed(n), 64-byte aligned; n a power of two.
  void init(std::span<std::byte> mem, std::uint16_t n) noexcept {
    std::memset(mem.data(), 0, bytes_needed(n));
    base_ = mem.data();
    size_ = n;
    descs_ = reinterpret_cast<desc*>(base_);
    avail_ = reinterpret_cast<std::uint16_t*>(base_ + avail_offset(n));
    used_ = reinterpret_cast<std::uint16_t*>(base_ + used_offset(n));
    avail_idx_ = 0;
    last_used_ = 0;
    kicked_idx_ = 0;
    event_idx_ = false;
    interrupts_ = true;
  }

  // Call after init and before use when VIRTIO_F_RING_EVENT_IDX was negotiated.
  void use_event_idx(bool on) noexcept { event_idx_ = on; }
  [[nodiscard]] bool event_idx() const noexcept { return event_idx_; }

  [[nodiscard]] std::uint16_t size() const noexcept { return size_; }
  [[nodiscard]] std::byte* base() const noexcept { return base_; }
  [[nodiscard]] const std::byte* desc_area() const noexcept { return base_; }
  [[nodiscard]] const std::byte* avail_area() const noexcept { return base_ + avail_offset(size_); }
  [[nodiscard]] const std::byte* used_area() const noexcept { return base_ + used_offset(size_); }
  desc& descriptor(std::uint16_t i) noexcept { return descs_[i]; }

  // Makes the chain starting at `head` available to the device.
  void publish(std::uint16_t head) noexcept {
    barrier::dma_rmb(); // what was read of returned entries and buffers, before reuse
    volatile std::uint16_t* ring = avail_ + 2;
    ring[avail_idx_ & (size_ - 1)] = head;
    barrier::dma_wmb(); // the chain and the ring entry before the index
    ++avail_idx_;
    *reinterpret_cast<volatile std::uint16_t*>(avail_ + 1) = avail_idx_;
  }
  // Whether to notify the device about what was published since the last call.
  [[nodiscard]] bool needs_notify() noexcept {
    barrier::dma_mb(); // the avail index stored before the device's flags are read
    const std::uint16_t old = kicked_idx_;
    kicked_idx_ = avail_idx_;
    if (event_idx_) {
      const std::uint16_t event =
          *reinterpret_cast<const volatile std::uint16_t*>(used_ + 2 + 4 * std::size_t{size_});
      return need_event(event, avail_idx_, old);
    }
    return !(*reinterpret_cast<const volatile std::uint16_t*>(used_) & used_no_notify);
  }
  // Asks for an interrupt when the device next adds used entries (on), or for none (off).
  // With event indexes "on" is re-armed at the current position, so it must be called again
  // after consuming entries; callers then re-check has_used() to close the race.
  void set_interrupts(bool on) noexcept {
    interrupts_ = on;
    if (event_idx_) {
      // Off: an event index half the ring space away, which a batch never reaches.
      write_used_event(on ? last_used_ : static_cast<std::uint16_t>(last_used_ + 0x8000));
      return;
    }
    *reinterpret_cast<volatile std::uint16_t*>(avail_) = on ? 0 : avail_no_interrupt;
  }
  // VIRTIO 1.2 2.7.10: true if `event` lies in (old, new].
  static constexpr bool need_event(std::uint16_t event, std::uint16_t new_idx,
                                   std::uint16_t old) noexcept {
    return static_cast<std::uint16_t>(new_idx - event - 1) <
           static_cast<std::uint16_t>(new_idx - old);
  }

  [[nodiscard]] bool has_used() const noexcept {
    const std::uint16_t idx = *reinterpret_cast<const volatile std::uint16_t*>(used_ + 1);
    barrier::dma_rmb(); // the index before the entries it covers
    return idx != last_used_;
  }
  // Used entries published and not yet popped. A device that moves its index more than a
  // queue ahead is not believed past that: at most size() (each still validated).
  [[nodiscard]] std::uint16_t used_count() const noexcept {
    const std::uint16_t idx = *reinterpret_cast<const volatile std::uint16_t*>(used_ + 1);
    barrier::dma_rmb(); // the index before the entries it covers
    const auto n = static_cast<std::uint16_t>(idx - last_used_);
    return n > size_ ? size_ : n;
  }
  used_elem pop_used() noexcept {
    const auto* ring = reinterpret_cast<const volatile std::uint32_t*>(used_ + 2);
    const std::uint16_t i = last_used_ & (size_ - 1);
    used_elem e{ring[2 * i], ring[2 * i + 1]};
    ++last_used_;
    if (event_idx_ && interrupts_)
      write_used_event(last_used_); // interrupt for the entry after this one
    return e;
  }
  [[nodiscard]] std::uint16_t in_flight() const noexcept {
    return static_cast<std::uint16_t>(avail_idx_ - last_used_);
  }

private:
  void write_used_event(std::uint16_t v) noexcept {
    *reinterpret_cast<volatile std::uint16_t*>(avail_ + 2 + size_) = v;
    barrier::dma_mb(); // stored before the caller reads the used index again
  }
  std::byte* base_ = nullptr;
  desc* descs_ = nullptr;
  std::uint16_t* avail_ = nullptr; // flags, idx, ring[n], used_event
  std::uint16_t* used_ = nullptr;  // flags, idx, {id, len}[n], avail_event
  std::uint16_t size_ = 0;
  std::uint16_t avail_idx_ = 0;
  std::uint16_t last_used_ = 0;
  std::uint16_t kicked_idx_ = 0; // avail index at the last notification decision
  bool event_idx_ = false;
  bool interrupts_ = true;
};

} // namespace vtr::virtio

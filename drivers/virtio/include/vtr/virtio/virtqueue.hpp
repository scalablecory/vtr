// Split virtqueue, driver side (VIRTIO 1.2 section 2.7). The rings live in caller-supplied
// DMA memory; the device sees them at the addresses the caller's address function gives.
// Fields are little-endian; this implementation stores native order and so is restricted
// to little-endian CPUs (x86-64, AArch64 as configured), checked at compile time.
//
// Ordering: descriptor and ring stores are published with a release fence before the avail
// index; used entries are read after an acquire fence on the used index; the
// notification-suppression check needs a full fence. With coherent DMA (decision 0018) these
// are compiler-only on x86-64 except the full fence.
#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace vtr::virtio {

static_assert(std::endian::native == std::endian::little, "virtio rings are little-endian");

struct desc {
  std::uint64_t addr;
  std::uint32_t len;
  std::uint16_t flags;
  std::uint16_t next;
};
inline constexpr std::uint16_t desc_next = 1, desc_write = 2;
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
  }

  [[nodiscard]] std::uint16_t size() const noexcept { return size_; }
  [[nodiscard]] std::byte* base() const noexcept { return base_; }
  [[nodiscard]] const std::byte* desc_area() const noexcept { return base_; }
  [[nodiscard]] const std::byte* avail_area() const noexcept { return base_ + avail_offset(size_); }
  [[nodiscard]] const std::byte* used_area() const noexcept { return base_ + used_offset(size_); }
  desc& descriptor(std::uint16_t i) noexcept { return descs_[i]; }

  // Makes the chain starting at `head` available to the device.
  void publish(std::uint16_t head) noexcept {
    volatile std::uint16_t* ring = avail_ + 2;
    ring[avail_idx_ & (size_ - 1)] = head;
    std::atomic_thread_fence(std::memory_order_release);
    ++avail_idx_;
    *reinterpret_cast<volatile std::uint16_t*>(avail_ + 1) = avail_idx_;
  }
  // Whether the device asked not to be notified (checked after publishing).
  [[nodiscard]] bool notify_suppressed() const noexcept {
    std::atomic_thread_fence(std::memory_order_seq_cst);
    return *reinterpret_cast<const volatile std::uint16_t*>(used_) & used_no_notify;
  }
  void set_interrupts(bool on) noexcept {
    *reinterpret_cast<volatile std::uint16_t*>(avail_) = on ? 0 : avail_no_interrupt;
  }

  [[nodiscard]] bool has_used() const noexcept {
    const std::uint16_t idx = *reinterpret_cast<const volatile std::uint16_t*>(used_ + 1);
    std::atomic_thread_fence(std::memory_order_acquire);
    return idx != last_used_;
  }
  used_elem pop_used() noexcept {
    const auto* ring = reinterpret_cast<const volatile std::uint32_t*>(used_ + 2);
    const std::uint16_t i = last_used_ & (size_ - 1);
    used_elem e{ring[2 * i], ring[2 * i + 1]};
    ++last_used_;
    return e;
  }
  [[nodiscard]] std::uint16_t in_flight() const noexcept {
    return static_cast<std::uint16_t>(avail_idx_ - last_used_);
  }

private:
  std::byte* base_ = nullptr;
  desc* descs_ = nullptr;
  std::uint16_t* avail_ = nullptr; // flags, idx, ring[n], used_event
  std::uint16_t* used_ = nullptr;  // flags, idx, {id, len}[n], avail_event
  std::uint16_t size_ = 0;
  std::uint16_t avail_idx_ = 0;
  std::uint16_t last_used_ = 0;
};

} // namespace vtr::virtio

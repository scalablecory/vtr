// Memory with a cache in front of it, for the tests of drivers on a PC: what a processor writes
// stays in its cache until `clean`, and what a device writes is not seen until `invalidate`. A
// forgotten one shows each time, where a real cache may have dropped the line by luck.
//
// It is a `dma_memory` for a linear_dma_domain. Its parts are static, as a board's memory is:
// one for each `Size` in a program, and `reset()` between tests. For one thread.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/address.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/transfers.hpp>

namespace vtr::machine::testing {

// `Size` bytes, a multiple of a cache line, from physical address `start` on.
template <std::size_t Size>
  requires(Size % dma_line_bytes == 0)
class cached_memory {
public:
  static constexpr bool coherent = false;
  static constexpr phys_addr start{0x8000'0000};

  // The memory as the processor sees it: a test's buffers lie here.
  [[nodiscard]] static std::span<std::byte> bytes() noexcept { return cache_; }

  // The memory as the device sees it, at `at`: a model of a device reads and writes this.
  // Counts one in `out_of_order()` if the processor has not called `order::before_device()`
  // since it last cleaned or invalidated a line.
  [[nodiscard]] static std::span<std::byte> seen_by_device(phys_addr at,
                                                           std::size_t size) noexcept {
    VTR_ASSERT(at >= start && at - start <= Size && size <= Size - (at - start));
    out_of_order_ += !told_;
    unread_ = true;
    return std::span(chips_).subspan(static_cast<std::size_t>(at - start), size);
  }

  // The two barriers (machine::device_order), which here only notice when they are missing.
  struct order {
    static void before_device() noexcept { told_ = true; }
    static void after_device() noexcept { unread_ = false; }
  };
  // How often a device used memory before a `before_device()`, or the processor took what a
  // device left before an `after_device()`.
  [[nodiscard]] static std::size_t out_of_order() noexcept { return out_of_order_; }

  // Everything as at the program's start: zeros, and no mistakes.
  static void reset() noexcept {
    cache_.fill({});
    chips_.fill({});
    told_ = false, unread_ = false;
    out_of_order_ = 0;
  }

  // machine::dma_memory.
  static phys_addr phys_of(const void* p) noexcept {
    // A pointer elsewhere gives an address that no window over this memory has.
    return start +
           (reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(cache_.data()));
  }
  static void clean(std::span<const std::byte> s) noexcept {
    told_ = false;
    copy_lines(s, cache_, chips_);
  }
  static void invalidate(std::span<const std::byte> s) noexcept {
    out_of_order_ += unread_;
    told_ = false, unread_ = false;
    copy_lines(s, chips_, cache_);
  }

private:
  using memory = std::array<std::byte, Size>;

  static void copy_lines(std::span<const std::byte> s, const memory& from, memory& to) noexcept {
    const auto first = static_cast<std::size_t>(phys_of(s.data()) - start);
    VTR_ASSERT(first <= Size && s.size() <= Size - first);
    for (std::size_t at = first / dma_line_bytes * dma_line_bytes; at < first + s.size();
         at += dma_line_bytes)
      std::copy_n(from.data() + at, dma_line_bytes, to.data() + at);
  }

  alignas(dma_line_bytes) static inline memory cache_{}; // what the processor sees
  static inline memory chips_{};                         // what the device sees
  static inline bool told_ = false;                      // a barrier since the last maintenance
  static inline bool unread_ = false; // the device was there, and no barrier since
  static inline std::size_t out_of_order_ = 0;
};
static_assert(dma_memory<cached_memory<4096>>);
static_assert(device_order<cached_memory<4096>::order>);

} // namespace vtr::machine::testing

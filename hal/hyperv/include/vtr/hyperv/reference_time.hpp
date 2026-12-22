// The partition's reference time: 100 ns units since the partition was created, the time base
// of the synthetic timers. Read from the reference TSC page without leaving the guest, or
// from a register when the page is not valid. From the TLFS, "Timers", "Partition
// Reference Time Enlightenment".
#pragma once

#include <cstdint>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/cpu.hpp>

namespace vtr::hyperv {

// The start of the reference TSC page, which the hypervisor writes (HV_REFERENCE_TSC_PAGE).
struct reference_tsc_page {
  std::uint32_t sequence; // changes with the other fields; 0 while they are not valid
  std::uint32_t reserved;
  std::uint64_t scale; // reference ticks per TSC tick, in units of 2^-64
  std::int64_t offset; // in reference ticks
};

// Reference ticks at the TSC value `tsc`. Wraps, as the specification's arithmetic does.
constexpr std::uint64_t reference_ticks(std::uint64_t tsc, std::uint64_t scale,
                                        std::int64_t offset) noexcept {
  __extension__ using wide = unsigned __int128;
  const wide product = static_cast<wide>(tsc) * scale;
  return static_cast<std::uint64_t>(product >> 64) + static_cast<std::uint64_t>(offset);
}

// The reference time now, from `shared`. `read_tsc()` gives the TSC and `read_counter()` the
// reference count register, which is used while the page says it is not valid, or if it
// changes on every one of a few tries (it changes when the guest moves to another host).
template <class ReadTsc, class ReadCounter>
std::uint64_t reference_ticks_now(const reference_tsc_page& shared, ReadTsc read_tsc,
                                  ReadCounter read_counter) noexcept {
  constexpr int tries = 16;
  for (int i = 0; i < tries; ++i) {
    const std::uint32_t before = __atomic_load_n(&shared.sequence, __ATOMIC_ACQUIRE);
    if (before == 0)
      break;
    const std::uint64_t tsc = read_tsc();
    const std::uint64_t scale = __atomic_load_n(&shared.scale, __ATOMIC_RELAXED);
    const std::int64_t offset = __atomic_load_n(&shared.offset, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&shared.sequence, __ATOMIC_RELAXED) == before)
      return reference_ticks(tsc, scale, offset);
  }
  return read_counter();
}

inline constexpr std::int64_t reference_tick_ns = 100;

// The reference time as a time::clock. One per partition: every core may read it, and every
// synthetic timer counts by it. Not movable: a clock_ref names it by address.
template <partition_access Access = msr_access>
class basic_reference_clock {
public:
  // `shared` is the page the hypervisor keeps its scale and offset in.
  // Throws: `invalid_argument` (`unsupported`) without the reference counter or the
  // reference TSC page.
  basic_reference_clock(const features& offered, page& shared, Access access = {})
      : access_(access) {
    offered.require(privilege::reference_counter, privilege::reference_tsc);
    // Not valid until the hypervisor has filled it in.
    shared_ = reinterpret_cast<const reference_tsc_page*>(&shared);
    __atomic_store_n(reinterpret_cast<std::uint32_t*>(&shared), 0u, __ATOMIC_RELEASE);
    access_.write(reg::reference_tsc, address_of(shared) | reserved_bits() | page_enable);
  }
  ~basic_reference_clock() { access_.write(reg::reference_tsc, reserved_bits()); }
  basic_reference_clock(const basic_reference_clock&) = delete;
  basic_reference_clock& operator=(const basic_reference_clock&) = delete;

  [[nodiscard]] std::uint64_t ticks() const noexcept {
    return reference_ticks_now(
        *shared_, [] { return x86_64::cpu::rdtsc(); },
        [this] { return access_.read(reg::reference_count); });
  }
  [[nodiscard]] time::instant now() const noexcept {
    return time::instant{static_cast<std::int64_t>(ticks() * std::uint64_t{reference_tick_ns})};
  }
  // Whether the page is valid now, so that now() stays inside the guest.
  [[nodiscard]] bool page_valid() const noexcept {
    return __atomic_load_n(&shared_->sequence, __ATOMIC_ACQUIRE) != 0;
  }

private:
  [[nodiscard]] std::uint64_t reserved_bits() const noexcept {
    return access_.read(reg::reference_tsc) & page_reserved_bits;
  }
  [[no_unique_address]] Access access_;
  const reference_tsc_page* shared_ = nullptr;
};
using reference_clock = basic_reference_clock<>;
static_assert(time::clock<reference_clock>);

} // namespace vtr::hyperv

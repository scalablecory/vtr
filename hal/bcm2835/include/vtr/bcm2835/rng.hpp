// The BCM2835 hardware random-number generator (`brcm,bcm2835-rng`, 0x7e104000), as an
// entropy source for SoCs whose cores lack FEAT_RNG (every Cortex-A53 and A72 Pi).
//
// Registers (no public datasheet chapter: the layout is the one the device tree binding
// names and QEMU models): control (bit 0 enables the generator), status (bits 31:24 the
// words ready in the FIFO, bits 19:0 a warm-up count of discarded samples written by the
// driver), data (pops one 32-bit word), interrupt mask (bit 0 masks it).
//
// `rng_hw` is the instruction-pair shape random::hardware_source takes (decision 0021):
// the FIFO is the seed source, read two words at a time with a bounded wait, and the
// health checks (repetition, all zeros or ones) are hardware_source's.
#pragma once

#include <cstdint>
#include <vtr/random/hardware.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace rng_regs {
struct ctrl : regs::reg<0x00, std::uint32_t, regs::access::rw> {};
using rbgen = regs::field<ctrl, 0, 1>;
struct status : regs::reg<0x04, std::uint32_t, regs::access::rw> {};
using words_ready = regs::field<status, 24, 8>;
using warmup = regs::field<status, 0, 20>;
struct data : regs::reg<0x08, std::uint32_t, regs::access::ro> {};
struct int_mask : regs::reg<0x10, std::uint32_t, regs::access::rw> {};
} // namespace rng_regs

// The samples the generator discards after it is enabled (the binding's driver uses the
// same count).
inline constexpr std::uint32_t rng_warmup = 0x40000;
// A word waits at most this many status polls (the generator fills its FIFO in
// microseconds; one that never does is broken).
inline constexpr unsigned rng_max_polls = 100000;

template <regs::bus B>
class rng {
public:
  explicit rng(B bus) noexcept : r_(bus) {}
  // Interrupt masked, warm-up count set, generator on (a second init leaves it running).
  void init() noexcept {
    r_.template set<rng_regs::warmup>(rng_warmup);
    r_.template write<rng_regs::int_mask>(1);
    r_.template set<rng_regs::rbgen>(1);
  }
  // One 32-bit word; false if none became ready within rng_max_polls.
  bool read(std::uint32_t& v) noexcept {
    for (unsigned i = 0; r_.template get<rng_regs::words_ready>() == 0; ++i)
      if (i == rng_max_polls) {
        ++timeouts_;
        return false;
      }
    v = r_.template read<rng_regs::data>().raw();
    return true;
  }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }

private:
  regs::block<B> r_;
  std::uint64_t timeouts_ = 0;
};

// For random::hardware_source: a 64-bit seed is two words; no DRBG instruction.
template <regs::bus B>
struct rng_hw {
  rng<B>* dev = nullptr;
  [[nodiscard]] bool has_seed() const noexcept { return dev != nullptr; }
  static bool has_rand() noexcept { return false; }
  bool seed(std::uint64_t& v) noexcept {
    std::uint32_t lo = 0, hi = 0;
    if (!dev->read(lo) || !dev->read(hi))
      return false;
    v = (std::uint64_t{hi} << 32) | lo;
    return true;
  }
  static bool rand(std::uint64_t&) noexcept { return false; }
  static void pause() noexcept {}
};

} // namespace vtr::bcm2835

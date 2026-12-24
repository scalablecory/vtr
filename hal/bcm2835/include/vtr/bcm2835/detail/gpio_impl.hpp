// The bodies of gpio.hpp's interrupt path: arming, poll and the level waits. Contracts are in
// gpio.hpp.
#pragma once

#include <vtr/bcm2835/gpio.hpp>

namespace vtr::bcm2835 {

template <regs::bus B, bool Edges, bool Levels>
gpio::result<void> gpio_bank<B, Edges, Levels>::arm(std::uint32_t n, gpio::edge e) noexcept
  requires Edges
{
  const std::uint32_t w = n / 32, bit = 1u << (n % 32), off = w * 4;
  if constexpr (Levels)
    if (e != gpio::edge::none && (watched(w) & bit) != 0)
      return std::unexpected(gpio::error::unsupported); // GPEDS would not say which it was
  const bool r = (e & gpio::edge::rising) != gpio::edge::none;
  const bool f = (e & gpio::edge::falling) != gpio::edge::none;
  e_.rising[w] &= ~bit;
  e_.falling[w] &= ~bit;
  write_enables(w);
  if (e != gpio::edge::none)
    silence(w, bit); // a detector firmware left on would report edges of its own
  bus_.template write<std::uint32_t>(gpio_regs::event + off, bit);
  if (e == gpio::edge::none) {
    e_.latches[n].disarm();
    return {};
  }
  const std::uint32_t level = bus_.template read<std::uint32_t>(gpio_regs::level + off);
  e_.last_level[w] = (e_.last_level[w] & ~bit) | (level & bit);
  e_.rising[w] |= r ? bit : 0;
  e_.falling[w] |= f ? bit : 0;
  write_enables(w);
  e_.latches[n].arm(e);
  return {};
}

// Every detector of the pins `bits` of word w off, whoever turned it on. Written before their
// status is cleared: GPHEN and GPLEN set it again while the level holds (6.1).
template <regs::bus B, bool Edges, bool Levels>
void gpio_bank<B, Edges, Levels>::silence(std::uint32_t w, std::uint32_t bits) noexcept
  requires Edges
{
  using namespace gpio_regs;
  for (const std::uint32_t enable : {rising, falling, high, low, async_rising, async_falling}) {
    const std::uint32_t on = bus_.template read<std::uint32_t>(enable + w * 4);
    if ((on & bits) != 0)
      bus_.template write<std::uint32_t>(enable + w * 4, on & ~bits);
  }
}

// The levels the pins of `both` had when their status, just read, was cleared: an edge after
// the clear sets the status again and belongs to the next poll. A pin whose level moved
// between the read before the clear (`before`) and one after it tells by its status which
// side the edge was on. Writes the clear.
template <regs::bus B, bool Edges, bool Levels>
std::uint32_t gpio_bank<B, Edges, Levels>::clear_status(std::uint32_t off, std::uint32_t status,
                                                        std::uint32_t both) noexcept
  requires Edges
{
  if (both == 0) {
    bus_.template write<std::uint32_t>(gpio_regs::event + off, status);
    return 0;
  }
  const std::uint32_t before = bus_.template read<std::uint32_t>(gpio_regs::level + off);
  bus_.template write<std::uint32_t>(gpio_regs::event + off, status);
  const std::uint32_t after = bus_.template read<std::uint32_t>(gpio_regs::level + off);
  const std::uint32_t moved = (before ^ after) & both;
  if (moved == 0)
    return after;
  const std::uint32_t late = bus_.template read<std::uint32_t>(gpio_regs::event + off) & moved;
  return (after & ~late) | (before & late);
}

template <regs::bus B, bool Edges, bool Levels>
bool gpio_bank<B, Edges, Levels>::poll() noexcept
  requires Edges
{
  for (std::uint32_t w = 0; w < 2; ++w) {
    const std::uint32_t off = w * 4;
    const std::uint32_t status = bus_.template read<std::uint32_t>(gpio_regs::event + off);
    if (status == 0)
      continue;
    const std::uint32_t armed = e_.rising[w] | e_.falling[w];
    const std::uint32_t both = status & e_.rising[w] & e_.falling[w];
    std::uint32_t owned = armed;
    if constexpr (Levels)
      owned |= watched(w);
    if (const std::uint32_t others = status & ~owned; others != 0) {
      silence(w, others);
      for (std::uint32_t m = others; m != 0; m &= m - 1)
        ++e_.stray;
    }
    const std::uint32_t level = clear_status(off, status, both);
    if constexpr (Levels)
      if ((status & watched(w)) != 0)
        settle_levels(w, status & watched(w));
    for (std::uint32_t m = status & armed; m != 0; m &= m - 1) {
      const std::uint32_t bit = m & (~m + 1);
      const std::uint32_t n = w * 32 + static_cast<std::uint32_t>(__builtin_ctz(bit));
      e_.latches[n].deliver(kind(w, bit, level));
    }
    e_.last_level[w] = (e_.last_level[w] & ~both) | (level & both);
  }
  bool any = false;
  for (auto& l : e_.latches)
    any = l.service() || any;
  if constexpr (Levels)
    any = e_.levels.waits.service() || any;
  return any;
}

// --- level waits -----------------------------------------------------------------------------

template <regs::bus B, bool Edges, bool Levels>
gpio::result<bool> gpio_bank<B, Edges, Levels>::level_now(std::uint32_t n) noexcept
  requires Levels
{
  const std::uint32_t w = n / 32, bit = 1u << (n % 32);
  if (((e_.rising[w] | e_.falling[w]) & bit) != 0)
    return std::unexpected(gpio::error::unsupported); // GPEDS would not say which it was
  return (bus_.template read<std::uint32_t>(gpio_regs::level + w * 4) & bit) != 0;
}

template <regs::bus B, bool Edges, bool Levels>
void gpio_bank<B, Edges, Levels>::begin_level_wait(std::uint32_t n, bool level) noexcept
  requires Levels
{
  const std::uint32_t w = n / 32;
  (level ? e_.levels.high : e_.levels.low)[w] |= 1u << (n % 32);
  write_level_enables(w);
}

// Off before the clear: while the level holds, an enabled detector sets the status again.
template <regs::bus B, bool Edges, bool Levels>
void gpio_bank<B, Edges, Levels>::stop_levels(std::uint32_t w, std::uint32_t bits) noexcept
  requires Levels
{
  if ((watched(w) & bits) == 0)
    return; // poll or give_back stopped them already
  e_.levels.high[w] &= ~bits;
  e_.levels.low[w] &= ~bits;
  write_level_enables(w);
  bus_.template write<std::uint32_t>(gpio_regs::event + w * 4, bits);
}

// Settles the waits of `bits` (watched pins whose status was set) whose pin is at its level;
// a pin that is not was at it for less than the time to this poll, and is still watched.
template <regs::bus B, bool Edges, bool Levels>
void gpio_bank<B, Edges, Levels>::settle_levels(std::uint32_t w, std::uint32_t bits) noexcept
  requires Levels
{
  const std::uint32_t level = bus_.template read<std::uint32_t>(gpio_regs::level + w * 4);
  const std::uint32_t there = bits & ((e_.levels.high[w] & level) | (e_.levels.low[w] & ~level));
  stop_levels(w, there);
  for (std::uint32_t m = there; m != 0; m &= m - 1)
    e_.levels.waits.find(w * 32 + static_cast<std::uint32_t>(__builtin_ctz(m)))->settle({});
}

} // namespace vtr::bcm2835

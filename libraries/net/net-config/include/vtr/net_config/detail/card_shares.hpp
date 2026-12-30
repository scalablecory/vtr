// Whose the frames in a network card are, when core 0 puts its own and those of the other cores
// there (core_card.hpp), and how many of the card's places each side may have.
//
// The places are divided by their number: core 0 has the part of one core and the others together
// the rest. What the others do not use while nobody of core 0 comes stays free, so that a frame of
// core 0 finds a place whenever it comes; core 0 may have all places while none of the others
// waits. No clock is in it, and nobody has to come back for the other side to go on.
//
// A card says only how many frames it has. It sends them in the order in which it got them, so
// whose left follows from the order. A card that is done with two in another order makes the count
// wrong by one until both have left: the number of all is the card's own, and never drifts.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>

namespace vtr::net::detail {

// A card that says how many frames it has not sent yet, and how many it always has places for (it
// may take more; 0 while it does not run). core_card needs it.
template <class C>
concept counting_card = requires(C& card) {
  { card.tx_places() } noexcept -> std::convertible_to<std::size_t>;
  { card.tx_in_flight() } noexcept -> std::convertible_to<std::size_t>;
};

class card_shares {
public:
  // What the count has room for; core_card gives a card no more. The largest ring of the drivers
  // here is a quarter of it, and Hyper-V's has some 2,400 places.
  static constexpr std::size_t most = 4096;

  // The others' part of `places` with so many cores: at least one, and all but one core's.
  [[nodiscard]] static constexpr std::size_t of_others(std::size_t places,
                                                       std::size_t cores) noexcept {
    const std::size_t one = std::max<std::size_t>(places / cores, 1);
    return places > one ? places - one : 1;
  }

  // The card took one.
  void took(bool of_other) noexcept {
    const std::size_t at = (first_ + count_) % most;
    const std::uint64_t bit = std::uint64_t{1} << (at % 64);
    owners_[at / 64] = of_other ? owners_[at / 64] | bit : owners_[at / 64] & ~bit;
    ++count_;
    others_ += of_other;
  }
  // The card has so many now: the oldest have left.
  void has(std::size_t in_flight) noexcept {
    for (; count_ > in_flight; --count_) {
      others_ -= static_cast<std::size_t>(owners_[first_ / 64] >> (first_ % 64) & 1);
      first_ = (first_ + 1) % most;
    }
  }
  [[nodiscard]] bool full() const noexcept { return count_ == most; }
  [[nodiscard]] std::size_t others() const noexcept { return others_; }
  [[nodiscard]] std::size_t own() const noexcept { return count_ - others_; }

private:
  std::array<std::uint64_t, most / 64> owners_{}; // a bit for each frame, 1 for the others'
  std::size_t first_ = 0, count_ = 0, others_ = 0;
};

} // namespace vtr::net::detail

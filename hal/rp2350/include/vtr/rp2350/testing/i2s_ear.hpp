// What an I2S amplifier hears on three wires: for tests of i2s.hpp and for a board's twin. It is
// told each change of a wire with its time and gives back the frames, taking a bit with each
// rising edge of the bit clock, as the I2S format says (Philips, 1986). Not for images.
//
// It also looks at what an amplifier cannot show: `faults()` counts a data or word clock that
// moves while the bit clock is high, a slot of another length than the first ones, and one clock
// that runs without the other.
//
// It knows of no volume, and of nothing that an amplifier does by itself.
#pragma once

#include <cstdint>
#include <vector>

namespace vtr::rp2350::testing {

// One listener. `slot_bits` are the bit clocks of one sample.
class i2s_ear {
public:
  // A frame as it stood on the wires: each side's slot, its first bit uppermost, and when its
  // last bit was there.
  struct frame {
    std::uint64_t at = 0;
    std::uint32_t left = 0, right = 0;
    [[nodiscard]] bool silent() const noexcept { return left == 0 && right == 0; }
    // The upper `bits` of a side, as a number.
    [[nodiscard]] static std::int32_t sample(std::uint32_t side, unsigned bits) noexcept {
      return static_cast<std::int32_t>(side) >> (32 - bits);
    }
  };
  // The three wires: SD, SCK and WS of the I2S specification.
  enum class wire : std::uint8_t { data, bit_clock, word_clock };

  explicit i2s_ear(unsigned slot_bits) noexcept : slot_bits_(slot_bits) {}

  // `on` changes to `level` at `cycle`. Changes come in the order of their times.
  void change(std::uint64_t cycle, wire on, bool level) {
    switch (on) {
    case wire::data:
      data_ = level;
      data_moved_ = cycle;
      break;
    case wire::word_clock:
      word_ = level;
      word_moved_ = cycle;
      ++word_edges;
      break;
    case wire::bit_clock:
      if (level)
        rise(cycle);
      else
        fall(cycle);
    }
  }
  // Time went on to `cycle`. A bit clock that has stood still for the time of four bits has
  // stopped, and what comes after it begins anew. How long an amplifier waits before it mutes
  // itself its data sheet does not say (MAX98357A).
  void look(std::uint64_t cycle) noexcept {
    if (rose_ == 0 || period_ == 0 || cycle - rose_ < 4 * period_)
      return;
    ++stops;
    low_at_stop = low_at_stop && !data_ && !word_ && !high_;
    rose_ = 0;
    known_ = in_step_ = false;
  }

  std::vector<frame> frames;
  unsigned stops = 0;      // how often the bit clock stopped
  bool low_at_stop = true; // and whether all three wires were low each time
  std::uint64_t word_edges = 0;
  std::uint64_t shortest = ~std::uint64_t{0}, longest = 0; // between two rising edges
  unsigned moved_high = 0;                                 // data or word clock, bit clock high
  unsigned odd_slots = 0;                                  // slots of another length

  [[nodiscard]] unsigned faults() const noexcept { return moved_high + odd_slots; }

private:
  void rise(std::uint64_t cycle) {
    high_ = true;
    if (rose_ != 0) {
      period_ = cycle - rose_;
      shortest = period_ < shortest ? period_ : shortest;
      longest = period_ > longest ? period_ : longest;
    }
    rose_ = cycle;
    if (data_moved_ == cycle || word_moved_ == cycle)
      ++moved_high; // at the edge itself: nobody knows which level was taken
    bits_ = bits_ << 1 | (data_ ? 1u : 0u);
    ++count_;
    if (known_ && word_ != side_)
      slot_ends(cycle);
    known_ = true;
    side_ = word_;
  }
  void fall(std::uint64_t cycle) noexcept {
    high_ = false;
    if ((data_moved_ > rose_ && data_moved_ < cycle) ||
        (word_moved_ > rose_ && word_moved_ < cycle))
      ++moved_high;
  }
  // The word clock told one bit before it that the next sample is the other side's.
  void slot_ends(std::uint64_t cycle) {
    const std::uint32_t slot = slot_bits_ == 32 ? bits_ : bits_ << (32 - slot_bits_);
    if (in_step_) {
      if (count_ != slot_bits_)
        ++odd_slots;
      if (!side_)
        left_ = slot;
      else if (has_left_)
        frames.push_back({cycle, left_, slot});
      has_left_ = !side_;
    }
    in_step_ = true; // the first one had begun before it was heard
    bits_ = 0;
    count_ = 0;
  }

  unsigned slot_bits_;
  bool data_ = false, word_ = false, high_ = false;
  std::uint64_t data_moved_ = 0, word_moved_ = 0;
  std::uint64_t rose_ = 0, period_ = 0; // the last rising edge of the bit clock; 0: none
  bool side_ = false, known_ = false;   // the word clock at the last bit
  bool in_step_ = false, has_left_ = false;
  std::uint32_t bits_ = 0, left_ = 0;
  unsigned count_ = 0;
};

} // namespace vtr::rp2350::testing

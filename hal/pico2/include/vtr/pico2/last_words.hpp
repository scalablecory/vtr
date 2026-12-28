// What a program says after its end (a panic, a fault), kept over the restart that the watchdog
// makes, so that the program that begins then can say it to a computer that was not listening. For
// those who write a part that takes text, or a start-up.
//
// It lies in memory that no start-up clears, so it holds anything after power-on: `kept()` asks a
// mark and a sum over all of it. A new end writes over the words of an earlier one.
//
// The RP2350's datasheet does not say that its memory keeps its content over the watchdog's reset,
// nor that it loses it. If it is lost, or the boot ROM writes there, the sum is wrong and nothing
// is said.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::pico2 {

// The words. An object of static storage without a first value: its members have none.
struct last_words {
  static constexpr std::size_t room = 500;

  // Whether words of an end are here that nobody has heard.
  [[nodiscard]] bool kept() const noexcept {
    return mark == marked && size <= room && size != 0 && sum == sum_now();
  }
  [[nodiscard]] std::string_view view() const noexcept { return {text, size}; }
  // An end begins: with a line for whoever reads it after the restart.
  void begin() noexcept {
    size = 0;
    mark = marked;
    add("[said before the board started anew:]\n");
  }
  // A line end becomes the two characters that a terminal wants. What has no room is left out: the
  // first words say why.
  void add(std::string_view more) noexcept {
    for (const char c : more) {
      if (size + 2 > room)
        break;
      if (c == '\n')
        text[size++] = '\r';
      text[size++] = c;
    }
    sum = sum_now();
  }
  void forget() noexcept { mark = 0; }

  static constexpr std::uint32_t marked = 0x6c617374;
  std::uint32_t mark, sum;
  std::uint32_t size;
  char text[room];

private:
  // FNV-1a, over the size too.
  [[nodiscard]] std::uint32_t sum_now() const noexcept {
    std::uint32_t all = 2'166'136'261u ^ size;
    for (std::size_t n = 0; n < size; ++n)
      all = (all * 16'777'619u) ^ static_cast<unsigned char>(text[n]);
    return all;
  }
};

// What a part goes on with when the program has ended. A start-up calls both; neither comes from
// an interrupt handler.
struct after_end {
  void (*over)() noexcept;  // the program has ended: what is said from now on are its last words
  void (*serve)() noexcept; // again and again, for ever
};

} // namespace vtr::pico2

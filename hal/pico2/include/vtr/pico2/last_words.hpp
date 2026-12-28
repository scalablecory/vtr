// What a program says after its end (a panic, a fault), kept over the restart that the watchdog
// makes, so that the program that begins then can say it to a computer that was not listening. For
// those who write a part that takes text, or a start-up.
//
// It lies in memory that no start-up clears, so it holds anything after power-on: `kept()` asks a
// mark and a sum over all of it.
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
  // The line before them, for whoever reads them after the restart; the second when another build
  // of a program says them. They have one length, so that one can take the other's place.
  static constexpr std::string_view of_this = "[said before the board started anew:]\r\n",
                                    of_another = "[said by a program here before this:]\r\n";
  static_assert(of_this.size() == of_another.size());
  // What ends a text that was too long, and how long one may be without it.
  static constexpr std::string_view cut = "[...]\r\n";
  static constexpr std::size_t uncut = room - cut.size();

  // Whether words of an end are here that no later program has told.
  [[nodiscard]] bool kept() const noexcept {
    return mark == marked && size >= of_this.size() && size <= room && sum == sum_now();
  }
  [[nodiscard]] std::string_view view() const noexcept { return {text, size}; }

  // A program ends, `build` of all programs: a number that another build does not have.
  void begin(std::uint32_t build) noexcept {
    size = 0;
    who = build;
    sum = basis ^ who;
    mark = marked;
    for (const char c : of_this)
      put(c);
  }
  // A line end becomes the two characters that a terminal wants. The first words are kept, for
  // they say why. The sum goes on from the last one, so the record is not whole for some
  // microseconds alone: the watchdog may end this anywhere.
  void add(std::string_view more) noexcept {
    for (const char c : more) {
      if (size > uncut) // it was cut before
        return;
      if (size + (c == '\n' ? 2 : 1) > uncut) {
        for (const char last : cut)
          put(last);
        return;
      }
      if (c == '\n')
        put('\r');
      put(c);
    }
  }
  // `build` is about to tell them, which kept() allows.
  void told_by(std::uint32_t build) noexcept {
    const std::string_view line = build == who ? of_this : of_another;
    for (std::size_t n = 0; n < line.size(); ++n)
      text[n] = line[n];
    sum = sum_now();
  }
  void forget() noexcept { mark = 0; }

  static constexpr std::uint32_t marked = 0x6c617374, basis = 2'166'136'261u;
  std::uint32_t mark, sum;
  std::uint32_t who; // the build of the program that said them
  std::uint32_t size;
  char text[room];

private:
  // FNV-1a over the text, which begins with `who`.
  [[nodiscard]] static constexpr std::uint32_t with(std::uint32_t all, char c) noexcept {
    return (all ^ static_cast<unsigned char>(c)) * 16'777'619u;
  }
  [[nodiscard]] std::uint32_t sum_now() const noexcept {
    std::uint32_t all = basis ^ who;
    for (std::size_t n = 0; n < size; ++n)
      all = with(all, text[n]);
    return all;
  }
  void put(char c) noexcept {
    text[size] = c;
    sum = with(sum, c);
    ++size;
  }
};

// What a part goes on with when the program has ended. A start-up calls both; neither comes from
// an interrupt handler, but for a fault's report.
struct after_end {
  void (*over)() noexcept;  // the program has ended: what is said from now on are its last words
  void (*serve)() noexcept; // again and again, for ever
};

} // namespace vtr::pico2

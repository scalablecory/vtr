// The guide's programs for a Raspberry Pi Pico 2 on the simulated one: the tone, and the timer for
// tea with its bell, as an amplifier at the pins hears them.
#include "../examples/i2s_tea_pico2.hpp"
#include "../examples/i2s_tone.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace pico = vtr::pico2;
using pico::testing::sim_pico;
using ext = vtr::rp2350::testing::gpio_model::ext;
using namespace vtr::time;

namespace {

vtr::task<void> pause(auto& time, duration length) { co_await time.sleep_for(length); }
vtr::task<void> stop_after(auto& time, auto& sound, duration length) {
  co_await time.sleep_for(length);
  sound.stop();
}
vtr::task<vtr::i2s::error> tone_for(auto& time, auto& sound, std::span<std::byte> memory, int& gaps,
                                    duration length) {
  co_return std::get<0>(
      co_await vtr::when_all(play_a440(sound, memory, gaps), stop_after(time, sound, length)));
}

// The left side of what was heard, as numbers of 16 bits.
std::vector<int> samples_of(const sim_pico& board) {
  std::vector<int> out;
  for (const auto& frame : board.sound.heard())
    out.push_back(frame.sample(frame.left, 16));
  return out;
}
// How far the loudest sample of [from, to) is below full scale, in dB.
double below_full(const std::vector<int>& heard, std::size_t from, std::size_t to) {
  int peak = 1;
  for (std::size_t n = from; n < std::min(to, heard.size()); ++n)
    peak = std::max(peak, std::abs(heard[n]));
  return 20 * std::log10(32768.0 / peak);
}

} // namespace

TEST_CASE("i2s on a Pico 2: the guide's tone plays as it is, 440 Hz and 42 dB below full scale") {
  static std::byte memory[sound_bytes];
  sim_pico board;
  board.sound.connect(20, 18);
  pico::basic_computer computer(board.chip(), pico::i2s_out<20, 18>);
  auto [sound] = computer.start();
  int gaps = 0;
  const auto end = computer.run(tone_for(computer.time(), sound, memory, gaps, milliseconds(501)));
  CHECK(end == vtr::i2s::error::stopped);
  CHECK_EQ(gaps, 0);
  CHECK_EQ(sound.gaps(), 0u);
  const std::vector<int> heard = samples_of(board);
  REQUIRE(heard.size() > 24'000);
  // It is what the function makes, sample by sample.
  tone made(440, 48'000);
  bool same = true;
  int periods = 0;
  for (std::size_t n = 0; n < 24'000; ++n) {
    same = same && heard[n] == made.next() >> 16;
    periods += n > 0 && heard[n - 1] < 0 && heard[n] >= 0 ? 1 : 0;
  }
  CHECK(same);
  CHECK_EQ(periods, 220);
  const double level = below_full(heard, 0, heard.size());
  CHECK(level > 41.9 && level < 42.3);
  CHECK_EQ(board.faults(), 0u);
}

namespace {
// The timer at work, with a short time to steep. It has no end, so a test runs in a child.
struct kitchen {
  static constexpr duration steep = seconds(3);
  sim_pico board;
  decltype(pico::basic_computer(board.chip(), tea::wires)) computer{board.chip(), tea::wires};

  kitchen() { board.sound.connect(20, 18); }
  // Somebody presses the button for 80 ms, and it bounces.
  void press_at(duration when) {
    const auto pin = [this](ext level) { return [this, level] { board.pins.drive(4, level); }; };
    board.at(when, pin(ext::low));
    board.at(when + milliseconds(1), pin(ext::none));
    board.at(when + milliseconds(2), pin(ext::low));
    board.at(when + milliseconds(80), pin(ext::none));
  }
  bool lamp() const { return board.pins.level[pico::led_pin]; }
  [[nodiscard]] bool run() {
    auto [sound, button, light] = computer.start();
    computer.run(tea::timer(computer.time(), button, light, sound, tea::memory, steep));
    return false;
  }
};
void must(bool good, int line) {
  if (!good) {
    std::fprintf(stderr, "  line %d\n", line);
    std::_Exit(1);
  }
}
#define MUST(...) must((__VA_ARGS__), __LINE__)
} // namespace

TEST_CASE("i2s tea: the lamp is lit while it steeps, then a bell rings, softly at first") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static kitchen at;
        at.press_at(seconds(1));
        at.board.at(milliseconds(990), [] { MUST(!at.lamp()); });
        at.board.at(milliseconds(3'900), [] {
          MUST(at.lamp());
          MUST(at.board.sound.heard().empty()); // no clock runs before there is something to hear
          MUST(!at.board.sound.pio.active());
        });
        // The third stroke has just been when the button is pressed.
        at.press_at(milliseconds(6'300));
        at.board.at(milliseconds(6'600), [] {
          MUST(!at.lamp());
          MUST(!at.board.sound.pio.active()); // and none after it
          MUST(at.board.sound.ear().stops == 1);
          const std::vector<int> heard = samples_of(at.board);
          MUST(heard.size() > 2 * 48'000 + 12'000);
          const double first = below_full(heard, 0, 48'000),
                       second = below_full(heard, 48'000, 96'000);
          MUST(first > 42 && first < 45);
          MUST(second < first - 1.5 && second > first - 2.5);
          // It dies away before the next stroke, and fades to nothing at the press.
          MUST(below_full(heard, 40'000, 48'000) > first + 15);
          MUST(below_full(heard, heard.size() - 5'000, heard.size() - 3'000) < 55);
          for (std::size_t n = heard.size() - 5; n < heard.size(); ++n)
            MUST(std::abs(heard[n]) <= 1);
          // No click: from one sample to the next never more than its highest tone makes, and a
          // stroke does not begin with a jump.
          int jump = std::abs(heard[0]);
          for (std::size_t n = 1; n < heard.size(); ++n)
            jump = std::max(jump, std::abs(heard[n] - heard[n - 1]));
          MUST(jump < 90);
          MUST(at.board.faults() == 0);
          std::_Exit(0);
        });
        return at.run();
      },
      60));
}

TEST_CASE("i2s tea: a second press while it steeps puts it off, and a third begins anew") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static kitchen at;
        at.press_at(seconds(1));
        at.press_at(seconds(2));
        at.board.at(milliseconds(1'500), [] { MUST(at.lamp()); });
        at.board.at(milliseconds(2'100), [] { MUST(!at.lamp()); });
        at.board.at(milliseconds(5'500), [] { MUST(at.board.sound.heard().empty()); });
        at.press_at(seconds(6));
        at.board.at(milliseconds(8'900), [] {
          MUST(at.lamp());
          MUST(at.board.sound.heard().empty());
        });
        at.board.at(milliseconds(9'200), [] {
          MUST(at.board.sound.heard().size() > 5'000);
          MUST(at.board.faults() == 0);
          std::_Exit(0);
        });
        return at.run();
      },
      60));
}

TEST_CASE("i2s tea: a bell whose sound fails rings again, and the lamp blinks meanwhile") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static kitchen at;
        static std::size_t before = 0;
        const auto lamp_is = [](int ms, bool lit) {
          at.board.at(milliseconds(ms), [lit] { MUST(at.lamp() == lit); });
        };
        at.press_at(seconds(1)); // so the bell begins at 4.02 s
        for (int ms = 4'300; ms < 7'000; ms += 1'000) {
          lamp_is(ms, true);
          lamp_is(ms + 500, false);
        }
        at.board.at(milliseconds(5'500), [] { at.board.sound.dma.fail_next(0, true); });
        at.board.at(milliseconds(5'900), [] {
          MUST(!at.board.sound.pio.active());
          before = at.board.sound.heard().size();
        });
        at.board.at(milliseconds(7'000), [] {
          MUST(at.board.sound.pio.active());
          const std::vector<int> heard = samples_of(at.board);
          MUST(heard.size() > before + 40'000);
          MUST(below_full(heard, before, heard.size()) < 43);
        });
        // Now it fails each time, and a press ends it all the same.
        for (int ms = 7'050; ms < 9'000; ms += 50)
          at.board.at(milliseconds(ms), [] { at.board.sound.dma.fail_next(0, true); });
        at.press_at(milliseconds(7'720));
        for (int ms = 8'400; ms < 9'000; ms += 100)
          lamp_is(ms, false);
        at.board.at(seconds(9), [] {
          MUST(!at.board.sound.pio.active());
          std::_Exit(0);
        });
        return at.run();
      },
      60));
}

TEST_CASE("i2s tea: a double press silences the bell, and begins no new tea") {
  for (const int apart : {110, 180, 250})
    CHECK(vtr::testing::holds_in_child(
        [apart] {
          static kitchen at;
          at.press_at(seconds(1));
          at.press_at(milliseconds(4'300)); // the bell has begun at 4.02 s
          at.press_at(milliseconds(4'300 + apart));
          for (int ms = 5'000; ms < 6'000; ms += 100)
            at.board.at(milliseconds(ms), [] {
              MUST(!at.lamp());
              MUST(!at.board.sound.pio.active());
            });
          at.press_at(seconds(6)); // a later one does
          at.board.at(milliseconds(6'200), [] {
            MUST(at.lamp());
            std::_Exit(0);
          });
          return at.run();
        },
        60));
}

TEST_CASE("i2s tea: a press just before a stroke silences the bell without another") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static kitchen at;
        at.press_at(seconds(1));
        at.press_at(milliseconds(4'975)); // the second stroke would come while it fades
        at.board.at(milliseconds(5'200), [] {
          MUST(!at.board.sound.pio.active());
          const std::vector<int> heard = samples_of(at.board);
          MUST(heard.size() > 48'100); // it still fades when that stroke's time comes
          int before = 0, after = 0;
          for (std::size_t n = 47'900; n < heard.size(); ++n) {
            int& highest = n < 48'000 ? before : after;
            highest = std::max(highest, std::abs(heard[n]));
          }
          MUST(before > 0);
          MUST(after <= before);
          std::_Exit(0);
        });
        return at.run();
      },
      60));
}

TEST_CASE("i2s tea: the bell never jumps, and is never louder than 18 dB below full scale") {
  tea::bell one(48'000);
  std::int32_t how_loud = tea::softest;
  double peak = 0, before = 0, loudness = 0;
  bool jumps = false;
  for (int stroke = 0; stroke < 200; ++stroke) {
    if (stroke % 5 == 4)
      one.hush();
    else
      one.strike(how_loud);
    how_loud = std::min(how_loud / 4 * 5, tea::loudest);
    // Of another length each time, so that a stroke or an end comes at any point of the tones.
    for (int n = 0; n < 3'000 + 37 * stroke; ++n) {
      const double now = one.next(), louder = std::max(loudness, one.loudness * 1.0);
      peak = std::max(peak, std::abs(now));
      // Its two tones alone move by 0.21 of the loudness at the most in one sample.
      jumps = jumps || std::abs(now - before) > 0.22 * louder + tea::loudest / 250.0;
      before = now;
      loudness = one.loudness;
    }
  }
  CHECK(!jumps);
  const double level = 20 * std::log10(2147483648.0 / peak);
  CHECK(level > 18);
  CHECK(level < 21);
  one.strike(tea::loudest);
  for (int n = 0; n < 2'000; ++n)
    (void)one.next();
  CHECK(!one.silent());
  one.hush();
  int fade = 0;
  for (; !one.silent() && fade < 48'000; ++fade)
    (void)one.next();
  CHECK(fade < 48 * 60); // milliseconds
}

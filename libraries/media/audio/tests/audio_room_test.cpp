// Room for an effect: what each way leaves, when it changes, and that none ever comes up while
// something plays. The effect is a shelf, whose tone at its loudest pitch needs all of the room.
#include "../fuzz/room_check.hpp"
#include "signals.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/rate.hpp>
#include <vtr/audio/room.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using audio::with_room;
using signals::tone;

namespace {
constexpr double rate = 8000; // low, since an hour of sound is played
constexpr double wide = 48000;
constexpr auto bass = audio::low_shelf(400_Hz, 9_dB);
bool near(double a, double b, double by = 0.02) { return std::fabs(a - b) <= by; }

// A chain of one effect that plays on, block by block, and a tone that goes on with it.
template <class Way>
struct player {
  audio::chain<1, decltype(with_room(bass, Way{}, audio::limited_behind{}))> sound;
  std::size_t at = 0;
  explicit player(Way way = {}, audio::filter<> how = bass)
      : sound(audio::mono(rate), with_room(how, way, audio::limited_behind{})) {}
  // Plays a tone and returns the highest sample of the end of it.
  double play(double seconds, double size, double hz = 40) {
    const auto frames = static_cast<std::size_t>(seconds * rate);
    double last = 0;
    for (std::size_t done = 0; done < frames; done += 480) {
      auto block = tone(rate, hz, size, std::min<std::size_t>(480, frames - done), 1, at);
      at += block.size();
      sound.process(block);
      if (done + 2400 >= frames)
        last = std::max(last, signals::peak(block));
    }
    return last;
  }
  void set(audio::filter<> how, Way way = {}) {
    REQUIRE(sound.set(with_room(how, way, audio::limited_behind{})).has_value());
  }
  double left() const { return sound.template running<0>().now().left.value; }
  double less() const { return sound.template running<0>().now().less.value; }
  std::optional<double> needed() const {
    const auto all = sound.template running<0>().needed();
    return all ? std::optional(all->value) : std::nullopt;
  }
};
// The size that needs `db` of the 9 dB for a tone deep below the shelf.
double needs(double db) { return std::pow(10, (db - 9) / 20); }
} // namespace

namespace own {
struct nearer { // a way of a program's own
  friend constexpr bool operator==(const nearer&, const nearer&) = default;
  static constexpr audio::decibels begins(audio::decibels all,
                                          std::optional<audio::decibels>) noexcept {
    return audio::decibels(all.value / 3);
  }
  static constexpr audio::giving when_over() noexcept { return {.sinks = 2}; }
};
struct mistaken { // it says what cannot be
  double says = 0;
  friend constexpr bool operator==(const mistaken&, const mistaken&) = default;
  [[nodiscard]] constexpr audio::decibels begins(audio::decibels,
                                                 std::optional<audio::decibels>) const noexcept {
    return audio::decibels(says);
  }
};
} // namespace own

TEST_CASE("room: the full one is a gain in front of the effect, bit for bit") {
  audio::chain with{audio::stereo(rate), with_room(bass)};
  audio::chain by_hand{audio::stereo(rate), audio::gain(-9_dB), bass};
  auto a = tone(rate, 60, 1, 9000, 2), b = a;
  with.process(a);
  by_hand.process(b);
  CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
  CHECK(signals::peak(a) <= 1.0);
  CHECK(!with.running<0>().needed());
  CHECK_EQ(with.running<0>().now().left.value, 9.0);
}
TEST_CASE("room: what a filter can need") {
  CHECK_EQ(room(audio::peak(1000_Hz, 6_dB)).value, 6.0);
  CHECK_EQ(room(audio::peak(1000_Hz, -6_dB)).value, 0.0);
  CHECK_EQ(room(audio::low_shelf(80_Hz, -9_dB)).value, 0.0);
  CHECK_EQ(room(audio::high_pass(80_Hz)).value, 0.0);
  CHECK_EQ(room(audio::low_pass<4>(80_Hz)).value, 0.0);
  CHECK_EQ(room(audio::notch(80_Hz)).value, 0.0);
  // Whatever its sharpness, no tone comes out higher than the room says, and one nearly as high.
  for (const auto kind : {audio::shape::low_shelf, audio::shape::high_shelf, audio::shape::low_pass,
                          audio::shape::high_pass, audio::shape::peak})
    for (const double q : {0.5, 0.7, 2.0, 6.0})
      for (const double by : {-12.0, 0.0, 9.0}) {
        const audio::filter<> how{.kind = kind, .at = 1000_Hz, .q = q, .by = audio::decibels(by)};
        const double says = room(how).value;
        double most = 0;
        for (double at = 40; at < 20000; at *= 1.03) {
          const double hz = 10 * std::round(at / 10); // whole periods are measured
          audio::chain one{audio::mono(wide), how};
          auto sound = tone(wide, hz, 0.1, 9600);
          one.process(sound);
          most = std::max(most, signals::level_db(std::span(sound).last(4800), wide, hz) + 20);
        }
        CHECK(most <= says + 0.1);
        CHECK(most >= says - 0.4);
      }
}
TEST_CASE("room: with_less takes from a boost, and not more than there is") {
  CHECK_EQ(with_less(bass, 4_dB).by.value, 5.0);
  CHECK_EQ(with_less(bass, 40_dB).by.value, 0.0);
  CHECK_EQ(with_less(audio::low_shelf(80_Hz, -3_dB), 2_dB).by.value, -3.0);
  CHECK(with_less(bass, audio::decibels(-1)) == bass);
}
TEST_CASE("room: remembers begins full, and is louder only after a pause") {
  player<audio::remembers> one;
  one.play(30, needs(3));
  CHECK(!one.needed()); // half a minute says nothing of music
  CHECK_EQ(one.left(), 9.0);
  one.play(40, needs(3));
  REQUIRE(one.needed().has_value());
  CHECK(near(*one.needed(), 3, 0.1));
  CHECK_EQ(one.left(), 9.0);
  one.play(1.9, 0);
  CHECK_EQ(one.left(), 9.0); // too short for a pause
  one.play(0.2, needs(3));
  one.play(2.1, 0);
  CHECK(near(one.left(), 4, 0.1)); // and 1 dB
  // A song that needs more: down by 1 dB a second, and no further than that song needs.
  one.play(1, needs(7));
  CHECK(near(one.left(), 5, 0.15));
  one.play(5, needs(7));
  CHECK(near(one.left(), 7, 0.1));
  CHECK(one.play(1, needs(7)) <= 1.001);
  one.play(3, 0);
  CHECK(near(one.left(), 8, 0.1));
}
TEST_CASE("room: what was needed is forgotten after an hour of sound, and pauses do not count") {
  player<audio::remembers> one(audio::remembers{.needed = 7_dB});
  CHECK(near(one.left(), 8));
  one.play(49 * 60, needs(2));
  CHECK(near(*one.needed(), 7));
  one.play(20 * 60, 0);
  CHECK(near(*one.needed(), 7));
  one.play(12 * 60, needs(2));
  CHECK(near(*one.needed(), 2, 0.1));
}
TEST_CASE("room: a kept number that cannot be is none") {
  for (const double bad : {-1.0, 121.0, std::nan("")}) {
    player<audio::remembers> one(audio::remembers{.needed = audio::decibels(bad)});
    CHECK(!one.needed());
    CHECK_EQ(one.left(), 9.0);
  }
  player<audio::remembers> high(audio::remembers{.needed = 50_dB});
  CHECK_EQ(*high.needed(), 9.0);
  CHECK_EQ(high.left(), 9.0);
}
TEST_CASE("room: sinks begins at two thirds, and all of the sound makes the rest") {
  player<audio::sinks> one;
  CHECK_EQ(one.left(), 6.0);
  one.play(3, needs(5));
  CHECK_EQ(one.left(), 6.0);
  one.play(1, needs(8));
  CHECK(near(one.left(), 7, 0.1));
  CHECK(one.play(3, needs(8)) <= 1.001);
  CHECK(near(one.left(), 8, 0.1));
  CHECK_EQ(one.less(), 0.0);
  one.play(3, needs(12)); // more than full scale came in: the full room is the end
  CHECK_EQ(one.left(), 9.0);
  one.play(3, 0);
  CHECK_EQ(one.left(), 6.0);
}
TEST_CASE("room: gives_way takes half from the effect, and gives it back after a pause") {
  player<audio::gives_way> one;
  CHECK_EQ(one.left(), 6.0);
  CHECK(one.play(1, needs(9)) > 1.2);
  CHECK(one.play(6, needs(9)) <= 1.01);
  CHECK(near(one.left(), 7.5, 0.15));
  CHECK(near(one.less(), 1.5, 0.15));
  one.play(3, 0);
  CHECK_EQ(one.left(), 6.0);
  CHECK_EQ(one.less(), 0.0);
  one.play(0.5, 0.01);
  CHECK(near(20 * std::log10(one.play(1, 0.01) / 0.01), 3, 0.05)); // 9 dB of bass, 6 of room
}
TEST_CASE("room: at a turn the sound stays down for half a second, also while it sinks") {
  player<audio::sinks> one;
  one.play(1, needs(9)); // over full scale, and on its way down
  one.set(audio::low_shelf(400_Hz, 12_dB));
  const double all = std::pow(10, (12 - one.left()) / 20) * needs(9);
  CHECK(near(one.play(0.45, needs(9)), 0.83 * all, 0.01));
  CHECK(one.play(0.4, needs(9)) > 0.93 * all);
}
TEST_CASE("room: a turned knob begins nothing anew") {
  player<audio::sinks> one;
  one.play(4, needs(8)); // 2 dB sunk
  const auto more = audio::low_shelf(400_Hz, 12_dB);
  one.set(more);
  CHECK(near(one.left(), 10, 0.1));
  one.set(bass);
  CHECK(near(one.left(), 8, 0.1));

  player<audio::remembers> two(audio::remembers{.needed = 3_dB});
  CHECK(near(two.left(), 4));
  two.set(more);
  CHECK(near(two.left(), 7)); // it may need all that came on top
  CHECK(near(*two.needed(), 6));
  for (int i = 0; i < 10; ++i) { // and there and back is nowhere
    two.play(1, 0.01);
    two.set(bass);
    two.play(1, 0.01);
    two.set(more);
  }
  two.set(bass);
  CHECK(near(two.left(), 4));
  CHECK(near(*two.needed(), 3));
  two.set(audio::low_shelf(400_Hz, 2_dB));
  CHECK_EQ(two.left(), 2.0);
}
TEST_CASE("room: gives_way keeps the effect weaker when another knob is turned") {
  player<audio::gives_way> one;
  one.play(6, needs(9));
  const double less = one.less();
  one.set(audio::low_shelf(400_Hz, 8_dB));
  CHECK_EQ(one.less(), less);
  one.play(1.5, 0.01);
  CHECK(near(20 * std::log10(one.play(1, 0.01) / 0.01), 8 - less - one.left(), 0.05));
}
TEST_CASE("room: what is left and what the effect gave are the full room at most") {
  player<audio::gives_way> one;
  one.play(9, needs(14)); // it came in 5 dB over full scale
  CHECK(near(one.left() + one.less(), 9, 1e-9));
  const double less = one.less();
  CHECK(less > 1.4);
  one.play(0.5, 0.01); // the knob is turned while nothing goes over: nothing is still asked for
  one.set(audio::low_shelf(400_Hz, 12_dB));
  const double left = one.left();
  one.play(3, needs(5));
  CHECK_EQ(one.left(), left);
  one.set(audio::low_shelf(400_Hz, 1_dB)); // less than the effect gave: there is nothing left of it
  CHECK_EQ(one.less(), 1.0);
  CHECK_EQ(one.left(), 0.0);
  one.play(1.5, 0.01);
  CHECK(near(one.play(0.5, 0.01) / 0.01, 1, 0.001));
  one.set(bass);
  CHECK_EQ(one.less(), less);
}
TEST_CASE("room: a turn goes down first, and no tone is louder than it may be meanwhile") {
  audio::chain one{audio::mono(wide), with_room(bass)};
  auto before = tone(wide, 40, 1, 4800);
  one.process(before);
  REQUIRE(one.set(with_room(audio::low_shelf(400_Hz, 15_dB))));
  auto after = tone(wide, 40, 1, 96000, 1, 4800);
  one.process(after);
  CHECK(signals::peak(after) <= 1.0);
  CHECK(signals::peak(std::span(after).last(2400)) > 0.97);
  // Turned and turned back before a sample was heard: the effect goes there and back.
  REQUIRE(one.set(with_room(bass)));
  REQUIRE(one.set(with_room(audio::low_shelf(400_Hz, 15_dB))));
  auto quiet = tone(wide, 40, 1, 9600, 1, 100800);
  one.process(quiet);
  CHECK(signals::peak(std::span(quiet).last(2400)) < 0.86);
}
TEST_CASE("room: another way is chosen while the sound plays") {
  player<audio::chosen> one;
  CHECK_EQ(one.left(), 9.0);
  one.play(1, needs(8));
  one.set(bass, {.which = audio::way::sinks});
  CHECK_EQ(one.left(), 6.0);
  one.play(4, needs(8));
  CHECK(near(one.left(), 8, 0.1));
  one.set(bass, {.which = audio::way::sinks, .needed = 1_dB}); // the same way
  CHECK(near(one.left(), 8, 0.1));
  one.set(bass, {.which = audio::way::gives_way});
  CHECK_EQ(one.left(), 6.0);
  one.play(6, needs(9));
  CHECK(one.less() > 1);
  one.set(bass, {.which = audio::way::full});
  CHECK_EQ(one.left(), 9.0);
  CHECK_EQ(one.less(), 0.0);
  one.play(1, 0.01);
  CHECK(near(one.play(0.5, 0.01) / 0.01, 1, 0.01)); // the whole effect again
  one.play(70, needs(4));                           // it listens on, so that `remembers` knows
  one.set(bass, {.which = audio::way::remembers});
  CHECK(near(one.left(), 9)); // of this hour, the 9 dB from before
  one.set(bass, {.which = static_cast<audio::way>(9)});
  CHECK_EQ(one.left(), 9.0);
}
TEST_CASE("room: no way ever comes up while something plays") {
  // Whatever plays, with short rests in it: the gain of each sample is that of the one before or
  // less, and never below 1. The fuzz target does the same with knobs, ways and long pauses.
  const auto falls = [](auto way) {
    const auto loud = with_room(room_check::flat{9_dB}, way, audio::limited_behind{});
    audio::chain one{audio::mono(rate), loud};
    room_check::watcher watch(rate);
    std::uint32_t state = 7;
    for (int part = 0; part < 300; ++part) {
      state = state * 1664525U + 1013904223U;
      const bool rests = (state >> 8) % 5 == 0;
      const double seconds = rests ? 1.9 : 0.05 + static_cast<double>(state >> 16 & 255) / 140;
      const auto in = tone(rate, 40, rests ? 0 : needs(static_cast<double>(state >> 24) / 16),
                           static_cast<std::size_t>(seconds * rate));
      const auto rest = tone(rate, 40, 0.1, 100); // so that no two of them are a pause
      for (const auto* each : {&in, &rest}) {
        auto out = *each;
        one.process(out);
        if (!watch.holds(*each, out))
          return false;
      }
    }
    return true;
  };
  CHECK(falls(audio::full{}));
  CHECK(falls(audio::remembers{.needed = 1_dB}));
  CHECK(falls(audio::sinks{}));
  CHECK(falls(audio::gives_way{}));
  CHECK(falls(own::nearer{}));
}
TEST_CASE("room: what watches for that sees a level that comes up, or sinks too far") {
  const std::vector<float> in(8, 0.5F), louder{.8F, .8F, .7F, .7F, .7F, .7F, .71F, .7F},
      falls{.8F, .8F, .8F, .7F, .7F, .7F, .6F, .5F},
      softer{.8F, .8F, .8F, .7F, .6F, .5F, .49F, .5F};
  CHECK(room_check::watcher(rate).holds(in, falls));
  CHECK(!room_check::watcher(rate).holds(in, louder));
  CHECK(!room_check::watcher(rate).holds(in, softer));
  room_check::watcher after_turn(rate), after_rest(rate), after_pause(rate);
  after_turn.turned();
  CHECK(after_turn.holds(in, louder));
  const std::vector<float> rest(static_cast<std::size_t>(rate * 1.9)),
      pause(static_cast<std::size_t>(rate * 2.1));
  CHECK(after_rest.holds(rest, rest));
  CHECK(!after_rest.holds(in, louder));
  CHECK(after_pause.holds(pause, pause));
  CHECK(after_pause.holds(in, louder));
}
TEST_CASE("room: a way of the program's own, and one that says what cannot be") {
  player<own::nearer> one;
  CHECK_EQ(one.left(), 3.0);
  one.play(1, needs(9));
  CHECK(near(one.left(), 5, 0.1)); // 2 dB a second
  for (const auto& [says, is] : {std::pair(-3.0, 0.0), {99.0, 9.0}, {std::nan(""), 9.0}}) {
    audio::chain odd{audio::mono(rate), with_room(bass, own::mistaken{says})};
    CHECK_EQ(odd.running<0>().now().left.value, is);
  }
}
TEST_CASE("room: a refusal names the effect inside, and the old setting stays") {
  struct : audio::form {
    audio::form form() const { return *this; }
  } low;
  low.rate = 8000;
  low.channels = 1;
  const auto made =
      audio::chain_for(low, audio::gain(0_dB), with_room(audio::high_shelf(5000_Hz, 3_dB)));
  REQUIRE(!made.has_value());
  CHECK_EQ(made.error().place, 1U);
  CHECK_EQ(std::string_view(describe(made.error())),
           "the high shelf at 5000 Hz needs more than 10000 samples a second, and this sound has "
           "8000");
  player<audio::sinks> one;
  CHECK(!one.sound.set(
      with_room(audio::low_shelf(90000_Hz, 3_dB), audio::sinks{}, audio::limited_behind{})));
  CHECK_EQ(one.left(), 6.0);
}
TEST_CASE("room: a limiter behind it, and in a chain that changes the rate") {
  audio::chain one{audio::mono(wide), with_room(bass, audio::sinks{}), audio::limiter{}};
  auto sound = tone(wide, 40, 1, 48000);
  one.process(sound);
  CHECK(signals::peak(sound) < 1.0);
  audio::chain two{audio::mono(wide), with_room(bass, audio::sinks{}), audio::to_rate(44100_Hz),
                   audio::limiter{}};
  CHECK_EQ(two.form_after().rate, 44100.0);
}
TEST_CASE("room: needed_by hears a whole sound first") {
  vtr::audio_sample::sound song;
  song.rate = rate;
  song.channels = 2;
  song.samples = tone(rate, 40, needs(5), 48000, 2);
  const auto needed = audio::needed_by(song, bass);
  REQUIRE(needed.has_value());
  CHECK(near(needed->value, 5, 0.05));
  REQUIRE(audio::apply(song, audio::gain(-*needed), bass));
  CHECK(near(signals::peak(song.samples), 1, 0.001));
  song.samples = tone(rate, 40, needs(-5), 4800, 2);
  CHECK_EQ(audio::needed_by(song, bass)->value, 0.0);
  song.samples.clear();
  CHECK_EQ(audio::needed_by(song, bass)->value, 0.0);
  CHECK(!audio::needed_by(song, audio::low_shelf(90000_Hz, 3_dB)));
}
TEST_CASE("room: it takes what it needs, and no more") {
  using plain = audio::chain<2, audio::gain, audio::filter<>>;
  using full = audio::chain<2, decltype(with_room(bass))>;
  using learns = audio::chain<2, decltype(with_room(bass, audio::remembers{}))>;
  CHECK(sizeof(full) <= sizeof(plain) + 160);
  CHECK(sizeof(learns) <= sizeof(full) + 280);
}

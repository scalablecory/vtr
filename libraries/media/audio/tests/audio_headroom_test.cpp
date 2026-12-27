// Headroom: how soft it begins, how fast it sinks and where it stops, when it begins anew, and
// that no sample gets more of the sound than the one before it while something plays. Most
// sounds here are one number over and over, so that what comes out of it is the gain itself.
#include "signals.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <vtr/audio/headroom.hpp>
#include <vtr/audio/limiter.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using audio::headroom;

namespace {
constexpr double rate = 8000;

double db(double factor) { return 20 * std::log10(factor); }

// A sound of one size, and how much softer it came out, in decibels.
struct heard {
  double first, last, most_step;
  bool louder = false; // than the sample before it, at any place
  double highest = 0;
};
template <class Chain>
heard plays(Chain& through, double size, double seconds, double at_rate = rate) {
  std::vector<float> block(static_cast<std::size_t>(seconds * at_rate), static_cast<float>(size));
  through.process(block);
  heard got{.first = -db(static_cast<double>(block.front()) / size),
            .last = -db(static_cast<double>(block.back()) / size),
            .most_step = signals::step(block) / size};
  for (std::size_t i = 1; i < block.size(); ++i)
    got.louder |= block[i] > block[i - 1];
  got.highest = signals::peak(block);
  return got;
}
bool near(double value, double wanted, double by = 0.01) { return std::fabs(value - wanted) < by; }
} // namespace

TEST_CASE("headroom: it begins 3 dB softer, and what fits then stays as it is") {
  audio::chain room{audio::mono(rate), headroom{}};
  for (const double size : {0.01, 1.0, 1.41}) { // 1.41 is 2.98 dB over full scale
    const heard got = plays(room, size, 5);
    CHECK(near(got.first, 3) && near(got.last, 3));
    CHECK_EQ(got.most_step, 0.0);
  }
}

TEST_CASE("headroom: a peak over full scale makes it sink 1 dB a second until that peak fits") {
  for (const double at : {8000.0, 44100.0, 192000.0}) {
    audio::chain room{audio::mono(at), headroom{}};
    CHECK(near(plays(room, 2, 1, at).last, 4, 0.02));
    const heard then = plays(room, 2, 1, at);
    CHECK(near(then.last, 5, 0.02));
    CHECK(then.highest > 1.1); // it is late: that is what the limiter is for
    CHECK(then.most_step < 2e-5);
    CHECK(near(plays(room, 2, 2, at).last, 6.0206, 0.0001));
    const heard fits = plays(room, 2, 5, at);
    CHECK(fits.highest <= 1 && fits.highest > 0.9999);
    CHECK_EQ(fits.most_step, 0.0);
  }
}

TEST_CASE("headroom: one peak is enough, and it sinks for it when the peak is long over") {
  audio::chain room{audio::mono(rate), headroom{.begins = 0_dB, .a_second = 4_dB}};
  std::vector<float> click(1, -2.0F); // below zero counts as above
  room.process(click);
  CHECK(near(plays(room, 0.1, 0.9).last, 3.6, 0.05));
  CHECK(near(plays(room, 1.2, 0.1).last, 4, 0.05)); // a smaller one does not end it
  CHECK(near(plays(room, 0.1, 5).last, 6.0206, 0.0001));
}

TEST_CASE("headroom: nothing gets louder while something plays, however soft") {
  audio::chain room{audio::mono(rate), headroom{}};
  double before = 3;
  // Loud, soft, just over -60 dB, and silences that are too short for a pause.
  for (const auto& [size, seconds] : {std::pair{1.0, 1.0},
                                      {4, 1.5},
                                      {0.5, 3},
                                      {2, 0.1},
                                      {0.0011, 10},
                                      {0, 1.9},
                                      {0.3, 0.01},
                                      {0, 1.9},
                                      {8, 2},
                                      {0.0011, 30}}) {
    if (size == 0) {
      std::vector<float> silence(static_cast<std::size_t>(seconds * rate));
      room.process(silence);
      continue;
    }
    const heard got = plays(room, size, seconds);
    CHECK(!got.louder);
    CHECK(got.first >= before - 1e-6);
    before = got.last;
  }
  CHECK(near(before, db(8), 0.001));
}

TEST_CASE("headroom: after two seconds of a pause it begins anew, at once") {
  for (const double pause : {0.0, 0.0009}) { // silence, and a hiss below -60 dB
    audio::chain room{audio::mono(rate), headroom{}};
    CHECK(near(plays(room, 4, 20).last, db(4), 0.001));
    std::vector<float> nothing(static_cast<std::size_t>(2.02 * rate), static_cast<float>(pause));
    room.process(nothing);
    const heard next = plays(room, 0.5, 5);
    CHECK(near(next.first, 3) && near(next.last, 3)); // the old peak is forgotten as well
    CHECK(near(plays(room, 4, 20).last, db(4), 0.001));
  }
}

TEST_CASE("headroom: the same setting changes nothing, and another one begins anew") {
  audio::chain room{audio::mono(rate), headroom{}};
  CHECK(near(plays(room, 2, 10).last, db(2), 0.001));
  REQUIRE(room.set(headroom{}).has_value());
  CHECK_EQ(plays(room, 0.5, 1).most_step, 0.0);
  REQUIRE(room.set(headroom{.begins = 1_dB}).has_value());
  const heard on_its_way = plays(room, 0.5, 0.1);
  CHECK(on_its_way.first > 5.9);
  CHECK(on_its_way.last > 1.5 && on_its_way.last < 5);
  CHECK(on_its_way.most_step < 0.0005);
  CHECK(near(plays(room, 0.5, 0.11).last, 1, 0.001));
  CHECK(near(plays(room, 0.5, 5).last, 1, 0.001));
  // While it is on its way it hears what comes, and sinks when it is there.
  REQUIRE(room.set(headroom{}).has_value());
  CHECK(plays(room, 2, 0.05).last < 1.8);
  CHECK(near(plays(room, 2, 0.14).last, 3, 0.2));
  CHECK(near(plays(room, 0.5, 5).last, db(2), 0.001));
}

TEST_CASE("headroom: with both numbers 0 no bit is changed, and with one of them it stands still") {
  audio::chain off{audio::mono(rate), headroom{0_dB, 0_dB}};
  auto loud = signals::tone(rate, 50, 7, 30000);
  const auto came = loud;
  off.process(loud);
  CHECK(loud == came);
  audio::chain fixed{audio::mono(rate), headroom{6_dB, 0_dB}};
  CHECK(near(plays(fixed, 7, 5).last, 6, 0.0001));
}

TEST_CASE("headroom: rubbish makes it sink by 24 dB at most") {
  for (const float rubbish : {64.0F, std::numeric_limits<float>::max()}) {
    audio::chain room{audio::mono(rate), headroom{}};
    std::vector<float> burst(80, rubbish);
    room.process(burst);
    CHECK(near(plays(room, 0.5, 60).last, 24, 0.0001));
  }
  audio::chain room{audio::mono(rate), headroom{}};
  std::vector<float> none(80, std::numeric_limits<float>::quiet_NaN());
  room.process(none);
  CHECK(near(plays(room, 0.5, 5).last, 3));
}

TEST_CASE("headroom: the loudest channel decides, and all of them sink together") {
  audio::chain room{audio::stereo(rate), headroom{}};
  std::vector<float> both(2 * 80000);
  for (std::size_t i = 0; i < both.size(); i += 2) {
    both[i] = 0.5F;
    both[i + 1] = -2;
  }
  room.process(both);
  std::size_t apart = 0;
  for (std::size_t i = 0; i < both.size(); i += 2)
    apart += both[i + 1] != -4 * both[i];
  CHECK_EQ(apart, std::size_t{0});
  CHECK(near(static_cast<double>(both.back()), -1, 1e-6));
}

TEST_CASE("headroom: the pieces a sound comes in make no difference") {
  auto whole = signals::tone(rate, 50, 3, 40000);
  std::fill(whole.begin() + 20000, whole.begin() + 37000, 0.0F);
  auto pieces = whole;
  audio::chain one{audio::mono(rate), headroom{}}, other = one;
  one.process(whole);
  std::span<float> left(pieces);
  for (std::size_t n = 1; !left.empty(); n = n * 7 % 211) {
    const auto part = left.first(std::min(left.size(), n));
    other.process(part);
    left = left.subspan(part.size());
  }
  CHECK(whole == pieces);
}

TEST_CASE("headroom: behind a shelf whose knob is turned, the voices keep their level") {
  const auto shelf = [](double by) { return audio::low_shelf(200_Hz, audio::decibels(by)); };
  audio::chain radio{audio::mono(48000), shelf(6), headroom{}, audio::limiter{}};
  const auto voice = [&](double bass, std::size_t second) {
    auto sound = signals::tone(48000, 40, bass, 48000, 1, second * 48000);
    const auto high = signals::tone(48000, 5000, 0.1, 48000, 1, second * 48000);
    for (std::size_t i = 0; i < sound.size(); ++i)
      sound[i] += high[i];
    radio.process(sound);
    CHECK(signals::peak(sound) <= audio::decibels(-1).factor());
    return signals::level_db(std::span(sound).last(24000), 48000, 5000);
  };
  const double at_first = voice(0.3, 0);
  CHECK(near(at_first, -20 - 3, 0.05));
  REQUIRE(radio.set<0>(shelf(9)).has_value());
  CHECK(near(voice(0.3, 1), at_first, 0.05)); // more bass, and room for it
  for (std::size_t second = 2; second < 12; ++second)
    (void)voice(0.9, second);
  const double sunk = voice(0.2, 12);
  // 0.9 with 9 dB is 2.54, and a tenth of the voice on top: 8.4 dB.
  CHECK(near(sunk, -20 - 8.4, 0.3));
  REQUIRE(radio.set<0>(shelf(0)).has_value());
  CHECK(near(voice(0.2, 13), sunk, 0.05));
}

TEST_CASE("headroom: numbers that it cannot have are refused, and the old setting goes on") {
  audio::chain room{audio::mono(rate), headroom{}};
  struct {
    audio::form form() const { return {rate, 1}; }
  } const sound;
  constexpr double none = std::numeric_limits<double>::quiet_NaN();
  for (const auto& [begins, a_second] :
       {std::pair{-0.1, 1.0}, {24.1, 1}, {none, 1}, {3, -0.1}, {3, 120.1}, {3, none}}) {
    const headroom wrong{audio::decibels(begins), audio::decibels(a_second)};
    CHECK(!room.set(wrong).has_value());
    const auto made = audio::chain_for(sound, wrong);
    REQUIRE(!made.has_value());
    CHECK(made.error().why == audio::error::setting);
    CHECK(std::string(describe(made.error())).find("headroom") != std::string::npos);
  }
  CHECK(near(plays(room, 0.5, 5).last, 3));
  for (const headroom& most : {headroom{24_dB, 120_dB}, headroom{0_dB, 0_dB}})
    CHECK(room.set(most).has_value());
}

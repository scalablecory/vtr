// The knob that moves by itself: where it goes, that it never clicks, grows or changes what
// should stay, and that the filter behind it is stable for any path of the knob.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/room.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/contour/moving.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/testing/testing.hpp>

#include "moving_reference.hpp"

namespace audio = vtr::audio;
namespace contour = vtr::contour;
namespace circuit = vtr::contour::detail::circuit;

namespace {
constexpr std::array rates{10000.0, 44100.0, 48000.0, 96000.0, 192000.0};

double wave(double hz, double seconds) { return std::sin(2 * vtr::fmath::pi * hz * seconds); }
double db(double size) { return 20 * std::log10(size); }

// Blows of a deep drum twice a second, each a note of 55 Hz that dies away.
std::vector<float> blows(double rate, double seconds, unsigned channels = 1) {
  std::vector<float> made;
  for (std::size_t i = 0; i < static_cast<std::size_t>(rate * seconds); ++i) {
    const double at = static_cast<double>(i) / rate, since = std::fmod(at, 0.5);
    const double sample = 0.4 * std::exp(-since / 0.25) * wave(55, since);
    for (unsigned channel = 0; channel < channels; ++channel)
      made.push_back(static_cast<float>(channel == 0 ? sample : 0.5 * sample));
  }
  return made;
}
template <class Effect>
std::vector<float> through(std::vector<float> sound, double rate, const Effect& how,
                           unsigned channels = 1) {
  audio::chain runs{audio::layout<2>{rate, channels}, how};
  runs.process(sound);
  return sound;
}
// Where the knob is in each frame.
std::vector<double> places(const std::vector<float>& sound, double rate, contour::moving how) {
  contour::movement_filter<1> runs;
  CHECK(runs.start(how, rate, 1));
  std::vector<double> made;
  for (const float sample : sound) {
    double frame = static_cast<double>(sample);
    runs.process({&frame, 1});
    made.push_back(runs.place());
  }
  return made;
}
double highest(std::span<const float> sound) {
  double most = 0;
  for (const float sample : sound)
    most = std::max(most, std::fabs(static_cast<double>(sample)));
  return most;
}
bool same(const std::vector<float>& one, const std::vector<float>& two) {
  return one.size() == two.size() &&
         std::memcmp(one.data(), two.data(), one.size() * sizeof(float)) == 0;
}
} // namespace

TEST_CASE("moving: with a movement of 0 it is the enhancer, bit for bit, also while knobs turn") {
  for (const double rate : rates) {
    auto one = blows(rate, 0.6, 2), two = one;
    audio::chain still{audio::stereo(rate), contour::enhancer{.bass = 0.7, .treble = 0.2}};
    audio::chain moves{audio::stereo(rate), contour::moving{.bass = 0.7, .treble = 0.2}};
    const std::size_t half = one.size() / 4 * 2;
    still.process(std::span(one).first(half));
    moves.process(std::span(two).first(half));
    CHECK(still.set(contour::enhancer{.bass = 0.9}));
    CHECK(moves.set(contour::moving{.bass = 0.9}));
    still.process(std::span(one).subspan(half));
    moves.process(std::span(two).subspan(half));
    CHECK(same(one, two));
  }
}
TEST_CASE("moving: with a bass of 0 there is nothing to move, whatever the movement") {
  const auto before = blows(48000, 1);
  for (const double movement : {-1.0, 0.3, 1.0}) {
    CHECK(same(through(before, 48000, contour::moving{.bass = 0, .movement = movement}), before));
    CHECK_EQ(contour::room(contour::moving{.bass = 0, .movement = movement}).value, 0.0);
  }
  // From there on it grows with the knob, and does not begin with a jump.
  const contour::moving little{.bass = 0.01, .movement = 1}, more{.bass = 0.1, .movement = 1};
  CHECK(contour::room(little).value < 0.6);
  CHECK(contour::room(more).value > contour::room(little).value);
}
TEST_CASE("moving: a blow starts at the bass knob and rings deeper, or hits deep and closes up") {
  for (const double rate : rates) {
    const auto sound = blows(rate, 3);
    const auto rings = places(sound, rate, {.bass = 0.8, .movement = 1});
    const auto hits = places(sound, rate, {.bass = 0.8, .movement = -1});
    const auto half = places(sound, rate, {.bass = 0.8, .movement = 0.5});
    // In the blow at 2 s, a time in seconds after it.
    const auto at = [&](double seconds) { return static_cast<std::size_t>((2 + seconds) * rate); };
    CHECK(rings[at(0.05)] < 0.83 && rings[at(0.2)] > 1.0 && rings[at(0.4)] > 1.4);
    CHECK(hits[at(0.05)] > 1.4 && hits[at(0.2)] < 1.2 && hits[at(0.4)] < 0.83);
    CHECK(std::fabs(half[at(0.4)] - 0.8 - (rings[at(0.4)] - 0.8) / 2) < 1e-9);
    // Never shallower than the knob, never deeper than the end of the way.
    for (const auto* one : {&rings, &hits})
      CHECK(*std::ranges::min_element(*one) >= 0.8 && *std::ranges::max_element(*one) <= 1.5);
  }
  // From red it goes to the same deepest place, and beyond an end is the end.
  const auto sound = blows(48000, 2);
  const auto red = places(sound, 48000, {.bass = 1, .movement = 1});
  CHECK(std::fabs(*std::ranges::max_element(red) - 1.5) < 0.1);
  CHECK(red == places(sound, 48000, {.bass = 3, .movement = 7}));
  CHECK(places(sound, 48000, {.bass = 1, .movement = -1}) ==
        places(sound, 48000, {.bass = 1, .movement = -9}));
}
TEST_CASE("moving: a quiet place and a held note leave the knob in peace") {
  // At -48 dB the knob moves as ever, and at -88 dB there is nothing that it answers.
  const auto farthest = [](float by) {
    auto quiet = blows(48000, 2);
    for (float& sample : quiet)
      sample *= by;
    const auto way = places(quiet, 48000, {.bass = 0.8, .movement = 1});
    return *std::ranges::max_element(way);
  };
  CHECK(farthest(0.01F) > 1.49);
  CHECK_EQ(farthest(0.0001F), 0.8);
  // A note that is held has one beginning, and then the knob stands, to the last bit.
  std::vector<float> held;
  for (int i = 0; i < 3 * 48000; ++i)
    held.push_back(static_cast<float>(0.5 * wave(40, i / 48000.0)));
  const auto rings = places(held, 48000, {.bass = 0.8, .movement = 1});
  const auto hits = places(held, 48000, {.bass = 0.8, .movement = -1});
  CHECK(std::fabs(rings[48000] - 1.5) < 1e-6 && std::fabs(hits[48000] - 0.8) < 1e-6);
  const auto stands = [](const std::vector<double>& way) {
    return std::ranges::count(way.begin() + 96000, way.end(), way[96000]) == 48000;
  };
  CHECK(stands(rings) && stands(hits));
  // And it goes on listening: a second of silence, and then the blows move it as ever.
  const auto after = blows(48000, 0.45);
  std::vector<float> late(48000);
  late.insert(late.end(), after.begin(), after.end());
  audio::chain waits{audio::mono(48000), contour::moving{.bass = 0.8, .movement = 1}};
  waits.process(late);
  CHECK(waits.running<contour::moving>().place() > 1.4);
}
TEST_CASE("moving: it sounds as the program that was chosen by listening") {
  for (const double rate : {44100.0, 48000.0})
    for (const double movement : {-1.0, -0.4, 0.4, 1.0}) {
      const auto sound = blows(rate, 3, 2);
      const auto want = moving_reference::run(std::vector<double>(sound.begin(), sound.end()), 2,
                                              rate, 0.8, movement);
      const auto got = through(sound, rate, contour::moving{.bass = 0.8, .movement = movement}, 2);
      double off = 0, all = 0;
      for (std::size_t i = 0; i < got.size(); ++i) {
        const double apart = static_cast<double>(got[i]) - want.sound[i];
        off += apart * apart;
        all += want.sound[i] * want.sound[i];
      }
      CHECK(10 * std::log10(off / all) < -19); // -7 to -15 for a knob that does not move
      // The knob hears the first channel, which is the louder one.
      std::vector<float> first;
      for (std::size_t i = 0; i < sound.size(); i += 2)
        first.push_back(sound[i]);
      const auto place = places(first, rate, {.bass = 0.8, .movement = movement});
      double most = 0;
      for (std::size_t i = 0; i < place.size(); ++i)
        most = std::max(most, std::fabs(place[i] - want.place[i]));
      CHECK(most < 0.02);
    }
}
TEST_CASE("moving: the pieces that a sound comes in make no difference") {
  const auto sound = blows(44100, 1.5, 2);
  const contour::moving how{.bass = 0.7, .treble = 0.3, .movement = -0.8};
  const auto whole = through(sound, 44100, how, 2);
  for (const std::size_t frames : {1, 7, 64, 480}) {
    auto pieces = sound;
    audio::chain runs{audio::stereo(44100), how};
    for (std::span<float> left(pieces); !left.empty();) {
      const auto part = left.first(std::min(left.size(), 2 * frames));
      left = left.subspan(part.size());
      runs.process(part);
    }
    CHECK(same(pieces, whole));
  }
}
TEST_CASE("moving: both ears get one filter, and the louder one moves it") {
  // The same sound at half the size stays at half the size, though it alone would move alike.
  const auto both =
      through(blows(48000, 2, 2), 48000, contour::moving{.bass = 0.8, .movement = 1}, 2);
  const auto one = through(blows(48000, 2), 48000, contour::moving{.bass = 0.8, .movement = 1});
  double off = 0;
  for (std::size_t i = 0; i < one.size(); ++i)
    off = std::max({off, std::fabs(static_cast<double>(both[2 * i]) - one[i]),
                    std::fabs(2 * static_cast<double>(both[2 * i + 1]) - one[i])});
  CHECK(off < 1e-6);
  // Steady bass in one ear and blows in the other: the steady one is heard to move too.
  auto mixed = blows(48000, 2, 2);
  for (std::size_t i = 0; i < mixed.size(); i += 2)
    mixed[i + 1] = static_cast<float>(0.02 * wave(40, static_cast<double>(i / 2) / 48000));
  const auto moved = through(mixed, 48000, contour::moving{.bass = 0.8, .movement = 1}, 2);
  const auto level = [&](double from) {
    double most = 0;
    const auto begin = static_cast<std::size_t>(from * 48000);
    for (std::size_t i = begin; i < begin + 1200; ++i)
      most = std::max(most, std::fabs(static_cast<double>(moved[2 * i + 1])));
    return most;
  };
  CHECK(db(level(1.46) / level(1.04)) > 2.5);
}
TEST_CASE("moving: 1000 Hz stays as loud as it was wherever the knob is") {
  for (const double rate : rates)
    for (const double bass : {0.1, 0.6, 1.0})
      for (const double place : {0.2, 0.9, 1.5}) {
        const auto [rest, reach] = circuit::travel_of({.bass = bass, .movement = 1});
        const auto made = circuit::from_to(circuit::under_at(rest), circuit::under_at(place),
                                           circuit::timing_of(rate));
        CHECK(std::fabs(vtr::filter_design::response_db({&made, 1}, rate, 1000)) < 1e-6);
        CHECK(reach <= circuit::most_movement && rest + reach <= circuit::deepest);
      }
  // The deepest place gives what the header says.
  const auto more = [](double bass, double hz) {
    const auto [rest, reach] = circuit::travel_of({.bass = bass, .movement = 1});
    const auto made = circuit::from_to(circuit::under_at(rest), circuit::under_at(rest + reach),
                                       circuit::timing_of(48000));
    return vtr::filter_design::response_db({&made, 1}, 48000, hz);
  };
  const auto near = [](double one, double two) { return std::fabs(one - two) < 0.06; };
  CHECK(near(more(0.6, 30), 8.2) && near(more(0.8, 30), 5.2) && near(more(1, 30), 2.5));
  CHECK(near(more(0.6, 50), 5.7) && near(more(0.8, 50), 3.1) && near(more(1, 50), 1.3));
}
TEST_CASE("moving: a program can draw the curve of the place where the knob is") {
  constexpr double rate = 48000;
  for (const double bass : {0.1, 0.6, 1.0})
    for (const double hz : {25.0, 60.0}) {
      // A held note, for which the knob stands at its deepest.
      std::vector<float> note;
      for (int i = 0; i < 2 * 48000; ++i)
        note.push_back(static_cast<float>(0.05 * wave(hz, i / rate)));
      const contour::moving how{.bass = bass, .treble = 0.4, .movement = 0.7};
      audio::chain runs{audio::mono(rate), how};
      runs.process(note);
      const double place = runs.running<contour::moving>().place();
      CHECK(place > std::max(bass, 0.2) + 0.1);
      CHECK(std::fabs(place - contour::deepest_place(how)) < 1e-6);
      const auto still = contour::prepare(rate, {bass, 0.4});
      const auto moved = contour::moved_to(place, bass, rate);
      REQUIRE(still && moved);
      const double drawn = vtr::filter_design::response_db(*still, rate, hz) +
                           vtr::filter_design::response_db({&*moved, 1}, rate, hz);
      CHECK(std::fabs(db(highest(std::span(note).last(9600)) / 0.05) - drawn) < 0.01);
    }
  // At rest it is nothing, to the last bit, and a place that the knob never gets to is the nearest.
  for (int i = 0; i <= 100; ++i) {
    const auto still = contour::moved_to(i / 100.0, i / 100.0, rate);
    CHECK(still->b0 == 1 && still->b1 == still->a1 && still->b2 == still->a2);
  }
  using vtr::filter_design::response_db;
  CHECK_EQ(response_db(*contour::moved_to(0.8, 0.8, rate), rate, 30), 0.0);
  CHECK(*contour::moved_to(0.1, 0.8, rate) == *contour::moved_to(0.8, 0.8, rate));
  CHECK(*contour::moved_to(9, 0.8, rate) == *contour::moved_to(1.5, 0.8, rate));
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK_EQ(contour::deepest_place({.bass = 0.8}), 0.8);
  CHECK_EQ(contour::deepest_place({.bass = 0, .movement = 1}), 0.2); // nothing to move
  CHECK_EQ(contour::deepest_place({.bass = 1, .movement = -9}), 1.5);
  CHECK_EQ(contour::deepest_place({.bass = 1, .movement = nan}), 0.0);
  CHECK(contour::moved_to(nan, 0.8, rate) == std::unexpected(contour::error::invalid_control));
  CHECK(contour::moved_to(1, nan, rate) == std::unexpected(contour::error::invalid_control));
  CHECK(contour::moved_to(1, 0.8, 8000) == std::unexpected(contour::error::invalid_rate));
}
TEST_CASE("moving: however the knob moves, the filter never grows: one measure always shrinks") {
  // The measure of what the filter remembers, y and its change v = (y - y before) * rate:
  // y^2 + 2 p y v + q v^2. If it shrinks in one step for every place of the knob, it shrinks on
  // any path of the knob, and what was heard before dies away.
  constexpr double p = 0.0134, q = 0.00058;
  for (const double rate : rates) {
    // How much of the measure is left after one step without input: the larger root of
    // det(A' X A - t X) = 0, for the step A of (y, v).
    const auto left = [&](double a1, double a2) {
      // y+ = -a1 y - a2 (y - v / rate) and v+ = (y+ - y) * rate
      const double a = -a1 - a2, b = a2 / rate, c = (a - 1) * rate, d = b * rate;
      const double m11 = a * a + 2 * p * a * c + q * c * c;
      const double m12 = a * b + p * (a * d + b * c) + q * c * d;
      const double m22 = b * b + 2 * p * b * d + q * d * d;
      const double det = q - p * p, sum = (q * m11 - 2 * p * m12 + m22) / det;
      const double product = (m11 * m22 - m12 * m12) / det;
      return sum / 2 + std::sqrt(std::max(0.0, sum * sum / 4 - product));
    };
    double worst = 0, bent = 0;
    const auto rest = circuit::under_at(0.2);
    const auto at = circuit::timing_of(rate);
    const auto first = circuit::from_to(rest, circuit::under_at(0.2), at);
    const auto last = circuit::from_to(rest, circuit::under_at(1.5), at);
    const double along = std::hypot(last.a1 - first.a1, last.a2 - first.a2);
    for (int i = 0; i <= 2000; ++i) {
      const auto made = circuit::from_to(rest, circuit::under_at(0.2 + 1.3 * i / 2000), at);
      worst = std::max(worst, left(made.a1, made.a2));
      bent = std::max(bent, std::fabs((made.a1 - first.a1) * (last.a2 - first.a2) -
                                      (made.a2 - first.a2) * (last.a1 - first.a1)) /
                                along);
    }
    // At 192000 a step leaves all but 7e-5 of it. Rounding moves a filter off the straight line
    // by 1e-15, so what is glided through between two places shrinks too.
    CHECK(worst < 1 - 12 / rate);
    CHECK(bent < 1e-15);
  }
}
TEST_CASE("moving: a knob thrown about at random leaves a sound that dies away to nothing") {
  std::uint32_t random = 1;
  const auto next = [&] {
    random = random * 1664525u + 1013904223u;
    return static_cast<double>(random >> 8) / 0x1p24;
  };
  for (const double rate : rates) {
    contour::movement_filter<1> runs;
    REQUIRE(runs.start({.bass = 1, .movement = 1}, rate, 1));
    double most = 0;
    for (int i = 0; i < 40000; ++i) {
      if (i % 37 == 0)
        CHECK(runs.change({.bass = next(), .movement = 2 * next() - 1}));
      double frame = i < 20000 ? (i / 97 % 2 == 0 ? 1.0 : -1.0) : 0;
      runs.process({&frame, 1});
      if (i % 64 == 63)
        runs.settle();
      most = std::max(most, std::fabs(frame));
    }
    CHECK(most < 8);
    double frame = 0;
    for (int i = 0; i < 20 * static_cast<int>(rate); ++i) {
      frame = 0;
      runs.process({&frame, 1});
      if (i % 64 == 63)
        runs.settle();
    }
    CHECK_EQ(frame, 0.0);
  }
}
TEST_CASE("moving: no click over a deep note while the knob moves") {
  constexpr double rate = 44100;
  for (const double hz : {20.0, 40.0}) {
    // A note whose size swings softly twice a second, so that blows are found in it.
    std::vector<float> note;
    for (int i = 0; i < 6 * static_cast<int>(rate); ++i) {
      const double at = i / rate, swing = wave(1, at) * wave(1, at);
      note.push_back(static_cast<float>(0.5 * (0.1 + 0.9 * swing * swing) * wave(hz, at)));
    }
    for (const double movement : {-1.0, 1.0}) {
      const contour::moving how{.bass = 0.8, .movement = movement};
      const auto way = places(note, rate, how);
      CHECK(*std::ranges::max_element(way) > 1.1); // it does move
      const auto sound = through(note, rate, how);
      const auto steep = *vtr::filter_design::butterworth_high_pass<8>(rate, 500);
      std::array<vtr::signal_filter::section_state, 4> kept{};
      double click = 0;
      for (std::size_t i = 0; i < sound.size(); ++i) {
        double sample = static_cast<double>(sound[i]);
        for (std::size_t j = 0; j < kept.size(); ++j) {
          const auto done = vtr::signal_filter::evaluate(steep[j], kept[j], sample);
          kept[j] = done.next;
          sample = done.output;
        }
        if (i > static_cast<std::size_t>(rate))
          click = std::max(click, std::fabs(sample));
      }
      CHECK(db(click / highest(sound)) < -110);
    }
  }
}
TEST_CASE("moving: between two moves of the knob the filter glides, so that nothing buzzes") {
  // Above 2000 Hz, beside a note of 60 Hz. The knob moves 8000 times a second; filters that jumped
  // each time would leave -146 dB in one direction and -141 in the other.
  constexpr double rate = 44100;
  for (const double movement : {-1.0, 1.0}) {
    contour::movement_filter<1> runs;
    REQUIRE(runs.start({.bass = 0.6, .movement = movement}, rate, 1));
    const auto steep = *vtr::filter_design::butterworth_high_pass<8>(rate, 2000);
    std::array<vtr::signal_filter::section_state, 4> kept{};
    double buzz = 0, most = 0, deepest = 0;
    for (int i = 0; i < 4 * static_cast<int>(rate); ++i) {
      const double at = i / rate, swing = wave(1, at) * wave(1, at);
      double sample = 0.5 * (0.1 + 0.9 * swing * swing) * wave(60, at);
      runs.process({&sample, 1});
      most = std::max(most, std::fabs(sample));
      deepest = std::max(deepest, runs.place());
      for (std::size_t j = 0; j < kept.size(); ++j) {
        const auto done = vtr::signal_filter::evaluate(steep[j], kept[j], sample);
        kept[j] = done.next;
        sample = done.output;
      }
      if (i > static_cast<int>(rate))
        buzz = std::max(buzz, std::fabs(sample));
    }
    CHECK(deepest > 1.1); // it does move
    CHECK(db(buzz / most) < -165);
  }
}
TEST_CASE("moving: any knob turned while it plays makes no step, through 0 too") {
  constexpr double rate = 48000;
  std::vector<float> sound;
  for (int i = 0; i < 12 * 48000; ++i)
    sound.push_back(static_cast<float>(0.2 * wave(40, i / rate)));
  audio::chain runs{audio::mono(rate), contour::moving{.bass = 0.8}};
  const contour::moving wishes[]{{0.8, 0, 1},   {0.8, 0, -1}, {0.8, 0, 0}, {0.8, 0, 1},
                                 {0.3, 0, 1},   {1, 0, 1},    {1, 0, 0},   {0, 0, 1},
                                 {0.8, 0.5, 1}, {0.8, 0, 0}};
  std::size_t at = 0;
  for (const auto& how : wishes) {
    CHECK(runs.set(how));
    runs.process(std::span(sound).subspan(at, 48000));
    at += 48000;
  }
  runs.process(std::span(sound).subspan(at));
  double most = 0;
  for (std::size_t i = 1; i < sound.size(); ++i)
    most = std::max(most, std::fabs(static_cast<double>(sound[i]) - sound[i - 1]));
  // The note's own largest step at the deepest place, 15.7 dB up, and what closing up adds.
  const double up = std::pow(10, (15.75 + circuit::closing_db) / 20);
  CHECK(most < 0.2 * 2 * vtr::fmath::pi * 40 / rate * up);
  // Two seconds after the last wish the moving filter has stopped: the sound is the enhancer's.
  std::vector<float> plain;
  for (int i = 0; i < 12 * 48000; ++i)
    plain.push_back(static_cast<float>(0.2 * wave(40, i / rate)));
  const auto want = through(plain, rate, contour::orange);
  double off = 0;
  for (std::size_t i = sound.size() - 4800; i < sound.size(); ++i)
    off = std::max(off, std::fabs(static_cast<double>(sound[i]) - want[i]));
  CHECK(off < 1e-6);
}
TEST_CASE("moving: with_less leaves so much less of what needs the room, and nothing at last") {
  const auto same = [](const auto& a, const auto& b) { return a == b; };
  for (const double bass : {0.0, 0.1, 0.4, 0.8, 1.0})
    for (const double treble : {0.0, 0.3, 1.0})
      for (const double movement : {-1.0, 0.0, 0.5, 1.0}) {
        const contour::moving how{bass, treble, movement};
        const double all = contour::room(how).value;
        double before = all;
        for (double less = 0.02; less < all + 2; less += 1.3) {
          const auto left = with_less(how, audio::decibels(less));
          const double is = contour::room(left).value, wanted = std::max(0.0, all - less);
          CHECK(is <= wanted + 0.02 && is >= wanted - 1.5); // more only with both
          if (treble == 0 || bass == 0)
            CHECK(is >= wanted - 0.02);
          CHECK(is <= before + 0.02); // no jump at the beginning, and never back
          CHECK(left.bass <= bass && left.treble <= treble && left.movement * movement >= 0);
          CHECK(std::fabs(left.movement) <= std::fabs(movement));
          CHECK(left.bass == bass || left.movement == 0); // the movement goes first
          if (less >= all)
            CHECK(left.bass == 0 && left.treble == 0);
          before = is;
          if (movement == 0) {
            const auto still = with_less(contour::enhancer{bass, treble}, audio::decibels(less));
            CHECK(still.bass == left.bass && still.treble == left.treble);
          }
        }
      }
  // What needs less room than is left stays as it is.
  CHECK_EQ(with_less(contour::moving{.bass = 0.8, .treble = 0.1}, audio::decibels(3)).treble, 0.1);
  const contour::moving how{.bass = 7, .treble = 0.5};
  CHECK(same(with_less(how, audio::decibels(0)), how));
  CHECK(same(with_less(how, audio::decibels(-1)), how));
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(std::isnan(with_less(contour::moving{.bass = nan}, audio::decibels(1)).bass));
  CHECK(std::isnan(with_less(contour::enhancer{.treble = nan}, audio::decibels(1)).treble));
}
TEST_CASE("moving: with_room it gives way, and the bass comes back after a pause") {
  const contour::moving how{.bass = 0.8, .movement = 1};
  audio::chain sound{audio::mono(48000),
                     audio::with_room(how, audio::gives_way{}, audio::limited_behind{})};
  std::vector<float> block(480);
  double at = 0;
  const auto play = [&](double seconds, double size) {
    double most = 0;
    for (int n = 0; n < seconds * 100; ++n) {
      for (float& sample : block)
        sample = static_cast<float>(size * wave(30, ++at / 48000));
      sound.process(block);
      for (const float sample : block)
        most = std::max(most, std::fabs(static_cast<double>(sample)));
    }
    return most;
  };
  const double all = contour::room(how).value;
  CHECK(play(0.5, 0.9) > 1.2);
  for (int tenth = 0; tenth < 80; ++tenth) { // it still gives way, and the knob goes on moving
    play(0.1, 0.9);
    CHECK(sound.running<0>().effect().place() > 1.1);
  }
  CHECK(play(0.5, 0.9) <= 1.01);
  const auto now = sound.running<0>().now();
  CHECK(now.less.value > 1.5);
  CHECK(std::fabs(now.left.value - all * 2 / 3 - now.less.value) < 0.05); // half and half
  CHECK(now.left.value + now.less.value < all);
  play(3, 0); // the deepest notes ring a little first
  CHECK_EQ(sound.running<0>().now().less.value, 0.0);
}
TEST_CASE("moving: room is the most that a steady tone gets, at every setting") {
  const auto near = [](double one, double two) { return std::fabs(one - two) < 0.06; };
  CHECK(near(contour::room(contour::moving{.bass = 0.6, .movement = 1}).value, 17.6));
  CHECK(near(contour::room(contour::moving{.bass = 0.8, .movement = -1}).value, 19.5));
  CHECK(near(contour::room(contour::moving{.bass = 1, .movement = 1}).value, 18.5));
  for (const double bass : {0.0, 0.1, 0.5, 1.0})
    for (const double treble : {0.0, 1.0}) {
      const contour::moving how{bass, treble, 0};
      CHECK(std::fabs(contour::room(how).value - contour::room({bass, treble}).value) < 1e-9);
      double rings = 0, hits = 0;
      for (const double movement : {0.0, 0.3, 0.6, 1.0}) {
        const double one = contour::room(contour::moving{bass, treble, movement}).value;
        const double other = contour::room(contour::moving{bass, treble, -movement}).value;
        CHECK(one >= rings && other >= hits && other >= one && other <= one + movement);
        rings = one;
        hits = other;
      }
      CHECK_EQ(contour::room_for_any_movement(how).value, hits);
    }
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK_EQ(contour::room(contour::moving{.movement = nan}).value, 0.0);
  CHECK_EQ(contour::room_for_any_movement({.movement = nan}).value, 0.0);
  // Heard, at full scale, softly begun: none goes over.
  for (const double rate : {10000.0, 48000.0})
    for (const double bass : {0.1, 0.3, 0.6, 1.0})
      for (const double movement : {-1.0, 1.0}) {
        const contour::moving how{.bass = bass, .movement = movement};
        double most = 0;
        for (double hz = 12; hz < 100; hz *= 1.12) {
          std::vector<float> tone;
          for (int i = 0; i < static_cast<int>(rate); ++i)
            tone.push_back(
                static_cast<float>(std::min(1.0, i / (0.1 * rate)) * wave(hz, i / rate)));
          audio::chain runs{audio::mono(rate), audio::gain(-contour::room(how)), how};
          runs.process(tone);
          most = std::max(most, highest(tone));
        }
        CHECK(most <= 1.006); // 0.05 dB for the tone's own beginning, which a still knob has too
        CHECK(most > 0.89);   // and the room is not too large by more than 1 dB
      }
}
TEST_CASE("moving: strange samples come out finite, and silence is silence") {
  constexpr float inf = std::numeric_limits<float>::infinity();
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  constexpr float most = std::numeric_limits<float>::max();
  std::vector<float> sound(48000);
  const std::array strange{nan, inf, -inf, most, -most, 1e-45F, 0.0F, 1.0F};
  for (std::size_t i = 0; i < 24000; ++i)
    sound[i] = strange[i * 7 % strange.size()];
  audio::chain runs{audio::mono(48000), contour::moving{.bass = 1, .treble = 1, .movement = 1}};
  CHECK(runs.process(sound) >= 24000 / 8 * 3);
  CHECK(std::ranges::all_of(sound, [](float each) { return std::isfinite(each); }));
  const std::vector<float> silence(48000);
  CHECK(same(through(silence, 48000, contour::moving{.bass = 1, .movement = 1}), silence));
}
TEST_CASE("moving: what cannot be is refused by name, and the old setting goes on") {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const auto made =
      audio::chain_for(vtr::audio_sample::sound(audio::mono(8000), 0.1), contour::moving{});
  REQUIRE(!made);
  CHECK_EQ(std::string_view(describe(made.error())),
           "the moving contour needs 10000 to 192000 samples a second, and this sound has 8000");
  audio::chain runs{audio::mono(48000), contour::moving{.bass = 0.8, .movement = 1}};
  for (const contour::moving& no :
       {contour::moving{.bass = nan}, {.treble = nan}, {.movement = nan}}) {
    const auto refused = runs.set(no);
    REQUIRE(!refused);
    CHECK(refused.error() == audio::error::setting);
  }
  auto sound = blows(48000, 1);
  const auto want = through(sound, 48000, contour::moving{.bass = 0.8, .movement = 1});
  runs.process(sound);
  CHECK(same(sound, want));
  contour::movement_filter<1> alone;
  for (const double rate : {9999.0, 192001.0, nan})
    CHECK(alone.start({}, rate, 1) == std::unexpected(contour::error::invalid_rate));
  CHECK(alone.start({.movement = nan}, 48000, 1) ==
        std::unexpected(contour::error::invalid_control));
}

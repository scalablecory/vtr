// The enhancer: its two knobs in decibels, measured on sound, against the filters of `prepare`.
// What it should sound like is no test's to say.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/signal_filter/section.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
namespace contour = vtr::contour;

namespace {
constexpr double rates[]{10000, 11025, 16000, 22050, 32000, 32001, 44100, 48000, 96000, 192000};

std::vector<float> tone(double rate, double hz, double height, double seconds) {
  std::vector<float> made(static_cast<std::size_t>(rate * seconds));
  for (std::size_t i = 0; i < made.size(); ++i)
    made[i] = static_cast<float>(height *
                                 std::sin(6.283185307179586 * hz * static_cast<double>(i) / rate));
  return made;
}
// The level of a tone in the last second of a sound, 0 dB being full scale.
double level_db(std::span<const float> sound, double rate, double hz) {
  const auto end = sound.last(static_cast<std::size_t>(rate));
  double along = 0, across = 0;
  for (std::size_t i = 0; i < end.size(); ++i) {
    const double at = 6.283185307179586 * hz * static_cast<double>(i) / rate;
    along += static_cast<double>(end[i]) * std::sin(at);
    across += static_cast<double>(end[i]) * std::cos(at);
  }
  return 20 * std::log10(2 * std::hypot(along, across) / static_cast<double>(end.size()));
}
double change_db(double rate, double hz, double height, contour::enhancer how) {
  auto sound = tone(rate, hz, height, 2);
  const double before = level_db(sound, rate, hz);
  audio::chain runs{audio::mono(rate), how};
  runs.process(sound);
  return level_db(sound, rate, hz) - before;
}
bool near(double one, double two, double by) { return std::fabs(one - two) < by; }
} // namespace

TEST_CASE("enhancer: a tone of 60 Hz and one of the treble get their decibels, 1000 Hz none") {
  for (const double rate : {10000.0, 16000.0, 44100.0, 96000.0}) {
    const contour::enhancer how{.bass_db = 3.5, .treble_db = 1.5};
    CHECK(near(change_db(rate, 60, 0.05, how), 3.5, 0.02));
    CHECK(near(change_db(rate, contour::treble_hz(rate), 0.05, how), 1.5, 0.02));
    CHECK(near(change_db(rate, 1000, 0.05, how), 0, 0.01));
  }
}
TEST_CASE("enhancer: the decibels hold over both knobs' ranges at every rate") {
  double worst = 0;
  for (const double rate : rates) {
    const auto ends = contour::range(rate);
    REQUIRE(ends);
    const auto [bass, treble] = *ends;
    CHECK(near(bass.least, -11.7, 0.1) && near(bass.most, 5.5, 0.1));
    CHECK(near(treble.least, 0.47, 0.02) && treble.most > 2.4);
    // Away from the ends, since the other knob moves them.
    for (const double b : {bass.least + 0.4, -5.0, 0.0, 2.0, bass.most - 0.4})
      for (const double part : {0.0, 0.3, 0.7, 1.0}) {
        const double t = treble.least + 1.1 + part * (treble.most - treble.least - 1.2);
        const auto knobs = contour::knobs_for(rate, b, t);
        REQUIRE(knobs);
        const auto made = contour::prepare(rate, *knobs);
        REQUIRE(made);
        const auto db = [&](double hz) {
          return vtr::filter_design::response_db(
              std::span<const vtr::signal_filter::section_coefficients>(*made), rate, hz);
        };
        worst = std::max({worst, std::fabs(db(60) - db(1000) - b),
                          std::fabs(db(contour::treble_hz(rate)) - db(1000) - t)});
      }
  }
  CHECK(worst < 0.01);
}
TEST_CASE("enhancer: a knob that is turned up gives more, evenly") {
  double before_bass = -100, before_treble = -100;
  for (double db = 1.6; db < 5.3; db += 0.2) {
    const auto knobs = contour::knobs_for(48000, db, db);
    REQUIRE(knobs);
    const double bass = change_db(48000, 60, 0.05, {.bass_db = db, .treble_db = 3});
    const double treble = change_db(48000, 16000, 0.05, {.bass_db = 3, .treble_db = db});
    CHECK(bass > before_bass && treble > before_treble);
    if (before_bass > -100)
      CHECK(near(bass - before_bass, 0.2, 0.02) && near(treble - before_treble, 0.2, 0.02));
    before_bass = bass;
    before_treble = treble;
  }
}
TEST_CASE("enhancer: a knob beyond its range stands at its stop") {
  const double inf = std::numeric_limits<double>::infinity();
  for (const double rate : rates) {
    const auto up = contour::knobs_for(rate, 40, 40), end = contour::knobs_for(rate, inf, inf);
    const auto down = contour::knobs_for(rate, -40, -40);
    REQUIRE(up && end && down);
    CHECK_EQ(up->bass, 1.0);
    CHECK(end->bass == up->bass && end->treble == up->treble);
    CHECK_EQ(down->bass, 0.0);
    CHECK_EQ(down->treble, 1.0);
    const auto start = contour::knobs_for(rate, -inf, -inf);
    REQUIRE(start);
    CHECK(start->bass == 0 && start->treble == 1);
    const auto ends = contour::range(rate);
    REQUIRE(ends);
    // As much treble as there is: no other place of the knob gives more.
    const auto treble = [&](double knob) {
      return contour::detail::over_middle(rate, {.treble = knob}, contour::treble_hz(rate));
    };
    for (double knob = 0; knob <= 1; knob += 0.001)
      CHECK(treble(knob) <= ends->treble_db.most + 1e-4);
  }
}
TEST_CASE("enhancer: the formula for a level is what prepare's filters do") {
  for (const double rate : rates)
    for (const double bass : {0.0, 0.003, 0.1, 1.0})
      for (const double treble : {0.0, 0.02, 0.5, 1.0})
        for (const double hz : {contour::bass_hz, 4000.0, contour::treble_hz(rate)}) {
          const auto made = contour::prepare(rate, {bass, treble});
          REQUIRE(made);
          const std::span<const vtr::signal_filter::section_coefficients> all(*made);
          const double wanted = vtr::filter_design::response_db(all, rate, hz) -
                                vtr::filter_design::response_db(all, rate, contour::middle_hz);
          CHECK(near(contour::detail::over_middle(rate, {bass, treble}, hz), wanted, 1e-8));
        }
}
TEST_CASE("enhancer: it is the four filters of prepare, and only louder") {
  const double rate = 48000;
  const auto knobs = contour::knobs_for(rate, 5, 4);
  REQUIRE(knobs);
  const auto made = contour::prepare(rate, *knobs);
  REQUIRE(made);
  const double up = std::pow(
      10, -vtr::filter_design::response_db(
              std::span<const vtr::signal_filter::section_coefficients>(*made), rate, 1000) /
              20);
  auto sound = tone(rate, 220, 0.2, 0.5);
  const auto dry = sound;
  audio::chain runs{audio::mono(rate), contour::enhancer{.bass_db = 5, .treble_db = 4}};
  runs.process(sound);
  std::array<vtr::signal_filter::section_state, 4> kept{};
  double worst = 0;
  for (std::size_t i = 0; i < dry.size(); ++i) {
    double sample = dry[i];
    for (std::size_t section = 0; section < 4; ++section) {
      const auto done = vtr::signal_filter::evaluate((*made)[section], kept[section], sample);
      kept[section] = done.next;
      sample = done.output;
    }
    worst = std::max(worst, std::fabs(sample * up - static_cast<double>(sound[i])));
  }
  CHECK(worst < 1e-7);
}
TEST_CASE("enhancer: its filters alone have its decibels, and refuse what has none") {
  for (const double rate : rates) {
    const auto made = contour::filters_for(rate, {.bass_db = 3.5, .treble_db = 1.7, .hold = true});
    REQUIRE(made);
    const auto db = [&](double hz) {
      return vtr::filter_design::response_db(
          std::span<const vtr::signal_filter::section_coefficients>(*made), rate, hz);
    };
    CHECK(near(db(1000), 0, 1e-9));
    CHECK(near(db(60), 3.5, 0.01) && near(db(contour::treble_hz(rate)), 1.7, 0.01));
  }
  const auto refused = [](double rate, contour::enhancer how, contour::error why) {
    const auto made = contour::filters_for(rate, how);
    return !made && made.error() == why;
  };
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(refused(48000, {.bass_db = nan}, contour::error::invalid_control));
  CHECK(refused(48000, {.treble_db = nan}, contour::error::invalid_control));
  for (const double rate : {9999.0, 192001.0, nan})
    CHECK(refused(rate, {}, contour::error::invalid_rate));
}
TEST_CASE("enhancer: hold turns a loud bass down, and leaves a soft one and the voice") {
  const contour::enhancer open{.bass_db = 5, .treble_db = 4}, held{5, 4, true};
  const double loud = change_db(48000, 60, 0.5, held), soft = change_db(48000, 60, 0.01, held);
  CHECK(near(change_db(48000, 60, 0.5, open), 5, 0.02));
  CHECK(near(soft, 5, 0.02));
  CHECK(loud < 0 && loud > -1.1); // 6 dB less at most
  CHECK(near(change_db(48000, 1000, 0.5, held), 0, 0.02));
  // The same as the band after it in the chain.
  auto one = tone(48000, 60, 0.5, 1), two = one;
  audio::chain inside{audio::mono(48000), held};
  audio::chain after{audio::mono(48000), open, contour::held_bass()};
  inside.process(one);
  after.process(two);
  CHECK(std::memcmp(one.data(), two.data(), one.size() * sizeof(float)) == 0);
}
TEST_CASE("enhancer: turned says how far hold has the bass down, and nothing without it") {
  audio::chain runs{audio::mono(48000), contour::enhancer{.hold = true}};
  auto soft = tone(48000, 60, 0.01, 1), loud = tone(48000, 60, 0.5, 1);
  runs.process(soft);
  CHECK_EQ(runs.turned<contour::enhancer>().value, 0.0);
  runs.process(loud);
  CHECK(near(runs.turned<contour::enhancer>().value, -6, 0.05));
  CHECK(runs.set(contour::enhancer{.hold = false}));
  auto more = tone(48000, 60, 0.5, 2);
  runs.process(more);
  CHECK(near(runs.turned<contour::enhancer>().value, 0, 0.01));
  audio::chain open{audio::mono(48000), contour::enhancer{}};
  loud = tone(48000, 60, 0.5, 1);
  open.process(loud);
  CHECK_EQ(open.turned<contour::enhancer>().value, 0.0);
}
TEST_CASE("enhancer: a knob turns while it plays, without a step, and hold comes and goes") {
  const double rate = 48000;
  auto sound = tone(rate, 60, 0.4, 11);
  const std::span<float> all(sound);
  double own = 0;
  for (std::size_t i = 1; i < 1000; ++i)
    own = std::max(own, std::fabs(static_cast<double>(sound[i]) - sound[i - 1]));
  audio::chain runs{audio::mono(rate), contour::enhancer{.bass_db = 0, .treble_db = 1.6}};
  const contour::enhancer wishes[]{{5, 1.6}, {5, 4, true}, {5, 4}, {-6, 4, true}, {0, 1.6}};
  runs.process(all.first(24000));
  std::size_t at = 24000;
  std::vector<double> levels;
  for (const auto& how : wishes) {
    CHECK(runs.set(how));
    CHECK(runs.set(how));
    runs.process(all.subspan(at, 96000));
    at += 96000;
    levels.push_back(level_db(all.first(at), rate, 60));
  }
  CHECK(levels[1] < levels[0] - 4); // held, by 6 dB at most
  CHECK(levels[2] > levels[1] + 4); // and let go
  runs.process(all.subspan(at));
  double most = 0;
  for (std::size_t i = 24001; i < sound.size(); ++i)
    most = std::max(most, std::fabs(static_cast<double>(sound[i]) - sound[i - 1]));
  CHECK(most < 1.85 * own); // 5 dB are a factor of 1.78
  // Back at the first setting it is the first setting.
  auto fresh = tone(rate, 60, 0.4, 11);
  audio::chain other{audio::mono(rate), contour::enhancer{.bass_db = 0, .treble_db = 1.6}};
  other.process(fresh);
  double off = 0;
  for (std::size_t i = sound.size() - 4800; i < sound.size(); ++i)
    off = std::max(off, std::fabs(static_cast<double>(sound[i]) - fresh[i]));
  CHECK(off < 1e-4);
}
TEST_CASE("enhancer: half the strength is half the way, since its parts add") {
  auto sound = tone(48000, 60, 0.05, 2);
  audio::chain runs{audio::mono(48000), contour::enhancer{.bass_db = 5, .treble_db = 4}};
  runs.set_strength(0);
  const auto dry = sound;
  runs.process(std::span(sound).first(48000));
  CHECK(std::memcmp(sound.data() + 960, dry.data() + 960, 47000 * sizeof(float)) == 0);
  runs.set_strength(0.5);
  runs.process(std::span(sound).subspan(48000));
  const double by = level_db(sound, 48000, 60) - level_db(dry, 48000, 60);
  CHECK(by > 1 && by < 5);
}
TEST_CASE("enhancer: a rate without filters and a knob that is no number are refused by name") {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  for (const double rate : {8000.0, 9999.0, 192001.0}) {
    CHECK(!contour::range(rate));
    CHECK(!contour::knobs_for(rate, 5, 4));
    CHECK(!audio::chain_for(vtr::audio_sample::sound(audio::mono(rate), 0.1), contour::enhancer{}));
  }
  const auto made =
      audio::chain_for(vtr::audio_sample::sound(audio::mono(8000), 0.1), contour::enhancer{});
  REQUIRE(!made);
  CHECK(made.error().why == audio::error::rate);
  CHECK_EQ(std::string_view(describe(made.error())),
           "the contour enhancer needs 10000 to 192000 samples a second, and this sound has "
           "8000");
  CHECK(!contour::knobs_for(48000, nan, 4) && !contour::knobs_for(48000, 5, nan));
  audio::chain runs{audio::stereo(48000), contour::enhancer{}};
  CHECK(!runs.set(contour::enhancer{.bass_db = nan}));
  CHECK(!runs.set(contour::enhancer{.treble_db = nan, .hold = true}));
  CHECK(runs.set(contour::enhancer{.bass_db = 1000}));
}

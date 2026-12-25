// The player: what is heard at every moment of a fade, and that nothing jumps.
#include "signals.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <span>
#include <utility>
#include <vector>
#include <vtr/audio/player.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using vtr::audio_sample::sound;

namespace {
constexpr double rate = 1000; // so that a fade of 0.1 s is 100 frames
constexpr std::size_t shortest = 10;

// A mono sound that is `value` everywhere.
sound steady(float value, std::size_t frames = 5000) {
  sound made;
  made.rate = rate;
  made.samples.assign(frames, value);
  return made;
}
sound tone(double hz, double phase, std::size_t frames = 5000, double at = rate) {
  sound made;
  made.rate = at;
  made.samples.resize(frames);
  for (std::size_t i = 0; i < frames; ++i)
    made.samples[i] = static_cast<float>(
        0.5 * std::sin(6.283185307179586 * hz * static_cast<double>(i) / at + phase));
  return made;
}
template <unsigned Room>
std::vector<float> next(audio::player<Room>& from, std::size_t frames) {
  std::vector<float> block(frames * from.form().channels, 9.0f);
  from.fill(block);
  return block;
}
bool near(double one, double two, double by = 1e-6) { return std::fabs(one - two) <= by; }
template <class T>
concept can_play = requires(audio::player<1>& to, T&& what) { to.play(std::forward<T>(what)); };
} // namespace

TEST_CASE("player: a sound begins at once as it was recorded, and ends after its last sample") {
  const auto drum = tone(50, 0, 40);
  audio::player to(audio::mono(rate));
  CHECK(!to.playing());
  CHECK(next(to, 5) == std::vector<float>(5, 0.0f));
  CHECK(to.play(drum));
  CHECK(to.playing());
  auto heard = next(to, 39);
  CHECK(to.playing());
  heard.push_back(next(to, 1)[0]);
  CHECK(!to.playing());
  CHECK(heard == drum.samples);
  CHECK(next(to, 5) == std::vector<float>(5, 0.0f));
}
TEST_CASE("player: a sound that does not begin near silence comes in 10 ms") {
  const auto loud = steady(0.5f), soft = steady(0.009f);
  audio::player to(audio::mono(rate));
  CHECK(to.play(loud));
  const auto heard = next(to, 20);
  CHECK(heard[0] > 0 && heard[0] < 0.1f);
  CHECK(heard[shortest - 2] < 0.5f);
  CHECK_EQ(heard[shortest - 1], 0.5f);
  audio::player other(audio::mono(rate));
  CHECK(other.play(soft));
  CHECK_EQ(next(other, 1)[0], 0.009f);
}
TEST_CASE("player: again starts from the front, without a fade at the seam") {
  const auto loop = tone(50, 0, 33);
  audio::player to(audio::mono(rate));
  CHECK(to.play(loop, {.again = true}));
  const auto heard = next(to, 100);
  bool same = true;
  for (std::size_t i = 0; i < heard.size(); ++i)
    same = same && heard[i] == loop.samples[i % 33];
  CHECK(same);
  CHECK(to.playing());
}
TEST_CASE("player: play over another sound takes that one away in 10 ms") {
  const auto old = steady(0.5f);
  auto drum = steady(0.25f);
  drum.samples[0] = 0;
  audio::player to(audio::mono(rate));
  CHECK(to.play(old));
  next(to, 100);
  CHECK(to.play(drum));
  const auto heard = next(to, 20);
  CHECK(heard[0] > 0.49f && heard[0] < 0.5f); // the drum has begun, and is silent there
  for (std::size_t i = 1; i < shortest; ++i) {
    const double gone = std::cos(1.5707963267948966 * static_cast<double>(i + 1) / shortest);
    CHECK(near(heard[i], 0.25 + 0.5 * gone));
  }
  CHECK_EQ(heard[shortest - 1], 0.25f);
}
TEST_CASE("player: at every place of a fade the powers of both sounds add up to one") {
  // The left channel has only the old sound, and the right one only the new.
  sound left(audio::stereo(rate), 3), right(audio::stereo(rate), 3);
  for (std::size_t i = 0; i < left.samples.size(); i += 2)
    left.samples[i] = right.samples[i + 1] = 1;
  audio::player to(audio::stereo(rate));
  CHECK(to.play(left));
  next(to, 100);
  CHECK(to.fade_to(right, audio::duration(0.4)));
  const auto heard = next(to, 500);
  double before = 1;
  for (std::size_t i = 0; i < 500; ++i) {
    const double old = heard[2 * i], fresh = heard[2 * i + 1];
    CHECK(near(old * old + fresh * fresh, 1));
    CHECK(old <= before);
    before = old;
  }
  CHECK(near(heard[2 * 199], heard[2 * 199 + 1])); // half way, both alike
  CHECK_EQ(heard[2 * 398] > 0, true);
  CHECK_EQ(heard[2 * 399], 0.0f);
  CHECK_EQ(heard[2 * 399 + 1], 1.0f);
}
TEST_CASE("player: a press at any place of a fade makes no larger step than the sounds do") {
  // Three sounds of one level and pitch; a second fade, a play or a stop at each place.
  const auto one = tone(20, 0), two = tone(20, 1), three = tone(20, 2.5);
  // Every sound's own largest step, and with fades of 40 frames the most their levels add.
  const double own = signals::step(one.samples), most = 1.9 * own + 3 * 0.5 * 1.571 / 40;
  double worst = 0;
  for (int press = 0; press < 2; ++press)
    for (std::size_t at = 0; at <= 45; ++at) {
      audio::player to(audio::mono(rate));
      CHECK(to.play(one));
      auto heard = next(to, 50);
      CHECK(to.fade_to(two, audio::duration(0.04)));
      std::ranges::copy(next(to, at), std::back_inserter(heard));
      if (press == 0)
        CHECK(to.fade_to(three, audio::duration(0.04)));
      else
        to.stop(audio::duration(0.04));
      std::ranges::copy(next(to, 100), std::back_inserter(heard));
      worst = std::max(worst, signals::step(heard));
      CHECK_EQ(to.playing(), press == 0);
    }
  CHECK(worst < most);
  CHECK(worst > own); // the fades are in what was measured
}
TEST_CASE("player: stop during a fade takes away what is heard, in the mixture that it has") {
  sound left(audio::stereo(rate), 3), right(audio::stereo(rate), 3);
  for (std::size_t i = 0; i < left.samples.size(); i += 2)
    left.samples[i] = right.samples[i + 1] = 1;
  audio::player to(audio::stereo(rate));
  CHECK(to.play(left));
  next(to, 100);
  CHECK(to.fade_to(right, audio::duration(0.1)));
  const auto before = next(to, 30);
  const double ratio = before[59] / before[58];
  to.stop(audio::duration(0.2));
  const auto heard = next(to, 199);
  for (std::size_t i = 0; i < 190; ++i)
    CHECK(near(heard[2 * i + 1] / heard[2 * i], ratio, 1e-4));
  CHECK(to.playing());
  next(to, 1);
  CHECK(!to.playing());
}
TEST_CASE("player: with four sounds heard the next one waits, and the last wish wins") {
  const auto one = steady(0.1f), two = steady(0.2f), last = steady(0.4f);
  audio::player to(audio::mono(rate));
  CHECK(to.play(one));
  next(to, 100);
  for (int i = 0; i < 3; ++i) {
    CHECK(to.fade_to(one, audio::duration(0.1)));
    next(to, 10);
  }
  CHECK(to.fade_to(two, audio::duration(0.05))); // no room: it waits, and is replaced
  next(to, 10);
  CHECK(to.fade_to(last, audio::duration(0.05)));
  // The three that go began to at the last fade, 80 frames before their end.
  const auto waiting = next(to, 79);
  CHECK(waiting.back() < 0.2f);
  next(to, 60);
  CHECK_EQ(next(to, 1)[0], 0.4f);
}
TEST_CASE("player: play with four sounds heard is heard after 10 ms, and stop forgets a wish") {
  const auto one = steady(0.1f), last = steady(0.005f);
  for (const bool stops : {false, true}) {
    audio::player to(audio::mono(rate));
    CHECK(to.play(one));
    next(to, 100);
    for (int i = 0; i < 3; ++i) {
      CHECK(to.fade_to(one, audio::duration(1.0)));
      next(to, 10);
    }
    CHECK(to.play(last));
    if (stops)
      to.stop();
    next(to, shortest + 1);
    CHECK_EQ(next(to, 1)[0], stops ? 0.0f : 0.005f);
    CHECK_EQ(to.playing(), !stops);
  }
}
TEST_CASE("player: an empty sound has ended at once, over and over too") {
  const sound empty(audio::mono(rate), 0);
  const auto one = steady(0.1f);
  audio::player to(audio::mono(rate));
  CHECK(to.play(empty));
  CHECK(!to.playing());
  CHECK(to.play(empty, {.again = true}));
  CHECK(!to.playing());
  CHECK(to.play(one));
  next(to, 50);
  CHECK(to.fade_to(empty, audio::duration(0.1), {.again = true})); // a fade to silence
  CHECK(next(to, 99).back() > 0);
  next(to, 1);
  CHECK(!to.playing());
}
TEST_CASE("player: a mono sound goes to every loudspeaker, and what does not fit is refused") {
  const auto one = steady(0.005f);
  audio::player to(audio::layout<6>{rate, 3});
  CHECK(to.play(one));
  CHECK(next(to, 1) == std::vector<float>(3, 0.005f));
  const auto wave = tone(50, 0);
  audio::player pair(audio::stereo(rate));
  CHECK(pair.play(wave));
  const auto both = next(pair, 10);
  for (std::size_t i = 0; i < 10; ++i) {
    CHECK_EQ(both[2 * i], wave.samples[i]);
    CHECK_EQ(both[2 * i + 1], wave.samples[i]);
  }

  using audio::error;
  const auto no = [](error why) { return std::expected<void, error>(std::unexpected(why)); };
  const sound two(audio::stereo(rate), 0.1);
  auto odd = sound(audio::layout<3>{rate, 3}, 0.1);
  odd.samples.pop_back();
  auto nothing = one;
  nothing.channels = 0;
  auto faster = one;
  faster.rate = 2 * rate;
  CHECK(to.play(two) == no(error::other_channels));
  CHECK(to.play(nothing) == no(error::other_channels));
  CHECK(to.play(odd) == no(error::partial_frame));
  CHECK(to.fade_to(faster, audio::duration(1.0)) == no(error::other_rate));
  faster.rate = std::numeric_limits<double>::quiet_NaN();
  CHECK(to.play(faster) == no(error::other_rate));
  CHECK(next(to, 1) == std::vector<float>(3, 0.005f)); // the first one goes on
  audio::player mono(audio::mono(rate));
  CHECK(mono.play(two) == no(error::other_channels));
}
TEST_CASE("player: a time that is no fade is the shortest, and the longest is an hour") {
  const auto one = steady(0.5f, 10);
  for (const double seconds : {-1.0, 0.0, std::numeric_limits<double>::quiet_NaN()}) {
    audio::player to(audio::mono(rate));
    CHECK(to.play(one, {.again = true}));
    next(to, 50);
    to.stop(audio::duration(seconds));
    next(to, shortest - 1);
    CHECK(to.playing());
    next(to, 1);
    CHECK(!to.playing());
  }
  audio::player to(audio::mono(1));
  sound slow = one;
  slow.rate = 1;
  CHECK(to.play(slow, {.again = true}));
  next(to, 5);
  to.stop(audio::duration(std::numeric_limits<double>::infinity()));
  next(to, 3599);
  CHECK(to.playing());
  next(to, 1);
  CHECK(!to.playing());
}
TEST_CASE("player: the same presses give the same samples in blocks of any size") {
  const auto one = tone(20, 0, 77), two = tone(33, 1, 500);
  std::vector<std::vector<float>> heard;
  for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{350}}) {
    audio::player to(audio::mono(rate));
    auto& all = heard.emplace_back();
    const auto listen = [&](std::size_t frames) {
      while (frames > 0) {
        const std::size_t now = std::min(frames, piece);
        std::ranges::copy(next(to, now), std::back_inserter(all));
        frames -= now;
      }
    };
    CHECK(to.play(one, {.again = true}));
    listen(350);
    for (int i = 0; i < 5; ++i) {
      CHECK(to.fade_to(i % 2 == 0 ? two : one, audio::duration(0.123), {.again = true}));
      listen(35);
    }
    listen(350);
    to.stop(audio::duration(0.3));
    listen(350);
  }
  CHECK(heard[0] == heard[1]);
  CHECK(heard[0] == heard[2]);
}
TEST_CASE("player: a sample that is no number is silence, and counted") {
  auto broken = steady(0.005f, 100);
  broken.samples[3] = std::numeric_limits<float>::quiet_NaN();
  broken.samples[5] = -std::numeric_limits<float>::infinity();
  audio::player to(audio::stereo(rate));
  CHECK(to.play(broken));
  std::array<float, 20> block{};
  CHECK_EQ(to.fill(block), 4u); // two, in both loudspeakers
  CHECK_EQ(block[6], 0.0f);
  CHECK_EQ(block[11], 0.0f);
  CHECK_EQ(block[12], 0.005f);
}
TEST_CASE("player: its calls are noexcept, a temporary sound and a wrong form do not pass") {
  audio::player<2> to(audio::stereo(rate));
  const auto one = steady(0.1f);
  static_assert(noexcept(to.play(one)) && noexcept(to.fade_to(one, audio::duration(1.0))) &&
                noexcept(to.stop()) && noexcept(to.fill({})) && noexcept(to.playing()));
  CHECK(can_play<const sound&> && can_play<sound&>);
  CHECK(!can_play<sound> && !can_play<const sound>);
  std::array<float, 3> odd{};
  CHECK(vtr::testing::panics([&] { to.fill(odd); }));

  const auto refused = [](double hz, unsigned channels) {
    try {
      const audio::player<2> made(audio::layout<2>{hz, channels});
    } catch (const vtr::invalid_argument& why) {
      return why.is(audio::error::rate) ? 1 : why.is(audio::error::channels) ? 2 : 3;
    }
    return 0;
  };
  CHECK_EQ(refused(0, 1), 1);
  CHECK_EQ(refused(std::numeric_limits<double>::quiet_NaN(), 1), 1);
  CHECK_EQ(refused(rate, 0), 2);
  CHECK_EQ(refused(rate, 3), 2);
  CHECK_EQ(refused(rate, 2), 0);
}

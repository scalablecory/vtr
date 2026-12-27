// An effect at work, on one thread (vtr/audio_effect/running.hpp).
#include "fixture.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <string_view>
#include <vtr/testing/testing.hpp>

using namespace audio_effect_test;
namespace fx = vtr::audio_effect;

namespace {
constexpr audio::form stereo{48000, 2};
constexpr std::size_t second = 2 * 48000; // samples

template <class Effect>
std::vector<float> played(fx::running<Effect>& effect, std::vector<float> sound,
                          std::size_t block = 960) {
  for (std::size_t at = 0; at < sound.size(); at += block)
    effect.process(std::span(sound).subspan(at, std::min(block, sound.size() - at)));
  return sound;
}
bool same_end(const std::vector<float>& a, const std::vector<float>& b, std::size_t samples) {
  return std::equal(a.end() - static_cast<std::ptrdiff_t>(samples), a.end(),
                    b.end() - static_cast<std::ptrdiff_t>(samples));
}
bool no_memory(const auto& call) {
  try {
    call();
  } catch (const std::bad_alloc&) {
    return true;
  }
  return false;
}
// Throws when its knob says so, as an effect whose page allocates may.
struct fragile {
  static constexpr fx::about about{
      .id = "00000000-0000-0000-0000-000000000002", .name = "Fragile", .maker = "Tests"};
  double louder = 0;
  bool breaks = false;
  static constexpr auto knobs =
      fx::knobs(&fragile::louder, "louder", 0, 12, &fragile::breaks, "breaks");
  auto effects() const {
    if (breaks)
      throw std::bad_alloc();
    return std::tuple{audio::gain(audio::decibels(louder))};
  }
};
// A function of its own beside a knob: nothing is in it that a knob could change.
struct bent {
  static constexpr fx::about about{
      .id = "00000000-0000-0000-0000-000000000003", .name = "Bent", .maker = "Tests"};
  double louder = 0;
  static constexpr auto knobs = fx::knobs(&bent::louder, "louder", 0, 12);
  auto effects() const {
    return std::tuple{[](double x) noexcept { return x * x * x; },
                      audio::gain(audio::decibels(louder))};
  }
};
} // namespace

TEST_CASE("running: blocks of every size give the bits of the chain itself") {
  const auto in = noise(8 * 2048);
  auto want = in;
  audio::chain itself{audio::stereo(48000), audio::high_pass(200_Hz), audio::gain(6_dB)};
  itself.process(want);
  for (const std::size_t frames : {1, 2, 63, 64, 65, 441, 480, 2048}) {
    fx::running<tint> effect(stereo);
    REQUIRE(effect.refused() == nullptr);
    CHECK(played(effect, in, 2 * frames) == want);
  }
}

TEST_CASE("running: a sound that the effect cannot take passes through, with the reason") {
  for (const audio::form like :
       {audio::form{48000, 9}, audio::form{0, 2}, audio::form{48000, 0}, audio::form{150, 2}}) {
    fx::running<tint> effect(like);
    REQUIRE(effect.refused() != nullptr);
    CHECK_EQ(effect.delay(), 0u);
    const auto in = noise(720);
    CHECK(played(effect, in, 90) == in);
    CHECK(effect.turn({}).has_value());
    CHECK(played(effect, in, 90) == in);
    auto silence = in;
    CHECK(effect.process(silence, true));
    CHECK_EQ(peak(silence), 0.0F);
  }
  fx::running<held> fast({384000, 2});
  REQUIRE(fast.refused() != nullptr);
  CHECK(std::string_view(describe(*fast.refused())).find("limiter needs 10000 to 192000") !=
        std::string_view::npos);
}

TEST_CASE("running: a knob that is turned ends in the sound of an effect that began there") {
  const auto in = noise(4 * second);
  const fx::positions<tint> to{.knobs = {.louder = -6, .thin = true, .at = 900}};
  fx::running<tint> effect(stereo), other(stereo, to);
  (void)played(effect, noise(second));
  CHECK(!effect.turn(to));
  const auto got = played(effect, in), want = played(other, in);
  for (std::size_t i = in.size() - 960; i < in.size(); ++i)
    CHECK(std::abs(got[i] - want[i]) < 1e-3F);
  // It got there without a jump: nothing is louder than the two settings are.
  CHECK(peak(got) < 1.5F);
}

TEST_CASE("running: strength 0 is the sound as it came, and a half is the half of each") {
  const auto in = noise(second);
  fx::running<tint> none(stereo, {.strength = 0});
  CHECK(played(none, in) == in); // from the first sample on
  fx::running<tint> all(stereo), half(stereo, {.strength = 0.5});
  const auto wet = played(all, in), mixed = played(half, in);
  for (std::size_t i = 0; i < in.size(); ++i)
    CHECK(std::abs(mixed[i] - (in[i] + wet[i]) / 2) < 1e-6F);
}

TEST_CASE("running: off is the sound as it came, and on again is as strong as before") {
  const auto in = noise(second);
  fx::running<tint> effect(stereo, {.strength = 0.5}), steady(stereo, {.strength = 0.5});
  CHECK(!effect.turn({.strength = 0.5, .on = false}));
  CHECK(same_end(played(effect, in), in, second - 9600));
  (void)played(steady, in);
  CHECK(!effect.turn({.strength = 0.5, .on = true}));
  const auto got = played(effect, in), want = played(steady, in);
  CHECK(same_end(got, want, second - 9600));
  CHECK(!same_end(got, in, second - 9600));
}

TEST_CASE("running: an effect that begins switched off is not heard for a moment") {
  for (const double rate : {1000.0, 48000.0, 192000.0})
    for (const unsigned channels : {1u, 8u}) {
      const auto in = noise(channels * 512);
      fx::running<tint> effect({rate * 5, channels}, {.on = false});
      REQUIRE(effect.refused() == nullptr);
      CHECK(played(effect, in, channels * 512) == in);
    }
}

TEST_CASE("running: the delay stays when the effect is off, and is the sound's too") {
  fx::running<held> effect(stereo, {.on = false});
  const std::size_t late = effect.delay();
  CHECK_EQ(late, 88u);
  const auto in = noise(second, 0.9F);
  const auto out = played(effect, in);
  CHECK(std::equal(out.begin() + 2 * 88, out.end(), in.begin()));
  CHECK_EQ(peak(std::span(out).first(2 * 88)), 0.0F);
}

TEST_CASE("running: silence ends when the last sound is out of a delay, not before") {
  fx::running<held> effect(stereo, {.knobs = {.ceiling = 0}});
  std::vector<float> block(2 * 32);
  CHECK(effect.process(block, true)); // nothing has played yet
  block[0] = 0.5F;                    // one sample, and then nothing
  CHECK(!effect.process(block));
  bool heard = false;
  unsigned blocks = 0;
  for (; blocks < 100; ++blocks) {
    std::ranges::fill(block, 7.0F); // what is in a silent block does not count
    const bool silent = effect.process(block, true);
    heard = heard || peak(block) > 0.4F;
    CHECK(peak(block) < 0.51F);
    if (silent)
      break;
    CHECK(blocks < 3);
  }
  CHECK(heard);
  CHECK_EQ(blocks, 2u); // 96 frames, the first that are more than 88
}

TEST_CASE("running: a tail is heard in silence until nothing of it is left") {
  fx::running<tint> effect(stereo);
  (void)played(effect, noise(second));
  std::vector<float> block(960, 1.0F);
  CHECK(!effect.process(block, true));
  CHECK(peak(block) > 0);
  unsigned blocks = 1;
  while (!effect.process(block, true) && blocks < 10000)
    ++blocks;
  CHECK(blocks > 1);
  CHECK(blocks < 10000);
  CHECK_EQ(peak(block), 0.0F);
  // Zeros that are played are not silence that is told: the block is not reported so.
  CHECK(!effect.process(block, false));
}

TEST_CASE("running: what the chain cannot have changes nothing, and says why") {
  // 100 Hz is the lowest stop: at a rate of 150 even that is too high, but at 1500 only 900 is.
  fx::running<tint> effect({1500, 2}), steady({1500, 2});
  REQUIRE(effect.refused() == nullptr);
  const auto no = effect.turn({.knobs = {.louder = -12, .at = 900}});
  REQUIRE(no.has_value());
  CHECK(no->why == audio::error::pitch);
  const auto in = noise(9600);
  CHECK(played(effect, in) == played(steady, in));
}

TEST_CASE("running: an effect that throws while a knob is turned plays on as it was") {
  fx::running<fragile> effect(stereo), steady(stereo);
  fx::positions<fragile> to{.knobs = {.louder = 12, .breaks = true}};
  CHECK(no_memory([&] { (void)effect.turn(to); }));
  const auto in = noise(9600);
  CHECK(played(effect, in) == played(steady, in));
  CHECK(no_memory([&] { fx::running<fragile> never(stereo, to); }));
  to.knobs.breaks = false;
  CHECK(!effect.turn(to));
  CHECK(peak(played(effect, in)) > 1.5F);
}

TEST_CASE("running: a sample far beyond any sound is silence, and all below it plays as it is") {
  constexpr float most = fx::running<tint>::loudest;
  const float beyond = std::nextafter(most, 100.0F);
  auto in = noise(9600);
  in[100] = most;
  in[101] = -most;
  auto want = in, got = in;
  audio::chain itself{audio::stereo(48000), audio::high_pass(200_Hz), audio::gain(6_dB)};
  itself.process(want);
  fx::running<tint> plain(stereo);
  CHECK(played(plain, got) == want); // bit for bit, also far above full scale
  // What is beyond it, and what is no number.
  for (const float bad : {beyond, -beyond, 1e30F, std::numeric_limits<float>::infinity(),
                          std::numeric_limits<float>::quiet_NaN()}) {
    auto hit = in, clean = in;
    hit[2000] = bad;
    clean[2000] = 0;
    fx::running<tint> one(stereo), other(stereo);
    CHECK(played(one, hit) == played(other, clean));
  }
}

namespace {
// Counts its chains, and beside it stands a knob.
struct counts_starts {
  static inline int starts = 0;
  void start(double, unsigned) noexcept { ++starts; }
  void process(std::span<double>) noexcept {}
};
struct counted {
  static constexpr fx::about about{
      .id = "00000000-0000-0000-0000-000000000004", .name = "Counted", .maker = "Tests"};
  double louder = 0;
  static constexpr auto knobs = fx::knobs(&counted::louder, "louder", 0, 12);
  auto effects() const { return std::tuple{audio::gain(audio::decibels(louder)), counts_starts{}}; }
};
} // namespace

TEST_CASE("running: only a knob that moves is tried on a chain of its own, not the strength") {
  fx::running<counted> effect(stereo);
  const int first = counts_starts::starts;
  CHECK(!effect.turn({.strength = 0.5}));
  CHECK(!effect.turn({.on = false}));
  CHECK_EQ(counts_starts::starts, first); // so it needs no memory
  std::vector<float> block(9600, 0.25F);
  effect.process(block);
  CHECK_EQ(block.back(), 0.25F);
  CHECK(!effect.turn({.knobs = {.louder = 6}, .on = false}));
  CHECK_EQ(counts_starts::starts, first + 1);
  CHECK(!effect.turn({.knobs = {.louder = 6}}));
  CHECK_EQ(counts_starts::starts, first + 1);
  std::ranges::fill(block, 0.25F);
  effect.process(block);
  CHECK(std::abs(block.back() - 0.25F * 1.9953F) < 1e-3F);
}

TEST_CASE("running: it tells the room of now, also behind another part, and what was needed") {
  constexpr audio::form small{8000, 2};
  // A deep tone that needs `more` dB of room under 9 dB of bass.
  const auto deep = [](double seconds, double more) {
    std::vector<float> made(static_cast<std::size_t>(seconds * 8000) * 2);
    const double size = std::pow(10, (more - 9) / 20);
    for (std::size_t i = 0; i < made.size(); ++i)
      made[i] = static_cast<float>(size * std::sin(6.283185307179586 * 40 / 8000 * double(i / 2)));
    return made;
  };
  const auto near = [](audio::decibels is, double wanted) {
    return std::fabs(is.value - wanted) < 0.1;
  };
  fx::positions<roomy> at{.knobs = {.room = audio::way::gives_way}};
  std::optional<audio::decibels> kept;
  {
    fx::running<roomy> effect(small, at);
    auto now = effect.room();
    REQUIRE(now.has_value());
    CHECK(near(now->left, 6) && now->less.value == 0 && !now->needed);
    played(effect, deep(10, 8), 160); // 2 dB over: half from all, half from the bass
    now = effect.room();
    CHECK(near(now->left, 7) && near(now->less, 1) && !now->needed);
    at.knobs.room = audio::way::remembers; // no minute was heard, so it begins with all
    CHECK(!effect.turn(at));
    CHECK(near(effect.room()->left, 7)); // until the next block
    played(effect, deep(60, 5), 160);
    now = effect.room();
    CHECK(near(now->left, 9) && now->less.value == 0);
    REQUIRE(now->needed.has_value());
    CHECK(near(*now->needed, 8));
    kept = now->needed;
  }
  fx::running<roomy> later(small, at, kept);
  REQUIRE(later.room().has_value());
  CHECK(near(later.room()->left, 9)); // 8 and 1
  kept = audio::decibels(3);
  fx::running<roomy> louder(small, at, kept);
  CHECK(near(louder.room()->left, 4) && near(*louder.room()->needed, 3));
  // An effect that leaves no room by itself has none to tell, nor has one that is refused.
  CHECK(!fx::running<tint>(small).room().has_value());
  CHECK(!fx::running<roomy>({8000, 9}).room().has_value());
}

TEST_CASE("running: a function of the program's own runs between parts that are turned") {
  fx::running<bent> effect(stereo);
  std::vector<float> block(9600, 0.5F);
  effect.process(block);
  CHECK_EQ(block.back(), 0.125F);
  CHECK(!effect.turn({.knobs = {.louder = 12}}));
  std::ranges::fill(block, 0.5F);
  effect.process(block);
  CHECK(std::abs(block.back() - 0.125F * 3.98107F) < 1e-4F);
}

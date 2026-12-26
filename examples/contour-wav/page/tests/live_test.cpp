// The page's player: what it gives is the chain's sound, the middle stays where it was, nothing is
// cut off, and the switch and the knobs make no click. And the chart against real tones.
#include "../live.hpp"
#include "memory_file.hpp"
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <vtr/core/crc32.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using wav_app::curve;
using wav_app::knobs;
using wav_app::live;
using wav_app::voice;
constexpr std::size_t block = live::block;

double db(double factor) { return 20 * std::log10(factor); }
double factor(double decibels) { return std::pow(10, decibels / 20); }
constexpr knobs set_to(double strength, double bass, double treble, bool hold = false) {
  return {.strength = strength, .enhancer = {.bass_db = bass, .treble_db = treble, .hold = hold}};
}

// A player and the memory that it needs.
class owned {
public:
  owned(double rate, unsigned count, const knobs& how)
      : memory_(live::memory_for(rate, count)), player_(live::of(rate, count, how, memory_)) {}
  explicit operator bool() const { return player_.has_value(); }
  live& operator*() { return *player_; }
  live* operator->() { return &*player_; }

private:
  std::vector<float> memory_; // of exactly the size, so that ASan sees what is beyond it
  std::optional<live> player_;
};
owned player_of(double rate, unsigned count, const knobs& how) { return {rate, count, how}; }

// Each channel of a sound by itself, whole blocks of it.
using channels = std::vector<std::vector<float>>;

// The deep square wave under noise of sounds.js, `height` times as high as there.
channels song(double rate, unsigned count, std::size_t blocks, double height) {
  channels made(count, std::vector<float>(blocks * block));
  std::uint32_t seed = 1;
  const auto half = static_cast<std::size_t>(rate / 120);
  for (std::size_t i = 0; i < blocks * block; ++i)
    for (auto& channel : made) {
      seed = seed * 1664525 + 1013904223;
      const int sample = (i / half % 2 ? 20000 : -20000) + static_cast<int>(seed >> 19) - 4096;
      channel[i] = static_cast<float>(sample * height / 32768);
    }
  return made;
}
channels tone(double rate, std::size_t blocks, double hz, double height) {
  channels made(1, std::vector<float>(blocks * block));
  for (std::size_t i = 0; i < made[0].size(); ++i)
    made[0][i] = static_cast<float>(
        height * std::sin(6.283185307179586 * hz * static_cast<double>(i) / rate));
  return made;
}
// All of it through the player; `before(n)` is called before block `n`.
channels play(live& player, channels sound, const std::function<void(std::size_t)>& before = {}) {
  for (std::size_t n = 0; n < sound[0].size() / block; ++n) {
    if (before)
      before(n);
    std::array<live::sound, 2> parts;
    for (std::size_t c = 0; c < sound.size(); ++c)
      parts[c] = std::span(sound[c]).subspan(n * block, block);
    player.process(std::span<const live::sound>(parts).first(sound.size()));
  }
  return sound;
}
double highest(const channels& sound) {
  double peak = 0;
  for (const auto& channel : sound)
    for (const float sample : channel)
      peak = std::max(peak, std::fabs(static_cast<double>(sample)));
  return peak;
}
// How high a tone of `hz` is in the last `blocks` of a sound, whatever else is there.
double height(const channels& sound, double rate, double hz, std::size_t blocks) {
  double a = 0, b = 0, all = 0;
  for (std::size_t i = sound[0].size() - blocks * block; i < sound[0].size(); ++i) {
    const double turn = 6.283185307179586 * hz * static_cast<double>(i) / rate;
    const double window = // as if it were not cut out: other tones do not leak in
        0.5 - 0.5 * std::cos(6.283185307179586 *
                             static_cast<double>(i - (sound[0].size() - blocks * block)) /
                             static_cast<double>(blocks * block));
    a += window * static_cast<double>(sound[0][i]) * std::sin(turn);
    b += window * static_cast<double>(sound[0][i]) * std::cos(turn);
    all += window;
  }
  return 2 * std::sqrt(a * a + b * b) / all;
}
constexpr double rates[]{10000, 11025, 22050, 32000, 44100, 48000, 88200, 96000, 192000};
constexpr double strengths[]{0, 0.1, 0.25, 0.5, 0.75, 0.9, 1};
} // namespace

TEST_CASE("curve: the middle stays as loud as it was, wherever the knobs are") {
  double most = 0, least = 9, off = 0;
  for (const double rate : rates)
    for (const double strength : strengths)
      for (double bass = -12; bass <= 6; bass += 1.5)
        for (double treble = 0; treble <= 7.5; treble += 1.5) {
          const auto shape = curve::of(rate, set_to(strength, bass, treble));
          REQUIRE(shape);
          most = std::max(most, shape->level());
          least = std::min(least, shape->level());
          for (const double held : {0.0, -3.0, -6.0})
            off = std::max(off, std::fabs(shape->db(1000, held)));
        }
  std::printf("the middle is off by %.3f dB at most; without the level by %.2f to %.2f dB\n", off,
              -db(most), -db(least));
  CHECK(off < 0.1);
  CHECK(least > 0.999); // what is missing in the middle is never too much
}

TEST_CASE("live: a tone of 1000 Hz is as loud with Contour as without, in the sound itself") {
  double off = 0;
  for (const double rate : rates)
    for (const double strength : {0.3, 0.5, 1.0})
      for (const auto& [bass, treble] : {std::pair{5.0, 4.0}, {-11.7, 0.5}, {5.5, 7.2}})
        for (const bool hold : {false, true}) {
          const knobs how = set_to(strength, bass, treble, hold);
          const std::size_t blocks = static_cast<std::size_t>(rate / block);
          auto sound = tone(rate, blocks, 1000, 0.05);
          const auto loud_bass = tone(rate, blocks, 60, 0.4); // so that `hold` has work
          for (std::size_t i = 0; i < sound[0].size(); ++i)
            sound[0][i] += loud_bass[0][i];
          auto with = player_of(rate, 1, how), without = player_of(rate, 1, how);
          REQUIRE(with && without);
          without->hear(voice::original);
          const auto heard = play(*with, sound), as_it_is = play(*without, sound);
          CHECK_EQ(hold, with->held_db() < -2);
          auto boost = player_of(rate, 1, how);
          REQUIRE(boost);
          boost->hear(voice::boost);
          for (const auto& one : {heard, play(*boost, sound)})
            off = std::max(off, std::fabs(db(height(one, rate, 1000, blocks / 2) /
                                             height(as_it_is, rate, 1000, blocks / 2))));
        }
  std::printf("in the sound it is off by %.3f dB at most\n", off);
  CHECK(off < 0.1);
}

TEST_CASE("curve: it says what the player does to a tone, held back or not") {
  for (const double rate : {44100.0, 192000.0})
    for (const double strength : {0.4, 1.0})
      for (const double hz : {40.0, 60.0, 250.0, 3000.0, 15000.0})
        for (const double loud : {0.01, 0.4}) {
          const knobs how = set_to(strength, 5, 4, true);
          auto player = player_of(rate, 1, how);
          const auto shape = curve::of(rate, how);
          REQUIRE(player && shape);
          const std::size_t blocks = static_cast<std::size_t>(rate / block);
          const auto heard = play(*player, tone(rate, blocks, hz, loud));
          const double got = db(height(heard, rate, hz, blocks / 3) / loud);
          CHECK_EQ(player->room_db(), 0.0);
          CHECK(std::fabs(got - shape->db(hz, player->held_db())) < 0.05);
        }
}

TEST_CASE("curve: the top slides deeper as the bass knob goes up, and none is there far down") {
  double last = 300;
  for (double bass = 0; bass <= 5.5; bass += 0.5) {
    const auto shape = curve::of(48000, set_to(1, bass, 4));
    REQUIRE(shape);
    const auto top = shape->top_hz();
    REQUIRE(top);
    CHECK(*top < last - 1);
    for (const double beside : {0.99, 1.01, 0.9, 1.1, 0.4, 2.5})
      CHECK(shape->db(*top * beside, 0) < shape->db(*top, 0));
    last = *top;
    if (bass == 0)
      CHECK(*top > 112 && *top < 116);
  }
  CHECK(last > 42 && last < 44);
  for (const knobs& how :
       {set_to(1, -5, 4), set_to(1, -11.7, 0.5), set_to(0, 5, 4), set_to(0.005, 5, 4)})
    CHECK(!curve::of(48000, how)->top_hz());
}

TEST_CASE("boost: as strong as Contour at 60 Hz and in the treble, and its top stands still") {
  double off = 0;
  for (const double rate : rates)
    for (const double strength : {0.0, 0.4, 1.0})
      for (const auto& [bass, treble] : {std::pair{5.0, 4.0}, {-11.7, 0.5}, {5.5, 7.2}}) {
        const auto shape = curve::of(rate, set_to(strength, bass, treble));
        REQUIRE(shape);
        const auto boost = shape->plain();
        for (const double hz : {60.0, 1000.0, vtr::contour::treble_hz(rate)})
          off = std::max(off, std::fabs(boost.db(hz) - shape->db(hz, 0)));
      }
  std::printf("the boost is off by %.2g dB at most\n", off);
  CHECK(off < 1e-3);
  for (const double bass : {1.0, 3.0, 5.0}) {
    const auto boost = curve::of(48000, set_to(1, bass, 4))->plain();
    CHECK(boost.db(57) < boost.db(60) && boost.db(63) < boost.db(60));
  }
}

TEST_CASE("live: the boost is what its curve says, and the knobs turn it too") {
  for (const double rate : {44100.0, 192000.0})
    for (const double hz : {30.0, 60.0, 250.0, 15000.0}) {
      auto player = player_of(rate, 1, set_to(1, 5, 4, true)); // `hold` is not its own
      REQUIRE(player);
      const auto second = static_cast<std::size_t>(rate / block);
      player->hear(voice::boost);
      const auto heard = play(*player, tone(rate, 2 * second, hz, 0.4), [&](std::size_t n) {
        if (n == second)
          CHECK(player->set(set_to(0.8, -3, 2, true)));
      });
      CHECK_EQ(player->room_db(), 0.0);
      const channels early{
          {heard[0].begin(), heard[0].begin() + static_cast<std::ptrdiff_t>(second * block)}};
      for (const auto& [sound, how] :
           {std::pair{early, set_to(1, 5, 4)}, {heard, set_to(0.8, -3, 2)}})
        CHECK(std::fabs(db(height(sound, rate, hz, second / 2) / 0.4) -
                        curve::of(rate, how)->plain().db(hz)) < 0.05);
    }
}

TEST_CASE("curve: how far a steady bass is held is what the player holds it") {
  double off = 0;
  for (const double strength : {0.4, 1.0})
    for (const double bass : {-4.0, 2.0, 5.0})
      for (const double loud : {-45.0, -32.0, -28.0, -24.0, -20.0, -6.0}) {
        const knobs how = set_to(strength, bass, 4, true);
        auto player = player_of(48000, 1, how);
        REQUIRE(player);
        (void)play(*player, tone(48000, 750, 60, factor(loud)));
        off = std::max(off, std::fabs(curve::of(48000, how)->held_at(loud) - player->held_db()));
        CHECK(std::fabs(player->bass_db() - loud) < 0.3);
      }
  std::printf("what is held is off by %.2f dB at most\n", off);
  CHECK(off < 0.15);
  const auto shape = curve::of(48000, set_to(1, 5, 4, true));
  CHECK_EQ(shape->held_at(-60), 0.0);
  CHECK(std::fabs(shape->db(60, shape->held_at(0)) + 1) < 0.05); // 5 dB, less the most
}

TEST_CASE("live: the sound is the chain's, to the bit, and a little later") {
  const knobs how = set_to(1, 5, 4, true);
  const auto sound = song(48000, 2, 400, 0.25);
  auto player = player_of(48000, 2, how);
  REQUIRE(player);
  const auto heard = play(*player, sound);
  CHECK_EQ(player->room_db(), 0.0);
  CHECK(player->held_db() < -0.5);

  vtr::audio::chain chain{vtr::audio::stereo(48000), how.enhancer};
  std::vector<float> whole;
  for (std::size_t i = 0; i < sound[0].size(); ++i)
    whole.insert(whole.end(), {sound[0][i], sound[1][i]});
  chain.process(whole);
  const double level = curve::of(48000, how)->level();
  const std::size_t late = player->delay() * block;
  bool same = true;
  for (std::size_t i = late; i < sound[0].size(); ++i)
    for (std::size_t c = 0; c < 2; ++c) {
      const double was = static_cast<double>(sound[c][i - late]);
      const double is = static_cast<double>(whole[2 * (i - late) + c]) * level;
      same = same && heard[c][i] == static_cast<float>(was + 1.0 * (is - was));
    }
  CHECK(same);
}

TEST_CASE("live: without Contour it is the song itself, to the bit") {
  const auto sound = song(44100, 2, 100, 0.25);
  auto player = player_of(44100, 2, set_to(1, 5, 4));
  REQUIRE(player);
  player->hear(voice::original);
  const auto heard = play(*player, sound);
  const std::size_t late = player->delay() * block, begun = late + 1000; // after 20 ms
  bool same = true;
  for (std::size_t i = begun; i < sound[0].size(); ++i)
    same = same && heard[0][i] == sound[0][i - late] && heard[1][i] == sound[1][i - late];
  CHECK(same);
}

TEST_CASE("live: nothing is cut off, whatever is turned while it plays") {
  for (const double rate : {10000.0, 44100.0, 192000.0}) {
    auto sound = song(rate, 2, 3000, 1.36); // up to full scale
    for (std::size_t i = 1000 * block; i < 1001 * block; ++i)
      sound[0][i] *= 3; // a file of other numbers may go beyond
    auto player = player_of(rate, 2, set_to(0, 0, 0.5));
    REQUIRE(player);
    std::uint32_t seed = 7;
    const auto any = [&](double low, double high) {
      seed = seed * 1664525 + 1013904223;
      return low + (high - low) * (seed >> 16) / 65535;
    };
    double lowest = 0;
    const auto heard = play(*player, sound, [&](std::size_t n) {
      lowest = std::min(lowest, player->room_db());
      if (n % 50 == 0) {
        const double strength = any(0, 1), bass = any(-12, 6), treble = any(0, 7);
        CHECK(player->set(set_to(strength, bass, treble, any(0, 1) > 0.5)));
      }
      if (n % 70 == 0)
        player->hear(static_cast<voice>(any(0, 2.99)));
      if (n % 300 == 0)
        player->make_room(0); // the page was wrong
    });
    CHECK(highest(heard) <= 1);
    // And it is not turned down more than the loudest of the three needs, which may be one that is
    // not heard just then.
    std::printf("the highest at %.0f Hz: %.3f\n", rate, highest(heard));
    CHECK(highest(heard) > 0.9);
    CHECK(lowest < -3);
  }
}

TEST_CASE("live: the switch does not change how far the sound is turned down") {
  const auto sound = song(44100, 1, 1500, 1.36);
  const knobs how = set_to(1, 5, 4);
  auto stays = player_of(44100, 1, how), turns = player_of(44100, 1, how),
       never = player_of(44100, 1, how);
  REQUIRE(stays && turns && never);
  never->hear(voice::original);
  (void)play(*stays, sound);
  (void)play(*turns, sound, [&](std::size_t n) {
    turns->hear(n / 40 % 2 != 0 ? voice::contour : voice::original);
  });
  const auto original = play(*never, sound);
  CHECK(stays->room_db() < -1);
  CHECK_EQ(stays->room_db(), turns->room_db());
  CHECK_EQ(stays->room_db(), never->room_db());
  // The song as it is, turned down as far: at the end it is that much lower than in the file.
  const double deep = 44100.0 / 734; // the square wave's pitch
  const double lower = height(original, 44100, deep, 300) / height(sound, 44100, deep, 300);
  CHECK(std::fabs(db(lower) - never->room_db()) < 0.05);
}

TEST_CASE("live: the boost has no part in the level until it is chosen, and then keeps it") {
  // A bass that grows so slowly that `hold` keeps it below full scale all the time.
  auto grows = tone(48000, 1125, 60, 0.7);
  for (std::size_t i = 0; i < grows[0].size(); ++i)
    grows[0][i] *= static_cast<float>(i) / static_cast<float>(grows[0].size());
  const auto stays = tone(48000, 375, 60, 0.7);
  auto player = player_of(48000, 1, set_to(1, 5, 4, true));
  REQUIRE(player);
  player->hear(voice::contour);
  (void)play(*player, grows);
  CHECK_EQ(player->room_db(), 0.0);
  player->hear(voice::boost);
  CHECK(highest(play(*player, stays)) <= 1);
  const double room = player->room_db();
  CHECK(room < -1.8 && room > -2.1); // 0.7 and 5 dB are 1.9 dB too much
  player->hear(voice::contour);
  (void)play(*player, stays);
  CHECK_EQ(player->room_db(), room); // so the two can be compared at one level
}

TEST_CASE("live: the room that the whole song needs is all it takes") {
  const auto sound = song(48000, 1, 1500, 1.36);
  const vtr::wav::description like{vtr::audio_sample::format::pcm_s16, 1, 48000};
  std::array<std::byte, 80> header{};
  const auto head = vtr::wav::write_header(like, sound[0].size(), header);
  REQUIRE(head);
  std::vector<std::byte> file(header.begin(), header.begin() + static_cast<std::ptrdiff_t>(*head));
  channels rounded = sound;
  for (float& sample : rounded[0]) {
    const auto bits = static_cast<std::int16_t>(std::lround(static_cast<double>(sample) * 32767));
    file.push_back(static_cast<std::byte>(bits & 255));
    file.push_back(static_cast<std::byte>(bits >> 8 & 255));
    sample = static_cast<float>(bits) / 32768;
  }
  int boost_needs_more = 0;
  for (const knobs& how : {set_to(1, 5, 4), set_to(0.5, 5.5, 6), set_to(1, 5, 4, true),
                           set_to(1, -11.7, 0.5), set_to(0, 5, 4)}) {
    std::size_t reads = 0;
    const auto page = std::make_unique<wav_app::visitor<wav_app::memory_file>>(
        wav_app::memory_file{file, &reads});
    REQUIRE(page->open(file.size()) && page->measure(how));
    auto player = player_of(48000, 1, how);
    REQUIRE(player);
    const double room = curve::of(48000, how)->room_for(page->file_peak(), page->peak());
    player->make_room(room);
    // Nothing was heard yet, so the level is there from the first sample on.
    const auto heard = play(*player, rounded);
    CHECK(std::fabs(player->room_db() - room) < 0.001); // it was enough
    if (how.strength == 0)
      CHECK(std::fabs(db(highest(heard) / highest(rounded)) - room) < 0.001);
    const double peak = std::max(page->peak() * curve::of(48000, how)->level(), 1.0);
    CHECK(room == 0 ? peak <= 1 : peak * factor(room + 0.1) > 0.9999); // and no more than needed
    CHECK(highest(heard) <= 1);
    // With room for the boost too, the switch never changes the level.
    REQUIRE(page->measure(how, voice::boost));
    const double both = std::min(room, curve::of(48000, how)->room_for(page->peak(), 0));
    boost_needs_more += both < room;
    auto flips = player_of(48000, 1, how);
    REQUIRE(flips);
    flips->make_room(both);
    (void)play(*flips, rounded, [&](std::size_t n) {
      if (n % 100 == 50)
        flips->hear(static_cast<voice>(n / 100 % 3));
    });
    CHECK(std::fabs(flips->room_db() - both) < 0.001);
  }
  CHECK(boost_needs_more > 0); // or it would have been enough to know Contour's
}

TEST_CASE("live: a flip of the switch changes nothing at 1000 Hz, not even for a moment") {
  const auto sound = tone(48000, 1800, 1000, 0.3);
  auto player = player_of(48000, 1, set_to(1, 5, 4));
  REQUIRE(player);
  const auto heard = play(*player, sound, [&](std::size_t n) { // each to each other, both ways
    constexpr voice next[]{voice::boost, voice::contour,  voice::original, voice::contour,
                           voice::boost, voice::original, voice::boost,    voice::contour};
    if (n >= 200 && n % 200 == 0)
      player->hear(next[n / 200 - 1]);
  });
  double most = 0, least = 9;
  for (std::size_t n = 100; n < 1800; ++n) { // the height of three blocks at each block
    const channels upto{
        {heard[0].begin(), heard[0].begin() + static_cast<std::ptrdiff_t>(n * block)}};
    const double now = height(upto, 48000, 1000, 3);
    most = std::max(most, now);
    least = std::min(least, now);
  }
  std::printf("1000 Hz moves by %.3f dB while the switch is flipped\n", db(most / least));
  CHECK(db(most / least) < 0.01);
  CHECK(std::fabs(db(most / 0.3)) < 0.01);
}

TEST_CASE("live: the level comes up again slowly, and only when it is told to") {
  auto player = player_of(48000, 1, set_to(1, 5, 4));
  REQUIRE(player);
  (void)play(*player, song(48000, 1, 200, 1.36));
  const double down = player->room_db();
  REQUIRE(down < -1);
  const auto quiet = tone(48000, 750, 1000, 0.1); // two seconds
  const auto stays = play(*player, quiet);
  CHECK_EQ(player->room_db(), down);
  player->make_room(0);
  const auto rises = play(*player, quiet);
  // After a sixth of a second a decibel at most.
  const channels early{{rises[0].begin(), rises[0].begin() + 62 * block}};
  const double before = height(stays, 48000, 1000, 100);
  CHECK(db(height(early, 48000, 1000, 40) / before) < 1);
  CHECK(std::fabs(db(height(rises, 48000, 1000, 50) / before) + down) < 0.2);
}

TEST_CASE("live: the switch and the knobs make no click") {
  // A tone of 100 Hz bends slowly: what jumps shows in the third difference of the samples.
  const auto roughness = [](const std::vector<float>& sound) {
    double most = 0;
    for (std::size_t i = 6000; i < sound.size(); ++i)
      most = std::max(most, std::fabs(static_cast<double>(sound[i]) - 3.0 * sound[i - 1] +
                                      3.0 * sound[i - 2] - sound[i - 3]));
    return most;
  };
  const auto sound = tone(48000, 1500, 100, 0.3);
  const knobs first = set_to(1, 5, 4);
  auto still = player_of(48000, 1, first), turned = player_of(48000, 1, first);
  REQUIRE(still && turned);
  const double calm = roughness(play(*still, sound)[0]);
  const auto heard = play(*turned, sound, [&](std::size_t n) {
    if (n % 100 == 50)
      turned->hear(static_cast<voice>(n / 100 % 3));
    if (n % 130 == 65)
      CHECK(turned->set(set_to(static_cast<double>(n % 3) / 2, n % 260 > 130 ? -8 : 5,
                               static_cast<double>(n % 5) + 1, n % 2 != 0)));
  });
  std::printf("roughness %.2g still, %.2g while it is turned\n", calm, roughness(heard[0]));
  // A switch without the fade is a jump of a tenth and more; the bends where a fade begins and
  // ends are a thousandth of that.
  CHECK(roughness(heard[0]) < 5e-4);
}

TEST_CASE("live: a turned knob is heard within a tenth of a second") {
  double off = 0;
  for (const double rate : rates)
    for (const bool hold : {false, true})
      for (const auto& [from, to] : {std::pair{set_to(1, 5, 4), set_to(1, -11, 0.5, hold)},
                                     {set_to(1, -11, 1, true), set_to(0.6, 5.5, 4, hold)}}) {
        const auto second = static_cast<std::size_t>(rate / block);
        auto sound = tone(rate, 3 * second, 60, 0.3);
        const auto high = tone(rate, 3 * second, 3000, 0.1);
        for (std::size_t i = 0; i < sound[0].size(); ++i)
          sound[0][i] += high[0][i];
        auto turned = player_of(rate, 1, from), always = player_of(rate, 1, to);
        REQUIRE(turned && always);
        const auto heard = play(*turned, sound, [&](std::size_t n) {
          if (n == 2 * second)
            CHECK(turned->set(to));
        });
        const auto wanted = play(*always, sound);
        CHECK_EQ(turned->room_db(), 0.0);
        // From there on it is the sound of a player that always had these knobs.
        const std::size_t late = 2 * second * block + static_cast<std::size_t>(rate / 10);
        for (std::size_t i = late; i < sound[0].size(); ++i)
          off = std::max(off, std::fabs(static_cast<double>(heard[0][i] - wanted[0][i])));
      }
  std::printf("a tenth of a second later it is off by %.2g\n", off);
  CHECK(off < 1e-3);
}

TEST_CASE("live: a slow machine does no more at once than it is told, and hears a knob later") {
  const auto sound = tone(48000, 1500, 60, 0.3);
  auto always = player_of(48000, 1, set_to(1, -6, 4));
  REQUIRE(always);
  const auto wanted = play(*always, sound);
  // 0.6 s are 227 blocks: with 2 at once, while each played one adds one, they take as long.
  for (const auto& [most, settled_after] :
       {std::pair{std::size_t{0}, std::size_t{245}}, {2, 245}, {4, 95}, {SIZE_MAX, 38}}) {
    auto player = player_of(48000, 1, set_to(1, 5, 4));
    REQUIRE(player);
    std::vector<float> heard = sound[0];
    std::size_t dearest = 0, all = 0;
    for (std::size_t n = 0; n < heard.size() / block; ++n) {
      if (n == 500)
        CHECK(player->set(set_to(1, -6, 4)));
      const std::array<live::sound, 1> one{std::span(heard).subspan(n * block, block)};
      const std::size_t did = player->process(one, most);
      CHECK(n < 500 ? did == 1 : did >= 1);
      dearest = std::max(dearest, did);
      all += did;
    }
    CHECK_EQ(dearest, 1 + std::clamp(most, std::size_t{2}, std::size_t{10}));
    CHECK(all < 1500 + 700); // and then it has done with it
    double off = 0;
    for (std::size_t i = (500 + settled_after) * block; i < heard.size(); ++i)
      off = std::max(off, std::fabs(static_cast<double>(heard[i] - wanted[0][i])));
    CHECK(off < 1e-3);
  }
}

TEST_CASE("live: while a knob goes on turning the sound follows it") {
  // Sixty turns in a second, from +5 to -7 dB, as a dragged slider sends them.
  const auto sound = tone(48000, 1125, 60, 0.2);
  auto player = player_of(48000, 1, set_to(1, 5, 4));
  REQUIRE(player);
  constexpr std::size_t begins = 375, turns = 60, apart = 6;
  const auto knob = [](std::size_t n) {
    return 5 - 12.0 * static_cast<double>(n - begins) / (turns * apart);
  };
  const auto heard = play(*player, sound, [&](std::size_t n) {
    if (n > begins && n <= begins + turns * apart && (n - begins) % apart == 0)
      CHECK(player->set(set_to(1, knob(n), 4)));
  });
  const auto level = [&](std::size_t upto) { // in the last four waves before that block
    const auto end = heard[0].begin() + static_cast<std::ptrdiff_t>(upto * block);
    return db(height({{heard[0].begin(), end}}, 48000, 60, 25) / 0.2);
  };
  CHECK(std::fabs(level(begins) - 5) < 0.1);
  // The knob is a little ahead of the sound, a quarter of a second or 3 dB at most.
  for (std::size_t n = begins + 100; n <= begins + turns * apart; n += 20)
    CHECK(level(n) > knob(n) && level(n) < knob(n) + 3);
  CHECK(std::fabs(level(begins + turns * apart + 75) + 7) <
        0.1); // and it stops where the knob does
}

TEST_CASE("live: what is heard is what is saved, but for the level") {
  // 24 bits, so that the file's own steps do not count.
  for (const auto& [how, which] : {std::pair{set_to(1, 5, 4), voice::contour},
                                   {set_to(1, 5, 4, true), voice::contour},
                                   {set_to(0.4, -6, 6, true), voice::contour},
                                   {set_to(1, 5, 4), voice::boost},
                                   {set_to(0.4, -6, 6, true), voice::boost}}) {
    const auto sound = song(44100, 1, 1200, 0.5);
    const vtr::wav::description like{vtr::audio_sample::format::float32, 1, 44100};
    std::array<std::byte, 80> header{};
    const auto head = vtr::wav::write_header(like, sound[0].size(), header);
    REQUIRE(head);
    std::vector<std::byte> file(header.begin(),
                                header.begin() + static_cast<std::ptrdiff_t>(*head));
    const auto bytes = std::as_bytes(std::span(sound[0]));
    file.insert(file.end(), bytes.begin(), bytes.end());
    std::size_t reads = 0;
    const auto page = std::make_unique<wav_app::visitor<wav_app::memory_file>>(
        wav_app::memory_file{file, &reads});
    wav_app::memory_result out;
    REQUIRE(page->open(file.size()) && page->measure(how, which) && page->apply(how, out, which));
    CHECK_EQ(page->turned_db(), 0.0);
    CHECK(std::fabs(page->file_peak() - highest(sound)) < 1e-9);
    auto player = player_of(44100, 1, how);
    REQUIRE(player);
    player->hear(which);
    (void)play(*player, channels(1, std::vector<float>(20 * block))); // while the switch glides
    const auto heard = play(*player, sound);
    // The boost is saved as loud as it is heard, and Contour before its middle is put back.
    const double level = which == voice::boost ? 1 : curve::of(44100, how)->level();
    CHECK(std::fabs(page->peak() - highest(heard) / level) < 1e-5);
    const std::size_t late = player->delay() * block, from = out.bytes.size() - 3 * sound[0].size();
    double most = 0;
    for (std::size_t i = late; i < sound[0].size(); ++i) {
      const std::byte* at = &out.bytes[from + 3 * (i - late)];
      const auto part = [&](int n) { return static_cast<std::uint32_t>(at[n]); };
      const auto bits = static_cast<std::int32_t>(part(0) << 8 | part(1) << 16 | part(2) << 24);
      const double saved = bits / 2147483648.0;
      most = std::max(most, std::fabs(static_cast<double>(heard[0][i]) - level * saved));
    }
    std::printf("heard and saved differ by %.1f dB of full scale at most\n", db(most));
    CHECK(most < 3e-7); // a step of 24 bits is 1.2e-7
  }
}

TEST_CASE("live: the browser's audio thread gives the same samples") {
  // The numbers are those of live_test.txt, which the page's own player makes in a browser from
  // the same sound (contour_live_page_test).
  struct made {
    double rate;
    unsigned count;
    knobs how;
    double height;
    std::uint32_t crc;
    voice which = voice::contour;
  };
  for (const made& one : {made{44100, 2, set_to(1, 5, 4), 0.25, 0x63387fef},
                          made{96000, 1, set_to(0.35, -4, 2.5, true), 0.5, 0xb6f0e04e},
                          made{48000, 2, set_to(1, 5, 4, true), 1.36, 0xa3e20e28},
                          made{48000, 2, set_to(1, 5, 4), 0.25, 0x79378fe8, voice::boost},
                          made{48000, 2, set_to(1, 5, 4), 0.25, 0xcbe5a913, voice::original}}) {
    auto player = player_of(one.rate, one.count, one.how);
    REQUIRE(player);
    player->hear(one.which);
    const auto heard = play(*player, song(one.rate, one.count, 1000, one.height));
    std::uint32_t crc = vtr::crc32_init;
    for (const auto& channel : heard)
      crc = vtr::crc32_update(crc, std::as_bytes(std::span(channel)));
    CHECK_EQ(vtr::crc32_final(crc), one.crc);
  }
}

TEST_CASE("live: what cannot be played is refused, and a knob that is no number too") {
  CHECK(!player_of(9999, 2, {}));
  CHECK(!player_of(192001, 2, {}));
  CHECK(!player_of(48000, 3, {}));
  CHECK(!player_of(48000, 0, {}));
  const double nan = std::nan("");
  CHECK(!player_of(48000, 1, set_to(1, nan, 4)));
  CHECK(!player_of(48000, 1, set_to(nan, 5, 4)));
  auto player = player_of(48000, 1, {});
  REQUIRE(player);
  CHECK(!player->set(set_to(1, 5, nan)));
  CHECK(!player->set(set_to(1, nan, 4)));
  CHECK(!player->set(set_to(nan, 5, 4)));
  auto sound = tone(48000, 100, 100, 0.2);
  sound[0][500] = static_cast<float>(nan);
  sound[0][501] = static_cast<float>(HUGE_VAL);
  CHECK(highest(play(*player, sound)) < 0.6); // both are silence
}

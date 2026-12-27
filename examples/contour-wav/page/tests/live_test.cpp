// The page's player: what it gives is the chain's sound, the middle stays where it was, nothing is
// cut off, and the switch and the knobs make no click. And the curves against real tones.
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
constexpr knobs orange{.bass = 0.8}, red{.bass = 1};
using wav_app::live;
using wav_app::voice;
constexpr std::size_t block = live::block;

double db(double factor) { return 20 * std::log10(factor); }
double factor(double decibels) { return std::pow(10, decibels / 20); }
constexpr knobs set_to(double bass, double treble) { return {.bass = bass, .treble = treble}; }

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
// A WAV file of one channel, and the visitor who chose it.
class chosen {
public:
  chosen(const std::vector<float>& sound, unsigned rate, vtr::audio_sample::format kind) {
    std::array<std::byte, 80> header{};
    const auto head = vtr::wav::write_header({kind, 1, rate}, sound.size(), header);
    REQUIRE(head);
    file_.assign(header.begin(), header.begin() + static_cast<std::ptrdiff_t>(*head));
    if (kind == vtr::audio_sample::format::float32) {
      const auto bytes = std::as_bytes(std::span(sound));
      file_.insert(file_.end(), bytes.begin(), bytes.end());
    } else {
      REQUIRE(kind == vtr::audio_sample::format::pcm_s16);
      for (const float sample : sound) {
        const auto bits = static_cast<std::int16_t>(sample * 32768);
        file_.push_back(static_cast<std::byte>(bits & 255));
        file_.push_back(static_cast<std::byte>(bits >> 8 & 255));
      }
    }
    page_ = std::make_unique<page>(wav_app::memory_file{file_, &reads_});
    REQUIRE(page_->open(file_.size()));
  }
  auto* operator->() { return page_.get(); }

private:
  using page = wav_app::visitor<wav_app::memory_file>;
  std::vector<std::byte> file_;
  std::size_t reads_ = 0;
  std::unique_ptr<page> page_;
};
constexpr double rates[]{10000, 11025, 22050, 32000, 44100, 48000, 88200, 96000, 192000};
} // namespace

TEST_CASE("curve: the middle stays as loud as it was, wherever the knobs are") {
  double off = 0;
  for (const double rate : rates)
    for (double bass = 0; bass <= 1; bass += 0.125)
      for (double treble = 0; treble <= 1; treble += 0.25) {
        const auto shape = curve::of(rate, set_to(bass, treble));
        REQUIRE(shape);
        off = std::max({off, std::fabs(shape->db(1000)), std::fabs(shape->plain().db(1000))});
      }
  std::printf("the middle is off by %.2g dB at most\n", off);
  CHECK(off < 1e-6);
}

TEST_CASE("live: a tone of 1000 Hz is as loud with Contour as without, in the sound itself") {
  double off = 0;
  for (const double rate : rates)
    for (const auto& how : {set_to(0.8, 0), set_to(0.1, 1), set_to(1, 0.5)}) {
      const std::size_t blocks = static_cast<std::size_t>(rate / block);
      auto sound = tone(rate, blocks, 1000, 0.05);
      const auto bass = tone(rate, blocks, 60, 0.1);
      for (std::size_t i = 0; i < sound[0].size(); ++i)
        sound[0][i] += bass[0][i];
      const auto heard = [&](voice which) {
        auto player = player_of(rate, 1, how);
        REQUIRE(player);
        player->hear(which);
        return height(play(*player, sound), rate, 1000, blocks / 2);
      };
      const double as_it_is = heard(voice::original);
      for (const voice which : {voice::contour, voice::boost})
        off = std::max(off, std::fabs(db(heard(which) / as_it_is)));
    }
  std::printf("in the sound it is off by %.4f dB at most\n", off);
  CHECK(off < 0.01);
}

TEST_CASE("curve: it says what the player does to a tone") {
  for (const double rate : {44100.0, 192000.0})
    for (const auto& how : {set_to(0.3, 1), set_to(0.8, 0.4)})
      for (const double hz : {25.0, 60.0, 250.0, 3000.0, 15000.0}) {
        auto player = player_of(rate, 1, how);
        const auto shape = curve::of(rate, how);
        REQUIRE(player && shape);
        const std::size_t second = static_cast<std::size_t>(rate / block);
        const auto heard = play(*player, tone(rate, 2 * second, hz, 0.1));
        CHECK_EQ(player->room_db(), 0.0);
        CHECK(std::fabs(db(height(heard, rate, hz, second) / 0.1) - shape->db(hz)) < 0.02);
      }
}

TEST_CASE("curve: the top slides deeper and grows with the bass knob, and at 0 there is none") {
  double last = 300, most = 0;
  for (double bass = 0.05; bass < 1.01; bass += 0.05) {
    const auto shape = curve::of(48000, set_to(bass, 0));
    REQUIRE(shape);
    const auto top = shape->top_hz();
    REQUIRE(top);
    CHECK(*top < last - 0.5);
    CHECK(shape->db(*top) > most + 0.4);
    for (const double beside : {0.99, 1.01, 0.9, 1.1, 0.5, 2.5})
      CHECK(shape->db(*top * beside) < shape->db(*top));
    last = *top;
    most = shape->db(*top);
  }
  CHECK(last > 22.5 && last < 23.5);
  CHECK(most > 14.8 && most < 15);
  for (const knobs& how : {set_to(0, 0), set_to(0, 1), set_to(0.003, 0)})
    CHECK(!curve::of(48000, how)->top_hz());
}

TEST_CASE("curve: the treble's top is where nothing in the treble is louder") {
  for (const double rate : rates) {
    CHECK(!curve::of(rate, orange)->treble_top_hz());
    double last = 0;
    for (const double treble : {0.1, 0.5, 1.0}) {
      const auto shape = curve::of(rate, set_to(0, treble));
      const auto top = shape->treble_top_hz();
      REQUIRE(top);
      const double high = std::min(20000.0, 0.49 * rate);
      CHECK(*top > 2000 && *top <= high);
      for (double hz = 2000; hz <= high; hz *= 1.01)
        CHECK(shape->db(hz) < shape->db(*top) + 0.05);
      CHECK(shape->db(*top) > last);
      last = shape->db(*top);
      // The bass has next to no part in it, and the simple boost has the same one.
      const auto with_bass = curve::of(rate, set_to(0.8, treble));
      CHECK(std::fabs(with_bass->plain().db(*top) - with_bass->db(*top)) < 0.5);
    }
  }
}

TEST_CASE("boost: as strong as Contour at 60 Hz, with its treble, and its top stands still") {
  double off = 0, treble_off = 0;
  for (const double rate : rates)
    for (const auto& how : {set_to(0, 1), set_to(0.1, 0), set_to(0.8, 0), set_to(1, 1)}) {
      const auto shape = curve::of(rate, how), treble = curve::of(rate, set_to(0, how.treble));
      REQUIRE(shape && treble);
      const auto boost = shape->plain();
      off = std::max(off, std::fabs(boost.db(60) - shape->db(60)));
      // Above the bass it is the treble alone, and as much of the peak's skirt as is at 1000 Hz.
      for (double hz = 3000; hz < 0.45 * rate; hz *= 1.3)
        treble_off = std::max(treble_off, std::fabs(boost.db(hz) - treble->db(hz)));
    }
  std::printf("the boost is off by %.2g dB at most, its treble by %.2f\n", off, treble_off);
  CHECK(off < 1e-6);
  CHECK(treble_off < 0.2);
  for (const double bass : {0.2, 0.6, 1.0}) {
    const auto boost = curve::of(48000, set_to(bass, 0))->plain();
    CHECK(boost.db(57) < boost.db(60) && boost.db(63) < boost.db(60));
  }
}

TEST_CASE("live: the boost is what its curve says, and the knobs turn it too") {
  for (const double rate : {44100.0, 192000.0})
    for (const double hz : {30.0, 60.0, 250.0, 15000.0}) {
      auto player = player_of(rate, 1, set_to(0.8, 0));
      REQUIRE(player);
      const auto second = static_cast<std::size_t>(rate / block);
      player->hear(voice::boost);
      const auto heard = play(*player, tone(rate, 2 * second, hz, 0.1), [&](std::size_t n) {
        if (n == second)
          CHECK(player->set(set_to(0.3, 1)));
      });
      CHECK_EQ(player->room_db(), 0.0);
      const channels early{
          {heard[0].begin(), heard[0].begin() + static_cast<std::ptrdiff_t>(second * block)}};
      for (const auto& [sound, how] : {std::pair{early, set_to(0.8, 0)}, {heard, set_to(0.3, 1)}})
        CHECK(std::fabs(db(height(sound, rate, hz, second / 2) / 0.1) -
                        curve::of(rate, how)->plain().db(hz)) < 0.05);
    }
}

TEST_CASE("live: the sound is the chain's, to the bit, and a little later") {
  const knobs how = set_to(0.8, 0.5);
  const auto sound = song(48000, 2, 400, 0.2);
  auto player = player_of(48000, 2, how);
  REQUIRE(player);
  const auto heard = play(*player, sound);
  CHECK_EQ(player->room_db(), 0.0);

  vtr::audio::chain chain{vtr::audio::stereo(48000), how};
  std::vector<float> whole;
  for (std::size_t i = 0; i < sound[0].size(); ++i)
    whole.insert(whole.end(), {sound[0][i], sound[1][i]});
  chain.process(whole);
  const std::size_t late = player->delay() * block;
  bool same = true;
  for (std::size_t i = late; i < sound[0].size(); ++i)
    for (std::size_t c = 0; c < 2; ++c)
      same = same && heard[c][i] == whole[2 * (i - late) + c];
  CHECK(same);
}

TEST_CASE("live: without Contour it is the song itself, to the bit") {
  const auto sound = song(44100, 2, 100, 0.2);
  auto player = player_of(44100, 2, orange);
  REQUIRE(player);
  player->hear(voice::original);
  const auto heard = play(*player, sound);
  CHECK_EQ(player->room_db(), 0.0);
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
    auto player = player_of(rate, 2, set_to(0, 0));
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
        const double bass = any(0, 1), treble = any(0, 1);
        CHECK(player->set(set_to(bass, treble)));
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

TEST_CASE("live: the bass knob moves by itself, and the curve goes with it") {
  constexpr double rate = 48000;
  const auto shape = [](const knobs& how) { return *curve::of(rate, how); };
  // A held tone, for which the knob goes to one place and stays.
  const auto sound = tone(rate, 1500, 30, 0.02);
  for (const double movement : {-1.0, 0.0, 0.5, 1.0}) {
    const knobs how{.bass = 0.6, .movement = movement};
    auto player = player_of(rate, 1, how);
    REQUIRE(player);
    double farthest = 0;
    const auto heard =
        play(*player, sound, [&](std::size_t) { farthest = std::max(farthest, player->place()); });
    CHECK_EQ(farthest > 0.61, movement != 0);
    CHECK_EQ(player->place() > 0.61, movement > 0); // as it hits, it is long over
    auto moved = shape(how);
    const double still = moved.db(30);
    moved.move(player->place());
    CHECK(std::fabs(db(height(heard, rate, 30, 400) / 0.02) - moved.db(30)) < 0.02);
    CHECK_EQ(moved.db(30) > still + 1, movement > 0);
    CHECK(std::fabs(moved.db(1000)) < 1e-6);
  }
  // Deeper is a lower and higher top. The ordinary boost stays, and so does what is at rest.
  auto deep = shape(orange);
  const auto top = deep.top_hz();
  const double plain = deep.plain().db(30);
  deep.move(1.4);
  REQUIRE(top && deep.top_hz());
  CHECK(*deep.top_hz() < *top * 0.75 && deep.db(*deep.top_hz()) > 17);
  CHECK_EQ(deep.plain().db(30), plain);
  for (const double to : {0.8, 0.3, std::numeric_limits<double>::quiet_NaN()}) {
    deep.move(to);
    CHECK_EQ(deep.db(30), shape(orange).db(30));
  }
}

TEST_CASE("live: the switch does not change how far the sound is turned down") {
  const auto sound = song(44100, 1, 1500, 1.36);
  auto stays = player_of(44100, 1, orange), turns = player_of(44100, 1, orange),
       never = player_of(44100, 1, orange);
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
  // Just above 60 Hz the boost is the stronger one: a tone that fits with Contour alone. It
  // grows slowly, so that no beginning rings.
  constexpr double hz = 65;
  const auto shape = curve::of(48000, red);
  const double contour = shape->db(hz), boost = shape->plain().db(hz);
  REQUIRE(boost > contour + 0.2);
  const double high = factor(-(contour + boost) / 2);
  auto grows = tone(48000, 1125, hz, high);
  for (std::size_t i = 0; i < grows[0].size(); ++i)
    grows[0][i] *= static_cast<float>(i) / static_cast<float>(grows[0].size());
  const auto stays = tone(48000, 375, hz, high);
  auto player = player_of(48000, 1, red);
  REQUIRE(player);
  player->hear(voice::contour);
  (void)play(*player, grows);
  CHECK_EQ(player->room_db(), 0.0);
  player->hear(voice::boost);
  CHECK(highest(play(*player, stays)) <= 1);
  const double room = player->room_db();
  CHECK(room < -(boost - contour) / 4);
  player->hear(voice::contour);
  (void)play(*player, stays);
  CHECK_EQ(player->room_db(), room); // so the two can be compared at one level
}

TEST_CASE("live: the room that the whole song needs is all it takes, for each knob and voice") {
  auto sound = song(48000, 1, 1500, 1.1); // nearly up to full scale, which 16 bits end at
  chosen file(sound[0], 48000, vtr::audio_sample::format::pcm_s16);
  for (float& sample : sound[0]) // as the file has them
    sample = static_cast<float>(static_cast<std::int16_t>(sample * 32768)) / 32768;
  // How far a player goes down that is told `begin`; from the first sample on, as nothing was
  // heard yet.
  const auto ends = [&](double begin, const knobs& how) {
    auto player = player_of(48000, 1, how);
    REQUIRE(player);
    player->make_room(begin);
    player->hear(voice::boost); // it has a part in the level from here on
    const auto heard = play(*player, sound, [&](std::size_t n) {
      if (n % 100 == 50)
        player->hear(static_cast<voice>(n / 100 % 3));
    });
    CHECK(highest(heard) <= 1);
    return player->room_db();
  };
  for (const double treble : {0.0, 0.5, 1.0}) {
    REQUIRE(file->measure_loudest(treble));
    const double room = file->turned_db();
    CHECK(room < -5);
    double least = 0;
    for (const double movement : {-1.0, 0.0, 0.6, 1.0}) {
      for (const double bass : {0.0, 0.3, 0.6, 0.8, 1.0})
        CHECK(std::fabs(ends(room, {bass, treble, movement}) - room) < 0.001);
      for (const double bass : {0.8, 1.0})
        least = std::min(least, ends(room + 0.11, {bass, treble, movement}));
    }
    // And no more than that is needed: just over a tenth less is too little.
    CHECK(least < room + 0.105);
  }
}

TEST_CASE("live: a treble turned up and down again leaves the song as loud as it was") {
  // As the page tells it: the room of the new treble in the same moment as the knobs. The room is
  // what these knobs need and no more: the page's has some to spare for the movement, which would
  // hide what the old treble still needs.
  auto sound = song(48000, 1, 3000, 0.8);
  const auto cymbals = tone(48000, 3000, 12000, 0.4);
  std::ranges::transform(sound[0], cymbals[0], sound[0].begin(), std::plus{});
  const auto room_of = [&](double treble) {
    auto player = player_of(48000, 1, set_to(1, treble));
    REQUIRE(player);
    (void)play(*player, sound);
    return player->room_db();
  };
  const double low = room_of(0), high = room_of(1);
  REQUIRE(high < low - 0.5);
  for (const double back : {600.0, 1006.0}) { // the second while the first turn is still under way
    auto player = player_of(48000, 1, set_to(1, 0));
    REQUIRE(player);
    player->make_room(low);
    const auto heard = play(*player, sound, [&](std::size_t n) {
      if (n == 1000 || static_cast<double>(n) == 1000 + back) {
        const double treble = n == 1000 ? 1 : 0;
        REQUIRE(player->set(set_to(1, treble)));
        player->make_room(treble == 1 ? high : low);
      }
      if (n == 1500 && back == 600)
        CHECK(std::fabs(player->room_db() - high) < 0.001);
    });
    CHECK(highest(heard) <= 1);
    CHECK(std::fabs(player->room_db() - low) < 0.001);
  }
}

TEST_CASE("live: a flip of the switch changes nothing at 1000 Hz, not even for a moment") {
  const auto sound = tone(48000, 1800, 1000, 0.3);
  auto player = player_of(48000, 1, set_to(0.8, 1));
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
  CHECK(db(most / least) < 0.04);
  CHECK(std::fabs(db(most / 0.3)) < 0.01);
}

TEST_CASE("live: the level comes up again slowly, and only when it is told to") {
  auto player = player_of(48000, 1, set_to(0.3, 0));
  REQUIRE(player);
  (void)play(*player, song(48000, 1, 200, 1.36));
  const double down = player->room_db();
  REQUIRE(down < -1 && down > -9);                // it has two seconds for them, at 6 dB each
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
  const auto sound = tone(48000, 1500, 100, 0.2);
  auto still = player_of(48000, 1, orange), turned = player_of(48000, 1, orange);
  REQUIRE(still && turned);
  const double calm = roughness(play(*still, sound)[0]);
  const auto heard = play(*turned, sound, [&](std::size_t n) {
    if (n % 100 == 50)
      turned->hear(static_cast<voice>(n / 100 % 3));
    if (n % 130 == 65)
      CHECK(turned->set(set_to(n % 260 > 130 ? 0 : 1, static_cast<double>(n % 5) / 4)));
  });
  CHECK_EQ(turned->room_db(), 0.0);
  std::printf("roughness %.2g still, %.2g while it is turned\n", calm, roughness(heard[0]));
  // A switch without the fade is a jump of a tenth and more; the bends where a fade begins and
  // ends are a thousandth of that.
  CHECK(roughness(heard[0]) < 5e-4);
}

TEST_CASE("live: a turned knob is heard within a tenth of a second") {
  double off = 0;
  for (const double rate : rates)
    for (const auto& [from, to] :
         {std::pair{orange, set_to(0.1, 1)}, {set_to(0, 1), red}, {red, set_to(0, 0)}}) {
      const auto second = static_cast<std::size_t>(rate / block);
      auto sound = tone(rate, 3 * second, 60, 0.1);
      const auto deep = tone(rate, 3 * second, 23, 0.05), high = tone(rate, 3 * second, 3000, 0.1);
      for (std::size_t i = 0; i < sound[0].size(); ++i)
        sound[0][i] += deep[0][i] + high[0][i];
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
  const auto sound = tone(48000, 1500, 60, 0.2);
  auto always = player_of(48000, 1, set_to(0.1, 0));
  REQUIRE(always);
  const auto wanted = play(*always, sound);
  // 0.6 s are 227 blocks: with 2 at once, while each played one adds one, they take as long.
  for (const auto& [most, settled_after] :
       {std::pair{std::size_t{0}, std::size_t{245}}, {2, 245}, {4, 95}, {SIZE_MAX, 38}}) {
    auto player = player_of(48000, 1, orange);
    REQUIRE(player);
    std::vector<float> heard = sound[0];
    std::size_t dearest = 0, all = 0;
    for (std::size_t n = 0; n < heard.size() / block; ++n) {
      if (n == 500)
        CHECK(player->set(set_to(0.1, 0)));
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
  // Sixty turns in a second, from red to 0.2, as a dragged slider sends them.
  const auto sound = tone(48000, 1125, 60, 0.1);
  auto player = player_of(48000, 1, red);
  REQUIRE(player);
  constexpr std::size_t begins = 375, turns = 60, apart = 6;
  const auto knob = [](std::size_t n) {
    return set_to(1 - 0.8 * static_cast<double>(n - begins) / (turns * apart), 0);
  };
  const auto heard = play(*player, sound, [&](std::size_t n) {
    if (n > begins && n <= begins + turns * apart && (n - begins) % apart == 0)
      CHECK(player->set(knob(n)));
  });
  const auto level = [&](std::size_t upto) { // in the last four waves before that block
    const auto end = heard[0].begin() + static_cast<std::ptrdiff_t>(upto * block);
    return db(height({{heard[0].begin(), end}}, 48000, 60, 25) / 0.1);
  };
  const auto asked = [&](std::size_t n) { return curve::of(48000, knob(n))->db(60); };
  CHECK(std::fabs(level(begins) - asked(begins)) < 0.1);
  // The knob is a little ahead of the sound, a quarter of a second or 3 dB at most.
  for (std::size_t n = begins + 100; n <= begins + turns * apart; n += 20)
    CHECK(level(n) > asked(n) && level(n) < asked(n) + 3);
  const std::size_t ends = begins + turns * apart; // and it stops where the knob does
  CHECK(std::fabs(level(ends + 75) - asked(ends)) < 0.1);
}

TEST_CASE("live: what is heard is what is saved, as loud") {
  for (const double high : {0.1, 0.9})
    for (const auto& [how, which] : {std::pair{orange, voice::contour},
                                     {set_to(0.2, 1), voice::contour},
                                     {knobs{0.8, 0.3, 1}, voice::contour},
                                     {knobs{0.6, 0, -0.7}, voice::contour},
                                     {knobs{0.8, 0, 1}, voice::boost}, // which never moves
                                     {orange, voice::boost},
                                     {set_to(0.2, 1), voice::boost}}) {
      const auto sound = song(44100, 1, 1200, high);
      chosen file(sound[0], 44100, vtr::audio_sample::format::float32); // saved in 24 bits
      wav_app::memory_result out;
      REQUIRE(file->measure_loudest(how.treble));
      const double room = file->turned_db();
      CHECK_EQ(room < 0, high > 0.5);
      REQUIRE(file->save(how, out, which));
      CHECK_EQ(file->turned_db(), room);
      auto player = player_of(44100, 1, how);
      REQUIRE(player);
      player->hear(which);
      player->make_room(room);
      (void)play(*player, channels(1, std::vector<float>(20 * block))); // while the switch glides
      const auto heard = play(*player, sound);
      const std::size_t late = player->delay() * block,
                        from = out.bytes.size() - 3 * sound[0].size();
      double most = 0;
      for (std::size_t i = late; i < sound[0].size(); ++i) {
        const std::byte* at = &out.bytes[from + 3 * (i - late)];
        const auto part = [&](int n) { return static_cast<std::uint32_t>(at[n]); };
        const auto bits = static_cast<std::int32_t>(part(0) << 8 | part(1) << 16 | part(2) << 24);
        most = std::max(most, std::fabs(static_cast<double>(heard[0][i]) - bits / 2147483648.0));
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
    wav_app::level loud = wav_app::level::steady;
  };
  for (const made& one :
       {made{44100, 2, set_to(0.8, 0), 0.25, 0x583b7d4e},
        made{96000, 1, set_to(0.35, 1), 0.5, 0x20643440},
        made{48000, 2, set_to(1, 0.4), 1.36, 0x007f4fde},
        made{48000, 2, set_to(0.8, 0.5), 0.25, 0xe118feee, voice::boost},
        made{48000, 2, set_to(0.8, 0.5), 0.25, 0x473eaf81, voice::original},
        made{44100, 2, {0.8, 0, 1}, 0.1, 0x5a53a98b},
        made{192000, 1, {0.6, 0.2, -0.5}, 0.5, 0x6f7da22c},
        made{44100, 2, {0.8, 0, 1}, 0.5, 0x88fc319d, voice::contour, wav_app::level::loud},
        made{48000, 1, set_to(1, 0.4), 0.5, 0x9f4bf6b5, voice::original, wav_app::level::loud}}) {
    auto player = player_of(one.rate, one.count, one.how);
    REQUIRE(player);
    player->hear(one.which);
    player->choose(one.loud);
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
  CHECK(!player_of(48000, 1, set_to(nan, 0)));
  CHECK(!player_of(48000, 1, set_to(0.8, nan)));
  auto player = player_of(48000, 1, {});
  REQUIRE(player);
  CHECK(!player->set(set_to(0.8, nan)));
  CHECK(!player->set(set_to(nan, 0)));
  auto sound = tone(48000, 100, 100, 0.1);
  sound[0][500] = static_cast<float>(nan);
  sound[0][501] = static_cast<float>(HUGE_VAL);
  CHECK(highest(play(*player, sound)) < 0.4); // both are silence
}

namespace {
using wav_app::level;
// A tone of 1000 Hz beside a drum of 40 Hz, struck twice a second, that needs about `over` decibels
// of room with Contour at orange. By the tone one hears how far everything is turned down.
channels drums(std::size_t blocks, double over) {
  const double low = factor(over - curve::of(48000, orange)->db(40));
  auto made = tone(48000, blocks, 1000, 0.02);
  for (std::size_t i = 0; i < made[0].size(); ++i) {
    const double t = std::fmod(static_cast<double>(i) / 48000, 0.5);
    made[0][i] += static_cast<float>(low * std::min(1.0, t * 20) * std::exp(-t * 4) *
                                     std::sin(6.283185307179586 * 40 * t));
  }
  return made;
}
// How far the tone of 1000 Hz is turned down in the `blocks` before block `n`.
double turned(const channels& heard, std::size_t n, std::size_t blocks) {
  const auto end = heard[0].begin() + static_cast<std::ptrdiff_t>(n * block);
  return db(height({{heard[0].begin(), end}}, 48000, 1000, blocks) / 0.02);
}
// The same in the last half of each second.
std::vector<double> levels(const channels& heard) {
  std::vector<double> out;
  for (std::size_t n = 375; n <= heard[0].size() / block; n += 375)
    out.push_back(turned(heard, n, 187));
  return out;
}
// One that is at the loud level when the sound begins.
owned loud_player(voice which) {
  auto player = player_of(48000, 1, orange);
  REQUIRE(player);
  player->hear(which);
  player->choose(level::loud);
  (void)play(*player, tone(48000, 400, 1000, 0));
  return player;
}
} // namespace

TEST_CASE("loud: all three are 3 dB down at first, and sink together until the drums have room") {
  const auto sound = drums(4500, 9);
  std::vector<std::vector<double>> each;
  std::vector<double> drum; // in the last second
  for (const voice which : {voice::original, voice::contour, voice::boost}) {
    auto player = loud_player(which);
    const auto heard = play(*player, sound);
    CHECK(highest(heard) <= 1);
    each.push_back(levels(heard));
    drum.push_back(db(height(heard, 48000, 40, 375)));
    std::printf("loud: %.2f dB after 1 s, %.2f after 4, %.2f after 12\n", each.back()[0],
                each.back()[3], each.back()[11]);
  }
  std::printf("loud: the drums are %.2f dB louder with Contour, %.2f with the boost\n",
              drum[1] - drum[0], drum[2] - drum[0]);
  CHECK(std::fabs(drum[1] - drum[0] - curve::of(48000, orange)->db(40)) < 0.5);
  CHECK(drum[2] - drum[0] > 5 && drum[2] < drum[1] - 1);
  const auto& alone = each[0];
  CHECK(alone[0] < -3.1 && alone[0] > -4.1); // it sinks by a decibel in the first second
  CHECK(std::fabs(alone[3] - alone[0] + 3) < 0.2);
  CHECK(alone[11] < -7 && alone[11] > -11);
  CHECK(std::fabs(alone[11] - alone[10]) < 0.01);
  // Once there is room, the switch changes nothing at 1000 Hz, as at the steady level.
  for (const auto& other : {each[1], each[2]})
    for (const std::size_t second : {10U, 11U})
      CHECK(std::fabs(other[second] - alone[second]) < 0.03);
}

TEST_CASE("loud: the song by itself is not pressed by the drums of a boost that nobody hears") {
  const auto sound = drums(1125, 9);
  for (const voice which : {voice::original, voice::contour}) {
    auto player = loud_player(which);
    const auto heard = play(*player, sound);
    // It never comes up again, but after a peak that was pressed.
    double rises = 0;
    for (std::size_t n = 60; n < 1125; ++n)
      rises = std::max(rises, turned(heard, n, 30) - turned(heard, n - 10, 30));
    std::printf("loud: 1000 Hz comes up by %.3f dB in ten blocks at most\n", rises);
    CHECK_EQ(rises > 0.5, which == voice::contour);
    CHECK(rises < 0.1 || which == voice::contour);
  }
}

TEST_CASE("loud: a flip of the switch leaves the level as it is") {
  const auto sound = drums(4500, 9), quiet = tone(48000, 750, 1000, 0.02);
  auto stays = loud_player(voice::original), turns = loud_player(voice::original);
  (void)play(*stays, sound);
  const auto heard =
      play(*turns, sound, [&](std::size_t n) { turns->hear(static_cast<voice>(n / 100 % 3)); });
  CHECK(highest(heard) <= 1);
  turns->hear(voice::original);
  (void)play(*turns, quiet);
  (void)play(*stays, quiet);
  CHECK(play(*turns, quiet) == play(*stays, quiet));
}

TEST_CASE("loud: there is room for the simple boost before anybody hears it") {
  // It is as strong at 60 Hz, and its filter leaves these two tones in step, where Contour's does
  // not: so it needs 0.9 dB more room. They come slowly, or their begin would need more than both.
  channels sound(1, std::vector<float>(4500 * block));
  for (std::size_t i = 0; i < sound[0].size(); ++i) {
    const double t = static_cast<double>(i) / 48000, turn = 6.283185307179586;
    sound[0][i] =
        static_cast<float>(std::min(1.0, t) * (0.5 * std::sin(turn * 60 * t) +
                                               0.15 * std::sin(turn * (180 * t + 11.0 / 12))));
  }
  const auto quiet = tone(48000, 375, 1000, 0.02);
  auto player = loud_player(voice::contour);
  (void)play(*player, sound);
  const double before = levels(play(*player, quiet)).back();
  player->hear(voice::boost);
  (void)play(*player, sound);
  const double after = levels(play(*player, quiet)).back();
  std::printf("loud: %.2f dB before the boost was heard, %.2f after\n", before, after);
  CHECK(before < -4);
  CHECK(std::fabs(after - before) < 0.02);
}

TEST_CASE("loud: it is never softer than the steady level where that is known") {
  const auto sound = tone(48000, 750, 1000, 0.02);
  for (const auto& [room, down] : {std::pair{0.0, 0.0}, {-1.8, -1.8}, {-12.0, -3.0}}) {
    auto player = loud_player(voice::contour);
    player->make_room(room);
    CHECK(std::fabs(levels(play(*player, sound)).back() - down) < 0.01);
    CHECK(std::fabs(player->room_db() - room) < 1e-9); // that of the steady one
  }
}

TEST_CASE("loud: a boost that only begins to run takes no room that the song does not need") {
  auto sound = tone(48000, 5000, 60, 0.6);
  const auto high = tone(48000, 5000, 1000, 0.02);
  for (std::size_t i = 0; i < sound[0].size(); ++i)
    sound[0][i] += high[0][i];
  std::array<double, 2> after{};
  for (const bool ran : {true, false}) { // the boost, from the beginning
    auto player = player_of(48000, 1, orange);
    REQUIRE(player);
    if (ran)
      player->hear(voice::boost);
    else
      CHECK(player->set(red) && player->set(orange));
    const auto heard = play(*player, sound, [&](std::size_t n) {
      if (n == 900)
        player->hear(voice::original);
      if (n == 1003)
        player->choose(level::loud);
    });
    after[ran ? 0 : 1] = turned(heard, 4900, 200);
  }
  std::printf("loud: %.2f dB with a boost that ran, %.2f with a new one\n", after[0], after[1]);
  CHECK(after[0] < -6);
  CHECK(std::fabs(after[1] - after[0]) < 0.02);
}

TEST_CASE("loud: a pause of two seconds begins anew, and nothing shorter") {
  const auto after = [](std::size_t blocks) {
    auto player = loud_player(voice::contour);
    (void)play(*player, drums(3000, 7));
    (void)play(*player, tone(48000, blocks, 1000, 0));
    return levels(play(*player, tone(48000, 750, 1000, 0.02))).back();
  };
  CHECK(after(675) < -5); // 1.8 s
  CHECK(std::fabs(after(862) + 3) < 0.05);
}

TEST_CASE("loud: from one level to the other within half a second, without a bump or a click") {
  constexpr double room = -11;
  const auto sound = tone(48000, 2400, 1000, 0.02);
  auto turns = player_of(48000, 1, orange), never = player_of(48000, 1, orange);
  REQUIRE(turns && never);
  for (live* const each : {&*turns, &*never}) {
    each->make_room(room);
    (void)play(*each, tone(48000, 400, 1000, 0));
  }
  const auto steady = play(*never, sound);
  const auto heard = play(*turns, sound, [&](std::size_t n) {
    if (n == 500 || n == 1500)
      turns->choose(n == 500 ? level::loud : level::steady);
  });
  const auto at = [&](std::size_t n) { return turned(heard, n, 6); };
  CHECK(std::fabs(at(490) - room) < 0.01);
  CHECK(std::fabs(at(500 + 195) + 3) < 0.01); // half a second
  CHECK(std::fabs(at(1500 + 195) - room) < 0.01);
  double most = -99, least = 0, step = 0;
  for (std::size_t n = 480; n < 2000; ++n) {
    most = std::max(most, at(n));
    least = std::min(least, at(n));
    step = std::max(step, std::fabs(at(n + 1) - at(n)));
  }
  std::printf("between the levels: from %.2f to %.2f dB, %.2f dB in a block at most\n", least, most,
              step);
  CHECK(most < -2.5);
  CHECK(least > room - 0.05);
  CHECK(step < 0.4);
  // Back at the steady level it is as if the other had never been.
  CHECK(std::equal(heard[0].begin() + 1800 * block, heard[0].end(),
                   steady[0].begin() + 1800 * block));
}

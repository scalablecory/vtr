// What the browser does to the module of the page in the middle of its work, and the numbers that
// it tells: natively. The sentences for each kind of file, and the results' bytes, are in
// page_test.html.
#include "memory_file.hpp"
#include <array>
#include <cmath>
#include <memory>
#include <vtr/testing/testing.hpp>

namespace {
using page = wav_app::visitor<wav_app::memory_file>;
using wav_app::voice;

// Half a second at 48 kHz of a deep square wave with a high tone on it, `height` in the first two
// channels and `others` in the rest, 16 bits.
std::vector<std::byte> song(std::uint16_t channels, double height, double others = 0) {
  constexpr std::size_t frames = 24000;
  const vtr::wav::description like{vtr::audio_sample::format::pcm_s16, channels, 48000};
  std::array<std::byte, 80> header{};
  const auto head = vtr::wav::write_header(like, frames, header);
  REQUIRE(head);
  std::vector<std::byte> made(header.begin(), header.begin() + static_cast<std::ptrdiff_t>(*head));
  for (std::size_t frame = 0; frame < frames; ++frame)
    for (unsigned channel = 0; channel < channels; ++channel) {
      constexpr std::array high{0.0, 0.4, 0.0, -0.4}; // 12 kHz, for the treble
      const double sample =
          ((frame / 400 % 2 ? 0.6 : -0.6) + high[frame % 4]) * (channel < 2 ? height : others);
      const auto bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(sample * 32767));
      made.push_back(static_cast<std::byte>(bits & 255));
      made.push_back(static_cast<std::byte>(bits >> 8));
    }
  return made;
}
struct opened {
  std::size_t reads = 0;
  std::unique_ptr<page> of;
  explicit opened(const std::vector<std::byte>& file, std::size_t fails_at = SIZE_MAX)
      : of(std::make_unique<page>(wav_app::memory_file{file, &reads, fails_at})) {}
};
// The highest of the samples of a result of 16 bits, of 1 as full scale.
double highest(const wav_app::memory_result& result) {
  double most = 0;
  for (std::size_t i = 44; i + 1 < result.bytes.size(); i += 2) {
    const auto low = static_cast<unsigned>(result.bytes[i]),
               high = static_cast<unsigned>(result.bytes[i + 1]);
    most = std::max(most, std::fabs(static_cast<std::int16_t>(low | high << 8) / 32768.0));
  }
  return most;
}
constexpr wav_app::knobs first{.bass = 0.8, .movement = 0.5};
} // namespace

TEST_CASE("visitor: a file that cannot be read any more is told at each place") {
  const auto file = song(2, 0.5);
  opened whole(file);
  wav_app::memory_result all;
  REQUIRE(whole.of->open(file.size()));
  const std::size_t header = whole.reads;
  REQUIRE(whole.of->measure_loudest());
  const std::size_t round = (whole.reads - header) / page::rounds;
  REQUIRE(whole.of->save(first, all));
  REQUIRE(round > 80);
  CHECK_EQ(whole.reads, header + (page::rounds + 2) * round); // as the page counts the progress
  for (std::size_t at = 0; at < whole.reads; at += at < header ? 1 : 7) {
    opened cut(file, at);
    wav_app::memory_result some;
    REQUIRE(!(cut.of->open(file.size()) && cut.of->measure_loudest() && cut.of->save(first, some)));
    CHECK(cut.of->said().starts_with("The browser cannot read this file any more"));
    CHECK_EQ(cut.reads, at + 1); // it stops there
  }
}

TEST_CASE("visitor: a browser without room for the result is told at each byte count") {
  const auto file = song(1, 0.5);
  opened one(file);
  REQUIRE(one.of->open(file.size()));
  for (const std::size_t room : {std::size_t{0}, std::size_t{44}, file.size() - 1}) {
    wav_app::memory_result out{.room = room};
    REQUIRE(!one.of->save(first, out));
    CHECK(one.of->said() == page::no_room);
  }
  wav_app::memory_result out{.room = file.size()};
  CHECK(one.of->save(first, out) && one.of->said().empty());
}

TEST_CASE("visitor: a level is the fewest tenths that make the highest sample fit") {
  for (const double peak : {0.0, 0.2, 0.9999, 1.0, 1.0001, 1.5, 3.98107170553497, 40.0}) {
    const double turned = wav_app::room_for(peak);
    const auto after = [&](double db) { return peak * std::pow(10, db / 20); };
    CHECK(after(turned) <= 1);
    CHECK_EQ(turned == 0, peak <= 1);
    CHECK(turned == 0 || after(turned + 0.1) > 0.9998);
    CHECK_EQ(std::round(turned * 10) / 10, turned);
  }
}

TEST_CASE("visitor: a treble has one level for each bass, movement and boost, none cut off") {
  for (const double height : {0.05, 0.99}) {
    const auto file = song(2, height);
    opened one(file);
    REQUIRE(one.of->open(file.size()));
    double last = 1;
    for (const double treble : {0.0, 0.5, 1.0}) {
      REQUIRE(one.of->measure_loudest(treble));
      const double turned = one.of->turned_db();
      CHECK_EQ(turned < 0, height > 0.5);
      CHECK(height < 0.5 || turned < last - 0.15); // the more treble, the further down
      last = turned;
      double most = 0;
      for (const voice with : {voice::contour, voice::boost})
        for (const double bass : {0.0, 0.6, 1.0})
          for (const double movement : {-1.0, 0.0, 1.0}) {
            wav_app::memory_result out;
            // Or it would refuse.
            REQUIRE(
                one.of->save({.bass = bass, .treble = treble, .movement = movement}, out, with));
            CHECK_EQ(one.of->turned_db(), turned);
            most = std::max(most, highest(out));
          }
      CHECK(height < 0.5 || most > 0.98); // the loudest of them has no room left
    }
  }
}

TEST_CASE("visitor: a note that swells is loudest as it rings, and has its room, too") {
  constexpr std::size_t head = 44, frames = 96000;
  std::vector<std::byte> file = song(1, 0);
  file.resize(head);
  for (std::size_t i = 0; i < frames; ++i) {
    const double swells = 0.9 * static_cast<double>(i) / frames;
    const double sample =
        swells * std::sin(6.283185307179586 * 22 * static_cast<double>(i) / 48000);
    const auto bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(sample * 32767));
    file.push_back(static_cast<std::byte>(bits & 255));
    file.push_back(static_cast<std::byte>(bits >> 8));
  }
  REQUIRE(vtr::wav::write_header({vtr::audio_sample::format::pcm_s16, 1, 48000}, frames, file) ==
          head);
  opened one(file);
  REQUIRE(one.of->open(file.size()) && one.of->measure_loudest());
  const double turned = one.of->turned_db();
  for (const double movement : {-1.0, 1.0}) {
    wav_app::memory_result out;
    REQUIRE(one.of->save({.bass = 1, .movement = movement}, out, voice::contour));
    CHECK_EQ(one.of->turned_db(), turned);
    CHECK_EQ(highest(out) > 0.97, movement > 0);
  }
}

TEST_CASE("visitor: knobs that need more than the level that is known get it") {
  const auto file = song(2, 0.99);
  opened one(file);
  wav_app::memory_result out, same;
  REQUIRE(one.of->open(file.size()));
  one.of->set_turned(-1);
  REQUIRE(one.of->save(first, out));
  const double needed = one.of->turned_db();
  CHECK(needed < -3);
  CHECK(highest(out) > 0.98);
  one.of->set_turned(-30); // and what is known to be enough stays
  REQUIRE(one.of->save(first, same));
  CHECK_EQ(one.of->turned_db(), -30.0);
  CHECK(highest(same) < 0.2);
}

TEST_CASE("visitor: one that is told the level writes what the one that found it writes") {
  const auto file = song(2, 0.99);
  opened finds(file), told(file);
  wav_app::memory_result one, two;
  REQUIRE(finds.of->open(file.size()) && finds.of->measure_loudest());
  const double turned = finds.of->turned_db();
  REQUIRE(turned < 0 && finds.of->save(first, one));
  REQUIRE(told.of->open(file.size()));
  CHECK_EQ(told.of->turned_db(), 0.0);
  told.of->set_turned(turned);
  REQUIRE(told.of->save(first, two));
  CHECK(one.bytes == two.bytes);
}

TEST_CASE("visitor: every channel has to fit") {
  const auto two = song(2, 0.5), five = song(5, 0.5, 0.9);
  opened few(two), more(five);
  REQUIRE(few.of->open(two.size()) && few.of->measure_loudest());
  REQUIRE(more.of->open(five.size()) && more.of->measure_loudest());
  CHECK(more.of->turned_db() < few.of->turned_db() - 4); // 0.9 against 0.5 are 5.1 dB
}

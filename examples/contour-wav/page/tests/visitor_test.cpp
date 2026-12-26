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

// Half a second at 48 kHz of a deep square wave, `height` in the first two channels and `others`
// in the rest, 16 bits.
std::vector<std::byte> song(std::uint16_t channels, double height, double others = 0) {
  constexpr std::size_t frames = 24000;
  const vtr::wav::description like{vtr::audio_sample::format::pcm_s16, channels, 48000};
  std::array<std::byte, 80> header{};
  const auto head = vtr::wav::write_header(like, frames, header);
  REQUIRE(head);
  std::vector<std::byte> made(header.begin(), header.begin() + static_cast<std::ptrdiff_t>(*head));
  for (std::size_t frame = 0; frame < frames; ++frame)
    for (unsigned channel = 0; channel < channels; ++channel) {
      const double sample = (frame / 400 % 2 ? 1 : -1) * (channel < 2 ? height : others);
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
constexpr wav_app::knobs first{},
    other{.strength = 0.6, .enhancer = {.bass_db = -6, .treble_db = 2}};
} // namespace

TEST_CASE("visitor: a file that cannot be read any more is told at each place") {
  const auto file = song(2, 0.5);
  opened whole(file);
  wav_app::memory_result all;
  REQUIRE(whole.of->open(file.size()) && whole.of->measure(first) && whole.of->apply(first, all));
  REQUIRE(whole.reads > 100);
  for (std::size_t at = 0; at < whole.reads; ++at) {
    opened cut(file, at);
    wav_app::memory_result some;
    REQUIRE(!(cut.of->open(file.size()) && cut.of->measure(first) && cut.of->apply(first, some)));
    CHECK(cut.of->said().starts_with("The browser cannot read this file any more"));
    CHECK_EQ(cut.reads, at + 1); // it stops there
  }
}

TEST_CASE("visitor: a browser without room for the result is told at each byte count") {
  const auto file = song(1, 0.5);
  opened one(file);
  REQUIRE(one.of->open(file.size()) && one.of->measure(first));
  for (const std::size_t room : {std::size_t{0}, std::size_t{44}, file.size() - 1}) {
    wav_app::memory_result out{.room = room};
    REQUIRE(!one.of->apply(first, out));
    CHECK(one.of->said() == page::no_room);
  }
  wav_app::memory_result out{.room = file.size()};
  CHECK(one.of->apply(first, out) && one.of->said().empty());
}

TEST_CASE("visitor: what would be cut off is turned down by the fewest tenths, and no other") {
  for (const double height : {0.2, 0.7, 0.99}) {
    const auto file = song(2, height);
    opened one(file);
    REQUIRE(one.of->open(file.size()) && one.of->measure(first));
    const double turned = one.of->turned_db(), peak = one.of->peak();
    CHECK(peak > height); // more bass
    const auto after = [&](double db) { return peak * std::pow(10, db / 20); };
    CHECK(after(turned) <= 1);
    CHECK((turned == 0) == (peak <= 1));
    CHECK(turned == 0 || after(turned + 0.1) > 1);
    CHECK_EQ(std::round(turned * 10) / 10, turned);
  }
}

TEST_CASE("visitor: the simple boost fits too, and `hold` is not its") {
  const auto file = song(2, 0.99);
  wav_app::knobs held = first;
  held.enhancer.hold = true;
  wav_app::memory_result plain, with_hold;
  for (const auto& [how, out] : {std::pair{&first, &plain}, {&held, &with_hold}}) {
    opened one(file);
    REQUIRE(one.of->open(file.size()) && one.of->measure(*how, wav_app::voice::boost));
    CHECK(one.of->turned_db() < 0);
    REQUIRE(one.of->apply(*how, *out, wav_app::voice::boost)); // it refuses what is too loud
  }
  CHECK(plain.bytes == with_hold.bytes);
}

TEST_CASE("visitor: other knobs on the same file tell what a new visitor tells") {
  const auto file = song(2, 0.7);
  opened both(file), fresh(file);
  REQUIRE(both.of->open(file.size()) && both.of->measure(first) && both.of->measure(other));
  REQUIRE(fresh.of->open(file.size()) && fresh.of->measure(other));
  CHECK_EQ(both.of->turned_db(), fresh.of->turned_db());
  CHECK_EQ(both.of->peak(), fresh.of->peak());
}

TEST_CASE("visitor: one that is told the peak writes what the one that found it writes") {
  const auto file = song(2, 0.99);
  opened finds(file), told(file);
  wav_app::memory_result one, two;
  REQUIRE(finds.of->open(file.size()) && finds.of->measure(first) && finds.of->apply(first, one));
  REQUIRE(finds.of->turned_db() < 0);
  REQUIRE(told.of->open(file.size()));
  told.of->set_peak(finds.of->peak());
  REQUIRE(told.of->apply(first, two));
  CHECK(one.bytes == two.bytes);
}

TEST_CASE("visitor: every channel has to fit") {
  const auto two = song(2, 0.5), five = song(5, 0.5, 0.9);
  opened few(two), more(five);
  REQUIRE(few.of->open(two.size()) && few.of->measure(first));
  REQUIRE(more.of->open(five.size()) && more.of->measure(first));
  CHECK(more.of->peak() > 1.5 * few.of->peak());
  CHECK_EQ(few.of->file_peak(), 1.0); // whole numbers: nobody looked
}

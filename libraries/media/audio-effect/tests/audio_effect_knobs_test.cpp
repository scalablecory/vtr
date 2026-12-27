// The list of an effect's knobs, its table, and where they may stand (vtr/audio_effect/knobs.hpp).
#include "fixture.hpp"
#include <limits>
#include <string_view>
#include <vtr/testing/testing.hpp>

using namespace audio_effect_test;
namespace fx = vtr::audio_effect;

namespace {
constexpr double no_number = std::numeric_limits<double>::quiet_NaN();

struct plain {}; // no knobs at all
struct changed { // which had three other knobs before
  double low = 0, high = 1;
  static constexpr auto knobs = fx::knobs(&changed::low, "low", 0, 1, &changed::high, "high", 0, 1);
  static constexpr unsigned retired_knobs = 3;
};
} // namespace

TEST_CASE("knobs: each has a place of its own in what is stored, behind those that are retired") {
  const auto all = fx::host::dials_of<tint>;
  for (unsigned i = 0; i < all.size(); ++i)
    CHECK_EQ(all[i].place, i);
  const auto later = fx::host::dials_of<changed>;
  CHECK_EQ(later[0].place, 3u);
  CHECK_EQ(later[1].place, 4u);
}

TEST_CASE("knobs: the list has each field with its name, its stops and where it starts") {
  const auto all = fx::host::dials_of<tint>;
  REQUIRE(all.size() == 3u);
  CHECK(all[0].name == "louder" && !all[0].is_switch);
  CHECK_EQ(all[0].least, -12.0);
  CHECK_EQ(all[0].most, 12.0);
  CHECK_EQ(all[0].first, 6.0);
  CHECK(all[1].name == "thin" && all[1].is_switch);
  CHECK_EQ(all[1].least, 0.0);
  CHECK_EQ(all[1].most, 1.0);
  CHECK_EQ(all[1].first, 1.0);
  CHECK(all[2].name == "at");
  CHECK_EQ(all[2].first, 200.0);
  CHECK_EQ(fx::host::dials_of<plain>.size(), 0u);
}

TEST_CASE("knobs: beyond a stop a knob stands at the stop, and no number is where it started") {
  const auto good = fx::positions<tint>{.knobs = {.louder = 40, .thin = false, .at = -3},
                                        .strength = 7,
                                        .on = false}
                        .within_stops();
  CHECK_EQ(good.knobs.louder, 12.0);
  CHECK(!good.knobs.thin);
  CHECK_EQ(good.knobs.at, 100.0);
  CHECK_EQ(good.strength, 1.0);
  CHECK(!good.on);
  const auto none =
      fx::positions<tint>{.knobs = {.louder = no_number, .at = no_number}, .strength = no_number}
          .within_stops();
  CHECK_EQ(none.knobs.louder, 6.0);
  CHECK_EQ(none.knobs.at, 200.0);
  CHECK_EQ(none.strength, 1.0);
  CHECK(none.on);
  CHECK_EQ(fx::positions<tint>{.strength = -1}.within_stops().strength, 0.0);
}

TEST_CASE("knobs: a choice has names, is stored as a number, and stays when there is no such one") {
  const auto all = fx::host::dials_of<roomy>;
  REQUIRE(all.size() == 3u);
  CHECK(all[1].name == "room" && !all[1].is_switch);
  CHECK_EQ(all[1].least, 0.0);
  CHECK_EQ(all[1].most, 3.0);
  CHECK_EQ(all[1].first, 0.0);
  CHECK_EQ(all[1].place, 1u);
  REQUIRE(all[1].names.size() == 4u);
  CHECK(all[1].names[3] == "gives way");
  CHECK(all[0].names.empty() && all[2].names.empty() && all[2].name == "louder");
  const auto& knob = roomy::knobs[1];
  roomy how;
  for (const double place : {3.0, 1.0, 0.0, 2.0}) {
    knob.put(how, place);
    CHECK_EQ(static_cast<double>(how.room), place);
    CHECK_EQ(knob.get(how), place);
  }
  for (const double none : {4.0, -1.0, 1.5, 1e300, -1e300, no_number}) {
    knob.put(how, none);
    CHECK(how.room == audio::way::sinks);
  }
  how.room = static_cast<audio::way>(9);
  CHECK(fx::positions<roomy>{.knobs = how}.within_stops().knobs.room == audio::way::full);
}

TEST_CASE("knobs: a UUID is read in the order of its digits, and nothing else is one") {
  const auto id = fx::host::read_id(tint::about.id);
  REQUIRE(id.has_value());
  const std::array<std::uint8_t, 16> want{0x01, 0x23, 0xab, 0xcd, 0x45, 0x67, 0x89, 0xef,
                                          0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
  CHECK(*id == want);
  using std::string_view;
  for (const string_view bad : {string_view(""), string_view("0123abcd-4567-89ef-0011-22334455667"),
                                string_view("0123abcd-4567-89ef-0011-2233445566777"),
                                string_view("0123abcd+4567-89ef-0011-223344556677"),
                                string_view("0123abcg-4567-89ef-0011-223344556677"),
                                string_view("0123abcd-4567-89ef-00-1223344556677"),
                                string_view("{123abcd-4567-89ef-0011-22334455667}")})
    CHECK(!fx::host::read_id(bad));
}

TEST_CASE("knobs: a system's half reaches the effect through the table alone") {
  constexpr fx::host::table table = fx::host::table_of<tint>(2, 7);
  CHECK_EQ(table.major, 2);
  CHECK_EQ(table.minor, 7);
  CHECK(std::string_view(table.about.name) == "Tint");
  REQUIRE(table.dials.size() == 3u);
  const std::array<double, 3> at{0, 0, 500};
  alignas(table.align) std::array<std::byte, table.bytes> room{};
  table.make(room.data(), {48000, 2}, {.on = true, .strength = 1, .knobs = at});
  CHECK(table.refused(room.data()) == nullptr);
  CHECK_EQ(table.delay(room.data()), 0u);
  auto got = noise(960);
  auto want = got;
  audio::chain itself{audio::stereo(48000), audio::high_pass(20_Hz), audio::gain(0_dB)};
  itself.process(want);
  CHECK(!table.process(room.data(), got, false));
  CHECK(got == want);
  // Off, by a turn: after the glide it is the sound as it came.
  CHECK(!table.turn(room.data(), {.on = false, .strength = 1, .knobs = at}));
  got = noise(9600);
  want = got;
  table.process(room.data(), got, false);
  CHECK(std::equal(got.end() - 960, got.end(), want.end() - 960));
  table.end(room.data());
}

// The words and sentences of `contour`, on a computer of the test: its outputs' settings are
// those of the test's engine, with contour_effect.dll in it.
#include "contour_command.hpp"

#include <cmath>
#include <deque>
#include <initializer_list>
#include <vtr/audio_effect/testing/engine.hpp>
#include <vtr/testing/testing.hpp>

namespace {
namespace fx = vtr::audio_effect;
using contour_command::answer;
using fx::testing::engine;

struct desk final : contour_command::computer {
  std::vector<fx::output> all;
  std::deque<engine> engines; // one for each output
  bool has_contour = true;
  int opened = 0;
  enum { well, untold, gone, no_right } fault = well;

  explicit desk(std::initializer_list<const char*> names) {
    for (const char* name : names) {
      all.push_back({.id = std::to_string(all.size()),
                     .name = name,
                     .is_default = all.empty(),
                     .format = {.rate = 48000, .channels = 2}});
      engines.emplace_back("contour_effect.dll", contour_effect::about.id);
    }
  }
  std::vector<fx::output> outputs() override {
    if (fault == untold)
      vtr::raise<vtr::io_failure>(fx::output_error::untold);
    return all;
  }
  bool installed() override { return has_contour; }
  fx::settings<contour_effect> open(const fx::output& of) override {
    ++opened;
    if (fault == gone)
      vtr::raise<vtr::state_conflict>(fx::output_error::gone);
    if (fault == no_right)
      vtr::raise<vtr::state_conflict>(fx::settings_error::no_right);
    return settings(std::stoul(of.id));
  }
  fx::settings<contour_effect> settings(std::size_t which) {
    return fx::settings<contour_effect>(engines[which].store());
  }
  answer say(std::initializer_list<std::string_view> words) {
    return contour_command::run({words.begin(), words.size()}, *this);
  }
};
bool holds(const answer& got, std::string_view text) {
  return got.text.find(text) != std::string::npos;
}
} // namespace

TEST_CASE("contour command: status shows every output, the default one first") {
  desk here{"Speakers", "Headphones"};
  here.settings(1).save({.bass = -6, .treble = 1.5, .hold = true});
  here.settings(1).set_strength(0.5);
  here.settings(1).turn_off();
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK_EQ(got.text, std::string("Speakers (the default output)\n"
                                 "  Contour is on, at strength 1\n"
                                 "  bass 5 dB, treble 4 dB, loud bass is not held back\n"
                                 "Headphones\n"
                                 "  Contour is off, at strength 0.5\n"
                                 "  bass -6 dB, treble 1.5 dB, loud bass is held back\n"));
}

TEST_CASE("contour command: each verb changes its own setting, on the default output") {
  desk here{"Speakers", "Headphones"};
  const auto now = [&] { return here.settings(0).load(); };
  CHECK_EQ(here.say({"bass", "-3.5"}).text,
           std::string("Speakers (the default output)\n"
                       "  Contour is on, at strength 1\n"
                       "  bass -3.5 dB, treble 4 dB, loud bass is not held back\n"));
  CHECK(now().bass == -3.5 && now().treble == 4 && !now().hold);
  CHECK_EQ(here.say({"treble", "+6"}).status, 0);
  CHECK(now().bass == -3.5 && now().treble == 6 && !now().hold);
  CHECK_EQ(here.say({"hold", "on"}).status, 0);
  CHECK(now().bass == -3.5 && now().treble == 6 && now().hold);
  CHECK_EQ(here.say({"hold", "off"}).status, 0);
  CHECK(!now().hold);
  CHECK_EQ(here.say({"strength", "0.25"}).status, 0);
  CHECK_EQ(here.settings(0).strength(), 0.25);
  CHECK_EQ(here.say({"off"}).status, 0);
  CHECK(!here.settings(0).is_on());
  CHECK_EQ(here.say({"on"}).status, 0);
  CHECK(here.settings(0).is_on());
  CHECK_EQ(here.settings(1).load().bass, 5.0);
  CHECK_EQ(here.settings(1).strength(), 1.0);
}

TEST_CASE("contour command: another output is meant by a part of its name") {
  desk here{"Speakers (Card)", "Headphones (Card)", "Headphones (Card) 2"};
  CHECK_EQ(here.say({"--output", "SPEAK", "bass", "1"}).status, 0);
  CHECK_EQ(here.settings(0).load().bass, 1.0);
  // The whole name of one that is a part of another's.
  CHECK_EQ(here.say({"bass", "2", "--output", "headphones (card)"}).status, 0);
  CHECK_EQ(here.settings(1).load().bass, 2.0);
  CHECK_EQ(here.settings(2).load().bass, 5.0);
  const answer one = here.say({"status", "--output", "2"});
  CHECK(holds(one, "Headphones (Card) 2\n") && !holds(one, "Speakers"));

  const int before = here.opened;
  const answer many = here.say({"bass", "3", "--output", "phones"});
  CHECK_EQ(many.status, 1);
  CHECK_EQ(many.text, std::string("\"phones\" may be each of these:\n"
                                  "  Headphones (Card)\n"
                                  "  Headphones (Card) 2\n"));
  const answer none = here.say({"bass", "3", "--output", "screen"});
  CHECK_EQ(none.status, 1);
  CHECK(holds(none, "No output has \"screen\" in its name. There are:\n"
                    "  Speakers (Card) (the default output)\n"));
  CHECK_EQ(here.opened, before);
}

TEST_CASE("contour command: without Contour, status says so and nothing is opened") {
  desk here{"Speakers", "Headphones"};
  here.has_contour = false;
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK_EQ(got.text, std::string("Contour is not installed on this computer. The sound of these "
                                 "outputs is as Windows makes it:\n"
                                 "  Speakers (the default output)\n"
                                 "  Headphones\n"));
  for (const auto word : {"on", "off"})
    CHECK_EQ(here.say({word}).status, 1);
  const answer bass = here.say({"bass", "5"});
  CHECK_EQ(bass.status, 1);
  CHECK(holds(bass, "not installed") && holds(bass, "nothing was changed"));
  CHECK_EQ(here.opened, 0);
}

TEST_CASE("contour command: what is not understood changes nothing and says why") {
  desk here{"Speakers"};
  const auto refused = [&](std::initializer_list<std::string_view> words, std::string_view why) {
    const answer got = here.say(words);
    CHECK_EQ(got.status, 2);
    CHECK(holds(got, why));
    CHECK(holds(got, "contour help"));
  };
  refused({"loud"}, "There is no \"loud\" here.");
  refused({"bass"}, "bass wants a number");
  refused({"bass", "--output", "Speakers"}, "bass wants a number");
  refused({"hold"}, "hold wants on or off");
  refused({"hold", "yes"}, "\"yes\" is not on or off.");
  for (const auto word : {"", "much", "5dB", "4,5", "+", "+-5", "--5", "1e999"})
    refused({"bass", word}, "is not a number");
  refused({"bass", "5.6"}, "bass goes from -11.7 to 5.5.");
  refused({"bass", "-11.8"}, "bass goes from -11.7 to 5.5.");
  refused({"treble", "-1"}, "treble goes from 0 to 6.4.");
  refused({"treble", "nan"}, "treble goes from 0 to 6.4.");
  refused({"strength", "1.01"}, "strength goes from 0 to 1.");
  refused({"bass", "3", "treble", "2"}, "\"treble\" is too much");
  refused({"on", "off"}, "\"off\" is too much");
  refused({"on", "--output"}, "--output wants one name");
  refused({"on", "--output", ""}, "--output wants one name");
  refused({"on", "--output", "a", "--output", "b"}, "--output wants one name");
  refused({"--output", "Speakers"}, "What is to be done");
  CHECK_EQ(here.opened, 0);
}

TEST_CASE("contour command: the stops themselves are taken") {
  desk here{"Speakers"};
  for (const auto word : {"-11.7", "5.5"})
    CHECK_EQ(here.say({"bass", word}).status, 0);
  for (const auto word : {"0", "6.4"})
    CHECK_EQ(here.say({"treble", word}).status, 0);
  for (const auto word : {"0", "1"})
    CHECK_EQ(here.say({"strength", word}).status, 0);
  CHECK(here.settings(0).load().bass == 5.5 && here.settings(0).load().treble == 6.4);
}

TEST_CASE("contour command: help names every verb and each knob's stops") {
  desk here{"Speakers"};
  const answer got = here.say({});
  CHECK_EQ(got.status, 0);
  CHECK(here.say({"help"}).text == got.text && here.say({"--help"}).text == got.text);
  for (const auto word :
       {"status", "on ", "off", "strength", "hold", "--output NAME", "cannot install"})
    CHECK(holds(got, word));
  for (const auto& knob : contour_effect::knobs) {
    CHECK(holds(got, "contour " + std::string(knob.name)));
    if (knob.name == "hold")
      continue;
    char stops[64];
    std::snprintf(stops, sizeof(stops), "decibels, from %g to %g\n", knob.least, knob.most);
    CHECK(holds(got, stops));
  }
}

TEST_CASE("contour command: a computer that fails is told of in a sentence") {
  desk here{"Speakers"};
  here.fault = desk::untold;
  CHECK_EQ(here.say({"status"}).status, 1);
  CHECK(holds(here.say({"status"}), "This cannot be told: Windows does not say"));
  here.fault = desk::gone;
  CHECK(holds(here.say({"status"}), "Speakers (the default output)\n  this output is no longer"));
  CHECK_EQ(here.say({"status"}).status, 1);
  here.fault = desk::no_right;
  const answer got = here.say({"bass", "1"});
  CHECK_EQ(got.status, 1);
  CHECK(holds(got, "Nothing was changed: "));
  here.fault = desk::well;
  CHECK_EQ(here.settings(0).load().bass, 5.0);
}

TEST_CASE("contour command: without an output, or a default one, nothing is guessed") {
  desk none{};
  CHECK_EQ(none.say({"status"}).status, 1);
  CHECK_EQ(none.say({"on"}).text, std::string("Nothing is connected that could play now.\n"));
  none.has_contour = false;
  CHECK(holds(none.say({"status"}), "Contour is not installed"));
  desk here{"Speakers", ""};
  here.all[0].is_default = false;
  CHECK_EQ(here.say({"bass", "1"}).status, 1);
  CHECK(holds(here.say({"bass", "1"}), "no default output"));
  CHECK_EQ(here.opened, 0);
  CHECK_EQ(here.say({"status"}).status, 0);
  CHECK(holds(here.say({"status"}), "an output without a name\n"));
  CHECK_EQ(here.say({"bass", "1", "--output", "speakers"}).status, 0);
  CHECK_EQ(here.settings(0).load().bass, 1.0);
}

TEST_CASE("contour command: status says when an output's format lets nothing be heard") {
  desk here{"Speakers", "Wall", "Unknown"};
  here.all[1].format.channels = 12;
  here.all[2].format = {};
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  const auto wall = got.text.find("Wall"), unknown = got.text.find("Unknown");
  const auto why = got.text.find("it cannot be heard here: ");
  CHECK(wall < why && why < unknown);
  CHECK(got.text.find("it cannot be heard", unknown) == std::string::npos);
}

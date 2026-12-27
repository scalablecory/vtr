// The words and sentences of `contour`, on a computer of the test: its outputs' settings are
// those of the test's engine, with contour_effect.dll in it.
#include "contour_command.hpp"

#include <cmath>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <vtr/audio_effect/testing/engine.hpp>
#include <vtr/testing/testing.hpp>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// Above, the order counts.
#include <mmdeviceapi.h>

namespace {
namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;
using contour_command::answer;
using fx::testing::engine;

// The store of an output for a user who may change the settings, and may not write into the part
// that Windows forgets.
struct store_without_asking final : IAudioSystemEffectsPropertyStore {
  explicit store_without_asking(IAudioSystemEffectsPropertyStore& real) : is(real) {}
  STDMETHODIMP QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP OpenDefaultPropertyStore(DWORD how, IPropertyStore** out) override {
    return is.OpenDefaultPropertyStore(how, out);
  }
  STDMETHODIMP OpenUserPropertyStore(DWORD how, IPropertyStore** out) override {
    return is.OpenUserPropertyStore(how, out);
  }
  STDMETHODIMP OpenVolatilePropertyStore(DWORD how, IPropertyStore** out) override {
    return how == STGM_READ ? is.OpenVolatilePropertyStore(how, out) : E_ACCESSDENIED;
  }
  STDMETHODIMP ResetUserPropertyStore() override { return E_ACCESSDENIED; }
  STDMETHODIMP ResetVolatilePropertyStore() override { return E_ACCESSDENIED; }
  STDMETHODIMP RegisterPropertyChangeNotification(
      IAudioSystemEffectsPropertyChangeNotificationClient*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnregisterPropertyChangeNotification(
      IAudioSystemEffectsPropertyChangeNotificationClient*) override {
    return E_NOTIMPL;
  }
  IAudioSystemEffectsPropertyStore& is;
};
// The keys of Contour that have a value in one part of an output's store. `question` is the one
// under which a program asks: `question_key` in audio-effect-windows' src/store.hpp.
constexpr DWORD question = 1001;
std::vector<DWORD> written(engine& on, bool kept) {
  const std::string_view digits = contour_effect::about.id;
  GUID id{};
  REQUIRE(CLSIDFromString((L"{" + std::wstring(digits.begin(), digits.end()) + L"}").c_str(),
                          &id) == S_OK);
  IPropertyStore* part = nullptr;
  REQUIRE((kept ? on.store().OpenUserPropertyStore(STGM_READ, &part)
                : on.store().OpenVolatilePropertyStore(STGM_READ, &part)) == S_OK);
  std::vector<DWORD> found;
  for (DWORD key = 0; key < 1100; ++key) {
    PROPVARIANT value{};
    if (part->GetValue({id, key}, &value) == S_OK && value.vt != VT_EMPTY)
      found.push_back(key);
  }
  part->Release();
  return found;
}
// A deep tone at this level, or nothing at all, through the effect: stereo at 48000 Hz.
void play(engine& through, double seconds, double level) {
  std::vector<float> block(960);
  for (int n = 0, frame = 0; n < static_cast<int>(seconds * 100); ++n) {
    for (std::size_t i = 0; i < block.size(); i += 2, ++frame)
      block[i] = block[i + 1] =
          static_cast<float>(level * std::sin(6.283185307179586 * 25 * (frame % 48000) / 48000));
    through.process(block);
  }
}
// The number behind these words, or -1.
double number_behind(const std::string& text, std::string_view words) {
  const auto at = text.find(words);
  return at == std::string::npos ? -1 : std::strtod(text.c_str() + at + words.size(), nullptr);
}

struct desk final : contour_command::computer {
  std::vector<fx::output> all;
  std::deque<engine> engines; // one for each output
  bool has_contour = true;
  int opened = 0;
  enum { well, untold, gone, no_right } fault = well;
  std::optional<std::size_t> only_on; // the other outputs do not have Contour

  // An installation: what it does, and what it is asked.
  bool administrator = true, there = false, yes = true, allowed = true;
  std::optional<fx::install_error> look_refuses, fails;
  std::optional<std::string> refused_id; // the one output that `look_refuses` is for, or all
  fx::install_look looks;
  fx::install_end ends = fx::install_end::heard;
  contour_command::trouble its_trouble;
  std::vector<std::string> done; // "install 0", "remove", and the words for the administrator
  std::string told;              // before the answer
  int asked = 0;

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
    if (only_on && std::to_string(*only_on) != of.id)
      vtr::raise<vtr::state_conflict>(fx::settings_error::elsewhere);
    if (!may_ask)
      return fx::settings<contour_effect>(*shut.emplace_back(
          std::make_unique<store_without_asking>(engines[std::stoul(of.id)].store())));
    return settings(std::stoul(of.id));
  }
  bool may_ask = true;
  std::vector<std::unique_ptr<store_without_asking>> shut;

  bool may() override { return administrator; }
  bool is_there() override { return there; }
  fx::install_look look(const fx::output& at) override {
    if (look_refuses && refused_id.value_or(at.id) == at.id)
      vtr::raise<vtr::state_conflict>(*look_refuses);
    return looks;
  }
  fx::install_end install(const fx::output& at, const fx::install_progress& progress) override {
    done.push_back("install " + at.id);
    steps(progress);
    return ends;
  }
  void remove(const fx::install_progress& progress) override {
    done.emplace_back("remove");
    steps(progress);
  }
  void steps(const fx::install_progress& progress) {
    for (int step = 0; step <= static_cast<int>(fx::install_step::heard); ++step)
      progress(static_cast<fx::install_step>(step));
    if (fails)
      vtr::raise<vtr::io_failure>(*fails);
  }
  contour_command::trouble last_trouble() override { return its_trouble; }
  void say(const std::string& text) override { told += text; }
  bool says_yes() override {
    ++asked;
    return yes;
  }
  answer as_administrator(const std::vector<std::string>& words) override {
    std::string line = "administrator:";
    for (const auto& word : words)
      line += " " + word;
    done.push_back(line);
    return allowed ? answer{0, ""} : answer{1, "not allowed\n"};
  }

  fx::settings<contour_effect> settings(std::size_t which) {
    return fx::settings<contour_effect>(engines[which].store());
  }
  answer say(std::initializer_list<std::string_view> words) {
    return contour_command::run({words.begin(), words.size()}, *this);
  }
};
// The knobs that Contour had: bass and treble in decibels, and a switch.
struct in_decibels {
  static constexpr fx::about about = contour_effect::about;
  double bass = 5, treble = 4;
  bool hold = false;
  static constexpr auto knobs =
      fx::knobs(&in_decibels::bass, "bass", -11.7, 5.5, &in_decibels::treble, "treble", 0, 6.4,
                &in_decibels::hold, "hold");
};
// The same places in the store, from a program whose movement had other stops.
struct foreign {
  static constexpr fx::about about = contour_effect::about;
  double bass = 0.8, treble = 0, movement = 0;
  static constexpr auto knobs = fx::knobs(&foreign::bass, "bass", 0, 1, &foreign::treble, "treble",
                                          0, 1, &foreign::movement, "movement", -9, 9);
  static constexpr unsigned retired_knobs = contour_effect::retired_knobs;
};
bool holds(const answer& got, std::string_view text) {
  return got.text.find(text) != std::string::npos;
}
} // namespace

TEST_CASE("contour command: status shows every output, the default one first") {
  desk here{"Speakers", "Headphones"};
  here.settings(1).save({.bass = 1, .treble = 0.25});
  here.settings(1).set_strength(0.5);
  here.settings(1).turn_off();
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK_EQ(got.text, std::string("Speakers (the default output)\n"
                                 "  Contour is on, at strength 1\n"
                                 "  bass 0.6, treble 0, movement 0 (still)\n"
                                 "  the rest of the sound is 8.6 dB softer, to make room for that\n"
                                 "  no sound has gone through it since Windows started\n"
                                 "Headphones\n"
                                 "  Contour is off, at strength 0.5\n"
                                 "  bass 1, treble 0.25, movement 0 (still)\n"
                                 "  no sound has gone through it since Windows started\n"));
  // It says "on" of what is set, and beside it whether the engine has run it.
  here.engines[0].start({.rate = 48000, .channels = 2});
  CHECK(!holds(here.say({"status", "--output", "Speakers"}), "no sound has gone"));
  CHECK(holds(here.say({"status", "--output", "Headphones"}), "no sound has gone"));
  here.engines[0].stop();
}

TEST_CASE(
    "contour command: help is the text in contour_help.out, and asks nothing of the computer") {
  std::string beside(1000, '\0'); // the test itself, whatever folder it is started in
  beside.resize(GetModuleFileNameA(nullptr, beside.data(), 1000));
  beside.erase(beside.find_last_of('\\') + 1);
  std::ifstream file(beside + "contour_help.out", std::ios::binary);
  const std::string want(std::istreambuf_iterator<char>(file), {});
  REQUIRE(want.size() > 100);
  desk here{"Speakers"};
  for (const auto word : {"help", "--help", "/?"}) {
    const answer got = here.say({word});
    CHECK_EQ(got.status, 0);
    CHECK_EQ(got.text, want);
  }
  CHECK_EQ(here.opened, 0);
  CHECK(here.told.empty());
}

TEST_CASE("contour command: what the knobs in decibels left in the store is not read as 0 to 1") {
  desk here{"Speakers"};
  fx::settings<in_decibels> before(here.engines[0].store());
  before.save({.bass = 5, .treble = 3, .hold = true});
  before.set_strength(0.5);
  CHECK(holds(here.say({"status"}), "at strength 0.5\n  bass 0.6, treble 0, movement 0 (still)\n"));
  // The effect in the engine reads it the same way: 1 kHz is as with nothing stored.
  desk empty{"Speakers"};
  empty.settings(0).set_strength(0.5);
  std::vector<float> with(960), without;
  for (std::size_t i = 0; i < with.size(); ++i)
    with[i] = 0.1F * std::sin(0.13F * static_cast<float>(i / 2));
  without = with;
  const auto through = [](desk& on, std::vector<float>& block) {
    on.engines[0].start({.rate = 48000, .channels = 2});
    on.engines[0].process(block);
    on.engines[0].stop();
  };
  through(here, with);
  through(empty, without);
  CHECK(with == without);
  // And a new setting leaves the old ones alone.
  CHECK_EQ(here.say({"bass", "0.8"}).status, 0);
  CHECK_EQ(here.settings(0).load().bass, 0.8);
  CHECK_EQ(before.load().bass, 5.0);
  CHECK(before.load().hold);
}

TEST_CASE("contour command: without a name, the output is meant that has Contour") {
  desk here{"Speakers", "Headphones"};
  here.only_on = 1;
  CHECK_EQ(here.say({"bass", "0.4"}).status, 0);
  CHECK_EQ(here.settings(1).load().bass, 0.4);
  CHECK_EQ(here.settings(0).load().bass, 0.6);
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK(holds(got, "Speakers (the default output)\n  as Windows makes it, without Contour\n"));
  CHECK(holds(got, "Headphones\n  Contour is on"));
  const answer wrong = here.say({"bass", "0.3", "--output", "Speakers"});
  CHECK_EQ(wrong.status, 1);
  CHECK(holds(wrong, "Nothing was changed: this effect is not on this output"));
}

TEST_CASE("contour command: install tells what it does, asks, and does it on that output") {
  desk here{"Speakers", "Headphones"};
  here.has_contour = false;
  const answer got = here.say({"install", "--output", "phones"});
  CHECK_EQ(got.status, 0);
  CHECK(holds(got, "Contour is on: Windows runs it."));
  CHECK(here.done == std::vector<std::string>{"install 1"});
  CHECK_EQ(here.asked, 1);
  const answer told{0, here.told};
  CHECK(holds(told, "added to this output of Windows:\n\n  Headphones\n\n"));
  for (const auto word :
       {"for itself passes it by", "8.6 dB softer, to make room for the bass",
        "Copy-protected films were not tried", "All sound stops", "close it and open it again",
        "a new one", "Windows' own effects", "A certificate is made",
        "A second card of the same model gets\n  it too", "its key is\n  deleted",
        "as the maker of any program or driver", "If the power goes", "ends after a day",
        "virtual machine only", "\"contour remove\"", "then restart the computer",
        "Install Contour? [y/N] "})
    CHECK(holds(told, word));
  CHECK(!holds(told, "permission"));
  CHECK(!holds(told, "stay on beside it"));
  here.looks.makers_effects = true;
  here.told.clear();
  (void)here.say({"install"});
  CHECK(here.told.find("The sound card's own effects stay on beside it.") != std::string::npos);
  CHECK(here.done.back() == "install 0");
}

TEST_CASE("contour command: no answer, or another one than yes, changes nothing") {
  desk here{"Speakers"};
  here.there = true;
  here.yes = false;
  for (const auto word : {"install", "remove"}) {
    const answer got = here.say({word});
    CHECK_EQ(got.status, 1);
    CHECK_EQ(got.text, std::string("Nothing was changed.\n"));
    CHECK(here.done.empty());
    CHECK_EQ(here.say({word, "--yes"}).status, 0); // which is not asked
    CHECK_EQ(here.done.size(), 1u);
    here.done.clear();
  }
  CHECK_EQ(here.asked, 2);
}

TEST_CASE("contour command: without the rights it asks first, and Windows does then") {
  desk here{"Speakers", "Headphones"};
  here.there = true;
  here.administrator = false;
  const answer got = here.say({"install", "--output", "phones"});
  CHECK_EQ(got.status, 0);
  CHECK(got.text.empty()); // the other program has said it
  CHECK(here.done == std::vector<std::string>{"administrator: install --yes --output-id 1"});
  CHECK(here.told.find("ask for an administrator's permission") != std::string::npos);
  (void)here.say({"remove"});
  CHECK(here.done.back() == "administrator: remove --yes");
  here.allowed = false;
  CHECK_EQ(here.say({"install", "--yes"}).status, 1);
  // What the other one is started with.
  here.administrator = true;
  here.done.clear();
  CHECK_EQ(here.say({"install", "--yes", "--output-id", "1"}).status, 0);
  CHECK(here.done == std::vector<std::string>{"install 1"});
  CHECK_EQ(here.say({"install", "--yes", "--output-id", "7"}).status, 1);
  CHECK_EQ(here.done.size(), 1u);
}

TEST_CASE("contour command: what cannot be installed is refused before anything is asked") {
  desk here{"Speakers"};
  const auto refused = [&](std::string_view why) {
    const answer got = here.say({"install"});
    CHECK_EQ(got.status, 1);
    CHECK(holds(got, why));
  };
  here.look_refuses = fx::install_error::installed;
  refused("Remove it there first: \"contour remove\".");
  here.look_refuses = fx::install_error::makers_effects;
  refused("one of the two could not be heard");
  here.look_refuses = fx::install_error::other_card;
  refused("Bluetooth and virtual outputs were not tried");
  here.look_refuses = fx::install_error::app_control;
  refused("Nothing was changed: Smart App Control is on");
  here.look_refuses.reset();
  here.all[0].format.channels = 12;
  refused("Contour could not be heard here: ");
  here.all[0].is_default = false;
  refused("no default output");
  CHECK_EQ(here.asked, 0);
  CHECK(here.done.empty());
}

TEST_CASE("contour command: an installation that ends otherwise says what is so now") {
  desk here{"Speakers"};
  here.ends = fx::install_end::not_tried;
  answer got = here.say({"install"});
  CHECK_EQ(got.status, 0);
  CHECK(holds(got, "it was not heard yet") && !holds(got, "Contour is on"));
  here.its_trouble = {.step = fx::install_step::card, .code = 0x800B0109, .wants_restart = true};
  here.fails = fx::install_error::windows;
  got = here.say({"install"});
  CHECK_EQ(got.status, 1);
  CHECK(holds(got, "all of it was taken back. (step: sound card; Windows: 0x800B0109)\n"));
  CHECK(holds(got, "asks for a restart"));
  here.fails = fx::install_error::not_heard;
  CHECK(holds(here.say({"install"}), "played without it, so all of it was taken back"));
  here.fails = fx::install_error::left_over;
  CHECK(holds(here.say({"install"}), "Restart the computer, and then type \"contour remove\""));
}

TEST_CASE("contour command: remove says what is there, and needs no output") {
  desk here{};
  answer got = here.say({"remove"});
  CHECK_EQ(got.status, 0);
  CHECK_EQ(got.text, std::string("Contour is not installed on this computer.\n"));
  CHECK_EQ(here.asked, 0);
  here.there = true;
  got = here.say({"remove"});
  CHECK_EQ(got.text, std::string("Contour is removed.\n"));
  CHECK(here.done == std::vector<std::string>{"remove"});
  for (const auto word :
       {"its settings and its program", "All sound stops", "close it and open it again",
        "a new one once\nmore", "Windows' own\neffects", "Remove Contour? [y/N] "})
    CHECK(here.told.find(word) != std::string::npos);
}

TEST_CASE("contour command: each verb changes its own setting, on the default output") {
  desk here{"Speakers", "Headphones"};
  const auto now = [&] { return here.settings(0).load(); };
  CHECK_EQ(here.say({"bass", "0.8"}).text,
           std::string("Speakers (the default output)\n"
                       "  Contour is on, at strength 1\n"
                       "  bass 0.8, treble 0, movement 0 (still)\n"
                       "  the rest of the sound is 12.0 dB softer, to make room for that\n"
                       "  no sound has gone through it since Windows started\n"));
  CHECK(now().bass == 0.8 && now().treble == 0);
  CHECK_EQ(here.say({"treble", "+0.5"}).status, 0);
  CHECK(now().bass == 0.8 && now().treble == 0.5);
  CHECK_EQ(here.say({"treble", "0"}).status, 0);
  // Three quarters of the sound as it came, and a quarter of the one that is 12 dB down.
  CHECK(holds(here.say({"strength", "0.25"}), "  the rest of the sound is 1.8 dB softer"));
  CHECK_EQ(here.settings(0).strength(), 0.25);
  CHECK(!holds(here.say({"strength", "0"}), "softer"));
  CHECK_EQ(here.say({"strength", "1"}).status, 0);
  CHECK(!holds(here.say({"bass", "0"}), "softer"));
  CHECK_EQ(here.say({"off"}).status, 0);
  CHECK(!here.settings(0).is_on());
  CHECK_EQ(here.say({"on"}).status, 0);
  CHECK(here.settings(0).is_on());
  CHECK_EQ(here.settings(1).load().bass, 0.6);
  CHECK_EQ(here.settings(1).strength(), 1.0);
}

TEST_CASE("contour command: the movement is a word as well as a number, and status says both") {
  desk here{"Speakers"};
  CHECK_EQ(here.say({"bass", "0.8"}).status, 0);
  const auto now = [&] { return here.settings(0).load().movement; };
  const auto hits = here.say({"movement", "hits"});
  CHECK_EQ(hits.text,
           std::string("Speakers (the default output)\n"
                       "  Contour is on, at strength 1\n"
                       "  bass 0.8, treble 0, movement -1 (deeper as it hits)\n"
                       "  the rest of the sound is 19.5 dB softer, to make room for that\n"
                       "  no sound has gone through it since Windows started\n"));
  CHECK_EQ(now(), -1.0);
  CHECK_EQ(here.settings(0).load().bass, 0.8);
  for (const auto& [word, at] : {std::pair("still", 0.0),
                                 {"rings", 1},
                                 {"none", 0},
                                 {"hit", -1},
                                 {"off", 0},
                                 {"ring", 1},
                                 {"Still", 0},
                                 {"RINGS", 1},
                                 {"deeper as it hits", -1},
                                 {"Deeper as it rings", 1},
                                 {"as it hits", -1},
                                 {"0", 0},
                                 {"+0.5", 0.5},
                                 {"-0.25", -0.25},
                                 {"1", 1},
                                 {"-1", -1}}) {
    CHECK_EQ(here.say({"movement", word}).status, 0);
    CHECK_EQ(now(), at);
  }
  // The page's words without quotation marks, and an output behind them.
  CHECK_EQ(here.say({"movement", "deeper", "as", "it", "rings"}).status, 0);
  CHECK_EQ(now(), 1.0);
  CHECK_EQ(here.say({"movement", "as", "it", "hits", "--output", "Speakers"}).status, 0);
  CHECK_EQ(now(), -1.0);
  CHECK_EQ(here.say({"movement", "still", "--output", "Speakers"}).status, 0);
  CHECK_EQ(now(), 0.0);
  CHECK(holds(here.say({"movement", "0.1"}), "movement 0.1 (deeper as it rings)\n"
                                             "  the rest of the sound is 13.1 dB softer"));
  CHECK(holds(here.say({"movement", "-0"}), "movement 0 (still)\n"
                                            "  the rest of the sound is 12.0 dB softer"));
  // Without bass there is nothing to move.
  CHECK_EQ(here.say({"bass", "0"}).status, 0);
  CHECK(holds(here.say({"movement", "-0.5"}),
              "movement -0.5 (deeper as it hits, when there is bass)\n  no sound"));
}

TEST_CASE("contour command: the room is one of four words, and status says what each does") {
  desk here{"Speakers"};
  CHECK_EQ(here.say({"bass", "0.8"}).status, 0);
  using audio::way;
  for (const auto& [word, is, means] :
       {std::tuple("remembers", way::remembers, "learns from the last hour"),
        {"sinks", way::sinks, "gets a little softer while it plays"},
        {"gives way", way::gives_way, "loses a little bass"},
        {"Remember", way::remembers, "learns"},
        {"SINKS", way::sinks, "begins louder"},
        {"gives-way", way::gives_way, "begins louder"}}) {
    const answer got = here.say({"room", word});
    CHECK_EQ(got.status, 0);
    CHECK(here.settings(0).load().room == is);
    CHECK(holds(got,
                "  room " + std::string(audio::way_names[static_cast<std::size_t>(is)]) + ": it "));
    CHECK(holds(got, means));
  }
  // Two words without quotation marks, and an output behind them.
  CHECK_EQ(here.say({"room", "full"}).status, 0);
  CHECK_EQ(here.say({"room", "gives", "way", "--output", "Speakers"}).status, 0);
  CHECK(here.settings(0).load().room == way::gives_way);
  CHECK_EQ(here.settings(0).load().bass, 0.8);
  // And as before Contour knew the word.
  CHECK_EQ(here.say({"room", "full"}).text,
           std::string("Speakers (the default output)\n"
                       "  Contour is on, at strength 1\n"
                       "  bass 0.8, treble 0, movement 0 (still)\n"
                       "  the rest of the sound is 12.0 dB softer, to make room for that\n"
                       "  no sound has gone through it since Windows started\n"));
}

TEST_CASE("contour command: with a room that learns, status asks Contour how it is now") {
  desk here{"Speakers"};
  CHECK_EQ(here.say({"bass", "0.8"}).status, 0);
  here.engines[0].start({.rate = 48000, .channels = 2});
  play(here.engines[0], 0.1, 0);
  const std::string first =
      "Speakers (the default output)\n"
      "  Contour is on, at strength 1\n"
      "  bass 0.8, treble 0, movement 0 (still)\n"
      "  room remembers: it learns from the last hour, and is louder after the next pause\n";
  CHECK_EQ(here.say({"room", "remembers"}).text,
           first + "  the rest of the sound is 12.0 dB softer now, to make room for that; "
                   "\"room full\" is 12.0\n");
  play(here.engines[0], 70, 0.4);
  play(here.engines[0], 3, 0);
  answer got = here.say({"status"});
  const double needed = number_behind(got.text, "  the last hour of sound needed "),
               softer = number_behind(got.text, "  the rest of the sound is ");
  CHECK(needed > 3 && needed < 5); // 12 dB less 8
  CHECK(std::fabs(softer - needed - 1) < 0.11);
  // At half of the strength the voices are less softer, for the room of now as for the full one.
  got = here.say({"strength", "0.5"});
  CHECK(number_behind(got.text, "  the rest of the sound is ") < 0.7 * softer);
  CHECK(holds(got, "\"room full\" is 4.1\n"));
  CHECK_EQ(here.say({"strength", "1"}).status, 0);
  // Nothing plays: what is known, and that the number of now is not.
  here.engines[0].stop();
  got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK(got.text.starts_with(
      first + "  the rest of the sound is at most 12.0 dB softer, to make room for that\n"
              "  Contour did not answer how much it is now, as when nothing plays\n"
              "  when a sound last ended, the last hour had needed "));
  CHECK(std::fabs(number_behind(got.text, "had needed ") - needed) < 0.11);
}

TEST_CASE("contour command: a loud song costs some bass when the room gives way, and it is said") {
  for (const bool moves : {false, true}) {
    desk here{"Speakers"};
    here.settings(0).save(
        {.bass = 0.8, .movement = moves ? 1.0 : 0.0, .room = audio::way::gives_way});
    here.engines[0].start({.rate = 48000, .channels = 2});
    play(here.engines[0], 0.1, 0);
    const double full = moves ? 18.5 : 12.0;
    answer got = here.say({"status"});
    CHECK(std::fabs(number_behind(got.text, "sound is ") - full * 2 / 3) < 0.11);
    CHECK(!holds(got, "weaker"));
    play(here.engines[0], 10, 1);
    got = here.say({"status"});
    const double less =
        number_behind(got.text, moves ? "  the bass moves less or is weaker now, by "
                                      : "  the bass is weaker now, by ");
    CHECK(less > 1 && less < full / 6 + 0.11);
    CHECK(std::fabs(number_behind(got.text, "sound is ") - full * 2 / 3 - less) < 0.21);
    CHECK(!holds(got, "last hour"));
    here.settings(0).save({.bass = 0.8, .room = audio::way::sinks});
    play(here.engines[0], 10, 1);
    CHECK(!holds(here.say({"status"}), "weaker"));
  }
}

TEST_CASE("contour command: status writes one question, and only when there is something to ask") {
  desk here{"Speakers", "Headphones"};
  here.only_on = 0;
  const auto nothing = std::vector<DWORD>{};
  // Not installed, elsewhere, with the full room, switched off, and without any bass.
  here.has_contour = false;
  CHECK_EQ(here.say({"status"}).status, 0);
  CHECK(written(here.engines[0], true) == nothing && written(here.engines[0], false) == nothing);
  here.has_contour = true;
  CHECK_EQ(here.say({"status"}).status, 0);
  CHECK(written(here.engines[0], true) == nothing && written(here.engines[0], false) == nothing);
  here.settings(0).save({.bass = 0, .room = audio::way::sinks});
  CHECK(holds(here.say({"status"}), "room sinks: "));
  here.settings(0).save({.bass = 0.8, .room = audio::way::sinks});
  here.settings(0).turn_off();
  CHECK(!holds(here.say({"status"}), "softer,"));
  CHECK(written(here.engines[0], false) == nothing);
  here.settings(0).turn_on();
  const auto settings = written(here.engines[0], true);
  CHECK(holds(here.say({"status"}), "Contour did not answer"));
  CHECK(written(here.engines[0], false) == std::vector{question});
  CHECK(written(here.engines[0], true) == settings);
  // The output beside it does not have Contour, and nothing was ever written there.
  CHECK(written(here.engines[1], true) == nothing && written(here.engines[1], false) == nothing);
}

TEST_CASE("contour command: a user who may not ask is told so, with all that can be read") {
  desk here{"Speakers"};
  here.settings(0).save({.bass = 0.8, .room = audio::way::remembers});
  here.engines[0].start({.rate = 48000, .channels = 2});
  play(here.engines[0], 70, 0.4);
  here.engines[0].stop();
  here.engines[0].start({.rate = 48000, .channels = 2});
  here.may_ask = false;
  here.administrator = false;
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK(holds(got, "at most 12.0 dB softer, to make room for that\n"
                   "  to ask how much it is now takes more rights than you have here\n"
                   "  when a sound last ended, the last hour had needed "));
  CHECK(here.done.empty() && here.asked == 0); // no administrator is asked for
}

TEST_CASE("contour command: a movement in the store that Contour never put there is still") {
  desk here{"Speakers"};
  here.settings(0).save({.bass = 0.8, .movement = 1});
  CHECK(holds(here.say({"status"}), "movement 1 (deeper as it rings)"));
  for (const double wrong : {5.0, -7.0, 1.001, -1.001}) {
    fx::settings<foreign>(here.engines[0].store()).save({.movement = wrong});
    CHECK(holds(here.say({"status"}), "bass 0.8, treble 0, movement 0 (still)"));
  }
  // The other knobs are kept when one is turned then.
  CHECK(holds(here.say({"treble", "0.5"}), "bass 0.8, treble 0.5, movement 0 (still)"));
}

TEST_CASE("contour command: another output is meant by a part of its name") {
  desk here{"Speakers (Card)", "Headphones (Card)", "Headphones (Card) 2"};
  CHECK_EQ(here.say({"--output", "SPEAK", "bass", "1"}).status, 0);
  CHECK_EQ(here.settings(0).load().bass, 1.0);
  // The whole name of one that is a part of another's.
  CHECK_EQ(here.say({"bass", "0.4", "--output", "headphones (card)"}).status, 0);
  CHECK_EQ(here.settings(1).load().bass, 0.4);
  CHECK_EQ(here.settings(2).load().bass, 0.6);
  const answer one = here.say({"status", "--output", "2"});
  CHECK(holds(one, "Headphones (Card) 2\n") && !holds(one, "Speakers"));

  const int before = here.opened;
  const answer many = here.say({"bass", "0.3", "--output", "phones"});
  CHECK_EQ(many.status, 1);
  CHECK_EQ(many.text, std::string("\"phones\" may be each of these:\n"
                                  "  Headphones (Card)\n"
                                  "  Headphones (Card) 2\n"));
  const answer none = here.say({"bass", "0.3", "--output", "screen"});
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
                                 "    Contour can be added here.\n"
                                 "  Headphones\n"
                                 "    Contour can be added here.\n"));
  for (const auto word : {"on", "off"})
    CHECK_EQ(here.say({word}).status, 1);
  const answer bass = here.say({"bass", "0.5"});
  CHECK_EQ(bass.status, 1);
  CHECK(holds(bass, "not installed") && holds(bass, "nothing was changed"));
  CHECK_EQ(here.opened, 0);
}

TEST_CASE("contour command: before an installation, status says which outputs can have it") {
  desk here{"Speakers", "Headphones", "Desk"};
  here.has_contour = false;
  here.administrator = false;
  here.refused_id = "1";
  here.looks.makers_effects = true;
  here.all[2].format.channels = 12;
  const std::string first = "  Speakers (the default output)\n    Contour can be added here. The "
                            "sound card's own effects stay on beside it.\n  Headphones\n    ";
  const std::string last = ".\n  Desk\n    Contour cannot be added here: Contour could not be "
                           "heard here: ";
  using enum fx::install_error;
  for (const auto why : {other_card, makers_effects, app_control}) {
    here.look_refuses = why;
    const answer got = here.say({"status"});
    CHECK_EQ(got.status, 0);
    // The reason is the one that `install` gives.
    const std::string refusal = here.say({"install", "--output", "Headphones"}).text;
    const std::string before = "Nothing was changed: ";
    REQUIRE(refusal.starts_with(before) && refusal.ends_with(".\n"));
    const std::string reason = refusal.substr(before.size(), refusal.size() - before.size() - 2);
    CHECK(holds(got, first + "Contour cannot be added here: " + reason + last));
  }
  CHECK_EQ(here.opened, 0);
  CHECK_EQ(here.asked, 0);
  CHECK(here.done.empty()); // nothing was changed, and no right was asked for
}

TEST_CASE("contour command: with its sound card taken out, Contour is not called removed") {
  const std::string here_not =
      "Contour is installed, but it cannot play now: its output is not connected, or the\n"
      "installation was cut off. \"contour remove\" takes it away in either case.\n";
  desk none{};
  none.has_contour = false;
  none.there = true;
  const answer alone = none.say({"status"});
  CHECK_EQ(alone.status, 1);
  CHECK_EQ(alone.text, "Nothing is connected that could play now.\n" + here_not);
  desk here{"Headphones"};
  here.has_contour = false;
  here.there = true;
  const answer got = here.say({"status"});
  CHECK_EQ(got.status, 0);
  CHECK_EQ(got.text, here_not + "The sound of these outputs is as Windows makes it:\n"
                                "  Headphones (the default output)\n");
  const answer bass = here.say({"bass", "0.5"});
  CHECK_EQ(bass.status, 1);
  CHECK_EQ(bass.text, "Nothing was changed. " + here_not);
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
  refused({"hold", "on"}, "There is no \"hold\" here.");
  for (const auto word : {"", "much", "5dB", "4,5", "+", "+-5", "--5", "1e999"})
    refused({"bass", word}, "is not a number");
  refused({"bass", "5"}, "bass goes from 0 to 1.");
  refused({"bass", "-0.1"}, "bass goes from 0 to 1.");
  refused({"treble", "1.1"}, "treble goes from 0 to 1.");
  refused({"treble", "nan"}, "treble goes from 0 to 1.");
  refused({"strength", "1.01"}, "strength goes from 0 to 1.");
  refused({"movement"}, "movement wants hits, still, rings or a number behind it.");
  refused({"movement", "--output", "Speakers"}, "movement wants hits, still, rings or a number");
  refused({"movement", "1.1"}, "movement goes from -1 to 1.");
  refused({"movement", "-2"}, "movement goes from -1 to 1.");
  refused({"movement", "nan"}, "movement goes from -1 to 1.");
  for (const auto word : {"", "up", "it", "deeper", "0,5"})
    refused({"movement", word}, "The movement is hits, still or rings, or a number from -1 to 1");
  refused({"room"}, "room wants full, remembers, sinks or gives way behind it.");
  refused({"room", "--output", "Speakers"}, "room wants full, remembers, sinks or gives way");
  for (const auto word : {"", "1", "big", "gives", "way", "still"})
    refused({"room", word}, "The room is full, remembers, sinks or gives way, not \"");
  refused({"room", "gives", "up"},
          "The room is full, remembers, sinks or gives way, not \"gives\"");
  refused({"room", "sinks", "full"}, "\"full\" is too much");
  refused({"bass", "full"}, "is not a number");
  refused({"movement", "full"}, "The movement is hits");
  refused({"movement", "hits", "0.5"}, "\"0.5\" is too much");
  refused({"bass", "hits"}, "is not a number, such as 1.");
  refused({"bass", "0.3", "treble", "2"}, "\"treble\" is too much");
  refused({"on", "off"}, "\"off\" is too much");
  refused({"on", "--output"}, "--output wants one name");
  refused({"on", "--output", ""}, "--output wants one name");
  refused({"on", "--output", "a", "--output", "b"}, "--output wants one name");
  refused({"--output", "Speakers"}, "What is to be done");
  refused({"on", "--output", "a", "--output-id", "0"}, "--output wants one name");
  refused({"off", "--yes"}, "--yes is for \"install\" and \"remove\".");
  refused({"--yes"}, "--yes is for");
  refused({"remove", "--output", "Speakers"}, "from wherever it is");
  refused({"install", "remove"}, "\"remove\" is too much");
  CHECK(here.done.empty());
  CHECK_EQ(here.opened, 0);
}

TEST_CASE("contour command: the stops themselves are taken") {
  desk here{"Speakers"};
  for (const auto knob : {"bass", "treble", "strength"})
    for (const auto word : {"0", "1"})
      CHECK_EQ(here.say({knob, word}).status, 0);
  CHECK(here.settings(0).load().bass == 1 && here.settings(0).load().treble == 1);
}

TEST_CASE("contour command: help names every verb and each knob's stops") {
  desk here{"Speakers"};
  const answer got = here.say({});
  CHECK_EQ(got.status, 0);
  CHECK(here.say({"help"}).text == got.text && here.say({"--help"}).text == got.text);
  for (const auto word : {"install", "remove", "status", "on ", "off", "strength", "--output NAME",
                          "--yes", "the rest of the sound gets softer"})
    CHECK(holds(got, word));
  for (const auto& knob : contour_effect::knobs) {
    const auto at = got.text.find("contour " + std::string(knob.name));
    REQUIRE(at != std::string::npos);
    const auto line = got.text.substr(at, got.text.find('\n', at) - at);
    char least[32], most[32];
    std::snprintf(least, sizeof(least), "from %g,", knob.least);
    std::snprintf(most, sizeof(most), "to %g", knob.most);
    if (knob.name == "movement") { // words first, and its stops two lines on
      CHECK(holds(got, "Or from -1, hits, to 1, rings"));
      continue;
    }
    if (!knob.names.empty()) {
      for (const auto name : knob.names)
        CHECK(holds(got, "\"" + std::string(name) + "\""));
      continue;
    }
    CHECK(line.find(least) != std::string::npos && line.find(most) != std::string::npos);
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
  CHECK_EQ(here.settings(0).load().bass, 0.6);
}

TEST_CASE("contour command: without an output, or a default one, nothing is guessed") {
  desk none{};
  CHECK_EQ(none.say({"status"}).status, 1);
  CHECK_EQ(none.say({"on"}).text, std::string("Nothing is connected that could play now.\n"));
  none.has_contour = false;
  CHECK(holds(none.say({"status"}), "Contour is not installed"));
  desk here{"Speakers", ""};
  here.all[0].is_default = false;
  CHECK(holds(here.say({"install"}), "no default output"));
  CHECK(here.done.empty());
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

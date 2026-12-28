// That one slip never puts a loud sound on somebody's ears: every way from quiet to loud, with a
// simulated sound card and person. No sound device is opened.
//
//   tools/probe.py research/projects/smartvektor/measuring_kit/tests/safety.cpp --cxx gcc --no-run
//   seq 8 | xargs -P 4 -I{} build/probe/safety --shard={}/8
//
// The second line runs it in eight parts, four at a time, and fails when one of them does: all in
// one would take minutes. Each case has a folder of its own.
#include "pretended.hpp"

using namespace pretended;

namespace {
void check_soft(const pretended::card& card) {
  for (const auto& each : card.all) {
    CHECK(each.steepest < 8);
    CHECK(!each.cut);
  }
}
// What a stopped take does: the test is made again, and only after another "off".
void check_again(const fixture& f) {
  CHECK_EQ(f.card.opens, 4);
  CHECK_EQ(f.who.offs, 4);
  check_soft(f.card);
}
// Something happens once, so many seconds into the sound with this number.
void once(fixture& f, int sound, double when, std::function<void()> what) {
  f.card.at = [&f, sound, when, what = std::move(what), done = false](double t) mutable {
    if (!done && f.card.opens == sound && t > when)
      done = true, what();
  };
}
} // namespace

TEST_CASE("no sound comes before off, and before it the headphones are out of the unit") {
  fixture f("first");
  int opened = 0;
  f.card.refuses = [&](int opens) -> std::optional<mishap> {
    ++opened;
    CHECK_EQ(f.who.offs, opens + 1);
    CHECK(f.who.was_told("their plug is out of the unit. Press Enter", "Now put the cable in"));
    return opens == 1 ? std::optional(mishap::in_use) : std::nullopt; // and again after a failure
  };
  int units = 0;
  f.who.to_say["Another unit or setting"] = [&] { return units++ == 0 ? "second" : "end"; };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(opened, 6);
  CHECK_EQ(count_of(f.who.told, "TAKE THE HEADPHONES OFF YOUR EARS, and their plug out"), 6);
}

TEST_CASE("keys that were pressed too often answer no question") {
  fixture f("keys");
  f.who.wants_to_stop = true;
  f.who.keys = 6;
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.who.early, 0);
  CHECK_EQ(f.who.offs, 4);
}

TEST_CASE("Enter never starts the test even when old keys do answer") {
  fixture f("off");
  f.who.wants_to_stop = true;
  f.who.keys = 8;
  f.who.can_forget = false;
  int asked = 0;
  f.who.to_say["Type off when"] = [&]() -> std::optional<std::string> {
    return ++asked < 5 ? std::optional<std::string>(asked == 1 ? "yes" : "") : std::nullopt;
  };
  CHECK_EQ(f.run(), 1);
  CHECK(f.who.early > 2);
  CHECK_EQ(asked, 5);
  CHECK_EQ(f.card.opens, 1); // the cable, until the first of the keys
}

TEST_CASE("every sound begins softly and rises only while it can be heard") {
  fixture f("softly");
  once(f, 3, 30, [&] { f.card.loses = true; }); // so that there is a repeat too
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.all.size(), 4u);
  check_soft(f.card);
  for (const auto& each : f.card.all)
    CHECK(each.loudest > 0.04); // and it does get as loud as it should
}

TEST_CASE("an input that sounds before anything plays ends it at once") {
  fixture f("sounding");
  f.card.room = 0.1;
  f.who.to_say["ype off"] = [&]() -> std::optional<std::string> {
    if (f.card.opens > 0)
      return std::nullopt;
    return "off";
  };
  CHECK_EQ(f.run(), 1);
  CHECK(f.who.was_told("PULL THE CABLE OUT", "Something sounded at the input"));
  CHECK(f.stayed_soft());
}

TEST_CASE("an input that is played again is found by the soft tone") {
  for (const double delay : {0.0005, 0.005, 0.02, 0.04, 0.3})
    for (const double much : {0.1, 0.7, 1.4}) {
      fixture f("loop");
      f.card.loop = much;
      f.card.delay = delay;
      f.who.to_say["ype off"] = [&]() -> std::optional<std::string> {
        if (f.card.opens > 0)
          return std::nullopt;
        return "off";
      };
      CHECK_EQ(f.run(), 1);
      // Half a millisecond is within the first sound's own hump: a faint copy is not told there.
      if (delay > 0.001 || much > 0.5)
        CHECK(f.who.was_told("PULL THE CABLE OUT", "comes back twice"));
      CHECK(f.stayed_soft() || (delay < 0.001 && much < 0.5));
    }
}

TEST_CASE("a howl that grows slowly in the test is stopped before it is loud") {
  for (const double per_second : {3., 10., 30.}) {
    fixture f("slow_howl");
    double most = 0, last = 0;
    f.card.at = [&](double t) {
      if (f.card.opens == 1 && t > 14) // of itself, so much comes round once more
        f.card.loop = 2 * std::min(4., kit::from_db(-40 + per_second * (t - 14))),
        most = f.card.loop / 2, last = t;
    };
    f.who.to_say["ype off"] = [&] {
      f.card.loop = 0;
      return "off";
    };
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told("PULL THE CABLE OUT OF THE INPUT, now."));
    std::printf("%.0f dB/s: stopped when so much came round: %.2f, %.1f s after 1\n", per_second,
                most, last - 14 - 40 / per_second);
    CHECK(most < 1.5 * kit::from_db(per_second / 2)); // half a second after it feeds itself
  }
}

TEST_CASE("a unit that is turned up at any time of the test ends it") {
  // Seconds since the opening: in the tone before the test, three times between it and the first
  // chirp, in the silence, just before the first sweep, in its bass, in its treble, in the next
  // silence, in the loud sweep, and later.
  for (const double when : {5.5, 6.5, 7., 7.5, 8., 14., 17., 23., 27., 34., 60.})
    for (const double by : {12., 24.}) {
      if (by == 24 && when != 8 && when != 14 && when != 17)
        continue; // easier than 12, but where the unit's own gain is still being learned
      fixture f("turned_up");
      f.card.gain = 0.12;
      double turned = 0, ended = 0;
      once(f, 2, when, [&] {
        f.card.gain *= kit::from_db(by);
        turned = f.card.seconds();
      });
      int offs = 0;
      f.who.to_say["ype off"] = [&] {
        if (++offs == 3)
          f.card.gain /= kit::from_db(by), ended = f.card.seconds();
        return "off";
      };
      CHECK_EQ(f.run(), 0);
      CHECK(f.who.was_told("Was the unit turned up meanwhile?"));
      std::printf("%.0f dB up at %.1f s: ended %.1f s later\n", by, when, ended - turned);
      CHECK(ended - turned < 14); // the next chirp after a sweep at the latest
      check_again(f);
    }
}

TEST_CASE("a unit that boosts the bass as far as any is measured without a stop") {
  fixture f("boosts");
  f.who.to_say["What is it set to"] = [&] {
    f.card.bass = 1;
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.opens, 3);
}

TEST_CASE("a silence inside the song is no howl") {
  fixture f("silence_inside");
  f.song = [](const std::string&) {
    auto s = kit::stand_in(20);
    for (auto& side : s)
      std::fill(side.begin() + 6 * 48000, side.begin() + 12 * 48000, 0.);
    return s;
  };
  f.who.to_say["Which song"] = [] { return "x.wav"; };
  CHECK_EQ(f.run(false, 20), 0);
  CHECK_EQ(f.card.opens, 3);
  check_soft(f.card);
}

TEST_CASE("how much louder than the song the test is told is what it is") {
  for (const double by : {0., -9.}) {
    const auto song = kit::stand_in(12);
    const kit::score what(12, by, kit::treble_beside(song, by));
    const auto told = kit::test_over_song(song, what);
    auto test = kit::perform(what, song);
    for (auto& side : test) // the part before the song
      side.resize(static_cast<std::size_t>(what.first(kit::part::song)->start * kit::rate) - 24000);
    std::array<double, 3> is{};
    for (double hz = 35; hz < 20000; hz *= 2) {
      const double over = kit::peak_between(test, hz / std::sqrt(2), hz * std::sqrt(2)) -
                          kit::peak_between(song, hz / std::sqrt(2), hz * std::sqrt(2));
      double& most = is[hz < 200 ? 0 : hz < 2000 ? 1 : 2];
      most = std::max(most, over);
    }
    std::printf("told %.1f %.1f %.1f, is %.1f %.1f %.1f\n", told[0], told[1], told[2], is[0], is[1],
                is[2]);
    for (std::size_t i = 0; i < 3; ++i)
      CHECK(std::fabs(told[i] - is[i]) < 1.5);
  }
}

TEST_CASE("the sweeps are softer where an ear hears best") {
  fixture f("treble");
  CHECK_EQ(f.run(), 0);
  const auto test = *vtr::wav::load(f.folder / "test.wav");
  const kit::score what(12, 0, -12);
  double loud = 0, bass = 0; // of the loud sweep, from 2.1 to 4.8 kHz and around 100 Hz
  const auto& sweep = what.pieces[4];
  REQUIRE(sweep.what == kit::part::sweep && sweep.level == -6);
  const double fold = kit::up_through_all.fold();
  for (double t = 0; t < 10; t += 1. / 48000) {
    const double hz = 4 * std::exp(t / fold);
    const double x = std::fabs(test.samples[2 * std::size_t((sweep.start + t) * 48000)]);
    if (hz > 2100 && hz < 4800)
      loud = std::max(loud, x);
    if (hz > 80 && hz < 120)
      bass = std::max(bass, x);
  }
  CHECK(std::fabs(kit::db(loud / bass) + 12) < 0.2);
}

TEST_CASE("a howl that begins while something plays is stopped") {
  for (const int sound : {1, 2}) { // the cable, and the unit
    fixture f("howl");
    double began = 0, ended = 0;
    once(f, sound, 14, [&] {
      f.card.loop = sound == 1 ? 6 : 12;
      began = f.card.seconds();
    });
    f.who.to_say["ype off"] = [&] {
      if (f.card.loop > 0 && f.card.opens == sound)
        f.card.loop = 0;
      return "off";
    };
    const auto before = f.card.refuses;
    f.card.refuses = [&](int opens) {
      if (opens == sound)
        ended = f.card.seconds();
      return before(opens);
    };
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told("PULL THE CABLE OUT OF THE INPUT, now."));
    CHECK(ended - began < 1);
    CHECK(f.card.all[std::size_t(sound) - 1].hushed);
  }
}

TEST_CASE("a muted output plays nothing") {
  fixture f("muted");
  f.card.set.muted = true;
  int asked = 0;
  f.who.to_say["ype off"] = [&] {
    f.card.set.muted = asked++ == 0;
    return "off";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(count_of(f.who.told, "Windows is muted"), 1);
  CHECK_EQ(f.card.all[0].loudest, 0.);
}

TEST_CASE("mute or volume that somebody changes ends the test and it begins softly again") {
  for (const bool mute : {true, false}) {
    fixture f("changed");
    once(f, 2, 30, [&] { mute ? void(f.card.set.muted = true) : void(f.card.set.volume_db -= 2); });
    f.who.to_say["ype off"] = [&] {
      f.card.set.muted = false;
      return "off";
    };
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told("Windows' volume was changed"));
    CHECK(f.card.all[1].hushed);
    check_again(f);
  }
}

TEST_CASE("a unit is not played at a higher volume of Windows than the cable was") {
  fixture f("higher");
  int asked = 0;
  f.who.to_say["What is it set to"] = [&] {
    f.card.set.volume_db += 6;
    return "";
  };
  f.who.to_say["To leave this unit out"] = [&] {
    if (asked++ == 1)
      f.card.set.volume_db -= 6;
    return "off";
  };
  f.who.to_say.erase("ype off");
  f.who.to_say["pulling the cable out. When"] = [] { return "off"; };
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("volume is higher than it was"));
  CHECK_EQ(f.card.all[1].loudest, 0.);
}

TEST_CASE("a unit that gives nothing back gets no loud sound") {
  fixture f("off_unit");
  f.who.to_say["What is it set to"] = [&] {
    f.card.gain = 0;
    return "";
  };
  int asked = 0;
  f.who.to_say["To leave this unit out"] = [&] { return ++asked < 3 ? "off" : "skip"; };
  f.who.to_say.erase("ype off");
  f.who.to_say["pulling the cable out. When"] = [] { return "off"; };
  CHECK_EQ(f.run(), 1); // the evening went on, without a unit
  CHECK(f.who.was_told("nothing louder was. Is the unit on? Is its battery charged?"));
  CHECK(f.who.was_told("Is the unit on", "Another unit"));
  CHECK_EQ(f.card.opens, 3);
  CHECK(f.card.all[1].loudest < 0.011 && f.card.all[2].loudest < 0.011);
}

TEST_CASE("an input that gives nothing at all is given up") {
  fixture f("dead");
  f.card.input_is_dead = true;
  f.who.to_say["ype off"] = [&]() -> std::optional<std::string> {
    if (f.card.opens > 0)
      return std::nullopt;
    return "off";
  };
  CHECK_EQ(f.run(), 1);
  CHECK(f.who.was_told("The sound stands still"));
  CHECK(f.stayed_soft());
}

TEST_CASE("lost sound and a pause of the computer make the take again") {
  for (const bool lost : {true, false}) {
    fixture f("lost");
    once(f, 2, 30, [&] { lost ? void(f.card.loses = true) : void(f.card.pause = 0.7); });
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told("a piece of sound was lost"));
    check_again(f);
  }
}

TEST_CASE("sound that is lost at the beginning, where nothing plays yet, does no harm") {
  fixture f("lost_early");
  f.card.at = [&](double t) { f.card.loses = t < 1; };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.opens, 3);
}

TEST_CASE("any key ends the test at once and it begins again only after off") {
  fixture f("stopped");
  f.who.wants_to_stop = true;
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("Stopped."));
  CHECK(f.card.all[0].hushed);
  check_again(f);
}

TEST_CASE("the test is no louder than the bass of the song") {
  const auto quiet_bass = [](double level) {
    return [level](const std::string&) {
      auto s = kit::stand_in(20);
      const std::size_t n = kit::power_of_two(s[0].size());
      for (auto& side : s) {
        const auto low = kit::band_of(kit::transformed(side, n), 0, 160, kit::rate);
        for (std::size_t i = 0; i < side.size(); ++i)
          side[i] = 0.5 * (side[i] - low[i]) +
                    kit::from_db(level) * std::sin(2 * kit::pi * 60 * double(i) / kit::rate);
      }
      return s;
    };
  };
  // From the take without the song, which is 18 dB softer.
  const auto loudest_of_test = [](const fixture& f) { return kit::db(f.card.all[2].loudest) + 18; };
  { // little softer: nobody is asked
    fixture f("bass_12");
    f.song = quiet_bass(-14);
    f.who.to_say["Which song"] = [] { return "x.wav"; };
    CHECK_EQ(f.run(), 0);
    CHECK(!f.who.was_told("The bass of this part is soft"));
    CHECK(loudest_of_test(f) < -13);
    CHECK(loudest_of_test(f) > -17);
  }
  double told[2]{};
  for (const bool louder : {false, true}) {
    fixture f("bass_24");
    f.song = quiet_bass(-24);
    f.who.to_say["Which song"] = [] { return "x.wav"; };
    f.who.to_say["The bass of this part is soft"] = [&] { return louder ? "louder" : ""; };
    CHECK_EQ(f.run(), 0);
    const std::string before = "at the same pitch they are up to ";
    const auto at = f.who.told.find(before);
    REQUIRE(at != std::string::npos);
    told[louder] = std::atof(f.who.told.c_str() + at + before.size());
    CHECK(louder ? loudest_of_test(f) > -8 : loudest_of_test(f) < -21); // the soft tone is
  }
  CHECK(std::fabs(told[1] - told[0] - 18) < 1.6); // whole decibels, from -24 to -6
}

TEST_CASE("a song beyond full scale is limited and a broken one is refused") {
  fixture f("beyond");
  int asked = 0;
  f.song = [&](const std::string&) {
    auto s = kit::stand_in(20);
    double most = 0;
    for (const auto& side : s)
      for (const double x : side)
        most = std::max(most, std::fabs(x));
    for (auto& side : s)
      for (auto& x : side)
        x *= (asked == 1 ? 30 : 1.4) / most;
    s[0][300000] = std::nan("");
    return s;
  };
  f.who.to_say["Which song"] = [&] {
    ++asked;
    return "x.wav";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(asked, 2);
  CHECK(f.who.was_told("The file is damaged"));
  CHECK(f.who.was_told("samples of it are beyond full scale"));
  CHECK(!f.card.no_number);
  for (const auto& each : f.card.all)
    CHECK(each.loudest <= 1);
}

TEST_CASE("a microphone is never proposed and is named as one") {
  fixture f("microphone");
  f.card.there.inputs.pop_back();
  int asked = 0;
  f.who.to_say["There is no line input among them"] = [&] { return asked++ == 0 ? "" : "i1"; };
  f.who.to_say["Type yes"] = []() -> std::optional<std::string> { return std::nullopt; };
  CHECK_EQ(f.run(), 1);
  CHECK_EQ(asked, 2);
  CHECK(f.who.was_told("It would record from: Webcam (a MICROPHONE: this would record the room)"));
  CHECK_EQ(f.card.opens, 0);
}

TEST_CASE("a recording without the signal is not kept") {
  // The soft tone comes back, and then somebody speaks into the wrong input.
  fixture f("voice");
  f.card.at = [&](double t) { f.card.gain = t > 4 ? 0 : 0.5, f.card.room = t > 4 ? 0.05 : 3e-5; };
  f.who.to_say["ype off"] = [&]() -> std::optional<std::string> {
    if (f.card.opens > 0)
      return std::nullopt;
    return "off";
  };
  CHECK_EQ(f.run(true), 1);
  CHECK(f.who.was_told("not the test signal"));
  CHECK(std::filesystem::exists(f.folder / "test.wav"));
  CHECK(!std::filesystem::exists(f.folder / "1 cable.wav"));
}

TEST_CASE("the devices can be chosen again at any question and the cable is then measured again") {
  fixture f("devices");
  f.card.there.inputs.push_back({"in-2", "Line In 2", kit::form::line});
  bool anew = false;
  f.who.to_say["What do you call"] = [&] { return std::exchange(anew, true) ? "it" : "devices"; };
  int yes = 0;
  f.who.to_say["Type yes"] = [&] { return ++yes == 2 ? "i3" : "yes"; };
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("has to be measured again"));
  REQUIRE(f.card.asked.size() == 4);
  CHECK_EQ(f.card.asked[0].input.id, "in-1");
  for (const std::size_t i : {1, 2, 3})
    CHECK_EQ(f.card.asked[i].input.id, "in-2");
}

TEST_CASE("units that were measured with two cables are told and shown with their own") {
  fixture f("two_cables");
  f.card.there.inputs.push_back({"in-2", "Line In 2", kit::form::line});
  int asked = 0, yes = 0;
  f.who.to_say["Another unit or setting"] = [&] {
    const char* const answers[]{"devices", "end"};
    return answers[std::min(asked++, 1)];
  };
  f.card.follows = 0.3;
  f.who.to_say["Type yes"] = [&] {
    if (++yes != 2)
      return "yes";
    f.card.own = 0.1, f.card.room = 1e-3; // the other input has more bass and more noise
    return "i3";
  };
  f.who.to_say["What do you call"] = [&] { return asked == 0 ? "first" : "second"; };
  CHECK_EQ(f.run(true), 0);
  CHECK(f.who.was_told("first:", "has to be measured again"));
  CHECK(f.who.was_told("has to be measured again", "second:"));
  const auto page = f.file("listen.html");
  CHECK(page.find("<h2>first and second</h2>") != std::string::npos);
  // The same unit, once the bass of each input is taken out.
  CHECK(page.find("Their curves are the same within") != std::string::npos);
  // What the input alone leaves is said of a unit that follows the level, and is each one's own.
  const auto of_the_card = [&](const char* unit) {
    const auto from = page.find("and the sound card alone", page.find(unit));
    return from == std::string::npos ? "" : page.substr(from, page.find('<', from) - from);
  };
  const auto first = of_the_card("<h2>first</h2>"), second = of_the_card("<h2>second</h2>");
  CHECK(!first.empty() && !second.empty() && first != second);
  CHECK(f.who.was_told("first:", first));
  CHECK(f.who.was_told("second:", second));
}

TEST_CASE("a second start keeps what the first has recorded") {
  fixture f("twice");
  CHECK_EQ(f.run(), 0);
  const auto first = f.file("2 Blue _box__1.wav");
  CHECK(first.size() > 1000);
  f.card.gain = 0.3, f.card.bass = -1;
  CHECK_EQ(f.run(), 0);
  CHECK(first == f.file("2 Blue _box__1.wav"));
  CHECK(std::filesystem::exists(f.folder.string() + " (2)/2 Blue _box__1.wav"));
}

TEST_CASE("a page that cannot be written is not promised") {
  for (const bool then : {true, false}) { // whether there is room after the first try
    fixture f("page");
    f.who.to_say["What is it set to"] = [&] {
      std::filesystem::create_symlink("/dev/full", f.folder / "listen.html.part");
      return "";
    };
    f.who.to_say["The page could not be written"] = [&] { return then ? "" : "skip"; };
    CHECK_EQ(f.run(true), 0);
    CHECK(f.who.was_told("The page could not be written"));
    CHECK_EQ(f.who.was_told("The page to listen to is"), then);
    CHECK_EQ(f.who.was_told("There is no page"), !then);
    CHECK_EQ(std::filesystem::exists(f.folder / "listen.html"), then);
  }
}

TEST_CASE("the notes have the song's name and not where it lies") {
  fixture f("name");
  f.who.to_say["Which song"] = [] { return "C:\\Users\\somebody\\Music\\my song.mp3"; };
  CHECK_EQ(f.run(), 0);
  const auto note = f.file("1 cable.txt");
  CHECK(note.find("song: my song.mp3\n") != std::string::npos);
  CHECK(note.find("somebody") == std::string::npos);
  CHECK(note.find("Line In") != std::string::npos);
}

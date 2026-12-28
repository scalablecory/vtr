// That one slip never puts a loud sound on somebody's ears: every way from quiet to loud, with a
// simulated sound card and person. No sound device is opened.
//
//   tools/probe.py research/projects/smartvektor/measuring_kit/tests/safety.cpp --cxx gcc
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
  CHECK_EQ(f.card.opens, 5);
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

TEST_CASE("keys that were pressed too often answer no question") {
  fixture f("keys");
  f.who.keys = 6;
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.who.early, 0);
  CHECK_EQ(f.who.offs, 3);
}

TEST_CASE("Enter never starts the test even when old keys do answer") {
  fixture f("off");
  f.who.keys = 8;
  f.who.can_forget = false;
  bool off = false;
  f.who.to_say["ype off"] = [&] { return off ? "off" : ""; };
  int asked = 0;
  f.who.to_say["What do you call"] = [&] {
    off = false;
    return "it";
  };
  f.who.to_say["straight from the line output"] = [&] {
    off = true;
    return "";
  };
  f.who.to_say["Type off when"] = [&]() -> std::optional<std::string> {
    return ++asked < 5 ? std::optional<std::string>(asked == 1 ? "yes" : "") : std::nullopt;
  };
  f.who.to_say["type off. To"] = [] { return ""; };
  CHECK_EQ(f.run(), 1);
  CHECK(f.who.early > 2);
  CHECK_EQ(f.card.opens, 2); // the cable, and the song
}

TEST_CASE("every sound begins softly and rises only while it can be heard") {
  fixture f("softly");
  once(f, 4, 30, [&] { f.card.loses = true; }); // so that there is a repeat too
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.all.size(), 5u);
  check_soft(f.card);
  for (const auto& each : f.card.all)
    CHECK(each.loudest > 0.04); // and it does get as loud as it should
}

TEST_CASE("a song that begins with silence does not begin loud") {
  fixture f("silence");
  f.song = [](const std::string&) {
    auto s = kit::stand_in(30);
    for (auto& side : s)
      std::fill_n(side.begin(), 8 * 48000, 0.);
    return s;
  };
  f.who.to_say["Which song"] = [] { return "x.wav"; };
  f.who.to_say["From where"] = [] { return "0:00"; };
  f.who.presses_after = 1400;
  CHECK_EQ(f.run(false, 20), 0);
  check_soft(f.card);
  CHECK(f.card.all[1].loudest > 0.3);
}

TEST_CASE("the volume is set by the loudest part of the song and nothing louder comes after it") {
  for (const double soft : {-34., -22.}) {
    fixture f("soft_beginning");
    f.song = [soft](const std::string&) {
      auto s = kit::stand_in(20);
      for (auto& side : s)
        for (std::size_t i = 0; i < 12 * 48000; ++i)
          side[i] *= kit::from_db(soft);
      return s;
    };
    f.who.to_say["Which song"] = [] { return "x.wav"; };
    f.who.to_say["From where"] = [] { return "0:00"; };
    f.who.presses_after = 1200;
    double then = 0;
    f.who.now = [&] { then = f.card.all.back().loudest; };
    CHECK_EQ(f.run(false, 20), 0);
    CHECK(then > 0.3);
    CHECK(kit::db(f.card.all[1].loudest / then) < 2);
  }
}

TEST_CASE("a unit that was set before the song was at its loudest is not measured") {
  fixture f("impatient");
  f.who.impatient = true;
  int again = 0;
  f.who.to_say["Turn the unit's volume down again"] = [&] {
    ++again;
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(again, 1);
  CHECK(f.who.was_told("before it was as loud as it gets", "NOW it is"));
  CHECK_EQ(f.card.opens, 5);
}

TEST_CASE("while headphones are on ears the input is not opened and nothing can howl") {
  fixture f("by_ear");
  f.card.at = [&](double) { f.card.loop = f.card.opens == 2 ? 50 : 0; };
  CHECK_EQ(f.run(), 0);
  REQUIRE(f.card.asked.size() == 4);
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK_EQ(f.card.asked[i].input.id.empty(), i == 1);
    CHECK_EQ(f.card.all[i].by_ear, i == 1);
  }
  CHECK(f.who.was_told("Pull the cable out of the computer's line input", "NOW it is"));
  CHECK(f.who.was_told("NOW it is", "TAKE THE HEADPHONES' PLUG OUT OF THE UNIT"));
  CHECK(f.who.was_told("TAKE THE HEADPHONES' PLUG OUT OF THE UNIT", "type off"));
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

TEST_CASE("a unit that is turned up during the test ends it") {
  fixture f("turned_up");
  once(f, 3, 34, [&] { f.card.gain *= 7; });
  int offs = 0;
  f.who.to_say["ype off"] = [&] {
    if (++offs == 3)
      f.card.gain /= 7;
    return "off";
  };
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("Was the unit turned up meanwhile?"));
  check_again(f);
}

TEST_CASE("a unit that boosts the bass as far as any is measured without a stop") {
  fixture f("boosts");
  f.who.to_say["What is it set to"] = [&] {
    f.card.bass = 1;
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.opens, 4);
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
  f.who.presses_after = 1200;
  CHECK_EQ(f.run(false, 20), 0);
  CHECK_EQ(f.card.opens, 4);
  check_soft(f.card);
}

TEST_CASE("Windows' volume that went up between two songs is told before the second") {
  fixture f("between_songs");
  int units = 0;
  f.who.to_say["Another unit or setting"] = [&] {
    f.card.set.volume_db += 6;
    return units++ == 0 ? "second" : "end";
  };
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("volume is 6 dB higher than when you last heard the song"));
  CHECK_EQ(f.card.opens, 8); // twice for the second unit's song
  CHECK_EQ(f.card.all[4].loudest, 0.);
  CHECK(f.card.all[5].loudest > 0.3);
}

TEST_CASE("the treble of the test is not far louder than the song's") {
  fixture f("treble");
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("and high ones up to 13 dB louder than your song has there"));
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
  for (const int sound : {1, 3}) { // the cable, and the unit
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
    once(f, 3, 30, [&] { mute ? void(f.card.set.muted = true) : void(f.card.set.volume_db -= 2); });
    f.who.to_say["ype off"] = [&] {
      f.card.set.muted = false;
      return "off";
    };
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told("Windows' volume was changed"));
    CHECK(f.card.all[2].hushed);
    check_again(f);
  }
}

TEST_CASE("mute in the song ends it and it begins softly again") {
  fixture f("song_muted");
  once(f, 2, 9, [&] { f.card.set.muted = true; });
  f.who.to_say["Turn the unit's volume down again"] = [&] {
    f.card.set.muted = false;
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("Windows' volume was changed"));
  CHECK_EQ(f.card.opens, 5);
  check_soft(f.card);
}

TEST_CASE("the test is not played at a higher volume of Windows than the song") {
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
  CHECK_EQ(f.card.all[2].loudest, 0.);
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
  CHECK_EQ(f.card.opens, 4);
  CHECK(f.card.all[2].loudest < 0.011 && f.card.all[3].loudest < 0.011);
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
    once(f, 3, 30, [&] { lost ? void(f.card.loses = true) : void(f.card.pause = 0.7); });
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told("a piece of sound was lost"));
    check_again(f);
  }
}

TEST_CASE("sound that is lost at the beginning, where nothing plays yet, does no harm") {
  fixture f("lost_early");
  f.card.at = [&](double t) { f.card.loses = t < 1; };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.opens, 4);
}

TEST_CASE("any key ends the test at once and it begins again only after off") {
  fixture f("stopped");
  f.who.wants_to_stop = true;
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("Stopped."));
  CHECK(f.card.all[0].hushed);
  check_again(f);
}

TEST_CASE("the song ends by itself when nobody presses a key") {
  fixture f("ten_minutes");
  f.who.presses_after = 1'000'000;
  f.who.to_say["Turn the unit's volume down again"] = [] { return "skip"; };
  const double before = f.card.seconds();
  CHECK_EQ(f.run(), 1);
  CHECK(f.who.was_told("Ten minutes are over"));
  CHECK(f.card.seconds() - before < 900);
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
  const auto loudest_of_test = [](const fixture& f) { return kit::db(f.card.all[3].loudest) + 18; };
  { // little softer: nobody is asked
    fixture f("bass_12");
    f.song = quiet_bass(-14);
    f.who.to_say["Which song"] = [] { return "x.wav"; };
    CHECK_EQ(f.run(), 0);
    CHECK(!f.who.was_told("The bass of this part is soft"));
    CHECK(loudest_of_test(f) < -13);
    CHECK(loudest_of_test(f) > -17);
  }
  for (const bool louder : {false, true}) {
    fixture f("bass_24");
    f.song = quiet_bass(-24);
    f.who.to_say["Which song"] = [] { return "x.wav"; };
    f.who.to_say["The bass of this part is soft"] = [&] { return louder ? "louder" : ""; };
    CHECK_EQ(f.run(), 0);
    CHECK_EQ(f.who.was_told("loud and deep tones, up to"), louder);
    CHECK(louder ? loudest_of_test(f) > -8 : loudest_of_test(f) < -21); // the soft tone is
  }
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
  REQUIRE(f.card.asked.size() == 5);
  CHECK_EQ(f.card.asked[0].input.id, "in-1");
  for (const std::size_t i : {1, 3, 4})
    CHECK_EQ(f.card.asked[i].input.id, "in-2");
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

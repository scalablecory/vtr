// The order of the evening with a simulated sound card and a simulated person. No sound device is
// opened. What keeps a loud sound from somebody's ears is in safety.cpp.
//
//   tools/probe.py research/projects/smartvektor/measuring_kit/tests/evening.cpp --cxx gcc
#include "pretended.hpp"

using namespace pretended;

TEST_CASE("the page says so when a song has too little at 1 kHz to make it equally loud there") {
  const auto told = [](double hz) {
    kit::version plain{.name = "Plain", .sound = {}};
    for (auto& side : plain.sound)
      for (int i = 0; i < 48000; ++i)
        side.push_back(0.4 * std::sin(2 * std::numbers::pi * hz * i / 48000));
    auto unit = plain;
    unit.name = "unit";
    for (auto& side : unit.sound)
      for (double& x : side)
        x /= 2;
    std::vector all{unit, plain};
    CHECK(kit::match_at_1k(all[0], plain.sound));
    CHECK(std::fabs(all[0].matched - 6.02) < 0.01);
    return kit::about_loudness(all);
  };
  CHECK(told(1000).starts_with("Equally loud at 1 kHz"));
  CHECK(told(1500).starts_with("Your song has too little near 1 kHz, so the forms are equally"));
}

TEST_CASE("without a yes no device is opened and no file is made") {
  for (const char* word : {"", "no", "yes please", "gone"}) {
    fixture f("no");
    int asked = 0;
    f.who.to_say["Type yes"] = [&, word]() -> std::optional<std::string> {
      if (std::string(word) == "gone" || asked++ > 1)
        return std::nullopt;
      return word;
    };
    CHECK_EQ(f.run(), 1);
    CHECK_EQ(f.card.opens, 0);
    CHECK(!std::filesystem::exists(f.folder));
    CHECK(f.who.was_told("It would play to:     Speakers"));
    CHECK(f.who.was_told("It would record from: Line In (a line input)"));
    CHECK(f.who.was_told("Listen to this device", "Now put the cable in"));
  }
}

TEST_CASE("an evening ends with recordings, their conditions and a page to listen to") {
  fixture f("whole");
  f.card.how.play_rate = 44100, f.card.how.record_rate = 96000;
  CHECK_EQ(f.run(true), 0);
  CHECK(f.who.was_told("IT IS A PLAIN FILTER"));
  for (const char* name : {"test.wav", "1 cable.wav", "2 Blue _box__1.wav", "2 Blue _box__1.txt",
                           "2 Blue _box__1 softer.wav", "listen.html"})
    CHECK(std::filesystem::exists(f.folder / name));
  const auto note = f.file("2 Blue _box__1.txt");
  CHECK(note.find("unit: Blue <box>/1\nsetting: gain low\ndate: 2026-01-02 03.04") !=
        std::string::npos);
  const auto page = f.file("listen.html");
  CHECK_EQ(count_of(page, "class=version"), 3);
  CHECK(page.find("Blue &lt;box&gt;/1") != std::string::npos);
  CHECK(page.find("<box>") == std::string::npos);
  CHECK(page.find("18 dB softer, its curve is the same within 0.2 dB.") != std::string::npos);
  CHECK(page.find("straight in the computer") != std::string::npos);
  CHECK(f.who.was_told("do not put them on yet. Now turn Windows' volume down to about a tenth"));
  CHECK(page.find("What the unit does when it drives headphones") != std::string::npos);
  CHECK(f.who.was_told("your own player at its full volume"));
  // The page and the person are told the same of the test's loudness.
  const auto from = page.find("Beside your song at the same pitch");
  REQUIRE(from != std::string::npos);
  CHECK(f.who.was_told(page.substr(from, page.find("treble.", from) - from)));

  // The recording, freed of the card, is the song through the unit's filter and nothing else.
  const auto load = [&](const char* name) { return *vtr::wav::load(f.folder / name); };
  const auto test = load("test.wav");
  kit::stereo sent;
  for (std::size_t i = 0; i < test.samples.size(); ++i)
    sent[i % 2].push_back(test.samples[i]);
  const auto what = kit::score::of(sent, test.frames());
  CHECK_EQ(what.treble_db, -12); // this song has hardly any treble
  for (auto& side : sent)
    side.resize(what.frames());
  const auto cable =
      std::make_shared<const kit::take>(kit::receive(what, sent, load("1 cable.wav")));
  std::vector<kit::unit> units;
  units.push_back({"it", "",
                   kit::result_of(kit::receive(what, sent, load("2 Blue _box__1.wav")), *cable),
                   cable});
  CHECK(std::fabs(units[0].of.like.bass - 0.6) < 0.03);
  const auto all = kit::versions_of(units, what, sent);
  REQUIRE(all.size() == 3);
  CHECK_EQ(all[0].name, "it");
  CHECK_EQ(all[2].name, "Plain");
  // The first is a recording, the second is computed: they are the same sound at the same time.
  // Up to 15 kHz: a card at 44.1 kHz has not all above it.
  for (std::size_t side = 0; side < 2; ++side) {
    const std::size_t n = kit::power_of_two(all[0].sound[side].size());
    const auto audible = [&](const kit::version& v) {
      return kit::band_of(kit::transformed(v.sound[side], n), 15, 15000, kit::rate);
    };
    const auto a = audible(all[0]), b = audible(all[1]);
    double rest = 0, whole = 0;
    for (std::size_t i = 4800; i + 4800 < all[0].sound[side].size(); ++i)
      rest += std::pow(a[i] - b[i], 2), whole += std::pow(b[i], 2);
    const double left_over = 10 * std::log10(rest / whole);
    std::printf("side %zu: %.1f dB left over, bass %.3f\n", side, left_over, units[0].of.like.bass);
    CHECK(left_over < -40);
  }
}

TEST_CASE("a test that is played softer than usual is read as well") {
  fixture f("softer");
  f.song = [](const std::string&) {
    auto s = kit::stand_in(20);
    for (auto& side : s)
      for (auto& x : side)
        x *= 0.3;
    return s;
  };
  f.who.to_say["Which song"] = [] { return "x.wav"; };
  CHECK_EQ(f.run(true), 0);
  CHECK(f.who.was_told("IT IS A PLAIN FILTER"));
  CHECK(!f.who.was_told("The bass of this part is soft"));
  CHECK(f.card.all[1].loudest < 0.3);
}

TEST_CASE("a device that goes away in the middle is told and the recording made again") {
  fixture f("gone");
  bool broken = false;
  f.card.breaks = [&](double t) -> std::optional<mishap> {
    if (broken || t < 20)
      return std::nullopt;
    broken = true;
    return mishap::gone;
  };
  CHECK_EQ(f.run(), 0);
  CHECK(broken);
  CHECK(f.who.was_told("A device went away"));
  CHECK_EQ(f.card.opens, 4); // the cable twice, and the unit's two
  CHECK_EQ(f.who.offs, 4);
  CHECK(!f.card.is_open);
}

TEST_CASE("only the two devices that were agreed on are ever opened") {
  fixture f("default");
  f.who.to_say["Which song"] = [&] {
    f.card.there.outputs = {{"out-2", "Headset", kit::form::headphones, true}}; // another default
    f.card.there.inputs[0].usual = false;
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.asked.size(), 3u);
  for (const auto& each : f.card.asked) {
    CHECK_EQ(each.output.id, "out-1");
    CHECK_EQ(each.input.id, "in-1");
  }
}

TEST_CASE("each refusal is told with what to do and tried again") {
  const std::pair<mishap, const char*> all[]{{mishap::refused, "let desktop apps use it"},
                                             {mishap::in_use, "Close it"},
                                             {mishap::unfit, "24 bit, 48000 Hz"},
                                             {mishap::no_input, "The input is not there"},
                                             {mishap::no_output, "The output is not there"}};
  for (const auto& [why, text] : all) {
    fixture f("refused");
    f.card.refuses = [why](int opens) { return opens < 2 ? std::optional(why) : std::nullopt; };
    CHECK_EQ(f.run(), 0);
    CHECK(f.who.was_told(text));
    CHECK_EQ(f.card.opens, 5);
    CHECK_EQ(f.who.offs, 5);
  }
}

TEST_CASE("a card that stands still is given up after five seconds") {
  fixture f("still");
  f.card.stands_still = true;
  f.who.to_say["ype off"] = [&]() -> std::optional<std::string> {
    if (f.card.opens > 0)
      return std::nullopt;
    return "off";
  };
  const double before = f.card.seconds();
  CHECK_EQ(f.run(), 1);
  CHECK(f.who.was_told("stands still"));
  CHECK(f.card.seconds() - before < 6);
  CHECK(!f.card.is_open);
}

TEST_CASE("the evening ends wherever the person goes home or types end") {
  int questions = 0;
  {
    fixture f("home");
    CHECK_EQ(f.run(), 0);
    questions = 1000 - f.who.left;
  }
  CHECK(questions > 9);
  for (int i = 0; i < questions; ++i) {
    fixture f("home");
    f.who.left = i;
    CHECK_EQ(f.run(), 1);
    CHECK_EQ(f.who.left, -1); // it asked nothing more
    CHECK(!f.card.is_open);
  }
}

TEST_CASE("a song is taken from the time that is typed and a bad one is asked for again") {
  fixture f("song");
  std::deque<std::string> songs{"bad.txt", "short.wav", "\"C:/my song.mp3\""}, times{"x", "0:20"};
  const auto next = [](std::deque<std::string>& from) {
    auto out = from.front();
    from.pop_front();
    return out;
  };
  f.who.to_say["Which song"] = [&] { return next(songs); };
  f.who.to_say["From where"] = [&] { return next(times); };
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("no sound in it."));
  CHECK(f.who.was_told("shorter than 10 seconds"));
  CHECK(f.who.was_told("That is no time."));
  CHECK(songs.empty() && times.empty());
  const auto test = *vtr::wav::load(f.folder / "test.wav");
  const kit::score what(12);
  const auto whole = kit::stand_in(60);
  const auto at = static_cast<std::size_t>(what.first(kit::part::song)->start * kit::rate) + 9600;
  for (std::size_t i = 0; i < 100; ++i)
    CHECK(std::fabs(test.samples[2 * (at + i)] - whole[0][20 * 48000 + 9600 + i]) < 1e-5);
}

TEST_CASE("other devices may be chosen at every question and the evening goes on from the cable") {
  int questions = 0;
  {
    fixture f("others");
    CHECK_EQ(f.run(false, 1), 0);
    questions = 1000 - f.who.left;
  }
  int anew = 0;
  for (int i = 0; i < questions; ++i) {
    fixture f("others");
    f.card.there.inputs.push_back({"in-2", "Line In 2", kit::form::line});
    bool typed = false;
    f.who.instead = [&]() -> std::optional<std::string> {
      if (f.who.left != 999 - i || std::exchange(typed, true))
        return std::nullopt;
      return "devices";
    };
    int yes = 0;
    f.who.to_say["Type yes"] = [&] { return typed && ++yes == 1 ? "i3" : "yes"; };
    CHECK_EQ(f.run(false, 1), 0);
    CHECK(typed);
    if (f.who.was_told("has to be measured again")) {
      ++anew;
      CHECK_EQ(f.card.asked.back().input.id, "in-2");
    }
  }
  CHECK(anew > 3);
}

TEST_CASE("another setting may be its curve alone") {
  fixture f("curve");
  int asked = 0;
  f.who.to_say["Another unit or setting"] = [&] { return asked++ == 0 ? "the same, red" : "end"; };
  f.who.to_say["its curve alone"] = [] { return "c"; };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.opens, 4);
  const auto whole = vtr::wav::load(f.folder / "2 Blue _box__1.wav"),
             curve = vtr::wav::load(f.folder / "3 the same_ red.wav");
  REQUIRE(whole && curve);
  CHECK(curve->seconds() < 45);
  CHECK(whole->seconds() > 90);
}

TEST_CASE("a unit that is left out leaves the evening going") {
  fixture f("skip");
  int asked = 0;
  f.who.to_say["To leave this unit out"] = [&] { return asked++ == 0 ? "skip" : "off"; };
  f.who.to_say.erase("ype off");
  f.who.to_say["pulling the cable out. When"] = [] { return "off"; };
  int names = 0;
  f.who.to_say["Another unit or setting"] = [&] { return names++ == 0 ? "second" : "end"; };
  CHECK_EQ(f.run(), 0);
  CHECK(!std::filesystem::exists(f.folder / "2 Blue _box__1.wav"));
  CHECK(std::filesystem::exists(f.folder / "2 second.wav"));
}

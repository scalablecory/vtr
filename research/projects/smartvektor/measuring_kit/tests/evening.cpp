// The evening with a simulated sound card and a simulated person. No sound device is opened.
//
//   tools/probe.py research/projects/smartvektor/measuring_kit/tests/evening.cpp --cxx gcc
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <vtr/testing/testing.hpp>

#include "../evening.hpp"

namespace {
using kit::chosen, kit::mishap, kit::opened;

// Contour's own filter stands for the unit.
struct filter {
  std::array<vtr::filter_design::section, 3> sections{};
  std::array<std::array<double, 2>, 3> held{};
  double through(double x) {
    for (std::size_t i = 0; i < 3; ++i) {
      const auto& s = sections[i];
      const double y = s.b0 * x + held[i][0];
      held[i][0] = s.b1 * x - s.a1 * y + held[i][1];
      held[i][1] = s.b2 * x - s.a2 * y;
      x = y;
    }
    return x;
  }
};

class pretended_card : public kit::sound_card {
public:
  chosen now{{"out-1", "Speakers"}, {"in-1", "Line In"}};
  opened how{.play_rate = 44100, .record_rate = 48000};
  double bass = -1; // the unit between the two; none below 0
  double gain = 0.5;
  std::function<std::optional<mishap>(int)> refuses = [](int) { return std::nullopt; };
  std::function<std::optional<mishap>(double)> breaks = [](double) { return std::nullopt; };
  bool stands_still = false;
  int opens = 0;
  std::vector<chosen> asked;
  double loudest = 0;       // that was ever played
  double loudest_begin = 0; // in the first tenth of a second of any sound
  bool is_open = false;

  std::expected<chosen, mishap> defaults() override { return now; }
  std::expected<opened, mishap> open(const chosen& which) override {
    asked.push_back(which);
    if (const auto no = refuses(opens++))
      return std::unexpected(*no);
    is_open = true;
    waiting_.clear();
    ready_.clear();
    given_ = 0, taken_ = 0;
    since_ = time_;
    for (auto& side : sides_) {
      side = {};
      if (bass >= 0)
        side.sections = *vtr::contour::prepare(how.play_rate, {bass, 0});
    }
    way_ = std::make_unique<vtr::signal_resample::resampler<2>>(how.play_rate, how.record_rate, 2);
    return how;
  }
  std::expected<void, mishap> start() override { return {}; }
  std::expected<std::size_t, mishap> play(std::span<const float> sound) override {
    if (const auto no = breaks(time_ - since_))
      return std::unexpected(*no);
    if (stands_still)
      return 0;
    const std::size_t room = static_cast<std::size_t>(how.play_rate / 2) - waiting_.size() / 2,
                      much = std::min(room, sound.size() / 2);
    for (std::size_t i = 0; i < 2 * much; ++i) {
      loudest = std::max(loudest, std::fabs(double(sound[i])));
      if (static_cast<double>(given_ + i / 2) < 0.1 * how.play_rate)
        loudest_begin = std::max(loudest_begin, std::fabs(double(sound[i])));
      waiting_.push_back(sound[i]);
    }
    given_ += much;
    return much;
  }
  std::expected<void, mishap> record(std::vector<float>& to) override {
    to.insert(to.end(), ready_.begin(), ready_.end());
    ready_.clear();
    return {};
  }
  void wait() override { // a tenth of a second passes
    time_ += 0.1;
    if (!is_open || stands_still)
      return;
    std::vector<float> now_out;
    for (int i = 0; i < static_cast<int>(how.play_rate / 10); ++i)
      for (auto& side : sides_) {
        double x = 0;
        if (!waiting_.empty())
          x = waiting_.front(), waiting_.pop_front();
        now_out.push_back(static_cast<float>(gain * (bass >= 0 ? 0.5 : 1) * side.through(x)));
      }
    std::vector<float> there(2 * static_cast<std::size_t>(how.record_rate / 10 + 64));
    const auto done = way_->process(now_out, there);
    for (std::size_t i = 0; i < 2 * done.given; ++i) {
      const double hiss = static_cast<double>(random_()) / std::minstd_rand::max() - 0.5;
      ready_.push_back(there[i] + static_cast<float>(3e-5 * hiss));
    }
  }
  [[nodiscard]] double seconds() const override { return time_; }
  void close() noexcept override { is_open = false; }

private:
  double time_ = 100, since_ = 0;
  std::size_t given_ = 0, taken_ = 0;
  std::deque<float> waiting_;
  std::vector<float> ready_;
  std::array<filter, 2> sides_;
  std::unique_ptr<vtr::signal_resample::resampler<2>> way_;
  std::minstd_rand random_{7};
};

// Answers by what is asked; presses Enter in the middle of the song, as asked to.
class pretended_person : public kit::person {
public:
  std::string heard;
  std::map<std::string, std::function<std::optional<std::string>()>> to_say;
  int left = 1000; // answers, before they go home
  int presses_after = 30;
  bool wants_to_stop = false; // a recording, once

  void hear(const std::string& text) override {
    heard += text + "\n";
    last_ = text;
    if (text.starts_with("Set gain"))
      looks_ = presses_after;
    else if (text.starts_with("Playing and recording"))
      looks_ = std::exchange(wants_to_stop, false) ? 20 : -1;
  }
  std::optional<std::string> answer() override {
    if (left-- <= 0)
      return std::nullopt;
    for (const auto& [question, says] : to_say)
      if (last_.find(question) != std::string::npos)
        return says();
    return "";
  }
  bool pressed() override { return looks_ > 0 && --looks_ == 0; }
  [[nodiscard]] bool was_told(const std::string& what) const {
    return heard.find(what) != std::string::npos;
  }

private:
  std::string last_;
  int looks_ = -1;
};

struct fixture {
  std::filesystem::path folder;
  pretended_card card;
  pretended_person who;
  explicit fixture(const char* name)
      : folder(std::filesystem::path("build/kit") / ("evening_" + std::string(name))) {
    std::filesystem::remove_all(folder);
    who.to_say["Type yes"] = [] { return "yes"; };
    who.to_say["What do you call"] = [] { return "Blue <box>/1"; };
    who.to_say["Put the unit between"] = [this] {
      card.bass = 0.6;
      return "";
    };
    who.to_say["What is it set to"] = [] { return "gain low"; };
  }
  int run(bool analyse = false, double song_seconds = 12) {
    return kit::evening(card, who,
                        [](const std::string& path) -> std::expected<kit::stereo, std::string> {
                          if (path == "bad.txt")
                            return std::unexpected("no sound in it.");
                          return kit::stand_in(path == "short.wav" ? 3 : 60);
                        },
                        {.folder = folder,
                         .date = "2026-01-02 03.04",
                         .song_seconds = song_seconds,
                         .analyse = analyse})
        .run();
  }
  [[nodiscard]] std::string file(const char* name) const {
    std::ifstream in(folder / name, std::ios::binary);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
  }
};
int count_of(const std::string& text, const std::string& what) {
  int out = 0;
  for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
    ++out;
  return out;
}
} // namespace

TEST_CASE("without a yes no device is opened and no file is made") {
  for (const char* word : {"", "no", "yes please", "gone"}) {
    fixture f("no");
    f.who.to_say["Type yes"] = [word]() -> std::optional<std::string> {
      if (std::string(word) == "gone")
        return std::nullopt;
      return word;
    };
    CHECK_EQ(f.run(), 1);
    CHECK_EQ(f.card.opens, 0);
    CHECK(!std::filesystem::exists(f.folder));
    CHECK(f.who.was_told("Speakers"));
    CHECK(f.who.was_told("Line In"));
  }
}

TEST_CASE("an evening ends with recordings, their conditions and a page to listen to") {
  fixture f("whole");
  f.card.how.record_rate = 96000;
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

  // The recording, freed of the card, is the song through the unit's filter and nothing else.
  const auto load = [&](const char* name) { return *vtr::wav::load(f.folder / name); };
  const auto test = load("test.wav");
  const kit::score what(kit::score::song_in(test.frames()));
  kit::stereo sent;
  for (std::size_t i = 0; i < test.samples.size(); ++i)
    sent[i % 2].push_back(test.samples[i]);
  for (auto& side : sent)
    side.resize(what.frames());
  const auto cable = kit::receive(what, sent, load("1 cable.wav"));
  std::vector<kit::unit> units;
  units.push_back(
      {"it", "", kit::result_of(kit::receive(what, sent, load("2 Blue _box__1.wav")), cable), {}});
  CHECK(std::fabs(units[0].of.like.bass - 0.6) < 0.03);
  const auto all = kit::versions_of(units, cable, what, sent);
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

TEST_CASE("a sound begins softly and the song goes on until Enter") {
  fixture f("softly");
  f.who.presses_after = 700; // over a minute: more than the song has
  CHECK_EQ(f.run(), 0);
  CHECK(f.card.loudest > 0.3);
  CHECK(f.card.loudest_begin < 0.01);
}

TEST_CASE("a device that goes away in the middle is waited for and the recording made again") {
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
  CHECK(f.who.was_told("went away in the middle"));
  CHECK_EQ(f.card.opens, 5); // the cable twice, the song, and the unit's two
  CHECK(!f.card.is_open);
}

TEST_CASE("only the two devices that were agreed on are ever opened") {
  fixture f("default");
  f.who.to_say["First the cable alone"] = [&] {
    f.card.now = {{"out-2", "Headset"}, {"in-2", "Webcam"}}; // Windows has another default now
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.asked.size(), 4u);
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
    CHECK_EQ(f.card.opens, 6);
  }
}

TEST_CASE("a card that stands still is given up after five seconds") {
  fixture f("still");
  f.card.stands_still = true;
  f.who.to_say["stands still"] = []() -> std::optional<std::string> { return std::nullopt; };
  const double before = f.card.seconds();
  CHECK_EQ(f.run(), 1);
  CHECK(f.card.seconds() - before < 6);
  CHECK(!f.card.is_open);
}

TEST_CASE("Enter stops a recording, which is then made again") {
  fixture f("stopped");
  f.who.wants_to_stop = true;
  CHECK_EQ(f.run(), 0);
  CHECK(f.who.was_told("Stopped."));
  CHECK_EQ(f.card.opens, 5);
}

TEST_CASE("a muted output is told") {
  fixture f("muted");
  f.card.how.muted = true;
  f.who.to_say["Windows is muted"] = [&] {
    f.card.how.muted = false;
    return "";
  };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(count_of(f.who.heard, "Windows is muted"), 1);
}

TEST_CASE("the evening ends wherever the person goes home") {
  int questions = 0;
  {
    fixture f("home");
    CHECK_EQ(f.run(), 0);
    questions = 1000 - f.who.left;
  }
  CHECK(questions > 6);
  for (int i = 0; i < questions; ++i) {
    fixture f("home");
    f.who.left = i;
    CHECK_EQ(f.run(), i + 1 < questions ? 1 : 0); // the last question is whether to go on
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

TEST_CASE("another setting may be its curve alone") {
  fixture f("curve");
  int asked = 0;
  f.who.to_say["Another unit or setting"] = [&] { return asked++ == 0 ? "the same, red" : ""; };
  f.who.to_say["its curve alone"] = [] { return "c"; };
  CHECK_EQ(f.run(), 0);
  CHECK_EQ(f.card.opens, 5);
  const auto whole = vtr::wav::load(f.folder / "2 Blue _box__1.wav"),
             curve = vtr::wav::load(f.folder / "3 the same_ red.wav");
  REQUIRE(whole && curve);
  CHECK(curve->seconds() < 40);
  CHECK(whole->seconds() > 90);
}

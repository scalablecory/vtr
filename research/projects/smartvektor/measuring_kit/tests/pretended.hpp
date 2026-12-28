// A simulated sound card, unit and person for the evening. No sound device is opened.
#pragma once
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <vtr/testing/testing.hpp>

#include "../evening.hpp"

namespace pretended {
using kit::chosen, kit::mishap, kit::opened;

// Contour's own filter stands for the unit.
struct filter {
  std::array<vtr::filter_design::section, 3> sections{};
  std::array<std::array<double, 2>, 3> held{};
  double level = 0, low = 0;
  // How loud it is, falling by half in 0.3 s; and what of it lies below 100 Hz. Both at 48 kHz.
  double level_of(double x) { return level = std::max(std::fabs(x), level * 0.99995); }
  double low_of(double x) { return low += 0.013 * (x - low); }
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

// One sound that somebody would have heard: from `open` to `close`.
struct heard {
  double loudest = 0;
  // By how much a tenth of a second was louder than the loudest before it, dB. What is below
  // -46 dB, as the soft tone, is no step.
  double steepest = 0;
  bool cut = false; // ended in the middle of a sound, without `hush`
  bool hushed = false;
};

class card : public kit::sound_card {
public:
  kit::devices there{
      {{"out-1", "Speakers", kit::form::speakers, true}},
      {{"mic-1", "Webcam", kit::form::microphone, true}, {"in-1", "Line In", kit::form::line}}};
  opened how; // both at 48 kHz, which takes a quarter of the time of other rates
  kit::loudness set{.volume_db = -3}; // Windows', as it is now
  double bass = -1;                   // the unit between the two; none below 0
  double gain = 0.5;
  double loop = 0;     // so much of the input is played again, while a cable goes to it
  double delay = 0.04; // seconds later
  double room = 3e-5;  // the noise at the input
  double own = 0;      // so much of the bass, below 100 Hz, the input adds once more
  double follows = 0;  // the unit's gain falls to 1 / (1 + this) at full scale, and comes back
  std::function<std::optional<mishap>(int)> refuses = [](int) { return std::nullopt; };
  std::function<std::optional<mishap>(double)> breaks = [](double) { return std::nullopt; };
  std::function<void(double)> at = [](double) {}; // called with the seconds since the opening
  bool stands_still = false, input_is_dead = false, loses = false;
  double pause = 0; // the program does not run for so long, once
  int opens = 0;
  std::vector<chosen> asked;
  std::vector<heard> all;
  bool is_open = false, no_number = false;

  std::expected<kit::devices, mishap> look() override { return there; }
  std::expected<opened, mishap> open(const chosen& which) override {
    asked.push_back(which);
    if (const auto no = refuses(opens++))
      return std::unexpected(*no);
    is_open = true;
    all.emplace_back();
    waiting_.clear(), ready_.clear(), again_.assign(2 * std::size_t(delay * how.play_rate), 0);
    top_ = 0, before_ = 0.005, count_ = 0;
    since_ = time_;
    for (auto& side : sides_) {
      side = {};
      if (bass >= 0)
        side.sections = *vtr::contour::prepare(how.play_rate, {bass, 0});
    }
    way_ = std::make_unique<vtr::signal_resample::resampler<2>>(how.play_rate, how.record_rate, 2);
    auto out = how;
    out.set = set;
    return out;
  }
  std::expected<void, mishap> start() override { return {}; }
  std::expected<std::size_t, mishap> play(std::span<const float> sound) override {
    if (const auto no = breaks(time_ - since_))
      return std::unexpected(*no);
    if (stands_still)
      return 0;
    const std::size_t space = static_cast<std::size_t>(how.play_rate / 2) - waiting_.size() / 2,
                      much = std::min(space, sound.size() / 2);
    for (const float x : sound.first(2 * much))
      no_number |= !std::isfinite(x), waiting_.push_back(x);
    return much;
  }
  std::expected<void, mishap> record(std::vector<float>& to) override {
    if (!input_is_dead)
      to.insert(to.end(), ready_.begin(), ready_.end());
    ready_.clear();
    return {};
  }
  std::expected<kit::loudness, mishap> volume() override { return set; }
  bool skipped() override { return std::exchange(loses, false); }
  void wait() override { // a fiftieth of a second passes, or a pause
    const double much = std::max(0.02, std::exchange(pause, 0));
    time_ += much;
    at(time_ - since_);
    if (!is_open || stands_still)
      return;
    std::vector<float> now_out;
    const double level = set.muted ? 0 : kit::from_db(set.volume_db + 3);
    for (int i = 0; i < static_cast<int>(how.play_rate * much); ++i) {
      for (auto& side : sides_) {
        // No socket passes what stands still: from 10 Hz up.
        auto& still = still_[std::size_t(&side - sides_.data())];
        still += 0.0013 * (again_.front() - still);
        double x = loop * (again_.front() - still);
        again_.pop_front();
        if (!waiting_.empty()) {
          note(waiting_.front());
          x += level * waiting_.front();
          waiting_.pop_front();
        }
        const double hiss = static_cast<double>(random_()) / std::minstd_rand::max() - 0.5;
        double in = side.through(std::clamp(x, -1., 1.));
        if (bass >= 0)
          in *= 0.5 / (1 + follows * side.level_of(in));
        in *= gain;
        in += own * side.low_of(in);
        now_out.push_back(static_cast<float>(std::clamp(in + room * hiss, -1., 1.)));
        again_.push_back(now_out.back());
      }
    }
    if (how.play_rate == how.record_rate) {
      ready_.insert(ready_.end(), now_out.begin(), now_out.end());
      return;
    }
    std::vector<float> through(2 * static_cast<std::size_t>(how.record_rate * much + 64));
    const auto done = way_->process(now_out, through);
    ready_.insert(ready_.end(), through.begin(),
                  through.begin() + static_cast<std::ptrdiff_t>(2 * done.given));
  }
  [[nodiscard]] double seconds() const override { return time_; }
  void hush() noexcept override {
    if (!all.empty())
      all.back().hushed = true;
    waiting_.clear();
  }
  void close() noexcept override {
    if (!is_open)
      return;
    is_open = false;
    for (const float x : waiting_)
      all.back().cut |= std::fabs(x) > 1e-3;
  }

private:
  void note(double x) {
    top_ = std::max(top_, std::fabs(x));
    if (++count_ < static_cast<int>(how.play_rate / 5)) // both sides of a tenth of a second
      return;
    all.back().loudest = std::max(all.back().loudest, top_);
    all.back().steepest = std::max(all.back().steepest, kit::db(top_ / before_));
    before_ = std::max(before_, top_);
    top_ = 0, count_ = 0;
  }

  double time_ = 100, since_ = 0, top_ = 0, before_ = 0;
  int count_ = 0;
  std::deque<float> waiting_, again_; // to be played; and what the input gave last
  std::array<double, 2> still_{};     // the offset of the latter
  std::vector<float> ready_;
  std::array<filter, 2> sides_;
  std::unique_ptr<vtr::signal_resample::resampler<2>> way_;
  std::minstd_rand random_{7};
};

// Answers by what is asked, and may stop a recording in the middle.
class person : public kit::person {
public:
  std::string told;
  std::map<std::string, std::function<std::optional<std::string>()>> to_say;
  // An answer to whatever is asked now, in the place of the one above; nothing: that one.
  std::function<std::optional<std::string>()> instead = [] { return std::nullopt; };
  int left = 1000;            // answers, before they go home
  bool wants_to_stop = false; // a recording, once
  int keys = 1;               // that they press then
  bool can_forget = true;
  int early = 0; // questions that an old key has answered
  int offs = 0;  // how often they typed "off"

  void hear(const std::string& text) override {
    told += text + "\n";
    if (!text.empty())
      last_ = text;
    if (text.starts_with("Playing and recording"))
      looks_ = std::exchange(wants_to_stop, false) ? 500 : -1;
  }
  std::optional<std::string> answer() override {
    if (pressed_ > 0) {
      --pressed_, ++early;
      return "";
    }
    if (left-- <= 0)
      return std::nullopt;
    if (auto other = instead())
      return other;
    for (const auto& [question, says] : to_say)
      if (last_.find(question) != std::string::npos) {
        const auto out = says();
        offs += out == "off";
        return out;
      }
    return "";
  }
  void forget(double seconds) override {
    if (can_forget && seconds >= 0.5)
      pressed_ = 0;
  }
  bool pressed() override {
    if (looks_ <= 0 || --looks_ > 0)
      return false;
    pressed_ = keys - 1;
    return true;
  }
  [[nodiscard]] bool was_told(const std::string& what) const {
    return told.find(what) != std::string::npos;
  }
  // Whether the first is told, and the second after it.
  [[nodiscard]] bool was_told(const std::string& first, const std::string& then) const {
    const auto at = told.find(first);
    return at != std::string::npos && told.find(then, at) != std::string::npos;
  }

private:
  std::string last_;
  int looks_ = -1, pressed_ = 0;
};

struct fixture {
  std::filesystem::path folder;
  pretended::card card;
  pretended::person who;
  std::function<std::expected<kit::stereo, std::string>(const std::string&)> song =
      [](const std::string& path) -> std::expected<kit::stereo, std::string> {
    if (path == "bad.txt")
      return std::unexpected("no sound in it.");
    return kit::stand_in(path == "short.wav" ? 3 : 60);
  };

  explicit fixture(const char* name)
      : folder(std::filesystem::path("build/kit") / ("evening_" + std::string(name))) {
    std::filesystem::remove_all(folder);
    std::filesystem::remove_all(folder.string() + " (2)");
    who.to_say["Type yes"] = [] { return "yes"; };
    who.to_say["ype off"] = [] { return "off"; };
    who.to_say["What do you call"] = [] { return "Blue <box>/1"; };
    who.to_say["step by your marks"] = [this] {
      card.bass = 0.6;
      return "";
    };
    who.to_say["The cable alone once more"] = [this] {
      card.bass = -1;
      return "";
    };
    who.to_say["What is it set to"] = [] { return "gain low"; };
    who.to_say["Another unit or setting"] = [] { return "end"; };
  }
  int run(bool analyse = false, double song_seconds = 12) {
    return kit::evening(card, who, song,
                        {.folder = folder,
                         .date = "2026-01-02 03.04",
                         .song_seconds = song_seconds,
                         .analyse = analyse})
        .run();
  }
  [[nodiscard]] std::string file(const std::string& name) const {
    std::ifstream in(folder / name, std::ios::binary);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
  }
  // Nothing louder than the soft tone was played.
  [[nodiscard]] bool stayed_soft() const {
    return std::ranges::all_of(card.all, [](const heard& x) { return x.loudest < 0.011; });
  }
};

inline int count_of(const std::string& text, const std::string& what) {
  int out = 0;
  for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
    ++out;
  return out;
}
} // namespace pretended

// The evening's order: what the program says, plays, keeps and finds. It knows neither Windows nor
// a console, so that the tests can be the person and the sound card.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/wav/file.hpp>

#include "card.hpp"
#include "page.hpp"

namespace kit {
class person {
public:
  virtual ~person() = default;
  virtual void hear(const std::string& text) = 0;  // a line for them to read
  virtual std::optional<std::string> answer() = 0; // a line that they type; nothing: they are gone
  virtual bool pressed() = 0;                      // Enter, since the last look
};
// A song at 48 kHz from a file that the person names, or in words why not.
using song_reader = std::function<std::expected<stereo, std::string>(const std::string& path)>;

struct plan {
  std::filesystem::path folder; // of this evening; made after the yes
  std::string date;
  double song_seconds = 40;
  bool analyse = true; // the tests of the order alone do without
};

class evening {
public:
  evening(sound_card& card, person& who, song_reader read, plan how)
      : card_(card), who_(who), read_(std::move(read)), plan_(std::move(how)) {}

  // 0 when it went to its end, 1 when the person or the computer ended it.
  int run() {
    if (!agreed() || !choose_song() || !cable())
      return 1;
    while (true) {
      if (!one_unit())
        return units_.empty() ? 1 : 0;
      who_.hear("");
      const auto next =
          ask("Another unit or setting? Type its name. Worth a look: the other unit, set to sound "
              "as near to this one as it can; the other steps; treble without bass; the same "
              "without headphones. Only Enter ends the evening.");
      if (!next || next->empty()) {
        if (plan_.analyse)
          who_.hear("The page to listen to is " + in_words(plan_.folder / "listen.html") +
                    ". Double-click it. It makes no sound before you press Play.");
        return 0;
      }
      name_ = *next;
    }
  }

private:
  static std::string in_words(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
  }
  std::optional<std::string> ask(const std::string& question) {
    who_.hear(question);
    auto text = who_.answer();
    if (text) {
      const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
      while (!text->empty() && blank(static_cast<unsigned char>(text->back())))
        text->pop_back();
      while (!text->empty() && blank(static_cast<unsigned char>(text->front())))
        text->erase(0, 1);
    }
    return text;
  }

  bool agreed() {
    who_.hear("This measures what a headphone amplifier does to the sound. You need a cable from "
              "the computer's line output to its line input, and later the unit between the two.");
    const auto now = card_.defaults();
    if (!now) {
      who_.hear(now.error() == mishap::no_input
                    ? "Windows has no input for sound. Plug the cable into the line input, and "
                      "start this again."
                    : "Windows has no output for sound.");
      return false;
    }
    which_ = *now;
    who_.hear("It would play to:     " + which_.output.name);
    who_.hear("It would record from: " + which_.input.name);
    who_.hear("If these are not the two, choose them in Windows' Sound settings and start this "
              "again. It changes no setting of the computer. It begins softly, and Enter stops "
              "any sound. What it records stays in " +
              in_words(plan_.folder) + ".");
    who_.hear("Take the headphones off your ears now: the test has loud and deep tones.");
    const auto yes = ask("May it play and record with these two? Type yes.");
    if (!yes || (*yes != "yes" && *yes != "Yes" && *yes != "YES" && *yes != "y")) {
      who_.hear("Nothing was opened, played or recorded.");
      return false;
    }
    std::error_code failed;
    std::filesystem::create_directories(plan_.folder, failed);
    if (failed) {
      who_.hear("The folder " + in_words(plan_.folder) + " cannot be made: " + failed.message());
      return false;
    }
    return true;
  }

  bool choose_song() {
    while (true) {
      auto path = ask("Which song do you know best with the unit? Drag its file into this window "
                      "and press Enter. Only Enter takes a made-up one.");
      if (!path)
        return false;
      if (path->size() > 1 && path->front() == '"' && path->back() == '"')
        *path = path->substr(1, path->size() - 2);
      stereo whole;
      if (path->empty()) {
        whole = stand_in(plan_.song_seconds);
        song_name_ = "made up";
      } else {
        auto got = read_(*path);
        if (!got) {
          who_.hear("That does not work: " + got.error());
          continue;
        }
        whole = std::move(*got);
        song_name_ = *path;
        if (static_cast<double>(whole[0].size()) < 10 * rate) {
          who_.hear("It is shorter than 10 seconds. Please take a longer one.");
          continue;
        }
      }
      if (const auto at = begin_in(whole))
        cut_song(whole, *at);
      else
        return false;
      break;
    }
    what_ = score(static_cast<double>(song_[0].size()) / rate);
    sent_ = perform(what_, song_);
    // The same up to the end of the second sweep, and softer.
    beginning_ = sent_;
    for (auto& side : beginning_)
      side.resize(static_cast<std::size_t>(what_.enough * rate));
    softer_ = beginning_;
    for (auto& side : softer_)
      for (double& x : side)
        x *= from_db(softer_db);
    vtr::wav::sound test;
    test.samples = in_turn(sent_);
    test.channels = 2;
    test.rate = rate;
    return keep("test", test);
  }
  // Where in the song the part begins, in frames.
  std::optional<std::size_t> begin_in(const stereo& whole) {
    const auto most = static_cast<std::size_t>(plan_.song_seconds * rate);
    if (whole[0].size() <= most)
      return 0;
    const std::size_t last = whole[0].size() - most;
    while (true) {
      const auto text =
          ask(say("From where? It takes %.0f seconds. Type minutes and seconds, like 1:05; only "
                  "Enter takes the loudest part.",
                  plan_.song_seconds));
      if (!text)
        return std::nullopt;
      if (text->empty())
        return loudest(whole, most);
      const auto colon = text->find(':');
      const std::string minutes = colon == std::string::npos ? "0" : text->substr(0, colon),
                        seconds = colon == std::string::npos ? *text : text->substr(colon + 1);
      const auto number = [](const std::string& s) {
        return !s.empty() && s.size() < 5 &&
               std::ranges::all_of(s, [](unsigned char c) { return std::isdigit(c) != 0; });
      };
      if (number(minutes) && number(seconds))
        return std::min(last,
                        static_cast<std::size_t>(
                            (60 * std::atoi(minutes.c_str()) + std::atoi(seconds.c_str())) * rate));
      who_.hear("That is no time.");
    }
  }
  static std::size_t loudest(const stereo& whole, std::size_t much) {
    const auto second = static_cast<std::size_t>(rate);
    std::vector<double> power;
    for (std::size_t i = 0; i + second <= whole[0].size(); i += second)
      power.push_back(power_in(std::span(whole[0]).subspan(i, second)) +
                      power_in(std::span(whole[1]).subspan(i, second)));
    const std::size_t window = much / second;
    double best = -1;
    std::size_t at = 0;
    for (std::size_t i = 0; i + window <= power.size(); ++i) {
      double sum = 0;
      for (std::size_t k = 0; k < window; ++k)
        sum += power[i + k];
      if (sum > best)
        best = sum, at = i;
    }
    return at * second;
  }
  void cut_song(const stereo& whole, std::size_t from) {
    const auto much =
        std::min(whole[0].size() - from, static_cast<std::size_t>(plan_.song_seconds * rate));
    for (std::size_t side = 0; side < 2; ++side) {
      song_[side].assign(whole[side].begin() + static_cast<std::ptrdiff_t>(from),
                         whole[side].begin() + static_cast<std::ptrdiff_t>(from + much));
      for (std::size_t i = 0; i < much; ++i) // no click at the cuts
        song_[side][i] *=
            std::min({1., static_cast<double>(i) / 480, static_cast<double>(much - i) / 480});
    }
  }

  // What to do about a failure; false when the person is gone.
  bool mend(mishap why) {
    const char* text = "";
    switch (why) {
    case mishap::no_output:
      text = "The output is not there.";
      break;
    case mishap::no_input:
      text = "The input is not there.";
      break;
    case mishap::refused:
      text = "Windows does not let this program record. Settings, Privacy & security, "
             "Microphone: let desktop apps use it. (A line input counts as a microphone there.)";
      break;
    case mishap::in_use:
      text = "Another program has the device for itself. Close it.";
      break;
    case mishap::unfit:
      text = "The device has a format that this cannot read. In its properties, Advanced, choose "
             "24 bit, 48000 Hz.";
      break;
    case mishap::gone:
      text = "A device went away in the middle. Is something unplugged?";
      break;
    case mishap::silent_card:
      text = "The sound stands still: for five seconds the device took or gave nothing.";
      break;
    }
    return ask(std::string(text) + " Press Enter to try again with the same two devices.")
        .has_value();
  }

  // One recording of the signal, made again until it is good. Nothing: the person is gone.
  std::optional<std::pair<take, opened>> record(const std::string& name, const stereo& signal,
                                                double level_db, bool alone) {
    const auto sound = in_turn(signal);
    stereo whole = signal;
    for (auto& side : whole)
      side.resize(what_.frames());
    int tries = 0;
    while (true) {
      (void)who_.pressed(); // what was pressed before
      who_.hear(say("Playing and recording for %d:%02d. Enter stops it.",
                    static_cast<int>(sound.size() / 2 / rate) / 60,
                    static_cast<int>(sound.size() / 2 / rate) % 60));
      const auto got =
          pass(card_, which_, sound, {.fade_seconds = 0.5}, [&] { return who_.pressed(); });
      if (!got) {
        if (!mend(got.error()))
          return std::nullopt;
        continue;
      }
      if (got->stopped) {
        if (!ask("Stopped. Press Enter to begin this recording again."))
          return std::nullopt;
        continue;
      }
      if (got->how.muted) {
        if (!ask("Windows is muted. Turn the sound on, and press Enter."))
          return std::nullopt;
        continue;
      }
      ++tries;
      const std::string file = tries == 1 ? name : name + say(" (%d)", tries);
      if (!keep(file, got->recorded))
        return std::nullopt;
      note(file, got->how, level_db);
      if (!plan_.analyse)
        return std::pair{take{}, got->how};
      who_.hear("Looking at it.");
      auto run = receive(what_, whole, got->recorded, level_db);
      auto wrong = run.stop;
      if (alone && wrong.empty())
        wrong = about_card(run);
      for (const auto& each : run.note)
        who_.hear("Note: " + each);
      if (wrong.empty())
        return std::pair{std::move(run), got->how};
      for (const auto& each : wrong)
        who_.hear(each.words);
      const bool effects = std::ranges::any_of(wrong, [](const complaint& c) {
        return c.what == trouble::gated || c.what == trouble::equalized ||
               c.what == trouble::follows || c.what == trouble::unclean;
      });
      if (effects && !(got->how.raw_output && got->how.raw_input))
        who_.hear("The driver does not let this program go past its effects, so only that switch "
                  "helps.");
      if (!ask("Then press Enter, and it is recorded again."))
        return std::nullopt;
    }
  }

  bool cable() {
    if (!ask("First the cable alone, from the line output straight to the line input. Press "
             "Enter when it is in."))
      return false;
    unit_ = "cable alone";
    how_.clear();
    auto got = record("1 cable", sent_, 0, true);
    if (!got)
      return false;
    cable_ = std::move(got->first);
    cable_volume_ = got->second.volume_db;
    if (plan_.analyse)
      who_.hear("Good. The sound card itself is now known, and is taken out of all that follows.");
    return true;
  }

  // The song again and again, until it sounds as they like it.
  bool as_they_like_it() {
    while (true) {
      if (!ask("Put the unit between the output and the input, with your headphones on a splitter "
               "behind it, and turn it as low as it goes. Press Enter, and your song begins, "
               "softly and again and again."))
        return false;
      while (true) {
        (void)who_.pressed();
        who_.hear("Set gain, volume and step as you like them best with this song. Then press "
                  "Enter.");
        const auto got = pass(card_, which_, in_turn(song_), {.again = true, .fade_seconds = 4},
                              [&] { return who_.pressed(); });
        if (!got) {
          if (!mend(got.error()))
            return false;
          continue;
        }
        double most = 0;
        for (const float each : got->recorded.samples)
          most = std::max(most, static_cast<double>(std::fabs(each)));
        if (most > 0.5)
          who_.hear("The input is nearly at its end. Leave the unit as it is, and turn the level "
                    "of the INPUT down by half (Sound settings, Input).");
        else if (most < 0.01)
          who_.hear("Hardly anything arrives at the input. Leave the unit as it is; look at the "
                    "cables, or turn the level of the INPUT up (Sound settings, Input).");
        else
          return true;
        const auto more = ask("Press Enter to hear it once more, or type ok to go on as it is.");
        if (!more)
          return false;
        if (*more == "ok")
          return true;
      }
    }
  }

  bool one_unit() {
    while (name_.empty()) {
      const auto name = ask("What do you call the unit? Type its name.");
      if (!name)
        return false;
      name_ = *name;
    }
    unit_ = std::exchange(name_, {});
    bool whole = true;
    if (!units_.empty()) {
      const auto much = ask("With the song, to listen to it (3 minutes)? Press Enter. Or its curve "
                            "alone (half a minute)? Type c.");
      if (!much)
        return false;
      whole = *much != "c" && *much != "C";
    }
    if (whole ? !as_they_like_it() : !ask("Set it as you want it, and press Enter."))
      return false;
    const auto how = ask("What is it set to? Gain, volume, step, headphones, battery or charger: "
                         "as you would tell it to somebody.");
    if (!how)
      return false;
    how_ = *how;
    if (!ask("Take the headphones off your ears, and touch nothing until it has ended. Press "
             "Enter."))
      return false;
    const std::string file = say("%d ", static_cast<int>(units_.size()) + 2) + for_a_file(unit_);
    auto loud = record(file, whole ? sent_ : beginning_, 0, false);
    if (!loud)
      return false;
    decltype(loud) soft;
    if (whole) {
      who_.hear("Now the first half minute again, softer. Touch nothing.");
      if (!(soft = record(file + " softer", softer_, softer_db, false)))
        return false;
    }
    if (!plan_.analyse) {
      units_.push_back({unit_, how_, {}, {}});
      return true;
    }
    const double moved = loud->second.volume_db - cable_volume_;
    if (std::fabs(moved) > 0.1)
      loud->first.note.push_back(say("Windows' volume was %+.1f dB away from where it was for the "
                                     "cable. That is only a level.",
                                     moved));
    units_.push_back({unit_, how_, result_of(std::move(loud->first), cable_), {}});
    if (soft)
      units_.back().softer = result_of(std::move(soft->first), cable_);
    who_.hear("");
    who_.hear(unit_ + ":");
    const auto text = about_device(units_.back().of, cable_);
    for (const auto& each : text.answers)
      who_.hear("  " + each);
    for (std::size_t i = 0; i < 2 && i < text.details.size(); ++i)
      who_.hear("  " + text.details[i]);
    const auto page = page_of(units_, cable_, versions_of(units_, cable_, what_, sent_));
    std::ofstream out(plan_.folder / "listen.html", std::ios::binary);
    out << page;
    if (!out.flush())
      who_.hear("The page could not be written. Is the disk full?");
    return true;
  }

  // Letters, digits, blanks and - of a name; whatever else it has, a file may not.
  static std::string for_a_file(const std::string& name) {
    std::string out;
    for (const char c : name.substr(0, 60))
      out += std::isalnum(static_cast<unsigned char>(c)) != 0 || c == ' ' || c == '-' ? c : '_';
    while (!out.empty() && out.back() == ' ')
      out.pop_back();
    return out;
  }
  bool keep(const std::string& name, const vtr::wav::sound& sound) {
    while (true) {
      const auto saved = vtr::wav::save(plan_.folder / (name + ".wav"), sound);
      if (saved)
        return true;
      if (!ask("The recording cannot be kept: " + std::string(describe(saved.error())) +
               ". Make room on the disk, and press Enter."))
        return false;
    }
  }
  void note(const std::string& name, const opened& how, double level_db) {
    std::ofstream out(plan_.folder / (name + ".txt"));
    out << "unit: " << unit_ << "\nsetting: " << how_ << "\ndate: " << plan_.date
        << "\nsong: " << song_name_ << "\nlevel of the signal: " << level_db
        << " dB\nWindows' volume: " << how.volume_db << " dB\noutput: " << which_.output.name
        << ", " << how.play_rate << " Hz" << (how.raw_output ? ", raw" : "")
        << "\ninput: " << which_.input.name << ", " << how.record_rate << " Hz, "
        << how.record_channels << " channels" << (how.raw_input ? ", raw" : "") << '\n';
  }

  static constexpr double softer_db = -18;
  sound_card& card_;
  person& who_;
  song_reader read_;
  plan plan_;
  chosen which_;
  std::string song_name_, name_, unit_, how_; // `name_`: of the next unit, when it is known
  stereo song_, sent_, beginning_, softer_;   // the last two end with the second sweep
  score what_;
  take cable_;
  double cable_volume_ = 0;
  std::vector<unit> units_;
};
} // namespace kit

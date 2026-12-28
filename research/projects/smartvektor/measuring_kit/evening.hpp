// The evening's order: what the program says, plays, keeps and finds. It knows neither Windows nor
// a console, so that the tests can be the person and the sound card.
//
// One slip never puts a loud sound on somebody's ears. The test is played by `play_test` alone,
// and only after somebody has typed the word "off"; the song is played by `as_they_like_it` alone,
// and then the unit is turned down. pass.hpp has the other half: what each sound begins with, and
// what ends it. The table of the ways from quiet to loud is in plan/adhoc/scratch-measuring-kit.md.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/wav/file.hpp>

#include "excerpt.hpp"
#include "page.hpp"
#include "pass.hpp"
#include "person.hpp"

namespace kit {
// A song at 48 kHz from a file that the person names, or in words why not.
using song_reader = std::function<std::expected<stereo, std::string>(const std::string& path)>;

struct plan {
  std::filesystem::path folder; // of this evening; made after the yes, under a name of its own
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
    if (!agreed() || !choose_song())
      return over();
    while (true) {
      if (!cable_ && !cable()) {
        if (!other_devices())
          return over();
        continue;
      }
      if (!one_unit()) {
        if (!other_devices())
          return over();
        continue;
      }
      who_.hear("");
      while (name_.empty()) {
        const auto next =
            ask("Another unit or setting? Type its name. Worth a look: the other unit, set to "
                "sound as near to this one as it can; the other steps; treble without bass; the "
                "same without headphones. Type end when it is enough.");
        if (!next && !other_devices())
          return over();
        name_ = next.value_or("");
        if (!cable_)
          break;
      }
    }
  }

private:
  // What the person wants when something did not work, or was not begun.
  enum class wish { go_on, skip, leave };

  int over() {
    if (page_written_)
      who_.hear("The page to listen to is " + in_words(plan_.folder / "listen.html") +
                ". Double-click it. It makes no sound before you press Play.");
    else if (!units_.empty() && plan_.analyse)
      who_.hear("There is no page, but the recordings are in " + in_words(plan_.folder) + ".");
    return units_.empty() || gone_ ? 1 : 0;
  }
  // Two devices were chosen anew after the cable was measured: it goes on from the cable.
  bool other_devices() { return std::exchange(chosen_anew_, false); }

  static std::string in_words(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
  }

  // Asks, and takes no key that was pressed before or within the first half second. "end" ends
  // the evening and "devices" chooses the two devices again, at every question. Nothing: the
  // evening is over, or goes on from the cable (`chosen_anew_`).
  std::optional<std::string> ask(const std::string& question) {
    while (true) {
      who_.hear(question);
      who_.forget(0.5);
      const auto typed = who_.answer();
      if (!typed) {
        gone_ = true;
        return std::nullopt;
      }
      const auto text = trimmed(*typed);
      if (is_word(text, "end"))
        return std::nullopt;
      if (!agreed_ || !is_word(text, "devices"))
        return text;
      const auto before = which_;
      if (!choose_devices())
        return std::nullopt;
      if (cable_ && (before.output.id != which_.output.id || before.input.id != which_.input.id)) {
        cable_ = {};
        chosen_anew_ = true;
        who_.hear("With other devices the cable has to be measured again.");
        return std::nullopt;
      }
    }
  }

  bool agreed() {
    who_.hear("This measures what a headphone amplifier does to the sound. You need a cable from "
              "the computer's line output to its line input, and later the unit between the two. "
              "At every question you can type end to finish, or devices to choose the two sound "
              "devices again.");
    who_.hear(where_it_listens);
    if (!ask("Press Enter when you have looked."))
      return false;
    if (!ask("Take the headphones off your ears. Now put the cable in, straight from the line "
             "output to the line input. If you hear a howl, pull it out at once. Press Enter when "
             "it is in."))
      return false;
    if (!choose_devices()) {
      who_.hear("Nothing was opened, played or recorded.");
      return false;
    }
    // A folder of its own, whatever is there already.
    const auto wanted = plan_.folder;
    std::error_code failed;
    for (int i = 2; !std::filesystem::create_directories(plan_.folder, failed); ++i) {
      if (failed || i > 1000) {
        who_.hear("The folder " + in_words(plan_.folder) + " cannot be made: " + failed.message());
        return false;
      }
      plan_.folder = wanted;
      plan_.folder += say(" (%d)", i);
    }
    agreed_ = true;
    who_.hear("What it records stays in " + in_words(plan_.folder) + ".");
    return true;
  }

  // Until somebody types yes to two devices. Only their names are read; nothing is opened.
  bool choose_devices() {
    std::optional<chosen> now;
    if (!which_.output.id.empty())
      now = which_;
    while (true) {
      const auto all = card_.look();
      if (!all || all->outputs.empty() || all->inputs.empty()) {
        who_.hear(!all                   ? about_mishap(all.error())
                  : all->outputs.empty() ? "Windows has no output for sound."
                                         : "Windows has no input for sound.");
        if (!ask_plainly("Look at the plugs, and press Enter to look again."))
          return false;
        continue;
      }
      if (!now)
        now = proposed(*all);
      for (const auto& each : list_of(*all, *now))
        who_.hear(each);
      const bool both = !now->output.id.empty() && !now->input.id.empty();
      if (both) {
        who_.hear("It would play to:     " + now->output.name + about_form(now->output, false));
        who_.hear("It would record from: " + now->input.name + about_form(now->input, true));
        who_.hear("It changes no setting of the computer. Every sound begins softly. Any key in "
                  "this window stops it at once; from anywhere else, pull the cable out or turn "
                  "the unit off.");
      }
      const auto text = ask_plainly(
          both ? "May it play and record with these two? Type yes. To choose others, type for "
                 "example o2 or i1. Enter looks again."
               : "There is no line input among them. Type for example i1 to choose an input. "
                 "Enter looks again, when you have plugged something in.");
      if (!text)
        return false;
      if (both && is_word(*text, "yes")) {
        which_ = *now;
        return true;
      }
      if (text->empty())
        now = std::nullopt;
      else if (!take_by_name(*text, *all, *now))
        who_.hear("That is none of them.");
    }
  }
  // Without "devices", which would ask itself.
  std::optional<std::string> ask_plainly(const std::string& question) {
    const bool before = std::exchange(agreed_, false);
    const auto out = ask(question);
    agreed_ = before;
    return out;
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
        // Its name alone: where it lies is nobody's business.
        const auto slash = path->find_last_of("/\\");
        song_name_ = slash == std::string::npos ? *path : path->substr(slash + 1);
        if (static_cast<double>(whole[0].size()) < 10 * rate) {
          who_.hear("It is shorter than 10 seconds. Please take a longer one.");
          continue;
        }
      }
      const auto at = begin_in(whole);
      if (!at)
        return false;
      auto part = cut_from(whole, *at, static_cast<std::size_t>(plan_.song_seconds * rate));
      if (part.loudest > 4 || part.limited > part.sound[0].size() / 10) {
        who_.hear("The file is damaged: it is far beyond the loudest that a sound can be. Please "
                  "take another one.");
        continue;
      }
      if (part.limited > 0)
        who_.hear(say("%zu samples of it are beyond full scale. They are cut off there, as every "
                      "player does.",
                      part.limited));
      song_ = std::move(part.sound);
      const auto by = level_beside();
      if (!by)
        return false;
      if (*by <= 0) {
        by_db_ = *by;
        break;
      }
    }
    what_ = score(static_cast<double>(song_[0].size()) / rate, by_db_);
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
  // How much softer than usual the test is played, dB: its loudest tone is as loud as the song's
  // loudest bass. Where that is too little to measure by, the person decides. Above 0: another
  // song, please.
  std::optional<double> level_beside() {
    const double by = test_beside(song_);
    if (by >= -12)
      return by;
    const bool hopeless = by < -24;
    const auto text = ask(
        say("The bass of this part is soft. A test no louder than it is %.0f dB softer than this "
            "measures best by, and %s. With your headphones off it can be louder: type louder, "
            "and its deep tones are %.0f dB louder than the bass of your song. %s",
            -by, hopeless ? "that is too soft" : "small things would stay hidden", -by,
            hopeless ? "Only Enter takes another song." : "Only Enter keeps to the song."));
    if (!text)
      return std::nullopt;
    if (is_word(*text, "louder")) {
      louder_than_song_ = -by;
      return 0;
    }
    return hopeless ? 1 : by;
  }
  // Where in the song the part begins, in frames.
  std::optional<std::size_t> begin_in(const stereo& whole) {
    const auto most = static_cast<std::size_t>(plan_.song_seconds * rate);
    louder_than_song_ = 0;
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
        return loudest_part(whole, most);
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

  // Asks for the word without which no test is played, however often it is played.
  wish headphones_off(double seconds, bool can_skip) {
    std::string text = "TAKE THE HEADPHONES OFF YOUR EARS. The test has loud and deep tones";
    if (louder_than_song_ > 0)
      text += say(", up to %.0f dB louder than the bass of your song", louder_than_song_);
    text += say(". It ends by itself after %s; until then touch nothing. Any key in this window "
                "stops it, and so does pulling the cable out%s. When they are off, type off.",
                time_in_words(seconds).c_str(), can_skip ? " or turning the unit off" : "");
    if (can_skip)
      text += " To leave this unit out, type skip.";
    while (true) {
      const auto typed = ask(text);
      if (!typed)
        return wish::leave;
      if (is_word(*typed, "off"))
        return wish::go_on;
      if (can_skip && is_word(*typed, "skip"))
        return wish::skip;
      text = can_skip ? "Type off when the headphones are off your ears, or skip, or end."
                      : "Type off when the headphones are off your ears, or end.";
    }
  }

  // The only place that plays the test. A failure that may pass is told; nothing: once more.
  std::expected<passage, wish> play_test(const stereo& signal, bool the_cable) {
    const auto sound = in_turn(signal);
    const double loudest = marks_db + by_db_ + (&signal == &softer_ ? softer_db : 0);
    manner how{.announced_db = loudest,
               .more_at_most = the_cable ? 10. : 26.,
               .volume_at_most = the_cable ? 1e9 : volume_of_the_song_.value_or(1e9) + 0.1};
    const double seconds = static_cast<double>(sound.size()) / 2 / rate + 8;
    while (true) {
      if (const auto now = headphones_off(seconds, !the_cable); now != wish::go_on)
        return std::unexpected(now);
      who_.hear("Playing and recording, softly at first.");
      auto got = pass(card_, which_, sound, how, [&] { return who_.pressed(); });
      if (!got) {
        who_.hear(about_mishap(got.error()));
        continue;
      }
      if (got->why == ending::itself)
        return std::move(*got);
      for (const auto& each : about_ending(*got, the_cable))
        who_.hear(each);
    }
  }

  // One recording of the signal, made again until it is good.
  std::expected<std::pair<take, opened>, wish> record(const std::string& name, const stereo& signal,
                                                      double level_db, bool the_cable) {
    stereo whole = signal;
    for (auto& side : whole)
      side.resize(what_.frames());
    int tries = 0;
    while (true) {
      auto got = play_test(signal, the_cable);
      if (!got)
        return std::unexpected(got.error());
      who_.hear("It has ended. Looking at it.");
      auto run = plan_.analyse ? receive(what_, whole, got->recorded, level_db) : take{};
      auto wrong = run.stop;
      if (the_cable && plan_.analyse && wrong.empty())
        wrong = about_card(run);
      // What does not have the signal in it may be somebody's voice, and is not kept.
      const bool ours = !plan_.analyse || run.clock.found.size() > 1;
      if (ours && !(would_hear_the_room(which_.input) && !wrong.empty())) {
        const std::string file = ++tries == 1 ? name : name + say(" (%d)", tries);
        if (!keep(file, got->recorded))
          return std::unexpected(wish::leave);
        note(file, got->how, level_db);
      }
      for (const auto& each : run.note)
        who_.hear("Note: " + each);
      if (wrong.empty())
        return std::pair{std::move(run), got->how};
      who_.hear(the_cable ? "This cannot be used. Is the plug all the way in, at both ends?"
                          : "This cannot be used. First of all: is the unit on, is its battery "
                            "charged, is every plug all the way in?");
      for (const auto& each : wrong)
        who_.hear(each.words);
      const bool effects = std::ranges::any_of(wrong, [](const complaint& c) {
        return c.what == trouble::gated || c.what == trouble::equalized ||
               c.what == trouble::follows || c.what == trouble::unclean;
      });
      if (effects && !(got->how.raw_output && got->how.raw_input))
        who_.hear("The driver does not let this program go past its effects, so only that switch "
                  "helps.");
    }
  }

  bool cable() {
    if (chosen_before_ &&
        !ask("The cable alone once more, from the line output straight to the line input. Press "
             "Enter when it is in."))
      return false;
    chosen_before_ = true;
    who_.hear("First the cable alone.");
    unit_ = "cable alone";
    how_.clear();
    auto got =
        record(units_.empty() ? "1 cable" : say("%zu cable", units_.size() + 2), sent_, 0, true);
    if (!got)
      return false;
    cable_ = std::make_shared<const take>(std::move(got->first));
    cable_volume_ = got->second.set.volume_db;
    volume_of_the_song_ = std::nullopt;
    if (plan_.analyse)
      who_.hear("Good. The sound card itself is now known, and is taken out of all that follows.");
    return true;
  }

  // The song again and again, until it sounds as they like it.
  wish as_they_like_it() {
    std::string question =
        "Turn the unit off, and its volume down as low as it goes. Put it between the output and "
        "the input, with your headphones on a splitter behind it. Then turn it on. Press Enter, "
        "and your song begins, softly, and goes on again and again. To leave this unit out, type "
        "skip.";
    while (true) {
      const auto begin = ask(question);
      if (!begin)
        return wish::leave;
      if (is_word(*begin, "skip"))
        return wish::skip;
      question = "Turn the unit's volume down again. Press Enter to hear the song once more, or "
                 "type skip to leave this unit out.";
      who_.hear("After five seconds it is as loud as it gets. Then set gain, volume and step as "
                "you like them best with this song. When it is right, press any key in this "
                "window. It ends by itself after 10 minutes.");
      // With the unit's volume at its lowest the soft tone may not come back.
      const auto got =
          pass(card_, which_, in_turn(song_), {.rise_seconds = 5, .again = true, .deaf = true},
               [&] { return who_.pressed(); });
      if (!got) {
        who_.hear(about_mishap(got.error()));
        continue;
      }
      if (got->why != ending::pressed) {
        for (const auto& each : about_ending(*got, false))
          who_.hear(each);
        if (got->why == ending::itself)
          who_.hear("Ten minutes are over, so it was stopped.");
        continue;
      }
      double most = 0;
      for (const float each : got->recorded.samples)
        most = std::max(most, static_cast<double>(std::fabs(each)));
      volume_of_the_song_ = got->how.set.volume_db;
      if (most > 0.5)
        who_.hear("The input is nearly at its end. Leave the unit as it is, and turn the level "
                  "of the INPUT down by half (Sound settings, Input).");
      else if (most < 0.01)
        who_.hear("Hardly anything arrives at the input. Leave the unit as it is; look at the "
                  "cables, or turn the level of the INPUT up (Sound settings, Input).");
      else
        return wish::go_on;
      const auto more = ask("Type ok to go on as it is, or press Enter to hear the song once "
                            "more, softly at first.");
      if (!more)
        return wish::leave;
      if (is_word(*more, "ok"))
        return wish::go_on;
    }
  }

  // False when the evening is over, or goes on from the cable.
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
      whole = !is_word(*much, "c");
    }
    if (whole) {
      if (const auto now = as_they_like_it(); now != wish::go_on)
        return now == wish::skip;
    } else if (!ask("Set it as you want it, and press Enter.")) {
      return false;
    }
    const auto how = ask("What is it set to? Gain, volume, step, headphones, battery or charger: "
                         "as you would tell it to somebody.");
    if (!how)
      return false;
    how_ = *how;
    const std::string file = say("%zu ", units_.size() + 2) + for_a_file(unit_);
    auto loud = record(file, whole ? sent_ : beginning_, 0, false);
    if (!loud)
      return loud.error() == wish::skip;
    decltype(loud) soft = std::unexpected(wish::skip);
    if (whole) {
      who_.hear("Now the first half minute again, softer.");
      if (soft = record(file + " softer", softer_, softer_db, false);
          !soft && soft.error() == wish::leave)
        return false;
    }
    unit now{.name = unit_, .how = how_, .of = {}, .card = cable_};
    if (plan_.analyse) {
      const double moved = loud->second.set.volume_db - cable_volume_;
      if (std::fabs(moved) > 0.1)
        loud->first.note.push_back(say("Windows' volume was %+.1f dB away from where it was for "
                                       "the cable. That is only a level.",
                                       moved));
      now.of = result_of(std::move(loud->first), *cable_);
      if (soft)
        now.softer = result_of(std::move(soft->first), *cable_);
    }
    units_.push_back(std::move(now));
    if (plan_.analyse)
      tell();
    return true;
  }

  // What was found of the last unit, and the page.
  void tell() {
    who_.hear("");
    who_.hear(unit_ + ":");
    const auto text = about_device(units_.back().of, *cable_);
    for (const auto& each : text.answers)
      who_.hear("  " + each);
    for (std::size_t i = 0; i < 2 && i < text.details.size(); ++i)
      who_.hear("  " + text.details[i]);
    const auto page = page_of(units_, versions_of(units_, what_, sent_));
    while (true) {
      // Beside it first: a page that is there already stays whole.
      const auto last = plan_.folder / "listen.html", beside = plan_.folder / "listen.html.part";
      std::ofstream out(beside, std::ios::binary);
      out << page;
      out.close();
      std::error_code failed;
      if (out)
        std::filesystem::rename(beside, last, failed);
      if (out && !failed) {
        page_written_ = true;
        return;
      }
      std::filesystem::remove(beside, failed);
      const auto again = ask_plainly("The page could not be written. Make room on the disk and "
                                     "press Enter, or type skip to go on without it.");
      if (!again || is_word(*again, "skip"))
        return;
    }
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
      if (!ask_plainly("The recording cannot be kept: " + std::string(describe(saved.error())) +
                       ". Make room on the disk, and press Enter."))
        return false;
    }
  }
  void note(const std::string& name, const opened& how, double level_db) {
    std::ofstream out(plan_.folder / (name + ".txt"));
    out << "unit: " << unit_ << "\nsetting: " << how_ << "\ndate: " << plan_.date
        << "\nsong: " << song_name_ << "\nlevel of the signal: " << level_db
        << " dB\nof the test beside the song: " << by_db_
        << " dB\nWindows' volume: " << how.set.volume_db << " dB\noutput: " << which_.output.name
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
  bool agreed_ = false;        // to two devices: from then on they can be chosen again
  bool chosen_anew_ = false;   // others, after the cable was measured
  bool chosen_before_ = false; // the cable was asked for already
  bool gone_ = false;          // nobody is there any more
  bool page_written_ = false;
  std::string song_name_, name_, unit_, how_; // `name_`: of the next unit, when it is known
  stereo song_, sent_, beginning_, softer_;   // the last two end with the second sweep
  score what_;
  double by_db_ = 0, louder_than_song_ = 0; // dB: of the test; and when the person has allowed it
  std::shared_ptr<const take> cable_;
  double cable_volume_ = 0;
  std::optional<double> volume_of_the_song_; // Windows', when the unit was set by it
  std::vector<unit> units_;
};
} // namespace kit

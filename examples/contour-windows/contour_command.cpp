// The words and sentences of `contour`; contract in contour_command.hpp.
#include "contour_command.hpp"

#include "contour_install.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <optional>
#include <vtr/audio_effect/running.hpp>

namespace contour_command {
namespace {
namespace fx = vtr::audio_effect;
using std::string;
using std::string_view;

constexpr string_view help =
    "contour: more deep bass for what programs play through an output of Windows\n"
    "\n"
    "  contour install        adds it to an output; it tells what that does, and asks\n"
    "  contour remove         takes all of it away again\n"
    "\n"
    "  contour status         what is set, on every output; before it is installed, which\n"
    "                         outputs can have it. It changes nothing\n"
    "  contour on             or off\n"
    "  contour bass 0.8       from 0, nothing, to 1, all there is\n"
    "  contour treble 0.3     from 0, nothing, to 1, as strong as the bass at 1\n"
    "  contour movement hits  the bass goes deeper by itself with every beat: \"hits\" is\n"
    "                         deeper as it hits, \"rings\" deeper as it rings, and \"still\"\n"
    "                         not at all. Or from -1, hits, to 1, rings: 0.3 is a little\n"
    "  contour strength 0.5   from 0, the sound as it came, to 1\n"
    "  contour level loud     everything begins louder, and gets a little softer when a song\n"
    "                         needs it. \"steady\" is as at first: there is always room for the\n"
    "                         loudest bass, and the level never changes\n"
    "\n"
    "More bass, treble or movement needs room: the rest of the sound gets softer for it, and\n"
    "\"status\" says by how much. Turn up the volume then, or try \"contour level loud\".\n"
    "\n"
    "  --output NAME          for \"install\", another output than the default one: a part of\n"
    "                         its name will do\n"
    "  --yes                  for \"install\" and \"remove\", does not ask\n"
    "\n"
    "Contour is on one output at a time. Until it is installed, there is nothing to set.\n";

enum class what { help, status, bass, treble, movement, strength, level, on, off, install, remove };
struct verb {
  string_view name;
  what does;
  enum { nothing, number, number_or_word, steady_or_loud } takes = nothing;
  double least = 0, most = 1;
};
// The places of the movement that have a name, and the other ways to say it.
struct place {
  double at;
  string_view name; // as the page of Contour has it
  std::array<string_view, 4> words;
};
constexpr place places[]{{-1, "deeper as it hits", {"hits", "hit", "as it hits"}},
                         {0, "still", {"still", "none", "off"}},
                         {1, "deeper as it rings", {"rings", "ring", "as it rings"}}};
constexpr double least_of(string_view knob) {
  return std::ranges::find(contour_effect::knobs, knob, &fx::knob<contour_effect>::name)->least;
}
constexpr double most_of(string_view knob) {
  return std::ranges::find(contour_effect::knobs, knob, &fx::knob<contour_effect>::name)->most;
}
constexpr verb verbs[]{
    {"status", what::status},
    {"on", what::on},
    {"off", what::off},
    {"strength", what::strength, verb::number, 0, 1},
    {"bass", what::bass, verb::number, least_of("bass"), most_of("bass")},
    {"treble", what::treble, verb::number, least_of("treble"), most_of("treble")},
    {"movement", what::movement, verb::number_or_word, least_of("movement"), most_of("movement")},
    {"level", what::level, verb::steady_or_loud},
    {"install", what::install},
    {"remove", what::remove},
    {"help", what::help},
    {"--help", what::help},
    {"/?", what::help},
};

struct request {
  what does = what::help;
  double number = 0;
  std::optional<string_view> output;
  // Windows' own name of the output, which this program gives to itself (contour_install.cpp).
  std::optional<string_view> output_id;
  bool yes = false;
};

string text(double number) {
  char room[32];
  const int count = std::snprintf(room, sizeof(room), "%g", number);
  return {room, static_cast<std::size_t>(count)};
}
string quoted(string_view word) { return "\"" + string(word) + "\""; }

// What cannot be understood: a sentence, and where more is.
answer unclear(const string& why) { return {2, why + "\n\"contour help\" shows what there is.\n"}; }

// Letters of a to z count as their capitals do.
constexpr char small_letter(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
bool same(string_view a, string_view b) {
  return std::ranges::equal(a, b, {}, small_letter, small_letter);
}

// The words behind "movement" that are one place: "hits", or "deeper as it hits" as it is on the
// page, with quotation marks around it or without. Takes as many of `behind` as belong to it.
const place* read_place(std::span<const string_view>& behind) {
  string said;
  for (std::size_t count = 1; count <= std::min<std::size_t>(4, behind.size()); ++count) {
    said += (count == 1 ? "" : " ") + string(behind[count - 1]);
    for (const place& each : places)
      if (same(said, each.name) ||
          (!said.empty() &&
           std::ranges::any_of(each.words, [&](auto word) { return same(said, word); }))) {
        behind = behind.subspan(count);
        return &each;
      }
  }
  return nullptr;
}

// Reads the word behind a verb into `to.number`, or says what is wrong with it.
std::optional<answer> read_value(const verb& of, string_view word, request& to) {
  if (of.takes == verb::steady_or_loud) {
    to.number = same(word, "loud") ? 1 : 0;
    if (same(word, "loud") || same(word, "steady"))
      return std::nullopt;
    return unclear("The level is steady or loud, not " + quoted(word) + ".");
  }
  const bool plus = word.starts_with('+') && !word.starts_with("+-");
  const string_view digits = plus ? word.substr(1) : word;
  const auto [end, failed] =
      std::from_chars(digits.data(), digits.data() + digits.size(), to.number);
  if (failed != std::errc() || end != digits.data() + digits.size())
    return unclear(of.takes == verb::number_or_word
                       ? "The movement is hits, still or rings, or a number from -1 to 1, not " +
                             quoted(word) + "."
                       : quoted(word) + " is not a number, such as " + text(of.most) + ".");
  if (!(to.number >= of.least && to.number <= of.most)) // also what is no number, "nan"
    return unclear(string(of.name) + " goes from " + text(of.least) + " to " + text(of.most) + ".");
  return std::nullopt;
}

std::optional<answer> read(std::span<const string_view> words, request& to) {
  const verb* found = nullptr;
  for (std::size_t i = 0; i < words.size(); ++i) {
    if (words[i] == "--output" || words[i] == "--output-id") {
      auto& which = words[i] == "--output" ? to.output : to.output_id;
      if (to.output || to.output_id || i + 1 == words.size() || words[i + 1].empty())
        return unclear("--output wants one name behind it.");
      which = words[++i];
      continue;
    }
    if (words[i] == "--yes") {
      to.yes = true;
      continue;
    }
    if (found != nullptr)
      return unclear("One thing at a time: " + quoted(words[i]) + " is too much.");
    found = std::ranges::find(verbs, words[i], &verb::name);
    if (found == std::end(verbs))
      return unclear("There is no " + quoted(words[i]) + " here.");
    to.does = found->does;
    if (found->takes == verb::nothing)
      continue;
    const bool has_words = found->takes == verb::number_or_word;
    if (i + 1 == words.size() || words[i + 1] == "--output")
      return unclear(string(found->name) + " wants " +
                     (has_words                              ? "hits, still, rings or a number"
                      : found->takes == verb::steady_or_loud ? "steady or loud"
                                                             : "a number") +
                     " behind it.");
    if (auto behind = words.subspan(i + 1); has_words)
      if (const place* named = read_place(behind)) {
        to.number = named->at;
        i = words.size() - behind.size() - 1;
        continue;
      }
    if (auto wrong = read_value(*found, words[++i], to))
      return wrong;
  }
  if (found == nullptr && (to.output || to.output_id))
    return unclear("What is to be done with that output?");
  if (to.yes && to.does != what::install && to.does != what::remove)
    return unclear("--yes is for \"install\" and \"remove\".");
  if (to.does == what::remove && (to.output || to.output_id))
    return unclear("\"remove\" takes Contour away from wherever it is, without --output.");
  return std::nullopt;
}

bool has(string_view name, string_view part) {
  return !std::ranges::search(name, part, {}, small_letter, small_letter).empty();
}

string name_of(const fx::output& of) {
  return (of.name.empty() ? string("an output without a name") : of.name) +
         (of.is_default ? " (the default output)" : "");
}

// The one that is meant by a part of its name, or a sentence. The whole name is meant before a
// part of others is.
std::optional<answer> choose(const std::vector<fx::output>& all, string_view part, fx::output& to) {
  std::vector<const fx::output*> fits;
  for (const auto& each : all)
    if (has(each.name, part))
      fits.push_back(&each);
  if (fits.size() > 1) {
    const auto whole = [&](const fx::output* each) { return each->name.size() == part.size(); };
    if (std::ranges::count_if(fits, whole) == 1)
      fits = {*std::ranges::find_if(fits, whole)};
  }
  if (fits.size() == 1) {
    to = *fits.front();
    return std::nullopt;
  }
  string say = fits.empty() ? "No output has " + quoted(part) + " in its name. There are:\n"
                            : quoted(part) + " may be each of these:\n";
  for (const auto& each : all)
    if (fits.empty() || std::ranges::find(fits, &each) != fits.end())
      say += "  " + name_of(each) + "\n";
  return answer{1, say};
}

// How much softer the voices are than without Contour at a steady level, in decibels. `strength`
// mixes the sound as it came with the one that is turned down.
string softer_by(const contour_effect& now, double strength) {
  const double left = 1 - strength + strength * (-now.room()).factor();
  char room[32];
  const int count = std::snprintf(room, sizeof(room), "%.1f", std::fabs(20 * std::log10(left)));
  return {room, static_cast<std::size_t>(count)};
}

// The number that brings it back, and what it means.
string movement_of(const contour_effect& now) {
  const double at = now.movement;
  string say = "movement " + text(at) + " (" + string(places[at < 0 ? 0 : at > 0 ? 2 : 1].name);
  if (at != 0 && now.bass == 0)
    say += ", when there is bass";
  return say + ")";
}

// What is set on an output, or why it cannot be told.
answer status_of(const fx::output& of, computer& on) {
  string say = name_of(of) + "\n";
  try {
    const auto settings = on.open(of);
    const contour_effect now = settings.load();
    const double strength = settings.strength();
    say += string("  Contour is ") + (settings.is_on() ? "on" : "off") + ", at strength " +
           text(strength) + "\n";
    say += "  bass " + text(now.bass) + ", treble " + text(now.treble) + ", " + movement_of(now) +
           "\n";
    if (now.loud)
      say +=
          "  level loud: all of the sound gets a little softer when a song needs room for that\n";
    else if (const string softer = softer_by(now, strength); settings.is_on() && softer != "0.0")
      say += "  the rest of the sound is " + softer + " dB softer, to make room for that\n";
    if (!settings.has_played())
      say += "  no sound has gone through it since Windows started\n";
    // Asked of the effect itself, so that no limit is written down twice.
    if (of.format.rate != 0) {
      const fx::running<contour_effect> trial(of.format.form());
      if (const auto* why = trial.refused())
        say += string("  but it cannot be heard here: ") + describe(*why) + "\n";
    }
    return {0, say};
  } catch (const vtr::failure& e) {
    if (e.is(fx::settings_error::elsewhere))
      return {0, say + "  as Windows makes it, without Contour\n"};
    return {1, say + "  " + e.what() + "\n"};
  }
}

// The outputs with the one first that has Contour, for whoever names none.
void put_ours_first(std::vector<fx::output>& all, computer& on) {
  for (auto at = all.begin(); at != all.end(); ++at)
    try {
      (void)on.open(*at);
      std::rotate(all.begin(), at, at + 1);
      return;
    } catch (const vtr::failure& e) {
      if (!e.is(fx::settings_error::elsewhere))
        return; // it says why when it is asked for
    }
}

void change(const request& to, fx::settings<contour_effect>& settings) {
  contour_effect now = settings.load();
  switch (to.does) {
  case what::on:
    return settings.turn_on();
  case what::off:
    return settings.turn_off();
  case what::strength:
    return settings.set_strength(to.number);
  case what::bass:
    now.bass = to.number;
    break;
  case what::treble:
    now.treble = to.number;
    break;
  case what::movement:
    now.movement = to.number + 0.0; // "-0" is 0
    break;
  case what::level:
    now.loud = to.number != 0;
    break;
  case what::help:
  case what::status:
  case what::install:
  case what::remove:
    return;
  }
  settings.save(now);
}

constexpr const char* not_here =
    "Contour is installed, but it cannot play now: its output is not connected, or the\n"
    "installation was cut off. \"contour remove\" takes it away in either case.\n";
} // namespace

answer run(std::span<const string_view> words, computer& on) {
  request asked;
  if (auto wrong = read(words, asked))
    return *wrong;
  if (asked.does == what::help)
    return {0, string(help)};
  if (asked.does == what::remove)
    return remove(!asked.yes, on);
  try {
    std::vector<fx::output> all = on.outputs();
    const bool installed = on.installed();
    // Windows knows no effect of a sound card that is not connected.
    const bool away = !installed && on.is_there();
    if (all.empty())
      return {1, string("Nothing is connected that could play now.\n") +
                     (installed ? ""
                      : away    ? not_here
                                : "Contour is not installed on this computer.\n")};
    if (asked.output) {
      fx::output one;
      if (auto wrong = choose(all, *asked.output, one))
        return *wrong;
      all = {one};
    } else if (asked.output_id) {
      const auto same = std::ranges::find(all, *asked.output_id, &fx::output::id);
      if (same == all.end())
        return {1, "Nothing was changed: this output is no longer there.\n"};
      all = {fx::output(*same)};
    }
    if (asked.does == what::install) {
      if (!asked.output && !asked.output_id && !all.front().is_default)
        return {1, "Windows has no default output now. Name one with --output.\n"};
      return install(all.front(), !asked.yes, on);
    }
    if (!installed) {
      if (asked.does != what::status)
        return {1, away ? string("Nothing was changed. ") + not_here
                        : "Contour is not installed on this computer, so nothing was changed. "
                          "\"contour install\" does it.\n"};
      string say = away ? not_here : "Contour is not installed on this computer. ";
      say += "The sound of these outputs is as Windows makes it:\n";
      for (const auto& each : all)
        say += "  " + name_of(each) + "\n" + (away ? "" : "    " + prospect(each, on) + "\n");
      return {0, say};
    }
    if (asked.does == what::status) {
      answer whole;
      for (const auto& each : all) {
        const answer one = status_of(each, on);
        whole.status = std::max(whole.status, one.status);
        whole.text += one.text;
      }
      return whole;
    }
    if (!asked.output)
      put_ours_first(all, on);
    {
      auto settings = on.open(all.front());
      change(asked, settings);
    }
    return status_of(all.front(), on);
  } catch (const vtr::failure& e) {
    const bool asks = asked.does == what::status;
    return {1, string(asks ? "This cannot be told: " : "Nothing was changed: ") + e.what() + "\n"};
  }
}
} // namespace contour_command

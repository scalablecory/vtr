// The words and sentences of `contour`; contract in contour_command.hpp.
#include "contour_command.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <optional>
#include <vtr/audio_effect/running.hpp>

namespace contour_command {
namespace {
namespace fx = vtr::audio_effect;
using std::string;
using std::string_view;

constexpr string_view help =
    "contour: more bass and treble for everything that an output of Windows plays\n"
    "\n"
    "  contour status         what is set, on every output\n"
    "  contour on             or off\n"
    "  contour strength 0.5   from 0, the sound as it came, to 1\n"
    "  contour bass 5         decibels, from -11.7 to 5.5\n"
    "  contour treble 4       decibels, from 0 to 6.4\n"
    "  contour hold on        hold back loud bass, or off\n"
    "\n"
    "  --output NAME          another output than the default one: a part of its name will do\n"
    "\n"
    "It cannot install Contour yet. Until Contour is installed, there is nothing to set.\n";

enum class what { help, status, bass, treble, hold, strength, on, off };
struct verb {
  string_view name;
  what does;
  enum { nothing, number, onoff } takes = nothing;
  double least = 0, most = 1;
};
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
    {"hold", what::hold, verb::onoff},
    {"help", what::help},
    {"--help", what::help},
    {"/?", what::help},
};

struct request {
  what does = what::help;
  double number = 0; // or 0 and 1, for off and on
  std::optional<string_view> output;
};

string text(double number) {
  char room[32];
  const int count = std::snprintf(room, sizeof(room), "%g", number);
  return {room, static_cast<std::size_t>(count)};
}
string quoted(string_view word) { return "\"" + string(word) + "\""; }

// What cannot be understood: a sentence, and where more is.
answer unclear(const string& why) { return {2, why + "\n\"contour help\" shows what there is.\n"}; }

// Reads the word behind a verb into `to.number`, or says what is wrong with it.
std::optional<answer> read_value(const verb& of, string_view word, request& to) {
  if (of.takes == verb::onoff) {
    if (word != "on" && word != "off")
      return unclear(quoted(word) + " is not on or off.");
    to.number = word == "on";
    return std::nullopt;
  }
  const bool plus = word.starts_with('+') && !word.starts_with("+-");
  const string_view digits = plus ? word.substr(1) : word;
  const auto [end, failed] =
      std::from_chars(digits.data(), digits.data() + digits.size(), to.number);
  if (failed != std::errc() || end != digits.data() + digits.size())
    return unclear(quoted(word) + " is not a number, such as " + text(of.most) + ".");
  if (!(to.number >= of.least && to.number <= of.most)) // also what is no number, "nan"
    return unclear(string(of.name) + " goes from " + text(of.least) + " to " + text(of.most) + ".");
  return std::nullopt;
}

std::optional<answer> read(std::span<const string_view> words, request& to) {
  const verb* found = nullptr;
  for (std::size_t i = 0; i < words.size(); ++i) {
    if (words[i] == "--output") {
      if (to.output || i + 1 == words.size() || words[i + 1].empty())
        return unclear("--output wants one name behind it.");
      to.output = words[++i];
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
    if (i + 1 == words.size() || words[i + 1] == "--output")
      return unclear(string(found->name) + " wants " +
                     (found->takes == verb::number ? "a number" : "on or off") + " behind it.");
    if (auto wrong = read_value(*found, words[++i], to))
      return wrong;
  }
  if (found == nullptr && to.output)
    return unclear("What is to be done with that output?");
  return std::nullopt;
}

// Letters of a to z count as their capitals do.
constexpr char small_letter(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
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

// What is set on an output, or why it cannot be told.
answer status_of(const fx::output& of, computer& on) {
  string say = name_of(of) + "\n";
  try {
    const auto settings = on.open(of);
    const contour_effect now = settings.load();
    const double strength = settings.strength();
    say += string("  Contour is ") + (settings.is_on() ? "on" : "off") + ", at strength " +
           text(strength) + "\n";
    say += "  bass " + text(now.bass) + " dB, treble " + text(now.treble) + " dB, loud bass " +
           (now.hold ? "is held back" : "is not held back") + "\n";
    // Asked of the effect itself, so that no limit is written down twice.
    if (of.format.rate != 0) {
      const fx::running<contour_effect> trial(of.format.form());
      if (const auto* why = trial.refused())
        say += string("  but it cannot be heard here: ") + describe(*why) + "\n";
    }
    return {0, say};
  } catch (const vtr::failure& e) {
    return {1, say + "  " + e.what() + "\n"};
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
  case what::hold:
    now.hold = to.number != 0;
    break;
  case what::help:
  case what::status:
    return;
  }
  settings.save(now);
}
} // namespace

answer run(std::span<const string_view> words, computer& on) {
  request asked;
  if (auto wrong = read(words, asked))
    return *wrong;
  if (asked.does == what::help)
    return {0, string(help)};
  try {
    std::vector<fx::output> all = on.outputs();
    const bool installed = on.installed();
    if (all.empty())
      return {1, string("Nothing is connected that could play now.\n") +
                     (installed ? "" : "Contour is not installed on this computer.\n")};
    if (asked.output) {
      fx::output one;
      if (auto wrong = choose(all, *asked.output, one))
        return *wrong;
      all = {one};
    }
    if (!installed) {
      if (asked.does != what::status)
        return {1, "Contour is not installed on this computer, so nothing was changed.\n"};
      string say = "Contour is not installed on this computer. The sound of these outputs is as "
                   "Windows makes it:\n";
      for (const auto& each : all)
        say += "  " + name_of(each) + "\n";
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
    if (!asked.output && !all.front().is_default)
      return {1, "Windows has no default output now. Name one with --output.\n"};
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

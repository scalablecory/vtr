// The person at the computer, as the evening needs them, and what it tells them: about the two
// devices, and why a sound has ended.
#pragma once
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pass.hpp"
#include "take.hpp"

namespace kit {
class person {
public:
  virtual ~person() = default;
  virtual void hear(const std::string& text) = 0;  // a line for them to read
  virtual std::optional<std::string> answer() = 0; // a line that they type; nothing: they are gone
  // Drops the keys that were pressed until now, and those of the next `seconds`: a question is
  // never answered by a key that was meant for what came before it.
  virtual void forget(double seconds) = 0;
  virtual bool pressed() = 0; // any key, since the last look
};

inline std::string trimmed(std::string text) {
  const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
  while (!text.empty() && blank(static_cast<unsigned char>(text.back())))
    text.pop_back();
  while (!text.empty() && blank(static_cast<unsigned char>(text.front())))
    text.erase(0, 1);
  return text;
}
// Whether somebody has typed this word, in large letters or small.
inline bool is_word(const std::string& typed, std::string_view word) {
  if (typed.size() != word.size())
    return false;
  for (std::size_t i = 0; i < word.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(typed[i])) != word[i])
      return false;
  return true;
}
inline std::string time_in_words(double seconds) {
  const int all = static_cast<int>(std::ceil(seconds));
  return say("%d:%02d", all / 60, all % 60);
}

inline bool would_hear_the_room(const endpoint& input) { return input.is == form::microphone; }
// The two that the evening proposes. Never a microphone; and nothing where there is no choice.
inline chosen proposed(const devices& all) {
  chosen out;
  for (const auto& each : all.outputs)
    if (each.usual || out.output.id.empty())
      out.output = each;
  int best = 0; // a line input before any other, and of two alike the usual one
  for (const auto& each : all.inputs)
    if (const int good =
            would_hear_the_room(each) ? 0 : (each.is == form::line ? 3 : 1) + each.usual;
        good > best)
      best = good, out.input = each;
  return out;
}
inline std::string about_form(const endpoint& each, bool is_input) {
  switch (each.is) {
  case form::line:
    return is_input ? " (a line input)" : " (a line output)";
  case form::speakers:
    return " (speakers, or a line output)";
  case form::headphones:
    return " (headphones)";
  case form::microphone:
    return is_input ? " (a MICROPHONE: this would record the room)" : " (a headset)";
  case form::digital:
    return " (digital)";
  case form::unknown:
    break;
  }
  return "";
}
// A line for each device: `o1` and `i1` are what the person types to take it.
inline std::vector<std::string> list_of(const devices& all, const chosen& now) {
  std::vector<std::string> out;
  const auto put = [&](const std::vector<endpoint>& some, char letter, const endpoint& taken) {
    for (std::size_t i = 0; i < some.size(); ++i)
      out.push_back(say("  %c%d  ", letter, static_cast<int>(i) + 1) + some[i].name +
                    about_form(some[i], letter == 'i') +
                    (some[i].id == taken.id ? "   <-- this one" : ""));
  };
  out.emplace_back("It can play to:");
  put(all.outputs, 'o', now.output);
  out.emplace_back("It can record from:");
  put(all.inputs, 'i', now.input);
  return out;
}
// Takes the device that `typed` names, like i2; false when it names none.
inline bool take_by_name(const std::string& typed, const devices& all, chosen& now) {
  if (typed.size() < 2 || typed.size() > 3)
    return false;
  const int letter = std::tolower(static_cast<unsigned char>(typed[0]));
  std::size_t number = 0;
  for (const char c : typed.substr(1)) {
    if (std::isdigit(static_cast<unsigned char>(c)) == 0)
      return false;
    number = 10 * number + static_cast<std::size_t>(c - '0');
  }
  const auto& some = letter == 'o' ? all.outputs : all.inputs;
  if ((letter != 'o' && letter != 'i') || number < 1 || number > some.size())
    return false;
  (letter == 'o' ? now.output : now.input) = some[number - 1];
  return true;
}

inline constexpr const char* where_it_listens =
    "Windows can play an input again (\"Listen to this device\"), and so can the program of some "
    "sound cards (\"monitoring\"). With a cable from the output to the input that is a loop, "
    "which can howl as loud as it goes. Look before the cable goes in: Settings, System, Sound, "
    "More sound settings; the tab Recording; your line input; Properties; the tab Listen. "
    "\"Listen to this device\" must be OFF.";

// Why a sound has ended before its time, or was not begun. What must be done at once comes first.
inline std::vector<std::string> about_ending(const passage& of, bool the_cable) {
  switch (of.why) {
  case ending::itself:
    return {};
  case ending::pressed:
    return {"Stopped."};
  case ending::muted:
    return {"Nothing was played: Windows is muted. Turn the sound on first."};
  case ending::too_high:
    return {"Nothing was played: Windows' volume is higher than it was when you set the unit. "
            "Bring it back to where it was."};
  case ending::sounding:
    return {"PULL THE CABLE OUT OF THE INPUT if you hear a howl.",
            say("Something sounded at the input before anything was played (%.0f dB), so nothing "
                "was. Does another program play? Is it a microphone?",
                of.value),
            where_it_listens};
  case ending::not_heard:
    return {std::string("A soft chirp was played, and nothing of it came back, so nothing louder "
                        "was. ") +
            (the_cable ? "Is the plug all the way in, at both ends? Are these the right two "
                         "sockets, and the right two devices?"
                       : "Is the unit on? Is its battery charged? Is every plug all the way in?")};
  case ending::second_copy:
    return {"PULL THE CABLE OUT OF THE INPUT, and leave it out for now.",
            say("What is played comes back twice, the second time %.0f ms later: something plays "
                "the input again. Nothing loud was played.",
                of.value),
            where_it_listens};
  case ending::howl:
    return {"PULL THE CABLE OUT OF THE INPUT, now.",
            std::string("The input was louder than it can be from what was played, so the playing "
                        "was stopped. ") +
                (the_cable ? "" : "Was the unit turned up meanwhile? Then set it as it was. ") +
                "If it goes on without this program, it is a loop. If it is silent now, the level "
                "of the INPUT may be far too high: turn it down by half (Sound settings, Input).",
            where_it_listens};
  case ending::volume:
    return {"Windows' volume was changed, or its sound turned off or on, while it played. So it "
            "was stopped, and will begin softly again. Please leave Windows' volume as it is, and "
            "use the unit's."};
  case ending::gap:
    return {"The computer was busy, and a piece of sound was lost. Close other programs."};
  }
  return {};
}

inline std::string about_mishap(mishap why) {
  switch (why) {
  case mishap::no_output:
    return "The output is not there.";
  case mishap::no_input:
    return "The input is not there.";
  case mishap::refused:
    return "Windows does not let this program record. Settings, Privacy & security, Microphone: "
           "let desktop apps use it. (A line input counts as a microphone there.)";
  case mishap::in_use:
    return "Another program has the device for itself. Close it.";
  case mishap::unfit:
    return "The device has a format that this cannot read. In its properties, Advanced, choose 24 "
           "bit, 48000 Hz.";
  case mishap::gone:
    return "A device went away. Is something unplugged, or was its format changed?";
  case mishap::silent_card:
    return "The sound stands still: for five seconds the device took or gave nothing.";
  }
  return "";
}
} // namespace kit

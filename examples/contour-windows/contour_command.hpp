// The program `contour` without the computer: a listener's words in, sentences out. contour.cpp
// gives it this computer, and a test gives it one of its own.
#pragma once
#include "contour_effect.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/audio_effect/installation.hpp>
#include <vtr/audio_effect/output.hpp>
#include <vtr/audio_effect/settings.hpp>

namespace contour_command {
// 0: done; 1: understood, and it was not done; 2: not understood.
struct answer {
  int status = 0;
  std::string text; // whole lines, UTF-8
};

// Where an installation or a removal failed, for a sentence.
struct trouble {
  vtr::audio_effect::install_step step{};
  std::uint32_t code = 0; // Windows', or 0
  bool wants_restart = false;
};

// What the words act on. Each call may throw what vtr/audio_effect/output.hpp, settings.hpp and
// installation.hpp say; `run` makes a sentence of it.
class computer {
public:
  virtual std::vector<vtr::audio_effect::output> outputs() = 0; // the default one first
  virtual bool installed() = 0;
  virtual vtr::audio_effect::settings<contour_effect> open(const vtr::audio_effect::output&) = 0;

  // As in `vtr::audio_effect::installation`.
  virtual bool may() = 0;
  virtual bool is_there() = 0;
  virtual vtr::audio_effect::install_look look(const vtr::audio_effect::output&) = 0;
  virtual vtr::audio_effect::install_end install(const vtr::audio_effect::output&,
                                                 const vtr::audio_effect::install_progress&) = 0;
  virtual void remove(const vtr::audio_effect::install_progress&) = 0;
  virtual trouble last_trouble() = 0;

  virtual void say(const std::string&) = 0; // at once, before the answer
  virtual bool says_yes() = 0;              // the listener, to what was said last
  // Runs this program with these words and an administrator's rights, if the listener lets
  // Windows do so. What it says is said; the answer has only what is to be added.
  virtual answer as_administrator(const std::vector<std::string>& words) = 0;

protected:
  ~computer() = default;
};

// `words` are those behind the program's name, in UTF-8: `bass 5 --output speakers`. All of
// them are read before anything is changed. Throws: `std::bad_alloc`.
[[nodiscard]] answer run(std::span<const std::string_view> words, computer& on);
} // namespace contour_command

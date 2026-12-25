// The program `contour` without the computer: a listener's words in, sentences out. contour.cpp
// gives it this computer, and a test gives it one of its own.
#pragma once
#include "contour_effect.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/audio_effect/output.hpp>
#include <vtr/audio_effect/settings.hpp>

namespace contour_command {
// What the words act on. Each call may throw what vtr/audio_effect/output.hpp and settings.hpp
// say; `run` makes a sentence of it.
class computer {
public:
  virtual std::vector<vtr::audio_effect::output> outputs() = 0; // the default one first
  virtual bool installed() = 0;
  virtual vtr::audio_effect::settings<contour_effect> open(const vtr::audio_effect::output&) = 0;

protected:
  ~computer() = default;
};

// 0: done; 1: understood, and it could not be done; 2: not understood.
struct answer {
  int status = 0;
  std::string text; // whole lines, UTF-8
};

// `words` are those behind the program's name, in UTF-8: `bass 5 --output speakers`. All of
// them are read before anything is changed. Throws: `std::bad_alloc`.
[[nodiscard]] answer run(std::span<const std::string_view> words, computer& on);
} // namespace contour_command

// The computer, as a result has to name it (result.hpp). Nothing here says whose it is.
#pragma once

#include <cstddef>
#include <string>
#include <vtr/json/json.hpp>

namespace load {

struct computer {
  std::string processor;        // its name; empty: the system does not tell it
  std::size_t processors = 0;   // of the whole computer
  std::string system;           // its name and version, "Linux 6.18.1"
  double load_before = 0;       // programs that wanted a processor, over the last minute
  std::size_t for_the_tool = 0; // processors that this process may use
  static constexpr auto json = vtr::json::members();
};
[[nodiscard]] computer about_this_computer();

} // namespace load

// The twins' view of the event log: the records a host's recording sink holds
// (web::sim_host::environment's `log`, set with web::event_log), each formatted as one
// "LEVEL CATEGORY MESSAGE" line, for tests to match by prefix.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

namespace hello_twin {

// Every line `recording` holds (a log::recording_sink), oldest first; `recording` must not
// be null.
template <class Recording>
std::vector<std::string> logged_lines(const Recording* recording) {
  REQUIRE(recording != nullptr);
  std::vector<std::string> out;
  for (std::size_t i = 0; i < recording->size(); ++i) {
    const vtr::log::record& r = (*recording)[i];
    std::array<char, 256> buf{};
    out.push_back(std::string(1, vtr::log::level_letter(r.lvl())) + " " +
                  std::string(r.cat().text()) + " " + std::string(recording->message(i, buf)));
  }
  return out;
}

} // namespace hello_twin

// Notices that a DLL calls Windows (vtr/audio_effect/testing/engine.hpp): while it is armed,
// the DLL's table of imported functions leads to one that says which function was called, and
// ends the program. All that allocates, locks or waits in a DLL with a C++ library of its own
// goes through that table.
#pragma once
#include "windows.hpp"

#include <vector>

namespace vtr::audio_effect::testing {
class import_watch {
public:
  explicit import_watch(HMODULE of);
  ~import_watch() { disarm(); }
  import_watch(const import_watch&) = delete;

  // One watch at a time is armed in a program.
  void arm() noexcept;
  void disarm() noexcept;
  [[nodiscard]] std::size_t functions() const noexcept { return all_.size(); }

private:
  struct imported {
    void** place;     // in the DLL's table
    void* function;   // what belongs there
    const char* name; // or null, for one that is known by a number
  };
  std::vector<imported> all_;
  bool armed_ = false;
};
} // namespace vtr::audio_effect::testing

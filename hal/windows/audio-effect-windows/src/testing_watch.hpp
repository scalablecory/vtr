// Notices that a DLL calls Windows (vtr/audio_effect/testing/engine.hpp): while it is armed,
// the DLL's table of imported functions leads to one that says which function was called, and
// ends the program. The interfaces that a test hands to the DLL do the same, by
// `called_through`.
//
// What a DLL with a C++ library of its own does to allocate, lock or wait goes through that
// table, but not all: it does not see a function that was found by GetProcAddress, a direct
// system call, a lock that spins, or a page that has to be read from the disk.
#pragma once
#include "windows.hpp"

#include <functional>
#include <vector>

namespace vtr::audio_effect::testing {
class import_watch {
public:
  explicit import_watch(HMODULE of);
  ~import_watch() { disarm(); }
  import_watch(const import_watch&) = delete;

  // One watch at a time is armed in a program, by the thread that makes the audio call.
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

// Each method of the interfaces in testing_fakes.hpp begins with this, and says its name. On
// the thread of a watch that is armed it ends the program as an imported function does.
void called_through(const char* method);
// Called with each such name, if a test sets it, but not for the calls that it makes itself.
extern std::function<void(const char*)> when_called;
} // namespace vtr::audio_effect::testing

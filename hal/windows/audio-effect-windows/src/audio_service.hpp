// Windows' audio service, stopped for the moment in which a sound card begins anew. While a
// program plays, the service holds the card: Windows then only notes that the computer has to
// be restarted, and refuses every later try until that was done (tools/winvm, build 26300).
#pragma once
#include <string>
#include <vector>

namespace vtr::audio_effect::windows {
// Stops the service, and what depends on it, for as long as this lives. Every sound stops, and
// a program that plays may have to begin again. Where Windows does not stop it within some
// seconds, all goes on as with the service running. If this program ends in the meantime, the
// service starts with Windows, or behind the next pause.
class audio_paused {
public:
  audio_paused();
  ~audio_paused() { (void)resume(); }
  audio_paused(const audio_paused&) = delete;
  audio_paused& operator=(const audio_paused&) = delete;

  // Starts them again, once. Returns Windows' number if the audio service does not run within
  // some seconds, else 0.
  unsigned long resume() noexcept;

private:
  std::vector<std::wstring> others_; // that depend on it, and ran
  bool paused_ = true;
};
} // namespace vtr::audio_effect::windows

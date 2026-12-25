// Brings an effect to an output of this computer, for everything that is played there through
// Windows, and takes it away again (decision 0254 items 17 to 19):
//
//   audio_effect::installation its(audio_effect::package_of<night>("1.0", dll));
//   its.look(output);    // refuses here, before anything has changed
//   its.install(output); // ... and "contour remove" or Windows' settings do
//   its.remove();
//
// Installing needs an administrator. It adds a package to the driver of the output's sound card,
// through Windows' own driver installation. Windows wants such a package signed: a certificate
// is made on this computer for it, which the computer trusts until the package is in, some
// seconds, and which goes with its key before `install` returns. The program itself is copied to
// Program Files, and Windows' settings list it under "Installed apps", so that the effect can be
// removed whatever becomes of the file that installed it.
//
// Each step is written down before it is done. So `remove` takes back an installation that was
// cut off at any point, and `install` begins with that when it finds one.
//
// To Windows the output is another one afterwards, both times: its volume is set back to what
// it was, and other settings of it may be lost. **An effect is on one output of the computer at
// a time.**
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vtr/audio_effect/install_error.hpp>
#include <vtr/audio_effect/output.hpp>

namespace vtr::audio_effect {
// An effect as it is installed.
struct package {
  audio_effect::about about;
  std::array<std::uint8_t, 16> id;
  const char* version;            // "0.1", numbers with points, four at most
  std::span<const std::byte> dll; // the whole file that `vtr_audio_effect` made
};
template <class Effect>
[[nodiscard]] package package_of(const char* version, std::span<const std::byte> dll) {
  return {.about = Effect::about, .id = host::id_of<Effect>(), .version = version, .dll = dll};
}

// What is done to the computer, in this order; a removal takes it back from the end.
enum class install_step : std::uint8_t {
  journal, // what is being done is written down
  program, // the program and the package's files, in Program Files
  listed,  // the entry under "Installed apps"
  signing, // a certificate is made, and the package signed with it
  trust,   // the computer trusts the certificate
  effect,  // Windows takes the effect's package
  card,    // and the one for the sound card, whose driver begins anew
  cleaned, // the trust ends, and the files that were only for the installation go
  volume,  // the output gets its volume back
  heard,   // silence is played, and the effect has to leave its mark in the audio engine
};
// Is called before each step. It may end the program there, and a removal still finds all.
using install_progress = std::function<void(install_step)>;

// What a listener is to be told before anything changes.
struct install_look {
  bool makers_effects = false; // the sound card's own ones, which play on beside it
};
// How an installation ended. `heard`: the effect runs in the audio engine. `not_tried`: it is
// installed, but the output could not be opened to try it, because a program has it for itself.
enum class install_end : std::uint8_t { heard, not_tried };

// One effect on this computer. It keeps a reference to nothing but the package's DLL. One
// thread uses it at a time, and one program: a second would undo what the first one does.
class installation {
public:
  // Throws: `invalid_argument` if a name or the version is not one that Windows can write down;
  // `std::bad_alloc`.
  explicit installation(const package&);
  ~installation();
  installation(const installation&) = delete;
  installation& operator=(const installation&) = delete;

  // Whether the program may install and remove: whether it runs as an administrator.
  [[nodiscard]] static bool may();
  // Whether there is anything to remove, also of an installation that was cut off.
  [[nodiscard]] bool is_there() const;

  // Only reads. Throws: `state_conflict` with every `install_error` up to `installed`, but not
  // `no_right`; what `outputs` throws.
  [[nodiscard]] install_look look(const output&) const;
  // Throws: what `look` throws, and `state_conflict` (`no_right`), before anything has changed;
  // `io_failure` (`windows`, `not_heard`) when all of it was taken back, and `left_over` when
  // that failed too: then `remove` may do it later. What `progress` throws is a step that
  // failed.
  install_end install(const output&, const install_progress& progress = {});
  // Takes back everything that is there; nothing is no failure. Every part is tried, whatever
  // fails before it. Throws: `state_conflict` (`no_right`); `io_failure` (`left_over`).
  void remove(const install_progress& progress = {});

  // For who reports a failure: the step at which it was, and Windows' number for it, or 0.
  [[nodiscard]] install_step failed_at() const noexcept;
  [[nodiscard]] std::uint32_t windows_code() const noexcept;
  // Whether Windows asks for a restart to end what was done.
  [[nodiscard]] bool wants_restart() const noexcept;

private:
  struct inside;
  inside* in_;
};
} // namespace vtr::audio_effect

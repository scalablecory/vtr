// Runs an effect's DLL as Windows' audio engine would, in the test's own process (decision
// 0254 item 15). Nothing is installed or registered, no device is opened, nothing sounds:
//
//   testing::engine engine("night.dll", night::about.id);
//   engine.start({.rate = 48000, .channels = 2});
//   engine.process(block);                  // changes it in place
//   settings<night>(engine.store()).set_strength(0.5);
//
// It makes the object, puts one of its own around it, gives it an output with a store for its
// settings, and tells it when they change. That Windows does all this in the same order was
// read and not seen.
//
// While a block is processed, a call of the DLL to a function that it imports from Windows, or
// through an interface that this engine gave it (the log, the output, the store), ends the test
// with a sentence: to allocate, to take a lock or to wait has no place on the audio thread. It
// does not see a function that the DLL found by `GetProcAddress`, a direct system call, a lock
// that spins, or memory that is paged out.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vtr/audio/effects.hpp>
#include <vtr/core/failure.hpp>

struct IAudioSystemEffectsPropertyStore; // Windows': mmdeviceapi.h
struct IUnknown;

namespace vtr::audio_effect::testing {
// `no_dll`: there is no such DLL, or Windows does not load it; `no_effect`: the DLL has no
// effect in it; `refused`: the effect answered a call with a failure; `manifest`: the DLL has a
// manifest inside, with which Windows' own engine would not load it.
enum class engine_error : std::uint8_t { no_dll, no_effect, refused, manifest };
[[nodiscard]] constexpr const char* describe(engine_error why) noexcept {
  switch (why) {
  case engine_error::no_dll:
    return "there is no such DLL, or Windows does not load it";
  case engine_error::no_effect:
    return "the DLL has no audio effect in it";
  case engine_error::refused:
    return "the effect refused a call of the engine";
  case engine_error::manifest:
    return "the DLL has a manifest inside, and Windows' audio engine does not load such a DLL";
  }
  return "unknown error";
}
inline constexpr error_domain engine_error_domain{
    "audio effect test engine",
    [](std::uint16_t detail) noexcept { return describe(static_cast<engine_error>(detail)); }};
constexpr const error_domain& domain_of(engine_error) noexcept { return engine_error_domain; }
constexpr errc to_errc(engine_error why) noexcept {
  return why == engine_error::refused || why == engine_error::manifest ? errc::unsupported
                                                                       : errc::not_found;
}

// An audio engine with one effect. One thread uses it, but for `store()`.
class engine {
public:
  // `dll` is a path, or a name beside the test's program, and `id` the effect's:
  // `night::about.id`. Throws: `invalid_argument` (`no_dll`, `no_effect`, `manifest`),
  // `state_conflict` (`refused`), `std::bad_alloc`.
  engine(const char* dll, const char* id);
  // The effect that VTR_AUDIO_EFFECT made in the test's own program.
  engine();
  ~engine();
  engine(const engine&) = delete;
  engine& operator=(const engine&) = delete;

  // A sound begins and ends. `most_frames` is the longest block that will come. Throws:
  // `state_conflict` (`refused`).
  void start(audio::form like, unsigned most_frames = 4800);
  void stop();
  // One block, whole frames and no more than `most_frames`, changed in place. `silent` says that
  // nothing plays and that what is in `block` does not count. Returns whether the effect says that
  // it is silent now.
  bool process(std::span<float> block, bool silent = false);
  // How much later the sound comes out, in milliseconds.
  [[nodiscard]] double delay_ms() const;

  // The settings of this output, for `settings<Effect>`. The effect hears of a change before
  // the call that made it returns. Another thread may use it while blocks are processed,
  // after `watch(false)`.
  [[nodiscard]] IAudioSystemEffectsPropertyStore& store() noexcept;

  // What Windows would show of the effect, and its switch there.
  [[nodiscard]] bool shown_on() const;
  [[nodiscard]] bool can_switch() const;
  void switch_to(bool on); // throws: `state_conflict` (`refused`)

  // Whether a call to Windows within `process` ends the test. It is so at first. Not for
  // blocks during which another thread is in the DLL: its calls would count too.
  void watch(bool on) noexcept;
  // The lines that the effect has written to Windows' log.
  [[nodiscard]] std::vector<std::string> log() const;

  // The effect's object, for tests that call its interfaces themselves.
  [[nodiscard]] IUnknown& object() noexcept;

private:
  struct inside;
  explicit engine(inside* made);
  inside* in_;
};
} // namespace vtr::audio_effect::testing

// An effect's settings in the store that Windows 11 keeps for each effect on each output
// (decision 0254 item 11), for the effect and for the programs that turn its knobs.
//
// The keys are the effect's own UUID with a number: 2 on or off, 3 the strength, 4 and up the
// knobs in their order. Numbers are VT_R8, switches VT_BOOL.
#pragma once
#include "windows.hpp"

#include <span>
#include <vector>

namespace vtr::audio_effect::windows {
inline constexpr DWORD on_key = 2, strength_key = 3, first_knob_key = 4;

// Everything that is stored. What was missing or of another type is as at first.
struct settings_state {
  bool on = true;
  double strength = 1;
  std::vector<double> knobs;

  explicit settings_state(std::span<const detail::dial> dials);
  [[nodiscard]] detail::standing standing() const noexcept {
    return {.on = on, .strength = strength, .knobs = knobs};
  }
};

// Reads all of it, or returns why the store cannot be read. Throws: `std::bad_alloc`.
HRESULT read_settings(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                      std::span<const detail::dial> dials, settings_state& out);

// One setting to write.
struct change {
  DWORD key;
  double value;
  bool is_switch;
};
// Writes all of `changes`, or returns why not. They count together, once they are committed.
HRESULT write_settings(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                       std::span<const change> changes) noexcept;
} // namespace vtr::audio_effect::windows

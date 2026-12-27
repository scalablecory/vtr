// An effect's settings in the store that Windows 11 keeps for each effect on each output
// (decision 0254 item 11), for the effect and for the programs that turn its knobs.
//
// The keys are the effect's own UUID with a number: 2 on or off, 3 the strength, 4 and up the
// knobs, each at its `place`. Numbers are VT_R8, switches VT_BOOL. For as long as Windows runs,
// 2 also has the effect's mark, a VT_FILETIME.
//
// Far behind the knobs is what an effect that leaves room by itself tells (decision 0264 item
// 7). `needed_key` is kept with the settings: what the last hour of sound needed, written when a
// sound ends. The others are in the part that Windows forgets with a restart: a program writes a
// question, its time in 100 ns since 1601, and each effect that plays there answers beside it,
// in a place of its own, under the time of the question that it answers.
#pragma once
#include "windows.hpp"

#include <optional>
#include <span>
#include <vector>
#include <vtr/audio_effect/running.hpp>

namespace vtr::audio_effect::windows {
inline constexpr DWORD mark_key = 2, on_key = 2, strength_key = 3, first_knob_key = 4;
inline constexpr DWORD needed_key = 1000, question_key = 1001, first_answer_key = 1002;
inline constexpr unsigned most_answers = 8;   // effects that answer at a time
inline constexpr double most_told_room = 100; // decibels: what is stored beyond counts as nothing

// Everything that is stored. What was missing, of another type, or beyond the stops, where no
// program of the effect's puts it, is as at first.
struct settings_state {
  bool on = true;
  double strength = 1;
  std::vector<double> knobs;
  std::optional<audio::decibels> needed; // what an earlier sound needed

  explicit settings_state(std::span<const host::dial> dials);
  [[nodiscard]] host::standing standing() const noexcept {
    return {.on = on, .strength = strength, .knobs = knobs, .needed = needed};
  }
};

// Reads all of it, or returns why the store cannot be read. Throws: `std::bad_alloc`.
HRESULT read_settings(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                      std::span<const host::dial> dials, settings_state& out);

// One setting to write.
struct change {
  DWORD key;
  double value;
  bool is_switch;
};
// Writes all of `changes`, or returns why not. They count together, once they are committed.
HRESULT write_settings(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                       std::span<const change> changes) noexcept;

// The effect's mark that sound goes through it, from inside of the engine: when a sound last
// began, in Windows' 100 ns since 1601. It is in the part of the store that Windows forgets with
// a restart. A program that installs the effect reads it (decision 0254 item 17).
HRESULT write_mark(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept;
// 0 when there is none.
std::uint64_t read_mark(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept;

// The question is the time of now, or, when that has been asked already, a little more. Returns
// why it cannot be written.
HRESULT write_question(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                       std::uint64_t& out) noexcept;
// 0 when nobody has asked.
std::uint64_t read_question(IAudioSystemEffectsPropertyStore& store, const GUID& id) noexcept;
// `place` is below `most_answers`. The numbers are there before the question's time is, so that
// who finds that time finds numbers that are no older.
HRESULT write_answer(IAudioSystemEffectsPropertyStore& store, const GUID& id, unsigned place,
                     std::uint64_t question, const room_now& now) noexcept;
// Every answer to this question, and none to another. Throws: `std::bad_alloc`.
HRESULT read_answers(IAudioSystemEffectsPropertyStore& store, const GUID& id,
                     std::uint64_t question, std::vector<room_now>& out);
} // namespace vtr::audio_effect::windows

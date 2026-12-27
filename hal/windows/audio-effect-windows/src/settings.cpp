// The settings of an effect for a program; contracts in vtr/audio_effect/settings.hpp.
#include "store.hpp"

#include <algorithm>
#include <vtr/audio_effect/settings.hpp>

namespace vtr::audio_effect::detail {
namespace {
void check(HRESULT got) {
  if (got == E_OUTOFMEMORY)
    throw std::bad_alloc(); // NOLINT: what the standard library throws for it
  if (got == E_ACCESSDENIED || got == STG_E_ACCESSDENIED)
    raise<state_conflict>(settings_error::no_right);
  if (FAILED(got))
    raise<io_failure>(settings_error::store);
}
windows::settings_state read_all(IAudioSystemEffectsPropertyStore& store,
                                 const std::array<std::uint8_t, 16>& id,
                                 std::span<const host::dial> dials) {
  windows::settings_state is(dials);
  const HRESULT got = windows::read_settings(store, windows::guid_of(id), dials, is);
  if (FAILED(got) && got != E_OUTOFMEMORY)
    raise<io_failure>(settings_error::store); // to read needs no right that a program could ask for
  check(got);
  return is;
}
} // namespace

stored_settings::stored_settings(IAudioSystemEffectsPropertyStore& store,
                                 const std::array<std::uint8_t, 16>& id,
                                 std::span<const host::dial> dials) noexcept
    : store_(store), id_(id), dials_(dials) {
  store_.AddRef();
}
stored_settings::~stored_settings() { store_.Release(); }

void stored_settings::load(std::span<double> knobs, double& strength, bool& on) const {
  const windows::settings_state is = read_all(store_, id_, dials_);
  std::ranges::copy(is.knobs, knobs.begin());
  strength = is.strength;
  on = is.on;
}
void stored_settings::save(std::span<const double> knobs) const {
  std::vector<windows::change> all;
  all.reserve(knobs.size());
  for (std::size_t i = 0; i < knobs.size(); ++i)
    all.push_back({.key = windows::first_knob_key + dials_[i].place,
                   .value = knobs[i],
                   .is_switch = dials_[i].is_switch});
  check(windows::write_settings(store_, windows::guid_of(id_), all));
}
void stored_settings::save_strength(double strength) const {
  const windows::change one{.key = windows::strength_key, .value = strength, .is_switch = false};
  check(windows::write_settings(store_, windows::guid_of(id_), {&one, 1}));
}
void stored_settings::save_on(bool on) const {
  const windows::change one{.key = windows::on_key, .value = on ? 1.0 : 0.0, .is_switch = true};
  check(windows::write_settings(store_, windows::guid_of(id_), {&one, 1}));
}
std::optional<audio::decibels> stored_settings::needed() const {
  return read_all(store_, id_, dials_).needed;
}
std::vector<room_now> stored_settings::ask_room() const {
  // In milliseconds: between two looks, for the first answer, and from there for the others.
  constexpr unsigned step = 10, most = 400, others = 50;
  const GUID id = windows::guid_of(id_);
  std::uint64_t question = 0;
  check(windows::write_question(store_, id, question));
  std::vector<room_now> answers;
  for (unsigned waited = 0, until = most;; waited += step) {
    check(windows::read_answers(store_, id, question, answers));
    if (!answers.empty())
      until = std::min(until, waited + others);
    if (waited >= until)
      return answers;
    Sleep(step);
  }
}
bool stored_settings::has_played() const noexcept {
  return windows::read_mark(store_, windows::guid_of(id_)) != 0;
}
} // namespace vtr::audio_effect::detail

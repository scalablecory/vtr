// The knobs of an effect on one output, for a program that turns them (decision 0254 items 11
// to 13):
//
//   audio_effect::settings<night> settings(audio_effect::default_output());
//   night now = settings.load();
//   now.hold = 18;
//   settings.save(now);          // heard at once, if the output plays
//   settings.set_strength(0.5);
//   settings.turn_off();         // and on again, it is as strong as it was
//
// Windows 11 keeps them for each output, over a restart and an update of Windows. A test gives
// the interface IAudioSystemEffectsPropertyStore of its own in place of an output.
//
// **Tried only against the store of `testing::engine`**, not against one of Windows.
#pragma once
#include <cstddef>
#include <optional>
#include <span>
#include <vector>
#include <vtr/audio_effect/host.hpp>
#include <vtr/audio_effect/knobs.hpp>
#include <vtr/audio_effect/output.hpp>
#include <vtr/audio_effect/settings_error.hpp>

struct IAudioSystemEffectsPropertyStore; // Windows': mmdeviceapi.h

namespace vtr::audio_effect {
namespace detail {
// What is stored, for an effect that is known by its id and its dials.
class stored_settings {
public:
  stored_settings(IAudioSystemEffectsPropertyStore& store, const std::array<std::uint8_t, 16>& id,
                  std::span<const host::dial> dials) noexcept;
  stored_settings(const output& of, const std::array<std::uint8_t, 16>& id,
                  std::span<const host::dial> dials); // output.cpp
  ~stored_settings();
  stored_settings(const stored_settings&) = delete;
  stored_settings& operator=(const stored_settings&) = delete;

  void load(std::span<double> knobs, double& strength, bool& on) const;
  void save(std::span<const double> knobs) const;
  void save_strength(double strength) const;
  void save_on(bool on) const;
  bool has_played() const noexcept;
  std::optional<audio::decibels> needed() const;
  std::vector<room_now> ask_room() const;

private:
  IAudioSystemEffectsPropertyStore& store_; // with a reference of its own
  std::array<std::uint8_t, 16> id_;
  std::span<const host::dial> dials_;
};
} // namespace detail

// Belongs to one thread at a time. Several programs may each have one: the last one to save
// a setting wins. What is beyond a stop is saved at the stop. What is missing in the store, or
// was put there beyond a stop by something else, is as it is at first: nobody chose it. Every
// call goes to the store: nothing is kept here.
//
// Each throws `io_failure` (`settings_error::store`), those that write also `state_conflict`
// (`settings_error::no_right`), and `std::bad_alloc`. A call that throws has changed nothing.
template <class Effect>
class settings {
public:
  explicit settings(IAudioSystemEffectsPropertyStore& store) noexcept
      : stored_(store, host::id_of<Effect>(), host::dials_of<Effect>) {}
  // Of an output of this computer. Throws: `state_conflict` (`output_error::not_installed`,
  // `gone`; `settings_error::no_right`, `elsewhere`), `io_failure` (`settings_error::store`,
  // `output_error::untold`), `std::bad_alloc`.
  explicit settings(const output& of)
      : stored_(of, host::id_of<Effect>(), host::dials_of<Effect>) {}

  [[nodiscard]] Effect load() const { return all().knobs; }
  void save(const Effect& to) {
    const Effect good = positions<Effect>{.knobs = to}.within_stops().knobs;
    std::array<double, host::dials_of<Effect>.size()> knobs{};
    std::size_t i = 0;
    for (const auto& each : host::knobs_of<Effect>())
      knobs[i++] = each.get(good);
    stored_.save(knobs);
  }

  // From 0, the sound as it came, to 1, all of the effect.
  [[nodiscard]] double strength() const { return all().strength; }
  void set_strength(double strength) {
    stored_.save_strength(positions<Effect>{.strength = strength}.within_stops().strength);
  }

  [[nodiscard]] bool is_on() const { return all().on; }
  void turn_on() { stored_.save_on(true); }
  void turn_off() { stored_.save_on(false); }

  // Whether a sound has gone through the effect since Windows started, which the effect itself
  // says from inside of the audio engine. False also when Windows does not tell.
  [[nodiscard]] bool has_played() const noexcept { return stored_.has_played(); }

  // For an effect that leaves room by itself (`audio::with_room`), and else nothing: how much
  // the last hour of sound needed, as it was when a sound last ended.
  [[nodiscard]] std::optional<audio::decibels> needed() const { return stored_.needed(); }
  // Asks the effect how much room it leaves now, and waits for the answers, at most about 0.4 s.
  // One for each sound that goes through it on this output, up to 8, in no order. None when
  // nothing plays there, or when the effect that is installed is of a version that does not know
  // the question. It writes that question into the store, in the part that Windows forgets with
  // a restart, and so throws `state_conflict` (`settings_error::no_right`) like a call that saves.
  [[nodiscard]] std::vector<room_now> ask_room() const { return stored_.ask_room(); }

private:
  positions<Effect> all() const {
    std::array<double, host::dials_of<Effect>.size()> knobs{};
    positions<Effect> is;
    stored_.load(knobs, is.strength, is.on);
    std::size_t i = 0;
    for (const auto& each : host::knobs_of<Effect>())
      each.put(is.knobs, knobs[i++]);
    return is.within_stops();
  }
  detail::stored_settings stored_;
};
} // namespace vtr::audio_effect

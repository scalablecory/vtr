#include <array>
#include <vtr/audio_process/serial.hpp>
#include <vtr/contour/dynamics.hpp>

int main() {
  using namespace vtr;
  constexpr std::size_t channels = 2;
  auto need = audio_dynamics::requirements(channels);
  auto eq_need = audio_process::requirements(channels, 4);
  if (!need || !eq_need)
    return 1;
  audio_dynamics::config settings;
  settings.amount = .6;
  settings.curve.threshold_db = -45;
  auto low = audio_dynamics::prepare(48000, settings);
  settings.frequency_hz = 240;
  auto body = audio_dynamics::prepare(48000, settings);
  auto eq = contour::prepare(48000);
  if (!low || !body || !eq)
    return 2;
  // This caller uses fixed arrays. A host may allocate the queried counts instead.
  if (need->band_states != channels || need->groups != 1 || need->link_groups != 1 ||
      need->band_scratch != channels || need->energy_scratch != 1 || eq_need->states != 8 ||
      eq_need->scratch != channels)
    return 3;
  std::array<std::array<signal_filter::section_state, channels>, 2> bands{};
  std::array<std::array<audio_dynamics::group_state, 1>, 2> controls{};
  std::array<std::array<audio_dynamics::group_geometry, 1>, 2> geometry{};
  std::array<std::array<double, channels>, 2> band_scratch{};
  std::array<std::array<double, 1>, 2> energy{};
  const audio_dynamics::workspace_view low_work{.band_states = bands[0],
                                                .controls = controls[0],
                                                .links = geometry[0],
                                                .bands = band_scratch[0],
                                                .energy = energy[0]};
  const audio_dynamics::workspace_view body_work{.band_states = bands[1],
                                                 .controls = controls[1],
                                                 .links = geometry[1],
                                                 .bands = band_scratch[1],
                                                 .energy = energy[1]};
  audio_dynamics::processor a, b;
  if (!a.bind(*low, {.channels = channels}, low_work) ||
      !b.bind(*body, {.channels = channels}, body_work))
    return 4;
  audio_process::serial_stage<contour::dynamics_stage, 2> wet{
      std::array{contour::dynamics_stage{&a}, contour::dynamics_stage{&b}}};
  std::array<signal_filter::section_state, 8> eq_state{};
  std::array<double, channels> scratch{};
  audio_process::basic_cascade<decltype(wet)> filter;
  const auto bound =
      filter.bind(*eq, channels, {.states = eq_state, .scratch = scratch}, .8, .5, wet);
  if (!bound) {
    // bound.error().code is the base category. Optional stage_detail is a
    // value containing stage index and original dynamics code/channel/group.
    return bound.error().stage_detail ? 5 : 6;
  }
  if (!a.set_controls({.amount = .8, .punch_preserve = .9}))
    return 7;
  std::array<float, 512> input{}, output{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = static_cast<float>(i % 23) / 64;
  std::size_t at = 0;
  while (at < input.size() / channels) {
    const auto p = filter.process(std::span(input).subspan(at * channels),
                                  std::span(output).subspan(at * channels), 17);
    if (p.why == audio_process::reason::failed)
      return p.stage_detail ? 8 : 9;
    if (!p.produced || p.consumed != p.produced)
      return 10;
    at += p.produced;
  }
  // Only the composition processes/resets borrowed nodes. Live target updates
  // above are permitted; direct node reset/rebind/process is not.
  filter.reset();
  filter.unbind();
  a.unbind();
  b.unbind();
  return 0;
}

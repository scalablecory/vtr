#include <array>
#include <vtr/audio_meter/meter.hpp>
int main() {
  const auto need = vtr::audio_meter::requirements(2);
  if (!need || need->states != 2)
    return 1;
  std::array<vtr::audio_meter::channel_state, 2> state;
  vtr::audio_meter::processor meter;
  if (!meter.bind(2, state))
    return 1;
  const std::array<float, 2> frame{.25f, -.5f};
  if (!meter.process(frame))
    return 1;
  const auto result = meter.read(1);
  return result && result->sample_peak == .5 && result->count == 1 ? 0 : 1;
}

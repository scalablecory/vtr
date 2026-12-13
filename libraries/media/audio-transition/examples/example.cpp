#include <array>
#include <vtr/audio_transition/processor.hpp>
int main() {
  using bank = vtr::audio_process::basic_cascade<vtr::audio_process::no_stage, double>;
  bank a, b;
  std::array<double, 1> a_scratch{}, b_scratch{}, source{}, target{};
  const std::array<vtr::audio_process::section_coefficients, 1> a_plan{},
      b_plan{{{.5, 0, 0, 0, 0}}};
  std::array<vtr::audio_process::section_state, 1> a_state{}, b_state{};
  if (!a.bind(a_plan, 1, {a_state, a_scratch}) || !b.bind(b_plan, 1, {b_state, b_scratch}))
    return 1;
  vtr::audio_transition::processor<bank> stream;
  if (!vtr::audio_transition::requirements(1) || !stream.bind(a, 1, {source, target}))
    return 1;
  const auto admission = stream.transition_to(b, {4, 2});
  if (!admission)
    return 1;
  std::array<float, 6> input{1, 1, 1, 1, 1, 1}, output{};
  const auto r = stream.process(input, output);
  return r.produced == 6 && stream.active_bank() == &b && output.back() == .5f ? 0 : 1;
}

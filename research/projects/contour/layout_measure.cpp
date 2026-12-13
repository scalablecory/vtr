// Retained pay-for-use check against the pre-detail base field layouts.
// tools/probe.py research/projects/contour/layout_measure.cpp
#include <cstdio>
#include <vtr/audio_process/serial.hpp>
#include <vtr/contour/dynamics.hpp>
namespace {
using namespace vtr::audio_process;
struct original_cascade_layout {
  std::span<const section_coefficients> coefficients;
  std::span<section_state> states;
  std::span<double> scratch;
  std::size_t channels;
  double strength, gain;
  phase lifecycle;
  fault failure;
};
struct original_progress_layout {
  std::size_t consumed, produced;
  reason why;
  fault detail;
};
static_assert(sizeof(cascade) == sizeof(original_cascade_layout));
static_assert(alignof(cascade) == alignof(original_cascade_layout));
static_assert(sizeof(progress) == sizeof(original_progress_layout));
static_assert(alignof(progress) == alignof(original_progress_layout));
} // namespace
int main() {
  using single = vtr::contour::dynamic_cascade;
  using serial = vtr::audio_process::basic_cascade<
      vtr::audio_process::serial_stage<vtr::contour::dynamics_stage, 2>>;
  std::printf("cascade=%zu progress=%zu selected_cascade=%zu selected_progress=%zu "
              "serial2_cascade=%zu serial2_progress=%zu group_state=%zu group_geometry=%zu "
              "prepared_plan=%zu dynamics_processor=%zu\n",
              sizeof(vtr::audio_process::cascade), sizeof(vtr::audio_process::progress),
              sizeof(single), sizeof(single::progress_type), sizeof(serial),
              sizeof(serial::progress_type), sizeof(vtr::audio_dynamics::group_state),
              sizeof(vtr::audio_dynamics::group_geometry), sizeof(vtr::audio_dynamics::prepared),
              sizeof(vtr::audio_dynamics::processor));
}

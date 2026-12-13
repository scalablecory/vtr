// The seam where the ensemble outputs' controller plugs into the firmware (plan item L6:
// the PPS delay trim closed on its read-back, and the synthesizer's control). The
// composition calls it once a second, after the loop has run, with what it needs:
//   - the second's report (the loop's state, the codes, the ensemble's time against the
//     OCXO, so the controller can steer the Si5340's DCO and place the ensemble PPS);
//   - the read-back edges of the second in reference time (TDC1.2, the ensemble PPS, and
//     TDC2.2, the Si5340's OUT2 by its edge picker), converted through the same
//     calibrated converter path as every other edge.
// It returns the ensemble PPS edge's offset from ensemble time, if it measured one; the
// host's epoch and $PVTRT carry it. The controller owns its devices (the PIO placer, the
// Si5340 driver), which the platform hands it at construction; the composition knows
// nothing of them, so an image without L6 links none of it (no_outputs is empty).
#pragma once

#include <concepts>
#include <cstdint>
#include <span>

#include <vtr/gpsdo_hat/measurement.hpp>

namespace vtr::gpsdo_hat {

struct outputs_input {
  const second_report& report;
  std::span<const readback> readbacks;
};

struct outputs_report {
  bool ensemble_edge = false;   // the ensemble PPS was measured this second
  double ensemble_offset = 0.0; // its offset from ensemble time, s
};

template <class O>
concept outputs_controller = requires(O& o, const outputs_input& in) {
  { o.second(in) } noexcept -> std::same_as<outputs_report>;
};

// No ensemble outputs: the image as it is until L6 lands.
struct no_outputs {
  outputs_report second(const outputs_input&) noexcept { return {}; }
};
static_assert(outputs_controller<no_outputs>);

} // namespace vtr::gpsdo_hat

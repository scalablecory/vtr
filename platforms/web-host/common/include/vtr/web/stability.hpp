// What an application includes to show its clock's stability (decision 0116 items 5 and
// 6): `web::stability{}`, a host option `web::run<Api>(..., web::ntp(...),
// web::stability{})` takes beside web::ntp, with which the host's NTP service records each
// slew's offset as a phase sample (<vtr/web_host/clock_stability.hpp>); and
// `web::stability_json`, a handler that answers that record as JSON (web-json):
//
//   {"tau0_s":64,"samples":37,"series":2,
//    "points":[{"tau_s":64,"adev":1.2e-9,"mdev":1.1e-9,"tdev_s":4.5e-8,"terms":35}, ...]}
//
// `tau0_s` is the current series' sample interval (the system poll interval, seconds),
// absent before its first sample; `samples` that series' sample count; `series` how many
// series have started (a step or a change of the poll interval starts one). `points` has a
// row per averaging factor m = 1, 2, 4, ..., 128 (tau = m tau0) once the series has a
// sample: ADEV and MDEV (dimensionless) and TDEV (seconds) over the series (NIST SP 1065,
// computed exactly by `libraries/time/stability/`), each absent until it has a term;
// `terms` is ADEV's term count. The handler reads the record through the host view
// (<vtr/web/host_view.hpp>, amendment A1), which the host binds with this option; without
// web::stability it answers 404. An application that does not include this has no
// stability code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/json/bounded.hpp>
#include <vtr/json/fields.hpp>
#include <vtr/web/host_view.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web {

// The host option (the header comment): valid only with web::ntp.
struct stability {
  static constexpr web_host::option_needs needs{};
};

// One averaging time's deviations (the header comment).
struct stability_point {
  double tau_s = 0.0;
  std::optional<double> adev, mdev, tdev_s;
  std::uint64_t terms = 0;
  static constexpr auto json = vtr::json::fields(
      "tau_s", &stability_point::tau_s, "adev", &stability_point::adev, "mdev",
      &stability_point::mdev, "tdev_s", &stability_point::tdev_s, "terms", &stability_point::terms);
};

// The clock's stability as /stability answers it (the header comment).
struct clock_stability {
  static constexpr std::size_t factors = 8; // m = 1 to 2^(factors - 1)

  std::optional<double> tau0_s;
  std::uint64_t samples = 0;
  std::uint64_t series = 0;
  vtr::json::bounded<stability_point, factors> points;
  static constexpr auto json =
      vtr::json::fields("tau0_s", &clock_stability::tau0_s, "samples", &clock_stability::samples,
                        "series", &clock_stability::series, "points", &clock_stability::points);
};

// A handler: the clock's stability record as JSON, or 404 when the host keeps none (no
// web::stability).
inline result<clock_stability, not_found_t> stability_json(host_view& host) noexcept {
  clock_stability out;
  if (!host.stability(out))
    return not_found();
  return out;
}

} // namespace vtr::web

#include <vtr/web_host/clock_stability.hpp>

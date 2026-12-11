// Stability estimates as telemetry: a streaming estimator's deviations, one gauge per
// averaging factor, in the stable text format of `telemetry` (a source for
// telemetry::report). Its own header: a composition that does not export pays nothing.
//
//   <group>.<prefix>_m<m> <value> gauge   floor(deviation * scale), exact (ratio's
//                                          sqrt_scaled): scale 10^18 shows ADEV 1.5e-11 as
//                                          15000000; saturates at 2^64 - 1
//   <group>.<prefix>_m<m>_terms <count>    the terms behind it; 0 means no estimate yet (the
//                                          value is then 0 too), so the list of lines is the
//                                          same on every dump and every core
//
// Not for telemetry::accumulate: it adds gauges, and a sum of deviations from several
// cores is not the deviation of anything (review M3T-11). The lines are the same on every
// core so each core's list can be dumped under its own group; a composition that wants one
// figure runs one estimator over the clock it measures.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/stability/streaming.hpp>
#include <vtr/telemetry/counters.hpp>

namespace vtr::stability {

// For a cumulative estimator (streaming.hpp) or a windowed one (windowed.hpp).
template <class Estimator>
class deviation_report {
public:
  static constexpr std::size_t max_prefix = 16;
  static constexpr std::size_t K = Estimator::factors;
  using estimator_type = Estimator;

  // `prefix` (at most max_prefix bytes; longer is cut) names the estimator ("adev");
  // `scale` is the fixed-point factor (10^18 for dimensionless deviations, 10^12 for a
  // TDEV in seconds to show picoseconds). The estimator must outlive the report.
  constexpr deviation_report(std::string_view group, std::string_view prefix,
                             const estimator_type& e, std::uint64_t scale) noexcept
      : group_(group), e_(&e), scale_(scale) {
    for (std::size_t i = 0; i < K; ++i) {
      name_len_[i] = format_name(names_[i].data(), prefix, e.m(i), false);
      terms_len_[i] = format_name(terms_[i].data(), prefix, e.m(i), true);
    }
  }
  deviation_report(const deviation_report&) = delete; // names point into this object
  deviation_report& operator=(const deviation_report&) = delete;

  // Emits the group: two metrics per averaging factor.
  template <class Emit>
  void operator()(Emit&& emit) const noexcept {
    std::array<telemetry::metric, 2 * K> ms;
    for (std::size_t i = 0; i < K; ++i) {
      std::uint64_t value = 0;
      if (const auto v = e_->variance(i)) {
        const auto s = v->sqrt_scaled(decltype(v->den)(scale_));
        value = !s ? ~std::uint64_t{0} : (s->bit_width() > 64 ? ~std::uint64_t{0} : s->low64());
      }
      ms[2 * i] = telemetry::gauge({names_[i].data(), name_len_[i]}, value);
      ms[2 * i + 1] = {{terms_[i].data(), terms_len_[i]}, e_->terms(i)};
    }
    emit(group_, std::span<const telemetry::metric>(ms));
  }

private:
  static constexpr std::size_t name_room = max_prefix + 2 + 20 + 6; // _m, digits, _terms
  static constexpr std::size_t format_name(char* out, std::string_view prefix, std::uint64_t m,
                                           bool terms) noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < prefix.size() && i < max_prefix; ++i)
      out[n++] = prefix[i];
    out[n++] = '_';
    out[n++] = 'm';
    char d[20];
    int k = 0;
    do
      d[k++] = static_cast<char>('0' + m % 10);
    while (m /= 10);
    while (k)
      out[n++] = d[--k];
    if (terms)
      for (const char c : std::string_view("_terms"))
        out[n++] = c;
    return n;
  }

  std::string_view group_;
  const estimator_type* e_;
  std::uint64_t scale_;
  std::array<std::array<char, name_room>, K> names_{}, terms_{};
  std::array<std::size_t, K> name_len_{}, terms_len_{};
};

} // namespace vtr::stability

#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/filter_design/bands.hpp>
#include <vtr/gain_curve/compression.hpp>
#include <vtr/signal_envelope/envelope.hpp>

namespace vtr::audio_dynamics {
enum class error {
  invalid_parameter,
  design,
  size_overflow,
  storage,
  invalid_groups,
  alias,
  unbound,
  malformed_frame,
  nonfinite_input,
  invalid_state,
  overflow
};
struct fault {
  error code;
  std::size_t channel = 0, group = 0;
};
struct config {
  double frequency_hz = 120, q = .7, amount = 0, punch_preserve = .75;
  gain_curve::compression curve{};
  double fast_seconds = .02, body_seconds = .12;
  double engage_seconds = .03, recover_seconds = .12;
  double onset_db = 3, onset_width_db = 6, floor_db = -120;
};
class prepared;
std::expected<prepared, error> prepare(double rate, config c = {}) noexcept;
class prepared {
  config config_;
  signal_filter::section_coefficients band_;
  signal_envelope::smoothing fast_, body_, engage_, recover_;
  double floor_power_;
  prepared(config c, signal_filter::section_coefficients b, signal_envelope::smoothing f,
           signal_envelope::smoothing s, signal_envelope::smoothing a, signal_envelope::smoothing r,
           double floor)
      : config_(c), band_(b), fast_(f), body_(s), engage_(a), recover_(r), floor_power_(floor) {}
  friend std::expected<prepared, error> prepare(double, config) noexcept;
  friend class processor;

public:
  const config& settings() const noexcept { return config_; }
  const signal_filter::section_coefficients& coefficients() const noexcept { return band_; }
};
inline bool valid(config c) noexcept {
  const double values[]{c.amount,
                        c.punch_preserve,
                        c.fast_seconds,
                        c.body_seconds,
                        c.engage_seconds,
                        c.recover_seconds,
                        c.onset_db,
                        c.onset_width_db,
                        c.floor_db,
                        c.frequency_hz,
                        c.q};
  for (double x : values)
    if (!fmath::isfinite(x))
      return false;
  if (c.amount < 0 || c.amount > 1 || c.punch_preserve < 0 || c.punch_preserve > 1 ||
      c.fast_seconds <= 0 || c.body_seconds <= c.fast_seconds || c.engage_seconds <= 0 ||
      c.recover_seconds <= 0 || c.onset_db < 0 || c.onset_width_db <= 0 || c.floor_db < -600 ||
      c.floor_db > 0 || !gain_curve::valid(c.curve) || c.curve.range_db > 120 ||
      fmath::fabs(c.curve.threshold_db) > 600 || c.curve.knee_db > 120 || c.frequency_hz <= 0 ||
      c.q <= 0)
    return false;
  return true;
}
inline std::expected<prepared, error> prepare(double rate, config c) noexcept {
  if (!valid(c))
    return std::unexpected(error::invalid_parameter);
  const auto b = filter_design::normalized_bandpass(rate, c.frequency_hz, c.q);
  if (!b)
    return std::unexpected(error::design);
  const auto f = signal_envelope::smoothing::prepare(rate, c.fast_seconds);
  const auto s = signal_envelope::smoothing::prepare(rate, c.body_seconds);
  const auto a = signal_envelope::smoothing::prepare(rate, c.engage_seconds);
  const auto r = signal_envelope::smoothing::prepare(rate, c.recover_seconds);
  if (!f || !s || !a || !r)
    return std::unexpected(error::invalid_parameter);
  return prepared{c, *b, *f, *s, *a, *r, fmath::exp(c.floor_db * 0.2302585092994045684)};
}
struct group_state {
  signal_envelope::power_state fast{}, body{};
  double gain_db = 0;
  std::size_t members = 0; // Cold link geometry, preserved by reset.
  friend bool operator==(const group_state&, const group_state&) = default;
};
struct storage {
  std::size_t band_states, groups, band_scratch, energy_scratch;
  static constexpr auto state_alignment = alignof(signal_filter::section_state);
  static constexpr auto group_alignment = alignof(group_state), scratch_alignment = alignof(double);
};
inline std::expected<storage, error> requirements(std::size_t channels,
                                                  std::size_t groups = 1) noexcept {
  if (!channels || !groups || groups > channels)
    return std::unexpected(error::invalid_groups);
  const auto max = std::numeric_limits<std::size_t>::max();
  if (channels > max / sizeof(signal_filter::section_state) || channels > max / sizeof(double) ||
      groups > max / sizeof(group_state) || groups > max / sizeof(double) ||
      channels > max / sizeof(std::size_t))
    return std::unexpected(error::size_overflow);
  return storage{channels, groups, channels, groups};
}
inline bool overlap(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  if (!an || !bn)
    return false;
  const auto x = reinterpret_cast<std::uintptr_t>(a), y = reinterpret_cast<std::uintptr_t>(b);
  return x <= y ? y - x < an : x - y < bn;
}
class processor {
  const prepared* plan_ = nullptr;
  std::size_t channels_ = 0;
  std::span<const std::size_t> map_{};
  std::span<signal_filter::section_state> band_{};
  std::span<group_state> groups_{};
  std::span<double> bands_{}, energy_{};
  bool failed_ = false;
  fault fault_{error::unbound};
  std::size_t group(std::size_t c) const noexcept { return map_.empty() ? 0 : map_[c]; }

public:
  static constexpr std::size_t input_window_frames = 1, output_window_frames = 1;
  bool bound(std::size_t channels) const noexcept { return plan_ && channels_ == channels; }
  fault last_fault() const noexcept { return fault_; }
  bool aliases(const void* p, std::size_t n) const noexcept {
    return overlap(p, n, plan_, plan_ ? sizeof(prepared) : 0) ||
           overlap(p, n, map_.data(), map_.size_bytes()) ||
           overlap(p, n, band_.data(), band_.size_bytes()) ||
           overlap(p, n, groups_.data(), groups_.size_bytes()) ||
           overlap(p, n, bands_.data(), bands_.size_bytes()) ||
           overlap(p, n, energy_.data(), energy_.size_bytes());
  }
  std::expected<void, error> bind(const prepared& plan, std::size_t channels,
                                  std::span<signal_filter::section_state> band,
                                  std::span<group_state> groups, std::span<double> bands,
                                  std::span<double> energy,
                                  std::span<const std::size_t> map = {}) noexcept {
    const auto size = requirements(channels, groups.size());
    if (!size)
      return std::unexpected(size.error());
    if (band.size() < channels || bands.size() < channels || energy.size() < groups.size())
      return std::unexpected(error::storage);
    if ((!map.empty() && map.size() != channels) || (map.empty() && groups.size() != 1))
      return std::unexpected(error::invalid_groups);
    for (auto id : map)
      if (id >= groups.size())
        return std::unexpected(error::invalid_groups);
    for (std::size_t g = 0; g < groups.size(); ++g)
      if (!map.empty() && std::find(map.begin(), map.end(), g) == map.end())
        return std::unexpected(error::invalid_groups);
    band = band.first(channels);
    bands = bands.first(channels);
    energy = energy.first(groups.size());
    struct view {
      const void* p;
      std::size_t n;
    };
    const view views[]{{&plan, sizeof(plan)},
                       {map.data(), map.size_bytes()},
                       {band.data(), band.size_bytes()},
                       {groups.data(), groups.size_bytes()},
                       {bands.data(), bands.size_bytes()},
                       {energy.data(), energy.size_bytes()}};
    for (std::size_t i = 0; i < 6; ++i)
      for (std::size_t j = i + 1; j < 6; ++j)
        if (overlap(views[i].p, views[i].n, views[j].p, views[j].n))
          return std::unexpected(error::alias);
    plan_ = &plan;
    channels_ = channels;
    map_ = map;
    band_ = band;
    groups_ = groups;
    bands_ = bands;
    energy_ = energy;
    for (auto& s : groups_)
      s.members = 0;
    for (std::size_t c = 0; c < channels_; ++c)
      ++groups_[group(c)].members;
    reset();
    return {};
  }
  void reset() noexcept {
    std::fill(band_.begin(), band_.end(), signal_filter::section_state{});
    for (auto& g : groups_) {
      g.fast = {};
      g.body = {};
      g.gain_db = 0;
    }
    failed_ = false;
  }
  void unbind() noexcept { *this = processor{}; }
  // A single binary64 frame; commits frame samples together. Failed arithmetic can advance state.
  std::expected<void, fault> process(std::span<double> frame) noexcept {
    auto fail = [&](fault f) -> std::expected<void, fault> {
      failed_ = true;
      fault_ = f;
      return std::unexpected(f);
    };
    if (failed_)
      return std::unexpected(fault_);
    if (!plan_)
      return fail({error::unbound});
    if (frame.size() != channels_)
      return fail({error::malformed_frame});
    if (aliases(frame.data(), frame.size_bytes()))
      return fail({error::alias});
    for (std::size_t c = 0; c < channels_; ++c)
      if (!fmath::isfinite(frame[c]))
        return fail({error::nonfinite_input, c, group(c)});
    const auto& cfg = plan_->config_;
    if (cfg.amount == 0 || cfg.curve.range_db == 0 || cfg.curve.ratio == 1)
      return {};
    for (std::size_t g = 0; g < groups_.size(); ++g) {
      const auto& s = groups_[g];
      if (!s.members || s.members > channels_ || !fmath::isfinite(s.gain_db) || s.gain_db > 0 ||
          s.gain_db < -cfg.curve.range_db)
        return fail({error::invalid_state, 0, g});
      energy_[g] = 0;
    }
    for (std::size_t c = 0; c < channels_; ++c) {
      if (!fmath::isfinite(band_[c].z1) || !fmath::isfinite(band_[c].z2))
        return fail({error::invalid_state, c, group(c)});
      const auto next = signal_filter::evaluate(plan_->band_, band_[c], frame[c]);
      if (!signal_filter::finite(next))
        return fail({error::overflow, c, group(c)});
      band_[c] = next.next;
      bands_[c] = next.output;
      const auto g = group(c);
      const double power = next.output * next.output;
      if (!fmath::isfinite(power))
        return fail({error::overflow, c, g});
      energy_[g] += power / static_cast<double>(groups_[g].members);
      if (!fmath::isfinite(energy_[g]))
        return fail({error::overflow, c, g});
    }
    for (std::size_t g = 0; g < groups_.size(); ++g) {
      auto& s = groups_[g];
      auto f = signal_envelope::evaluate(plan_->fast_, s.fast, energy_[g]);
      auto b = signal_envelope::evaluate(plan_->body_, s.body, energy_[g]);
      if (!f || !b)
        return fail({error::invalid_state, 0, g});
      s.fast = *f;
      s.body = *b;
      double target = 0;
      if (s.body.value >= plan_->floor_power_) {
        const double body_db = fmath::log(s.body.value) * 4.3429448190325182765;
        const double fast_db =
            fmath::log(std::max(s.fast.value, plan_->floor_power_)) * 4.3429448190325182765;
        const double rise = fast_db - body_db - cfg.onset_db;
        const double onset = rise <= 0                    ? 0
                             : rise >= cfg.onset_width_db ? 1
                                                          : rise / cfg.onset_width_db;
        const auto cut = gain_curve::reduction(cfg.curve, body_db);
        if (!cut)
          return fail({error::overflow, 0, g});
        target = -cfg.amount * (1 - cfg.punch_preserve * onset) * *cut;
      }
      const auto next = signal_envelope::smooth(
          target < s.gain_db ? plan_->engage_ : plan_->recover_, s.gain_db, target);
      if (!next)
        return fail({error::overflow, 0, g});
      s.gain_db = std::clamp(*next, -cfg.curve.range_db, 0.);
      const auto gain = gain_curve::linear(s.gain_db);
      if (!gain)
        return fail({error::overflow, 0, g});
      energy_[g] = *gain;
    }
    for (std::size_t c = 0; c < channels_; ++c) {
      const double g = energy_[group(c)];
      bands_[c] = g == 1 ? frame[c] : frame[c] + (g - 1) * bands_[c];
      if (!fmath::isfinite(bands_[c]))
        return fail({error::overflow, c, group(c)});
    }
    std::copy(bands_.begin(), bands_.end(), frame.begin());
    return {};
  }
};
} // namespace vtr::audio_dynamics

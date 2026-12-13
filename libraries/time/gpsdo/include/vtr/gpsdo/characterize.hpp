// Characterization of an ensemble's clocks from their own records: the Allan variance of
// every pair of clocks at K octave averaging times, the N-cornered hat that separates the
// pairs into each clock's own variance, a fit of each clock's noise model (white PM r and
// q1, q2, q3) to its own variances, and the weights 1 / sigma^2 at a chosen tau.
//
// Clock 0 is the local oscillator; clock 1 + i is ensemble member i. The samples are the
// ensemble's own (member edge minus local time), so the record of pair (0, 1 + i) is z_i
// and of pair (1 + i, 1 + j) is z_i - z_j (the local oscillator cancels). The local
// oscillator's steering is removed (applied_local), so clock 0 is characterized free-
// running. Phases are kept as exact integers in femtoseconds (stability::history), each
// member relative to the first sample of its current run; a gap (an absent sample) or a
// phase beyond 2^62 fs from the run's origin starts a new run, and a pair's terms only
// span samples both members have without a gap. The pair estimators are stability's
// streaming, fully overlapping AVAR (exact sums).
//
// What it does not do: correlated clocks (a correlation group, same-clock members) break
// the hat's independence assumption; leave them out of `use` (characterize one member of
// a same-clock family). The hat is noisy where one clock is far below the others (a
// negative variance is reported as 0 weight and skipped by the fit).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include <vtr/estimation/clock_model.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo/clock_ensemble.hpp>
#include <vtr/gpsdo/pps.hpp>
#include <vtr/stability/confidence.hpp>
#include <vtr/stability/history.hpp>
#include <vtr/stability/streaming.hpp>

namespace vtr::gpsdo {

// N members (N + 1 clocks), K octave averaging factors m = 1, 2, ..., 2^(K-1), each
// member's record in a ring of Cap samples (a power of two, at least 2^K + 1).
template <std::size_t N, std::size_t K, std::size_t Cap = (std::size_t{1} << (K + 1))>
class characterizer {
  static_assert(K >= 1 && Cap >= (std::size_t{1} << K) + 1 && (Cap & (Cap - 1)) == 0,
                "characterizer: Cap must be a power of two of at least 2^K + 1");

public:
  static constexpr std::size_t clocks = N + 1;
  static constexpr std::size_t pairs = clocks * (clocks - 1) / 2;
  static constexpr std::size_t factors = K;
  using mask = std::array<bool, clocks>;

  // tau0: the epoch interval in seconds (an integer number of femtoseconds).
  explicit characterizer(double tau0 = 1.0) noexcept
      : tau0_(tau0), tau0_fs_(static_cast<std::uint64_t>(tau0 * 1e15 + 0.5)),
        hist_(make_histories(std::make_index_sequence<N>{})),
        est_(make_estimators(std::make_index_sequence<pairs>{})) {}
  characterizer(const characterizer&) = delete; // the histories point into storage_
  characterizer& operator=(const characterizer&) = delete;

  // One epoch of the ensemble's samples.
  void add(const std::array<phase_sample, N>& z) noexcept {
    steer_phase_ += steer_frequency_ * tau0_;
    const std::uint64_t n = epoch_;
    for (std::size_t i = 0; i < N; ++i) {
      std::int64_t v = 0;
      bool ok = z[i].valid;
      if (ok) {
        const double free = z[i].phase - steer_phase_;
        if (run_start_[i] == n)
          origin_[i] = free; // the first sample of a run
        const double fs = (free - origin_[i]) * 1e15;
        ok = fmath::fabs(fs) < 0x1p62;
        if (ok)
          v = static_cast<std::int64_t>(fs < 0 ? fs - 0.5 : fs + 0.5);
      }
      hist_[i].push(v);
      if (!ok)
        run_start_[i] = n + 1; // the next sample starts a run
    }
    ++epoch_;
    for (std::size_t i = 0; i < clocks; ++i)
      for (std::size_t j = i + 1; j < clocks; ++j)
        est_[index(i, j)].update(view(i, j));
  }

  // The local oscillator's frequency was steered by `change` (as told to the ensemble).
  void applied_local(double change) noexcept { steer_frequency_ += change; }

  [[nodiscard]] double tau(std::size_t k) const noexcept {
    return static_cast<double>(std::uint64_t{1} << k) * tau0_;
  }
  // AVAR of clock i minus clock j at factor k (dimensionless), 0 without terms yet.
  [[nodiscard]] double pair_avar(std::size_t i, std::size_t j, std::size_t k) const noexcept {
    if (i == j)
      return 0.0;
    const auto v = est_[i < j ? index(i, j) : index(j, i)].variance(k);
    return v ? v->to_double() : 0.0;
  }
  [[nodiscard]] std::uint64_t pair_terms(std::size_t i, std::size_t j,
                                         std::size_t k) const noexcept {
    return i == j ? 0 : est_[i < j ? index(i, j) : index(j, i)].terms(k);
  }

  // Each marked clock's own AVAR at factor k, by the N-cornered hat over the marked
  // clocks; all 0 when fewer than three are marked or a marked pair has no terms.
  [[nodiscard]] std::array<double, clocks> individual_avar(std::size_t k,
                                                           const mask& use) const noexcept {
    std::array<std::array<double, clocks>, clocks> p{};
    for (std::size_t i = 0; i < clocks; ++i)
      for (std::size_t j = i + 1; j < clocks; ++j) {
        if (!use[i] || !use[j])
          continue;
        if (pair_terms(i, j, k) == 0)
          return {};
        p[i][j] = pair_avar(i, j, k);
      }
    return stability::n_cornered_hat(p, use);
  }

  // Clock c's noise model fitted to its own AVAR at the K factors (points the hat could
  // not resolve are skipped). edf per point: the terms over m, a rough count of the
  // independent second differences.
  [[nodiscard]] estimation::noise_fit fit(std::size_t c, const mask& use) const noexcept {
    std::array<estimation::avar_point, K> pts{};
    for (std::size_t k = 0; k < K; ++k) {
      const auto v = individual_avar(k, use);
      std::uint64_t terms = ~std::uint64_t{0};
      for (std::size_t j = 0; j < clocks; ++j)
        if (j != c && use[j]) {
          const std::uint64_t t = pair_terms(c, j, k);
          terms = t < terms ? t : terms;
        }
      const double m = static_cast<double>(std::uint64_t{1} << k);
      pts[k] = {tau(k), v[c], static_cast<double>(terms) / m};
    }
    return estimation::fit_noise(pts);
  }

  // The weights 1 / sigma_i^2 (tau_k) of the marked clocks, normalized to sum to 1; a
  // clock whose hat variance is not positive gets 0.
  [[nodiscard]] std::array<double, clocks> weights(std::size_t k, const mask& use) const noexcept {
    const auto v = individual_avar(k, use);
    std::array<double, clocks> w{};
    double sum = 0;
    for (std::size_t i = 0; i < clocks; ++i)
      if (use[i] && v[i] > 0) {
        w[i] = 1 / v[i];
        sum += w[i];
      }
    if (sum > 0)
      for (auto& x : w)
        x /= sum;
    return w;
  }

  // Fits every marked clock and writes the fits that succeeded into an ensemble
  // configuration: clock 0's q into the local oscillator; an oscillator member's q and its
  // r (capture and edge noise) as its variance; a reference's r as its variance. Returns
  // the number of clocks written.
  template <std::size_t G>
  std::size_t configure(clock_ensemble_config<N, G>& c, const mask& use) const noexcept {
    std::size_t written = 0;
    for (std::size_t i = 0; i < clocks; ++i) {
      if (!use[i])
        continue;
      const auto f = fit(i, use);
      if (!f.ok)
        continue;
      if (i == 0) {
        c.local.q1 = f.noise.q1;
        c.local.q2 = f.noise.q2;
        c.local.q3 = f.noise.q3;
      } else {
        member_config& m = c.members[i - 1];
        if (m.role == member_role::oscillator && m.same_clock < 0) {
          m.noise.q1 = f.noise.q1;
          m.noise.q2 = f.noise.q2;
          m.noise.q3 = f.noise.q3;
        }
        if (f.noise.r > 0)
          m.variance = f.noise.r;
      }
      ++written;
    }
    return written;
  }

  [[nodiscard]] std::uint64_t epochs() const noexcept { return epoch_; }

private:
  using hist = stability::history<0>;

  // The record of clock i minus clock j (i < j; clock 0 is the local oscillator, whose
  // record against member j is z_j itself), over the samples both hold without a gap.
  struct pair_view {
    static constexpr unsigned moments = 0;
    const hist* a; // clock j's member record
    const hist* b; // clock i's member record, or null for the local oscillator
    std::uint64_t start;
    [[nodiscard]] std::uint64_t count() const noexcept { return a->count(); }
    [[nodiscard]] std::size_t capacity() const noexcept { return a->capacity(); }
    [[nodiscard]] bool holds(std::uint64_t n) const noexcept { return n >= start && a->holds(n); }
    [[nodiscard]] std::int64_t x(std::uint64_t n) const noexcept {
      return b == nullptr ? a->x(n) : a->x(n) - b->x(n);
    }
  };
  [[nodiscard]] pair_view view(std::size_t i, std::size_t j) const noexcept {
    const std::size_t mj = j - 1;
    if (i == 0)
      return {&hist_[mj], nullptr, run_start_[mj]};
    const std::size_t mi = i - 1;
    const std::uint64_t s = run_start_[mi] > run_start_[mj] ? run_start_[mi] : run_start_[mj];
    return {&hist_[mj], &hist_[mi], s};
  }
  static constexpr std::size_t index(std::size_t i, std::size_t j) noexcept {
    return i * (2 * clocks - i - 1) / 2 + (j - i - 1);
  }
  template <std::size_t... I>
  std::array<hist, N> make_histories(std::index_sequence<I...>) noexcept {
    return {hist(std::span<hist::entry>(storage_[I]))...};
  }
  template <std::size_t... I>
  std::array<stability::adev<K>, pairs> make_estimators(std::index_sequence<I...>) const noexcept {
    return {((void)I, stability::adev<K>(stability::octaves<K>(), tau0_fs_))...};
  }

  double tau0_;
  std::uint64_t tau0_fs_;
  std::array<std::array<hist::entry, Cap>, N> storage_{};
  std::array<hist, N> hist_;
  std::array<stability::adev<K>, pairs> est_;
  std::array<std::uint64_t, N> run_start_{};
  std::array<double, N> origin_{};
  std::uint64_t epoch_ = 0;
  double steer_frequency_ = 0.0;
  double steer_phase_ = 0.0;
};

} // namespace vtr::gpsdo

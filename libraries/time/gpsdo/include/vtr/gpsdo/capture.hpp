// From a time-to-digital converter's reading to exact time against the reference
// oscillator (design/hardware/gpsdo-hat.md, "Measurement channels"; decision 0086).
//
// The HAT's two ScioSense AS6500 converters take the OCXO's 10 MHz as their reference
// clock and report each stop edge as (REFID, TSTOP): REFID the index of the reference
// period the edge fell in (counted since the last RSTIDX pulse, 24 bits over SPI, so it
// wraps every 1.68 s at 10 MHz) and TSTOP the time from that period's start in units of
// the period / REFCLK_DIVISIONS (datasheet DS000640 v4-00, sections 7.2.9 and 8.1). The
// RP2350's PIO, on a 150 MHz clock derived from the same OCXO, knows roughly when each
// edge came (the PPS on a GPIO, or the arm time of an edge picker): a coarse window. This
// header turns the two into one exact time and back into phase:
//
//   ref_time             whole reference periods plus a Q0.32 fraction; exact + and -
//   decode_result        a channel's six result bytes -> (REFID, TSTOP), refusing the
//                        empty-FIFO marker and out-of-range codes (device input: fuzzed)
//   code_density<Bins>   the converter's residual calibration: a histogram of the codes
//                        of edges uncorrelated with the reference (the code-density test)
//                        whose cumulative sum maps a code to its true fraction of the
//                        period, so a gain error and a nonlinearity (INL) both drop out
//   tdc_converter        (REFID, TSTOP) + coarse window -> ref_time since index 0: REFID
//                        is extended across its wraps to the period nearest the window,
//                        and refused when the fine time is outside the window
//   frequency_phase      phase of a clock-rate input (sampled by an edge picker) against
//                        the reference, modulo its period, unwrapped across samples from
//                        the nominal frequency; refused when the unwrap is ambiguous
//   skew_calibration     the fixed offset between two channels (or two converters, which
//                        share the reference and RSTIDX, so their indexes align) from
//                        captures of one common edge; interval() subtracts it
//
// The PPS channels use pps_phase's TDC path (pps.hpp), which takes a ref_time.
//
// Coarse/fine boundary: an edge just after a reference edge can be seen by the coarse
// clock in the period before (and one just before it in the period after). The fraction
// is never combined with the coarse period: the period comes from REFID's own low bits,
// extended to the period nearest the window's centre, so both sides resolve; the window
// only has to be within 2^23 periods of the truth to extend and must contain the fine
// time to be accepted.
#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::gpsdo {

inline constexpr std::uint64_t q32_one = std::uint64_t{1} << 32;

// A time (or an interval) in reference periods: whole periods plus a Q0.32 fraction, so
// 23 fs at 10 MHz. Addition and subtraction are exact (the period part wraps only past
// 2^63 periods); only periods() rounds.
struct ref_time {
  std::int64_t period = 0;
  std::uint32_t frac = 0; // Q0.32 of a period, [0, 1)

  friend constexpr bool operator==(const ref_time&, const ref_time&) = default;
  friend constexpr auto operator<=>(const ref_time&, const ref_time&) = default;
  friend constexpr ref_time operator-(ref_time a, ref_time b) noexcept {
    return {a.period - b.period - (a.frac < b.frac ? 1 : 0),
            static_cast<std::uint32_t>(a.frac - b.frac)};
  }
  friend constexpr ref_time operator+(ref_time a, ref_time b) noexcept {
    const auto f = static_cast<std::uint32_t>(a.frac + b.frac);
    return {a.period + b.period + (f < a.frac ? 1 : 0), f};
  }
  // From a signed Q32 count of periods.
  static constexpr ref_time from_q32(std::int64_t q) noexcept {
    return {q >> 32, static_cast<std::uint32_t>(static_cast<std::uint64_t>(q))};
  }
  [[nodiscard]] constexpr double periods() const noexcept {
    return static_cast<double>(period) + static_cast<double>(frac) * 0x1p-32;
  }
  [[nodiscard]] constexpr double seconds(std::uint64_t reference_hz) const noexcept {
    return periods() / static_cast<double>(reference_hz);
  }
};

enum class capture_error : std::uint8_t {
  none,            // (an input_phase that is valid and continues its segment)
  empty,           // the channel's FIFO was empty (the converter reads 0xFFFFFF)
  stop_range,      // TSTOP at or above REFCLK_DIVISIONS, which the converter never reports
  refid_range,     // REFID wider than the configured index width
  bad_window,      // a coarse window with a negative span or one of 2^29 ticks or more
  coarse_mismatch, // the fine time lies outside the coarse window
  out_of_bound,    // frequency unwrap: no whole number of input periods fits the bound
  ambiguous,       // frequency unwrap: more than one whole number of input periods fits
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(capture_error why) noexcept {
  switch (why) {
  case capture_error::none:
    return "no error";
  case capture_error::empty:
    return "the time converter had no measurement: does the input have a signal?";
  case capture_error::stop_range:
    return "the time converter gave a fraction that it cannot have: check its settings and wires";
  case capture_error::refid_range:
    return "the time converter counts further than it is set to: check its settings and wires";
  case capture_error::bad_window:
    return "the coarse time around the pulse is backwards or too long";
  case capture_error::coarse_mismatch:
    return "the coarse and the fine time of the pulse do not agree";
  case capture_error::out_of_bound:
    return "the input is further from its frequency than it may be: is it the right signal?";
  case capture_error::ambiguous:
    return "too much time between two measurements to tell how many periods passed";
  }
  return "unknown error";
}

// One stop result as read: the reference index and the stop time in LSBs.
struct tdc_raw {
  std::uint32_t refid = 0;
  std::uint32_t stop = 0;
  friend constexpr bool operator==(const tdc_raw&, const tdc_raw&) = default;
};

struct converter_config {
  // REFCLK_DIVISIONS (CFG3 to CFG5): the stop LSB is the reference period / divisions,
  // 1 ps at 10 MHz with 100000. At most 2^20 (the SPI stop result has 20 valid bits).
  std::uint32_t divisions = 100'000;
  // REFID's width as read over SPI: three bytes. The datasheet (8.1.2) also calls 20 bits
  // the maximum length; the bench (phase 15) settles which, and only this changes.
  unsigned refid_bits = 24;
  std::uint32_t coarse_per_ref = 15; // coarse ticks per reference period (150 / 10 MHz)
  // The coarse count of the reference edge that starts index 0 (one reference period
  // after RSTIDX is released, datasheet 8.4.2). Uncertainty in it belongs in the windows.
  std::int64_t coarse_at_zero = 0;
};

// The coarse knowledge of one edge: it came no earlier than `earliest` and no later than
// `earliest + span`, in coarse ticks (a PPS GPIO capture less its synchronizer latency, or
// an edge picker's arm time plus its delay and one input period).
struct coarse_window {
  std::int64_t earliest = 0;
  std::int64_t span = 0;
};

// The six bytes of a channel's result register, CHANNELn at addresses 8 + 6(n - 1):
// REFID bytes #3, #2, #1 (most significant first), then TSTOP the same way (DS000640
// figure 29). The empty-FIFO marker (all six 0xFF, section 8.5.4) is refused, as are a
// stop at or above `divisions` and an index wider than `refid_bits`.
constexpr std::expected<tdc_raw, capture_error> decode_result(std::span<const std::uint8_t, 6> b,
                                                              const converter_config& c) noexcept {
  const std::uint32_t refid = (std::uint32_t{b[0]} << 16) | (std::uint32_t{b[1]} << 8) | b[2];
  const std::uint32_t stop = (std::uint32_t{b[3]} << 16) | (std::uint32_t{b[4]} << 8) | b[5];
  if (refid == 0xFF'FFFFu && stop == 0xFF'FFFFu)
    return std::unexpected(capture_error::empty);
  if (stop >= c.divisions)
    return std::unexpected(capture_error::stop_range);
  if (c.refid_bits < 24 && (refid >> c.refid_bits) != 0)
    return std::unexpected(capture_error::refid_range);
  return tdc_raw{refid, stop};
}

struct density_config {
  std::uint32_t divisions = 100'000; // the converter's REFCLK_DIVISIONS
  // Edges before the table replaces the identity (an error of about 1.6 / sqrt(n) of a
  // period remains, the empirical distribution's, so a table from fewer edges than the
  // square of (period / INL) is worse than none: 2.5e7 for 20 ps at 10 MHz).
  std::uint64_t min_count = std::uint64_t{1} << 24;
  // When the histogram holds this many edges it is halved, so it follows a converter
  // that changes with temperature with a memory of about this many edges. At most 2^31.
  std::uint64_t memory = std::uint64_t{1} << 28;
};

// The code-density test. Edges uncorrelated with the reference (the TCXO's picked edges:
// 12 MHz is no harmonic of 10 MHz, so their phase in the period is uniform) fall into a
// code with probability equal to the code's width in time. The cumulative histogram up to
// a code is therefore that code's position in the period: the table learns the converter's
// transfer function, gain and nonlinearity together, against the reference period as full
// scale (the reference period itself is the calibration standard, as in the AS6500's own
// calibration, whose residual this is). It cannot see a constant offset (a shift of every
// code is invisible to uniform edges): that is the channel's delay, in skew_calibration.
//
// Bins (default 1024, 98 ps each at 10 MHz) set the finest structure learned; the table
// is piecewise linear between bin edges. Storage: 4 bytes per bin twice.
template <std::size_t Bins = 1024>
class code_density {
  static_assert(Bins >= 2 && Bins <= (std::size_t{1} << 16), "code_density: 2 to 65536 bins");

public:
  constexpr explicit code_density(density_config c) noexcept : c_(c) {
    VTR_ASSERT(c.divisions >= Bins && c.divisions <= (1u << 20));
    VTR_ASSERT(c.memory >= 2 && c.memory <= (std::uint64_t{1} << 31));
    VTR_ASSERT(c.min_count >= 1 && c.min_count <= c.memory / 2);
  }

  // One uncorrelated edge's stop code. A code at or above `divisions` is not counted.
  constexpr bool add(std::uint32_t stop) noexcept {
    if (stop >= c_.divisions) {
      ++ignored_;
      return false;
    }
    ++hist_[bin(stop)];
    if (++total_ >= c_.memory)
      halve();
    return true;
  }

  // Rebuilds the table from the histogram (O(Bins); once a second is plenty). Until the
  // histogram holds min_count edges the previous table (or the identity) stays in use.
  constexpr void update() noexcept {
    if (total_ < c_.min_count)
      return;
    std::uint64_t below = 0;
    for (std::size_t i = 0; i < Bins; ++i) {
      const std::uint64_t q = ((below << 32) + total_ / 2) / total_;
      cdf_[i] = q >= q32_one ? 0xFFFF'FFFFu : static_cast<std::uint32_t>(q);
      below += hist_[i];
    }
    calibrated_ = true;
  }

  // The fraction of the period a code stands for, Q32 in [0, 2^32]: the identity
  // (stop / divisions, rounded) until the first table, then the table interpolated at the
  // middle of the code's cell.
  [[nodiscard]] constexpr std::uint64_t fraction(std::uint32_t stop) const noexcept {
    if (stop >= c_.divisions)
      return q32_one;
    if (!calibrated_)
      return ((std::uint64_t{stop} << 32) + c_.divisions / 2) / c_.divisions;
    const std::size_t i = bin(stop);
    const std::uint64_t lo = lower(i), w = lower(i + 1) - lo;
    const std::uint64_t c0 = cdf_[i], c1 = i + 1 == Bins ? q32_one : cdf_[i + 1];
    return c0 + ((c1 - c0) * (2 * (stop - lo) + 1) + w) / (2 * w);
  }

  [[nodiscard]] constexpr bool calibrated() const noexcept { return calibrated_; }
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return total_; }
  [[nodiscard]] constexpr std::uint64_t ignored() const noexcept { return ignored_; }
  [[nodiscard]] constexpr std::uint32_t divisions() const noexcept { return c_.divisions; }

  // The gain error g: the codes span divisions * (1 + g) per reference period, from the
  // histogram's mean code (each bin taken at its middle). 0 with no edges.
  [[nodiscard]] constexpr double gain() const noexcept {
    if (total_ == 0)
      return 0.0;
    double s = 0;
    for (std::size_t i = 0; i < Bins; ++i)
      s += static_cast<double>(hist_[i]) * static_cast<double>(lower(i) + lower(i + 1));
    const double mean = s / (2.0 * static_cast<double>(total_)); // of stop + 1/2
    return 2.0 * mean / static_cast<double>(c_.divisions) - 1.0;
  }

  // The table's statistical error bound, periods: the empirical distribution of n edges
  // is within 1.63 / sqrt(n) of the true one everywhere, with probability 0.99
  // (Kolmogorov); its rms over the period is 0.41 / sqrt(n). 1 with no edges.
  [[nodiscard]] constexpr double statistical_bound() const noexcept {
    return total_ == 0 ? 1.0 : 1.63 / fmath::sqrt(static_cast<double>(total_));
  }

private:
  [[nodiscard]] constexpr std::size_t bin(std::uint32_t stop) const noexcept {
    return static_cast<std::size_t>(std::uint64_t{stop} * Bins / c_.divisions);
  }
  // The first code of bin i (i = Bins gives divisions).
  [[nodiscard]] constexpr std::uint64_t lower(std::size_t i) const noexcept {
    return (std::uint64_t{i} * c_.divisions + Bins - 1) / Bins;
  }
  // Halves every bin, carrying the odd counts from bin to bin so the cumulative sums
  // (what the table is made of) stay within one count of half.
  constexpr void halve() noexcept {
    std::uint32_t carry = 0;
    total_ = 0;
    for (auto& h : hist_) {
      const std::uint64_t v = std::uint64_t{h} + carry;
      h = static_cast<std::uint32_t>(v >> 1);
      carry = static_cast<std::uint32_t>(v & 1);
      total_ += h;
    }
  }

  density_config c_;
  std::array<std::uint32_t, Bins> hist_{};
  std::array<std::uint32_t, Bins> cdf_{}; // Q32 fraction below each bin's first code
  std::uint64_t total_ = 0;
  std::uint64_t ignored_ = 0;
  bool calibrated_ = false;
};

class tdc_converter {
public:
  constexpr explicit tdc_converter(converter_config c) noexcept : c_(c) {
    VTR_ASSERT(c.divisions >= 2 && c.divisions <= (1u << 20));
    VTR_ASSERT(c.refid_bits >= 2 && c.refid_bits <= 24);
    VTR_ASSERT(c.coarse_per_ref >= 1 && c.coarse_per_ref <= 1024);
    VTR_ASSERT(c.coarse_at_zero > -(std::int64_t{1} << 60) &&
               c.coarse_at_zero < (std::int64_t{1} << 60));
  }

  [[nodiscard]] constexpr const converter_config& config() const noexcept { return c_; }

  // The edge's time in reference periods since index 0, uncalibrated (stop / divisions).
  [[nodiscard]] constexpr std::expected<ref_time, capture_error>
  convert(tdc_raw r, coarse_window w) const noexcept {
    if (r.stop >= c_.divisions)
      return std::unexpected(capture_error::stop_range);
    return place(r.refid, ((std::uint64_t{r.stop} << 32) + c_.divisions / 2) / c_.divisions, w);
  }
  // The same through a calibration table (which must be for this converter's divisions).
  template <std::size_t Bins>
  [[nodiscard]] constexpr std::expected<ref_time, capture_error>
  convert(tdc_raw r, coarse_window w, const code_density<Bins>& cal) const noexcept {
    VTR_ASSERT(cal.divisions() == c_.divisions);
    if (r.stop >= c_.divisions)
      return std::unexpected(capture_error::stop_range);
    return place(r.refid, cal.fraction(r.stop), w);
  }

private:
  static constexpr std::int64_t floor_div(std::int64_t a, std::int64_t b) noexcept {
    const std::int64_t q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
  }

  // Extends REFID to the period nearest the window's centre, adds the fraction, and checks
  // the result lies in the window, all in exact integers.
  [[nodiscard]] constexpr std::expected<ref_time, capture_error>
  place(std::uint32_t refid, std::uint64_t frac, coarse_window w) const noexcept {
    const std::uint64_t mask = (std::uint64_t{1} << c_.refid_bits) - 1;
    if (refid > mask)
      return std::unexpected(capture_error::refid_range);
    if (w.span < 0 || w.span >= (std::int64_t{1} << 29))
      return std::unexpected(capture_error::bad_window);
    constexpr std::int64_t far = std::int64_t{1} << 60; // keeps 2 dc + span in range
    if (w.earliest <= -far || w.earliest >= far)
      return std::unexpected(capture_error::bad_window);
    const auto k = static_cast<std::int64_t>(c_.coarse_per_ref);
    const std::int64_t dc = w.earliest - c_.coarse_at_zero;   // ticks since index 0 began
    const std::int64_t q = floor_div(2 * dc + w.span, 2 * k); // the centre's period
    // refid - q modulo 2^bits, as the signed difference in (-2^(bits-1), 2^(bits-1)].
    std::uint64_t d = (std::uint64_t{refid} - static_cast<std::uint64_t>(q)) & mask;
    std::int64_t dn = static_cast<std::int64_t>(d);
    if (d > (mask >> 1) + 1)
      dn -= static_cast<std::int64_t>(mask) + 1;
    std::int64_t period = q + dn;
    if (frac >= q32_one) { // a calibrated code at the very end of the period
      frac -= q32_one;
      ++period;
      ++dn;
    }
    // Far outside the window: refuse before the products below can overflow.
    if ((dn < 0 ? -dn : dn) > w.span / k + 2)
      return std::unexpected(capture_error::coarse_mismatch);
    // The fine time less the window's start, in Q32 ticks: |terms| < 2^62.
    const std::int64_t base = dc - q * k; // the window's start from period q's, ticks
    const std::int64_t rel =
        (dn * k - base) * static_cast<std::int64_t>(q32_one) + static_cast<std::int64_t>(frac) * k;
    if (rel < 0 || rel > w.span * static_cast<std::int64_t>(q32_one))
      return std::unexpected(capture_error::coarse_mismatch);
    return ref_time{period, static_cast<std::uint32_t>(frac)};
  }

  converter_config c_;
};

// b - a - skew: the interval from a capture on one channel to a capture on another (on
// the same converter or the other one: both share the reference and RSTIDX), less the
// channels' fixed skew. Exact.
constexpr ref_time interval(ref_time a, ref_time b, ref_time skew = {}) noexcept {
  return b - a - skew;
}

// The skew between two channels from captures of one common edge (a calibration source
// fanned out to both, once per board): the mean of b - a. Each difference is taken
// relative to the first, and one more than 256 periods from it is refused, so the sums
// are exact integers.
class skew_calibration {
public:
  constexpr bool add(ref_time a, ref_time b) noexcept {
    const ref_time d = b - a;
    if (n_ == 0)
      first_ = d;
    const ref_time e = d - first_;
    if (e.period < -256 || e.period >= 256 || n_ >= (std::uint64_t{1} << 20))
      return false;
    const std::int64_t q = e.period * static_cast<std::int64_t>(q32_one) + e.frac;
    sum_ += q;
    const double x = static_cast<double>(q) * 0x1p-32;
    sum2_ += x * x;
    ++n_;
    return true;
  }
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return n_; }
  // The mean of b - a, rounded to the nearest 2^-32 period.
  [[nodiscard]] constexpr ref_time skew() const noexcept {
    if (n_ == 0)
      return {};
    const auto n = static_cast<std::int64_t>(n_);
    const std::int64_t s = sum_ + (sum_ >= 0 ? n / 2 : -(n / 2));
    return first_ + ref_time::from_q32(s / n);
  }
  // The standard deviation of b - a, periods.
  [[nodiscard]] constexpr double deviation() const noexcept {
    if (n_ < 2)
      return 0.0;
    const double n = static_cast<double>(n_);
    const double m = static_cast<double>(sum_) * 0x1p-32 / n;
    const double v = (sum2_ - n * m * m) / (n - 1);
    return v > 0 ? fmath::sqrt(v) : 0.0;
  }

private:
  ref_time first_{};
  std::int64_t sum_ = 0; // Q32 periods, relative to first_
  double sum2_ = 0;
  std::uint64_t n_ = 0;
};

struct frequency_config {
  std::uint64_t reference_hz = 10'000'000;
  // The input's nominal period as num / den reference periods (10 MHz on a 10 MHz
  // reference: 1 / 1; 12 MHz: 5 / 6). num at most 2^20, den at most 2^16.
  std::uint32_t period_num = 1;
  std::uint32_t period_den = 1;
  // The largest believable fractional frequency offset of the input from its nominal
  // (plus the rate hint), against the reference.
  double max_offset = 1e-5;
  // The largest change of the edge timing noise between two samples, s (the converter's
  // 20 ps rms and the input's own jitter, both edges: a few nanoseconds for a GNSS
  // receiver's CLK_OUT or the Pi's fractional GPCLK).
  double noise = 2e-9;
  // Consecutive samples refused as out of bound after which the next one starts a new
  // segment (a frequency step or a missed arm, rather than a glitch).
  std::uint32_t restart_after = 4;
};

struct input_phase {
  bool valid = false;
  // Why not, when !valid; when valid and a new segment starts on a sample that did not
  // continue the old one, why it did not (ambiguous, out_of_bound).
  capture_error error{};
  std::uint32_t segment = 0; // increments each time continuity is lost (a new anchor)
  std::int64_t edges = 0;    // input periods since the segment's anchor
  // Reference minus input, s: at the anchor the edge's position in the input period
  // ([0, period)); unwrapped from there by the elapsed reference time less the input
  // periods elapsed. It grows when the reference runs fast against the input.
  double phase = 0.0;
};

// The phase of a clock-rate input sampled one edge at a time (an edge picker armed by the
// MCU). Between two samples Dt reference periods apart, a whole number m of input periods
// P elapsed; the phase moved by Dt - m P. The m kept is the one whose phase change is
// within max_offset Dt + noise of the predicted rate's; if none is, the sample is refused
// (out_of_bound), and if two are (a gap long enough that max_offset Dt reaches half a
// period: 41 ms for a 12 MHz input at 1e-6), the unwrap cannot continue and the sample
// anchors a new segment. Exact integers in units of 2^-32 / den periods.
class frequency_phase {
public:
  constexpr explicit frequency_phase(frequency_config c) noexcept : c_(c) {
    VTR_ASSERT(c.reference_hz > 0);
    VTR_ASSERT(c.period_num >= 1 && c.period_num <= (1u << 20));
    VTR_ASSERT(c.period_den >= 1 && c.period_den <= (1u << 16));
    VTR_ASSERT(c.max_offset >= 0 && c.noise >= 0);
  }

  // The expected fractional rate of the phase (reference against input), from a filter
  // that tracks it; the unwrap predicts with it. 0 by default.
  constexpr void set_rate(double y) noexcept { rate_ = y; }

  constexpr input_phase add(ref_time t) noexcept {
    if (!started_)
      return anchor(t);
    const ref_time dt = t - last_;
    if (dt.period < 0) // a capture older than the last: not a sample of this sequence
      return refuse(capture_error::out_of_bound, t);
    if (dt.period >= (std::int64_t{1} << 31))
      return anchor(t, capture_error::ambiguous);
    const auto num = static_cast<std::int64_t>(c_.period_num);
    const auto den = static_cast<std::int64_t>(c_.period_den);
    const std::int64_t unit = static_cast<std::int64_t>(q32_one) * den; // u per period
    const std::int64_t pu = num * static_cast<std::int64_t>(q32_one);   // u per input period
    const std::int64_t a = dt.period * den;                             // < 2^47
    const std::int64_t m0 = a / num;
    const std::int64_t r = (a - m0 * num) * static_cast<std::int64_t>(q32_one) +
                           static_cast<std::int64_t>(dt.frac) * den; // u, [0, 2^53)
    const double span = dt.periods();
    const double pred = rate_ * span * static_cast<double>(unit);
    const double bound = (c_.max_offset * span + c_.noise * static_cast<double>(c_.reference_hz)) *
                         static_cast<double>(unit);
    if (!(pred > -0x1p60 && pred < 0x1p60) || !(bound < 0x1p60))
      return anchor(t, capture_error::ambiguous);
    // The m (as m0 + j) whose phase change r - j P is nearest the prediction.
    const double jf = (static_cast<double>(r) - pred) / static_cast<double>(pu);
    const auto j = static_cast<std::int64_t>(jf < 0 ? jf - 0.5 : jf + 0.5);
    const auto fits = [&](std::int64_t jj) {
      const double d = static_cast<double>(r - jj * pu) - pred;
      return (d < 0 ? -d : d) <= bound;
    };
    if (!fits(j))
      return refuse(capture_error::out_of_bound, t);
    if (fits(j - 1) || fits(j + 1))
      return anchor(t, capture_error::ambiguous);
    misses_ = 0;
    edges_ += m0 + j;
    x_ = x_ + ref_time::from_q32(r - j * pu);
    last_ = t;
    return {true, {}, segment_, edges_, seconds()};
  }

  // Forgets the anchor: the next sample starts a new segment.
  constexpr void restart() noexcept { started_ = false; }
  [[nodiscard]] constexpr std::uint64_t refused() const noexcept { return refused_; }
  [[nodiscard]] constexpr std::uint64_t ambiguous() const noexcept { return ambiguous_; }

private:
  [[nodiscard]] constexpr double seconds() const noexcept {
    return x_.periods() / static_cast<double>(c_.period_den) / static_cast<double>(c_.reference_hz);
  }
  // The edge's position in the input period, t mod (num / den), exactly.
  constexpr input_phase anchor(ref_time t) noexcept {
    const auto num = static_cast<std::int64_t>(c_.period_num);
    const auto den = static_cast<std::int64_t>(c_.period_den);
    std::int64_t wm = t.period % num;
    if (wm < 0)
      wm += num;
    const std::int64_t pu = num * static_cast<std::int64_t>(q32_one);
    const std::int64_t r = ((wm * den) % num) * static_cast<std::int64_t>(q32_one) +
                           static_cast<std::int64_t>(t.frac) * den;
    x_ = ref_time::from_q32(r % pu);
    if (started_)
      ++segment_;
    started_ = true;
    misses_ = 0;
    edges_ = 0;
    last_ = t;
    return {true, {}, segment_, 0, seconds()};
  }
  constexpr input_phase anchor(ref_time t, capture_error why) noexcept {
    if (why == capture_error::ambiguous)
      ++ambiguous_;
    auto s = anchor(t);
    s.error = why;
    return s;
  }
  constexpr input_phase refuse(capture_error why, ref_time t) noexcept {
    ++refused_;
    if (++misses_ > c_.restart_after)
      return anchor(t, why);
    return {false, why, segment_, edges_, 0.0};
  }

  frequency_config c_;
  bool started_ = false;
  std::uint32_t segment_ = 0;
  std::uint32_t misses_ = 0;
  std::int64_t edges_ = 0;
  ref_time last_{};
  ref_time x_{}; // the phase, in 1 / den periods (whole and Q32)
  double rate_ = 0.0;
  std::uint64_t refused_ = 0, ambiguous_ = 0;
};

} // namespace vtr::gpsdo

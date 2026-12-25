// TCP (RFC 9293) as a sans-I/O state machine: the caller feeds parsed segments and time in,
// and pulls segments to transmit out. No allocation; buffers are caller-provided spans.
//
// Scope (decisions 0019, 0022, 0042): MSS and window scale (RFC 7323 section 2) options;
// timestamps with PAWS and RTT measurement (RFC 7323 3 to 5) when built with
// VTR_TCP_TIMESTAMPS (the default; 0 removes their fields and code); SACK (RFC 2018)
// with RFC 6675's loss rules when built with VTR_TCP_SACK; ECN (RFC 3168) when built
// with VTR_TCP_ECN; RACK-TLP (RFC 8985) on SACK connections when built with
// VTR_TCP_RACK; RFC 6298 retransmission timer with Karn's rule; Reno congestion control
// (RFC 5681) with NewReno recovery (RFC 6582), or CUBIC (RFC 9438) when built with
// VTR_TCP_CUBIC (`connection::cc_type`); pacing when built with VTR_TCP_PACING;
// Nagle (RFC 1122 4.2.3.4) and sender/receiver SWS avoidance; delayed ACKs (RFC 1122
// 4.2.3.2, RFC 5681 4.2); zero-window probing; RFC 5961 challenge ACKs with a shared
// rate limiter; urgent data delivered inline with the urgent mark reported (RFC 9293
// 3.8.5, RFC 6093); keep-alive (RFC 1122 4.2.3.6, off by default); out-of-order
// reassembly into the receive ring with a bounded range set.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/tcp/challenge_limiter.hpp> // IWYU pragma: export
#include <vtr/time/time.hpp>

// TCP timestamps (RFC 7323), a per-build choice (decision 0042): 1, the default, or 0 for
// a build without their option code and connection fields. The same in every translation
// unit of an image; the inline namespace below makes a mismatch with the compiled
// library a link error rather than two layouts of one type.
#ifndef VTR_TCP_TIMESTAMPS
#define VTR_TCP_TIMESTAMPS 1
#endif
// Selective acknowledgment (RFC 2018), likewise per build: 1, the default, or 0.
#ifndef VTR_TCP_SACK
#define VTR_TCP_SACK 1
#endif
// Explicit congestion notification (RFC 3168), likewise per build: 1, the default, or 0.
#ifndef VTR_TCP_ECN
#define VTR_TCP_ECN 1
#endif
// RACK-TLP loss detection (RFC 8985), likewise per build; it needs SACK, so it follows
// VTR_TCP_SACK unless set.
#ifndef VTR_TCP_RACK
#define VTR_TCP_RACK VTR_TCP_SACK
#endif
// The congestion controller, per build: 0, the default, for Reno with NewReno recovery;
// 1 for CUBIC (RFC 9438).
#ifndef VTR_TCP_CUBIC
#define VTR_TCP_CUBIC 0
#endif
// Pacing of new data (config::pacing), per build: 0, the default, for none of its fields
// or code; 1 to have it (on by default in such a build).
#ifndef VTR_TCP_PACING
#define VTR_TCP_PACING 0
#endif
#if (VTR_TCP_TIMESTAMPS != 0 && VTR_TCP_TIMESTAMPS != 1) ||                                        \
    (VTR_TCP_SACK != 0 && VTR_TCP_SACK != 1) || (VTR_TCP_ECN != 0 && VTR_TCP_ECN != 1) ||          \
    (VTR_TCP_RACK != 0 && VTR_TCP_RACK != 1) || (VTR_TCP_CUBIC != 0 && VTR_TCP_CUBIC != 1) ||      \
    (VTR_TCP_PACING != 0 && VTR_TCP_PACING != 1)
#error                                                                                             \
    "VTR_TCP_TIMESTAMPS, VTR_TCP_SACK, VTR_TCP_ECN, VTR_TCP_RACK, VTR_TCP_CUBIC and VTR_TCP_PACING are each 0 or 1"
#endif
#if VTR_TCP_RACK && !VTR_TCP_SACK
#error "VTR_TCP_RACK needs VTR_TCP_SACK"
#endif
// The inline namespace names the build: ts1_sack1_ecn1_rack1_cubic0_pace0 and so on.
#define VTR_TCP_ABI_NAME_(t, s, e, r, c, p) ts##t##_sack##s##_ecn##e##_rack##r##_cubic##c##_pace##p
#define VTR_TCP_ABI_NAME(t, s, e, r, c, p) VTR_TCP_ABI_NAME_(t, s, e, r, c, p)
#define VTR_TCP_ABI                                                                                \
  VTR_TCP_ABI_NAME(VTR_TCP_TIMESTAMPS, VTR_TCP_SACK, VTR_TCP_ECN, VTR_TCP_RACK, VTR_TCP_CUBIC,     \
                   VTR_TCP_PACING)

#include <vtr/tcp/detail/send_buffer.hpp> // IWYU pragma: export (byte_ring, send_buffer)

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

inline constexpr bool has_timestamps = VTR_TCP_TIMESTAMPS != 0;
inline constexpr bool has_sack = VTR_TCP_SACK != 0;
inline constexpr bool has_ecn = VTR_TCP_ECN != 0;
inline constexpr bool has_rack = VTR_TCP_RACK != 0;
inline constexpr bool has_cubic = VTR_TCP_CUBIC != 0;
inline constexpr bool has_pacing = VTR_TCP_PACING != 0;

// 32-bit sequence number with wrapping comparison (RFC 1982 style).
struct seq {
  std::uint32_t v = 0;
  friend constexpr seq operator+(seq a, std::uint32_t n) noexcept { return {a.v + n}; }
  friend constexpr seq operator-(seq a, std::uint32_t n) noexcept { return {a.v - n}; }
  friend constexpr std::int32_t operator-(seq a, seq b) noexcept {
    return static_cast<std::int32_t>(a.v - b.v);
  }
  friend constexpr bool operator==(seq a, seq b) noexcept = default;
  friend constexpr bool operator<(seq a, seq b) noexcept { return (a - b) < 0; }
  friend constexpr bool operator<=(seq a, seq b) noexcept { return (a - b) <= 0; }
  friend constexpr bool operator>(seq a, seq b) noexcept { return (a - b) > 0; }
  friend constexpr bool operator>=(seq a, seq b) noexcept { return (a - b) >= 0; }
  seq& operator+=(std::uint32_t n) noexcept {
    v += n;
    return *this;
  }
};
// a <= x < b, modulo 2^32.
constexpr bool in_range(seq x, seq a, seq b) noexcept { return a <= x && x < b; }

namespace flag {
inline constexpr std::uint8_t fin = 0x01, syn = 0x02, rst = 0x04, psh = 0x08, ack = 0x10,
                              urg = 0x20, ece = 0x40, cwr = 0x80; // ECE and CWR: RFC 3168
}
// The ECN field of the IP header (RFC 3168 5).
namespace ecn {
inline constexpr std::uint8_t not_ect = 0, ect1 = 1, ect0 = 2, ce = 3;
}

inline constexpr std::size_t header_size = 20;
inline constexpr std::uint8_t max_window_shift = 14; // RFC 7323 2.3

struct segment {
  std::uint16_t source_port = 0, destination_port = 0;
  seq sequence{}, acknowledgment{};
  std::uint8_t flags = 0;
  std::uint16_t window = 0;
  std::uint16_t urgent = 0; // urgent pointer (offset from sequence), meaningful with URG
  std::uint16_t mss = 0;    // MSS option, 0 when absent
  std::int8_t wscale = -1;  // window scale option (shift), -1 when absent
#if VTR_TCP_TIMESTAMPS
  bool has_ts = false; // a timestamps option (RFC 7323 3.2)
  std::uint32_t tsval = 0, tsecr = 0;
#endif
#if VTR_TCP_ECN
  // The IP header's ECN field (`ecn::`), not part of the TCP header: the stack fills it
  // in for a received segment and puts it in the IP header of one to send.
  std::uint8_t ecn = 0;
#endif
#if VTR_TCP_SACK
  bool sack_permitted = false; // the SACK-permitted option (RFC 2018 2), on a SYN
  std::uint8_t sack_count = 0; // SACK blocks (RFC 2018 3), at most max_sack_blocks
  struct sack_block {
    seq begin, end; // [begin, end) received
  } sack[4]{};
#endif
  std::span<const std::byte> payload{};
  [[nodiscard]] bool has(std::uint8_t f) const noexcept { return flags & f; }
  // Whether it asks for a new connection. ECE and CWR say that the sender knows about ECN.
  [[nodiscard]] bool opens() const noexcept {
    return (flags & ~(flag::ece | flag::cwr)) == flag::syn;
  }
  // Sequence space consumed: payload plus SYN and FIN.
  [[nodiscard]] std::uint32_t length() const noexcept {
    return static_cast<std::uint32_t>(payload.size()) + (has(flag::syn) ? 1 : 0) +
           (has(flag::fin) ? 1 : 0);
  }
};

// Parses the IP payload `d` (checksum verified against the pseudo-header if requested).
std::optional<segment> parse(std::span<const std::byte> d, io::ipv4_address src,
                             io::ipv4_address dst, bool verify_checksum) noexcept;
// Bytes of a timestamps option with its two NOPs of padding.
inline constexpr std::size_t timestamps_option_size = 12;
// The most SACK blocks a segment carries: four fill the 40 option bytes alone, three with
// timestamps (RFC 2018 3).
inline constexpr unsigned max_sack_blocks = 4;
// Header bytes for a segment with its options: 20, plus 4 with MSS, plus 4 with a window
// scale option (NOP-padded), plus 12 with timestamps (NOP-padded), plus 4 with
// SACK-permitted (NOP-padded), plus 4 + 8 a block with SACK blocks (NOP-padded).
constexpr std::size_t header_length(const segment& s) noexcept {
  std::size_t n = 20 + (s.mss ? 4 : 0) + (s.wscale >= 0 ? 4 : 0);
#if VTR_TCP_TIMESTAMPS
  n += s.has_ts ? timestamps_option_size : 0;
#endif
#if VTR_TCP_SACK
  n += s.sack_permitted ? 4 : 0;
  n += s.sack_count ? 4 + 8 * std::size_t{s.sack_count} : 0;
#endif
  return n;
}
// Writes header (and options) at the start of `out`, whose payload follows, then the
// checksum over the whole of `out`; with `offload`, only the pseudo-header sum, for a
// device that completes the checksum.
void write(std::span<std::byte> out, const segment& s, io::ipv4_address src, io::ipv4_address dst,
           bool offload = false) noexcept;

// The numbers that a connection starts from, which nobody else may guess: who knows the first
// sequence number can write into the connection from anywhere.
struct first_numbers {
  seq iss;
  std::uint32_t ts_offset = 0; // added to the timestamp clock (RFC 7323 7.1)
};
// A keyed hash of the two endpoints, and for the sequence number a clock of 4 microseconds, so
// that a later connection between the same two does not meet the old one's segments (RFC 6528 3).
// `secret` comes from the machine's entropy, once, and stays the same while it runs.
inline first_numbers make_first_numbers(const random::key& secret, io::ipv4_endpoint me,
                                        io::ipv4_endpoint peer, time::instant now) noexcept;
inline first_numbers make_first_numbers(const random::key& secret, const io::ipv6_endpoint& me,
                                        const io::ipv6_endpoint& peer, time::instant now) noexcept;

// Congestion control interface: Reno is the default; replacements are selected at
// compile time (no runtime dispatch).
template <class C>
concept congestion_controller =
    requires(C& c, std::uint32_t n, std::uint32_t mss, time::instant now, time::duration rtt) {
      c.init(mss, n); // initial window of n segments
      // `n` new bytes acknowledged, not in recovery, while the sender was cwnd-limited; growth
      // stops at `cap` bytes (the largest window the peer has offered: more is never usable).
      // `now` and the smoothed RTT (zero before a sample) are for time-based growth.
      c.on_ack(n, mss, n, now, rtt);
      c.on_triple_dup_ack(n, mss);      // n = flight size; enters fast recovery
      c.on_dup_ack_in_recovery(mss, n); // inflate, up to `cap` bytes
      c.on_partial_ack(n, mss);         // n new bytes acknowledged below `recover`, in recovery
      c.on_recovery_exit();             // new ACK ended recovery
      c.on_timeout(n, mss);             // n = flight size
      c.on_congestion_echo(n, mss);     // n = flight size; an ECN echo, once a window
      c.on_idle(n);                     // restart window n bytes after an idle period
      { c.window() } -> std::same_as<std::uint32_t>;
    };

class reno {
public:
  void init(std::uint32_t mss, std::uint32_t segments) noexcept {
    cwnd_ = segments * mss;
    ssthresh_ = 0xffffffffu;
  }
  void on_ack(std::uint32_t n, std::uint32_t mss, std::uint32_t cap, time::instant = {},
              time::duration = {}) noexcept {
    // Slow start (RFC 5681 3.1, appropriate byte counting L=1), else congestion avoidance.
    grow(cwnd_ < ssthresh_ ? std::min(n, mss) : std::max<std::uint32_t>(1, mss * mss / cwnd_), cap);
  }
  void on_triple_dup_ack(std::uint32_t flight, std::uint32_t mss) noexcept {
    ssthresh_ = std::max(flight / 2, 2 * mss);
    cwnd_ = ssthresh_ + 3 * mss;
  }
  void on_dup_ack_in_recovery(std::uint32_t mss, std::uint32_t cap) noexcept { grow(mss, cap); }
  // RFC 6582 3.2 step 5: deflate by the data acknowledged, then add back one SMSS if at
  // least one SMSS was acknowledged; never below one SMSS.
  void on_partial_ack(std::uint32_t n, std::uint32_t mss) noexcept {
    cwnd_ = cwnd_ > n ? cwnd_ - n : 0;
    if (n >= mss)
      cwnd_ += mss;
    cwnd_ = std::max(cwnd_, mss);
  }
  void on_recovery_exit() noexcept { cwnd_ = ssthresh_; }
  // An ECN echo (RFC 3168 6.1.2): halved as for a loss, with nothing to retransmit.
  void on_congestion_echo(std::uint32_t flight, std::uint32_t mss) noexcept {
    ssthresh_ = std::max(flight / 2, 2 * mss);
    cwnd_ = ssthresh_;
  }
  void on_timeout(std::uint32_t flight, std::uint32_t mss) noexcept {
    ssthresh_ = std::max(flight / 2, 2 * mss);
    cwnd_ = mss;
  }
  // The MSS fell (path MTU): the windows keep their number of segments, so a smaller MSS
  // does not put more packets in flight (RFC 5681 3.1, RFC 4821 7.7).
  void on_mss_decrease(std::uint32_t from, std::uint32_t to) noexcept {
    auto scale = [&](std::uint32_t w) {
      return static_cast<std::uint32_t>(std::uint64_t{w} * to / from);
    };
    cwnd_ = std::max(scale(cwnd_), to);
    if (ssthresh_ != 0xffffffffu)
      ssthresh_ = std::max(scale(ssthresh_), 2 * to);
  }
  void on_idle(std::uint32_t restart_window) noexcept {
    cwnd_ = std::min(cwnd_, restart_window); // RFC 5681 4.1
  }
  [[nodiscard]] std::uint32_t window() const noexcept { return cwnd_; }
  [[nodiscard]] std::uint32_t ssthresh() const noexcept { return ssthresh_; }

private:
  // Adds `inc`, stopping at `cap`; never shrinks a window already above it.
  void grow(std::uint32_t inc, std::uint32_t cap) noexcept {
    if (cwnd_ < cap)
      cwnd_ = cap - cwnd_ < inc ? cap : cwnd_ + inc;
  }
  std::uint32_t cwnd_ = 0;
  std::uint32_t ssthresh_ = 0xffffffffu;
};
static_assert(congestion_controller<reno>);

namespace detail {
// floor(cbrt(x)), bit by bit: integer only (the constrained targets have no FPU).
constexpr std::uint64_t icbrt(std::uint64_t x) noexcept {
  std::uint64_t r = 0;
  for (int s = 63; s >= 0; s -= 3) {
    r <<= 1;
    const std::uint64_t b = 3 * r * (r + 1) + 1;
    if ((x >> s) >= b) {
      x -= b << s;
      ++r;
    }
  }
  return r;
}
} // namespace detail

// CUBIC (RFC 9438): beta 0.7, C 0.4, with fast convergence and the Reno-friendly region.
// Slow start, NewReno recovery and the MSS and idle rules are Reno's. Integer arithmetic
// in milliseconds: W_cubic is within 0.01% of a long double reference over 100 s.
class cubic {
public:
  void init(std::uint32_t mss, std::uint32_t segments) noexcept {
    cwnd_ = segments * mss;
    ssthresh_ = 0xffffffffu;
    w_max_ = 0;
    epoch_ = no_epoch;
  }
  void on_ack(std::uint32_t n, std::uint32_t mss, std::uint32_t cap, time::instant now,
              time::duration rtt) noexcept {
    if (cwnd_ < ssthresh_) {
      grow(std::min(n, mss), cap); // slow start, as Reno
      return;
    }
    if (epoch_ == no_epoch) { // 4.2: the first ACK of congestion avoidance after a cut
      epoch_ = now;
      w_est_ = cwnd_;
      est_acc_ = ca_acc_ = 0;
      // K = cbrt((W_max - cwnd) / C) seconds, in ms: (W_max - cwnd) / mss * 2.5e9.
      k_ms_ = w_max_ > cwnd_ ? static_cast<std::int64_t>(detail::icbrt(
                                   std::uint64_t{w_max_ - cwnd_} * 2'500'000'000u / mss))
                             : 0;
      origin_ = std::max(w_max_, cwnd_);
    }
    // 4.3: the Reno-friendly estimate, alpha = 3 (1 - beta) / (1 + beta) = 9/17 segments
    // an RTT below W_max, one above it.
    const std::uint64_t den = std::uint64_t{17} * cwnd_;
    est_acc_ += std::uint64_t{n} * mss * (w_est_ < w_max_ ? 9u : 17u);
    w_est_ += est_acc_ / den; // 64 bits: a byte count it never reaches
    est_acc_ %= den;
    // W_cubic(t) = C (t - K)^3 + W_max, with C 0.4 segments/s^3 = 4e-10 segments/ms^3
    // (t - K clamped to 100 s, so that the micro-segment count fits 64 bits).
    auto w_cubic = [&](time::duration t) {
      const std::int64_t d = std::clamp<std::int64_t>(t.count_ms() - k_ms_, -100'000, 100'000);
      return static_cast<std::int64_t>(origin_) + d * d * d * 4 / 10'000 * mss / 1'000'000;
    };
    // 4.3: the Reno-friendly region is where W_cubic(t) is below W_est: Reno would be
    // faster.
    if (static_cast<std::uint64_t>(std::max<std::int64_t>(w_cubic(now - epoch_), 0)) < w_est_) {
      if (cwnd_ < w_est_)
        grow(static_cast<std::uint32_t>(std::min<std::uint64_t>(w_est_ - cwnd_, cap)), cap);
      return;
    }
    // 4.2: the target is W_cubic(t + RTT), within [cwnd, 1.5 cwnd].
    const std::int64_t w = w_cubic(now - epoch_ + rtt);
    const std::int64_t target = std::clamp<std::int64_t>(w, cwnd_, cwnd_ + cwnd_ / 2);
    // (target - cwnd) / cwnd an SMSS acknowledged, in bytes, the remainder carried.
    ca_acc_ += static_cast<std::uint64_t>(target - cwnd_) * n;
    const std::uint64_t inc = ca_acc_ / cwnd_;
    ca_acc_ %= cwnd_;
    grow(static_cast<std::uint32_t>(std::min<std::uint64_t>(inc, 0xffffffffu)), cap);
  }
  void on_triple_dup_ack(std::uint32_t flight, std::uint32_t mss) noexcept {
    cut(flight, mss);
    cwnd_ = ssthresh_ + 3 * mss;
  }
  void on_dup_ack_in_recovery(std::uint32_t mss, std::uint32_t cap) noexcept { grow(mss, cap); }
  void on_partial_ack(std::uint32_t n, std::uint32_t mss) noexcept { // as Reno
    cwnd_ = cwnd_ > n ? cwnd_ - n : 0;
    if (n >= mss)
      cwnd_ += mss;
    cwnd_ = std::max(cwnd_, mss);
  }
  void on_recovery_exit() noexcept { cwnd_ = ssthresh_; }
  void on_congestion_echo(std::uint32_t flight, std::uint32_t mss) noexcept { // 4.6
    cut(flight, mss);
    cwnd_ = ssthresh_;
  }
  void on_timeout(std::uint32_t flight, std::uint32_t mss) noexcept { // 4.8
    cut(flight, mss);
    cwnd_ = mss;
  }
  void on_mss_decrease(std::uint32_t from, std::uint32_t to) noexcept {
    auto scale = [&](std::uint32_t w) {
      return static_cast<std::uint32_t>(std::uint64_t{w} * to / from);
    };
    cwnd_ = std::max(scale(cwnd_), to);
    if (ssthresh_ != 0xffffffffu)
      ssthresh_ = std::max(scale(ssthresh_), 2 * to);
    w_max_ = scale(w_max_);
    epoch_ = no_epoch;
  }
  void on_idle(std::uint32_t restart_window) noexcept {
    cwnd_ = std::min(cwnd_, restart_window); // RFC 5681 4.1
    epoch_ = no_epoch;                       // 5.8: idle time is no growth time
  }
  [[nodiscard]] std::uint32_t window() const noexcept { return cwnd_; }
  [[nodiscard]] std::uint32_t ssthresh() const noexcept { return ssthresh_; }
  [[nodiscard]] std::uint32_t w_max() const noexcept { return w_max_; }

private:
  static constexpr time::instant no_epoch = time::instant::min();
  // 4.6, 4.7: W_max is the window at the cut, or (fast convergence) (1 + beta) / 2 of it
  // when below the last W_max; ssthresh is beta times the flight.
  void cut(std::uint32_t flight, std::uint32_t mss) noexcept {
    w_max_ = cwnd_ < w_max_ ? static_cast<std::uint32_t>(std::uint64_t{cwnd_} * 17 / 20) : cwnd_;
    ssthresh_ = std::max(static_cast<std::uint32_t>(std::uint64_t{flight} * 7 / 10), 2 * mss);
    epoch_ = no_epoch;
  }
  void grow(std::uint32_t inc, std::uint32_t cap) noexcept {
    if (cwnd_ < cap)
      cwnd_ = cap - cwnd_ < inc ? cap : cwnd_ + inc;
  }
  std::uint32_t cwnd_ = 0;
  std::uint32_t ssthresh_ = 0xffffffffu;
  std::uint32_t w_max_ = 0, origin_ = 0;
  std::int64_t k_ms_ = 0;
  std::uint64_t w_est_ = 0, est_acc_ = 0, ca_acc_ = 0;
  time::instant epoch_ = no_epoch;
};
static_assert(congestion_controller<cubic>);

struct config {
  std::uint16_t mss = 1460; // what we advertise and the most we send
  // The smallest peer MSS we honor: a smaller option is raised to this, so a peer cannot
  // make us send a response one byte per segment and hold a connection slot for minutes
  // (the low-MSS resource exhaustion of CVE-2019-11479; Linux's tcp_min_snd_mss is 48).
  std::uint16_t min_mss = 64;
  // Initial congestion window in segments: 10 per RFC 6928 (as Linux), above RFC 5681's
  // bound of 2 to 4 (decision 0022); set 4 or fewer for RFC 5681 alone. After a lost SYN
  // or SYN-ACK it is one segment (RFC 5681 3.1).
  std::uint32_t initial_window = 10;
  time::duration rto_initial = time::seconds(1);
  time::duration rto_min = time::milliseconds(200);
  time::duration rto_max = time::seconds(60);
  unsigned max_retransmissions = 12;
  // 7 retransmissions with a 1 s initial RTO keep trying a SYN for about 183 s: RFC 9293
  // MUST-23 asks for at least 3 minutes (Linux's 6 give up after about 127 s).
  unsigned max_syn_retransmissions = 7;
  time::duration time_wait = time::seconds(60); // 2 MSL
  // How long an orphaned connection (the application has closed it: orphan()) may wait in
  // FIN-WAIT-2 for the peer's FIN before it is dropped silently. RFC 9293 sets no limit,
  // but without one a peer that never closes holds the slot forever (Linux's
  // tcp_fin_timeout, also 60 s by default, RFC 9293 3.10.7 note).
  time::duration orphan_fin_timeout = time::seconds(60);
  time::duration persist_min = time::milliseconds(500);
  // Nagle's algorithm is on unless `nodelay` (RFC 1122 4.2.3.4: MUST be possible to turn
  // off per connection).
  bool nodelay = false;
  // Delayed ACKs (RFC 1122 4.2.3.2) unless `quickack`: at most `delayed_ack` late, and an
  // ACK for at least every second full-sized segment.
  bool quickack = false;
  // 40 ms (Linux's minimum), well under `rto_min`: a 200 ms delay would let a peer with a
  // 200 ms RTO floor time out on a lone tail segment before our ACK leaves.
  time::duration delayed_ack = time::milliseconds(40);
  // Window scaling is offered on SYNs and used if the peer offers it too (RFC 7323).
  bool window_scaling = true;
#if VTR_TCP_TIMESTAMPS
  bool timestamps = true; // offer and accept the timestamps option (RFC 7323)
  // A window above 64 KiB only with timestamps (PAWS): set for peers off the local link,
  // where a scaled window lets the sequence space wrap within a segment's lifetime. The
  // shift is still negotiated; without timestamps the window stays at 65535 bytes.
  bool scaled_window_needs_timestamps = false;
#endif
#if VTR_TCP_SACK
  bool sack = true; // offer and accept selective acknowledgment (RFC 2018)
#endif
#if VTR_TCP_RACK
  // RACK-TLP (RFC 8985) on SACK connections: time-based loss detection and tail loss
  // probes, beside RFC 6675's IsLost.
  bool rack = true;
#endif
#if VTR_TCP_ECN
  // ECN (RFC 3168): `accept` uses it when a peer's SYN asks (Linux's default), `request`
  // also asks on our SYN, `off` neither.
  enum class ecn_use : std::uint8_t { off, accept, request };
  ecn_use ecn = ecn_use::accept;
#endif
  // Keep-alive (RFC 9293 3.8.4): off by default; when on, probes after `keepalive_idle`
  // without receiving anything, every `keepalive_interval`, and aborts (timed_out, with a
  // reset) after `keepalive_probes` probes sent and unanswered. Only while nothing is
  // unacknowledged or waits to be sent, whose own timers decide otherwise, and in the
  // half-closed states too (CLOSE-WAIT, FIN-WAIT-2; an orphan's FIN-WAIT-2 has
  // `orphan_fin_timeout` instead).
  bool keepalive = false;
  time::duration keepalive_idle = time::seconds(7200);
  time::duration keepalive_interval = time::seconds(75);
  unsigned keepalive_probes = 9;
  // Path MTU black holes (RFC 4821 2, RFC 2923 2.1): after this many retransmission
  // timeouts in a row with full-sized segments outstanding, the connection sends 536-byte
  // segments (the IPv4 576-byte minimum MTU) and reports it (take_mss_reduction()).
  unsigned black_hole_timeouts = 2;
#if VTR_TCP_PACING
  // Pacing, in a build with VTR_TCP_PACING (decision 0042): new data goes at
  // `pacing_ss_percent` of cwnd / SRTT in slow start and `pacing_ca_percent` after
  // (Linux's 200 and 120), not as a burst; on unless turned off per connection. Fast and
  // RACK retransmissions, ACKs and window probes are not paced, nor anything before an
  // RTT sample; go-back-N after a timeout is.
  bool pacing = true;
  unsigned pacing_ss_percent = 200, pacing_ca_percent = 120;
#endif
};

enum class state : std::uint8_t {
  closed,
  syn_sent,
  syn_received,
  established,
  fin_wait_1,
  fin_wait_2,
  close_wait,
  closing,
  last_ack,
  time_wait,
};
const char* to_string(state s) noexcept;

// A segment the connection wants transmitted. Payload bytes are taken from the send ring
// with copy_payload().
struct outgoing {
  segment seg;                    // ports are zero; the caller fills them
  std::size_t payload_offset = 0; // send ring offset of the first payload byte
  std::size_t payload_length = 0;
  // With a burst (next_output's `burst`): the payload is several segments' worth, to be
  // cut by the device (segmentation offload) into segments of `segment_size` bytes each,
  // the last possibly shorter, every one with this header's options. 0: one segment.
  std::uint32_t segment_size = 0;
};

struct connection_stats {
  std::uint64_t segments_in = 0, segments_out = 0, retransmissions = 0, timeouts = 0,
                fast_retransmits = 0, dup_acks = 0, out_of_order = 0, bad_segments = 0,
                challenge_acks = 0, challenge_acks_suppressed = 0, window_probes = 0,
                delayed_acks = 0, nagle_holds = 0, keepalive_probes = 0, urgent_marks = 0,
                direct_bytes = 0,   // received bytes that went to an offered sink, not the ring
      not_sent = 0;                 // segments the host failed to transmit, taken back
                                    // (not_sent())
  std::uint64_t ranges_dropped = 0; // out-of-order data forgotten: the range set was full
  std::uint64_t mss_decreases = 0;  // the path MTU lowered the MSS (ICMP or black hole)
  std::uint64_t black_holes = 0;    // of those, by black-hole detection
  // The counters of per-build features exist only in builds that have them (decision
  // 0042).
#if VTR_TCP_PACING
  std::uint64_t pacing_holds = 0; // new data held for the pacing timer (config::pacing)
#endif
#if VTR_TCP_TIMESTAMPS
  std::uint64_t paws_rejected = 0; // segments older than TS.Recent (RFC 7323 5.3)
  std::uint64_t ts_missing = 0;    // segments without timestamps once negotiated, dropped
#endif
#if VTR_TCP_SACK
  std::uint64_t sack_retransmissions = 0; // holes past the first retransmitted from SACK
  std::uint64_t sack_cleared = 0;         // scoreboards cleared by a timeout (RFC 2018 8)
#endif
#if VTR_TCP_ECN
  std::uint64_t ecn_ce_received = 0; // segments that arrived marked CE (RFC 3168)
  std::uint64_t ecn_reductions = 0;  // congestion windows cut for an ECE
#endif
#if VTR_TCP_RACK
  std::uint64_t rack_recoveries = 0;           // recoveries RACK started (not 3 duplicate ACKs)
  std::uint64_t rack_lost_retransmissions = 0; // holes resent again: RACK found the
                                               // retransmission lost
  std::uint64_t tlp_probes = 0;                // tail loss probes sent (RFC 8985 7)
  std::uint64_t tlp_recoveries = 0;            // losses a probe repaired (RFC 8985 7.4)
#endif
  time::duration srtt{}, rto{};
};

class connection {
public:
  // Chosen per build (VTR_TCP_CUBIC, decision 0042): Reno by default, or CUBIC.
  // `congestion_controller` names what the connection calls.
  using cc_type = std::conditional_t<VTR_TCP_CUBIC != 0, cubic, reno>;
  static_assert(congestion_controller<cc_type>);

  connection() noexcept = default;
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;

  // Buffers must outlive the connection; `rx` bounds the advertised window. `limiter`, if
  // given, is shared by the stack's connections and must outlive them. Everything of a
  // previous connection is forgotten, including the tokens of memory it was lent (released
  // or not): the lender reclaims those itself before reusing the connection.
  void reset(std::span<std::byte> rx, std::span<std::byte> tx, const config& cfg,
             challenge_limiter* limiter = nullptr) noexcept;

  // `ts_offset` is added to the timestamp clock (RFC 7323 7.1: a per-connection value
  // from a keyed hash, so timestamps reveal neither uptime nor other connections'). It has
  // no default, as `iss` has none: both are secrets of the caller's. Unused in a build
  // without timestamps.
  void open_active(seq iss, time::instant now, std::uint32_t ts_offset) noexcept;
  // From a listener: `syn` is the peer's SYN.
  void open_passive(const segment& syn, seq iss, time::instant now,
                    std::uint32_t ts_offset) noexcept;
  // The same with make_first_numbers, for an io::ipv4_endpoint or io::ipv6_endpoint.
  template <class Endpoint>
  void open_active(const random::key& secret, const Endpoint& me, const Endpoint& peer,
                   time::instant now) noexcept {
    const first_numbers n = make_first_numbers(secret, me, peer, now);
    open_active(n.iss, now, n.ts_offset);
  }
  template <class Endpoint>
  void open_passive(const segment& syn, const random::key& secret, const Endpoint& me,
                    const Endpoint& peer, time::instant now) noexcept {
    const first_numbers n = make_first_numbers(secret, me, peer, now);
    open_passive(syn, n.iss, now, n.ts_offset);
  }
  // From a listener's SYN cookie (RFC 4987 3.6): `ack` completes a handshake whose
  // SYN-ACK `cookie_syn_ack` sent, its acknowledgment one past the cookie the host checked;
  // `syn` is what the cookie and the echoed timestamp kept of the client's SYN
  // (`cookie_syn`). The connection is as if it had sent that SYN-ACK, and takes the ACK
  // (with any data on it) as in SYN-RECEIVED. Its handshake gives no RTT sample: the
  // echoed TSval carried options, not the time.
  void open_from_cookie(const segment& syn, const segment& ack, time::instant now,
                        std::uint32_t ts_offset) noexcept;
  // Timestamps negotiated (both SYNs carried the option).
  [[nodiscard]] bool timestamps_on() const noexcept {
#if VTR_TCP_TIMESTAMPS
    return ts_on_;
#else
    return false;
#endif
  }
  // ECN negotiated (RFC 3168 6.1.1: an ECN-setup SYN answered by an ECN-setup SYN-ACK).
  [[nodiscard]] bool ecn_on() const noexcept {
#if VTR_TCP_ECN
    return ecn_on_;
#else
    return false;
#endif
  }
  // Selective acknowledgment negotiated (both SYNs carried SACK-permitted).
  [[nodiscard]] bool sack_on() const noexcept {
#if VTR_TCP_SACK
    return sack_on_;
#else
    return false;
#endif
  }

  // Processes one inbound segment for this connection.
  void on_segment(const segment& s, time::instant now) noexcept;
  // An ICMP error quoting one of our segments with sequence number `quoted`. Ignored unless
  // SND.UNA <= quoted < SND.NXT (RFC 5927 4.1). `hard` errors (protocol or port
  // unreachable) abort a connection in SYN-SENT; otherwise the error is soft (RFC 5461):
  // remembered and reported only if the connection later times out (RFC 1122 4.2.3.9).
  // Returns true if the error was accepted.
  bool on_icmp_error(io::error e, bool hard, seq quoted) noexcept;
  // The path MTU to the peer (RFC 1191): the effective send MSS becomes the smaller of the
  // negotiated MSS and `mtu - 40`, never below 536 (an interface under 576 is
  // set_link_mtu's, which has no floor). A decrease with data in flight sends
  // it again from SND.UNA at once (the oversized segments were dropped on the way; not a
  // congestion signal). A larger value lets the MSS grow back, up to the negotiated one.
  void set_path_mtu(std::uint16_t mtu) noexcept;
  // The MTU of this host's own interface (RFC 9293 3.7.1's MMS_S, e.g. from DHCP option
  // 26): the effective send MSS stays within `mtu - 40` with no 536 floor, since a local
  // link is not a forged ICMP message and a segment above it cannot be sent at all (RFC 791
  // allows links down to 68). A decrease with data in flight resends as set_path_mtu
  // does; a larger value lets the MSS grow back, up to the negotiated one. The MSS this
  // host advertised in its SYN cannot change (RFC 9293 3.7.1 sends it only there).
  void set_link_mtu(std::uint16_t mtu) noexcept;
  // Whether `quoted` (from an ICMP error's quote) is sent and not yet acknowledged: the
  // RFC 5927 4.1 check that an error is about this connection.
  [[nodiscard]] bool in_flight(seq quoted) const noexcept {
    return state_ != state::closed && state_ != state::time_wait && snd_una_ <= quoted &&
           quoted < snd_max_;
  }
  // True once after the connection lowered its MSS on suspecting a black hole.
  bool take_mss_reduction() noexcept { return std::exchange(mss_reduced_, false); }
  // Handles expired timers.
  void on_timer(time::instant now) noexcept;
  [[nodiscard]] time::instant next_deadline() const noexcept;

  // Produces the next segment to send now, or nullopt. Call repeatedly until nullopt.
  // `burst`, when the caller's device segments TCP (TSO): the most payload bytes one
  // output may carry; data (new, or resent after a timeout) then goes as up to that many
  // bytes, a whole number of full-sized segments (outgoing::segment_size each) unless it
  // is the last of what was written. The windows, Nagle and pacing count it as the
  // segments it becomes. Segments with URG or CWR, and fast or RACK retransmissions, go
  // one at a time. 0: one segment per output.
  std::optional<outgoing> next_output(time::instant now, std::uint32_t burst = 0) noexcept;
  void copy_payload(const outgoing& o, std::span<std::byte> out) const noexcept;
  // The segment `o`, the last one next_output returned, never left the host (the device
  // refused it): the connection takes it back, so the next next_output produces it again
  // instead of leaving it to the retransmission timer. A refusal is local, not a loss:
  // congestion state is unchanged.
  void not_sent(const outgoing& o) noexcept;

  // Application side.
  std::size_t read(std::span<std::byte> out) noexcept;
  // A waiting reader's buffer: in-order data that arrives while the receive ring is empty
  // is copied straight into it instead of through the ring (one copy instead of two).
  // `take_sunk` returns how many bytes went there and withdraws the buffer; the buffer
  // must stay valid until then. `reset` withdraws it too.
  void offer_sink(std::span<std::byte> out) noexcept {
    sink_ = out;
    sunk_ = 0;
  }
  std::size_t take_sunk() noexcept {
    const std::size_t n = sunk_;
    sink_ = {};
    sunk_ = 0;
    return n;
  }
  [[nodiscard]] std::size_t sunk() const noexcept { return sunk_; }
  std::size_t write(std::span<const std::byte> in) noexcept;
  // Lends `in` to the connection, which sends from it without copying it to the send ring.
  // False (nothing taken) when it cannot write or the send buffer has no free range. The
  // bytes must stay valid until `take_released` returns `token` (on acknowledgment, or at
  // once on abort or reset).
  bool write_external(std::span<const std::byte> in, std::uint16_t token) noexcept;
  [[nodiscard]] bool external_room() const noexcept { return can_write() && tx_.external_room(); }
  // Room for the next lent write: a free range, and what waits unsent is less than a
  // segment and part of the newest range (Nagle's tail; not a range of which a window probe
  // took a byte). The peer's window and ACKs pace lent writes, so a reader that stops
  // reading leaves at most one unsent range queued beside what its window took, however
  // many ranges are free and however small each write (decision 0117 item 5, amendment A1).
  [[nodiscard]] bool lend_room() const noexcept {
    const std::size_t queued = tx_.size(), out = flight();
    return external_room() &&
           (queued <= out || queued - out < std::min<std::size_t>(tx_.back_size(), mss_));
  }
  // Whether an owned write of `bytes` is copied into the send ring instead of lent: one of
  // at most a segment that the ring can hold. Its buffer goes back as the write completes,
  // so a stream of small flushes (an event stream's) cannot pin a pool's buffers in flight
  // while the ACKs come back (decision 0117 amendment A1).
  [[nodiscard]] bool copies_owned(std::size_t bytes) const noexcept {
    return bytes <= mss_ && bytes <= tx_.ring_capacity();
  }
  // Room for an owned write of `bytes`: ring room for all of it when it is copied
  // (copies_owned), else lend_room().
  [[nodiscard]] bool owned_room(std::size_t bytes) const noexcept {
    return copies_owned(bytes) ? writable_bytes() >= bytes : lend_room();
  }
  std::optional<std::uint16_t> take_released() noexcept { return tx_.take_released(); }
  // Marks everything written so far as urgent: segments carrying it set URG with the
  // pointer at its end (RFC 6093 semantics).
  void mark_urgent() noexcept;
  // Bytes of readable data before the urgent mark, if the peer sent urgent data we have
  // not read past (RFC 9293 MUST-31/32: the application learns of it and how much remains).
  [[nodiscard]] std::optional<std::size_t> urgent_offset() const noexcept;
  void shutdown_write() noexcept;
  // A flush (decision 0027): data Nagle's algorithm would hold goes at once, as with
  // nodelay, until everything written so far has been sent. Sender SWS avoidance still
  // applies (a small window does not get a tiny segment).
  void push() noexcept {
    push_end_ = data_end();
    push_now_ = snd_nxt_ < push_end_;
  }
  // shutdown_write() was called: no more writes.
  [[nodiscard]] bool write_shut() const noexcept { return fin_queued_; }
  // Per-connection options that may change after reset (RFC 1122: Nagle off, keep-alive).
  void set_nodelay(bool on) noexcept { cfg_.nodelay = on; }
  void set_quickack(bool on) noexcept { cfg_.quickack = on; }
  void set_keepalive(bool on, time::instant now) noexcept;
  // Closes at once, both buffers dropped. next_output then gives the one reset the peer is
  // owed (none in SYN-SENT and TIME-WAIT, or once closed; one owed already still goes), and
  // no timer is left: next_deadline() is max.
  void abort() noexcept;
  // Application CLOSE resets for unread or accepted new data (RFC 9293 3.6.1 SHLD-3);
  // otherwise FIN-WAIT-2 waits at most `orphan_fin_timeout`. Call after shutdown_write.
  void orphan(time::instant now) noexcept;

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] bool established_once() const noexcept { return established_once_; }
  [[nodiscard]] std::size_t readable_bytes() const noexcept { return rx_.size(); }
  [[nodiscard]] bool eof() const noexcept { return fin_received_; }
  [[nodiscard]] std::size_t writable_bytes() const noexcept {
    return can_write() ? tx_.ring_free() : 0;
  }
  [[nodiscard]] bool can_write() const noexcept;
  [[nodiscard]] std::optional<io::error> error() const noexcept { return error_; }
  [[nodiscard]] bool finished() const noexcept { return state_ == state::closed; }
  // Whether nothing is lost if this object is reset for another peer: it is finished, or only
  // waits for old segments to die out.
  [[nodiscard]] bool reusable() const noexcept {
    return state_ == state::closed || state_ == state::time_wait;
  }
  [[nodiscard]] std::size_t unsent_or_unacked() const noexcept { return tx_.size(); }
  // SND.UNA, the highest sequence number sent, and the one past every byte written: the
  // bytes written so far are sent once the second reaches what the third was, and
  // acknowledged once the first does (netstack's send_marks).
  [[nodiscard]] std::uint32_t acknowledged_mark() const noexcept { return snd_una_.v; }
  [[nodiscard]] std::uint32_t sent_mark() const noexcept { return snd_max_.v; }
  [[nodiscard]] std::uint32_t written_mark() const noexcept { return data_end().v; }
  [[nodiscard]] const connection_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint32_t send_window() const noexcept { return snd_wnd_; }
  [[nodiscard]] std::uint8_t send_shift() const noexcept { return snd_shift_; }
  [[nodiscard]] std::uint8_t receive_shift() const noexcept { return rcv_shift_; }
  [[nodiscard]] std::uint32_t cwnd() const noexcept { return cc_.window(); }
  [[nodiscard]] const cc_type& congestion() const noexcept { return cc_; } // for diagnostics
  [[nodiscard]] std::uint16_t peer_mss() const noexcept { return mss_; }
  // Consecutive timeouts of the current segment (0 once something new is acknowledged).
  [[nodiscard]] unsigned timeouts_in_a_row() const noexcept { return retries_; }
  // Zero-window probes sent since the peer's last ACK (2 or more: one went unanswered).
  [[nodiscard]] unsigned probes_unanswered() const noexcept { return probes_unanswered_; }

private:
  std::uint32_t receive_window() const noexcept;
  std::uint16_t window_field() const noexcept; // receive_window() >> rcv_shift_, capped
  void on_data_received(bool full_sized, bool immediate, time::instant now) noexcept;
  void note_activity(time::instant now) noexcept;
  bool acceptable(const segment& s) const noexcept;
  void after_handshake_timeout() noexcept;
  void note_urgent(const segment& s) noexcept;
  bool process_ack(const segment& s, time::instant now) noexcept; // false: drop the segment
  // process_ack's steps: an ACK of new data (`grow`: cwnd may grow), a duplicate ACK of
  // SND.UNA (`a`), and the send window from the ACK's scaled window field.
  void ack_new_data(const segment& s, bool grow, time::instant now) noexcept;
  void ack_duplicate(seq a, time::instant now) noexcept;
  void ack_update_window(const segment& s, std::uint32_t seg_wnd) noexcept;
  void process_data(const segment& s, time::instant now) noexcept;
  void enter_closed(std::optional<io::error> e) noexcept;
  void enter_time_wait(time::instant now) noexcept;
  void enter_orphan_wait(time::instant now) noexcept; // an orphan's time in FIN-WAIT-2
  void stop_timers() noexcept;                        // all of them
  void arm_rto(time::instant now) noexcept;
  void reset_bare(seq s) noexcept;
  std::uint32_t flight() const noexcept { return static_cast<std::uint32_t>(snd_max_ - snd_una_); }
  // Everything written, and a queued FIN, has been sent and acknowledged.
  bool idle() const noexcept {
    return flight() == 0 && tx_.size() == 0 && (fin_sent_ || !fin_queued_);
  }
  seq data_end() const noexcept { return data_seq_ + static_cast<std::uint32_t>(tx_.size()); }
  outgoing make(std::uint8_t flags, seq s) noexcept;
  // next_output's steps, in its order; each returns the segment to send, or nothing to
  // go on to the next (`end`: data_end()). nagle_holds: whether Nagle or sender SWS
  // avoidance holds `n` new bytes back.
  std::optional<outgoing> output_handshake(time::instant now) noexcept;
  std::optional<outgoing> output_retransmission(seq end, time::instant now) noexcept;
  std::optional<outgoing> output_new_data(seq end, std::uint32_t burst, bool probe,
                                          time::instant now) noexcept;
  bool nagle_holds(std::uint32_t n, std::uint32_t avail, std::uint32_t can, std::uint32_t full,
                   time::instant now) noexcept;
  std::optional<outgoing> output_window_probe(seq end, time::instant now) noexcept;
  std::optional<outgoing> output_fin(seq end, time::instant now) noexcept;
  void challenge(time::instant now) noexcept;
  std::uint8_t wanted_shift() const noexcept;
  // mss_ from the negotiated and path values, less the per-segment options (RFC 6691).
  void update_mss() noexcept;
  void on_mss_limit_changed() noexcept; // set_path_mtu, set_link_mtu
  void rtt_sample(time::duration r) noexcept;
  // Starts fast recovery at SND.UNA (RFC 6582 3.2 step 1, RFC 6675 5 step 4).
  void enter_recovery() noexcept;
#if VTR_TCP_TIMESTAMPS
  // RFC 7323 5.3 R1 to R3 for a segment of a synchronized connection: false to drop it
  // (an ACK is then owed, unless it is a RST).
  bool timestamps_check(const segment& s, time::instant now) noexcept;
  [[nodiscard]] std::uint32_t ts_clock(time::instant now) const noexcept {
    return static_cast<std::uint32_t>(now.ns / 1'000'000) + ts_offset_; // 1 ms a tick
  }
#endif
#if VTR_TCP_SACK
  // Sender: merges an ACK's SACK blocks into the scoreboard (dropping what SND.UNA passed).
  void sack_update(const segment& s) noexcept;
  // Bytes SACKed above `x`, and whether `x` is lost by RFC 6675's IsLost (more than
  // DupThresh - 1 segments' worth SACKed above it).
  [[nodiscard]] std::uint32_t sacked_above(seq x) const noexcept;
  [[nodiscard]] bool sack_lost(seq x) const noexcept { return sacked_above(x) > 2u * mss_; }
  // The lowest lost hole from SND.UNA, below the highest SACKed byte (with RACK, below
  // SND.MAX): its start and length (at most one segment); length 0 if none. Below
  // `rxt_mark` (what this recovery already resent) only RACK can call a byte lost (its
  // retransmission was lost); from it, IsLost or RACK.
  [[nodiscard]] std::pair<seq, std::uint32_t> next_hole(seq rxt_mark,
                                                        time::instant now) const noexcept;
  // Receiver: SACK blocks for an outgoing ACK: a pending D-SACK first (and the range
  // holding it), then the latest out-of-order range first. Clears the D-SACK.
  void fill_sack(segment& s) noexcept;
#endif
#if VTR_TCP_RACK
  [[nodiscard]] bool rack_on() const noexcept { return sack_on_ && cfg_.rack; }
  // The transmission log: [begin, end) sent at `at`, a retransmission or not.
  void xmit_note(seq begin, seq end, time::instant at, bool retx) noexcept;
  // RFC 8985 6.2 steps 1 to 3 for what this ACK delivered: [old_una, ACK) and its blocks.
  void rack_on_ack(const segment& s, seq old_una, time::instant now) noexcept;
  // process_ack's RACK-TLP step: a probe's episode, and recovery for what RACK finds lost.
  void rack_process_ack(const segment& s, std::uint32_t flight_before, seq una_before,
                        time::instant now) noexcept;
  // next_output's tail loss probe that no new data carried: the last segment again.
  std::optional<outgoing> output_tail_probe(seq end, time::instant now) noexcept;
  // Step 4 for an ACK that came when SND.UNA was `old_una`: what a D-SACK on it says of the
  // path, and the multiplier of the reordering window.
  void rack_adapt(const segment& s, seq old_una) noexcept;
  // The logged transmission that holds `x`, or null.
  struct xmit_record;
  [[nodiscard]] const xmit_record* rack_record(seq x) const noexcept;
  // Whether only RACK may call `x` lost: once reordering has been seen, counting SACKed
  // segments or duplicate ACKs says nothing (step 4). A byte the log has forgotten is left
  // to them.
  [[nodiscard]] bool rack_only(seq x) const noexcept {
    return rack_on() && rack_reordering_ && rack_record(x) != nullptr;
  }
  // Whether `x`'s latest transmission is lost by RACK (6.2 step 5), and the reordering
  // window (step 4).
  [[nodiscard]] bool rack_lost(seq x, time::instant now) const noexcept;
  [[nodiscard]] time::duration rack_reo_wnd() const noexcept;
  // The reordering timer: when the next outstanding transmission would be lost.
  void rack_arm(time::instant now) noexcept;
  // The tail loss probe timer (RFC 8985 7.2).
  void tlp_arm(time::instant now) noexcept;
#endif

  config cfg_{};
  state state_ = state::closed;
  byte_ring rx_;
  send_buffer tx_;
  std::span<std::byte> sink_{};
  std::size_t sunk_ = 0;
  cc_type cc_{};

  // send sequence space
  seq iss_{}, snd_una_{}, snd_nxt_{}, snd_max_{};
  seq data_seq_{}; // sequence number of tx_'s first byte
  std::uint32_t snd_wnd_ = 0;
  seq snd_wl1_{}, snd_wl2_{};
  std::uint16_t mss_ = 536;            // effective: min(negotiated, path, link), less options
  std::uint16_t mss_negotiated_ = 536; // from the peer's SYN option, within our limits
  std::uint16_t mss_path_ = 65535;     // path MTU - 40 (set_path_mtu, black hole)
  std::uint16_t mss_link_ = 65535;     // interface MTU - 40 (set_link_mtu, MMS_S): no floor
  std::uint32_t max_snd_wnd_ = 0;      // largest window the peer offered (sender SWS avoidance)
  bool mss_reduced_ = false;           // a black hole lowered mss_path_ (take_mss_reduction)
  std::uint8_t snd_shift_ = 0, rcv_shift_ = 0;
  bool ws_offered_ = false; // we put a window scale option on our SYN
#if VTR_TCP_TIMESTAMPS
  // RFC 7323: whether both SYNs carried timestamps, whether ours did, the clock offset,
  // TS.Recent and when it was set (it goes stale after 24 days, 5.5), Last.ACK.sent,
  // the highest sequence an RTT sample from TSecr covered (one sample a window), and the
  // time of the next_output call that make() stamps segments with.
  bool ts_on_ = false, ts_offered_ = false;
  std::uint32_t ts_offset_ = 0, ts_recent_ = 0;
  time::instant ts_recent_at_{}, ts_now_{};
  seq last_ack_sent_{}, ts_rtt_seq_{};
#endif
#if VTR_TCP_SACK
  // RFC 2018: negotiated, offered on our SYN; the sender's scoreboard of SACKed ranges
  // above SND.UNA, sorted and disjoint (bounded; the lowest are kept, as they name the
  // holes to fill first); and where the next hole retransmission of this recovery starts.
  bool sack_on_ = false, sack_offered_ = false;
  struct sacked_range {
    seq begin, end;
  };
  static constexpr unsigned max_sacked = 4;
  sacked_range sacked_[max_sacked]{};
  unsigned sacked_count_ = 0;
  seq rxt_next_{};
#endif
#if VTR_TCP_RACK
  // RFC 8985. The transmission log, oldest first, bounded: when full, the two adjoining
  // records sent closest together merge, or if none adjoin the oldest goes (its bytes are
  // then left to IsLost and the RTO). RACK's most recently sent delivered
  // transmission (time, end, RTT), the highest delivered byte, the least RTT seen,
  // whether reordering was seen, and the reordering timer. TLP: the probe timer, a probe
  // outstanding up to `tlp_end_` (a retransmission or new data), one owed now.
  struct xmit_record {
    seq begin, end;
    time::instant at;
    bool retx;
  };
  static constexpr unsigned max_xmit = 16;
  xmit_record xmit_[max_xmit]{};
  // At or above every record's end (exact after an insert, possibly above after removals):
  // a transmission from here on overlaps none, so xmit_note need not scan.
  seq xmit_high_{};
  // Where the latest fast recovery began: it resent within [rxt_begin_, rxt_next_). A
  // timeout, which resends everything, ends that range at SND.UNA.
  seq rxt_begin_{};
  time::instant rack_xmit_ts_ = time::instant::min();
  seq rack_end_seq_{}, rack_fack_{};
  time::duration rack_rtt_{}, rack_min_rtt_ = time::duration::max();
  bool rack_reordering_ = false;
  std::uint8_t xmit_count_ = 0; // the log's records
  // The reordering window's multiplier; the recoveries it is kept for, 0 while it is 1; and
  // the end of the round trip in which it last grew, or SND.UNA once that is past.
  std::uint8_t reo_mult_ = 1, reo_persist_ = 0;
  seq reo_round_end_{};
  time::instant rack_deadline_ = time::instant::max();
  time::instant tlp_deadline_ = time::instant::max();
  seq tlp_end_{};
  bool tlp_out_ = false, tlp_retx_ = false, tlp_now_ = false;
#endif
#if VTR_TCP_ECN
  // RFC 3168: negotiated, asked for on our SYN; ECE owed on our ACKs (a CE arrived, no
  // CWR since); CWR owed on our next new data (the window was cut); the window cut
  // answers congestion up to `ecn_recover_` (once a window, 6.1.2).
  bool ecn_on_ = false, ecn_offered_ = false, ece_pending_ = false, cwr_pending_ = false;
  seq ecn_recover_{};
  // A congestion signal: no further cut until SND.UNA passes what is now outstanding.
  void ecn_note_cut() noexcept { ecn_recover_ = snd_max_; }
#endif
  seq snd_up_{}; // send urgent pointer (end of urgent data)
  bool snd_urgent_ = false;
  bool fin_queued_ = false;
  bool fin_sent_ = false; // FIN occupies data_end() in sequence space once sent
  // push(): data written before it (up to push_end_) goes unheld by Nagle. Spent once
  // SND.NXT passes push_end_ by any path (a send, a window probe, an ACK past a rewound
  // SND.NXT), so later writes are held again.
  bool push_now_ = false;
  seq push_end_{};
  // receive sequence space
  seq irs_{}, rcv_nxt_{};
  std::uint32_t rcv_wnd_advertised_ = 0; // bytes, as the peer sees it
  std::uint16_t rcv_mss_ = 536;          // the peer's sending MSS, estimated (delayed ACKs)
  seq rcv_up_{};                         // receive urgent pointer (end of urgent data)
  seq rcv_read_{};                       // sequence number of the next byte read() returns
  bool rcv_urgent_ = false;
  bool fin_received_ = false;
  bool ooo_fin_ = false;
  seq ooo_fin_seq_{};
  struct range {
    seq begin, end;
  };
  // Out-of-order ranges, least recently updated first (the last holds the latest
  // out-of-order segment: the first SACK block, RFC 2018 4).
  static constexpr unsigned max_ranges = 4;
  range ranges_[max_ranges]{};
  unsigned range_count_ = 0;
#if VTR_TCP_SACK
  // A duplicate received (RFC 2883 D-SACK): the first block of the next ACK, once; empty
  // when there is none.
  range dsack_{};
  void note_duplicate(seq begin, seq end) noexcept;
  void note_old_duplicate(const segment& s) noexcept;
  [[nodiscard]] unsigned sack_blocks() const noexcept;
#endif
  void track_range(range r) noexcept;
  void erase_range(unsigned i) noexcept;
  // The most payload a data segment carries: the MSS, less the SACK option it carries.
  [[nodiscard]] std::uint32_t payload_max() const noexcept;

  // timers
  time::instant rto_deadline_ = time::instant::max();
  time::instant persist_deadline_ = time::instant::max();
  time::instant time_wait_deadline_ = time::instant::max();
  time::instant delack_deadline_ = time::instant::max();
  time::instant keepalive_deadline_ = time::instant::max();
#if VTR_TCP_PACING
  // Pacing: when the next new data may go, and the timer while data waits for it.
  time::instant pace_next_{}, pace_deadline_ = time::instant::max();
#endif
  unsigned keepalive_sent_ = 0;
  unsigned unacked_segments_ = 0; // received full-sized segments not yet acknowledged
  time::duration rto_{};
  time::duration srtt_{}, rttvar_{};
  bool have_rtt_ = false;
  bool rtt_active_ = false;
  bool syn_timed_out_ = false;      // RFC 6298 5.7, RFC 5681 3.1
  std::uint32_t flight_at_dup_ = 0; // at the first duplicate ACK (RFC 3042 limited transmit)
  time::instant last_send_ = time::instant::max(); // of new data (RFC 5681 4.1)
  seq rtt_seq_{};
  time::instant rtt_start_{};
  unsigned retries_ = 0;
  unsigned persist_backoff_ = 0;
  unsigned probes_unanswered_ = 0; // zero-window probes since the peer last sent an ACK

  // pending output
  bool ack_now_ = false;
  bool rst_now_ = false;
  bool rst_bare_ = false; // <SEQ=rst_seq_><CTL=RST>: the answer to an unacceptable ACK
  seq rst_seq_{};
  bool probe_now_ = false;
  bool keepalive_now_ = false;
  challenge_limiter* limiter_ = nullptr;
  bool retransmit_one_ = false;
  bool in_recovery_ = false;
  seq recover_{};
  unsigned dup_acks_ = 0;
  bool established_once_ = false;
  bool orphaned_ = false;
  std::optional<io::error> error_{};
  std::optional<io::error> soft_error_{};
  connection_stats stats_{};
};

// --- SYN cookies (RFC 4987 3.6) ---------------------------------------------------------
// The host keys and checks the cookie (the ISN of a SYN-ACK it keeps no state for); these
// carry the rest. The cookie holds an index into `cookie_mss_values` (3 bits). With
// timestamps, our SYN-ACK's TSval carries the client's other options in its low 6 bits
// (window scale + 1 in 4, SACK, ECN), the clock rounded down so that later TSvals stay
// ahead of it; without, the connection has none of them (RFC 4987 3.6's loss).
inline constexpr std::uint16_t cookie_mss_values[8] = {64, 536, 1200, 1300, 1360, 1440, 1460, 8960};
// The largest value not above the SYN's MSS (536 without one; 64, the default
// `config::min_mss`, below 536, which the connection then raises to its own `min_mss`).
[[nodiscard]] std::uint8_t cookie_mss_index(const segment& syn) noexcept;
// The window shift a connection with `rx_capacity` bytes of receive buffer offers.
[[nodiscard]] std::uint8_t window_shift_for(std::size_t rx_capacity) noexcept;
// The SYN-ACK for `syn` with ISN `cookie`, as a connection with `cfg` and `rx_capacity`
// would answer it (`open_passive`) but for the TSval, which carries the options. `ts_offset`
// as for `open_passive`.
[[nodiscard]] segment cookie_syn_ack(const segment& syn, seq cookie, const config& cfg,
                                     std::size_t rx_capacity, time::instant now,
                                     std::uint32_t ts_offset) noexcept;
// The client's SYN as `open_from_cookie` needs it, from the ACK and the cookie's MSS index.
[[nodiscard]] segment cookie_syn(const segment& ack, std::uint8_t mss_index) noexcept;

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp

#include <vtr/tcp/detail/first_numbers_impl.hpp> // IWYU pragma: export

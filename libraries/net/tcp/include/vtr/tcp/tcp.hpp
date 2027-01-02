// TCP (RFC 9293) as a sans-I/O state machine: the caller feeds parsed segments and time in,
// and pulls segments to transmit out. What was received and not read lies in buffers of the
// caller's pool; the send ring is the caller's memory.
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
// reassembly with a bounded range set; a receive window that follows what is read in a round
// trip (io::receive_window, decision 0297).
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
#include <vtr/io/receive_window.hpp>
#include <vtr/pools/buffer_pool.hpp>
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

#include <vtr/tcp/detail/config.hpp>           // IWYU pragma: export (config)
#include <vtr/tcp/detail/connection_stats.hpp> // IWYU pragma: export (connection_stats)
#include <vtr/tcp/detail/cubic.hpp>            // IWYU pragma: export (cubic)
#include <vtr/tcp/detail/receive_buffer.hpp>   // IWYU pragma: export (receive_buffer)
#include <vtr/tcp/detail/send_buffer.hpp>      // IWYU pragma: export (byte_ring, send_buffer)
#include <vtr/tcp/detail/seq.hpp>              // IWYU pragma: export (seq)

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

inline constexpr bool has_timestamps = VTR_TCP_TIMESTAMPS != 0;
inline constexpr bool has_sack = VTR_TCP_SACK != 0;
inline constexpr bool has_ecn = VTR_TCP_ECN != 0;
inline constexpr bool has_rack = VTR_TCP_RACK != 0;
inline constexpr bool has_cubic = VTR_TCP_CUBIC != 0;
inline constexpr bool has_pacing = VTR_TCP_PACING != 0;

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
static_assert(congestion_controller<cubic>);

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

class connection {
public:
  // Chosen per build (VTR_TCP_CUBIC, decision 0042): Reno by default, or CUBIC.
  // `congestion_controller` names what the connection calls.
  using cc_type = std::conditional_t<VTR_TCP_CUBIC != 0, cubic, reno>;
  static_assert(congestion_controller<cc_type>);

  connection() noexcept = default;
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;

  // `rx` gives a buffer when bytes come that no reader waits for, and has it back once they are
  // read, or at the latest when the connection is reset or destroyed (drop_unread()): it must
  // outlive the connection, and may be many connections' pool. When it has none, the program
  // ends (decision 0295). `tx` must outlive the connection too. `limiter`, if given, is shared
  // by the stack's connections and must outlive them. Everything of a previous connection is
  // forgotten, including the tokens of memory it was lent (released or not): the lender
  // reclaims those itself before reusing the connection.
  void reset(buffer_pool& rx, std::span<std::byte> tx, const config& cfg,
             challenge_limiter* limiter = nullptr) noexcept {
    start_over(rx, byte_ring(tx), cfg, limiter);
  }
  // With a send ring of `send_bytes` bytes that has no memory yet: a connection that sends
  // nothing needs none. What can be written is said as if it were there, and before the
  // first byte of a write() the caller lends it (lend_send_ring, needs_send_ring).
  void reset(buffer_pool& rx, std::size_t send_bytes, const config& cfg,
             challenge_limiter* limiter = nullptr) noexcept {
    start_over(rx, byte_ring(send_bytes), cfg, limiter);
  }
  [[nodiscard]] bool needs_send_ring() const noexcept { return !tx_.has_ring(); }
  // `memory`: as many bytes as reset() was told, which stay until return_send_ring() is true.
  void lend_send_ring(std::byte* memory) noexcept { tx_.set_ring(memory); }
  // True when the connection has let go of its send ring's memory: all that was copied there
  // is acknowledged, or the connection is closed and sends nothing again. Asked after each
  // event (on_segment, on_timer, abort) it is given back as soon as it can be. A lent write
  // that is still on its way doesn't hold it.
  [[nodiscard]] bool return_send_ring() noexcept {
    if (!tx_.has_ring() || (tx_.ring_in_use() && state_ != state::closed))
      return false;
    tx_.set_ring(nullptr);
    return true;
  }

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
  // congestion state is unchanged. A keep-alive or window probe goes again at once too, and is
  // not counted against the peer; with `probes_count`, for a device that is broken, it is as one
  // that was lost on its way, so that a connection on a device which never works again ends.
  void not_sent(const outgoing& o, bool probes_count = false) noexcept;

  // Application side.
  // Takes what came in order, as much as `out` has room for, and returns how much. The window
  // opens with the next next_output(), which the caller asks for after each read.
  std::size_t read(std::span<std::byte> out) noexcept;
  // The same for a reader who looks at the bytes where they lie (io::receive_stream): the first
  // of them that lie together; more than `beyond` of them together, or all (gather); the first
  // `bytes` used, or given away as a lease, of no more than first_readable() has. What it gave
  // stays there until the next of these calls, read() or drop_unread(), whatever comes, an
  // abort() too.
  [[nodiscard]] std::span<const std::byte> first_readable() const noexcept { return rx_.first(); }
  void gather(std::size_t beyond) noexcept {
    rx_.gather(static_cast<std::uint32_t>(std::min<std::size_t>(beyond, rx_.size())));
  }
  // One of these calls too: a part of a message waits for its rest, and holds no buffer then.
  void settle() noexcept { rx_.settle(); }
  void consume(std::size_t bytes, time::instant now) noexcept;
  [[nodiscard]] lease take(std::size_t bytes, time::instant now) noexcept;
  // Whether what was consumed since our last segment opens the window by enough for a segment of
  // its own. If not, the next acknowledgment tells it, and next_output() needs no call for it.
  [[nodiscard]] bool opens_window() const noexcept;
  // As many bytes can lie unread while nobody reads on, and maybe some more: the window, less than
  // a step of its scale short, and after a small read a segment shorter (an opening that small is
  // not told). To wait for more may be for ever.
  [[nodiscard]] std::size_t most_unread() const noexcept;
  // A waiting reader's memory: in-order data that arrives while nothing else waits to be read
  // is copied straight into it, and no buffer is taken (one copy instead of two).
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
  // Takes what the send ring has room for and returns how much. `more` is the writer's
  // promise that another write, release(), push() or shutdown_write() follows: until then
  // what is left after the last full segment may stay here (held()), with a send ring of at
  // least `holding_segments` full segments. A write without it lets go of all that was
  // promised before.
  std::size_t write(std::span<const std::byte> in, bool more = false) noexcept;
  // Lends `in` to the connection, which sends from it without copying it to the send ring.
  // False (nothing taken) when it cannot write or the send buffer has no free range. The
  // bytes must stay valid until `take_released` returns `token` (on acknowledgment, or at
  // once on abort or reset). `more` as write()'s.
  bool write_external(std::span<const std::byte> in, std::uint16_t token,
                      bool more = false) noexcept;
  // Gives the lent memory back before its time: for each lent span, `move(token, bytes)`
  // copies what is not acknowledged of it and returns the copy's address, which is then
  // what is lent under `token`.
  template <class Move>
  void move_external(Move move) noexcept {
    tx_.move_external(move);
  }
  // Nothing written so far waits for more: next_output gives it as far as the windows allow.
  void release() noexcept { promised_ = 0; }
  // The fewest full segments of a send ring that holds anything, so that a writer never waits
  // for its own promise. One that finds the ring full has four segments' bytes there: either
  // more than three are on their way, and an acknowledgment will come, or at least one is
  // unsent, which isn't held() and goes by the ordinary rules. What is on its way can be many
  // short segments, or some shortened by SACK blocks: its acknowledgment may be a delayed one,
  // as without a promise. A smaller ring is often full with one segment and a tail, and the
  // writer would wait for a delayed acknowledgment each time.
  static constexpr std::size_t holding_segments = 4;
  // Whether all that is unsent stays here for its writer's promise: less than a full segment,
  // written with `more`. No output comes of it, no timer runs for it, and keep-alive takes
  // the connection as idle.
  [[nodiscard]] bool held() const noexcept {
    if (promised_ == 0 || !(snd_max_ < data_end()))
      return false;
    const auto unsent = static_cast<std::uint32_t>(data_end() - snd_max_);
    const std::uint32_t full = payload_max();
    return unsent < full && stays(unsent, full);
  }
  // Whether something written waits that isn't held(): next_output may have a segment of it.
  [[nodiscard]] bool data_due() const noexcept { return snd_nxt_ < data_end() && !held(); }
  [[nodiscard]] bool external_room() const noexcept { return can_write() && tx_.external_room(); }
  // Room for the next lent write: a free range, and what waits unsent is held() or is less
  // than a segment and part of the newest range (Nagle's tail; not a range of which a window
  // probe took a byte). The peer's window and ACKs pace lent writes, so a reader that stops
  // reading leaves at most one unsent range queued beside what its window took, however
  // many ranges are free and however small each write (decision 0117 item 5, amendment A1).
  [[nodiscard]] bool lend_room() const noexcept {
    const std::size_t queued = tx_.size(), out = flight();
    return external_room() &&
           (queued <= out || queued - out < std::min<std::size_t>(tx_.back_size(), mss_) || held());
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
  // A flush (decision 0293): release(), and data Nagle's algorithm would hold goes at once,
  // as with nodelay, until everything written so far has been sent. Sender SWS avoidance
  // still applies (a small window does not get a tiny segment).
  void push() noexcept {
    release();
    push_end_ = data_end();
    push_now_ = snd_nxt_ < push_end_;
  }
  // shutdown_write() was called: no more writes.
  [[nodiscard]] bool write_shut() const noexcept { return fin_queued_; }
  // Per-connection options that may change after reset (RFC 1122: Nagle off, keep-alive).
  void set_nodelay(bool on) noexcept { cfg_.nodelay = on; }
  void set_quickack(bool on) noexcept { cfg_.quickack = on; }
  void set_keepalive(bool on, time::instant now) noexcept;
  // Closes at once, and drops what was not sent. What came can still be read, and stays until
  // drop_unread(), as after a reset by the peer. next_output then gives the one reset the peer is
  // owed (none in SYN-SENT and TIME-WAIT, or once closed; one owed already still goes), and
  // no timer is left: next_deadline() is max.
  void abort() noexcept;
  // Application CLOSE resets for unread or accepted new data (RFC 9293 3.6.1 SHLD-3);
  // otherwise FIN-WAIT-2 waits at most `orphan_fin_timeout`. Call after shutdown_write.
  void orphan(time::instant now) noexcept;

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] bool established_once() const noexcept { return established_once_; }
  [[nodiscard]] std::size_t readable_bytes() const noexcept { return rx_.size(); }
  // Whether the peer sent what nobody has read, also behind a gap: orphan() then resets.
  [[nodiscard]] bool unread() const noexcept { return !rx_.empty(); }
  // Gives the buffers of what nobody has read back to their pool, the bytes lost: for a closed
  // connection that no reader can reach any more, and that stays as an object.
  void drop_unread() noexcept { rx_.clear(); }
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
  // The armed retransmission timer's deadline (the SYN's during the handshake), and the
  // persist timer's (the next zero-window probe); time::instant::max() when not armed. What
  // a waiting operation shows (decision 0244 amendment A4).
  [[nodiscard]] time::instant retransmit_deadline() const noexcept { return rto_deadline_; }
  [[nodiscard]] time::instant persist_deadline() const noexcept { return persist_deadline_; }

private:
  // What the peer may still send after RCV.NXT: up to the edge that our last segment gave it.
  std::uint32_t receive_window() const noexcept;
  std::uint16_t window_field() const noexcept; // receive_window() >> rcv_shift_, capped
  std::int32_t next_window() const noexcept;
  std::int32_t least_opening() const noexcept;
  // The largest window that the program's limit and what was negotiated allow.
  std::uint32_t largest_window() const noexcept;
  // The peer's first byte has this number: the window begins, as both SYNs settled it.
  void start_receiving(seq first, time::instant now) noexcept;
  void note_read() noexcept; // after bytes went to the reader
  void open_window(time::instant now) noexcept;
  void on_data_received(bool full_sized, bool immediate, time::instant now) noexcept;
  void note_activity(time::instant now) noexcept;
  bool acceptable(const segment& s) const noexcept;
  // Segments that come while our window is shut: what stands at its edge (a probe), and a bare
  // ACK one past it.
  bool at_shut_window(const segment& s) const noexcept {
    return receive_window() == 0 && s.sequence == rcv_nxt_;
  }
  bool behind_probe(const segment& s) const noexcept;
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
  // Everything written, but for what is held(), and a queued FIN has been sent and
  // acknowledged.
  bool idle() const noexcept {
    return flight() == 0 && (tx_.size() == 0 || held()) && (fin_sent_ || !fin_queued_);
  }
  // Whether the last `tail` bytes written, less than a full segment (`full`: payload_max()),
  // stay for a promise (held()).
  bool stays(std::uint32_t tail, std::uint32_t full) const noexcept {
    return tail <= promised_ && !fin_queued_ && tx_.ring_capacity() >= holding_segments * full;
  }
  void note_write(std::size_t taken, bool more) noexcept;
  seq data_end() const noexcept { return data_seq_ + static_cast<std::uint32_t>(tx_.size()); }
  outgoing make(std::uint8_t flags, seq s) noexcept;
  seq bare_sequence() const noexcept; // of an ACK or a reset: one that the peer accepts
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

  void start_over(buffer_pool& rx, byte_ring tx, const config& cfg,
                  challenge_limiter* limiter) noexcept; // reset()'s body

  config cfg_{};
  state state_ = state::closed;
  receive_buffer rx_;
  io::receive_window window_{0, {}, 0}; // start_receiving() makes the real one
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
  // the highest sequence an RTT sample from TSecr covered (one sample a window).
  bool ts_on_ = false, ts_offered_ = false;
  std::uint32_t ts_offset_ = 0, ts_recent_ = 0;
  time::instant ts_recent_at_{};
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
    xmit_record() noexcept = default;
    xmit_record(seq first, seq past, time::instant sent, bool again) noexcept
        : begin(first), end(past), stamp(sent.ns * 2 + (again ? 1 : 0)) {}
    [[nodiscard]] time::instant at() const noexcept { return {stamp >> 1}; }
    [[nodiscard]] bool retx() const noexcept { return (stamp & 1) != 0; }
    seq begin, end;
    std::int64_t stamp; // when it was sent, times two, and 1 more for a retransmission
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
  // Of the send side, in this row's padding: how many bytes at the end of what was written
  // came with `more` since the last write without it, up to 65535 (only a tail shorter than
  // a segment is held to it). 0: none.
  std::uint16_t promised_ = 0;
  std::uint16_t rcv_mss_ = 536; // the peer's sending MSS, estimated (delayed ACKs)
  seq rcv_up_{};                // receive urgent pointer (end of urgent data)
  bool was_read_ = false;       // since the last next_output(), which tells window_
  bool rcv_urgent_ = false;
  bool fin_received_ = false;
  bool ooo_fin_ = false;
  seq ooo_fin_seq_{};
#if VTR_TCP_SACK
  struct range {
    seq begin, end;
  };
  // A duplicate received (RFC 2883 D-SACK): the first block of the next ACK, once; empty
  // when there is none.
  range dsack_{};
  void note_duplicate(seq begin, seq end) noexcept;
  void note_old_duplicate(const segment& s) noexcept;
  [[nodiscard]] unsigned sack_blocks() const noexcept;
#endif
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

  time::instant now_{}; // of the next_output() call that makes a segment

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
// The window shift that a connection offers whose window may grow to `largest` bytes.
[[nodiscard]] std::uint8_t window_shift_for(std::size_t largest) noexcept;
// The SYN-ACK for `syn` with ISN `cookie`, as a connection with `cfg` would answer it
// (`open_passive`) but for the TSval, which carries the options. `ts_offset` as for
// `open_passive`.
[[nodiscard]] segment cookie_syn_ack(const segment& syn, seq cookie, const config& cfg,
                                     time::instant now, std::uint32_t ts_offset) noexcept;
// The client's SYN as `open_from_cookie` needs it, from the ACK and the cookie's MSS index.
[[nodiscard]] segment cookie_syn(const segment& ack, std::uint8_t mss_index) noexcept;

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp

#include <vtr/tcp/detail/first_numbers_impl.hpp> // IWYU pragma: export

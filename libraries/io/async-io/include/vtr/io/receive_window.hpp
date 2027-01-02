// How much a peer may send before its reader has consumed it: the calculation of a receive
// window (decision 0297, items 13 to 17), without I/O, for TCP, HTTP/2 and QUIC alike. It
// follows what the reader consumes in one round trip (after Dynamic Right-Sizing, Fisk and
// Feng, 2001), so a distant or fast sender isn't held back, and a slow reader has little lying.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::io {

// The window of one connection or stream, as its receiver counts it. Its protocol says what
// arrived and what was consumed, as positions in the stream of bytes, and asks for the edge:
// the position up to which the peer may send. Nothing here is memory; who stores the bytes
// takes it when they come. One execution context; no call allocates or fails.
//
//   window.arrived(end_of_what_came, now);
//   window.consumed(end_of_what_was_used, now);
//   if (window.worth_telling(mss) || a_packet_leaves_anyway) put_in_packet(window.offer(now));
//
// A position is any count that goes up by one a byte: TCP's sequence numbers, which wrap, or
// QUIC's offsets. Only the low 32 bits are kept. A peer that sends beyond the edge is the
// protocol's to refuse, before it calls arrived().
class receive_window {
public:
  // What every window starts with, and starts with again after a quiet time.
  static constexpr std::uint32_t first_window = 64 * 1024;
  // The most that this type can count, a little more than TCP's largest (65,535 << 14).
  static constexpr std::uint32_t most = std::uint32_t{1} << 30;
  // The largest position of QUIC (RFC 9000 16).
  static constexpr std::uint64_t last_offset = (std::uint64_t{1} << 62) - 1;
  // Nothing arrives, nothing is consumed: after so long, and four round trips, it was quiet.
  static constexpr time::duration quiet_time = time::seconds(1);

  // `start` is the position of the first byte. The peer has been offered `first` bytes from
  // there by other means (TCP's SYN, HTTP/2's SETTINGS, QUIC's transport parameters).
  constexpr receive_window(std::uint64_t start, time::instant now,
                           std::uint32_t first = first_window) noexcept
      : consumed_(low(start)), whole_(low(start)), arrived_(low(start)), edge_(low(start) + first),
        window_(first), round_mark_(low(start)), round_time_(ticks(now)), last_(ticks(now)) {}

  // Bytes came; `until` is the position after the last one that the peer has sent, and `whole`
  // the one up to which none is missing, where bytes can come out of order (TCP, QUIC).
  constexpr void arrived(std::uint64_t until, time::instant now) noexcept {
    arrived(until, until, now);
  }
  constexpr void arrived(std::uint64_t until, std::uint64_t whole, time::instant now) noexcept {
    const std::uint32_t at = low(until), t = ticks(now);
    whole_ = low(whole);
    if (!after(at, arrived_))
      return;
    const std::uint32_t pause = t - last_;
    if (arrived_ == consumed_ && pause > ticks_of(quiet_time) && pause / 4 > round_trip_)
      start_again(t);
    else if (measures_ != 0)
      measure(at, t, pause);
    arrived_ = at;
    last_ = t;
  }

  // The reader is done with everything before `until`. `largest` is the program's own limit for
  // the window, if it has one; it can change, but takes nothing back that was offered.
  constexpr void consumed(std::uint64_t until, time::instant now,
                          std::uint32_t largest = most) noexcept {
    consumed_ = low(until);
    last_ = ticks(now);
    end_round(last_);
    window_ = std::min({window_, largest, most});
  }

  // A round trip that the protocol measured itself (TCP, QUIC). It counts where it is smaller.
  constexpr void round_trip(time::duration measured) noexcept {
    const auto t = static_cast<std::uint32_t>(
        std::clamp<std::int64_t>(measured.count_us(), 1, std::int64_t{1} << 31));
    if (round_trip_ == 0 || t < round_trip_)
      round_trip_ = t;
  }

  // Whether the edge has moved far enough for a packet of its own: two segments or half the
  // window (RFC 9293 3.8.6.2.2). Less goes with the next packet.
  [[nodiscard]] constexpr bool worth_telling(std::uint32_t segment) const noexcept {
    const std::uint32_t moved = opening();
    return moved != 0 && moved >= std::min(2 * segment, window_ / 2);
  }

  // The edge for the packet that leaves now, as TCP's 32-bit numbers count. It never goes back.
  constexpr std::uint32_t offer(time::instant now) noexcept {
    if (const std::uint32_t moved = opening(); moved != 0) {
      if (measures_ == 0) {
        mark_ = edge_;
        measures_ = ticks(now) | 1;
      }
      edge_ += moved;
    }
    return edge_;
  }

  // The edge that was last offered: as TCP's numbers count, and as QUIC's do, where `near` is
  // any position less than 2^31 from it.
  [[nodiscard]] constexpr std::uint32_t edge() const noexcept { return edge_; }
  [[nodiscard]] constexpr std::uint64_t edge(std::uint64_t near) const noexcept {
    const auto ahead = static_cast<std::int32_t>(edge_ - low(near));
    return std::min(near + static_cast<std::uint64_t>(std::int64_t{ahead}), last_offset);
  }
  // What the peer may still send.
  [[nodiscard]] constexpr std::uint32_t room() const noexcept {
    return after(edge_, arrived_) ? edge_ - arrived_ : 0;
  }
  // The window aimed at: the edge follows the reader at this distance, once it has used up what
  // was offered before.
  [[nodiscard]] constexpr std::uint32_t window() const noexcept { return window_; }
  // The round trip that it goes by; zero before the first is known.
  [[nodiscard]] constexpr time::duration round_trip() const noexcept {
    return time::microseconds(round_trip_);
  }

private:
  static constexpr std::uint32_t low(std::uint64_t position) noexcept {
    return static_cast<std::uint32_t>(position);
  }
  // Microseconds that wrap after 71 minutes. A quiet time that ends just then isn't noticed,
  // and the window stays as it was.
  static constexpr std::uint32_t ticks(time::instant now) noexcept {
    return static_cast<std::uint32_t>(now.since_epoch().count_us());
  }
  static constexpr std::uint32_t ticks_of(time::duration d) noexcept {
    return static_cast<std::uint32_t>(d.count_us());
  }
  static constexpr bool after(std::uint32_t a, std::uint32_t b) noexcept {
    return static_cast<std::int32_t>(a - b) > 0;
  }
  constexpr std::uint32_t opening() const noexcept {
    const std::uint32_t next = consumed_ + window_;
    return after(next, edge_) ? next - edge_ : 0;
  }

  constexpr void start_again(std::uint32_t t) noexcept {
    window_ = std::min(window_, first_window);
    measures_ = 0;
    round_mark_ = arrived_;
    round_time_ = t;
  }

  // The first byte beyond the edge that stood before an offer can't come sooner than one round
  // trip after that offer. It comes later when the sender wasn't held back. So the shortest
  // counts; a longer one only when the sender had sent all it might and then stood still for
  // more than half of it, and then at most twice the last. Less is no sign: a sender that isn't
  // held back and sends once a round trip reaches an edge in two bursts, with one pause between.
  constexpr void measure(std::uint32_t at, std::uint32_t t, std::uint32_t pause) noexcept {
    const std::uint32_t taken = std::max<std::uint32_t>(t - (measures_ & ~1U), 1);
    if (taken > std::uint32_t{1} << 31) { // half an hour: before its clock wraps
      measures_ = 0;
      return;
    }
    if (!after(at, mark_))
      return;
    if (round_trip_ == 0 || taken < round_trip_)
      round_trip_ = taken;
    else if (arrived_ == mark_ && pause > taken / 2)
      round_trip_ = std::min(taken, 2 * round_trip_);
    measures_ = 0;
  }

  // Once a round trip: what became readable and was consumed within it, twice, is the window
  // that the sender needs. What lay there when it began says nothing about the sender, and a
  // reader that didn't even get through that is the slower of the two: the window goes down a
  // step. What waits behind a missing byte wasn't readable, and takes up window by no fault
  // of the reader, so it comes on top: else a line that loses a little is slower for it.
  constexpr void end_round(std::uint32_t t) noexcept {
    const std::uint32_t taken = t - round_time_;
    if (round_trip_ == 0 || taken < round_trip_)
      return;
    const auto used = static_cast<std::int32_t>(consumed_ - round_mark_);
    if (used < 0) {
      // One step at a time: the next when the reader has used up what the last one took.
      if (window_ > first_window && !after(edge_, consumed_ + window_))
        window_ = std::max(first_window, window_ - window_ / 8);
    } else {
      std::uint64_t in_one = static_cast<std::uint32_t>(used);
      if (taken > round_trip_)
        in_one = in_one * round_trip_ / taken;
      const std::uint32_t behind_a_gap = after(arrived_, whole_) ? arrived_ - whole_ : 0;
      // No window is over `most`, so nothing here is over three times that.
      window_ = std::max(window_, static_cast<std::uint32_t>(2 * in_one + behind_a_gap));
    }
    round_mark_ = whole_;
    round_time_ = t;
  }

  std::uint32_t consumed_, whole_, arrived_, edge_, window_;
  std::uint32_t mark_ = 0;       // the edge before the offer that is being measured
  std::uint32_t measures_ = 0;   // when that offer was made, never 0; 0: none is measured
  std::uint32_t round_trip_ = 0; // microseconds; 0: not known
  std::uint32_t round_mark_;     // what was readable when this round began, and when that was
  std::uint32_t round_time_;
  std::uint32_t last_; // when something last arrived or was consumed
};

} // namespace vtr::io

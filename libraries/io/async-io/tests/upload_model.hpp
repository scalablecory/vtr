// An upload in virtual time, to try a receive window: one sender that obeys it, a line, and a
// reader. A model of TCP's sender, not vtr's: segments of 1,460 bytes, slow start and Reno's
// halving, every segment acknowledged by its number (as SACK would), a loss known after three
// later ones. The line's queue is the sender's own and has no limit; ACKs are never lost.
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <utility>
#include <vector>
#include <vtr/io/receive_window.hpp>
#include <vtr/time/time.hpp>

namespace upload_model {

using vtr::time::duration;
using vtr::time::instant;

inline constexpr std::int64_t segment = 1460;
inline constexpr std::int64_t never = std::numeric_limits<std::int64_t>::max();

// What the sender, the line and the reader do. Times are in nanoseconds of the model.
struct conditions {
  std::int64_t bits_per_second = 0;
  duration round_trip;
  std::int64_t bytes = 0;
  double lost = 0;                  // the part of the segments that never arrives
  bool yields = true;               // halves what it has under way at a loss
  duration held_back;               // the peer keeps what it hears so long before it answers
  std::int64_t read_per_second = 0; // what the reader takes, in pieces of 16 KiB; 0: all at once
  duration reader_stops;            // once, when half has been read
  std::int64_t written_at_once = 0; // the sender's program writes so much, then pauses; 0: no
  duration pause;                   // at most twice this, this on average
  std::uint64_t seed = 1;
};

// What came of it.
struct outcome {
  double bytes_per_second = 0;
  std::int64_t most_unread = 0; // that ever lay at the receiver
  std::int64_t most_window = 0;
  duration round_trip; // as the window has it at the end
};

// The window under test, and one that never changes, with the same calls.
class following {
public:
  following() = default;
  // As TCP and QUIC, whose handshake has measured the round trip.
  explicit following(duration measured) { window_.round_trip(measured); }
  void arrived(std::int64_t end, std::int64_t whole, instant now) {
    window_.arrived(u(end), u(whole), now);
  }
  void consumed(std::int64_t end, instant now) { window_.consumed(u(end), now); }
  bool worth_telling() const { return window_.worth_telling(segment); }
  std::int64_t offer(instant now, std::int64_t near) {
    window_.offer(now);
    return static_cast<std::int64_t>(window_.edge(u(near)));
  }
  std::int64_t size() const { return window_.window(); }
  duration round_trip() const { return window_.round_trip(); }

private:
  static std::uint64_t u(std::int64_t v) { return static_cast<std::uint64_t>(v); }
  vtr::io::receive_window window_{0, instant{}};
};

class fixed {
public:
  explicit fixed(std::int64_t size) : size_(size), edge_(size) {}
  void arrived(std::int64_t, std::int64_t, instant) {}
  void consumed(std::int64_t end, instant) { consumed_ = end; }
  bool worth_telling() const {
    return consumed_ + size_ - edge_ >= std::min(2 * segment, size_ / 2);
  }
  std::int64_t offer(instant, std::int64_t) { return edge_ = consumed_ + size_; }
  std::int64_t size() const { return size_; }
  duration round_trip() const { return {}; }

private:
  std::int64_t size_, edge_, consumed_ = 0;
};

// One upload. `run` ends when the reader has read everything.
template <class Window>
class upload {
public:
  upload(const conditions& c, Window window)
      : c_(c), window_(window), count_(c.bytes / segment), got_(static_cast<std::size_t>(count_)),
        edge_(window.size()), random_(c.seed) {
    written_ = c.written_at_once != 0 ? c.written_at_once : never;
  }

  outcome run() {
    while (consumed_ < count_ * segment) {
      step();
      result_.most_window = std::max(result_.most_window, window_.size());
    }
    result_.bytes_per_second =
        static_cast<double>(consumed_) * 1e9 / static_cast<double>(std::max<std::int64_t>(now_, 1));
    result_.round_trip = window_.round_trip();
    return result_;
  }

private:
  struct sent {
    std::int64_t number;  // the segment's
    bool settled = false; // acknowledged, or taken for lost
  };
  struct on_the_way {
    std::int64_t at, number, sending; // when it arrives, the segment, and which sending of it
  };
  struct answer {
    std::int64_t at, edge, first, second; // the sendings it acknowledges; -1: none
  };

  double chance() { // splitmix64, as a number below 1
    random_ += 0x9e3779b97f4a7c15U;
    std::uint64_t z = random_;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9U;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebU;
    return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1p-53;
  }
  instant now() const { return {now_}; }

  bool may_send() const {
    if (static_cast<double>(under_way_) >= window_of_losses_)
      return false;
    if (!again_.empty())
      return true;
    return next_ < count_ && (next_ + 1) * segment <= edge_ && next_ * segment < written_;
  }

  void step() {
    if (next_ < count_ && next_ * segment >= written_ && writes_at_ == never)
      writes_at_ =
          now_ + static_cast<std::int64_t>(2 * chance() * static_cast<double>(c_.pause.ns));
    const std::int64_t sends_at = may_send() ? std::max(now_, line_free_) : never;
    const std::int64_t arrives = line_.empty() ? never : line_.front().at;
    const std::int64_t answered = answers_.empty() ? never : answers_.front().at;
    const std::int64_t at =
        std::min({sends_at, arrives, answered, reads_at_, acknowledges_at_, writes_at_});
    if (at == never)
      return start_over();
    now_ = at;
    if (at == arrives)
      arrive();
    else if (at == answered)
      hear();
    else if (at == reads_at_)
      have_read();
    else if (at == acknowledges_at_)
      acknowledge();
    else if (at == writes_at_) {
      written_ += c_.written_at_once;
      writes_at_ = never;
    } else
      send();
  }

  void send() {
    std::int64_t number = next_;
    if (!again_.empty()) {
      number = again_.front();
      again_.pop_front();
    } else {
      ++next_;
    }
    line_free_ = now_ + segment * 8 * 1'000'000'000 / c_.bits_per_second;
    const std::int64_t sending = first_sending_ + static_cast<std::int64_t>(sendings_.size());
    sendings_.push_back({number});
    ++under_way_;
    if (chance() >= c_.lost)
      line_.push_back({line_free_ + c_.round_trip.ns / 2, number, sending});
  }

  // Nothing is on its way and nobody waits for a time: the last ones were lost.
  void start_over() {
    now_ += std::max<std::int64_t>(200'000'000, 2 * (c_.round_trip.ns + c_.held_back.ns));
    take_for_lost(first_sending_ + static_cast<std::int64_t>(sendings_.size()));
  }

  void arrive() {
    const on_the_way one = line_.front();
    line_.pop_front();
    if (!got_[static_cast<std::size_t>(one.number)]) {
      got_[static_cast<std::size_t>(one.number)] = true;
      stored_ += segment;
      result_.most_unread = std::max(result_.most_unread, stored_ - consumed_);
      furthest_ = std::max(furthest_, one.number + 1);
      while (whole_ < count_ && got_[static_cast<std::size_t>(whole_)])
        ++whole_;
      window_.arrived(furthest_ * segment, whole_ * segment, now());
    }
    (to_acknowledge_[0] < 0 ? to_acknowledge_[0] : to_acknowledge_[1]) = one.sending;
    read();
    if (to_acknowledge_[1] >= 0 || whole_ != furthest_)
      acknowledge();
    else if (to_acknowledge_[0] >= 0 && acknowledges_at_ == never)
      acknowledges_at_ = now_ + 40'000'000;
  }

  void read() {
    const std::int64_t there = whole_ * segment - consumed_;
    if (there == 0 || reads_at_ != never)
      return;
    if (c_.reader_stops.ns != 0 && !stopped_ && consumed_ >= count_ * segment / 2) {
      stopped_ = true;
      reads_at_ = now_ + c_.reader_stops.ns;
    } else if (c_.read_per_second == 0) {
      consume(there);
    } else {
      piece_ = std::min<std::int64_t>(there, 16 * 1024);
      reads_at_ = now_ + piece_ * 1'000'000'000 / c_.read_per_second;
    }
  }
  void have_read() {
    reads_at_ = never;
    if (piece_ != 0)
      consume(std::exchange(piece_, 0));
    read();
  }
  void consume(std::int64_t bytes) {
    consumed_ += bytes;
    window_.consumed(consumed_, now());
    if (window_.worth_telling())
      acknowledge();
  }

  void acknowledge() {
    answers_.push_back({now_ + c_.round_trip.ns / 2 + c_.held_back.ns,
                        window_.offer(now(), consumed_), to_acknowledge_[0], to_acknowledge_[1]});
    to_acknowledge_[0] = to_acknowledge_[1] = -1;
    acknowledges_at_ = never;
  }

  void hear() {
    const answer heard = answers_.front();
    answers_.pop_front();
    edge_ = std::max(edge_, heard.edge);
    // Grows only while it is used: by half in slow start, as its segments queue for the line.
    const double used = static_cast<double>(under_way_) + 1;
    const bool full = (window_of_losses_ < threshold_ ? 2 * used : used) >= window_of_losses_;
    for (const std::int64_t sending : {heard.first, heard.second}) {
      if (sending < first_sending_)
        continue;
      sent& it = sendings_[static_cast<std::size_t>(sending - first_sending_)];
      if (it.settled)
        continue;
      it.settled = true;
      --under_way_;
      if (full)
        window_of_losses_ += window_of_losses_ < threshold_ ? 1 : 1 / window_of_losses_;
      take_for_lost(sending - 3);
    }
  }

  // Every sending before `end` that is not acknowledged.
  void take_for_lost(std::int64_t end) {
    while (!sendings_.empty() && (first_sending_ < end || sendings_.front().settled)) {
      const sent first = sendings_.front();
      if (!first.settled) {
        --under_way_;
        again_.push_back(first.number);
        if (c_.yields && first_sending_ >= recovered_at_) {
          threshold_ = window_of_losses_ = std::max(window_of_losses_ / 2, 2.0);
          recovered_at_ = first_sending_ + static_cast<std::int64_t>(sendings_.size());
        }
      }
      sendings_.pop_front();
      ++first_sending_;
    }
  }

  conditions c_;
  Window window_;
  outcome result_;
  std::int64_t now_ = 0;

  // The sender: the next new segment, those to send again, and what it has sent.
  std::int64_t count_, next_ = 0;
  std::deque<std::int64_t> again_;
  std::deque<sent> sendings_;
  std::int64_t first_sending_ = 0, under_way_ = 0, recovered_at_ = 0;
  double window_of_losses_ = 10, threshold_ = 1e18; // congestion window and ssthresh, segments
  std::int64_t written_, writes_at_ = never, line_free_ = 0;

  std::deque<on_the_way> line_;
  std::deque<answer> answers_;

  // The receiver: which segments came, up to where without a gap, and the reader's next time.
  std::vector<bool> got_;
  std::int64_t whole_ = 0, furthest_ = 0, stored_ = 0, consumed_ = 0;
  std::int64_t to_acknowledge_[2] = {-1, -1}, acknowledges_at_ = never;
  std::int64_t reads_at_ = never, piece_ = 0;
  bool stopped_ = false;

  std::int64_t edge_;
  std::uint64_t random_;
};

template <class Window>
outcome run(const conditions& c, Window window) {
  return upload<Window>(c, window).run();
}

} // namespace upload_model

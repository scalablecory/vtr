// Not for images. A line between two TCP connections, for tests and simulations of programs that
// use vtr::tcp: it takes time, loses segments, delivers some late, marks them as a full router
// does, can be cut, and runs on a clock of its own that jumps from event to event. Each segment
// goes through tcp::write and tcp::parse. Runs with the same seed are the same.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <random>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/packet.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/time/time.hpp>

namespace vtr::tcp::testing {

// A segment on its way.
struct letter {
  time::instant at;             // when it arrives
  int to = 0;                   // at which end
  std::vector<std::byte> bytes; // the TCP header and the data
  std::uint8_t ecn = 0;         // the IP header's ECN field
};

// What the line does to the segments. Change it at any time.
struct conditions {
  double loss = 0;    // the part that is lost, 0 to 1
  double reorder = 0; // the part that comes 3 ms late, behind others
  time::duration latency = time::milliseconds(20);
  bool cut = false; // nothing that is sent arrives any more
  // Of the segments with data that end 0 has sent, counted from 1: one that is lost, others that
  // are, and those that a router marks CE if the sender allows it (RFC 3168).
  std::uint32_t drop_nth = 0;
  std::vector<std::uint32_t> drop_set, ce_set;
  std::uint32_t sent_data = 0;        // how many that were; a test may set it back
  std::size_t max_payload = SIZE_MAX; // larger segments vanish, as in a path MTU black hole
  std::size_t largest_delivered = 0;  // bytes of data; a test may set it back
  std::deque<letter> on_way;          // the segments on their way
  std::uint64_t delivered = 0, dropped = 0;
  std::mt19937_64 rng{7}; // decides which are lost or late
};

// The two connections, their memory and the line. The client is end 0, the server end 1.
class line {
public:
  // What a line is made with; `trouble` changes the last three later.
  struct settings {
    std::size_t buffer = 256 * 1024; // the send ring and the largest window, at each end
    config client{}, server{};
    double loss = 0;
    time::duration latency = time::milliseconds(20); // for each way
    std::uint64_t seed = 7;                          // another number, other losses
  };

  // The client has asked for a connection; step() brings it about.
  explicit line(const settings& set)
      : line(set.client, set.server, set.buffer, set.buffer, set.buffer, nullptr) {
    trouble.loss = set.loss;
    trouble.latency = set.latency;
    trouble.rng.seed(set.seed);
    listening = true;
    // Fixed numbers: only for a simulation.
    client.open_active(random::key{1, 2}, client_address, server_address, now);
  }
  virtual ~line() = default;
  line(const line&) = delete;
  line& operator=(const line&) = delete;

  // Goes on to the next thing that happens: a segment arrives, or a timer runs out. False:
  // nothing ever will.
  bool step() {
    flush(0);
    flush(1);
    const auto next = std::ranges::min_element(trouble.on_way, {}, &letter::at);
    const time::instant arrival = next == trouble.on_way.end() ? time::instant::max() : next->at;
    const time::instant timer = std::min(client.next_deadline(), server.next_deadline());
    if (std::min(arrival, timer) == time::instant::max())
      return false;
    now = std::max(now, std::min(arrival, timer));
    if (timer < arrival) {
      client.on_timer(now);
      server.on_timer(now);
      return true;
    }
    const letter mail = std::move(*next);
    trouble.on_way.erase(next);
    deliver(mail);
    return true;
  }

  // Steps until `done()`, whose last answer it returns; false after `max_steps`.
  template <class F>
  bool run_until(F&& done, int max_steps = 200'000) {
    for (int i = 0; i < max_steps; ++i) {
      if (done())
        return true;
      if (!step())
        return done();
    }
    return false;
  }

  static constexpr io::ipv4_endpoint client_address{{0x0a00'0001}, 1000},
      server_address{{0x0a00'0002}, 80};

  // What both ends received and nobody has read lies in these.
  paged_buffer_pool<> buffers{4096};

private:
  std::vector<std::byte> memory_; // the two send rings
  connection ends_[2];

public:
  connection &client = ends_[0], &server = ends_[1];
  conditions trouble;
  time::instant now{};
  bool listening = false; // the server takes the first connection that is asked of it
  bool refuses = false;   // no program listens at the server: each segment gets a reset

protected:
  // Connections with memory to send from, and nothing sent. The windows grow to `..._receives`
  // bytes at most.
  line(config client_options, config server_options, std::size_t client_receives,
       std::size_t server_receives, std::size_t sends, challenge_limiter* limiter)
      : memory_(2 * sends) {
    client_options.largest_window = static_cast<std::uint32_t>(client_receives);
    server_options.largest_window = static_cast<std::uint32_t>(server_receives);
    const std::span<std::byte> memory = memory_;
    ends_[0].reset(buffers, memory.first(sends), client_options, limiter);
    ends_[1].reset(buffers, memory.subspan(sends), server_options, limiter);
  }
  connection (&ends() noexcept)[2] { return ends_; }

  // Takes what an end wants to send now.
  virtual void flush(int from) {
    while (const auto out = ends_[from].next_output(now))
      emit(from, *out);
  }
  // Sees each segment that is sent, before anything happens to it. Its ports are set.
  virtual void on_sent(int from, const outgoing& out) {
    (void)from;
    (void)out;
  }

  // Puts what an end sent on the line, or loses it.
  void emit(int from, outgoing o) {
    const auto& [source, destination] = way(from);
    o.seg.source_port = source.port();
    o.seg.destination_port = destination.port();
    on_sent(from, o);
    letter mail;
    mail.to = 1 - from;
    mail.bytes.resize(header_length(o.seg) + o.payload_length);
    ends_[from].copy_payload(o, std::span(mail.bytes).subspan(header_length(o.seg)));
    write(mail.bytes, o.seg, source.address(), destination.address());
#if VTR_TCP_ECN
    mail.ecn = o.seg.ecn;
#endif
    if (from == 0 && o.payload_length > 0) {
      const std::uint32_t n = ++trouble.sent_data;
      if (n == trouble.drop_nth || std::ranges::contains(trouble.drop_set, n)) {
        ++trouble.dropped;
        return;
      }
      if (mail.ecn != 0 && std::ranges::contains(trouble.ce_set, n))
        mail.ecn = ecn::ce;
    }
    if (chance() < trouble.loss || o.payload_length > trouble.max_payload || trouble.cut) {
      ++trouble.dropped;
      return;
    }
    trouble.largest_delivered = std::max(trouble.largest_delivered, o.payload_length);
    mail.at = now + trouble.latency;
    if (chance() < trouble.reorder)
      mail.at = mail.at + time::milliseconds(3);
    trouble.on_way.push_back(std::move(mail));
  }

private:
  static std::pair<io::ipv4_endpoint, io::ipv4_endpoint> way(int from) noexcept {
    return from == 0 ? std::pair(client_address, server_address)
                     : std::pair(server_address, client_address);
  }
  double chance() { return std::uniform_real_distribution<>(0, 1)(trouble.rng); }

  void deliver(const letter& mail) {
    const auto [source, destination] = way(1 - mail.to);
    auto in = parse(mail.bytes, source.address(), destination.address(), true);
    VTR_ASSERT(in.has_value()); // the line damages nothing
#if VTR_TCP_ECN
    in->ecn = mail.ecn;
#endif
    ++trouble.delivered;
    if (mail.to == 1 && refuses) {
      if (const auto no = refusal(*in))
        emit(1, {.seg = *no});
    } else if (mail.to == 1 && listening && in->opens()) {
      listening = false;
      server.open_passive(*in, random::key{3, 4}, destination, source, now);
    } else {
      ends_[mail.to].on_segment(*in, now);
    }
  }
};

} // namespace vtr::tcp::testing

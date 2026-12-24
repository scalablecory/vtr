// A line between two TCP connections, for the usage guide's examples: it takes time, loses
// segments, can be cut, and runs on a clock of its own that jumps from event to event.
#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <random>
#include <vector>
#include <vtr/tcp/tcp.hpp>

namespace tcp = vtr::tcp;
using vtr::time::instant;

// guide: line
// One end: a connection and the memory that it works in.
struct end {
  std::vector<std::byte> received, sending;
  tcp::connection tcp;

  end(std::size_t buffer, const tcp::config& options) : received(buffer), sending(buffer) {
    tcp.reset(received, sending, options);
  }
};

class line {
public:
  struct settings {
    unsigned loss_percent = 0;
    unsigned seed = 7;                                       // another number, other losses
    vtr::time::duration delay = vtr::time::milliseconds(20); // for each way
    std::size_t buffer = 256 * 1024;                         // for each direction, at each end
    tcp::config options;
  };
  explicit line(const settings& s)
      : client(s.buffer, s.options), server(s.buffer, s.options), settings_(s), chance_(s.seed) {
    client.tcp.open_active(tcp::seq{1000}, now, 0); // fixed numbers: only for a simulation
  }

  // Goes on to the next thing that happens. False: nothing ever will.
  bool step() {
    collect(client, server);
    collect(server, client);
    const instant arrival = on_the_way_.empty() ? instant::max() : on_the_way_.front().at;
    const instant timer = std::min(client.tcp.next_deadline(), server.tcp.next_deadline());
    if (std::min(arrival, timer) == instant::max())
      return false;
    now = std::max(now, std::min(arrival, timer));
    if (arrival <= timer) {
      const letter next = std::move(on_the_way_.front());
      on_the_way_.pop_front();
      deliver(next);
    } else {
      client.tcp.on_timer(now);
      server.tcp.on_timer(now);
    }
    return true;
  }

  instant now{};
  end client, server;
  bool cut = false;     // nothing arrives any more
  bool refuses = false; // no program listens at the server

private:
  struct letter {
    instant at;
    end* to;
    tcp::segment segment;
    std::vector<std::byte> data;
  };

  // Takes everything that `from` wants to send now.
  void collect(end& from, end& to) {
    while (const auto out = from.tcp.next_output(now)) {
      letter mail{now + settings_.delay, &to, out->seg,
                  std::vector<std::byte>(out->payload_length)};
      from.tcp.copy_payload(*out, mail.data);
      const bool lost = cut || chance_() % 100 < settings_.loss_percent;
      if (!lost)
        on_the_way_.push_back(std::move(mail));
    }
  }

  void deliver(const letter& mail) {
    tcp::segment arrived = mail.segment;
    arrived.payload = mail.data;
    if (mail.to == &server && refuses) {
      tcp::segment no; // "nobody here", which an operating system sends for a closed port
      no.flags = tcp::flag::rst | tcp::flag::ack;
      no.acknowledgment = arrived.sequence + arrived.length();
      client.tcp.on_segment(no, now);
    } else if (mail.to == &server && !opened_) {
      opened_ = true;
      server.tcp.open_passive(arrived, tcp::seq{5000}, now, 0);
    } else {
      mail.to->tcp.on_segment(arrived, now);
    }
  }

  settings settings_;
  std::deque<letter> on_the_way_; // in order: each takes the same time
  std::mt19937 chance_;           // the same losses in every run
  bool opened_ = false;
};
// guide: end

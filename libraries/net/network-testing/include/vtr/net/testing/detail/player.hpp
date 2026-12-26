// How a server plays its steps on a connection, for this component's sources: `server` on the
// connection itself, `web::testing::server` over TLS, too.
#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/testing/detail/network_state.hpp>
#include <vtr/net/testing/server.hpp>

namespace vtr::net::testing::detail {

// What became of one connection.
struct visit {
  std::string heard;
  std::size_t taken = 0; // of `heard`: what the steps have waited for
  std::string waits_for; // what a person would call it: "\"\\n\"", "a request"; empty: nothing
  bool open = true;
};

// Text as a C++ program has it, cut to what fits into a line.
std::string quoted(std::string_view text);

// Tells of each open visit, or that there is none.
void tell_visits(std::string& out, const std::string& who, const std::deque<visit>& visits);

// A connection without TLS, with secure_peer's calls.
struct plain_peer {
  made_up_stream stream;

  task<std::string> hear(io::cancel_token stop) {
    std::string got(4096, '\0');
    const auto done =
        co_await stream.read(vtr::lease::borrow(std::as_writable_bytes(std::span(got))), stop);
    got.resize(done.status ? *done.status : 0);
    co_return got;
  }
  // False when it was stopped.
  task<bool> say(std::string_view text, io::cancel_token stop) {
    std::string copy(text);
    auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(copy)));
    out.set_region(0, static_cast<std::uint32_t>(copy.size()));
    const auto done = co_await io::write_all(stream, std::move(out), stop, io::write_option::flush);
    co_return done.status.has_value();
  }
  void reset() noexcept { stream.abort(); }
};

// Plays `steps`. False when the connection is over: the program or a step ended it, or `stop`.
// Throws: as the peer.
template <class Peer>
task<bool> play(network_state& net, Peer& peer, std::vector<step> steps, visit& now,
                io::cancel_token stop) {
  for (const step& each : steps) {
    switch (each.what) {
    case step::kind::say: {
      const bool said = co_await peer.say(each.text, stop);
      if (!said)
        co_return false;
      break;
    }
    case step::kind::hear:
      now.waits_for = quoted(each.text);
      while (true) {
        if (const std::size_t at = now.heard.find(each.text, now.taken); at != std::string::npos) {
          now.taken = at + each.text.size();
          break;
        }
        const std::string more = co_await peer.hear(stop);
        if (more.empty())
          co_return false;
        now.heard += more;
      }
      now.waits_for.clear();
      break;
    case step::kind::wait: {
      const auto slept = co_await net.server_loop.sleep_for(each.lasts, stop);
      if (!slept)
        co_return false;
      break;
    }
    case step::kind::drip:
      for (const char one : each.text) {
        const bool said = co_await peer.say({&one, 1}, stop);
        if (!said)
          co_return false;
        const auto slept = co_await net.server_loop.sleep_for(each.lasts, stop);
        if (!slept)
          co_return false;
      }
      break;
    case step::kind::hang_up:
      co_return false;
    case step::kind::reset:
      peer.reset();
      co_return false;
    case step::kind::unplug:
      net.cable.unplug();
      break;
    case step::kind::plug_in:
      net.cable.plug_in();
      break;
    }
  }
  co_return true;
}

// Takes what comes until the program closes the connection.
template <class Peer>
task<void> listen_on(Peer& peer, visit& now, io::cancel_token stop) {
  while (true) {
    const std::string more = co_await peer.hear(stop);
    if (more.empty())
      co_return;
    now.heard += more;
  }
}

} // namespace vtr::net::testing::detail

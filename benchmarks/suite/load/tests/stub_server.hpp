// A web server on a made-up network whose every delay the test sets, so that what a load tool has
// to measure is known beforehand. Single-threaded, on virtual time.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/testing/secure_peer.hpp>

namespace load::testing {

inline constexpr std::string_view good_answer = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";

// From the made-up machine to itself and back.
inline constexpr vtr::time::duration road = vtr::time::microseconds(100);

// The words of a request that came, whatever protocol brought it.
struct asked_for {
  std::string method = {}, path = {}, authorization = {}, type = {}, body = {};
  // Notes a header field, whose name may have capitals.
  void note(std::string name, std::string_view value) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    if (name == "authorization")
      authorization = value;
    if (name == "content-type")
      type = value;
  }
};
// The first request of what was heard by HTTP/1.1, its end in `size`: 0, when it is not whole.
inline asked_for first_of(std::string_view heard, std::size_t& size) {
  asked_for out;
  size = 0;
  const std::size_t head = heard.find("\r\n\r\n");
  if (head == heard.npos)
    return out;
  std::size_t body = 0;
  const std::string_view first = heard.substr(0, heard.find("\r\n"));
  out.method = first.substr(0, first.find(' '));
  if (out.method.size() < first.size()) // else it is no request
    out.path = first.substr(out.method.size() + 1, first.rfind(' ') - out.method.size() - 1);
  for (std::size_t at = first.size() + 2; at < head;) {
    const std::size_t end = heard.find("\r\n", at);
    const std::string_view line = heard.substr(at, end - at);
    const std::size_t colon = line.find(": ");
    out.note(std::string(line.substr(0, colon)), line.substr(colon + 2));
    if (line.starts_with("content-length: "))
      body = std::strtoul(std::string(line.substr(16)).c_str(), nullptr, 10);
    at = end + 2;
  }
  if (heard.size() < head + 4 + body)
    return out;
  out.body = heard.substr(head + 4, body);
  size = head + 4 + body;
  return out;
}

// What the server does. Each connection's requests are answered one after another.
struct behaviour {
  // Until the one who asked has the answer, when nothing is before it; the server works for
  // `road` less.
  vtr::time::duration takes = vtr::time::milliseconds(1);
  vtr::time::instant stands_still{};      // from here on it does nothing,
  vtr::time::duration stands_still_for{}; // for so long
  // The answer to the request of this number, from 0 over all connections; it is sent as it is.
  std::function<std::string(std::uint64_t)> answer = [](std::uint64_t) {
    return std::string(good_answer);
  };
  // In place of `answer`, when it is there: by the request's own words.
  std::function<std::string(const asked_for&)> reply{};
  // After so many answers on a connection it ends; 0: never.
  std::uint64_t answers_each = 0;
  // Every so manieth request of a connection brings its end, and no answer; 0: none.
  std::uint64_t drops_each = 0;
  // So does one that comes after so long without any; 0: none. The end comes so long after it.
  vtr::time::duration ends_when_idle_for{};
  vtr::time::duration ends_after{};
  // It takes later connections, and does nothing with them; 0: it serves all.
  std::uint64_t serves_only = 0;
  // Who it says it is, with TLS; none: it speaks plain HTTP. It outlives the server.
  const vtr::tls::testing::identity* who = nullptr;
};

// What the server counted.
struct served {
  std::uint64_t connections = 0;
  std::uint64_t requests = 0;
  std::size_t most_waiting = 0;   // requests that lay on one connection at a time
  std::uint64_t posts_beside = 0; // that came with another request before or behind them
  std::uint64_t most_on_one = 0;  // requests that one connection brought in all
  std::uint64_t handshakes = 0;   // those of TLS that came to their end
  std::string spoken;             // what the last of them agreed on (ALPN)
};

template <class Stream>
vtr::task<void> answer_all(vtr::net::testing::made_up_network& net, Stream& guest,
                           const behaviour& how, served& seen, vtr::io::cancel_token stop) {
  auto& loop = net.loop();
  std::vector<std::byte> room(4096);
  std::string heard;
  std::uint64_t answers = 0;
  vtr::time::instant quiet = loop.now();
  try {
    while (true) {
      auto got = co_await guest.read(vtr::lease::borrow(room), stop);
      if (!got.status || *got.status == 0)
        co_return;
      heard.append(reinterpret_cast<const char*>(room.data()), *got.status);
      std::size_t waiting = 0;
      for (std::size_t at = 0; (at = heard.find("\r\n\r\n", at)) != std::string::npos; at += 4)
        ++waiting;
      seen.most_waiting = std::max(seen.most_waiting, waiting);
      while (true) {
        std::size_t size = 0;
        const asked_for what = first_of(heard, size);
        if (size == 0)
          break;
        heard.erase(0, size);
        if (what.method == "POST" && (waiting > 1 || !heard.empty()))
          ++seen.posts_beside;
        if (how.drops_each != 0 && answers + 1 == how.drops_each)
          co_return;
        if (answers != 0 && how.ends_when_idle_for != vtr::time::duration{} &&
            loop.now() - quiet >= how.ends_when_idle_for) {
          (void)co_await loop.sleep_for(how.ends_after, stop);
          co_return;
        }
        vtr::time::instant ready = loop.now();
        const vtr::time::instant goes_on = how.stands_still + how.stands_still_for;
        if (ready >= how.stands_still && ready < goes_on)
          ready = goes_on;
        ready = ready + how.takes - road;
        (void)co_await loop.sleep_until(ready, stop);
        std::string text = how.reply ? how.reply(what) : how.answer(seen.requests);
        ++seen.requests;
        vtr::lease out = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
        out.commit(text.size());
        while (out.size() != 0) {
          auto put = co_await guest.write(std::move(out), stop);
          if (!put.status)
            co_return;
          out = std::move(put.buffer);
          out.trim_front(*put.status);
        }
        quiet = loop.now();
        seen.most_on_one = std::max(seen.most_on_one, answers + 1);
        if (++answers == how.answers_each)
          co_return;
      }
    }
  } catch (const vtr::failure&) { // the guest has gone
    co_return;
  }
}

using guest_stream = vtr::net::testing::made_up_stream;

inline vtr::task<void> serve_one(vtr::net::testing::made_up_network& net, guest_stream guest,
                                 const behaviour& how, served& seen, vtr::io::cancel_token stop) {
  co_await answer_all(net, guest, how, seen, stop);
}
inline vtr::task<void> serve_secure(vtr::net::testing::made_up_network& net, guest_stream guest,
                                    const behaviour& how, served& seen,
                                    vtr::io::cancel_token stop) {
  vtr::tls::testing::secure_peer<guest_stream> peer(net, std::move(guest), *how.who);
  const bool safe = co_await peer.greet(stop);
  if (safe) {
    ++seen.handshakes;
    seen.spoken = peer.alpn();
    try {
      co_await answer_all(net, peer.stream(), how, seen, stop);
      if (!stop.requested())
        co_await peer.finish();
    } catch (const vtr::failure&) { // the guest has gone
      (void)0;
    }
  }
  co_await peer.quiet();
}

inline vtr::task<void> serve_all(vtr::net::testing::made_up_network& net, std::uint16_t port,
                                 const behaviour& how, served& seen, vtr::exec::open_scope& scope) {
  auto door = net.listen(vtr::io::ipv6_endpoint(vtr::io::ipv6_address::loopback(), port));
  std::vector<vtr::net::testing::made_up_stream> left_alone;
  while (true) {
    auto guest = co_await door.accept(scope.token());
    if (!guest)
      co_return;
    if (++seen.connections > how.serves_only && how.serves_only != 0) {
      left_alone.push_back(std::move(*guest));
      continue;
    }
    scope.start(how.who != nullptr ? serve_secure(net, std::move(*guest), how, seen, scope.token())
                                   : serve_one(net, std::move(*guest), how, seen, scope.token()));
  }
}

// Serves on `port` of this machine until `stop`.
inline vtr::task<void> serve(vtr::net::testing::made_up_network& net, std::uint16_t port,
                             const behaviour& how, served& seen, vtr::io::cancel_token stop) {
  co_await vtr::exec::with_scope(
      stop, [&](vtr::exec::open_scope& scope) { return serve_all(net, port, how, seen, scope); });
}

} // namespace load::testing

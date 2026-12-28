// A client and the servers that it asks, on the loopback interface, for web-client's tests: a
// plain door and a secure one, behind which each request is answered as the test says.
#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>
#include <vtr/web/client.hpp>

namespace fixture {

using namespace vtr;
using net::testing::made_up_names;

inline constexpr io::ipv6_address loopback = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);

// What a failure is and says, as "connection_failure: it took too long".
inline std::string told(const vtr::failure& e) {
  return std::string(io::testing::name_of(io::testing::kind_of(e))) + ": " + e.what();
}

// What a server does then.
// `ends` says, a while later, that nothing more will come, and hears no more either.
enum class then { listens, hangs_up, sleeps, drips, ends };
// What it says to one request, and what more a while later without being asked.
struct reply {
  std::string bytes;
  then after = then::listens;
  std::string later = {};
  bool new_key = false; // a secure server changes its key when it has answered
};
inline constexpr time::duration a_while = time::milliseconds(20);
inline reply ok(std::string_view body) {
  return {"HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" +
          std::string(body)};
}
inline reply moved(int status, std::string_view to) {
  return {"HTTP/1.1 " + std::to_string(status) + " Moved\r\nLocation: " + std::string(to) +
          "\r\nContent-Length: 5\r\n\r\nmoved"};
}
// The first line of a request, or of any text.
inline std::string first_line(std::string_view text) {
  return std::string(text.substr(0, text.find("\r\n")));
}

template <class Stream>
struct plain_peer {
  Stream stream;
  // Empty when the client is gone.
  task<std::string> hear(io::cancel_token stop) {
    std::string heard(4096, '\0');
    const auto got =
        co_await stream.read(vtr::lease::borrow(std::as_writable_bytes(std::span(heard))), stop);
    heard.resize(got.status ? *got.status : 0);
    co_return heard;
  }
  task<void> say(std::string_view text) {
    std::string copy(text);
    auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(copy)));
    out.set_region(0, static_cast<std::uint32_t>(copy.size()));
    (void)co_await io::write_all(stream, std::move(out), {}, io::write_option::flush);
  }
};

template <class Network, class Names = made_up_names>
class basic_world {
  using world = basic_world;
  using stream_type = typename Network::stream_type;
  using listener_type = typename Network::listener_type;

public:
  using test_client = web::client<Network, Names>;
  // A client's part, a coroutine without captures: what it returns, or what it throws as `told`
  // has it, is what `run` gives.
  using act = task<std::string> (*)(world&, test_client&);

  // What the servers say to a request, which is whole.
  std::function<reply(const std::string&)> answer = [](const std::string&) { return ok("hello"); };
  // What the client's part asks for.
  std::string method = "GET", address, body;
  web::request_options options;
  tls::testing::test_credentials theirs;
  tls::exact_certificate exactly;
  bool trusts = true, lookup_hangs = false;
  const x509::certificate_list* list = nullptr; // whom to believe instead of theirs
  bool secure_door_sleeps = false;              // takes connections, and shakes no hands
  time::duration keep_for = time::seconds(90);  // the client's option
  bool standing_time = true;                    // `theirs.clock`, and not the network's
  // How long the servers wait for the next request before they hang up, a secure one with a
  // goodbye when they are polite.
  time::duration patience = time::duration::max();
  bool polite = true;
  time::duration late = a_while; // before they say what a reply has for `later`
  // When this is not 0 they answer as soon as they have so many bytes of a request.
  std::size_t impatient_after = 0;

  // What was seen.
  std::vector<std::string> heard; // the requests
  std::vector<int> over;          // the connection that each came over, from 1
  std::vector<std::string> came;  // every byte of each connection, also behind a request's part
  std::vector<std::string> asked; // the names that were looked up
  int connections = 0, goodbyes = 0;
  std::string host;
  Network* net = nullptr; // while it runs
  std::uint16_t port = 0, secure_port = 0;

  [[nodiscard]] std::string at(std::string_view path, std::string_view name = "lab.example") const {
    return "http://" + std::string(name) + ":" + std::to_string(port) + std::string(path);
  }
  [[nodiscard]] std::string secure_at(std::string_view path,
                                      std::string_view name = "server.test") const {
    return "https://" + std::string(name) + ":" + std::to_string(secure_port) + std::string(path);
  }

  std::string run(act client) {
    heard.clear();
    over.clear();
    came.clear();
    asked.clear();
    connections = goodbyes = 0;
    Network own;
    return net::run(own, [&](auto& on) { return both(on, *this, client); });
  }

  // The usual part: asks for the path in `address`, or for all of it when it has a scheme, and
  // gives the answer's reason and its text.
  static task<std::string> ask(world& w, test_client& web) {
    const std::string to = w.address.starts_with('/') ? w.at(w.address) : w.address;
    auto page = co_await web.request(w.method, to, w.body, w.options);
    std::string out(page.reason());
    const auto text = co_await page.text();
    co_return out + ": " + std::string(text);
  }
  std::string ask_for(std::string_view what) {
    address = what;
    return run(ask);
  }

private:
  static bool whole(const std::string& request) {
    const std::size_t end = request.find("\r\n\r\n");
    if (end == std::string::npos)
      return false;
    if (request.find("Transfer-Encoding: chunked") < end)
      return request.ends_with("\r\n0\r\n\r\n");
    constexpr std::string_view name = "Content-Length: ";
    std::size_t length = 0;
    const std::size_t at = request.find(name);
    if (at < end) {
      const char* const from = request.data() + at + name.size();
      std::from_chars(from, request.data() + end, length);
    }
    return request.size() >= end + 4 + length;
  }

  // What the client says, empty when it is gone; nothing when `stop` came first.
  static task<std::optional<std::string>> hear(auto& peer, io::cancel_token stop) {
    std::string said = co_await peer.hear(stop);
    if (said.empty() && stop.requested())
      co_return std::nullopt;
    co_return said;
  }
  static task<void> talk(world& w, auto& peer, int number, io::cancel_token stop) {
    try {
      for (std::string request;;) {
        while (!whole(request) && (w.impatient_after == 0 || request.size() < w.impatient_after)) {
          const auto more =
              co_await io::within(w.net->loop(), w.patience, stop,
                                  [&](io::cancel_token end) { return hear(peer, end); });
          if (!more) {
            if constexpr (requires { peer.finish(); })
              if (w.polite && !stop.requested())
                co_await peer.finish();
            co_return;
          }
          if (more->empty()) {
            ++w.goodbyes;
            co_return;
          }
          request += *more;
          w.came[static_cast<std::size_t>(number - 1)] += *more;
        }
        w.heard.push_back(std::exchange(request, {}));
        w.over.push_back(number);
        const reply said = w.answer(w.heard.back());
        if (!said.bytes.empty())
          co_await peer.say(said.bytes);
        if constexpr (requires { peer.stream().update_key(true); })
          if (said.new_key)
            CHECK(peer.stream().update_key(true));
        if (!said.later.empty()) {
          (void)co_await w.net->loop().sleep_for(w.late, stop);
          co_await peer.say(said.later);
        }
        while (said.after == then::drips && !stop.requested()) {
          co_await peer.say("x");
          (void)co_await w.net->loop().sleep_for(time::milliseconds(5), stop);
        }
        if (said.after == then::hangs_up)
          co_return;
        if (said.after == then::ends) {
          (void)co_await w.net->loop().sleep_for(a_while, stop);
          if constexpr (requires { peer.stream(); })
            (void)peer.stream().shutdown_write();
          else
            (void)peer.stream.shutdown_write();
        }
        if (said.after == then::sleeps || said.after == then::ends)
          (void)co_await w.net->loop().sleep_for(time::seconds(60), stop);
      }
    } catch (const vtr::failure&) { // the client hung up without a goodbye
    }
  }
  static task<void> plain(world& w, stream_type stream, int number, io::cancel_token stop) {
    plain_peer<stream_type> peer{std::move(stream)};
    co_await talk(w, peer, number, stop);
  }
  static task<void> secure(world& w, stream_type stream, int number, io::cancel_token stop) {
    if (w.secure_door_sleeps) {
      (void)co_await w.net->loop().sleep_for(time::seconds(60), stop);
      co_return;
    }
    tls::testing::secure_peer peer(*w.net, std::move(stream), w.theirs.who());
    const bool shaken = co_await peer.greet(stop);
    if (shaken)
      co_await talk(w, peer, number, stop);
    co_await peer.quiet();
  }
  static task<void> open(world& w, listener_type& door, bool safe, io::cancel_token stop) {
    while (true) {
      auto stream = co_await door.accept(stop);
      if (!stream)
        co_return;
      const int number = ++w.connections;
      w.came.emplace_back();
      w.net->loop().spawn(safe ? secure(w, std::move(*stream), number, stop)
                               : plain(w, std::move(*stream), number, stop));
    }
  }

  static task<std::string> both(Network& on, world& w, act client) {
    w.net = &on;
    auto door = on.listen({loopback, 0});
    auto safe_door = on.listen({loopback, 0});
    w.port = door.local_endpoint().port();
    w.secure_port = safe_door.local_endpoint().port();
    Names names(on.loop(), {{"lab.example", loopback, dns::status::ok, w.lookup_hangs},
                            {"other.example", loopback},
                            {"hanging.example", loopback, dns::status::ok, true},
                            {"server.test", loopback},
                            {"a.wild.test", loopback},
                            {"::1", loopback},
                            {"silent.example", {}, dns::status::timed_out},
                            {"broken.example", {}, dns::status::server_failure},
                            {"grinder.local", {}, dns::status::local_name}});
    io::cancel_source over;
    on.loop().spawn(open(w, door, false, over.token()));
    on.loop().spawn(open(w, safe_door, true, over.token()));
    std::string end;
    {
      const tls::trust whom = w.list != nullptr ? tls::trust(*w.list)
                              : w.trusts        ? tls::trust(w.theirs.authorities())
                                                : tls::trust(std::span<const x509::certificate>());
      test_client web(on, names,
                      {.authorities = whom,
                       .exactly = w.exactly,
                       .clock = w.standing_time ? tls::time_source(w.theirs.clock)
                                                : tls::time_source(on.wall_clock()),
                       .keep_for = w.keep_for});
      try {
        end = co_await client(w, web);
      } catch (const vtr::failure& e) {
        end = told(e);
      }
      w.host = web.host();
    }
    // The servers have a moment to see how the client went.
    for (int turns = 0; turns < 20 && on.loop().stats().live_tasks > 2; ++turns)
      (void)co_await on.loop().sleep_for(time::milliseconds(1));
    over.request_cancel();
    while (on.loop().stats().live_tasks != 0)
      (void)co_await on.loop().sleep_for(time::milliseconds(1));
    w.asked = names.asked;
    co_return end;
  }
};
using world = basic_world<net::system_network>;
using test_client = world::test_client;

} // namespace fixture

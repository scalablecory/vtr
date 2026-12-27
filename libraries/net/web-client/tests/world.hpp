// A client and the servers that it asks, on the loopback interface, for web-client's tests: a
// plain door and a secure one, behind which each request is answered as the test says.
#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>
#include <vtr/web/client.hpp>

namespace fixture {

using namespace vtr;
using net::testing::made_up_names;
using test_client = web::client<net::system_network, made_up_names>;
using stream_type = net::system_network::stream_type;
using listener_type = net::system_network::listener_type;

inline constexpr io::ipv6_address loopback = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);

// What a failure is and says, as "connection_failure: it took too long".
inline std::string told(const vtr::failure& e) {
  return std::string(io::testing::name_of(io::testing::kind_of(e))) + ": " + e.what();
}

// What a server does then.
enum class then { listens, hangs_up, sleeps, drips };
// What it says to one request, and what more a while later without being asked.
struct reply {
  std::string bytes;
  then after = then::listens;
  std::string later = {};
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

struct plain_peer {
  stream_type stream;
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

class world {
public:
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

  // What was seen.
  std::vector<std::string> heard; // the requests
  std::vector<std::string> asked; // the names that were looked up
  int connections = 0, goodbyes = 0;
  std::string host;
  net::system_network* net = nullptr; // while it runs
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
    asked.clear();
    connections = goodbyes = 0;
    return net::run([&](auto& on) { return both(on, *this, client); });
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
    constexpr std::string_view name = "Content-Length: ";
    std::size_t length = 0;
    const std::size_t at = request.find(name);
    if (at < end) {
      const char* const from = request.data() + at + name.size();
      std::from_chars(from, request.data() + end, length);
    }
    return request.size() >= end + 4 + length;
  }

  static task<void> talk(world& w, auto& peer, io::cancel_token stop) {
    try {
      for (std::string request;;) {
        while (!whole(request)) {
          const std::string more = co_await peer.hear(stop);
          if (more.empty()) {
            w.goodbyes += stop.requested() ? 0 : 1;
            co_return;
          }
          request += more;
        }
        w.heard.push_back(std::exchange(request, {}));
        const reply said = w.answer(w.heard.back());
        if (!said.bytes.empty())
          co_await peer.say(said.bytes);
        if (!said.later.empty()) {
          (void)co_await w.net->loop().sleep_for(a_while, stop);
          co_await peer.say(said.later);
        }
        while (said.after == then::drips && !stop.requested()) {
          co_await peer.say("x");
          (void)co_await w.net->loop().sleep_for(time::milliseconds(5), stop);
        }
        if (said.after == then::hangs_up)
          co_return;
        if (said.after == then::sleeps)
          (void)co_await w.net->loop().sleep_for(time::seconds(60), stop);
      }
    } catch (const vtr::failure&) { // the client hung up without a goodbye
    }
  }
  static task<void> plain(world& w, stream_type stream, io::cancel_token stop) {
    plain_peer peer{std::move(stream)};
    co_await talk(w, peer, stop);
  }
  static task<void> secure(world& w, stream_type stream, io::cancel_token stop) {
    if (w.secure_door_sleeps) {
      (void)co_await w.net->loop().sleep_for(time::seconds(60), stop);
      co_return;
    }
    tls::testing::secure_peer peer(*w.net, std::move(stream), w.theirs.who());
    const bool shaken = co_await peer.greet(stop);
    if (shaken)
      co_await talk(w, peer, stop);
    co_await peer.quiet();
  }
  static task<void> open(world& w, listener_type& door, bool safe, io::cancel_token stop) {
    while (true) {
      auto stream = co_await door.accept(stop);
      if (!stream)
        co_return;
      ++w.connections;
      w.net->loop().spawn(safe ? secure(w, std::move(*stream), stop)
                               : plain(w, std::move(*stream), stop));
    }
  }

  static task<std::string> both(net::system_network& on, world& w, act client) {
    w.net = &on;
    auto door = on.listen({loopback, 0});
    auto safe_door = on.listen({loopback, 0});
    w.port = door.local_endpoint().port();
    w.secure_port = safe_door.local_endpoint().port();
    made_up_names names(on.loop(), {{"lab.example", loopback, dns::status::ok, w.lookup_hangs},
                                    {"other.example", loopback},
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
                      {.authorities = whom, .exactly = w.exactly, .clock = w.theirs.clock});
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

} // namespace fixture

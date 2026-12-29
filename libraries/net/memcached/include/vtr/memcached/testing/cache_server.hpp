// A made-up memcached behind a port of a program's own network, for the test of a program that uses
// memcached::cache. It runs beside the program, in a scope of its loop:
//
//   task<void> test(auto& net) {
//     memcached::testing::cache_server server(net);
//     co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> { ... });
//   }
//   // in the scope:
//   scope.start(server.serve(scope));
//   {
//     memcached::cache sessions(net, {.address = server.address()});
//     ...
//   }
//   scope.cancel();
//
// It keeps what it is given for as long as it is told, by the network's clock, and knows the
// commands that this library sends: mg, ms, md and mn. What goes wrong is said by its members.
// Hosted only.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::memcached::testing {

// The server: its port, its connections, what it keeps, and what goes wrong with it.
template <net::network Network>
class cache_server {
public:
  // On a free port of this machine.
  explicit cache_server(Network& net)
      : net_(&net), door_(net.listen(io::ipv6_endpoint(io::ipv6_address::loopback(), 0))) {}
  cache_server(const cache_server&) = delete;
  cache_server& operator=(const cache_server&) = delete;

  // For a cache's config.
  [[nodiscard]] std::string address() const {
    return "[::1]:" + std::to_string(door_.local_endpoint().port());
  }
  // Serves until the scope is stopped, which ends all connections.
  task<void> serve(exec::open_scope& scope) {
    while (true) {
      auto next = co_await door_.accept(scope.token());
      if (!next)
        break;
      try {
        scope.start(visit(std::move(*next)));
      } catch (const out_of_space&) { // this client is hung up on, and the server goes on
      }
    }
    hang_up();
  }

  // What it keeps. A test may put things here, and take them.
  struct kept {
    std::string value;
    time::instant until = time::instant::max();
  };
  std::map<std::string, kept, std::less<>> entries;
  // The entry under a key that is still good, or null.
  [[nodiscard]] const kept* find(std::string_view key) const {
    const auto at = entries.find(key);
    return at == entries.end() || at->second.until <= net_->loop().now() ? nullptr : &at->second;
  }

  // Takes connections and commands and says nothing, from now on.
  bool silent = false;
  // Hangs up on each connection at once, as when something else has the port.
  bool turns_away = false;
  // Has no memory for another value.
  bool full = false;
  // The largest value that it takes, as the server's option -I.
  std::size_t largest_value = 1024 * 1024;
  // How long it takes for what came at once.
  time::duration takes = {};
  // The most bytes that it writes at once.
  std::size_t piece = 65536;
  // Has the last word: is given a command's line and the answer to it, and gives what is said.
  std::function<std::string(std::string_view command, std::string answer)> instead;

  // Ends every connection now, as a server that is started again. It has forgotten nothing.
  void hang_up() {
    for (visitor& one : visitors_)
      one.over.request_cancel();
  }
  // On every connection that there is now it says nothing any more, and nobody is told: as when
  // the machine lost its power, and came back.
  void vanish() {
    for (visitor& one : visitors_)
      one.vanished = true;
  }

  // What was seen.
  std::size_t connections = 0;  // so far
  std::size_t writes = 0;       // times that something came
  std::vector<std::string> log; // the commands' lines, without mn
  [[nodiscard]] std::size_t open() const { return visitors_.size(); }

private:
  struct visitor {
    bool vanished = false;
    io::cancel_source over; // its reads
    std::string came;
  };

  // What is said to the first command in `came`, which is taken off; nothing: it is not all there.
  std::optional<std::string> answer_first(std::string& came) {
    const std::size_t end = came.find("\r\n");
    if (end == std::string::npos)
      return std::nullopt;
    const std::string line = came.substr(0, end);
    std::vector<std::string> words;
    for (std::size_t at = 0; at <= line.size();) {
      const std::size_t next = std::min(line.find(' ', at), line.size());
      words.push_back(line.substr(at, next - at));
      at = next + 1;
    }
    std::size_t size = end + 2;
    std::string value;
    if (words[0] == "ms" && words.size() > 2) {
      const std::size_t length = charconv::to_integer<std::size_t>(words[2]).value_or(0);
      if (came.size() < size + length + 2)
        return std::nullopt;
      value = came.substr(size, length);
      size += length + 2;
    }
    came.erase(0, size);
    if (words[0] != "mn")
      log.push_back(line);
    std::string says = answer_to(words, std::move(value));
    return instead ? instead(line, std::move(says)) : says;
  }
  std::string answer_to(const std::vector<std::string>& words, std::string value) {
    if (words[0] == "mn")
      return "MN\r\n";
    if (words.size() < 2)
      return "CLIENT_ERROR bad command line format\r\n";
    std::string number;
    std::optional<std::int64_t> seconds;
    for (const std::string& each : std::span(words).subspan(2)) {
      if (each.starts_with('O'))
        number = " " + each;
      if (each.starts_with('T'))
        seconds = charconv::to_integer<std::int64_t>(std::string_view(each).substr(1)).value_or(0);
    }
    const std::string& key = words[1];
    const kept* const there = find(key);
    if (words[0] == "mg")
      return there == nullptr ? "EN\r\n"
                              : "VA " + std::to_string(there->value.size()) + number + "\r\n" +
                                    there->value + "\r\n";
    if (words[0] == "md") {
      const std::string says = (there == nullptr ? "NF" : "HD") + number + "\r\n";
      entries.erase(key);
      return says;
    }
    if (words[0] != "ms")
      return "ERROR\r\n";
    if (full || value.size() > largest_value) { // the old value must not stay, says the real one
      entries.erase(key);
      return full ? "SERVER_ERROR out of memory storing object\r\n"
                  : "SERVER_ERROR object too large for cache\r\n";
    }
    const auto until =
        seconds ? net_->loop().now() + time::seconds(*seconds) : time::instant::max();
    entries[key] = {std::move(value), until};
    return "HD" + number + "\r\n";
  }

  task<void> visit(typename Network::stream_type stream) {
    ++connections;
    const auto me = visitors_.emplace(visitors_.end());
    try {
      if (!turns_away)
        co_await talk(stream, *me);
    } catch (const failure&) { // the client reset it
    }
    stream.close();
    visitors_.erase(me);
  }
  task<void> talk(typename Network::stream_type& stream, visitor& me) {
    std::vector<std::byte> room(65536);
    while (true) {
      const auto got = co_await stream.read(vtr::lease::borrow(room), me.over.token());
      if (!got.status || *got.status == 0)
        co_return;
      ++writes;
      if (silent || me.vanished)
        continue;
      me.came.append(reinterpret_cast<const char*>(room.data()), *got.status);
      if (takes > time::duration::zero())
        (void)co_await net_->loop().sleep_for(takes, me.over.token());
      std::string says;
      while (auto one = answer_first(me.came))
        says += *one;
      for (std::size_t at = 0; at < says.size(); at += piece) {
        const bool said = co_await say(
            stream, std::span(says).subspan(at).first(std::min(piece, says.size() - at)));
        if (!said || me.over.requested())
          co_return;
      }
    }
  }
  static task<bool> say(typename Network::stream_type& to, std::span<char> text) {
    auto out = vtr::lease::borrow(std::as_writable_bytes(text));
    out.commit(static_cast<std::uint32_t>(text.size()));
    const auto done = co_await io::write_all(to, std::move(out), {}, io::write_option::flush);
    co_return done.status.has_value();
  }

  Network* net_;
  typename Network::listener_type door_;
  std::list<visitor> visitors_;
};

} // namespace vtr::memcached::testing

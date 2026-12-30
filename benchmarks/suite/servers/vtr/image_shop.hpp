// The shop as a program that needs no operating system: what is the same on every machine. The
// machine's own part is its board and its clock (image.cpp: a PC with an Intel network card).
//
//   int vtr::platform::app_main() noexcept try {
//     static board pc;
//     static pc_clock clock(pc.loop());
//     return shop::run_image(pc, clock, &print_line);
//   } catch (const std::exception& e) {
//     return shop::failed(&print_line, e.what());
//   }
//
// It is given the words of the shop on Linux by who writes them into the image (image.py). With
//
//   --parked 0.0.0.0:PORT --parked-secrets HEX      in the place of --postgres and --memcached
//
// it calls no database: a joiner brings the connections to that port (joined_network.hpp).
//
// It prints these lines, for who started the machine:
//
//   address 10.0.2.15 at 812 ms since power-on      when all its ports listen
//   shop: WHY                                       when it ends for a fault, having no address
//                                                   after a minute for one
//   shop: ended                                     always the last
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/serve.hpp>
#include <vtr/x86_64/crypto_features.hpp>

#include "joined_network.hpp"
#include "settings.hpp"

namespace shop {

using print_line = void (*)(std::string_view line);

// The command line: its words, each with a zero behind it, and one more zero. image.py finds the
// mark in a copy of the image and writes them there, those of --certificate and --key being the
// texts of the files. `end` keeps the room in the file. Mirrored in image.py: change both.
struct command_line {
  char mark[32];
  char words[16 * 1024];
  char end;
};
// Not const, and seen from outside: else the compiler reads it before image.py has written it.
[[gnu::used]] inline constinit command_line in_the_image{
    .mark = "vtr shop: its command line", .words = "", .end = 1};

// What it was asked for.
struct image_options {
  options shop;
  std::string_view parked; // the joiner's port, or empty
  std::optional<joining_secrets> secrets;
};

// Nothing when the words are none of the usage. The options point into the image.
inline std::optional<image_options> read_image_words() {
  std::array<std::string_view, 24> room;
  std::size_t count = 0;
  image_options out;
  for (const char* at = in_the_image.words; *at != '\0';) {
    const std::string_view name = at;
    const std::string_view value = name.data() + name.size() + 1;
    at = value.data() + value.size() + (value.empty() ? 0 : 1);
    if (name == "--parked") {
      out.parked = value;
    } else if (name == "--parked-secrets") {
      out.secrets = joining_secrets::from_text(value);
      if (!out.secrets)
        return {};
    } else {
      if (count + 2 > room.size())
        return {};
      room[count++] = name;
      room[count++] = value;
    }
  }
  if (out.parked.empty() == out.secrets.has_value())
    return {};
  if (out.secrets) {
    const auto given = std::span(room).first(count);
    if (count + 4 > room.size() || std::ranges::contains(given, "--postgres") ||
        std::ranges::contains(given, "--memcached"))
      return {};
    for (const std::string_view word :
         {std::string_view("--postgres"), joined_places::postgres_text,
          std::string_view("--memcached"), joined_places::memcached_text})
      room[count++] = word;
  }
  const auto asked = read(std::span(room).first(count), 1);
  if (!asked)
    return {};
  out.shop = *asked;
  return out;
}

// The last lines after a fault; what app_main returns then.
inline int failed(print_line print, std::string_view why) {
  json::bounded<char, 200> line;
  for (const std::string_view part : {std::string_view("shop: "), why})
    for (const char c : part)
      (void)line.push_back(c); // the end of a longer one is left out
  print(line.view());
  print("shop: ended");
  return 1;
}

// The network of a machine that also knows the time, for what expires, and its processor, which
// encrypts. `Clock` has `task<void> learn()`, awaited once before anybody is served, and
// `std::uint64_t unix_ms() const noexcept`, asked only after it.
template <net::board Board, class Clock>
class image_network : public net::machine<typename Board::card_type> {
public:
  image_network(Board& on, Clock& clock)
      : net::machine<typename Board::card_type>(
            on, {.hostname = "shop", .limits = {.connections = most_connections}}),
        clock_(&clock) {}
  // More than the memory holds, so the memory is the limit: a place in the table takes under 50
  // bytes, and a client that finds none waits without a word.
  static constexpr std::size_t most_connections = 100'000;
  [[nodiscard]] Clock& wall_clock() noexcept { return *clock_; }
  // Asked once: in a virtual machine the question leaves the machine.
  [[nodiscard]] static crypto::cpu_features crypto_features() noexcept {
    static const crypto::cpu_features has = x86_64::crypto_features();
    return has;
  }

private:
  Clock* clock_;
};

// Prints the address. Throws: connection_failure after a minute without one.
template <class Network>
task<void> tell_address(Network& net, print_line print, io::cancel_token stop) {
  constexpr time::duration patience = time::seconds(60);
  const time::instant begun = net.loop().now();
  std::optional<io::ipv6_address> mine = net.own_address();
  while (!mine || !mine->is_v4_mapped()) { // the shop listens at IPv4 addresses
    if (net.loop().now() - begun >= patience)
      raise<connection_failure>(net.trouble().value_or(net::connect_error::no_address));
    if (!co_await net.loop().sleep_for(time::milliseconds(20), stop))
      co_return;
    mine = net.own_address();
  }
  json::bounded<char, 80> line;
  const auto add = [&line](std::string_view part) {
    for (const char c : part)
      (void)line.push_back(c);
  };
  std::array<char, 16> address;
  add("address ");
  add({address.data(), io::format(mine->v4(), address.data())});
  add(" at ");
  add(charconv::digits(static_cast<std::uint64_t>(net.loop().now().ns / 1'000'000)).view());
  add(" ms since power-on");
  print(line.view());
}

// Serves until the joiner has gone, or for ever without one.
template <class Network, class Clock>
task<void> serve_from_image(Network& net, Clock& clock, services& with, post_office& others,
                            techempower::cached_worlds& rows, const image_options& asked,
                            print_line print) {
  constexpr bool has_joiner = requires { net.waiting(); };
  co_await clock.learn();
  const auto shop = [&](io::cancel_token end) {
    return serve(net, with, others, rows, asked.shop, end);
  };
  if constexpr (has_joiner) {
    auto door = net.listen(web::at{asked.parked}.where);
    const auto joiner = [&](io::cancel_token end) { return net.waiting().serve(door, end); };
    // The last of them, so that the others listen when it begins.
    const auto told = [&](io::cancel_token end) -> task<void> {
      co_await tell_address(net, print, end);
      co_await net.waiting().until_deserted(end);
    };
    co_await exec::when_any(shop, joiner, told);
  } else {
    const auto told = [&](io::cancel_token end) -> task<void> {
      co_await tell_address(net, print, end);
      co_await nothing_until(net.loop(), end);
    };
    co_await exec::when_any(shop, told);
  }
}

// Has T in the image and not on the stack, for as long as this object lives. One for each T.
template <class T>
class in_static_room {
public:
  template <class... Args>
  explicit in_static_room(Args&&... args) {
    room().emplace(std::forward<Args>(args)...);
  }
  in_static_room(const in_static_room&) = delete;
  in_static_room& operator=(const in_static_room&) = delete;
  ~in_static_room() { room().reset(); }
  T& operator*() noexcept { return *room(); }

private:
  static std::optional<T>& room() {
    static constinit std::optional<T> here;
    return here;
  }
};

// The program, with the words in the image. Returns what app_main returns; the board can go then.
template <net::board Board, class Clock>
int run_image(Board& on, Clock& clock, print_line print) try {
  const auto asked = read_image_words();
  if (!asked) {
    print(usage);
    return failed(print, "start this image with image.py, and give that what the shop takes");
  }
  const auto run = [&]<class Network>(Network& net) {
    in_static_room<services> with(net, asked->shop.servers);
    in_static_room<post_office> others;
    in_static_room<techempower::cached_worlds> rows;
    net::run(net, [&](Network& here) {
      return serve_from_image(here, clock, *with, *others, *rows, *asked, print);
    });
  };
  using network = image_network<Board, Clock>;
  if (asked->secrets) {
    in_static_room<joined_network<network>> net(*asked->secrets, on, clock);
    run(*net);
  } else {
    in_static_room<network> net(on, clock);
    run(*net);
  }
  print("shop: ended");
  return 0;
} catch (const std::exception& e) {
  return failed(print, e.what());
}

} // namespace shop

// The shop as a program that needs no operating system: what is the same on every machine. It runs
// on all processor cores that the machine has. The machine's own part is its board and its clock
// (image.cpp: a PC with an Intel network card).
//
//   int vtr::platform::app_main() noexcept try {
//     static net::watched_board<platform::multicore<board>> pc;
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
// it calls no database: a joiner brings the connections to that port, or on N cores to the N ports
// from there on, a set to each (joined_network.hpp).
//
// It prints these lines, for who started the machine:
//
//   cores 4                                         before the address
//   address 10.0.2.15 at 812 ms since power-on      when all its ports listen
//   shop: WHY                                       when it ends for a fault, having no address
//                                                   after a minute for one
//   shop: ended                                     always the last
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net_config/every_core.hpp>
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
inline std::optional<image_options> read_image_words(std::uint32_t cores) {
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
  const auto asked = read(std::span(room).first(count), cores);
  if (!asked)
    return {};
  out.shop = *asked;
  return out;
}

// Why the shop cannot run so on that many cores; empty when it can.
inline std::string_view why_not(const image_options& asked, std::uint32_t cores) {
  if (asked.shop.servers.connections < cores)
    return "--connections is fewer than this machine's processors, each of which needs one";
  if (asked.secrets && !has_parked_ports(web::at{asked.parked}.where.port(), cores))
    return "with --parked a machine has 8 processors at most, and with more than one a port for "
           "each, from 49152 on";
  return {};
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

// The time of day, which core 0 learns from the machine's clock. The loops of all cores have one
// clock of their own, by which each goes on from there.
class time_of_day {
public:
  void is(std::uint64_t unix_ms, time::instant now) noexcept {
    at_power_on_ = unix_ms - since_power_on(now);
  }
  [[nodiscard]] bool is_known() const noexcept { return at_power_on_ != 0; }
  [[nodiscard]] std::uint64_t unix_ms(time::instant now) const noexcept {
    return at_power_on_ + since_power_on(now);
  }

private:
  static std::uint64_t since_power_on(time::instant now) noexcept {
    return static_cast<std::uint64_t>(now.ns / 1'000'000);
  }
  std::atomic<std::uint64_t> at_power_on_ = 0; // since 1970, in milliseconds; 0: not known yet
};

// What all cores have together. `Clock` has `task<void> learn()`, awaited once before anybody is
// served, and `std::uint64_t unix_ms() const noexcept`, asked after it, both on core 0.
template <class Clock>
struct whole_shop {
  using shared_by_threads = void; // for net::run_on_every_core

  whole_shop(const image_options& what, Clock& on, watched_cores by) noexcept
      : asked(what), clock(&on), cores(by) {}
  const image_options asked;
  Clock* const clock;        // core 0's
  const watched_cores cores; // the board's
  post_office others;
  techempower::cached_worlds rows;
  time_of_day today;
  std::atomic<std::size_t> listening = 0; // cores
  joiner_patience patience;
};

// A core's network, which also knows the time, for what expires, and its processor, which encrypts.
template <class Core>
class image_network {
public:
  using endpoint_type = typename Core::endpoint_type;
  using stream_type = typename Core::stream_type;
  using listener_type = typename Core::listener_type;
  using socket_type = typename Core::socket_type;
  using resolver_type = typename Core::resolver_type;
  static constexpr bool has_loopback = Core::has_loopback;

  // Both outlive it.
  image_network(Core& on, const time_of_day& today) noexcept
      : on_(&on), clock_{&on.loop(), &today} {}

  [[nodiscard]] exec::executor& loop() noexcept { return on_->loop(); }
  [[nodiscard]] decltype(auto) entropy() noexcept { return on_->entropy(); }
  [[nodiscard]] auto core() noexcept { return on_->core(); }
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    return on_->connect(to, stop);
  }
  listener_type listen(const io::ipv6_endpoint& at) { return on_->listen(at); }
  socket_type bind(const io::ipv6_endpoint& at) { return on_->bind(at); }
  [[nodiscard]] std::string_view hold_datagrams(socket_type& on, std::size_t bytes,
                                                std::span<char> room) noexcept {
    return on_->hold_datagrams(on, bytes, room);
  }
  [[nodiscard]] resolver_type resolver() { return on_->resolver(); }
  bool poll() noexcept { return on_->poll(); }
  void wait(time::instant deadline) noexcept { on_->wait(deadline); }
  void tell(std::string_view line) noexcept { on_->tell(line); }
  [[nodiscard]] auto own_address() const noexcept { return on_->own_address(); }
  [[nodiscard]] auto trouble() const noexcept { return on_->trouble(); }

  struct wall {
    exec::executor* loop;
    const time_of_day* today;
    [[nodiscard]] std::uint64_t unix_ms() const noexcept { return today->unix_ms(loop->now()); }
  };
  [[nodiscard]] wall& wall_clock() noexcept { return clock_; }
  [[nodiscard]] crypto::cpu_features crypto_features() const noexcept { return processor_; }

private:
  Core* on_;
  wall clock_;
  // Asked once: in a virtual machine the question leaves the machine.
  crypto::cpu_features processor_ = x86_64::crypto_features();
};

// What each core has: its network, and what the shop works with there.
template <class Core>
struct core_of_shop {
  template <class Clock>
  core_of_shop(Core& on, whole_shop<Clock>& all)
      : net(all.asked.secrets, on, all.today), with(net, all.asked.shop.servers, all.cores) {}
  joined_network<image_network<Core>> net;
  services with;
};

// Prints how many cores there are and the address, once every core listens. Throws:
// connection_failure after a minute without an address.
template <class Network, class Clock>
task<void> tell_address(Network& net, whole_shop<Clock>& all, io::cancel_token stop) {
  constexpr time::duration patience = time::seconds(60);
  const time::instant begun = net.loop().now();
  std::optional<io::ipv6_address> mine = net.own_address();
  // The shop listens at IPv4 addresses.
  while (!mine || !mine->is_v4_mapped() || all.listening != net.core().count()) {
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
  add("cores ");
  add(charconv::digits(net.core().count()).view());
  net.tell(line.view());
  line.clear();
  std::array<char, 16> address;
  add("address ");
  add({address.data(), io::format(mine->v4(), address.data())});
  add(" at ");
  add(charconv::digits(static_cast<std::uint64_t>(net.loop().now().ns / 1'000'000)).view());
  add(" ms since power-on");
  net.tell(line.view());
}

// Prints how many UDP datagrams this core has lost for want of room, every 5 s while there are
// more: an HTTP/3 client then waits for its own patience, and no other number of the shop shows
// why.
template <class Core>
task<void> tell_losses(Core& on, io::cancel_token stop) {
  std::uint64_t told = 0;
  while (co_await on.loop().sleep_for(time::seconds(5), stop)) {
    const std::uint64_t lost = on.tcp_ip().stats().udp_queue_drops;
    if (lost == told)
      continue;
    told = lost;
    json::bounded<char, 80> line;
    const auto number = charconv::digits(lost);
    for (const std::string_view part :
         {number.view(), std::string_view(" UDP datagrams were lost until now")})
      for (const char c : part)
        (void)line.push_back(c);
    on.tell(line.view());
  }
}

// Serves on this core until the joiner has gone, or for ever without one.
template <class Core, class Clock>
task<void> serve_from_image(Core& on, core_of_shop<Core>& here, whole_shop<Clock>& all) {
  auto& net = here.net;
  const auto core = net.core();
  if (core.first()) {
    co_await all.clock->learn();
    all.today.is(all.clock->unix_ms(), net.loop().now());
  }
  while (!all.today.is_known())
    if (!co_await net.loop().sleep_for(time::milliseconds(1), core.stop()))
      co_return;
  const auto shop = [&](io::cancel_token end) {
    return serve(net, here.with, all.others, all.rows, all.asked.shop, end);
  };
  const auto joiner = [&](io::cancel_token end) -> task<void> {
    if (!all.asked.secrets) {
      co_await nothing_until(net.loop(), end);
      co_return;
    }
    const io::ipv6_endpoint first = web::at{all.asked.parked}.where;
    auto door =
        net.listen({first.address(), parked_port(first.port(), core.index(), core.count())});
    co_await net.waiting().serve(door, end);
  };
  // The last of them, so that the others listen when it begins.
  const auto told = [&](io::cancel_token end) -> task<void> {
    ++all.listening;
    if (core.first()) {
      co_await tell_address(net, all, end);
      all.patience.begins(net.loop().now());
    }
    if (all.asked.secrets)
      co_await net.waiting().until_deserted(all.patience, end);
    else
      co_await nothing_until(net.loop(), end);
    net.core().end_all(); // the joiner has told one core; before `end` ends the shop on this one
  };
  const auto losses = [&](io::cancel_token end) { return tell_losses(on, end); };
  co_await exec::when_any(core.stop(), shop, joiner, told, losses);
}

// Of each core. More than the memory holds, so the memory is the limit: a place in the table takes
// under 50 bytes, and a client that finds none waits without a word.
inline constexpr std::size_t most_connections = 100'000;

// The program, with the words in the image, on a net::watched_board for several cores. Returns what
// app_main returns; the board can go then.
template <net::many_core_board Board, class Clock>
int run_image(Board& on, Clock& clock, print_line print) try {
  const auto cores = static_cast<std::uint32_t>(on.cores());
  const auto asked = read_image_words(cores);
  if (!asked) {
    print(usage);
    return failed(print, "start this image with image.py, and give that what the shop takes");
  }
  if (const std::string_view why = why_not(*asked, cores); !why.empty())
    return failed(print, why);
  static whole_shop<Clock> all(*asked, clock, on.watches()); // the rows have no room on the stack
  net::run_on_every_core(
      on, {.hostname = "shop", .limits = {.connections = most_connections}},
      [](auto& net, auto& here, auto& shared) { return serve_from_image(net, here, shared); },
      net::one_each<core_of_shop<net::core_machine<typename Board::card_type>>>(all), all);
  print("shop: ended");
  return 0;
} catch (const std::exception& e) {
  return failed(print, e.what());
}

} // namespace shop

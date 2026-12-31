// The shop as a program that needs no operating system: what is the same on every machine. It runs
// on all processor cores that the machine has. The machine's own part is its board and its clock
// (image.cpp: a PC with an Intel network card).
//
//   int vtr::platform::app_main() noexcept try {
//     static shop::counted_board<net::watched_board<platform::multicore<board>>> pc;
//     static pc_clock clock(pc.loop());
//     return shop::run_image(pc, clock, &print_line);
//   } catch (const std::exception& e) {
//     return shop::failed(&print_line, e.what());
//   }
//
// It is given the words of the shop on Linux by who writes them into the image (image.py), and one
// more, since nobody can send it a signal:
//
//   --end-at 0.0.0.0:PORT      the first connection to this port, whoever makes it, ends the shop
//
// It prints these lines, for who started the machine:
//
//   cores 4                                         before the address
//   address 10.0.2.15 at 812 ms since power-on      when all its ports listen
//   shop: WHY                                       when it ends for a fault, having no address
//                                                   after a minute for one
//   shop: ended                                     always the last
#pragma once

#include <array>
#include <atomic>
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
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/json/bounded.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/serve.hpp>
#include <vtr/x86_64/crypto_features.hpp>
#include <vtr/x86_64/x86_64.hpp>

#include "counted_board.hpp"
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
  std::string_view end_at; // empty: it serves for ever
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
    if (name == "--end-at" && !value.empty()) {
      out.end_at = value;
    } else {
      if (count + 2 > room.size())
        return {};
      room[count++] = name;
      room[count++] = value;
    }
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

  whole_shop(const image_options& what, Clock& on, watched_cores by,
             std::span<const core_rounds> loops) noexcept
      : asked(what), clock(&on), cores(by), rounds(loops) {}
  const image_options asked;
  Clock* const clock;                        // core 0's
  const watched_cores cores;                 // the board's
  const std::span<const core_rounds> rounds; // the same; each for its core alone
  post_office others;
  techempower::cached_worlds rows;
  time_of_day today;
  std::atomic<std::size_t> listening = 0; // cores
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

  // All outlive it. `rounds` are this core's.
  image_network(Core& on, const time_of_day& today, const core_rounds& rounds) noexcept
      : on_(&on), rounds_(&rounds), clock_{&on.loop(), &today} {}

  [[nodiscard]] exec::executor& loop() noexcept { return on_->loop(); }
  [[nodiscard]] decltype(auto) entropy() noexcept { return on_->entropy(); }
  [[nodiscard]] auto core() noexcept { return on_->core(); }
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    return on_->connect(to, stop);
  }
  listener_type listen(const io::ipv6_endpoint& at) { return on_->listen(at); }
  socket_type bind(const io::ipv6_endpoint& at) { return on_->bind(at); }
  socket_type bind_beside(const listener_type& at) { return on_->bind_beside(at); }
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

  // For tally: what this core did, asked on it, and what all did together.
  [[nodiscard]] core_work work() const noexcept {
    const auto& stack = on_->tcp_ip();
    const auto& frames = stack.stats();
    const x86_64::interrupt_counts came = x86_64::interrupts_taken();
    // One that the shop ended, after its thousandth request, stays in the table for a minute.
    std::uint64_t open = 0;
    stack.for_each_connection([&open](const tcp::connection& each, const auto&, const auto&) {
      open += each.current() == tcp::state::established ? 1u : 0u;
    });
    return {.connections = open,
            .passes = rounds_->passes,
            .sleeps = rounds_->sleeps,
            .interrupts = came.timer + came.device,
            .frames_received = frames.rx_frames,
            .frames_sent = frames.tx_frames};
  }
  [[nodiscard]] std::uint64_t frames_between_cores() const noexcept {
    return on_->between_cores().passed;
  }

private:
  Core* on_;
  const core_rounds* rounds_;
  wall clock_;
  // Asked once: in a virtual machine the question leaves the machine.
  crypto::cpu_features processor_ = x86_64::crypto_features();
};

// What each core has: its network, and what the shop works with there.
template <class Core>
struct core_of_shop {
  template <class Clock>
  core_of_shop(Core& on, whole_shop<Clock>& all)
      : net(on, all.today, all.rounds[on.core().index()]),
        with(net, all.asked.shop.servers, all.cores) {}
  image_network<Core> net;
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
// more, and the first core how many frames were lost on their way to another: an HTTP/3 client then
// waits for its own patience, and no other number of the shop shows why.
template <class Core>
task<void> tell_losses(Core& on, io::cancel_token stop) {
  struct loss {
    std::string_view what;
    std::uint64_t told = 0;
  };
  loss at_socket{" UDP datagrams were lost until now"},
      between{" frames were lost between the cores until now"},
      unsent{" of these were on their way out"};
  const auto tell = [&on](loss& of, std::uint64_t now) {
    if (now == std::exchange(of.told, now))
      return;
    json::bounded<char, 80> line;
    const auto number = charconv::digits(now);
    for (const std::string_view part : {number.view(), of.what})
      for (const char c : part)
        (void)line.push_back(c);
    on.tell(line.view());
  };
  while (co_await on.loop().sleep_for(time::seconds(5), stop)) {
    tell(at_socket, on.tcp_ip().stats().udp_queue_drops);
    if (on.core().first()) {
      const auto counts = on.between_cores();
      tell(between, counts.lost);
      tell(unsent, counts.unsent);
    }
  }
}

// Waits at `listener` for one connection, which it closes. Returns early when `stop` is asked for.
template <class Listener>
task<void> one_caller(exec::executor& loop, Listener& listener, io::cancel_token stop) {
  while (true) {
    const auto caller = co_await listener.accept(stop);
    if (caller || caller.error() == io::error::canceled || caller.error() == io::error::closed)
      co_return;
    (void)co_await loop.sleep_for(time::milliseconds(10), stop); // no room for it now
  }
}

// Serves on this core until somebody has called `--end-at`, or for ever without it.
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
  // Every core listens there, as a connection comes to any of them.
  const auto told_to_end = [&](io::cancel_token end) -> task<void> {
    if (all.asked.end_at.empty()) {
      co_await nothing_until(net.loop(), end);
      co_return;
    }
    auto door = net.listen(web::at{all.asked.end_at}.where);
    co_await one_caller(net.loop(), door, end);
    net.core().end_all(); // one core was called; before `end` ends the shop on this one
  };
  // The last of them, so that the others listen when it begins.
  const auto told = [&](io::cancel_token end) -> task<void> {
    ++all.listening;
    if (core.first())
      co_await tell_address(net, all, end);
    co_await nothing_until(net.loop(), end);
  };
  const auto losses = [&](io::cancel_token end) { return tell_losses(on, end); };
  co_await exec::when_any(core.stop(), shop, told_to_end, told, losses);
}

// Of each core. More than the memory holds, so the memory is the limit: a place in the table takes
// under 50 bytes, and a client that finds none waits without a word.
inline constexpr std::size_t most_connections = 100'000;

// The program, with the words in the image, on a counted_board of a net::watched_board. Returns
// what app_main returns; the board can go then.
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
  // The rows have no room on the stack.
  static whole_shop<Clock> all(*asked, clock, on.watches(), on.rounds());
  net::run_on_every_core(
      on, {.hostname = "shop", .limits = {.connections = most_connections}},
      [](auto& net, auto& here, auto& shared) { return serve_from_image(net, here, shared); },
      net::one_each<core_of_shop<net::core_machine<typename Board::card_type>>>(all), all);
  if constexpr (requires { on.tell_shares(); }) // how evenly the card divided the frames
    on.tell_shares();
  print("shop: ended");
  return 0;
} catch (const std::exception& e) {
  return failed(print, e.what());
}

} // namespace shop

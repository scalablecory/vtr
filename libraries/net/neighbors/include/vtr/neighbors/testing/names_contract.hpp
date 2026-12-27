// Contract suite for net::machine_name, over a system's network and over a bare stack: two
// classes with one behaviour.
//
//   for (const char* name : net::testing::name_case_names)
//     CHECK(net::testing::run_name_case(fixture, name).ok());
//
// Each case needs a fixture of its own, a small network on virtual time:
//
// - `network()`: the network that the name is on, with its loop.
// - `run(task)`: runs it there once the computer has an address; false when it does not end.
// - `own_address()`, and `printer()`: the address of another machine, called "printer".
// - `others_find(name)`: a task with the address that another machine is told, the unspecified
//   one after three seconds.
// - `others_say(name, address, seconds)`: a task in which another machine tells everybody that
//   the name has that address, for so long.
// - `times_told(name, address, since)`, `probes_heard(name, since)`: how often another machine
//   has heard the name with that address, and probes for it.
// - `cable(in)`: puts the computer's cable in, or pulls it out.
//
// What a class does otherwise is a constant of its fixture:
//
// - `shares_port`: two programs of one computer may both have a name. If not, the second
//   machine_name throws `state_conflict` (`address_in_use`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/name_state.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

namespace name_cases {

inline constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

// A name whose run() goes on beside a case, and ends before the case does.
template <class Name>
struct at_work {
  at_work(exec::executor& on, Name& of) : loop(&on) { on.spawn(work(of, *this)); }
  static task<void> work(Name& of, at_work& self) {
    co_await of.run(self.stop.token());
    self.over = true;
  }
  task<void> end() {
    stop.request_cancel();
    while (!over)
      (void)co_await loop->sleep_for(time::milliseconds(100));
  }
  exec::executor* loop;
  io::cancel_source stop;
  bool over = false;
};

// The others find the computer by its name, and it finds itself and them; until it says goodbye.
template <class Fixture>
task<void> is_found(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name name(net, {.hostname = "coffee"}, page);
  VTR_CONTRACT(results, name.now().trouble == mdns::trouble::not_running);
  VTR_CONTRACT(results, name.name() == nullptr);
  at_work work(net.loop(), name);
  const auto named = co_await name.wait_for_name();
  VTR_CONTRACT(results, named.has_value());
  VTR_CONTRACT(results, std::string_view(*named) == "coffee");
  VTR_CONTRACT(results, std::string_view(name.now().name) == "coffee");
  VTR_CONTRACT(results, name.now().trouble == mdns::trouble::none);
  VTR_CONTRACT(results, std::string_view(name.service_name(0)) == "Coffee machine");
  io::ipv4_address found = co_await fixture.others_find("coffee.local");
  VTR_CONTRACT(results, found == fixture.own_address());
  const auto itself = co_await name.find("Coffee.local");
  VTR_CONTRACT(results, itself.has_value());
  VTR_CONTRACT(results, *itself == fixture.own_address());
  co_await work.end();
  VTR_CONTRACT(results, name.now().trouble == mdns::trouble::not_running);
  VTR_CONTRACT(results, name.now().name[0] == '\0');
  found = co_await fixture.others_find("coffee.local");
  VTR_CONTRACT(results, found.is_any());
  const auto after = co_await name.wait_for_name();
  VTR_CONTRACT(results, !after.has_value());
  VTR_CONTRACT(results, after.error() == io::error::canceled); // its run has ended
}

// `find` needs no run(), is told what there is, and gives up after three seconds.
template <class Fixture>
task<void> finds_others(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name name(net, {.hostname = "coffee"});
  const auto printer = co_await name.find("printer.local");
  VTR_CONTRACT(results, printer.has_value());
  VTR_CONTRACT(results, *printer == fixture.printer());
  const time::instant from = net.loop().now();
  const auto nobody = co_await name.find("grinder.local");
  VTR_CONTRACT(results, !nobody.has_value());
  VTR_CONTRACT(results, nobody.error() == io::error::timed_out);
  VTR_CONTRACT(results, net.loop().now() - from == time::seconds(3));
  io::cancel_source stopped;
  stopped.request_cancel();
  const auto canceled = co_await name.find("printer.local", stopped.token());
  VTR_CONTRACT(results, !canceled.has_value());
  VTR_CONTRACT(results, canceled.error() == io::error::canceled);
}

// Another machine is "printer" already (RFC 6762 9).
template <class Fixture>
task<void> takes_another(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name name(net, {.hostname = "printer"});
  at_work work(net.loop(), name);
  const auto named = co_await name.wait_for_name();
  VTR_CONTRACT(results, named.has_value());
  VTR_CONTRACT(results, std::string_view(*named) == "printer-2");
  const io::ipv4_address found = co_await fixture.others_find("printer.local");
  VTR_CONTRACT(results, found == fixture.printer()); // it keeps its own
  const io::ipv4_address second = co_await fixture.others_find("printer-2.local");
  VTR_CONTRACT(results, second == fixture.own_address());
  co_await work.end();
}

// A machine takes the name while the computer has it, and the computer says that it is there
// (RFC 6762 9): it does not lose the name to a word of another's.
template <class Fixture>
task<void> comes_back_after_a_conflict(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name name(net, {.hostname = "coffee"});
  at_work work(net.loop(), name);
  const auto named = co_await name.wait_for_name();
  VTR_CONTRACT(results, named.has_value());
  (void)co_await net.loop().sleep_for(time::seconds(3));
  const time::instant from = net.loop().now();
  co_await fixture.others_say("coffee.local", fixture.printer(), 120);
  (void)co_await net.loop().sleep_for(time::seconds(3));
  VTR_CONTRACT(results, fixture.probes_heard("coffee.local", from) >= 3u); // asked for anew
  VTR_CONTRACT(results, std::string_view(name.now().name) == "coffee");    // nobody defends it
  co_await work.end();
}

// Somebody says goodbye for the computer's own record, as a second program with its name does
// that ends: it is said again (RFC 6762 6.6, 10.1).
template <class Fixture>
task<void> outlives_a_goodbye(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name name(net, {.hostname = "coffee"});
  at_work work(net.loop(), name);
  const auto named = co_await name.wait_for_name();
  VTR_CONTRACT(results, named.has_value());
  (void)co_await net.loop().sleep_for(time::seconds(5));
  const time::instant from = net.loop().now();
  co_await fixture.others_say("coffee.local", fixture.own_address(), 0);
  (void)co_await net.loop().sleep_for(time::milliseconds(900));
  VTR_CONTRACT(results, fixture.times_told("coffee.local", fixture.own_address(), from) >= 1u);
  VTR_CONTRACT(results, fixture.probes_heard("coffee.local", from) == 0u);
  VTR_CONTRACT(results, std::string_view(name.now().name) == "coffee");
  co_await work.end();
}

// The cable was out for a moment: the name is asked for again before it is told (RFC 6762 10.2),
// for the computer may be in another network.
template <class Fixture>
task<void> asks_after_the_cable(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name name(net, {.hostname = "coffee"});
  at_work work(net.loop(), name);
  const auto named = co_await name.wait_for_name();
  VTR_CONTRACT(results, named.has_value());
  (void)co_await net.loop().sleep_for(time::seconds(5));
  const time::instant from = net.loop().now();
  fixture.cable(false);
  (void)co_await net.loop().sleep_for(time::seconds(1));
  fixture.cable(true);
  (void)co_await net.loop().sleep_for(time::seconds(10));
  VTR_CONTRACT(results, fixture.probes_heard("coffee.local", from) >= 3u);
  VTR_CONTRACT(results, std::string_view(name.now().name) == "coffee");
  const io::ipv4_address found = co_await fixture.others_find("coffee.local");
  VTR_CONTRACT(results, found == fixture.own_address());
  co_await work.end();
}

template <class Call>
bool refuses(mdns::text_error why, Call call) {
  try {
    call();
  } catch (const vtr::invalid_argument& e) {
    return e.is(why);
  }
  return false;
}

// What nobody could ask for is refused with its reason, before anything is made.
template <class Fixture>
task<void> refuses_texts(Fixture& fixture, io::testing::report& results) {
  using enum mdns::text_error;
  auto& net = fixture.network();
  for (const char* const text : {"", "-coffee", "coffee.local", "caf\xc3\xa9"})
    VTR_CONTRACT(results, refuses(host_name, [&] { machine_name name(net, {.hostname = text}); }));
  VTR_CONTRACT(results, refuses(host_name, [&] { machine_name name(net, {}); }));
  const auto offers = [&](const mdns::service& given) {
    machine_name name(net, {.hostname = "coffee"}, given);
  };
  VTR_CONTRACT(results, refuses(service_name, [&] { offers({.type = "_http._tcp", .port = 80}); }));
  VTR_CONTRACT(results, refuses(service_type,
                                [&] { offers({.instance = "Page", .type = "http", .port = 80}); }));
  static constexpr std::array<std::byte, 2> torn{std::byte{9}, std::byte{'a'}};
  VTR_CONTRACT(results, refuses(service_text, [&] {
                 offers({.instance = "Page", .type = "_http._tcp", .port = 80, .txt = torn});
               }));
  static constexpr auto whole = [] {
    std::array<std::byte, 1536> text{}; // six strings of 255 bytes: more than a packet
    for (std::size_t at = 0; at < text.size(); at += 256)
      text[at] = std::byte{255};
    return text;
  }();
  VTR_CONTRACT(results, refuses(too_long, [&] {
                 offers({.instance = "Page", .type = "_http._tcp", .port = 80, .txt = whole});
               }));
  bool thrown = false;
  try {
    machine_name name(net, {.hostname = "coffee"});
    (void)co_await name.find("www.example.com");
  } catch (const vtr::invalid_argument&) {
    thrown = true;
  }
  VTR_CONTRACT(results, thrown);
}

// A second name on the computer: `shares_port` says which it is.
template <class Fixture>
task<void> second_name(Fixture& fixture, io::testing::report& results) {
  auto& net = fixture.network();
  machine_name first(net, {.hostname = "coffee"});
  if constexpr (Fixture::shares_port) {
    machine_name second(net, {.hostname = "coffee"});
    at_work one(net.loop(), first), other(net.loop(), second);
    const auto named = co_await second.wait_for_name();
    VTR_CONTRACT(results, named.has_value());
    VTR_CONTRACT(results, std::string_view(*named) == "coffee"); // one computer (RFC 6762 9)
    co_await other.end();
    co_await one.end();
  } else {
    VTR_CONTRACT_THROWS(results, machine_name(net, {.hostname = "tea"}), vtr::state_conflict,
                        vtr::errc::address_in_use);
  }
}

} // namespace name_cases

inline constexpr const char* name_case_names[] = {
    "is_found",           "finds_others",         "takes_another", "comes_back_after_a_conflict",
    "outlives_a_goodbye", "asks_after_the_cable", "refuses_texts", "second_name"};

// Runs the case `name` of name_case_names; the report says what did not hold.
template <class Fixture>
io::testing::report run_name_case(Fixture& fixture, std::string_view name) {
  using namespace name_cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(Fixture&, io::testing::report&);
  };
  const entry cases[] = {{"is_found", &is_found<Fixture>},
                         {"finds_others", &finds_others<Fixture>},
                         {"takes_another", &takes_another<Fixture>},
                         {"comes_back_after_a_conflict", &comes_back_after_a_conflict<Fixture>},
                         {"outlives_a_goodbye", &outlives_a_goodbye<Fixture>},
                         {"asks_after_the_cable", &asks_after_the_cable<Fixture>},
                         {"refuses_texts", &refuses_texts<Fixture>},
                         {"second_name", &second_name<Fixture>}};
  static_assert(std::size(cases) == std::size(name_case_names));
  io::testing::report results;
  for (const auto& each : cases) {
    if (name != each.name)
      continue;
    results.suite_case = each.name;
    if (!fixture.run(io::testing::guarded<Fixture>(each.fn, fixture, results)))
      results.expr = "did not complete (stall or timeout)";
    return results;
  }
  results.suite_case = "unknown case";
  results.expr = "no names contract case of that name";
  return results;
}

} // namespace vtr::net::testing
